"""Reminders and the to-do list: what the user said -> what the T-Deck should do, and what Cortana says.

The list lives on the T-Deck. It sends its open items with each question (X-Cortana-Todo) and carries out the
"todo" actions in the reply. This is fixed rules and no language model on purpose: a model may say "reminder set"
when nothing was, or get the time wrong. Cortana always says the time she understood, so a mistake is heard.

handle() returns None for anything that isn't about the list, and the language model answers as usual.
"""

import json
import re
import unicodedata
from datetime import date, datetime, timedelta

MAX_ITEMS = 30            # todoMaxItems in the firmware
MAX_TEXT = 63             # todoTextSize - 1
FORMAT = "%Y-%m-%dT%H:%M"

NUMBERS = {word: n for n, word in enumerate(
    "zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen "
    "seventeen eighteen nineteen twenty".split())} | {"thirty": 30, "forty": 40, "fifty": 50, "a": 1, "an": 1,
                                                      "a couple of": 2, "a couple": 2, "forty five": 45,
                                                      "forty-five": 45, "ninety": 90}
DAYS = "monday tuesday wednesday thursday friday saturday sunday".split()
MONTHS = "january february march april may june july august september october november december".split()

_N = r"(?:\d+(?:\.\d+)?|a couple(?: of)?|" + "|".join(sorted((w for w in NUMBERS if " " not in w), key=len, reverse=True)) + ")"
_HOUR = "(?:" + "|".join(list(NUMBERS)[1:13]) + ")"
_MIN = r"(?:oh[ -]five|five|ten|fifteen|twenty|twenty[ -]five|thirty|thirty[ -]five|forty|forty[ -]five|fifty|fifty[ -]five)"
_AP = r"(?:a\.? ?m\b\.?|p\.? ?m\b\.?)"
_DAY = "(?:" + "|".join(DAYS) + ")"
_MONTH = "(?:" + "|".join(f"{m[:3]}(?:{m[3:]})?" if len(m) > 3 else m for m in MONTHS) + r"|sept)\.?"
_ORD = r"\d{1,2}(?:st|nd|rd|th)"
_PRE = r"(?:(?:at|by|around|about|for|on|@) )?"


class Problem(Exception):
    """What was said can't be done. The message is what Cortana says."""


# ------------------------------------------------------------------------------------------------ times
# Each pattern gives one part of a time: "days" (a date), "clock" (hour, minute, am/pm/None), "part" (of the day)
# or "exact" (a moment). They are tried in this order.
PATTERNS = [(kind, re.compile(pattern, re.I)) for kind, pattern in [
    ("half_hour", r"\bin (?:about )?(?:half an hour|a half hour|a half an hour)\b"),
    ("relative", rf"\bin (?:about |another )?(?P<n>{_N}) (?P<unit>second|sec|minute|min|hour|hr|day|week|month)s?"
                 rf"(?: and (?:(?P<half>a half)|(?P<m>{_N}) (?:minute|min)s?))?(?: from now)?\b"),
    ("relative", rf"\b(?P<n>{_N}) (?P<unit>second|sec|minute|min|hour|hr|day|week|month)s?"
                 rf"(?: and (?:(?P<half>a half)|(?P<m>{_N}) (?:minute|min)s?))? from now\b"),
    ("noon", rf"\b{_PRE}(?P<word>noon|midday|midnight)\b"),
    ("past", rf"\b{_PRE}(?:a )?(?P<how>half|quarter|{_MIN}|\d\d?)(?: minutes?)? (?P<side>past|after|to|till|before) "
             rf"(?P<h>\d\d?|{_HOUR})(?: o'?clock)?(?: ?(?P<ap>{_AP}))?(?! ?(?:minute|hour|day|%))"),
    ("clock", rf"\b{_PRE}(?P<h>\d\d?)(?:[:.](?P<m>[0-5]\d))? ?(?P<ap>{_AP})"),
    ("clock", rf"\b{_PRE}(?P<h>[01]?\d|2[0-3]):(?P<m>[0-5]\d)(?: hours)?\b"),
    ("clock", rf"\b(?:at |by |around |for )(?P<h>[01]\d|2[0-3])(?P<m>[0-5]\d)(?: hours)?\b"),
    ("clock", rf"\b{_PRE}(?P<h>[01]\d|2[0-3])(?P<m>[0-5]\d) hours\b"),
    ("clock", rf"\b{_PRE}(?P<h>\d\d?|{_HOUR}) o'?clock(?: ?(?P<ap>{_AP}))?"),
    ("clock", rf"\b{_PRE}(?P<h>{_HOUR})(?:[ -](?P<m>{_MIN}))? (?P<ap>{_AP})"),
    ("clock", rf"\b(?:at|by|around) (?P<h>{_HOUR})(?:[ -](?P<m>{_MIN}))?\b(?! ?(?:percent|dollars|\w+ street|\w+ avenue))"),
    ("clock", r"\b(?:at|by|around) (?P<h>\d\d?)\b(?! ?(?:%|percent|dollars|degrees|minutes?|hours?|days?|people|\d|(?-i:[A-Z][a-z])))"),
    ("part", r"\b(?:in the|(?:later )?this|during the) (?P<part>morning|afternoon|evening)\b"),
    ("part", r"\bat (?P<part>night)\b"),
    ("after_tomorrow", r"\b(?:on )?(?:the )?day after tomorrow\b"),
    ("tomorrow", r"\b(?:for |by |on )?tomorrow(?: (?P<part>morning|afternoon|evening|night))?\b"),
    ("today", r"\b(?:for |by |later )?(?P<word>today|tonight)\b"),
    ("weekday", rf"\b(?:(?:on|by|for) )?(?:(?P<which>this|next|this coming) )?(?P<day>{_DAY})(?: (?P<part>morning|afternoon|evening|night))?\b"),
    ("next_week", r"\bnext week\b"),
    ("date", rf"\b(?:(?:on|by|for) )?(?P<month>{_MONTH}) (?:the )?(?P<d>\d{{1,2}})(?:st|nd|rd|th)?(?:,? (?P<year>20\d\d))?\b"),
    ("date", rf"\b(?:(?:on|by|for) )?the (?P<d>\d{{1,2}})(?:st|nd|rd|th)(?: of (?P<month>{_MONTH}))?\b"),
    ("date", r"\b(?:(?:on|by|for) )?(?P<mon>1[0-2]|0?[1-9])/(?P<d>3[01]|[12]\d|0?[1-9])(?:/(?P<year>20\d\d|\d\d))?\b"),
]]


def number(word: str) -> float:
    word = re.sub(r"\s+of$", "", word.lower().strip())
    if word in NUMBERS:
        return NUMBERS[word]
    parts = re.split(r"[ -]", word)
    if len(parts) == 2 and parts[0] == "oh":
        return NUMBERS[parts[1]]
    if len(parts) == 2 and all(p in NUMBERS for p in parts):
        return NUMBERS[parts[0]] + NUMBERS[parts[1]]
    return float(word)


class When:
    """The parts of a time found so far."""

    def __init__(self):
        self.day = self.clock = self.part = self.exact = None

    def __bool__(self):
        return any(x is not None for x in (self.day, self.clock, self.part, self.exact))

    def add(self, kind, m, now) -> bool:
        """Adds one match. False if that part is already known, so the words belong to the item."""
        g = m.groupdict()
        today = now.date()
        day = clock = part = exact = None
        if kind == "half_hour":
            exact = now + timedelta(minutes=30)
        elif kind == "relative":
            n, unit = number(g["n"]), g["unit"].lower()
            minutes = {"sec": 1 / 60, "min": 1, "hou": 60, "hr": 60}.get(unit[:3] if unit != "hr" else "hr")
            if minutes:
                exact = now + timedelta(minutes=n * minutes + (30 if g["half"] and minutes == 60 else 0) +
                                        (number(g["m"]) if g["m"] else 0))
            elif unit == "month":
                month = today.month - 1 + int(n)
                day = safe_date(today.year + month // 12, month % 12 + 1, min(today.day, 28))
            else:
                day = today + timedelta(days=round(n * (7 if unit == "week" else 1) + (3.5 if g["half"] else 0)))
        elif kind == "noon":
            clock = (12, 0, "pm") if g["word"].lower() != "midnight" else (0, 0, "midnight")
        elif kind == "past":
            hour = int(number(g["h"]))
            how = {"half": 30, "quarter": 15}.get(g["how"].lower()) or int(number(g["how"]))
            if g["side"].lower() in ("to", "till", "before"):
                hour, how = (hour - 1) or 12, 60 - how
            clock = (hour, how, half_of_day(g["ap"]))
        elif kind == "clock":
            hour, minute = int(number(g["h"])), int(number(g["m"])) if g.get("m") else 0
            half = half_of_day(g.get("ap"))
            if hour > 23 or minute > 59 or (half and not 1 <= hour <= 12):
                raise Problem(f"Negative. I didn't get the time. {HOW}")
            if hour > 12 or hour == 0 or (len(g["h"]) == 2 and g["h"][0] == "0"):
                half = "24"
            clock = (hour, minute, half)
        elif kind == "part":
            part = g["part"].lower()
        elif kind == "after_tomorrow":
            day = today + timedelta(days=2)
        elif kind == "tomorrow":
            day, part = today + timedelta(days=1), (g["part"] or "").lower() or None
        elif kind == "today":
            day, part = today, "night" if g["word"].lower() == "tonight" else None
        elif kind == "weekday":
            ahead = (DAYS.index(g["day"].lower()) - today.weekday()) % 7 or 7
            if (g["which"] or "").lower() == "next" and ahead < 7 - today.weekday():
                ahead += 7                    # "next Friday" said on a Monday is not this week's
            day, part = today + timedelta(days=ahead), (g["part"] or "").lower() or None
        elif kind == "next_week":
            day = today + timedelta(days=7 - today.weekday())
        elif kind == "date":
            month = int(g["mon"]) if g.get("mon") else None
            if g.get("month"):
                month = next(i for i, name in enumerate(MONTHS, 1) if name.startswith(g["month"].lower()[:3]))
            day = coming_date(today, month, int(g["d"]), g.get("year"))
        if (day and (self.day or self.exact)) or (clock and (self.clock or self.exact)) or \
                (part and self.part) or (exact and self):
            return False
        self.day, self.clock = self.day or day, self.clock or clock
        self.part, self.exact = self.part or part, self.exact or exact
        return True

    def moment(self, now) -> datetime | None:
        if self.exact:
            # Never early: "in 20 minutes" said at 6:22:40 is 6:43, not 6:42.
            return (self.exact + timedelta(seconds=59)).replace(second=0, microsecond=0)
        if not self:
            return None
        if self.clock is None:
            hour = {"morning": 9, "afternoon": 15, "evening": 18, "night": 20}.get(self.part, 9)
            when = datetime.combine(self.day or now.date(), datetime.min.time()).replace(hour=hour)
            if when <= now and self.day in (None, now.date()):
                if self.part == "morning" and self.day is None:
                    return when + timedelta(days=1)       # "in the morning" said in the evening
                raise Problem("Negative. That's too late for today. Say it again with a time.")
            return when
        hour, minute, half = self.clock
        if half == "midnight":                             # the end of the day that was named
            return datetime.combine((self.day or now.date()) + timedelta(days=1), datetime.min.time())
        if half is None and self.part:
            half = "am" if self.part == "morning" or (self.part == "night" and hour in (12, 1, 2, 3)) else "pm"
            if self.part == "night" and half == "am":      # "tonight at 1" is after midnight
                self.day = (self.day or now.date()) + timedelta(days=1)
        if half in ("am", "pm"):
            hour = hour % 12 + (12 if half == "pm" else 0)
        choices = [hour] if half else [hour % 12, hour % 12 + 12]
        day = self.day or now.date()
        options = [datetime.combine(day + timedelta(days=extra), datetime.min.time()).replace(hour=h, minute=minute)
                   for extra in ((0,) if self.day else (0, 1)) for h in choices]
        coming = [o for o in options if o > now]
        if not coming:
            raise Problem(f"Negative. {spoken_clock(options[-1])} has already passed today.")
        if half or len(coming) == 1:
            return coming[0]
        # 5 could be 5 AM or 5 PM. Take one very soon, else one in waking hours.
        if coming[0] - now <= timedelta(hours=4) and not self.day:
            return coming[0]
        awake = range(7, 19) if self.day and self.day != now.date() else range(7, 23)
        return next((o for o in coming if o.hour in awake), coming[0])


def half_of_day(ap):
    return None if not ap else "am" if ap.lower().startswith("a") else "pm"


def safe_date(year, month, day):
    try:
        return date(year, month, day)
    except ValueError:
        raise Problem("Negative. That date doesn't exist.") from None


def coming_date(today, month, day, year):
    if year:
        found = safe_date(int(year) + (2000 if len(str(year)) == 2 else 0), month, day)
        if found < today:
            raise Problem("Negative. That date has passed.")
        return found
    if month is None:                                      # "the 5th": this month or the next that has one
        for ahead in range(4):
            index = today.month - 1 + ahead
            try:
                found = date(today.year + index // 12, index % 12 + 1, day)
            except ValueError:
                continue
            if found >= today:
                return found
        raise Problem("Negative. That date doesn't exist.")
    found = safe_date(today.year, month, day) if (month, day) != (2, 29) else None
    if found is None or found < today:
        found = safe_date(today.year + 1, month, day)
    return found


_EDGE = " ,.;:!?-"


def take(text: str, when: When, now, where: str) -> str:
    """Takes the parts of a time off the "start" or "end" of the text, or from "anywhere". Returns the rest."""
    while True:
        text = text.strip(_EDGE)
        found = None
        for kind, pattern in PATTERNS:
            for m in pattern.finditer(text):
                at_edge = {"start": m.start() == 0, "end": not text[m.end():].strip(_EDGE), "anywhere": True}[where]
                # Of two that fit, the longer one is what was meant: "tomorrow morning", not "morning".
                if at_edge and (found is None or m.end() - m.start() > found[1].end() - found[1].start()):
                    found = (kind, m)
        if found is None or not when.add(*found, now):
            return text
        m = found[1]
        text = f"{text[:m.start()].rstrip(_EDGE)} {text[m.end():].lstrip(_EDGE)}"


def spoken_clock(moment) -> str:
    if (moment.hour, moment.minute) in ((0, 0), (12, 0)):
        return "midnight" if moment.hour == 0 else "noon"
    return f"{moment.hour % 12 or 12}{f':{moment.minute:02d}' if moment.minute else ''} {'AM' if moment.hour < 12 else 'PM'}"


def spoken(moment, now) -> str:
    days = (moment.date() - now.date()).days
    if (moment.hour, moment.minute) == (0, 0) and days == 1:
        return "midnight tonight"
    if days == 0:
        day = "tonight" if moment.hour >= 18 else "today"
    elif days == 1:
        day = "tomorrow"
    elif 1 < days < 7:
        day = f"{moment:%A}"
    else:
        day = f"{moment:%B} {moment.day}" + (f", {moment.year}" if moment.year != now.year and days > 300 else "")
    return f"{spoken_clock(moment)} {day}"


def spoken_past(moment) -> str:
    return f"{moment:%A}, {moment:%B} {moment.day}"


# ------------------------------------------------------------------------------------------------ the list
class Item:
    def __init__(self, number, text, due=None):
        self.id, self.text, self.due = int(number), str(text), datetime.strptime(due, FORMAT) if due else None


class Todo:
    """The T-Deck's open items, as sent in X-Cortana-Todo:
    {"now":"2026-12-31T18:22","ringing":4,"items":[[4,"Call the shop","2026-12-31T18:20"],[5,"Milk"]]}"""

    def __init__(self, header: str, pc_now: datetime):
        sent = json.loads(header)
        self.items = [Item(*entry) for entry in sent["items"]][:MAX_ITEMS]
        self.ringing = next((i for i in self.items if i.id == sent.get("ringing")), None)
        self.now = datetime.strptime(sent["now"], FORMAT) if sent.get("now") else pc_now
        # The T-Deck sends whole minutes. Its own seconds are close enough to the PC's.
        self.now = self.now.replace(second=pc_now.second, tzinfo=None)

    def in_words(self) -> str:
        if not self.items:
            return "My to-do list is empty."
        return "My to-do list: " + "; ".join(self.describe(i) for i in self.items) + "."

    def describe(self, item) -> str:
        text = item.text.rstrip(".")
        if item.due is None:
            return text
        if item.due < self.now:
            today = item.due.date() == self.now.date()
            return f"{text}, overdue since {spoken_clock(item.due) if today else spoken_past(item.due)}"
        return f"{text}, {spoken(item.due, self.now)}"


def parse_todo(header: str, pc_now: datetime) -> Todo | None:
    if not header or len(header) > 8000:
        return None
    try:
        return Todo(header, pc_now)
    except (ValueError, TypeError, KeyError, AttributeError):
        return None


# ------------------------------------------------------------------------------------------------ commands
_LIST = r"(?:(?:my|the|our|a|this) )?(?:[\w-]+ )?(?:to[- ]?do(?:s)?(?: list)?|list|reminders|tasks|task list)"
_ABOUT_LIST = re.compile(r"\bremind(?:er|ers|ed)?\b|\bto[- ]?dos?\b(?! with)|\b(?:my|the|our) (?:[\w-]+ )?(?:list|tasks)\b", re.I)
_POLITE = re.compile(r"^(?:(?:hey|okay|ok|so|and|please|also|cortana|alright|now|yes|yeah|um|uh)[, ]+|"
                     r"(?:can|could|would|will) you (?:please )?|i (?:want|need|would like|'d like) you to |i'd like you to |go ahead and )+", re.I)
_THANKS = re.compile(r"[,.]? *(?:please|thanks|thank you|for me|okay|ok)[.!]*$", re.I)
_REPEATS = re.compile(rf"\b(?:every|each) (?:other )?(?:day|morning|afternoon|evening|night|week|weekday|weekend|month|year|hour|"
                      rf"{_N} (?:minutes?|hours?|days?|weeks?)|{_DAY})s?\b|\b(?:daily|weekly|monthly|hourly)\b|\bon {_DAY}s\b", re.I)
_REMIND = re.compile(
    r"\b(?:remind me|(?:set|create|make|add|give me|schedule|i need|put in)(?: up)? (?:a |an |another |me a |the )?(?:new )?reminder|"
    r"new reminder|(?:don't|do not) let me forget)\b", re.I)
_ADD = [re.compile(p, re.I) for p in [
    rf"^(?:add|put|include|stick|throw|write|get) (?P<what>.+?) (?:to|on|onto|in|into) {_LIST}(?P<tail>(?: (?:for|by|at|on|in|tomorrow|today|tonight|this|next) ?.*)?)$",
    rf"^(?:add|put|write)(?: this)? (?:to|on|onto|in) {_LIST}[:,]?(?: to)? (?P<what>.+?)(?P<tail>)$",
    r"^(?:add|create|make|new|set)(?: a| an| another)?(?: new)? (?:to[- ]?do|task)(?: item)?(?: called| named| saying)?[:,]?(?: to| for)? (?P<what>.+?)(?P<tail>)$",
]]
_WHAT_TO_DO = (r"^what (?:do|did) i (?:have|need) to do(?: (?:today|tonight|tomorrow|now|next|this|on|for)\b.*)?$|"
               r"^what(?:'s| is) left(?: to do| on my list)?(?: (?:today|tonight|tomorrow|this|on|for)\b.*)?$")
_READ = re.compile(
    rf"^(?:what(?:'s| is| are|s)|read|show|list|tell me|give me|check|do (?:i|you|we) have|is there|are there|anything|how many|what do i have|any)\b.*"
    rf"\b(?:to[- ]?dos?|list|reminders?|tasks?)\b|{_WHAT_TO_DO}|"
    rf"^(?:my )?(?:to[- ]?do list|reminders)$", re.I)
_WHOLE = r"(?:everything|all(?: of)?(?: (?:my|the|those|these))?(?: (?:to[- ]?dos?|reminders|items|tasks|things))?|it all|them all)"
_CLEAR = re.compile(rf"^(?:clear|empty|wipe|erase|reset)(?: out| off)?(?: (?:all|everything)(?: of| from| on| off)?)? {_LIST}$|"
                    rf"^(?:delete|remove|clear|cancel|erase) {_WHOLE}(?: (?:from|on|off|in) {_LIST})?$|"
                    rf"^(?:delete|remove|erase) (?:my |the )?(?:whole |entire )?(?:to[- ]?do )?list$", re.I)
_CLEAR_DONE = re.compile(r"^(?:clear|remove|delete|clean up)(?: out| off)? (?:all )?(?:my |the |of the )?(?:done|completed|finished|checked)\b.*", re.I)
_DONE = [re.compile(p, re.I) for p in [
    r"^(?:mark|set|check|count)(?: off)? (?P<what>.+?) (?:as |is )?(?:done|complete|completed|finished|off)(?: (?:on|from|off) .*list)?$",
    r"^(?:check|cross|tick|scratch|strike)(?: off)? (?P<what>.+?)(?: off)?(?: (?:of|from|on|off) .*list)?$",
    r"^complete (?P<what>.+)$",
    rf"^(?:i(?:'ve| have)? (?:finished|completed|did|done)|i'm (?:done|finished) with) (?P<what>.+?)(?:,? (?:on|from|off) {_LIST})$",
    rf"^(?P<what>.+?) (?:is|are) (?:done|finished|complete)$",
]]
_REMOVE = re.compile(rf"^(?:remove|delete|take|erase|drop|cancel|get rid of|forget(?: about)?) (?P<what>.+?)(?P<where> (?:off of|off|from|on) {_LIST})?$", re.I)
_REMINDER_WORDS = re.compile(r"\b(?:my |the |that |this )?reminders?\b(?: (?:to|about|for|at|of))?", re.I)
_SNOOZE = re.compile(r"^snooze\b(?: (?:it|that|this|the reminder|my reminder|the alarm))?", re.I)
_IT = re.compile(r"^(?:it|that|this|that one|this one|the last one|the last|the reminder|that reminder|this reminder|my reminder)$", re.I)
_DONE_ALONE = re.compile(r"^(?:done|it's done|that's done|all done|i did(?: it| that)?|i already did(?: it| that)?|finished|completed|"
                         r"dismiss(?: it| that)?)$", re.I)
_CONFIRM = re.compile(r"^(?:confirm(?:ed)?|yes|yes,? (?:clear|delete|do) (?:it|them|that)(?: all)?|do it|clear it|affirmative)$", re.I)
_LEADS_TO_ITEM = re.compile(r"^(?:(?:to|about|that|of|for|called|named|saying|again)\b[ ,]*)+", re.I)
# "Add" is short and Whisper often hears something else: "I'm setting up the model to my to-do list". Nobody says that
# for another reason, so it's an add, unless it tells what already happened ("I already added milk to my list").
_MY_LIST = r"(?:my|the|our) (?:[\w-]+ )?(?:to[- ]?dos?(?: list)?|list|tasks|task list)"
_ADD_MISHEARD = re.compile(
    rf"^(?:(?:i|we) (?:need|want|have|would like) to add |(?:i'd like to|let's|let me|i'll) add |"
    rf"(?:(?:i'm|i am|i'd|at|ad|ed|had|hat|out|adding) )*)(?P<what>.+?) (?:to|onto) {_MY_LIST}$", re.I)
_NOT_AN_ADD = re.compile(r"\b(?:added|already|moved|went|go|goes|going|got|get|back|access|link|changes?|listen(?:ing)?|"
                         r"not|don't|didn't|can't|couldn't|never)\b", re.I)
_ENDS_WITH_LIST = re.compile(rf"\b(?:to|on|onto|in|into) {_MY_LIST}$", re.I)
_ADD_ALONE = re.compile(r"^add (?P<what>(?!.* (?:to|into|in) )[^\d+]+)$", re.I)      # "add milk", but not "add 5 and 7"
_QUESTION = re.compile(r"^(?:did|do|does|have|has|had|will|would|should|when|why|how|what|who|where|which|is|are|was|were)\b", re.I)
_REMIND_ME_WHAT = re.compile(r"^remind me (?:again )?(?:of )?(?:what|who|whose|where|why|how|which)\b", re.I)
_WHEN_I = re.compile(r"\bremind me\b.*\b(?:when|once|after|before|as soon as|next time) (?:i|i'm|we|we're)\b", re.I)
_DONT = re.compile(r"\b(?:(?:don't|do not|stop|quit|no longer) remind(?:ing)?|(?:don't|do not) (?:set|add|create|make))\b", re.I)
_COMMAND = re.compile(r"^(?:remind|set|create|make|add|put|remove|delete|cancel|mark|check|cross|clear|snooze|new|take|schedule|"
                      r"don't let|do not let)\b", re.I)


def about_list(text: str) -> bool:
    return bool(_ABOUT_LIST.search(text))


HOW = 'Say it like: "remind me at 5 PM to call the shop".'


def clean(text: str) -> str:
    text = re.sub(r"\s+", " ", text.replace("’", "'")).strip(" .!?,")
    text = _POLITE.sub("", text)
    text = re.sub(r"^market (?=(?:is|as) )", "mark it ", text, flags=re.I)      # how Whisper may hear it
    while (shorter := _THANKS.sub("", text)) != text:
        text = shorter
    return text.strip(" .!?,")


def item_text(text: str) -> str:
    """What the T-Deck can store and show: plain letters, one line, not too long."""
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = re.sub(r"\s+", " ", text.replace('"', "'").replace("\\", "/")).strip(_EDGE)
    if len(text) > MAX_TEXT:
        text = text[:MAX_TEXT - 2].rsplit(" ", 1)[0].rstrip(_EDGE) + ".."
    return text[:1].upper() + text[1:]


def to_you(text: str) -> str:
    """The user's words as Cortana says them back: "my wife" -> "your wife"."""
    swaps = {"my": "your", "me": "you", "i": "you", "i'm": "you're", "mine": "yours", "myself": "yourself",
             "i've": "you've", "i'll": "you'll", "our": "your"}
    said = re.sub(r"[A-Za-z']+", lambda m: swaps.get(m.group(0).lower(), m.group(0)), text)
    return said[:1].upper() + said[1:]


_SMALL = set("a an the to my your our of for on in at and is was be i it that this with about from do off item one thing".split())


def key_words(text: str) -> set[str]:
    words = re.findall(r"[a-z0-9]+", unicodedata.normalize("NFKD", text.lower()).encode("ascii", "ignore").decode())
    def stem(word):
        for end in ("ing", "ed", "es", "s"):
            if word.endswith(end) and len(word) - len(end) >= 3:
                return word[:-len(end)]
        return word
    return {stem(w) for w in words if w not in _SMALL}


class Lists:
    """Answers about the list. Remembers a little per T-Deck: what "it" is, and a "clear" waiting for a yes."""

    def __init__(self):
        self.last: dict[str, str] = {}
        self.clearing: dict[str, datetime] = {}

    def handle(self, device: str, text: str, todo: Todo) -> tuple[str, list[dict]] | None:
        said = clean(text)
        waiting = self.clearing.pop(device, None)
        try:
            if waiting and _CONFIRM.match(said) and timedelta(0) <= todo.now - waiting < timedelta(minutes=2):
                return f"Copy that. List cleared, {count(len(todo.items), 'item')} removed.", [{"do": "clear"}]
            return self.understand(device, said, todo)
        except Problem as problem:
            return str(problem), []

    def understand(self, device, said, todo):
        on_list = about_list(said)
        if m := _SNOOZE.match(said):
            return self.snooze(said[m.end():], todo)
        if todo.ringing and _DONE_ALONE.match(said):
            return self.finish("done", [todo.ringing], device, todo)
        if _CLEAR_DONE.match(said) and (on_list or re.search(r"\b(?:items|tasks|things|ones)\b", said)):
            return "Copy that. Finished items cleared.", [{"do": "clear_done"}]
        if _CLEAR.match(said) and (on_list or _WHOLE and re.search(r"\b(?:everything|all)\b", said) and todo.items):
            if not todo.items:
                return "Your list is already clear.", []
            self.clearing[device] = todo.now
            return f"That removes {count(len(todo.items), 'item')}. Say confirm to clear the list.", []
        # "What should I put on my list for the party?" is for the language model, not a request to read the list.
        if re.match(_WHAT_TO_DO, said, re.I) or on_list and _READ.match(said) and \
                not re.search(r"\b(?:should|could|can|would|when|why|tell me about)\b", said, re.I):
            return self.read(said, todo)
        if _DONT.search(said):
            raise Problem('Negative. To drop one, say it like: "cancel my reminder to call the shop".')
        if _REMIND_ME_WHAT.match(said) or _QUESTION.match(said) and \
                not (said.lower().startswith("had ") and _ADD_MISHEARD.match(said)):
            return None
        if _WHEN_I.search(said):
            raise Problem(f"Negative. I can only remind you at a set time. {HOW}")
        if m := _REMIND.search(said):
            return self.remind(device, said[:m.start()], said[m.end():], said, todo)
        for pattern in _ADD:
            if m := pattern.match(said):
                return self.add(device, m["what"], m["tail"], said, todo)
        if m := _ADD_ALONE.match(said):
            return self.add(device, m["what"], "", said, todo)
        for pattern in _DONE:
            if (m := pattern.match(said)) and (found := self.find(device, m["what"], todo, sure=on_list)):
                return self.finish("done", found, device, todo)
        if m := _REMOVE.match(said):
            if found := self.find(device, m["what"], todo, sure=on_list):
                return self.finish("remove", found, device, todo)
        if (m := _ADD_MISHEARD.match(said)) and not _NOT_AN_ADD.search(said):
            return self.add(device, m["what"], "", said, todo)
        if _ENDS_WITH_LIST.search(said):        # the language model would say "Copy that" and nothing would happen
            return 'Negative. I didn\'t get that, so your list is unchanged. Say it like: "add milk to my list".', []
        if on_list and _COMMAND.match(said):
            return f"Negative. I didn't get that. {HOW}", []
        return None

    # -- adding
    def remind(self, device, before, after, said, todo):
        self.refuse_repeats(said)
        when = When()
        take(before, when, todo.now, "start")
        rest = take(re.sub(r"^ ?(?:for|to be|on)(?= )", lambda m: "" if m.group(0).strip() != "for" else " for", after), when, todo.now, "start")
        if not when and re.match(r"^for ", rest, re.I):
            rest = take(rest[4:], when, todo.now, "start")
        what = _LEADS_TO_ITEM.sub("", rest).strip(_EDGE)
        return self.store(device, [what], when, said, todo)

    def add(self, device, what, tail, said, todo):
        self.refuse_repeats(said)
        when = When()
        if tail:
            if take(tail, when, todo.now, "start"):
                raise Problem(f"Negative. I didn't get the time. {HOW}")
        what = re.sub(r"^(?:to |a reminder to |an item (?:for|called) )", "", what, flags=re.I)
        items = [part for part in re.split(r"\s*,\s*(?:and\s+)?", what) if part.strip(_EDGE)]
        return self.store(device, items, when, said, todo, look=len(items) == 1 and not when)

    def store(self, device, items, when, said, todo, look=True):
        now = todo.now
        if look and len(items) == 1:
            # "Remind me tomorrow to call Mom at 5": the rest of the time is at the end.
            rest = take(items[0], when, now, "end")
            if not when:
                rest = take(items[0], when, now, "anywhere") if re.search(r"\d|\bnoon\b|\bin (?:a|an|half|one|two|three|five|ten)\b", items[0]) else rest
            items = [rest]
        items = [t for t in (item_text(_LEADS_TO_ITEM.sub("", i) if look else i) for i in items) if t]
        due = when.moment(now)
        if not items:
            if due is None:
                raise Problem(f"Negative. I didn't get what to remind you about. {HOW}")
            raise Problem(f"Negative. I got the time, but not what it's for. {HOW}")
        if len(todo.items) + len(items) > MAX_ITEMS:
            raise Problem(f"Negative. Your list is full at {MAX_ITEMS} items. Clear some first.")
        self.last[device] = items[-1]
        actions = [{"do": "add", "text": t, **({"at": due.strftime(FORMAT)} if due else {})} for t in items]
        names = join([to_you(t) for t in items])
        if due:
            return f"Copy that. {names}, {spoken(due, now)}.", actions
        if re.search(r"\bremind", said, re.I):
            return f"Copy that. On your list, with no time set: {lower_first(names)}.", actions
        return f"Copy that. On your list: {lower_first(names)}.", actions

    @staticmethod
    def refuse_repeats(said):
        if _REPEATS.search(said):
            raise Problem("Negative. I can't repeat reminders yet. Give me one date and time.")

    # -- finding items
    def find(self, device, what, todo, sure):
        """The items that are meant. None if this doesn't look like it's about the list at all."""
        what = what.strip(_EDGE)
        if re.fullmatch(_WHOLE, what, re.I) and (sure or todo.items):
            return todo.items
        if _IT.match(what):
            if todo.ringing:
                return [todo.ringing]
            last = [i for i in todo.items if i.text == self.last.get(device)]
            if last or sure:
                return last[-1:] or self.none_found(todo)
            return None
        when = When()
        by_time = take(_REMINDER_WORDS.sub(" ", what), when, todo.now, "anywhere")
        wanted = key_words(_REMINDER_WORDS.sub(" ", what))
        scores = [(len(wanted & key_words(i.text)) / len(wanted), i) for i in todo.items] if wanted else []
        best = max((s for s, _ in scores), default=0)
        if best < 0.5 and when.clock and not key_words(by_time):
            hour, minute, half = when.clock
            same = [i for i in todo.items if i.due and i.due.minute == minute and
                    (i.due.hour % 12 == hour % 12 if half is None else i.due.hour == (hour % 12 + 12 * (half == "pm") if half in ("am", "pm") else hour))
                    and (when.day is None or i.due.date() == when.day)]
            if same:
                return same if len(same) == 1 else self.which(same)
        found = [i for s, i in scores if s == best] if best >= 0.5 else []
        if len(found) > 1:
            exact = [i for i in found if key_words(i.text) == wanted]
            found = exact[:1] if exact else self.which(found)
        if found or not sure:
            return found or None
        return self.none_found(todo)

    @staticmethod
    def which(found):
        raise Problem(f"Negative. That fits {count(len(found), 'item')}: {join([to_you(i.text) for i in found[:3]])}. Say which one.")

    @staticmethod
    def none_found(todo):
        raise Problem("Negative. That isn't on your list." if todo.items else "Negative. Your list is empty.")

    def finish(self, do, found, device, todo):
        if len(found) > 1 and do == "remove":
            self.clearing[device] = todo.now
            return f"That removes {count(len(found), 'item')}. Say confirm to clear the list.", []
        word = "done" if do == "done" else "removed"
        names = to_you(found[0].text) if len(found) == 1 else f"All {len(found)} items"
        return f"Copy that. {names}, {word}.", [{"do": do, "id": i.id} for i in found]

    def snooze(self, rest, todo):
        if not todo.ringing:
            raise Problem("Negative. No reminder is going off.")
        when = When()
        rest = re.sub(r"^\s*(?:for|until|till|to)\s+", "", rest)
        rest = re.sub(rf"^({_N}) (?:more )?(minutes?|mins?|hours?|days?)\b", r"in \1 \2", rest.strip(), flags=re.I)
        rest = re.sub(r"^half an hour", "in half an hour", rest)
        rest = re.sub(rf"^(\d\d?|{_HOUR})$", r"at \1", rest)
        if take(rest, when, todo.now, "start"):
            raise Problem('Negative. I didn\'t get the time. Say it like: "snooze for 20 minutes".')
        due = when.moment(todo.now) or (todo.now + timedelta(minutes=10, seconds=59)).replace(second=0)
        return (f"Copy that. {to_you(todo.ringing.text)}, again at {spoken(due, todo.now)}.",
                [{"do": "snooze", "id": todo.ringing.id, "at": due.strftime(FORMAT)}])

    # -- reading
    def read(self, said, todo):
        when = When()
        take(said, when, todo.now, "anywhere")
        items, day = todo.items, when.day
        if not items:
            return "Your list is clear.", []
        if day:
            name = "today" if day == todo.now.date() else "tomorrow" if (day - todo.now.date()).days == 1 else f"{day:%A}"
            dated = [i for i in items if i.due and (i.due.date() == day or name == "today" and i.due < todo.now)]
            undated = sum(i.due is None for i in items)
            extra = f" {count(undated, 'item').capitalize()} with no date." if undated else ""
            if not dated:
                return f"Nothing set for {name}.{extra}", []
            return f"{count(len(dated), 'item').capitalize()} for {name}. {self.sentences(dated, todo)}{extra}", []
        return f"{count(len(items), 'item').capitalize()}. {self.sentences(items, todo)}", []

    @staticmethod
    def sentences(items, todo):
        shown = " ".join(f"{to_you(todo.describe(i))}." for i in items[:5])
        return shown + (f" And {len(items) - 5} more on the screen." if len(items) > 5 else "")


def count(n: int, thing: str) -> str:
    word = next((w for w, value in NUMBERS.items() if value == n and w not in ("a", "an")), str(n)) if n <= 12 else str(n)
    return f"{word} {thing}{'' if n == 1 else 's'}"


_NAMES = re.compile(r"^(?:mom|dad|mother|father|grandma|grandpa|pops)\b", re.I)


def lower_first(text: str) -> str:
    return text[:1].lower() + text[1:] if text[1:2].islower() and not _NAMES.match(text) else text


def join(parts: list[str]) -> str:
    parts = [parts[0], *map(lower_first, parts[1:])]
    return parts[0] if len(parts) == 1 else ", ".join(parts[:-1]) + " and " + parts[-1]
