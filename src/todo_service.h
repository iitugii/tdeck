#pragma once
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// The to-do list and its reminders. It is kept in flash, so reminders also work without Wi-Fi or the home PC.
// Cortana changes it from her own task, so everything here is safe from any task unless noted.

constexpr size_t todoMaxItems = 30;     // MAX_ITEMS in cortana_todo.py
constexpr size_t todoTextSize = 64;

struct TodoItem {
    uint16_t id;
    bool done;
    bool alerted;       // its pop-up has been shown
    uint32_t due;       // UTC, 0 = no time
    uint32_t doneAt;
    char text[todoTextSize];   // plain ASCII without " and \, so it needs no escaping in JSON
};

void TodoInit();
void TodoUpdate();      // main loop: saves changes, removes items a day after they were done

bool TodoAdd(const char *text, time_t due = 0);     // false if there is no text or no room
bool TodoSetDone(uint16_t id, bool done);
bool TodoRemove(uint16_t id);
bool TodoSnooze(uint16_t id, time_t until);
void TodoClearDone();
void TodoClear();

unsigned TodoRevision();                            // changes whenever the list does
size_t TodoList(TodoItem *out, size_t max);         // by time, then without a time, then done
bool TodoFind(uint16_t id, TodoItem &out);

bool TodoTakeAlert(TodoItem &out);                  // the next reminder that just came due, once
size_t TodoAlertsWaiting();
void TodoSetRinging(uint16_t id);                   // the one on the screen now, 0 = none

String TodoJson();                                  // the open items, for Cortana
time_t TodoParseTime(const char *local);            // "2026-12-31T17:00" in the T-Deck's time zone, 0 if invalid
void TodoFormatDue(uint32_t due, char *out, size_t size);   // "17:00", "Fri 09:00" or "Jan 12 09:00"
void TodoSummary(char *out, size_t size);           // one line for the lock screen
