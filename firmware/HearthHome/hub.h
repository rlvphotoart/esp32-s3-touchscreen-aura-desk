#pragma once
// Household data: lists, recurring due items (reminders, bills, bins) and the
// door checklist. Thread-safe; persisted to LittleFS by hub_tick().
#include <stdint.h>
#include <stddef.h>

constexpr int HUB_LIST_MAX = 40, HUB_DUE_MAX = 24, HUB_CHECK_MAX = 8;
constexpr int HUB_TEXT = 48, HUB_TITLE = 32, HUB_CHECK_TEXT = 20;

enum class ListKind : uint8_t { Shopping = 0, Todo = 1 };
struct ListItem { uint16_t id; bool done; char text[HUB_TEXT]; };

enum class DueKind : uint8_t { Reminder = 0, Bill = 1, Bin = 2 };
// Once: a single date. EveryDays: interval days after the last completion.
// Monthly: day-of-month (clamped to month length). Weekly: weekday, every N weeks.
enum class Repeat : uint8_t { Once = 0, EveryDays = 1, Monthly = 2, Weekly = 3 };
struct DueItem {
  uint16_t id;
  DueKind kind;
  Repeat repeat;
  char title[HUB_TITLE];
  float amount;        // bills only; NAN when unknown
  uint16_t interval;   // days (EveryDays) or weeks (Weekly); >=1
  uint8_t monthDay;    // 1..31 (Monthly)
  uint8_t weekday;     // 0=Sunday..6 (Weekly)
  int32_t anchor;      // day number: first date / series start
  int32_t lastDone;    // day number of the last completed occurrence, or -1
  int32_t next;        // computed: next open occurrence, or -1
  int32_t daysLeft;    // computed relative to today (negative = overdue)
};
struct CheckItem { bool done; char text[HUB_CHECK_TEXT]; };

struct HubSnapshot {
  uint32_t revision;
  int32_t today;                  // local day number, -1 before time sync
  uint8_t listCount[2];
  ListItem lists[2][HUB_LIST_MAX];
  uint8_t dueCount;
  DueItem due[HUB_DUE_MAX];       // sorted by next date
  uint8_t checkCount;
  CheckItem checks[HUB_CHECK_MAX];
};

// Calendar helpers (proleptic Gregorian, day 0 = 1970-01-01).
int32_t hub_days_from_civil(int y, unsigned m, unsigned d);
void hub_civil_from_days(int32_t z, int &y, unsigned &m, unsigned &d);
int hub_weekday(int32_t day);   // 0=Sunday
int32_t hub_next_occurrence(const DueItem &item, int32_t today);

bool hub_init(const char *path);          // after LittleFS is mounted
void hub_set_today(int32_t today, int hour); // each second; checklist resets after 04:00
void hub_persist_if_dirty();              // network task; debounced write
bool hub_get(HubSnapshot &out);
uint32_t hub_revision();

bool hub_list_add(ListKind kind, const char *text);
bool hub_list_toggle(ListKind kind, uint16_t id);
bool hub_list_remove(ListKind kind, uint16_t id);
int  hub_list_clear_done(ListKind kind);
bool hub_due_upsert(DueItem item, char *error, size_t capacity); // id 0 = new
bool hub_due_remove(uint16_t id);
bool hub_due_done(uint16_t id);
bool hub_due_undo(uint16_t id);
bool hub_check_toggle(uint8_t index);
void hub_check_reset();
bool hub_check_set(const char *const *items, uint8_t count);

// JSON (web companion). Writes into out; returns length or 0 when too small.
size_t hub_export_json(char *out, size_t capacity);
