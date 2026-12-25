// Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_LocalClock.h: the server's own clock,
// by which it times the daily email and tells every time in its texts and emails. See ../README.md.
//
// The PC's C library works out the same rule by itself, from a time zone written as POSIX has it
// ("CST6CDT,M3.2.0,M11.1.0"). The tests hold the header against that, hour by hour, and not against
// the PC's time zone files: those follow a new law on their own, and the suite would fail that day.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <initializer_list>

#include "TankAlarm_LocalClock.h"

static unsigned long checks = 0;
static unsigned long failures = 0;

#define CHECK(cond)                                                  \
  do {                                                               \
    ++checks;                                                        \
    if (!(cond) && ++failures <= 20) {                               \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
    }                                                                \
  } while (0)

static const uint32_t MINUTE = 60, HOUR = 3600, DAY = 86400;

// The zones of the Contacts page, and others that may be in a stored configuration
struct Zone {
  int standard;       // minutes ahead of UTC
  const char *rule;   // as POSIX writes it, with the dates of the United States
  const char *plain;  // ... and without
};
static const Zone kZones[] = {
    {0, "UTC0XXX,M3.2.0,M11.1.0", "UTC0"},         {-300, "EST5EDT,M3.2.0,M11.1.0", "EST5"},
    {-360, "CST6CDT,M3.2.0,M11.1.0", "CST6"},      {-420, "MST7MDT,M3.2.0,M11.1.0", "MST7"},
    {-480, "PST8PDT,M3.2.0,M11.1.0", "PST8"},      {-540, "AKST9AKDT,M3.2.0,M11.1.0", "AKST9"},
    {-600, "HST10HDT,M3.2.0,M11.1.0", "HST10"},    {-720, "XST12XDT,M3.2.0,M11.1.0", "XST12"},
    {330, "XST-5:30XDT,M3.2.0,M11.1.0", "XST-5:30"}, {840, "XST-14XDT,M3.2.0,M11.1.0", "XST-14"},
};

static void setZone(const char *rule) {
  setenv("TZ", rule, 1);
  tzset();
}

static struct tm there(uint32_t at) {
  const time_t t = (time_t)at;
  struct tm parts;
  localtime_r(&t, &parts);
  return parts;
}

static uint32_t utc(int year, int month, int day, int hour, int minute = 0, int second = 0) {
  struct tm parts;
  memset(&parts, 0, sizeof(parts));
  parts.tm_year = year - 1900;
  parts.tm_mon = month - 1;
  parts.tm_mday = day;
  parts.tm_hour = hour;
  parts.tm_min = minute;
  parts.tm_sec = second;
  return (uint32_t)timegm(&parts);
}

// Every hour of the years to come, and of those since the rule is what it is
static void testEveryHour() {
  for (const Zone &zone : kZones) {
    const int until = zone.standard == -360 ? 2100 : 2040;
    setZone(zone.rule);
    unsigned long ahead = 0, wrong = 0;
    for (uint32_t at = utc(2007, 1, 1, 0); at < utc(until, 1, 1, 0); at += HOUR) {
      const struct tm parts = there(at);
      ahead += parts.tm_isdst > 0;
      wrong += localclock::offsetAt(at, zone.standard, localclock::US_DATES) * 60L != parts.tm_gmtoff;
    }
    CHECK(wrong == 0);
    CHECK(ahead == (until - 2007) * (34UL * 7 * 24 - 1));  // 34 weeks of each year: the PC knows the rule
  }
}

// The second at which the clock changes, in every year and zone
static void testTheChange() {
  static const int kSpring[][3] = {{2026, 3, 8},  {2027, 3, 14}, {2028, 3, 12},
                                   {2029, 3, 11}, {2030, 3, 10}, {2032, 3, 14}};
  static const int kFall[][3] = {{2026, 11, 1}, {2027, 11, 7}, {2028, 11, 5},
                                 {2029, 11, 4}, {2030, 11, 3}, {2032, 11, 7}};
  for (const Zone &zone : kZones) {
    for (const auto &day : kSpring) {
      const uint32_t change = utc(day[0], day[1], day[2], 2) - (uint32_t)(zone.standard * 60);
      CHECK(localclock::offsetAt(change - 1, zone.standard, localclock::US_DATES) == zone.standard);
      CHECK(localclock::offsetAt(change, zone.standard, localclock::US_DATES) == zone.standard + 60);
    }
    for (const auto &day : kFall) {
      const uint32_t change = utc(day[0], day[1], day[2], 1) - (uint32_t)(zone.standard * 60);
      CHECK(localclock::offsetAt(change - 1, zone.standard, localclock::US_DATES) == zone.standard + 60);
      CHECK(localclock::offsetAt(change, zone.standard, localclock::US_DATES) == zone.standard);
    }
    setZone(zone.rule);
    for (uint32_t at = utc(2026, 1, 1, 0) + HOUR; at < utc(2060, 1, 1, 0); at += HOUR) {
      if (there(at).tm_gmtoff == there(at - HOUR).tm_gmtoff) continue;
      CHECK(localclock::offsetAt(at - 1, zone.standard, localclock::US_DATES) * 60L == there(at - 1).tm_gmtoff);
      CHECK(localclock::offsetAt(at, zone.standard, localclock::US_DATES) * 60L == there(at).tm_gmtoff);
    }
  }
}

// The two settings that do not change, and a time that is not known
static void testTheOtherSettings() {
  for (const Zone &zone : kZones) {
    for (uint32_t at = utc(2026, 1, 1, 0); at < utc(2028, 1, 1, 0); at += 6 * HOUR + 7 * MINUTE) {
      CHECK(localclock::offsetAt(at, zone.standard, localclock::STANDARD_ALL_YEAR) == zone.standard);
      CHECK(localclock::offsetAt(at, zone.standard, localclock::AHEAD_ALL_YEAR) == zone.standard + 60);
    }
    CHECK(localclock::offsetAt(0, zone.standard, localclock::STANDARD_ALL_YEAR) == zone.standard);
    CHECK(localclock::offsetAt(0, zone.standard, localclock::AHEAD_ALL_YEAR) == zone.standard + 60);
    CHECK(localclock::offsetAt(0, zone.standard, localclock::US_DATES) == zone.standard);
    // A number that is no setting adds nothing
    CHECK(localclock::offsetAt(utc(2026, 7, 1, 12), zone.standard, 3) == zone.standard);
    CHECK(localclock::offsetAt(utc(2026, 7, 1, 12), zone.standard, 255) == zone.standard);
  }
}

// Six days on the PC's clock, minute by minute
struct Minutes {
  static const int COUNT = 6 * 24 * 60;
  uint32_t start;
  struct {
    int hour, minute, day;
  } shown[COUNT];

  void read(uint32_t from) {
    start = from;
    for (int i = 0; i < COUNT; ++i) {
      const struct tm parts = there(from + (uint32_t)i * MINUTE);
      shown[i] = {parts.tm_hour, parts.tm_min, parts.tm_yday};
    }
  }
  // When the clock shows hour:minute for the first time after `now`. A time that the spring night
  // leaves out is an hour later there, and of one that the fall night shows twice the first counts.
  uint32_t next(uint32_t now, int hour, int minute) const {
    int lastDay = -1;
    for (int i = 60; i < COUNT; ++i) {
      const bool leftOut = shown[i].hour == hour + 1 && shown[i - 60].hour == hour - 1;
      if ((shown[i].hour != hour && !leftOut) || shown[i].minute != minute || shown[i].day == lastDay) continue;
      if (start + (uint32_t)i * MINUTE > now) return start + (uint32_t)i * MINUTE;
      lastDay = shown[i].day;
    }
    return 0;
  }
};

static void testNextAt() {
  // Around the changes of three years, and on two days between them
  uint32_t days[8];
  int count = 0;
  for (uint32_t at = utc(2026, 1, 1, 0); at < utc(2029, 1, 1, 0); at += DAY) {
    const bool changes = localclock::offsetAt(at, -360, localclock::US_DATES) !=
                         localclock::offsetAt(at + DAY, -360, localclock::US_DATES);
    if (changes && count < 6) days[count++] = at;
  }
  CHECK(count == 6);
  days[count++] = utc(2026, 12, 31, 0);
  days[count++] = utc(2028, 2, 28, 0);
  static const int kTimes[][2] = {{0, 0}, {0, 30}, {1, 0},  {1, 30}, {1, 59}, {2, 0},   {2, 30}, {2, 59},
                                  {3, 0}, {3, 30}, {4, 0}, {5, 0},  {12, 0}, {18, 45}, {23, 0}, {23, 59}};
  static Minutes minutes;
  for (const Zone &zone : kZones) {
    for (uint8_t daylight : {localclock::STANDARD_ALL_YEAR, localclock::US_DATES}) {
      setZone(daylight == localclock::US_DATES ? zone.rule : zone.plain);
      for (uint32_t day : days) {
        minutes.read(day - 2 * DAY);
        for (const auto &time : kTimes) {
          for (uint32_t at = day - DAY / 2; at < day + 2 * DAY; at += 47 * MINUTE + 13) {
            CHECK(localclock::nextAt(at, time[0], time[1], zone.standard, daylight) ==
                  minutes.next(at, time[0], time[1]));
          }
        }
      }
    }
  }
}

// From one daily email to the next through forty years: a day, but for 23 hours in spring and 25 in
// fall, always at the same time by the clock, and one for each day
static void testFromDayToDay() {
  static const int kTimes[][2] = {{5, 0}, {0, 0}, {1, 30}, {2, 30}, {23, 59}};
  setZone("CST6CDT,M3.2.0,M11.1.0");
  for (const auto &time : kTimes) {
    int shorter = 0, longer = 0;
    uint32_t last = (uint32_t)localclock::nextAt(utc(2026, 12, 25, 21), time[0], time[1], -360, localclock::US_DATES);
    for (int day = 0; day < 40 * 365; ++day) {
      // Asked again a little after each email, as the server does
      const uint32_t next = (uint32_t)localclock::nextAt(last + 7.25, time[0], time[1], -360, localclock::US_DATES);
      shorter += next - last < DAY;
      longer += next - last > DAY;
      CHECK(next - last >= DAY - HOUR && next - last <= DAY + HOUR);
      const struct tm parts = there(next);
      const bool leftOut = time[0] == 2 && parts.tm_mon == 2 && parts.tm_hour == 3;
      CHECK((parts.tm_hour == time[0] || leftOut) && parts.tm_min == time[1] && parts.tm_sec == 0);
      last = next;
    }
    // 2:30 comes at 3:30 in the spring night, a day after the last one; the next is an hour early
    CHECK(shorter >= 39 && shorter <= 40 && longer >= 39 && longer <= 40);
  }
  // The very second of an email is not its next one, and a second before it is
  const double email = utc(2027, 1, 5, 11);
  CHECK(localclock::nextAt(email, 5, 0, -360, localclock::US_DATES) == email + DAY);
  CHECK(localclock::nextAt(email - 0.25, 5, 0, -360, localclock::US_DATES) == email);
  // An hour ahead all year
  CHECK(localclock::nextAt(email, 5, 0, -360, localclock::AHEAD_ALL_YEAR) == email + DAY - HOUR);
  CHECK(localclock::nextAt(utc(2027, 7, 1, 0), 5, 0, -360, localclock::AHEAD_ALL_YEAR) == utc(2027, 7, 1, 10));
  // Tulsa, 5:00 AM on the days around the changes of 2027
  CHECK(localclock::nextAt(utc(2027, 3, 13, 0), 5, 0, -360, localclock::US_DATES) == utc(2027, 3, 13, 11));
  CHECK(localclock::nextAt(utc(2027, 3, 14, 0), 5, 0, -360, localclock::US_DATES) == utc(2027, 3, 14, 10));
  CHECK(localclock::nextAt(utc(2027, 11, 6, 0), 5, 0, -360, localclock::US_DATES) == utc(2027, 11, 6, 10));
  CHECK(localclock::nextAt(utc(2027, 11, 7, 0), 5, 0, -360, localclock::US_DATES) == utc(2027, 11, 7, 11));
}

// What a zone is set to at first, and what is made of a configuration that an older version saved
static void testTheStoredSetting() {
  for (int zone = -720; zone <= 840; zone += 30) {
    const bool changes = zone >= -540 && zone <= -300;  // Alaska to Eastern
    const uint8_t usual = changes ? localclock::US_DATES : localclock::STANDARD_ALL_YEAR;
    CHECK(localclock::usualSetting(zone) == usual);
    // With a setting of its own, that one counts
    for (int stored = 0; stored <= 2; ++stored) {
      CHECK(localclock::settingFrom(stored, zone, false) == stored);
      CHECK(localclock::settingFrom(stored, zone, true) == stored);
    }
    // Without one, or with a number that is none
    for (int stored : {-1, 3, 255, 1000}) {
      CHECK(localclock::settingFrom(stored, zone, false) == usual);
      CHECK(localclock::settingFrom(stored, zone, true) ==
            (changes ? localclock::US_DATES : localclock::AHEAD_ALL_YEAR));
    }
  }
}

int main() {
  testEveryHour();
  testTheChange();
  testTheOtherSettings();
  testNextAt();
  testFromDayToDay();
  testTheStoredSetting();
  if (failures != 0) {
    printf("local_clock: %lu of %lu checks FAILED\n", failures, checks);
    return 1;
  }
  printf("local_clock: all %lu checks passed\n", checks);
  return 0;
}
