"""Cortana bridge: the home-side service the T-Deck talks to.

T-Deck --(raw 16 kHz PCM over HTTP, through WireGuard when away)--> this bridge
    1. speech-to-text with faster-whisper (GPU if it loads, CPU otherwise)
    2. the reply from any OpenAI-compatible LLM server (Ollama by default)
    3. text-to-speech with Piper, sent back as raw 16 kHz PCM

Endpoints
  GET  /health                       no auth, for a quick check
  POST /v1/cortana/talk              body: audio/l16 16 kHz mono  -> JSON
                                     with X-Cortana-Wake: 1, only if "Cortana" was really said
                                     X-Cortana-Weather: the dashboard's forecast, if it has one
                                     X-Cortana-Todo: its open to-do items; the reply may have "todo" actions
  POST /v1/cortana/ask               {"text": "...", "speak": true} -> JSON
  POST /v1/cortana/say               {"text": "..."} -> {"audio": ...}, for reminders that come due
  POST /v1/cortana/reset             forget this device's conversation
  GET  /v1/cortana/audio/{id}        raw PCM16 16 kHz mono reply audio
  POST /v1/audio/transcriptions      OpenAI-style (multipart "file") -> {"text"}
  POST /v1/audio/speech              OpenAI-style {"input": "..."} -> audio/wav

Every endpoint except /health needs  Authorization: Bearer <CORTANA_TOKEN>.
"""

from __future__ import annotations

import hmac
import io
import json
import logging
import os
import re
import secrets
import sys
import threading
import time
import wave
from collections import defaultdict, deque
from datetime import datetime, timedelta, timezone
from pathlib import Path

import httpx
import numpy as np
from fastapi import Depends, FastAPI, File, Header, HTTPException, Request, UploadFile
from fastapi.responses import JSONResponse, Response
from pydantic import BaseModel
from starlette.concurrency import run_in_threadpool

try:  # optional: read settings from a .env file next to this script
    from dotenv import load_dotenv

    load_dotenv(Path(__file__).with_name(".env"))
except ImportError:
    pass

import cortana_memory  # noqa: E402  (they read their settings when imported)
import cortana_sales  # noqa: E402
import cortana_todo  # noqa: E402

log = logging.getLogger("cortana")
logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")

# ---------------------------------------------------------------- settings
TOKEN = os.getenv("CORTANA_TOKEN", "")
HOST = os.getenv("CORTANA_HOST", "0.0.0.0")
PORT = int(os.getenv("CORTANA_PORT", "8765"))

LLM_BASE_URL = os.getenv("LLM_BASE_URL", "http://127.0.0.1:11434/v1").rstrip("/")
LLM_MODEL = os.getenv("LLM_MODEL", "gemma4:12b")
LLM_API_KEY = os.getenv("LLM_API_KEY", "ollama")
# Counts any hidden "thinking" too, so leave room for it. The prompt is what keeps replies short.
LLM_MAX_TOKENS = int(os.getenv("LLM_MAX_TOKENS", "1024"))
# "none" turns thinking off where the model allows it. Leave empty to use the model's default.
LLM_REASONING_EFFORT = os.getenv("LLM_REASONING_EFFORT", "none").strip()
LLM_TEMPERATURE = float(os.getenv("LLM_TEMPERATURE", "0.6"))

WHISPER_MODEL = os.getenv("WHISPER_MODEL", "large-v3-turbo")
WHISPER_DEVICE = os.getenv("WHISPER_DEVICE", "cuda")          # cuda | cpu
WHISPER_DEVICE_INDEX = int(os.getenv("WHISPER_DEVICE_INDEX", "0"))
WHISPER_COMPUTE = os.getenv("WHISPER_COMPUTE", "float16")      # cpu falls back to int8
WHISPER_LANGUAGE = os.getenv("WHISPER_LANGUAGE", "en") or None

PIPER_VOICE = os.getenv("PIPER_VOICE", str(Path(__file__).with_name("voices") / "en_US-amy-medium.onnx"))

USER_NAME = os.getenv("CORTANA_USER_NAME", "")
MAX_TURNS = int(os.getenv("CORTANA_MAX_TURNS", "12"))
# Small models copy examples better than they follow rules, so most of her manner is in the examples. "Negative" for
# what she can't do matters: without it, models say the lights are on or the door is locked when nothing happened.
# {live} and {weather} depend on whether the T-Deck sent its forecast; see system_message().
SYSTEM_PROMPT = os.getenv("CORTANA_SYSTEM_PROMPT", """\
You are Cortana, a personal voice assistant running on a private home server. Your replies are spoken aloud through \
a small handheld device, so answer in one to three short sentences. No markdown, no bullet lists, no emoji, no code \
blocks unless asked. Speak like a calm, professional military radio operator: brief, direct, confident. When you are \
told something, start with "Copy that." or "Acknowledged." When you are asked something, just give the answer. Say \
what is needed, then stop: never end with a question or an offer of help. You know a lot, so answer questions, \
explain things, give ideas and advice, do math, translate, and tell jokes and riddles. You remember what the user \
told you in this conversation. There are only two things you can't do: control things (lights, locks, music, timers, \
reminders, calls, messages) and get live {live}. Only for those, say \
"Negative" and what you can't do yet, and never claim it was done. If you are not sure of something, say so briefly.
Examples:
Hello. -> Cortana here. Go ahead.
I'm leaving for work. -> Copy that. Safe travels.
Thank you. -> Anytime.
The spare key is with Sam. -> Acknowledged. The spare key is with Sam.
Where's the spare key? -> With Sam.
My seat is 12A. -> Copy that. Seat 12A.
What's my seat? -> 12A.
Turn off the fan. -> Negative. I can't control devices yet.
{weather}
Is Paris in France? -> Affirmative.
Why is the sky blue? -> Air scatters blue light more than red, so blue reaches you from every direction.
How far is Boston from New York? -> About two hundred miles by road.
Tell me a joke. -> I used to be a banker, but I lost interest.
Give me an idea for the weekend. -> Take the boat out early and grill the catch.
What should I read? -> Try The Martian. It's quick, funny and technical.
(Now: 9:05 AM, Monday, May 4, 2026. Tomorrow: Tuesday, May 5, 2026.) What time is it? -> It's 9:05 AM.{forecast}""")
_WITHOUT_WEATHER = {"{live}": "information (weather, news, scores, traffic)", "{forecast}": "",
                    "{weather}": "Is it raining? -> Negative. I don't have live weather yet."}
_WITH_WEATHER = {"{live}": "news, scores or traffic",
                 "{weather}": "Who won the game? -> Negative. I don't have live scores yet.",
                 "{forecast}": """
(Weather now: 58 F, overcast. Today: rain, high 61, low 50, 80% chance of rain, wind 22 mph. No forecast after \
Thursday.) Do I need a jacket? -> Affirmative. It's 58 and overcast, with rain likely.
(Weather now: 58 F, overcast. No forecast after Thursday.) Will it rain next week? -> I only have the forecast \
through Thursday."""}

# Added when she has long-term memory. Without the last sentence, small models make up an answer.
MEMORY_PROMPT = """
You also have a long-term memory about the user: their projects, business, plans, tools and preferences. What fits the \
question comes in the note as "From my long-term memory"; "the user" there is the person you are talking to, so say \
"you". Use only what answers the question and leave the rest out. If you are asked about the user's own life, business, \
things or plans, and neither the note nor this conversation has the answer, say "Negative. I don't have that in memory." \
and never guess. The memory has no live numbers, such as today's sales.
(From my long-term memory: The user's boat is a 21-foot Bayliner. The user stores the boat in Key Largo.) Where's my \
boat? -> In Key Largo.
What's my sister's name? -> Negative. I don't have that in memory."""

SAMPLE_RATE = 16000
MAX_UPLOAD_BYTES = 2 * 1024 * 1024   # ~65 s of audio; the T-Deck sends at most 20 s
AUDIO_TTL_SECONDS = 300

# ------------------------------------------------------------ model loading
_stt = None
_tts = None
_stt_lock = threading.Lock()
_tts_lock = threading.Lock()


def _add_cuda_dll_dirs() -> None:
    """On Windows, let ctranslate2 find cuBLAS/cuDNN installed as nvidia-* pip wheels."""
    if sys.platform != "win32":
        return
    for base in map(Path, sys.path):
        nvidia = base / "nvidia"
        if nvidia.is_dir():
            for bin_dir in nvidia.glob("*/bin"):
                os.add_dll_directory(str(bin_dir))
                os.environ["PATH"] = str(bin_dir) + os.pathsep + os.environ.get("PATH", "")


def get_stt():
    global _stt
    with _stt_lock:
        if _stt is None:
            from faster_whisper import WhisperModel

            _add_cuda_dll_dirs()
            try:
                _stt = WhisperModel(WHISPER_MODEL, device=WHISPER_DEVICE,
                                    device_index=WHISPER_DEVICE_INDEX, compute_type=WHISPER_COMPUTE)
                log.info("Whisper %s loaded on %s:%d", WHISPER_MODEL, WHISPER_DEVICE, WHISPER_DEVICE_INDEX)
            except Exception as exc:  # GPU libraries missing or card not supported yet
                log.warning("Whisper on %s failed (%s); falling back to CPU int8", WHISPER_DEVICE, exc)
                _stt = WhisperModel(WHISPER_MODEL, device="cpu", compute_type="int8")
        return _stt


def get_tts():
    global _tts
    with _tts_lock:
        if _tts is None:
            from piper import PiperVoice

            if not Path(PIPER_VOICE).exists():
                raise RuntimeError(f"Piper voice not found: {PIPER_VOICE}")
            _tts = PiperVoice.load(PIPER_VOICE)
            log.info("Piper voice loaded: %s", PIPER_VOICE)
        return _tts


# ------------------------------------------------------------------ helpers
def pcm16_to_float(pcm: bytes) -> np.ndarray:
    if len(pcm) % 2:
        pcm = pcm[:-1]
    return np.frombuffer(pcm, dtype="<i2").astype(np.float32) / 32768.0


def resample_int16(samples: np.ndarray, src_rate: int, dst_rate: int = SAMPLE_RATE) -> np.ndarray:
    if src_rate == dst_rate or samples.size == 0:
        return samples.astype(np.int16)
    duration = samples.size / src_rate
    n_out = int(round(duration * dst_rate))
    x_old = np.linspace(0.0, duration, num=samples.size, endpoint=False)
    x_new = np.linspace(0.0, duration, num=n_out, endpoint=False)
    return np.interp(x_new, x_old, samples.astype(np.float32)).astype(np.int16)


# Shown to Whisper as if it had just been said, so it expects her name. Without it, Whisper writes "For example" or
# "Proton" for "Cortana" in some voices. Given noise, a big model may repeat this back, so these are things nobody
# says, and talk() ignores them. Whisper's own "hotwords" option is no use here: it makes Whisper leave the name out.
WAKE_HINT = "Cortana, count the paper boats. Cortana, describe the purple teapot."


def transcribe(audio: np.ndarray, hint: str | None = None) -> str:
    if audio.size < SAMPLE_RATE // 4:
        return ""
    model = get_stt()
    segments, _info = model.transcribe(audio, language=WHISPER_LANGUAGE, beam_size=1, vad_filter=True,
                                       initial_prompt=hint, without_timestamps=hint is not None)
    return " ".join(s.text.strip() for s in segments).strip()


def wav_bytes_to_float(data: bytes) -> np.ndarray:
    with wave.open(io.BytesIO(data)) as w:
        if w.getsampwidth() != 2:
            raise HTTPException(400, "Send 16-bit WAV")
        frames = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2")
        if w.getnchannels() > 1:
            frames = frames.reshape(-1, w.getnchannels()).mean(axis=1).astype(np.int16)
        frames = resample_int16(frames, w.getframerate())
    return frames.astype(np.float32) / 32768.0


_THINK = re.compile(r"<think>.*?(?:</think>|\Z)", re.S | re.I)   # \Z: cut off before it finished
_THINK_NO_OPEN = re.compile(r"\A.*</think>", re.S | re.I)        # some templates drop the opening tag
_MARKDOWN = re.compile(r"[*_`#>]+")


def clean_reply(text: str) -> str:
    text = _THINK.sub("", text)
    text = _THINK_NO_OPEN.sub("", text)
    text = _MARKDOWN.sub("", text)
    return re.sub(r"\s+", " ", text).strip()


# A question to the user at the end of a finished answer: "What do you need?", "Would you like me to...?" Models add
# these even when told not to. A question that is the whole reply stays, and so does one the user asked for.
_CLOSING_QUESTION = re.compile(
    r"(?<=[.!?])\s+[^.!?]*\b(?:you|your|yourself|help|assist|(?:any|some)thing else|what else|what's next|"
    r"want me to|need me to|shall i|should i)\b[^.!?]*\?$", re.I)
_WANTS_A_QUESTION = re.compile(r"\b(?:riddle|joke|quiz|trivia|ask me|questions?)\b", re.I)
_READ_OUT_NOTE = re.compile(r"^\s*[\[(](?:Now|Cortana)\b[^\])]*[\])]\s*", re.I)      # see with_note()


def tidy_answer(reply: str, asked: str) -> str:
    reply = _READ_OUT_NOTE.sub("", reply)
    return reply if _WANTS_A_QUESTION.search(asked) else _CLOSING_QUESTION.sub("", reply)


# Her name as Whisper writes it, including the misspellings it makes for clipped or quiet speech.
_NAME = r"[ckgq]ou?r[td][aeo]n+[ae](?:'?s|d|h)?"
_WAKE = re.compile(rf"\b{_NAME}\b(?:\W+{_NAME}\b)*[\s,.!?:;-]*", re.I)


def after_wake_word(transcript: str) -> str | None:
    """What was said after "Cortana": "" if nothing was, None if her name isn't there."""
    match = _WAKE.search(transcript)
    if match is None:
        return None
    command = transcript[match.end():].strip()
    # Whisper sometimes writes a short clip twice: "Cortana, lights off. Cortana, lights off. Cortana, li"
    first, *rest = [part.strip() for part in _WAKE.split(command)]
    plain = [re.sub(r"\W+", " ", part).lower().strip() for part in (first, *rest)]
    repeats = [part for part in plain[1:] if part]
    return first if repeats and all(plain[0].startswith(part) for part in repeats) else command


def is_hint(command: str) -> bool:
    """Whether Whisper only repeated WAKE_HINT, which means it heard noise."""
    def plain(text):
        return re.sub(r"\W+", " ", text).lower().strip()
    phrases = [plain(part) for part in _WAKE.split(WAKE_HINT) if part]
    said = [plain(part) for part in _WAKE.split(command) if part]
    return bool(said) and all(part in phrases for part in said)


def synthesize(text: str) -> bytes:
    """Returns raw PCM16 mono at 16 kHz."""
    voice = get_tts()
    try:  # piper-tts 1.3+: synthesize() yields AudioChunk objects
        chunks = list(voice.synthesize(text))
        rate = chunks[0].sample_rate if chunks else voice.config.sample_rate
        pcm = b"".join(c.audio_int16_bytes for c in chunks)
    except TypeError:  # piper-tts 1.2: synthesize() wants a wav file; use the raw stream instead
        rate = voice.config.sample_rate
        pcm = b"".join(voice.synthesize_stream_raw(text))
    samples = np.frombuffer(pcm, dtype="<i2")
    return resample_int16(samples, rate).tobytes()


def pcm_to_wav(pcm: bytes, rate: int = SAMPLE_RATE) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(pcm)
    return buf.getvalue()


# ---------------------------------------------------------- conversation
_history: dict[str, deque] = defaultdict(lambda: deque(maxlen=MAX_TURNS * 2))
_audio: dict[str, tuple[float, bytes]] = {}
_lists = cortana_todo.Lists()
_state_lock = threading.Lock()


def weather_words(header: str) -> str:
    """The T-Deck's forecast (see WeatherToJson in the firmware) in words, without days that have passed. "" if there
    is none or it is too old to use."""
    if not header or len(header) > 1000:
        return ""
    def words(condition):
        if not re.fullmatch(r"[A-Za-z /]{1,40}", condition):
            raise ValueError("not a weather condition")
        return condition.lower()
    try:
        sent = json.loads(header)
        there = timezone(timedelta(seconds=int(sent["utc"])))
        measured = datetime.fromisoformat(sent["at"]).replace(tzinfo=there)
        now = datetime.now(there)
        temperature, condition = sent["now"]
        parts = []
        if -timedelta(minutes=30) < now - measured < timedelta(hours=2):
            parts.append(f"Weather now: {temperature:.0f} F, {words(condition)}.")
        last = None
        for date, high, low, rain, wind, condition in sent["days"]:
            day = datetime.fromisoformat(date).date()
            ahead = (day - now.date()).days
            if ahead < 0:
                continue
            name = "Today" if ahead == 0 else f"Tomorrow ({day:%A})" if ahead == 1 else f"{day:%A}"
            parts.append(f"{name}: {words(condition)}, high {high:.0f}, low {low:.0f}, {rain:.0f}% chance of rain, "
                         f"wind {wind:.0f} mph.")
            last = "today" if ahead == 0 else "tomorrow" if ahead == 1 else f"{day:%A}"
        return " ".join([*parts, f"No forecast after {last}."]) if last else ""
    except (ValueError, TypeError, KeyError, OverflowError) as problem:
        log.warning("Couldn't read the T-Deck's weather: %s", problem)
        return ""


def system_message(weather: str = "") -> dict:
    prompt = SYSTEM_PROMPT
    for name, words in (_WITH_WEATHER if weather else _WITHOUT_WEATHER).items():
        prompt = prompt.replace(name, words)
    if cortana_memory.enabled():
        prompt += MEMORY_PROMPT
    return {"role": "system", "content": prompt + (f"\nYou are talking with {USER_NAME}." if USER_NAME else "")}


def with_note(text: str, history: list[dict], weather: str = "", todo: str = "", now: datetime | None = None,
              memory: str = "") -> str:
    """The user's words after a note with the time, the weather and what they said before. Small models get these
    wrong when they are further away, such as in the system message. The note isn't kept in the conversation."""
    def day(moment):
        return f"{moment:%A, %B} {moment.day}, {moment.year}"
    now = now or datetime.now()
    note = f"Now: {now:%I:%M %p}, {day(now)}. Tomorrow: {day(now + timedelta(days=1))}.".replace("Now: 0", "Now: ")
    if weather:
        note += f" {weather}"
    if todo:
        note += f" {todo}"
    if memory:
        note += f" {memory}"
    told = [turn["content"] for turn in history if turn["role"] == "user" and not turn["content"].endswith("?")][-6:]
    if told:
        note += " Earlier I told you: " + " ".join(told)
    return f"({note}) {text}"


NO_ANSWER = "Sorry, I didn't come up with an answer that time. Please ask me again."


def remember(device: str, text: str, reply: str) -> None:
    with _state_lock:
        _history[device].append({"role": "user", "content": text})
        _history[device].append({"role": "assistant", "content": reply})


async def ask_llm(device: str, text: str, weather: str = "", todo: str = "", now: datetime | None = None) -> str:
    with _state_lock:
        history = list(_history[device])
    memory = await cortana_memory.look_up(text) if cortana_memory.worth_a_look(text) else ""
    messages = [system_message(weather), *history,
                {"role": "user", "content": with_note(text, history, weather, todo, now, memory)}]
    payload = {
        "model": LLM_MODEL,
        "messages": messages,
        "temperature": LLM_TEMPERATURE,
        "max_tokens": LLM_MAX_TOKENS,
        "stream": False,
    }
    if LLM_REASONING_EFFORT:
        payload["reasoning_effort"] = LLM_REASONING_EFFORT
    headers = {"Authorization": f"Bearer {LLM_API_KEY}"}
    try:
        async with httpx.AsyncClient(timeout=120) as client:
            r = await client.post(f"{LLM_BASE_URL}/chat/completions", json=payload, headers=headers)
            if r.status_code == 400 and payload.pop("reasoning_effort", None):
                log.warning("LLM server refused the request; retrying without reasoning_effort")
                r = await client.post(f"{LLM_BASE_URL}/chat/completions", json=payload, headers=headers)
    except httpx.HTTPError as exc:
        log.error("LLM server unreachable at %s: %s", LLM_BASE_URL, exc)
        raise HTTPException(502, "LLM server is not running") from exc
    if r.status_code != 200:
        log.error("LLM error %s: %s", r.status_code, r.text[:500])
        raise HTTPException(502, f"LLM error {r.status_code}")
    choice = r.json()["choices"][0]
    reply = tidy_answer(clean_reply(choice["message"].get("content") or ""), text)
    if not reply:   # say so out loud, and keep the failed turn out of the conversation
        log.warning("%s gave no answer (finish_reason=%s). If this keeps happening, raise LLM_MAX_TOKENS "
                    "or use a model that doesn't think first.", LLM_MODEL, choice.get("finish_reason"))
        return NO_ANSWER
    remember(device, text, reply)
    return reply


def ask_list(device: str, text: str, todo: cortana_todo.Todo | None) -> tuple[str, list[dict]] | None:
    """Reminders and the to-do list, without the language model. None if the text is about something else."""
    try:
        done = _lists.handle(device, text, todo) if todo and text else None
    except Exception:
        log.exception("Couldn't handle a to-do command")
        done = "Negative. Something went wrong with the list. Nothing changed.", []
    if done:
        remember(device, text, done[0])
    return done


async def ask_memory(device: str, text: str) -> str | None:
    """"Remember that ...", without the language model. None if the text is about something else."""
    if not cortana_memory.enabled():
        return None
    if cortana_memory.wants_to_forget(text):
        reply = "Negative. I can't delete memories. You can do that in Hindsight on your PC."
    elif fact := cortana_memory.fact_to_save(text):
        if await cortana_memory.save(fact, datetime.now()):
            reply = f"Copy that. I'll remember: {cortana_todo.lower_first(cortana_todo.to_you(fact))}."
        else:
            reply = "Negative. I can't reach my memory, so that wasn't saved."
    else:
        return None
    remember(device, text, reply)
    return reply


def store_audio(pcm: bytes) -> str:
    now = time.time()
    audio_id = secrets.token_urlsafe(12)
    with _state_lock:
        for key in [k for k, (t, _) in _audio.items() if now - t > AUDIO_TTL_SECONDS]:
            del _audio[key]
        _audio[audio_id] = (now, pcm)
    return audio_id


async def answer(device: str, text: str, speak: bool, transcript: str | None = None, weather: str = "",
                 todo: str = "") -> dict:
    items = cortana_todo.parse_todo(todo, datetime.now())
    if done := ask_list(device, cortana_memory.as_reminder(text), items):
        reply, actions = done
    elif saved := await ask_memory(device, text):
        reply, actions = saved, []
    elif sales := await cortana_sales.answer(text, datetime.now()):
        remember(device, text, sales)
        reply, actions = sales, []
    else:
        words = items.in_words() if items and cortana_todo.about_list(text) else ""
        reply = await ask_llm(device, text, weather_words(weather), words, items and items.now) if text else ""
        actions = []
    result = {"transcript": transcript if transcript is not None else text, "reply": reply, "audio": ""}
    if actions:
        result["todo"] = actions
    if speak and reply:
        try:
            pcm = await run_in_threadpool(synthesize, reply)
            result["audio"] = f"/v1/cortana/audio/{store_audio(pcm)}"
        except Exception as exc:  # text still works if the voice is missing
            log.error("TTS failed: %s", exc)
    log.info("[%s] heard=%r reply=%r", device, result["transcript"], reply)
    return result


# ------------------------------------------------------------------ the app
app = FastAPI(title="Cortana bridge", version="0.1")


def require_token(authorization: str = Header(default="")) -> None:
    expected = f"Bearer {TOKEN}"
    if not TOKEN or not hmac.compare_digest(authorization.encode(), expected.encode()):
        raise HTTPException(401, "Bad or missing token")


def device_id(x_cortana_device: str = Header(default="default")) -> str:
    return re.sub(r"[^A-Za-z0-9_-]", "", x_cortana_device)[:32] or "default"


class AskBody(BaseModel):
    text: str
    speak: bool = True


class SayBody(BaseModel):
    text: str


class SpeechBody(BaseModel):
    input: str
    model: str | None = None
    voice: str | None = None


@app.get("/health")
def health():
    return {"ok": True, "llm": LLM_MODEL, "llm_url": LLM_BASE_URL, "whisper": WHISPER_MODEL}


@app.post("/v1/cortana/talk", dependencies=[Depends(require_token)])
async def talk(request: Request, device: str = Depends(device_id), x_cortana_wake: str = Header(default=""),
               x_cortana_weather: str = Header(default=""), x_cortana_todo: str = Header(default="")):
    body = await request.body()
    if len(body) > MAX_UPLOAD_BYTES:
        raise HTTPException(413, "Recording too long")
    wake = x_cortana_wake == "1"
    transcript = await run_in_threadpool(transcribe, pcm16_to_float(body), WAKE_HINT if wake else None)
    if wake:
        # The T-Deck's own detector is small and gets fooled now and then. This is the second opinion.
        command = after_wake_word(transcript)
        if command is None or is_hint(command):
            log.info("[%s] false trigger ignored", device)   # what was overheard isn't logged or kept
            return {"wake": False, "transcript": "", "reply": "", "audio": ""}
        if not command:
            return {"wake": True, "only_wake": True, "transcript": "", "reply": "", "audio": ""}
        transcript = command[0].upper() + command[1:]
    if not transcript:
        return {"transcript": "", "reply": "", "audio": ""}
    return await answer(device, transcript, speak=True, transcript=transcript, weather=x_cortana_weather,
                        todo=x_cortana_todo)


@app.post("/v1/cortana/ask", dependencies=[Depends(require_token)])
async def ask(body: AskBody, device: str = Depends(device_id), x_cortana_weather: str = Header(default=""),
              x_cortana_todo: str = Header(default="")):
    return await answer(device, body.text.strip()[:2000], speak=body.speak, weather=x_cortana_weather, todo=x_cortana_todo)


@app.post("/v1/cortana/say", dependencies=[Depends(require_token)])
def say(body: SayBody):
    text = cortana_todo.to_you(clean_reply(body.text)[:300])
    return {"audio": f"/v1/cortana/audio/{store_audio(synthesize(text))}" if text else ""}


@app.post("/v1/cortana/reset", dependencies=[Depends(require_token)])
def reset(device: str = Depends(device_id)):
    with _state_lock:
        _history.pop(device, None)
    return {"ok": True}


@app.get("/v1/cortana/audio/{audio_id}", dependencies=[Depends(require_token)])
def get_audio(audio_id: str):
    with _state_lock:
        item = _audio.pop(audio_id, None)
    if item is None:
        raise HTTPException(404, "Audio expired")
    return Response(content=item[1], media_type="application/octet-stream")


@app.post("/v1/audio/transcriptions", dependencies=[Depends(require_token)])
async def openai_transcriptions(file: UploadFile = File(...)):
    data = await file.read()
    if len(data) > 25 * 1024 * 1024:
        raise HTTPException(413, "File too large")
    audio = wav_bytes_to_float(data) if data[:4] == b"RIFF" else pcm16_to_float(data)
    return {"text": await run_in_threadpool(transcribe, audio)}


@app.post("/v1/audio/speech", dependencies=[Depends(require_token)])
def openai_speech(body: SpeechBody):
    return Response(content=pcm_to_wav(synthesize(clean_reply(body.input)[:4000])), media_type="audio/wav")


@app.exception_handler(HTTPException)
async def http_error(_request, exc: HTTPException):
    return JSONResponse({"error": exc.detail}, status_code=exc.status_code)


def main() -> None:
    if len(TOKEN) < 16 or TOKEN.startswith("change-me"):
        sys.exit("Set CORTANA_TOKEN in .env to a long random string (16+ characters) first.")
    import uvicorn

    if os.getenv("CORTANA_PRELOAD", "1") == "1":
        threading.Thread(target=lambda: (get_stt(), get_tts()), daemon=True).start()
    uvicorn.run(app, host=HOST, port=PORT, log_level="info")


if __name__ == "__main__":
    main()
