"""Reminders: what is said on Thursday, Dec 31, 2026 at 6:22 PM -> what the T-Deck is told to do."""
import json
import os
import sys
from datetime import datetime

os.environ.setdefault("CORTANA_TOKEN", "test-token-1234567890")
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import pytest
import cortana_todo as t

NOW = datetime(2026, 12, 31, 18, 22, 40)
ITEMS = [[4, "Call the shop", "2026-12-31T18:20"], [5, "Milk"], [6, "Pay rent", "2027-01-01T09:00"], [7, "Call my wife", "2026-12-31T20:00"]]

def header(items=ITEMS, ringing=4, now="2026-12-31T18:22"):
    return json.dumps({"now": now, "ringing": ringing, "items": items})

def ask(text, lists=None, **kw):
    return (lists or t.Lists()).handle("d", text, t.parse_todo(header(**kw), NOW))

@pytest.mark.parametrize("said,text,at", [
    ("Remind me at 5 to call the shop.", "Call the shop", "2027-01-01T17:00"),
    ("Remind me at five to call the shop", "Call the shop", "2027-01-01T17:00"),
    ("Remind me at 10 to turn off the pump.", "Turn off the pump", "2026-12-31T22:00"),
    ("Remind me at 7 to take out the trash.", "Take out the trash", "2026-12-31T19:00"),
    ("Remind me to call the shop at 5 p.m. tomorrow.", "Call the shop", "2027-01-01T17:00"),
    ("Remind me in 20 minutes to check the oven.", "Check the oven", "2026-12-31T18:43"),
    ("Remind me in half an hour to check the oven.", "Check the oven", "2026-12-31T18:53"),
    ("Remind me to check the oven in an hour and a half.", "Check the oven", "2026-12-31T19:53"),
    ("Remind me in 1 hour and 15 minutes to leave.", "Leave", "2026-12-31T19:38"),
    ("Remind me in a couple of hours to check the copper level.", "Check the copper level", "2026-12-31T20:23"),
    ("In two hours, remind me to move the car.", "Move the car", "2026-12-31T20:23"),
    ("Tomorrow at 9, remind me to pay the electric bill.", "Pay the electric bill", "2027-01-01T09:00"),
    ("Remind me tomorrow morning to email the landlord.", "Email the landlord", "2027-01-01T09:00"),
    ("Remind me tomorrow to call Mom at 5.", "Call Mom", "2027-01-01T17:00"),
    ("Remind me on Friday at 3 to pick up my kids.", "Pick up my kids", "2027-01-01T15:00"),
    ("Remind me next Friday to pay the invoice.", "Pay the invoice", "2027-01-08T09:00"),
    ("Remind me next Monday to renew the insurance.", "Renew the insurance", "2027-01-04T09:00"),
    ("Remind me on January 12th at 10 a.m. about the appointment.", "The appointment", "2027-01-12T10:00"),
    ("Remind me on 1/15 to file taxes", "File taxes", "2027-01-15T09:00"),
    ("Remind me about Mom's birthday on the 5th", "Mom's birthday", "2027-01-05T09:00"),
    ("Remind me in three days to call the insurance.", "Call the insurance", "2027-01-03T09:00"),
    ("Remind me the day after tomorrow at 10 to test the tank.", "Test the tank", "2027-01-02T10:00"),
    ("Remind me at midnight to say happy new year.", "Say happy new year", "2027-01-01T00:00"),
    ("Remind me tomorrow at a quarter to six p.m. to close up.", "Close up", "2027-01-01T17:45"),
    ("Remind me to call Ana at half past nine tomorrow.", "Call Ana", "2027-01-01T09:30"),
    ("Remind me at five thirty p.m. tomorrow to close out the register.", "Close out the register", "2027-01-01T17:30"),
    ("Can you please remind me tonight to lock the salon? Thanks.", "Lock the salon", "2026-12-31T20:00"),
    ("Remind me to buy 2 gallons of milk at Publix at 6 pm", "Buy 2 gallons of milk at Publix", "2027-01-01T18:00"),
    ("Remind me to meet John at 5 Guys tomorrow at noon", "Meet John at 5 Guys", "2027-01-01T12:00"),
    ("Set a reminder for 1700 hours tomorrow to feed the fish.", "Feed the fish", "2027-01-01T17:00"),
    ("Set a reminder to feed the fish at 0600.", "Feed the fish", "2027-01-01T06:00"),
    ("Set a reminder for 8:30 tonight to take my medicine.", "Take my medicine", "2026-12-31T20:30"),
    ("Set a reminder for the dentist tomorrow at 3.", "The dentist", "2027-01-01T15:00"),
    ("Set a reminder: oil change tomorrow at 2:30 p.m.", "Oil change", "2027-01-01T14:30"),
    ("Create a reminder called oil change for Saturday at 8 a.m.", "Oil change", "2027-01-02T08:00"),
    ("Don't let me forget to call Ana tomorrow at 9", "Call Ana", "2027-01-01T09:00"),
    ("Put call the plumber on my to-do list for tomorrow at 10.", "Call the plumber", "2027-01-01T10:00"),
    ("Remind me to buy milk.", "Buy milk", None),
    ("Add milk to my list.", "Milk", None),
    ("Add milk.", "Milk", None),
    ("Add salt and pepper to the list", "Salt and pepper", None),
    ("Add to my list: buy frags for the reef", "Buy frags for the reef", None),
    ("Make a new to-do, clean the skimmer.", "Clean the skimmer", None),
    ("Remind me to call José about the “café” menu", "Call Jose about the cafe menu", None)])
def test_add(said, text, at):
    reply, actions = ask(said)
    assert actions == [{"do": "add", "text": text, **({"at": at} if at else {})}]
    assert reply.startswith("Copy that.")
    assert bool(at) == any(day in reply for day in ("today", "tonight", "tomorrow", "Saturday", "Sunday", "Monday", "Tuesday", "January"))

@pytest.mark.parametrize("said,text", [
    ("I'm setting up my local model to my to-do list.", "Setting up my local model"),      # heard on Dec 31, 2026
    ("At milk to my list.", "Milk"), ("Had call the plumber to my to-do list", "Call the plumber"),
    ("Setting up my local model to my to-do list", "Setting up my local model"),
    ("I need to add milk to my list.", "Milk"), ("I'm adding milk to my list.", "Milk"), ("Let's add milk to the list", "Milk")])
def test_add_when_add_was_misheard(said, text):
    assert ask(said)[1] == [{"do": "add", "text": text}]

@pytest.mark.parametrize("said", ["I already added milk to my list.", "I didn't get to my list.", "There's milk on my list.",
                                  "Let's go back to my to-do list."])
def test_never_sounds_like_it_was_added(said):
    reply, actions = ask(said)
    assert reply.startswith("Negative.") and "unchanged" in reply and actions == []

def test_add_says_what_and_when():
    assert ask("Remind me at 5 to call my wife")[0] == "Copy that. Call your wife, 5 PM tomorrow."
    assert ask("Add milk to my list")[0] == "Copy that. On your list: milk."
    assert ask("Remind me to buy milk")[0] == "Copy that. On your list, with no time set: buy milk."

def test_add_several():
    reply, actions = ask("Add milk, eggs, and bread to my shopping list.")
    assert [a["text"] for a in actions] == ["Milk", "Eggs", "Bread"] and reply == "Copy that. On your list: milk, eggs and bread."

@pytest.mark.parametrize("said,part", [
    ("Remind me.", "what to remind you about"), ("Set a reminder", "what to remind you about"),
    ("Remind me tomorrow at noon.", "not what it's for"),
    ("Remind me at 3 p.m. today to call the bank.", "3 PM has already passed"),
    ("Remind me this afternoon to eat", "too late for today"),
    ("Remind me on February 30th to jump.", "date doesn't exist"),
    ("Remind me at 25 o'clock to nap", "didn't get the time"),
    ("Remind me every day at 8 to take my pills.", "can't repeat"),
    ("Remind me when I get home to feed the fish.", "only remind you at a set time"),
    ("Don't remind me to call the shop.", "To drop one"),
    ("Mark call as done.", "two items"), ("Delete the dentist from my list.", "isn't on your list")])
def test_refused_and_nothing_changes(said, part):
    reply, actions = ask(said)
    assert reply.startswith("Negative.") and part in reply and actions == []

@pytest.mark.parametrize("said,do,ids", [
    ("Mark milk as done.", "done", [5]), ("Check off the milk", "done", [5]), ("Cross off paying the rent.", "done", [6]),
    ("Milk is done", "done", [5]), ("Mark it as done.", "done", [4]), ("Mark everything as done.", "done", [4, 5, 6, 7]),
    ("Market is done.", "done", [4]), ("Done.", "done", [4]), ("I already did that", "done", [4]),
    ("Remove milk from my list.", "remove", [5]), ("Cancel the reminder to call my wife.", "remove", [7]),
    ("Cancel my 9 o'clock reminder.", "remove", [6]), ("Cancel the 8 p.m. reminder.", "remove", [7])])
def test_finish(said, do, ids):
    assert ask(said)[1] == [{"do": do, "id": i} for i in ids]

def test_it_is_the_last_one_added():
    lists = t.Lists()
    ask("Add bread to my list", lists)
    assert ask("Cancel that reminder", lists, items=ITEMS + [[8, "Bread"]], ringing=None)[1] == [{"do": "remove", "id": 8}]

@pytest.mark.parametrize("said,at", [("Snooze.", "18:33"), ("Snooze it for 20 minutes", "18:43"), ("Snooze for an hour", "19:23"),
                                     ("Snooze until 8", "20:00"), ("Snooze for half an hour", "18:53")])
def test_snooze(said, at):
    assert ask(said)[1] == [{"do": "snooze", "id": 4, "at": f"2026-12-31T{at}"}]
    assert ask(said, ringing=None) == ("Negative. No reminder is going off.", [])

def test_done_alone_needs_a_reminder_going_off():
    assert ask("Done.", ringing=None) is None

def test_clear_needs_a_yes():
    for said in ("Clear my list.", "Remove all my reminders.", "Delete everything."):
        lists = t.Lists()
        reply, actions = ask(said, lists)
        assert actions == [] and "Say confirm" in reply
        assert ask("Confirm.", lists)[1] == [{"do": "clear"}]
        assert ask("Confirm.", lists) is None                       # only once
        ask(said, lists); ask("What's on my list?", lists)
        assert ask("Confirm.", lists) is None                       # not after something else
        ask(said, lists)
        assert ask("Confirm.", lists, now="2026-12-31T18:30") is None  # nor much later
    assert ask("Clear the completed items from my list.")[1] == [{"do": "clear_done"}]

def test_read():
    assert ask("What's on my list?") == ("Four items. Call the shop, overdue since 6:20 PM. Milk. Pay rent, 9 AM tomorrow. Call your wife, 8 PM tonight.", [])
    assert ask("What do I have to do tomorrow?")[0] == "One item for tomorrow. Pay rent, 9 AM tomorrow. One item with no date."
    assert ask("Do I have any reminders on Saturday?")[0] == "Nothing set for Saturday. One item with no date."
    assert ask("What are my reminders?", items=[], ringing=None)[0] == "Your list is clear."
    assert ask("Read my to-do list", items=[[i, f"Thing {i}"] for i in range(1, 9)])[0].endswith("Thing 5. And 3 more on the screen.")

@pytest.mark.parametrize("said", [
    "What time is it?", "Turn on the lights.", "Will it rain tomorrow?", "Remember that my flight is at six.", "I'm done with work.",
    "The laundry is done.", "Cancel my meeting.", "Add 5 and 7.", "Add sugar to the recipe.", "Remind me what the capital of France is.",
    "Did you set a reminder for tomorrow?", "When is my reminder to call the shop?", "What should I put on my list for the party?",
    "What do I need to do to register a car?", "I need to go to the store.", "Tell me about the to-do app market.",
    "Confirm.", "Yes.", "What is left of the Roman empire?", ""])
def test_left_to_the_language_model(said):
    assert ask(said) is None

def test_full_and_long():
    full = [[i, f"Thing {i}"] for i in range(1, t.MAX_ITEMS + 1)]
    assert ask("Add milk to my list", items=full)[0].startswith("Negative. Your list is full")
    text = ask("Remind me to " + "talk about the inspection " * 6)[1][0]["text"]
    assert len(text) <= t.MAX_TEXT and text.endswith("..")

@pytest.mark.parametrize("bad", ["", "{", "[]", "null", '{"items":5}', '{"items":[["x","y"]]}', '{"items":[[1,"a","soon"]]}', "x" * 9000])
def test_bad_header(bad):
    assert t.parse_todo(bad, NOW) is None

def test_without_a_clock_the_pc_time_is_used():
    assert t.parse_todo('{"items":[]}', NOW).now == NOW

def test_the_header_stays_small_enough():
    items = [[65535, "W" * t.MAX_TEXT, "2026-12-31T18:20"]] * t.MAX_ITEMS
    assert len(header(items)) < 4000 and len(t.parse_todo(header(items), NOW).items) == t.MAX_ITEMS
