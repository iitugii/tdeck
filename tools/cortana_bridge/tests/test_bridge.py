import os, sys, json, io, wave
os.environ["CORTANA_TOKEN"]="test-token-1234567890"
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import numpy as np, httpx, pytest
import cortana_bridge as cb
from fastapi.testclient import TestClient

seen = {}
def handler(req):
    body = json.loads(req.content); seen["payload"]=body
    return httpx.Response(200, json={"choices":[{"message":{"content":"<think>hmm</think>**Sure.** It's *sunny*."}}]})
real = httpx.AsyncClient
cb.httpx.AsyncClient = lambda **kw: real(transport=httpx.MockTransport(handler), **kw)
cb.transcribe = lambda audio: "what's the weather" if audio.size else ""
cb.synthesize = lambda text: (np.arange(16000, dtype=np.int16)).tobytes()
c = TestClient(cb.app)
H={"Authorization":"Bearer test-token-1234567890","X-Cortana-Device":"tdeck-abc123"}

def test_auth():
    assert c.post("/v1/cortana/ask", json={"text":"hi"}).status_code==401
    assert c.post("/v1/cortana/ask", json={"text":"hi"}, headers={"Authorization":"Bearer nope"}).status_code==401
    assert c.get("/health").json()["ok"]

def test_talk_and_audio():
    pcm = (np.zeros(16000, dtype=np.int16)).tobytes()
    r = c.post("/v1/cortana/talk", content=pcm, headers={**H,"Content-Type":"audio/l16; rate=16000; channels=1"})
    j = r.json(); assert r.status_code==200, j
    assert j["transcript"]=="what's the weather" and j["reply"]=="Sure. It's sunny.", j
    a = c.get(j["audio"], headers=H); assert a.status_code==200 and len(a.content)==32000
    assert a.headers["content-length"]=="32000"
    assert c.get(j["audio"], headers=H).status_code==404   # one-shot
    assert seen["payload"]["model"]==cb.LLM_MODEL and seen["payload"]["messages"][0]["role"]=="system"

def test_history_and_reset():
    c.post("/v1/cortana/reset", headers=H)
    c.post("/v1/cortana/ask", json={"text":"one","speak":False}, headers=H)
    c.post("/v1/cortana/ask", json={"text":"two","speak":False}, headers=H)
    msgs = seen["payload"]["messages"]; assert [m["content"] for m in msgs[1:]]==["one","Sure. It's sunny.","two"]
    c.post("/v1/cortana/reset", headers=H)
    c.post("/v1/cortana/ask", json={"text":"three","speak":False}, headers=H)
    assert len(seen["payload"]["messages"])==2

def use_llm(monkeypatch, handler):
    monkeypatch.setattr(cb.httpx, "AsyncClient", lambda **kw: real(transport=httpx.MockTransport(handler), **kw))

def llm_says(content, finish="stop"):
    return lambda req: httpx.Response(200, json={"choices":[{"message":{"content":content},"finish_reason":finish}]})

@pytest.mark.parametrize("content", ["", None, "<think>The user wants", "<think>hmm</think>"])
def test_blank_answer_is_spoken_and_not_remembered(monkeypatch, content):
    c.post("/v1/cortana/reset", headers=H)
    use_llm(monkeypatch, llm_says(content, "length"))
    j = c.post("/v1/cortana/ask", json={"text":"hi"}, headers=H).json()
    assert j["reply"]==cb.NO_ANSWER and j["audio"]
    assert not cb._history["tdeck-abc123"]

def test_think_without_opening_tag():
    assert cb.clean_reply("let me see</think>It's four.")=="It's four."

def test_thinking_is_turned_off_with_room_to_spare():
    c.post("/v1/cortana/ask", json={"text":"hi","speak":False}, headers=H)
    assert seen["payload"]["reasoning_effort"]=="none" and seen["payload"]["max_tokens"]>=1024

def test_server_that_refuses_reasoning_effort(monkeypatch):
    def picky(req):
        if "reasoning_effort" in json.loads(req.content): return httpx.Response(400, json={"error":"unknown field"})
        return llm_says("Hello.")(req)
    use_llm(monkeypatch, picky)
    r = c.post("/v1/cortana/ask", json={"text":"hi","speak":False}, headers=H)
    assert r.status_code==200 and r.json()["reply"]=="Hello."

def test_empty_and_big():
    assert c.post("/v1/cortana/talk", content=b"", headers=H).json()["reply"]==""
    assert c.post("/v1/cortana/talk", content=b"\0"*(3*1024*1024), headers=H).status_code==413

def test_openai_endpoints():
    buf=io.BytesIO(); w=wave.open(buf,"wb"); w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100); w.writeframes(b"\0\0"*2*44100); w.close()
    r=c.post("/v1/audio/transcriptions", files={"file":("a.wav",buf.getvalue(),"audio/wav")}, headers=H)
    assert r.json()=={"text":"what's the weather"}
    r=c.post("/v1/audio/speech", json={"input":"hello"}, headers=H); assert r.content[:4]==b"RIFF"

def test_resample():
    out=cb.resample_int16(np.ones(22050,dtype=np.int16)*100, 22050); assert out.size==16000 and out[5]==100

def test_llm_down():
    cb.httpx.AsyncClient = lambda **kw: real(transport=httpx.MockTransport(lambda r: (_ for _ in ()).throw(httpx.ConnectError("x"))), **kw)
    r=c.post("/v1/cortana/ask", json={"text":"hi"}, headers=H); assert r.status_code==502 and "not running" in r.json()["error"]
