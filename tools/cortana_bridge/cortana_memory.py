"""Long-term memory: looks things up in a Hindsight server, and saves what the user asks Cortana to remember.

Optional. It is on when MEMORY_URL is set (see .env.example). Saving is fixed rules and no language model, like the
to-do list: a model may say "saved" when nothing was.
"""

import logging
import os
import re
from datetime import datetime
from pathlib import Path

import httpx

log = logging.getLogger("cortana")

URL = os.getenv("MEMORY_URL", "").rstrip("/")          # http://127.0.0.1:8888/v1/default/banks/main
KEY = os.getenv("MEMORY_KEY", "")
# Or read the key from the memory server's own settings, so there is only one copy of it.
KEY_FILE = os.getenv("MEMORY_KEY_FILE", "")
KEY_NAME = os.getenv("MEMORY_KEY_NAME", "HINDSIGHT_API_TENANT_API_KEY")
# The reranker's score, 0 to 1. Real matches are mostly above 0.7 and unrelated facts below 0.1.
MIN_SCORE = float(os.getenv("MEMORY_MIN_SCORE", "0.3"))
MAX_FACTS = 8
MAX_FACT_TEXT = 300
LOOKUP_SECONDS = 6          # she answers without it rather than keep the user waiting

UNREACHABLE = "(My long-term memory can't be reached right now.)"

_SKIP = re.compile(
    r"^(?:what(?:'s| is) the (?:time|date|weather|temperature)|what (?:time|day|date) is it|(?:hi|hello|hey|good (?:morning|afternoon|evening|night)|"
    r"thanks?|thank you|okay|ok|yes|no|never ?mind|stop|goodbye|bye|copy that|roger)\b.{0,12}$|"
    r"(?:will|is) it (?:going to )?(?:rain|snow|be (?:hot|cold|sunny|windy))|tell me a (?:joke|riddle)|turn (?:on|off)\b)", re.I)
_SAVE = re.compile(
    r"^(?:(?:can|could|will|would) you )?(?:please )?(?:(?:always )?remember|don't forget|do not forget|make a (?:mental )?note|take a note|"
    r"note|save|store|keep in mind)(?P<link>(?: (?:that|this|of this|to (?:your )?memory|in (?:your )?memory))*)[:,]? (?P<what>.+)$", re.I)
_SAVE_NEEDS_LINK = re.compile(r"^(?:(?:can|could|will|would) you )?(?:please )?(?:note|save|store|take|make)\b", re.I)
_TO_DO = re.compile(r"^(?:please )?(?:remember|don't forget|do not forget) to (?P<what>.+)$", re.I)
_NOT_A_FACT = re.compile(r"^(?:when|what|where|who|how|why|which|if|me|it|that|this|us|him|her|them)\b(?! (?:is|are|was|were|has|have)\b)", re.I)
_FORGET = re.compile(r"^(?:please )?(?:forget|delete|erase|remove) (?:that (?:i|my|we|our|the)\b|what i (?:said|told)|(?:that|this|it|everything) from (?:your )?memory|"
                     r"your memory|that memory|the memory)", re.I)


def enabled() -> bool:
    return bool(URL)


def _headers() -> dict:
    key = KEY
    if not key and KEY_FILE:
        for line in Path(KEY_FILE).read_text(encoding="utf-8-sig").splitlines():
            name, _, value = line.partition("=")
            if name.strip() == KEY_NAME:
                key = value.strip().strip('"')
    return {"Authorization": f"Bearer {key}"} if key else {}


def worth_a_look(text: str) -> bool:
    return enabled() and len(text) > 3 and not _SKIP.match(text.strip(" .!?,"))


async def look_up(text: str) -> str:
    """Facts that fit the question, as one note for the model. "" if there are none."""
    try:
        async with httpx.AsyncClient(timeout=LOOKUP_SECONDS) as client:
            r = await client.post(f"{URL}/memories/recall", headers=_headers(),
                                  json={"query": text[:500], "budget": "low", "max_tokens": 1200})
        r.raise_for_status()
        found = r.json()["results"]
        facts = []
        for result in found:
            score = (result.get("scores") or {}).get("reranker")
            if score is None or score < MIN_SCORE:
                continue
            fact = re.sub(r"\s+", " ", result["text"].split(" | ")[0]).strip()[:MAX_FACT_TEXT]
            if _plain(fact) not in map(_plain, facts):
                facts.append(fact)
    except (httpx.HTTPError, OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        log.warning("Memory lookup failed: %s", type(exc).__name__)
        return UNREACHABLE
    log.info("Memory: %d of %d facts fit", len(facts), len(found))
    return "From my long-term memory: " + " ".join(f if f.endswith((".", "!", "?")) else f + "." for f in facts[:MAX_FACTS]) if facts else ""


def _plain(fact: str) -> str:
    """The same fact is often stored twice: "User's goal is" and "The user's goal is"."""
    return re.sub(r"^the ", "", re.sub(r"[^a-z0-9 ]", "", fact.lower()))


def as_reminder(text: str) -> str:
    """"Remember to call the shop at 5" is for the to-do list."""
    m = _TO_DO.match(text.strip())
    return f"Remind me to {m['what']}" if m else text


def fact_to_save(text: str) -> str | None:
    said = re.sub(r"\s+", " ", text.replace("’", "'")).strip()
    if said.endswith("?") and not re.match(r"^(?:can|could|will|would) you\b", said, re.I):
        return None
    m = _SAVE.match(said.rstrip(" ?"))
    if not m or _TO_DO.match(said) or _SAVE_NEEDS_LINK.match(said) and not m["link"] or _NOT_A_FACT.match(m["what"]):
        return None
    return m["what"].strip(" .,!")


def wants_to_forget(text: str) -> bool:
    return bool(_FORGET.match(text.strip()))


async def save(fact: str, now: datetime) -> bool:
    item = {"content": f"The user said on {now:%A, %B} {now.day}, {now.year}: {fact}.", "context": "The user asked Cortana to remember this",
            "timestamp": now.astimezone().isoformat(timespec="seconds"), "tags": ["cortana"]}
    try:
        async with httpx.AsyncClient(timeout=15) as client:
            r = await client.post(f"{URL}/memories", headers=_headers(), json={"items": [item], "async": True})
        r.raise_for_status()
        return True
    except (httpx.HTTPError, OSError) as exc:
        log.warning("Couldn't save to memory: %s", type(exc).__name__)
        return False
