#include "hub.h"
#include <ArduinoJson.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <algorithm>

#ifdef ARDUINO
#include <Arduino.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_heap_caps.h>
namespace { SemaphoreHandle_t hubMutex; uint32_t nowMs() { return millis(); }
struct HubAlloc : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
} hubAlloc; }
#define HUB_DOC JsonDocument doc(&hubAlloc)
#define HUB_LOCK() xSemaphoreTake(hubMutex, portMAX_DELAY)
#define HUB_UNLOCK() xSemaphoreGive(hubMutex)
#else
#include <mutex>
#include <chrono>
#include <fstream>
#include <sstream>
namespace { std::recursive_mutex hubMutex; uint32_t nowMs() {
  return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); } }
#define HUB_LOCK() hubMutex.lock()
#define HUB_UNLOCK() hubMutex.unlock()
#define HUB_DOC JsonDocument doc
#endif

namespace {
HubSnapshot hub{};
char storePath[32] = "/hub.json";
bool dirty = false, ready = false;
uint32_t dirtySince = 0;
uint16_t nextId = 1;
int32_t checksDay = -1;

template<size_t N> void copyText(char (&target)[N], const char *value) {
  // Trim leading/trailing whitespace, drop control characters, keep UTF-8.
  size_t o = 0; const char *p = value ? value : "";
  while (*p == ' ' || *p == '\t') ++p;
  for (; *p && o + 1 < N; ++p) if ((uint8_t)*p >= 32) target[o++] = *p;
  // Never cut a UTF-8 sequence in half.
  while (o > 0 && ((uint8_t)target[o - 1] & 0xC0) == 0x80) {
    size_t start = o - 1; while (start > 0 && ((uint8_t)target[start] & 0xC0) == 0x80) --start;
    uint8_t lead = target[start]; size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (o - start >= need) break;
    o = start;
  }
  if (o > 0 && ((uint8_t)target[o - 1] & 0xC0) == 0xC0) --o;
  while (o > 0 && target[o - 1] == ' ') --o;
  target[o] = 0;
}
void touch() { hub.revision++; if (!dirty) dirtySince = nowMs(); dirty = true; }
uint16_t allocateId() { uint16_t id = nextId++; if (!nextId) nextId = 1; return id ? id : allocateId(); }
int daysInMonth(int y, unsigned m) {
  static const int d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  return d[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0));
}
void recompute() {
  for (int i = 0; i < hub.dueCount; ++i) {
    auto &d = hub.due[i];
    d.next = hub.today >= 0 ? hub_next_occurrence(d, hub.today) : -1;
    d.daysLeft = (d.next >= 0 && hub.today >= 0) ? d.next - hub.today : 0;
  }
  std::stable_sort(hub.due, hub.due + hub.dueCount, [](const DueItem &a, const DueItem &b) {
    if ((a.next < 0) != (b.next < 0)) return a.next >= 0;
    return a.next < b.next;
  });
}
DueItem *findDue(uint16_t id) { for (int i = 0; i < hub.dueCount; ++i) if (hub.due[i].id == id) return &hub.due[i]; return nullptr; }
const char *kindName(DueKind k) { return k == DueKind::Bill ? "bill" : k == DueKind::Bin ? "bin" : "reminder"; }
const char *repeatName(Repeat r) { return r == Repeat::EveryDays ? "days" : r == Repeat::Monthly ? "monthly" : r == Repeat::Weekly ? "weekly" : "once"; }
bool validate(DueItem &item, char *error, size_t capacity) {
  auto fail = [&](const char *m) { if (error && capacity) snprintf(error, capacity, "%s", m); return false; };
  copyText(item.title, item.title);
  if (!item.title[0]) return fail("Enter a title.");
  if ((uint8_t)item.kind > 2 || (uint8_t)item.repeat > 3) return fail("Unknown item type.");
  if (item.kind != DueKind::Bill) item.amount = NAN;
  if (!std::isnan(item.amount) && (!std::isfinite(item.amount) || item.amount < 0 || item.amount > 1e7)) return fail("Amount must be a positive number.");
  if (item.anchor < 10957 || item.anchor > 47482) return fail("Choose a start date between 2000 and 2099.");
  switch (item.repeat) {
    case Repeat::Once: break;
    case Repeat::EveryDays: if (item.interval < 1 || item.interval > 730) return fail("Repeat every 1 to 730 days."); break;
    case Repeat::Monthly: if (item.monthDay < 1 || item.monthDay > 31) return fail("Choose a day of the month from 1 to 31."); break;
    case Repeat::Weekly:
      if (item.weekday > 6) return fail("Choose a weekday.");
      if (item.interval < 1 || item.interval > 8) return fail("Repeat every 1 to 8 weeks.");
      break;
  }
  if (item.kind == DueKind::Bin && item.repeat != Repeat::Weekly) return fail("Bin collections repeat weekly.");
  return true;
}
// --- persistence ---------------------------------------------------------
void toJson(JsonDocument &doc) {
  doc["format"] = 1; doc["nextId"] = nextId; doc["checksDay"] = checksDay;
  for (int k = 0; k < 2; ++k) {
    JsonArray a = doc[k == 0 ? "shopping" : "todo"].to<JsonArray>();
    for (int i = 0; i < hub.listCount[k]; ++i) { JsonObject o = a.add<JsonObject>(); o["id"] = hub.lists[k][i].id; o["text"] = hub.lists[k][i].text; o["done"] = hub.lists[k][i].done; }
  }
  JsonArray due = doc["due"].to<JsonArray>();
  for (int i = 0; i < hub.dueCount; ++i) {
    const auto &d = hub.due[i]; JsonObject o = due.add<JsonObject>();
    o["id"] = d.id; o["kind"] = kindName(d.kind); o["repeat"] = repeatName(d.repeat); o["title"] = d.title;
    if (!std::isnan(d.amount)) o["amount"] = d.amount;
    o["interval"] = d.interval; o["monthDay"] = d.monthDay; o["weekday"] = d.weekday;
    o["anchor"] = d.anchor; o["lastDone"] = d.lastDone; o["next"] = d.next; o["daysLeft"] = d.daysLeft;
  }
  JsonArray checks = doc["checks"].to<JsonArray>();
  for (int i = 0; i < hub.checkCount; ++i) { JsonObject o = checks.add<JsonObject>(); o["text"] = hub.checks[i].text; o["done"] = hub.checks[i].done; }
}
DueKind parseKind(const char *v) { return v && !strcmp(v, "bill") ? DueKind::Bill : v && !strcmp(v, "bin") ? DueKind::Bin : DueKind::Reminder; }
Repeat parseRepeat(const char *v) { return v && !strcmp(v, "days") ? Repeat::EveryDays : v && !strcmp(v, "monthly") ? Repeat::Monthly : v && !strcmp(v, "weekly") ? Repeat::Weekly : Repeat::Once; }
void fromJson(JsonDocument &doc) {
  nextId = doc["nextId"] | 1; checksDay = doc["checksDay"] | -1;
  for (int k = 0; k < 2; ++k) {
    hub.listCount[k] = 0;
    for (JsonObjectConst o : doc[k == 0 ? "shopping" : "todo"].as<JsonArrayConst>()) {
      if (hub.listCount[k] >= HUB_LIST_MAX) break;
      auto &it = hub.lists[k][hub.listCount[k]]; it.id = o["id"] | 0; copyText(it.text, o["text"] | ""); it.done = o["done"] | false;
      if (it.id && it.text[0]) hub.listCount[k]++;
    }
  }
  hub.dueCount = 0;
  for (JsonObjectConst o : doc["due"].as<JsonArrayConst>()) {
    if (hub.dueCount >= HUB_DUE_MAX) break;
    DueItem d{}; d.id = o["id"] | 0; d.kind = parseKind(o["kind"]); d.repeat = parseRepeat(o["repeat"]);
    copyText(d.title, o["title"] | ""); d.amount = o["amount"].is<float>() ? o["amount"].as<float>() : NAN;
    d.interval = o["interval"] | 1; d.monthDay = o["monthDay"] | 1; d.weekday = o["weekday"] | 0;
    d.anchor = o["anchor"] | 0; d.lastDone = o["lastDone"] | -1;
    if (d.id && validate(d, nullptr, 0)) hub.due[hub.dueCount++] = d;
  }
  hub.checkCount = 0;
  for (JsonObjectConst o : doc["checks"].as<JsonArrayConst>()) {
    if (hub.checkCount >= HUB_CHECK_MAX) break;
    auto &c = hub.checks[hub.checkCount]; copyText(c.text, o["text"] | ""); c.done = o["done"] | false;
    if (c.text[0]) hub.checkCount++;
  }
  uint16_t maxId = 0;
  for (int k = 0; k < 2; ++k) for (int i = 0; i < hub.listCount[k]; ++i) maxId = std::max(maxId, hub.lists[k][i].id);
  for (int i = 0; i < hub.dueCount; ++i) maxId = std::max(maxId, hub.due[i].id);
  if (nextId <= maxId) nextId = maxId + 1;
}
void defaults() {
  const char *checks[] = {"Keys", "Wallet", "Phone", "Badge", "Lights off", "Windows"};
  hub.checkCount = 6;
  for (int i = 0; i < 6; ++i) { copyText(hub.checks[i].text, checks[i]); hub.checks[i].done = false; }
}
} // namespace

int32_t hub_days_from_civil(int y, unsigned m, unsigned d) {
  y -= m <= 2; const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}
void hub_civil_from_days(int32_t z, int &y, unsigned &m, unsigned &d) {
  z += 719468; const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + era * 400; const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153; d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9; y += m <= 2;
}
int hub_weekday(int32_t day) { int w = (int)((day + 4) % 7); return w < 0 ? w + 7 : w; }

int32_t hub_next_occurrence(const DueItem &item, int32_t today) {
  switch (item.repeat) {
    case Repeat::Once: return item.lastDone >= item.anchor ? -1 : item.anchor;
    case Repeat::EveryDays: return item.lastDone >= 0 ? item.lastDone + item.interval : item.anchor;
    case Repeat::Monthly: {
      // First month-day occurrence on/after the series start and after the last completion.
      int32_t from = std::max(item.anchor, item.lastDone + 1);
      int y; unsigned m, d; hub_civil_from_days(from, y, m, d);
      for (int step = 0; step < 3; ++step) {
        const int dim = daysInMonth(y, m);
        const int32_t candidate = hub_days_from_civil(y, m, std::min<int>(item.monthDay, dim));
        if (candidate >= from) return candidate;
        if (++m > 12) { m = 1; ++y; }
      }
      return -1;
    }
    case Repeat::Weekly: {
      int32_t first = item.anchor + ((item.weekday - hub_weekday(item.anchor) + 7) % 7);
      const int32_t period = 7 * std::max<int>(1, item.interval);
      // Bins follow the calendar and never become "overdue"; others wait for completion.
      int32_t from = item.kind == DueKind::Bin ? today : std::max(first, item.lastDone + 1);
      if (from <= first) return first;
      return first + ((from - first + period - 1) / period) * period;
    }
  }
  return -1;
}

bool hub_init(const char *path) {
#ifdef ARDUINO
  if (!hubMutex) hubMutex = xSemaphoreCreateMutex();
  if (!hubMutex) return false;
#endif
  snprintf(storePath, sizeof(storePath), "%s", path);
  HUB_LOCK();
  hub = HubSnapshot{}; hub.today = -1;
  bool loaded = false;
  HUB_DOC;
#ifdef ARDUINO
  if (LittleFS.exists(storePath)) {
    File f = LittleFS.open(storePath, "r");
    if (f && f.size() < 65536 && !deserializeJson(doc, f) && doc["format"] == 1) loaded = true;
    if (f) f.close();
  }
#else
  std::ifstream f(storePath); if (f) { std::stringstream s; s << f.rdbuf(); if (!deserializeJson(doc, s.str()) && doc["format"] == 1) loaded = true; }
#endif
  if (loaded) fromJson(doc); else { defaults(); touch(); }
  recompute(); hub.revision++; ready = true;
  HUB_UNLOCK();
  return true;
}
void hub_set_today(int32_t today, int hour) {
  if (!ready) return;
  HUB_LOCK();
  if (today != hub.today) { hub.today = today; recompute(); hub.revision++; }
  if (today >= 0 && hour >= 4 && checksDay != today) {
    bool any = false; for (int i = 0; i < hub.checkCount; ++i) { any |= hub.checks[i].done; hub.checks[i].done = false; }
    checksDay = today; if (any) touch(); else { if (!dirty) dirtySince = nowMs(); dirty = true; }
  }
  HUB_UNLOCK();
}
void hub_persist_if_dirty() {
  if (!ready) return;
  HUB_LOCK();
  if (!dirty || nowMs() - dirtySince < 1500) { HUB_UNLOCK(); return; }
  HUB_DOC; toJson(doc); dirty = false;
  HUB_UNLOCK();
#ifdef ARDUINO
  String tmp = String(storePath) + ".tmp";
  File f = LittleFS.open(tmp, "w");
  if (!f) { HUB_LOCK(); dirty = true; dirtySince = nowMs(); HUB_UNLOCK(); return; }
  const size_t written = serializeJson(doc, f); f.flush(); f.close();
  if (!written) { HUB_LOCK(); dirty = true; dirtySince = nowMs(); HUB_UNLOCK(); return; }
  LittleFS.remove(storePath); LittleFS.rename(tmp, storePath);
#else
  std::ofstream f(storePath); serializeJson(doc, f);
#endif
}
bool hub_get(HubSnapshot &out) { if (!ready) return false; HUB_LOCK(); out = hub; HUB_UNLOCK(); return true; }
uint32_t hub_revision() { if (!ready) return 0; HUB_LOCK(); uint32_t r = hub.revision; HUB_UNLOCK(); return r; }

bool hub_list_add(ListKind kind, const char *text) {
  if (!ready) return false;
  const int k = (int)kind; if (k > 1) return false;
  char clean[HUB_TEXT]; copyText(clean, text); if (!clean[0]) return false;
  HUB_LOCK();
  for (int i = 0; i < hub.listCount[k]; ++i)
    if (!strcasecmp(hub.lists[k][i].text, clean)) { // re-adding a checked item reopens it
      if (hub.lists[k][i].done) { hub.lists[k][i].done = false; touch(); }
      HUB_UNLOCK(); return true;
    }
  if (hub.listCount[k] >= HUB_LIST_MAX) { HUB_UNLOCK(); return false; }
  auto &it = hub.lists[k][hub.listCount[k]++]; it = ListItem{}; it.id = allocateId(); memcpy(it.text, clean, sizeof(clean));
  touch(); HUB_UNLOCK(); return true;
}
bool hub_list_toggle(ListKind kind, uint16_t id) {
  if (!ready) return false;
  const int k = (int)kind; if (k > 1) return false; HUB_LOCK();
  for (int i = 0; i < hub.listCount[k]; ++i) if (hub.lists[k][i].id == id) { hub.lists[k][i].done = !hub.lists[k][i].done; touch(); HUB_UNLOCK(); return true; }
  HUB_UNLOCK(); return false;
}
bool hub_list_remove(ListKind kind, uint16_t id) {
  if (!ready) return false;
  const int k = (int)kind; if (k > 1) return false; HUB_LOCK();
  for (int i = 0; i < hub.listCount[k]; ++i) if (hub.lists[k][i].id == id) {
    memmove(&hub.lists[k][i], &hub.lists[k][i + 1], sizeof(ListItem) * (hub.listCount[k] - i - 1));
    hub.listCount[k]--; touch(); HUB_UNLOCK(); return true;
  }
  HUB_UNLOCK(); return false;
}
int hub_list_clear_done(ListKind kind) {
  if (!ready) return 0;
  const int k = (int)kind; if (k > 1) return 0; HUB_LOCK();
  int o = 0, removed = 0;
  for (int i = 0; i < hub.listCount[k]; ++i) { if (hub.lists[k][i].done) { removed++; continue; } hub.lists[k][o++] = hub.lists[k][i]; }
  hub.listCount[k] = o; if (removed) touch(); HUB_UNLOCK(); return removed;
}
bool hub_due_upsert(DueItem item, char *error, size_t capacity) {
  if (!ready) return false;
  if (!validate(item, error, capacity)) return false;
  HUB_LOCK();
  if (item.id) {
    DueItem *existing = findDue(item.id);
    if (!existing) { HUB_UNLOCK(); if (error && capacity) snprintf(error, capacity, "That item no longer exists."); return false; }
    // Changing the schedule restarts the series; renaming keeps history.
    const bool schedule = existing->repeat != item.repeat || existing->interval != item.interval || existing->monthDay != item.monthDay || existing->weekday != item.weekday || existing->anchor != item.anchor;
    item.lastDone = schedule ? -1 : existing->lastDone; *existing = item;
  } else {
    if (hub.dueCount >= HUB_DUE_MAX) { HUB_UNLOCK(); if (error && capacity) snprintf(error, capacity, "The list is full (%d items). Remove one first.", HUB_DUE_MAX); return false; }
    item.id = allocateId(); item.lastDone = -1; hub.due[hub.dueCount++] = item;
  }
  recompute(); touch(); HUB_UNLOCK(); return true;
}
bool hub_due_remove(uint16_t id) {
  if (!ready) return false;
  HUB_LOCK();
  for (int i = 0; i < hub.dueCount; ++i) if (hub.due[i].id == id) {
    memmove(&hub.due[i], &hub.due[i + 1], sizeof(DueItem) * (hub.dueCount - i - 1)); hub.dueCount--; touch(); HUB_UNLOCK(); return true;
  }
  HUB_UNLOCK(); return false;
}
bool hub_due_done(uint16_t id) {
  if (!ready) return false;
  HUB_LOCK();
  DueItem *d = findDue(id);
  if (!d || d->next < 0 || hub.today < 0 || d->kind == DueKind::Bin) { HUB_UNLOCK(); return false; }
  // Recurring "every N days" tasks restart from today; calendar items close their occurrence.
  d->lastDone = d->repeat == Repeat::EveryDays ? hub.today : d->next;
  recompute(); touch(); HUB_UNLOCK(); return true;
}
bool hub_due_undo(uint16_t id) {
  if (!ready) return false;
  HUB_LOCK(); DueItem *d = findDue(id); if (!d || d->lastDone < 0) { HUB_UNLOCK(); return false; }
  d->lastDone = -1; recompute(); touch(); HUB_UNLOCK(); return true;
}
bool hub_check_toggle(uint8_t index) {
  if (!ready) return false;
  HUB_LOCK(); if (index >= hub.checkCount) { HUB_UNLOCK(); return false; }
  hub.checks[index].done = !hub.checks[index].done; touch(); HUB_UNLOCK(); return true;
}
void hub_check_reset() { if (!ready) return; HUB_LOCK(); for (int i = 0; i < hub.checkCount; ++i) hub.checks[i].done = false; touch(); HUB_UNLOCK(); }
bool hub_check_set(const char *const *items, uint8_t count) {
  if (!ready) return false;
  if (count > HUB_CHECK_MAX) return false;
  HUB_LOCK(); hub.checkCount = 0;
  for (uint8_t i = 0; i < count; ++i) { auto &c = hub.checks[hub.checkCount]; copyText(c.text, items[i]); c.done = false; if (c.text[0]) hub.checkCount++; }
  touch(); HUB_UNLOCK(); return true;
}
size_t hub_export_json(char *out, size_t capacity) {
  if (!ready) return 0;
  HUB_DOC; HUB_LOCK(); toJson(doc); doc["today"] = hub.today; doc["revision"] = hub.revision; HUB_UNLOCK();
  const size_t n = measureJson(doc); if (n + 1 > capacity) return 0;
  return serializeJson(doc, out, capacity);
}
