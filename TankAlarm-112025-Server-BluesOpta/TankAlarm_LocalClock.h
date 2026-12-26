// TankAlarm_LocalClock.h - the server's own clock: how many minutes it is ahead of UTC at a given
// time, by the time zone and the daylight saving setting of the Contacts page, and when it next
// shows a given hour.
//
// Includes only <math.h>, <stdint.h> and <time.h>: tests/host/local_clock compiles this exact file
// with a PC compiler and holds it against the PC's own time zone rules, hour by hour.

#ifndef TANKALARM_LOCAL_CLOCK_H
#define TANKALARM_LOCAL_CLOCK_H

#include <math.h>
#include <stdint.h>
#include <time.h>

namespace localclock {

// The daylight saving setting. The numbers are stored with the server's configuration.
enum : uint8_t {
  STANDARD_ALL_YEAR = 0,  // UTC, Arizona, Hawaii
  AHEAD_ALL_YEAR = 1,     // an hour ahead of the zone's standard time, summer and winter
  US_DATES = 2            // changes by itself, on the dates of the United States
};

// Whether a zone is an hour ahead at the time `at` (UTC) by the rule of the United States (15 U.S.C.
// 260a, the same dates since 2007): from 2:00 on the second Sunday in March to 2:00 on the first
// Sunday in November. The second one is read off a clock that is still ahead, so it is 1:00 in
// standard time, by which this counts. The time 0, for "not known", is in a winter: not ahead.
inline bool usDaylightTime(uint32_t at, int standardMinutes) {
  const time_t standard = (time_t)((int64_t)at + (int64_t)standardMinutes * 60);
  const struct tm *parts = gmtime(&standard);
  if (parts == nullptr) {
    return false;
  }
  if (parts->tm_mon != 2 && parts->tm_mon != 10) {
    return parts->tm_mon > 2 && parts->tm_mon < 10;
  }
  // The day of the month of the last Sunday, today counted; below 1 when that was in the month before
  const int sunday = parts->tm_mday - parts->tm_wday;
  if (parts->tm_mon == 2) {
    return sunday > 8 + 6 || (sunday >= 8 && (parts->tm_wday != 0 || parts->tm_hour >= 2));
  }
  return sunday < 1 || (sunday <= 7 && parts->tm_wday == 0 && parts->tm_hour < 1);
}

// How many minutes the clock is ahead of UTC at the time `at` (UTC). `standardMinutes` is the zone's
// standard time (-360: US Central).
inline int offsetAt(uint32_t at, int standardMinutes, uint8_t daylight) {
  const bool ahead = daylight == AHEAD_ALL_YEAR || (daylight == US_DATES && usDaylightTime(at, standardMinutes));
  return standardMinutes + (ahead ? 60 : 0);
}

// The first time after `now` (UTC) at which the clock shows hour:minute, once for each day. In the
// spring night an hour is left out: a time in it comes an hour later (2:30 at 3:30). In the fall
// night an hour comes twice: a time in it counts when it comes first.
inline double nextAt(double now, int hour, int minute, int standardMinutes, uint8_t daylight) {
  // hour:minute in standard time, from the day before on: by this clock it may still be that day
  double standard = floor(now / 86400.0) * 86400.0 - 86400.0 + (hour * 60.0 + minute - standardMinutes) * 60.0;
  double at;
  do {
    const double ahead = standard - 3600.0;
    const bool isAhead = ahead > 0.0 && offsetAt((uint32_t)ahead, standardMinutes, daylight) != standardMinutes;
    at = isAhead ? ahead : standard;
    standard += 86400.0;
  } while (at <= now);
  return at;
}

// What a zone is set to until somebody says otherwise: the zones of the United States from Eastern
// to Alaska change their clocks.
inline uint8_t usualSetting(int standardMinutes) {
  return standardMinutes <= -300 && standardMinutes >= -540 ? US_DATES : STANDARD_ALL_YEAR;
}

// The setting out of a stored configuration: `stored`, or -1 where that names none. Then it was
// saved by firmware up to v2.5.0, whose page had a box to add the hour (`added`), to be ticked in
// spring and unticked in fall by hand. In a zone that changes its clocks the box says no more than
// which half of the year it was when somebody last thought of it, so the clock changes by itself
// from now on. Any other zone keeps the hour, or stays without it.
inline uint8_t settingFrom(int stored, int standardMinutes, bool added) {
  if (stored >= STANDARD_ALL_YEAR && stored <= US_DATES) {
    return (uint8_t)stored;
  }
  const uint8_t usual = usualSetting(standardMinutes);
  return usual == STANDARD_ALL_YEAR && added ? (uint8_t)AHEAD_ALL_YEAR : usual;
}

}  // namespace localclock

#endif  // TANKALARM_LOCAL_CLOCK_H
