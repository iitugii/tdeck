"""Sales from a made-up dashboard. Today is Thursday, Dec 31, 2026."""
import asyncio
import os
import sys
from datetime import date, datetime

os.environ["SALES_SITES"] = os.environ["MEMORY_URL"] = ""
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import httpx
import pytest
from httpx._client import AsyncClient
import cortana_sales as s

NOW = datetime(2026, 12, 31, 19, 0)
def row(day, sold, clients, cash):
    return {"day": day, "soldTotal": sold, "clientCount": clients, "cashTotal": cash, "serviceCount": 9}
DATA = {("north", 12): [row("2026-12-31", 1240.4, 23, 310), row("2026-12-30", 900, 12, 100.5), row("2026-12-28", 100, 1, 1), row("2026-12-24", 50, 2, 0)],
        ("north", 11): [row("2026-11-30", 70, 3, 7)], ("south", 12): [row("2026-12-31", 500, 8, 0)]}

@pytest.fixture(autouse=True)
def dashboard(monkeypatch):
    asked = []
    def handler(req):
        asked.append(req)
        name = req.url.host.split(".")[0]
        if name == "north" and req.headers.get("x-auth-token") != "pw":
            return httpx.Response(401, json={})
        if name == "down":
            raise httpx.ConnectError("down")
        return httpx.Response(200, json={"data": DATA.get((name, int(req.url.params["month"])), []), "counted": {}})
    monkeypatch.setattr(httpx, "AsyncClient", lambda **kw: AsyncClient(transport=httpx.MockTransport(handler), **kw))
    monkeypatch.setattr(s, "SITES", s.read_sites("Oaks=https://north.example.com; Mason=https://south.example.com;Bad=http://x.example.com"))
    monkeypatch.setenv("SALES_PASSWORD_OAKS", "pw")
    return asked

def ask(text):
    return asyncio.run(s.answer(text, NOW))

@pytest.mark.parametrize("said,reply", [
    ("What is the day's sales in Oaks?", "Oaks today so far: 1,240 dollars in sales, 23 clients and 310 dollars in cash."),
    ("What are the sales today in Twin Oaks?", "Oaks today so far: 1,240 dollars in sales, 23 clients and 310 dollars in cash."),
    ("How much did Oak's make yesterday?", "Oaks yesterday: 900 dollars in sales, 12 clients and 101 dollars in cash."),
    ("How many clients did Oaks have on Wednesday?", "Oaks on Wednesday: 12 clients."),
    ("How much cash did we collect today at Oaks?", "Oaks today so far: 310 dollars in cash."),
    ("Oaks sales on December 28th", "Oaks on December 28: 100 dollars in sales, 1 client and 1 dollar in cash."),
    ("What are the sales this week in Oaks?", "Oaks this week so far: 2,240 dollars in sales, 36 clients and 412 dollars in cash."),
    ("What were the sales last month in Oaks?", "Oaks in November: 70 dollars in sales, 3 clients and 7 dollars in cash."),
    ("What are Mason's sales on Tuesday?", "Mason on Tuesday: nothing recorded."),
    ("How many customers today?", "Oaks today so far: 23 clients. Mason today so far: 8 clients.")])
def test_sales(said, reply):
    assert ask(said) == reply

@pytest.mark.parametrize("said", ["What time is it?", "How do I make bread?", "What's on my list today?", "How many people live in Mason, Missouri?", "How do I get more clients?",
    "Remind me to count the cash today.", "I need cash for Oaks.", "What is the capital of France?", "How do I make pasta for the day?", "Where is Oaks?"])
def test_other_questions(said, dashboard):
    assert ask(said) is None and dashboard == []

def test_refusals(monkeypatch):
    assert ask("What were the sales in Oaks last year?").startswith("Negative. I can only read")
    monkeypatch.setenv("SALES_PASSWORD_OAKS", "old")
    assert "is wrong" in ask("What are the sales in Oaks?")
    monkeypatch.delenv("SALES_PASSWORD_OAKS")
    both = ask("What are the sales today?")
    assert "I don't have one yet" in both and "Mason today so far: 500 dollars" in both
    monkeypatch.setitem(s.SITES, "Mason", "https://down.example.com")
    assert ask("What are the sales in Mason?") == "Negative. I can't reach the Mason dashboard right now."

def test_only_reads_and_keeps_passwords_apart(dashboard):
    ask("What are the sales today?")
    assert {r.method for r in dashboard} == {"GET"} and "Bad" not in s.SITES
    assert [r.headers.get("x-auth-token") for r in dashboard] == ["pw", None]

def test_week_across_two_months():
    assert s.period("sales last week", date(2026, 12, 3)) == (date(2026, 11, 22), date(2026, 11, 28), "last week")
    assert s.period("sales this week", date(2026, 12, 1))[0] == date(2026, 11, 29)
