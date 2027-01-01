"""The salon's daily sales, clients and cash, read from the dashboard's cash-out calendar.

Optional. It is on when SALES_SITES is set (see .env.example). She only reads: nothing here can change the dashboard.
Fixed rules and no language model, so a number is never made up.
"""

import logging
import os
import re
from datetime import date, datetime, timedelta

import httpx

log = logging.getLogger("cortana")

DAYS = "monday tuesday wednesday thursday friday saturday sunday".split()
MONTHS = "january february march april may june july august september october november december".split()


def read_sites(text: str) -> dict[str, str]:
    """"Oaks=https://...;Mason=https://..." Only https, because a password goes with it."""
    sites = {}
    for part in text.split(";"):
        name, _, url = part.partition("=")
        if name.strip() and url.strip().startswith("https://"):
            sites[name.strip()] = url.strip().rstrip("/")
    return sites


SITES = read_sites(os.getenv("SALES_SITES", ""))

_SALES = r"(?:sales?|sold|sell|revenue|made|make|making|take in|took in|brought in|total)"
_CLIENTS = r"(?:clients?|customers?)"
_CASH = r"cash"
_TOPIC = re.compile(rf"\b(?:{_SALES}|{_CLIENTS}|{_CASH})\b", re.I)
_CLEAR_TOPIC = re.compile(rf"\b(?:sales|revenue|{_CLIENTS}|cash)\b", re.I)
_ASKS = re.compile(r"^(?:(?:hey|okay|ok|so|and|please)[, ]+)*(?:what|how|did|tell me|give me|show me|read|check|get|do we|are|is|(?!(?:i|i'm|we|you|they|need|bring|add|put|remind|count|set|don't)\b)(?:\w+ ){0,3}(?:sales|clients|cash)\b)", re.I)
_BUSINESS = re.compile(r"\b(?:salons?|stores?|shops?|locations?|both|we|business)\b", re.I)
_WHEN = re.compile(r"\b(?:today|tonight|yesterday|so far|this week|this month|last month|last week|" + "|".join(DAYS) + r"|day)\b", re.I)
_NOT_LIVE = re.compile(r"\b(?:last year|this year|year|tomorrow|next|average|best|worst|compare[d]?|why|should|could|would|tax|increase|improve|more)\b", re.I)
_MONTH_DAY = re.compile(r"\b(" + "|".join(MONTHS) + r")(?: the)? (\d{1,2})(?:st|nd|rd|th)?\b", re.I)


class Problem(Exception):
    pass


def enabled() -> bool:
    return bool(SITES)


def which_sites(text: str) -> list[str]:
    def said(name):
        stem = re.escape(name[:-1] if name.endswith("s") else name)      # "Oak's", "Oak"
        return re.search(rf"\b{stem}(?:'?s)?\b", text, re.I)
    return [name for name in SITES if said(name)]


def about_sales(text: str) -> bool:
    if not enabled() or not _TOPIC.search(text) or not _ASKS.match(text.strip()):
        return False
    if which_sites(text):
        return bool(_CLEAR_TOPIC.search(text) or _WHEN.search(text) or _MONTH_DAY.search(text))
    return bool(_CLEAR_TOPIC.search(text) and _WHEN.search(text) or _BUSINESS.search(text) and _WHEN.search(text))


def period(text: str, today: date) -> tuple[date, date, str]:
    """First day, last day and how to say it."""
    said = text.lower()
    if _NOT_LIVE.search(said):
        raise Problem("Negative. I can only read sales for a day, a week or a month.")
    if m := _MONTH_DAY.search(said):
        try:
            day = date(today.year, MONTHS.index(m[1].lower()) + 1, int(m[2]))
            day = day if day <= today else day.replace(year=today.year - 1)
        except ValueError:
            raise Problem("Negative. That date doesn't exist.") from None
        return day, day, f"on {day:%B} {day.day}"
    sunday = today - timedelta(days=(today.weekday() + 1) % 7)       # the calendar's weeks start on Sunday
    if "day before yesterday" in said:
        day = today - timedelta(days=2)
        return day, day, f"on {day:%A}"
    if "yesterday" in said:
        day = today - timedelta(days=1)
        return day, day, "yesterday"
    if "last week" in said:
        return sunday - timedelta(days=7), sunday - timedelta(days=1), "last week"
    if "this week" in said or "the week" in said:
        return sunday, today, "this week so far"
    if "last month" in said:
        last = today.replace(day=1) - timedelta(days=1)
        return last.replace(day=1), last, f"in {last:%B}"
    if "this month" in said or "the month" in said:
        return today.replace(day=1), today, "this month so far"
    for number, name in enumerate(DAYS):
        if re.search(rf"\b{name}\b", said):
            day = today - timedelta(days=(today.weekday() - number) % 7)
            return day, day, "today so far" if day == today else f"on {name.capitalize()}"
    return today, today, "today so far"


async def _month(client: httpx.AsyncClient, site: str, year: int, month: int) -> dict:
    password = os.getenv(f"SALES_PASSWORD_{re.sub(r'[^A-Z0-9]', '_', site.upper())}", "").strip()
    try:
        r = await client.get(f"{SITES[site]}/cashout/data", params={"year": year, "month": month},
                             headers={"x-auth-token": password} if password else {})
        if r.status_code == 401:
            raise Problem(f"Negative. The {site} dashboard needs a password, and " +
                          ("the one I have is wrong." if password else "I don't have one yet."))
        r.raise_for_status()
        return r.json()
    except (httpx.HTTPError, ValueError) as exc:
        log.warning("Sales: %s didn't answer: %s", site, type(exc).__name__)
        raise Problem(f"Negative. I can't reach the {site} dashboard right now.") from None


async def totals(client: httpx.AsyncClient, site: str, first: date, last: date) -> dict[str, float]:
    result = {"sales": 0.0, "clients": 0, "cash": 0.0}
    for year, month in sorted({(first.year, first.month), (last.year, last.month)}):
        try:
            for row in (await _month(client, site, year, month))["data"]:
                if first <= date.fromisoformat(row["day"]) <= last:
                    result["sales"] += float(row["soldTotal"])
                    result["clients"] += int(row["clientCount"])
                    result["cash"] += float(row["cashTotal"])
        except (KeyError, TypeError, ValueError):
            raise Problem(f"Negative. I couldn't read the {site} dashboard's numbers.") from None
    return result


def money(amount: float) -> str:
    whole = int(amount + 0.5)
    return f"{whole:,} dollar{'' if whole == 1 else 's'}"


def words(site: str, when: str, found: dict, wanted: set[str]) -> str:
    if not any(found.values()):
        return f"{site} {when}: nothing recorded."
    parts = {"sales": f"{money(found['sales'])} in sales", "clients": f"{found['clients']:,} client{'' if found['clients'] == 1 else 's'}",
             "cash": f"{money(found['cash'])} in cash"}
    said = [parts[name] for name in ("sales", "clients", "cash") if name in wanted]
    return f"{site} {when}: " + (said[0] if len(said) == 1 else ", ".join(said[:-1]) + " and " + said[-1]) + "."


async def answer(text: str, now: datetime) -> str | None:
    """What to say, or None if this isn't about the salon's sales."""
    if not about_sales(text):
        return None
    wanted = {name for name, pattern in (("clients", _CLIENTS), ("cash", _CASH)) if re.search(rf"\b{pattern}\b", text, re.I)}
    if re.search(r"\b(?:sales|sold|revenue|total)\b", text, re.I):
        wanted = {"sales", "clients", "cash"} if not wanted else wanted | {"sales"}
    wanted = wanted or {"sales", "clients", "cash"}
    try:
        first, last, when = period(text, now.date())
    except Problem as problem:
        return str(problem)
    replies = []
    async with httpx.AsyncClient(timeout=12) as client:
        for site in which_sites(text) or list(SITES):
            try:
                replies.append(words(site, when, await totals(client, site, first, last), wanted))
            except Problem as problem:       # the other location's numbers are still worth hearing
                replies.append(str(problem))
    return " ".join(replies)
