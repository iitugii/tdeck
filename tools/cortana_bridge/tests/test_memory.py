"""Long-term memory, with a made-up memory server."""
import json
import os
import sys
from datetime import datetime

os.environ.setdefault("CORTANA_TOKEN", "test-token-1234567890")
os.environ["MEMORY_URL"] = os.environ["SALES_SITES"] = ""
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import httpx
import pytest
from fastapi.testclient import TestClient
import cortana_bridge as cb
import cortana_memory as m

c = TestClient(cb.app)
H = {"Authorization": "Bearer test-token-1234567890", "X-Cortana-Device": "memory-test"}
TODO = {"X-Cortana-Todo": '{"now":"2026-12-31T18:22","items":[]}'}

@pytest.fixture
def server(monkeypatch, tmp_path):
    """Records what is sent. `facts` is what the memory finds; `down` makes it fail."""
    state = {"facts": [], "down": False, "recalls": [], "saves": [], "llm": [], "keys": []}
    def handler(req):
        body = json.loads(req.content)
        if "memories" in req.url.path:
            if state["down"]:
                raise httpx.ConnectError("down")
            state["keys"].append(req.headers.get("authorization"))
            if req.url.path.endswith("/recall"):
                state["recalls"].append(body["query"])
                return httpx.Response(200, json={"results": [{"text": t, "scores": {"reranker": s}} for t, s in state["facts"]]})
            state["saves"].append(body)
            return httpx.Response(200, json={"success": True})
        state["llm"].append(body["messages"])
        return httpx.Response(200, json={"choices": [{"message": {"content": "Fine."}}]})
    from httpx._client import AsyncClient
    monkeypatch.setattr(httpx, "AsyncClient", lambda **kw: AsyncClient(transport=httpx.MockTransport(handler), **kw))
    (tmp_path / "keys.env").write_text("OTHER=1\nHINDSIGHT_API_TENANT_API_KEY=abc\n")
    monkeypatch.setattr(m, "URL", "http://memory/v1/default/banks/main")
    monkeypatch.setattr(m, "KEY_FILE", str(tmp_path / "keys.env"))
    c.post("/v1/cortana/reset", headers=H)
    return state

def ask(text, **headers):
    return c.post("/v1/cortana/ask", json={"text": text, "speak": False}, headers={**H, **headers}).json()

def test_facts_reach_the_model(server):
    server["facts"] = [("The user's goal is a reef tank. | Involving: user", .99), ("User's goal is a reef tank.", .98), ("The sky is green.", .02)]
    ask("What is my goal?")
    note = server["llm"][0][-1]["content"]
    assert "From my long-term memory: The user's goal is a reef tank. Earlier" in note or "From my long-term memory: The user's goal is a reef tank.)" in note
    assert "sky" not in note and "Involving" not in note and server["keys"] == ["Bearer abc"]
    assert "I don't have that in memory" in server["llm"][0][0]["content"]

def test_nothing_found_or_down(server):
    ask("What's my dog's name?")
    assert "From my long-term memory" not in server["llm"][0][-1]["content"]
    server["down"] = True
    assert ask("What's my cat's name?")["reply"] == "Fine." and m.UNREACHABLE in server["llm"][1][-1]["content"]

@pytest.mark.parametrize("text", ["What time is it?", "What's the weather?", "Will it rain tomorrow?", "Hello.", "Thank you.", "Tell me a joke."])
def test_no_lookup_when_it_cant_help(server, text):
    ask(text)
    assert server["recalls"] == []

@pytest.mark.parametrize("text,fact", [
    ("Remember that my flight is at six.", "my flight is at six"), ("Please remember the alarm code box is behind the door", "the alarm code box is behind the door"),
    ("Can you remember that I like short answers?", "I like short answers"), ("Don't forget that Ana starts Monday.", "Ana starts Monday"),
    ("Make a note that the pump is loud.", "the pump is loud"), ("Save this to memory: the filter is size 12.", "the filter is size 12")])
def test_save(server, text, fact):
    r = ask(text)
    assert r["reply"].startswith("Copy that. I'll remember: ") and not server["llm"]
    item = server["saves"][0]["items"][0]
    assert item["content"].endswith(f": {fact}.") and item["tags"] == ["cortana"] and item["timestamp"]

@pytest.mark.parametrize("text", ["Do you remember my flight?", "Remember when we went fishing?", "Remember me?", "Save me a seat.", "Note the irony.",
                                  "Remember what I told you?", "Store hours are nine to five."])
def test_not_a_save(server, text):
    ask(text)
    assert server["saves"] == [] and server["llm"]

def test_failed_save_never_claims_success(server):
    server["down"] = True
    assert ask("Remember that my flight is at six.")["reply"] == "Negative. I can't reach my memory, so that wasn't saved."

def test_remember_to_is_a_reminder(server):
    r = ask("Remember to call the shop tomorrow at 5.", **TODO)
    assert r["todo"] == [{"do": "add", "text": "Call the shop", "at": "2027-01-01T17:00"}] and server["saves"] == []

def test_forget_is_refused(server):
    assert ask("Forget that my flight is at six.")["reply"].startswith("Negative. I can't delete") and not server["llm"]
    ask("Forget it.")
    assert server["llm"]

def test_off_without_settings():
    assert not m.enabled() and not m.worth_a_look("What is my goal?")
    assert "long-term" not in cb.system_message()["content"]
