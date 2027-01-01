#include "todo_service.h"
#include "clock_service.h"
#include <Preferences.h>
#include <algorithm>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {
constexpr uint16_t storeVersion = 1;
constexpr uint32_t keepDoneSeconds = 24 * 60 * 60;
constexpr time_t earliestTime = 1704067200;         // 2024. Before that the clock hasn't been set.

struct Store {
    uint16_t version;
    uint16_t count;
    uint16_t nextId;
    uint16_t itemSize;
    TodoItem items[todoMaxItems];
};
Store store = {storeVersion, 0, 1, sizeof(TodoItem), {}};
SemaphoreHandle_t lock = nullptr;
unsigned revision = 0;
uint16_t ringing = 0;
bool dirty = false;
uint32_t lastTry = 0;

struct Guard {
    Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(lock); }
};

void changed()
{
    revision++;
    dirty = true;
}

TodoItem *find(uint16_t id)
{
    for (size_t i = 0; i < store.count; i++)
        if (store.items[i].id == id) return &store.items[i];
    return nullptr;
}

void erase(TodoItem *item)
{
    TodoItem *end = store.items + store.count;
    std::move(item + 1, end, item);
    store.count--;
    memset(&store.items[store.count], 0, sizeof(TodoItem));
}

// Drops what the font can't show and what would need escaping in JSON.
void copyText(char *out, const char *text)
{
    size_t n = 0;
    for (; *text && n < todoTextSize - 1; text++) {
        char c = *text;
        if (c == '"') c = '\'';
        if (c == '\\') c = '/';
        if (c < ' ' || c > '~' || (c == ' ' && n == 0)) continue;
        out[n++] = c;
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

bool before(const TodoItem &a, const TodoItem &b)
{
    if (a.done != b.done) return b.done;
    if (a.done) return a.doneAt > b.doneAt;
    if ((a.due == 0) != (b.due == 0)) return a.due != 0;
    return a.due < b.due;
}

void save()
{
    static Store copy;
    {
        Guard guard;
        copy = store;
        dirty = false;
    }
    size_t size = offsetof(Store, items) + copy.count * sizeof(TodoItem);
    Preferences prefs;
    bool ok = prefs.begin("tdeck", false) && prefs.putBytes("todo", &copy, size) == size;
    prefs.end();
    if (ok) return;
    Serial.println("To-do: could not save the list; trying again");
    Guard guard;
    dirty = true;
}
}

void TodoInit()
{
    lock = xSemaphoreCreateMutex();
    Preferences prefs;
    if (!prefs.begin("tdeck", false)) {
        Serial.println("To-do: cannot open preferences");
        return;
    }
    static Store saved;
    size_t size = prefs.isKey("todo") ? prefs.getBytesLength("todo") : 0;
    constexpr size_t head = offsetof(Store, items);
    if (size >= head && size <= sizeof(saved) && prefs.getBytes("todo", &saved, size) == size &&
        saved.version == storeVersion && saved.itemSize == sizeof(TodoItem) && saved.count <= todoMaxItems &&
        size == head + saved.count * sizeof(TodoItem)) {
        store = saved;
        for (TodoItem &item : store.items) item.text[todoTextSize - 1] = '\0';
        Serial.printf("To-do: %u items\n", (unsigned)store.count);
    } else if (size > 0) Serial.println("To-do: saved list not readable");
    prefs.end();
}

void TodoUpdate()
{
    if (millis() - lastTry < 500) return;
    lastTry = millis();
    time_t now = time(nullptr);
    if (now >= earliestTime && !ClockServiceIsApproximate()) {
        Guard guard;
        for (size_t i = store.count; i-- > 0;) {
            TodoItem &item = store.items[i];
            if (item.done && now > (time_t)item.doneAt && now - item.doneAt > keepDoneSeconds) {
                erase(&item);
                changed();
            }
        }
    }
    if (dirty) save();
}

bool TodoAdd(const char *text, time_t due)
{
    TodoItem item = {};
    copyText(item.text, text ? text : "");
    if (item.text[0] == '\0') return false;
    Guard guard;
    if (store.count == todoMaxItems) {
        // Make room with what was done longest ago.
        TodoItem *oldest = nullptr;
        for (TodoItem &other : store.items)
            if (other.done && (oldest == nullptr || other.doneAt < oldest->doneAt)) oldest = &other;
        if (oldest == nullptr) return false;
        erase(oldest);
    }
    do {
        item.id = store.nextId++;
    } while (item.id == 0 || find(item.id) != nullptr);
    item.due = due > 0 ? due : 0;
    store.items[store.count++] = item;
    changed();
    return true;
}

bool TodoSetDone(uint16_t id, bool done)
{
    Guard guard;
    TodoItem *item = find(id);
    if (item == nullptr) return false;
    if (item->done == done) return true;
    item->done = done;
    item->doneAt = done ? time(nullptr) : 0;
    if (done) item->alerted = true;
    changed();
    return true;
}

bool TodoRemove(uint16_t id)
{
    Guard guard;
    TodoItem *item = find(id);
    if (item == nullptr) return false;
    erase(item);
    changed();
    return true;
}

bool TodoSnooze(uint16_t id, time_t until)
{
    Guard guard;
    TodoItem *item = find(id);
    if (item == nullptr || until <= 0) return false;
    item->due = until;
    item->alerted = false;
    item->done = false;
    changed();
    return true;
}

void TodoClearDone()
{
    Guard guard;
    for (size_t i = store.count; i-- > 0;)
        if (store.items[i].done) erase(&store.items[i]);
    changed();
}

void TodoClear()
{
    Guard guard;
    memset(store.items, 0, sizeof(store.items));
    store.count = 0;
    changed();
}

unsigned TodoRevision()
{
    Guard guard;
    return revision;
}

size_t TodoList(TodoItem *out, size_t max)
{
    Guard guard;
    size_t count = std::min(max, (size_t)store.count);
    std::copy(store.items, store.items + count, out);
    std::stable_sort(out, out + count, before);
    return count;
}

bool TodoFind(uint16_t id, TodoItem &out)
{
    Guard guard;
    const TodoItem *item = find(id);
    if (item) out = *item;
    return item != nullptr;
}

static bool isAlert(const TodoItem &item, time_t now) { return !item.done && !item.alerted && item.due && (time_t)item.due <= now; }

bool TodoTakeAlert(TodoItem &out)
{
    time_t now = time(nullptr);
    Guard guard;
    TodoItem *next = nullptr;
    for (size_t i = 0; i < store.count; i++) {
        TodoItem &item = store.items[i];
        if (isAlert(item, now) && (next == nullptr || item.due < next->due)) next = &item;
    }
    if (next == nullptr) return false;
    next->alerted = true;
    changed();
    out = *next;
    return true;
}

size_t TodoAlertsWaiting()
{
    time_t now = time(nullptr);
    Guard guard;
    return std::count_if(store.items, store.items + store.count, [now](const TodoItem &item) { return isAlert(item, now); });
}

void TodoSetRinging(uint16_t id)
{
    Guard guard;
    ringing = id;
}

String TodoJson()
{
    static TodoItem items[todoMaxItems];             // only Cortana's task calls this
    size_t count = TodoList(items, todoMaxItems);
    String json;
    json.reserve(96 + count * (todoTextSize + 32));
    json = "{";
    char part[40];
    struct tm local;
    time_t now = time(nullptr);
    if (now >= earliestTime && !ClockServiceIsApproximate() && localtime_r(&now, &local)) {
        strftime(part, sizeof(part), "\"now\":\"%Y-%m-%dT%H:%M\",", &local);
        json += part;
    }
    {
        Guard guard;
        if (ringing) {
            snprintf(part, sizeof(part), "\"ringing\":%u,", (unsigned)ringing);
            json += part;
        }
    }
    json += "\"items\":[";
    bool first = true;
    for (size_t i = 0; i < count && !items[i].done; i++) {        // done items are last
        snprintf(part, sizeof(part), "%s[%u,\"", first ? "" : ",", (unsigned)items[i].id);
        json += part;
        json += items[i].text;
        json += "\"";
        time_t due = items[i].due;
        if (due && localtime_r(&due, &local)) {
            strftime(part, sizeof(part), ",\"%Y-%m-%dT%H:%M\"", &local);
            json += part;
        }
        json += "]";
        first = false;
    }
    json += "]}";
    return json;
}

time_t TodoParseTime(const char *local)
{
    struct tm parts = {};
    int year, month, day, hour, minute;
    if (local == nullptr || sscanf(local, "%4d-%2d-%2dT%2d:%2d", &year, &month, &day, &hour, &minute) != 5) return 0;
    if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59) return 0;
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_isdst = -1;
    time_t result = mktime(&parts);
    return result > 0 ? result : 0;
}

void TodoFormatDue(uint32_t due, char *out, size_t size)
{
    out[0] = '\0';
    if (due == 0) return;
    time_t now = time(nullptr), when = due;
    struct tm today, day;
    localtime_r(&now, &today);
    localtime_r(&when, &day);
    today.tm_hour = 12;
    today.tm_min = today.tm_sec = 0;
    today.tm_isdst = -1;
    struct tm noon = day;
    noon.tm_hour = 12;
    noon.tm_min = noon.tm_sec = 0;
    noon.tm_isdst = -1;
    long days = lround(difftime(mktime(&noon), mktime(&today)) / 86400);
    strftime(out, size, days == 0 ? "%H:%M" : days > 0 && days < 7 ? "%a %H:%M" : "%b %d %H:%M", &day);
}

void TodoSummary(char *out, size_t size)
{
    static TodoItem items[todoMaxItems];             // only the UI calls this
    size_t count = TodoList(items, todoMaxItems);
    size_t open = std::count_if(items, items + count, [](const TodoItem &item) { return !item.done; });
    if (open == 0) strlcpy(out, "Nothing to do", size);
    else if (items[0].due == 0) snprintf(out, size, open == 1 ? "To do: %s" : "To do: %s  +%u", items[0].text, (unsigned)open - 1);
    else {
        char due[20];
        TodoFormatDue(items[0].due, due, sizeof(due));
        snprintf(out, size, "%s  %s", due, items[0].text);
    }
}
