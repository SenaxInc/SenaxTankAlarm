// TankAlarm_PanelWeather.h - what the weather forecast said for a solar site, for the text of its
// solar panel alarm.
//
// Needs ArduinoJson, TankAlarm_PanelDay.h and NwsHttp.h, and nothing of Arduino or mbed, so
// tests/host/panel_weather compiles this exact file with a PC compiler.
//
// A panel under snow and a panel that failed look the same from the client: no sun. The text of
// the alarm used to name both, also on a cloudy day with no snow about (issue 360). Now it names
// snow only where the National Weather Service forecast some for the site.
//
// The service's forecast for a place (api.weather.gov, /gridpoints/{office}/{x},{y}) runs from
// about six hours before it was made to a week ahead. An alarm tells of the 26 hours before it, or
// of days when it is repeated, which that forecast no longer has. So the server asks for each solar
// site's forecast a few times a day (servicePanelWeather() in the sketch) and keeps what it said,
// period by period, in a short record (takeForecast()). An alarm is judged by the record and by the
// client's daily reports (weatherOf()): it waits for no network, and where the record says nothing,
// neither does the text.
//
// The record is a line of text, in memory as in the file of the clients' metadata: the number of
// its first period, a colon, and two characters for each period. Periods are the six hours from
// 00:00, 06:00, 12:00 and 18:00 UTC, by which the service gives its snow, numbered from 1970.
//   - The first character is the snow: '.' for none, '0' for a trace, and '1' to '9', 'A' to 'Z'
//     and 'a' to 'z' for 1 to 61 tenths of an inch.
//   - The second is the sky by day and the air: 'A' to 'Z' for a cloud cover of 0 to 100% in steps
//     of 4%, in lower case where the period was warm (WARM_C in the mean, with the air of all of it
//     known). A period without daylight, or whose sky is not known, has '0', or '1' where it was
//     warm.
//   - '-' in either place is not known.

#ifndef TANKALARM_PANEL_WEATHER_H
#define TANKALARM_PANEL_WEATHER_H

#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NwsHttp.h"             // the service's dates
#include <TankAlarm_PanelDay.h>  // AlertWeather

namespace panelweather {

static const uint32_t PERIOD_SEC = 6UL * 3600UL;
static const uint8_t PERIOD_HOURS = 6;
static const int PERIODS_BACK = 28;  // a week: what alarms that repeat every day are judged by
static const int PERIODS_KEPT = 36;  // and two days ahead, for a server that cannot ask for a while
// The number of the first period (six digits from 2038 on), the colon, the periods and the NUL.
static const size_t RECORD_SIZE = 6 + 1 + 2 * PERIODS_KEPT + 1;

// Snow does not fall and stay in air of WARM_C (39 F) or more, and THAW_PERIODS of it, a day, are
// taken to clear a panel. Both are rules of thumb: the text says where to look, not what is there.
static const float WARM_C = 4.0f;
static const int THAW_PERIODS = 4;
// Snow can be why a panel lost its sun where it was forecast for a period that began less than
// this long after the last steady sun. Later snow came to a panel that had been without sun for a
// day already: something else is why, and the text says to look for snow first only of the former.
static const uint32_t FIRST_DAY_SEC = 24UL * 3600UL;

static const char NOT_KNOWN = '-';
static const char NO_SNOW = '.';

// By how much a day's count of the time that its polls covered may be over what its profile has room
// for (coveredOf()). A client that has no clock yet after a start counts its polls and has no half
// hour to put them in, and the count is told in whole minutes.
static const uint32_t COVERED_SLACK_SEC = 3600UL;

// ---- The record's characters ----

inline char snowMark(float mm) {
  if (!(mm > 0.0f)) {
    return NO_SNOW;
  }
  const float tenths = mm / 2.54f + 0.5f;  // rounded
  const int n = tenths < 61.0f ? (int)tenths : 61;
  return (char)(n < 10 ? '0' + n : (n < 36 ? 'A' + (n - 10) : 'a' + (n - 36)));
}

// The tenths of an inch that a mark stands for; -1 for no snow, and for what is no mark of snow.
inline int snowTenths(char mark) {
  if (mark >= '0' && mark <= '9') {
    return mark - '0';
  }
  if (mark >= 'A' && mark <= 'Z') {
    return mark - 'A' + 10;
  }
  return mark >= 'a' && mark <= 'z' ? mark - 'a' + 36 : -1;
}

// `cloud` in percent; under 0 for a period without daylight, or whose sky is not known.
inline char airMark(float cloud, bool warm) {
  if (!(cloud >= 0.0f)) {
    return warm ? '1' : '0';
  }
  return (char)((warm ? 'a' : 'A') + (int)((cloud < 100.0f ? cloud : 100.0f) / 4.0f + 0.5f));
}

inline bool isWarm(char mark) { return mark == '1' || (mark >= 'a' && mark <= 'z'); }

// The cloud cover that a mark stands for, in percent; -1 for a period without daylight, or not known.
inline int cloudPercent(char mark) {
  if (mark >= 'A' && mark <= 'Z') {
    return 4 * (mark - 'A');
  }
  return mark >= 'a' && mark <= 'z' ? 4 * (mark - 'a') : -1;
}

struct Marks {
  char snow;
  char air;
};

// What a record says of a period; "not known" for one that it does not hold, and from a record
// that is none.
inline Marks marksOf(const char *record, uint32_t period) {
  Marks marks = {NOT_KNOWN, NOT_KNOWN};
  char *end = nullptr;
  const unsigned long first = strtoul(record, &end, 10);
  if (end == record || *end != ':' || period < first) {
    return marks;
  }
  const char *periods = end + 1;
  const size_t held = strlen(periods) / 2;
  if (period - first < held) {
    marks.snow = periods[2 * (period - first)];
    marks.air = periods[2 * (period - first) + 1];
  }
  return marks;
}

// ---- The service's forecast ----

// The path that asks for a place's cell in the service's grid. The place goes out to a hundredth of a
// degree, about a kilometre: the cells are 2.5 km wide. It is written as short as it goes, since
// the service redirects a request for a place in more digits than it takes, and that is not followed.
// False for no place, and for 0, 0, by which the server marks one that is not known.
inline bool writePointsPath(float latitude, float longitude, char *out, size_t size) {
  if (!(latitude >= -90.0f && latitude <= 90.0f && longitude >= -180.0f && longitude <= 180.0f) ||
      (latitude == 0.0f && longitude == 0.0f)) {
    return false;
  }
  char number[2][12];
  for (int i = 0; i < 2; ++i) {
    snprintf(number[i], sizeof(number[i]), "%.2f", (double)(i == 0 ? latitude : longitude));
    char *end = number[i] + strlen(number[i]);
    while (end[-1] == '0') {
      *--end = '\0';
    }
    if (end[-1] == '.') {
      end[-1] = '\0';
    }
    if (strcmp(number[i], "-0") == 0) {
      snprintf(number[i], sizeof(number[i]), "0");
    }
  }
  const int length = snprintf(out, size, "/points/%s,%s", number[0], number[1]);
  return length > 0 && (size_t)length < size;
}

inline void pointsFilter(JsonDocument *filter) {
  filter->clear();
  (*filter)["properties"]["gridId"] = true;
  (*filter)["properties"]["gridX"] = true;
  (*filter)["properties"]["gridY"] = true;
}

// The cell that the service names: its office, of three letters, and its place in the office's grid.
inline bool readGrid(JsonVariantConst answer, char (&office)[4], uint16_t *x, uint16_t *y) {
  JsonVariantConst cell = answer["properties"];
  const char *name = cell["gridId"] | "";
  if (strlen(name) != 3 || strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != 3 || !cell["gridX"].is<uint16_t>() ||
      !cell["gridY"].is<uint16_t>()) {
    return false;
  }
  memcpy(office, name, sizeof(office));
  *x = cell["gridX"].as<uint16_t>();
  *y = cell["gridY"].as<uint16_t>();
  return true;
}

// The path that asks for a cell's forecast.
inline bool writeForecastPath(const char *office, uint16_t x, uint16_t y, char *out, size_t size) {
  const int length = snprintf(out, size, "/gridpoints/%s/%u,%u", office, (unsigned)x, (unsigned)y);
  return length > 0 && (size_t)length < size;
}

// A time and how long it lasts, as the service writes them: "2026-12-21T06:00:00+00:00/PT6H",
// ".../P1DT12H". False for a text that is no such interval, or one of no time or of over 31 days.
inline bool readInterval(const char *text, uint32_t *start, uint32_t *seconds) {
  const char *slash = strchr(text, '/');
  char time[40];
  double at = 0.0;
  if (slash == nullptr || (size_t)(slash - text) >= sizeof(time)) {
    return false;
  }
  memcpy(time, text, (size_t)(slash - text));
  time[slash - text] = '\0';
  if (!nwsParseIso8601(time, &at) || slash[1] != 'P') {
    return false;
  }
  const uint32_t longest = 31UL * 86400UL;
  uint32_t lasts = 0;
  bool clock = false;  // past the "T", in the hours, minutes and seconds
  for (const char *part = slash + 2; *part != '\0'; ++part) {
    if (!clock && *part == 'T') {
      clock = true;
      ++part;
    }
    uint32_t count = 0;
    const char *digits = part;
    for (; *part >= '0' && *part <= '9' && count <= longest; ++part) {
      count = count * 10 + (uint32_t)(*part - '0');
    }
    const uint32_t unit = clock ? (*part == 'H' ? 3600UL : (*part == 'M' ? 60UL : (*part == 'S' ? 1UL : 0)))
                                : (*part == 'D' ? 86400UL : 0);
    if (part == digits || unit == 0 || count > longest / unit) {
      return false;
    }
    lasts += count * unit;
  }
  if (lasts == 0 || lasts > longest) {
    return false;
  }
  *start = (uint32_t)at;
  *seconds = lasts;
  return true;
}

// The parts of the service's answer that are used: about a seventh of its 300 KB.
inline void forecastFilter(JsonDocument *filter) {
  filter->clear();
  (*filter)["properties"]["snowfallAmount"] = true;
  (*filter)["properties"]["skyCover"] = true;
  (*filter)["properties"]["temperature"] = true;
}

// What a forecast says of the periods that a record keeps at a time.
class Forecast {
 public:
  // The record's periods at the time `now`. The place's longitude tells when its day is.
  Forecast(uint32_t now, float longitude) : first_(now / PERIOD_SEC - PERIODS_BACK), longitude_(longitude) {
    memset(sums_, 0, sizeof(sums_));
  }

  // Reads the answer. False when none of its three layers says anything of these periods.
  bool read(JsonVariantConst answer) {
    JsonVariantConst layers = answer["properties"];
    bool any = false;
    eachValue(layers["snowfallAmount"], ":mm", [&](uint32_t start, uint32_t seconds, float mm) {
      // Shared among the periods by the time of it in each.
      for (uint32_t at = start; at < start + seconds;) {
        uint32_t end = (at / PERIOD_SEC + 1) * PERIOD_SEC;
        if (end > start + seconds) {
          end = start + seconds;
        }
        if (Sums *sums = sumsAt(at)) {
          sums->snowMm += mm * (float)(end - at) / (float)seconds;
          sums->snowSec += end - at;
          any = true;
        }
        at = end;
      }
    });
    eachValue(layers["skyCover"], ":percent", [&](uint32_t start, uint32_t seconds, float percent) {
      eachHour(start, seconds, [&](uint32_t middle, Sums *sums) {
        ++sums->skyHours;
        if (isDay(middle)) {
          sums->cloud += percent;
          ++sums->cloudHours;
        }
        any = true;
      });
    });
    eachValue(layers["temperature"], ":degC", [&](uint32_t start, uint32_t seconds, float degrees) {
      eachHour(start, seconds, [&](uint32_t, Sums *sums) {
        sums->air += degrees;
        ++sums->airHours;
        sums->warmHours += degrees >= WARM_C ? 1 : 0;
        any = true;
      });
    });
    return any;
  }

  uint32_t first() const { return first_; }

  // Puts what the forecast says of a period (counted from first()) into the period's marks: of its
  // snow, its sky and its air, each by itself, as an answer can lack one of them. What it says of a
  // part of a period does not take the place of what one before it said of more: the service's
  // answer begins in the middle of a day, and only later answers have the end of it. Nor does it
  // make the period a warm one, which stands for six hours in which snow melts. But a period has
  // at least the snow of its part, also where one before it said that there would be less, or none.
  void put(int i, Marks *marks) const {
    const Sums &sums = sums_[i];
    const char snow = snowMark(sums.snowMm);
    if (sums.snowSec >= PERIOD_SEC || snowTenths(snow) > snowTenths(marks->snow)) {
      marks->snow = snow;
    } else if (snow == NO_SNOW && sums.warmHours >= PERIOD_HOURS) {
      marks->snow = NO_SNOW;  // too warm for any, also where the forecast leaves the snow out
    }
    if (sums.skyHours + sums.airHours == 0) {
      return;
    }
    float cloud = (float)cloudPercent(marks->air);
    if (sums.skyHours >= PERIOD_HOURS || cloud < 0.0f) {
      cloud = sums.cloudHours > 0 ? sums.cloud / (float)sums.cloudHours : -1.0f;
    }
    marks->air = airMark(cloud, sums.airHours >= PERIOD_HOURS ? sums.air >= WARM_C * (float)sums.airHours
                                                              : isWarm(marks->air));
  }

 private:
  struct Sums {
    float snowMm;
    uint32_t snowSec;     // the time of the period that the snow is known for
    float cloud;          // percent, over the hours of daylight
    float air;            // degrees C, over its hours
    uint16_t skyHours;    // the hours that the sky is known for
    uint16_t cloudHours;  // of skyHours, those of daylight
    uint16_t airHours;
    uint16_t warmHours;   // of airHours, those of WARM_C or more
  };

  Sums *sumsAt(uint32_t at) {
    const uint32_t period = at / PERIOD_SEC;
    return period >= first_ && period - first_ < (uint32_t)PERIODS_KEPT ? &sums_[period - first_] : nullptr;
  }

  // From 8 to 16 by the sun, whose noon is four minutes later for each degree to the west.
  bool isDay(uint32_t at) const {
    const uint32_t hour = (uint32_t)((int64_t)at + (int32_t)(longitude_ * 240.0f)) % 86400UL / 3600UL;
    return hour >= 8 && hour < 16;
  }

  // Calls use(start, seconds, value) for each value of a layer in the unit it is known by. An entry
  // that cannot be read is passed over, and the time it stood for is then not known.
  template <typename Use>
  static void eachValue(JsonVariantConst layer, const char *unit, Use use) {
    const char *uom = layer["uom"] | "";
    const size_t length = strlen(uom);
    if (length < strlen(unit) || strcmp(uom + length - strlen(unit), unit) != 0) {
      return;
    }
    for (JsonVariantConst entry : layer["values"].as<JsonArrayConst>()) {
      uint32_t start, seconds;
      if (entry["value"].is<float>() && readInterval(entry["validTime"] | "", &start, &seconds)) {
        use(start, seconds, entry["value"].as<float>());
      }
    }
  }

  template <typename Use>
  void eachHour(uint32_t start, uint32_t seconds, Use use) {
    for (uint32_t middle = start + 1800UL; middle < start + seconds; middle += 3600UL) {
      if (Sums *sums = sumsAt(middle)) {
        use(middle, sums);
      }
    }
  }

  uint32_t first_;
  float longitude_;
  Sums sums_[PERIODS_KEPT];
};

// Takes a forecast into a record: its periods are then the forecast's, with what the record said
// before where the forecast does not say more. `record` holds RECORD_SIZE bytes.
inline void takeForecast(char *record, const Forecast &forecast) {
  char before[RECORD_SIZE];
  snprintf(before, sizeof(before), "%s", record);
  int length = snprintf(record, RECORD_SIZE, "%lu:", (unsigned long)forecast.first() % 1000000UL);
  for (int i = 0; i < PERIODS_KEPT; ++i) {
    Marks marks = marksOf(before, forecast.first() + (uint32_t)i);
    forecast.put(i, &marks);
    record[length++] = marks.snow;
    record[length++] = marks.air;
  }
  record[length] = '\0';
}

// ---- An alarm's weather ----

// The service's words for a sky by day (its directive 10-503), from the cloud cover in percent.
inline const char *skyWords(int cloud) {
  return cloud <= 25   ? "sunny"
         : cloud <= 50 ? "mostly sunny"
         : cloud <= 69 ? "partly sunny"
         : cloud <= 87 ? "mostly cloudy"
                       : "cloudy";
}

// The days from one period to another: "Dec 19", "Dec 19 to 21", "Dec 31 to Jan 2". A period's day
// is the one that its middle has at the place, by the sun.
inline void writeDays(uint32_t firstPeriod, uint32_t lastPeriod, float longitude, char *out, size_t size) {
  static const char MONTHS[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const char *month[2];
  unsigned day[2];
  for (int i = 0; i < 2; ++i) {
    const int64_t at = (int64_t)(i == 0 ? firstPeriod : lastPeriod) * PERIOD_SEC + PERIOD_SEC / 2 +
                       (int32_t)(longitude * 240.0f);
    int y, m, d;
    nwsCivilFromDays((int32_t)(at / 86400), &y, &m, &d);
    month[i] = MONTHS[(unsigned)(m - 1) % 12U];
    day[i] = (unsigned)d % 32U;
  }
  if (month[0] != month[1]) {
    snprintf(out, size, "%s %u to %s %u", month[0], day[0], month[1], day[1]);
  } else if (day[0] != day[1]) {
    snprintf(out, size, "%s %u to %u", month[0], day[0], day[1]);
  } else {
    snprintf(out, size, "%s %u", month[0], day[0]);
  }
}

// Whether the profile of one of a client's days shows a half hour (UTC seconds / SLOT_SEC) without sun.
inline bool hadNoSun(const panelday::Strip &days, uint32_t half) {
  const uint8_t slot = (uint8_t)(half % panelday::SLOTS);
  for (uint8_t i = 0; i < days.size(); ++i) {
    if (panelday::heldHalf(days.at(i).end, slot) == half &&
        panelday::levelAt(days.at(i), slot) == panelday::LEVEL_NO_SUN) {
      return true;
    }
  }
  return false;
}

// How much of one of a client's days its polls covered, in seconds: the day is `day`, and began at
// `began`, with the daily report before it. False where the count is not that of this day.
//
// The report tells it to the minute ("seen"). The client keeps that count in the state that it writes
// to flash: every six hours, and when a daily report has gone out, where the day ends. If the write
// after a report fails and a restart follows before the next one, the client goes on from the copy of
// before the report, which holds the count of the day that the report told. The next report then tells
// the time of two days as one day's. An alarm's hours come from the same copy: they lack what the
// polls covered between that copy and the restart, and the report before has its part of that.
//
// A day's profile does not go wrong so: its half hours are placed by the clock, and the client empties
// each that no poll came in (panelday::Watch). So the count is held against it. A profile has room for
// what it knows, for less than SLOT_MIN_SEC in each half hour that it does not know, and for the
// report's own half hour and a day's time from before the profile, which are in none. A count that is
// over that by more than COVERED_SLACK_SEC is not this day's alone: then nobody knows what the hours
// of an alarm are worth, and the server does not tell since when there was no sun (lastSunOf()). Of
// any other count no more is taken than the profile knows.
//
// This does not see a copy that held no more than about an hour of its day: that of a client which had
// been off for most of the day, or one from just after a report where every write since has failed, the
// next report's among them. The count then fits its profile, while the hours lack what the polls covered
// between the copy and the restart. Of that, the reports from before the restart have told up to the six
// hours between two writes where one write failed, and a day or more after a row of them: what
// lastSunOf() gives can then be that much too late, unless the reports show no sun in the time that
// such hours leave for it, which it looks for. Past that, only the client could tell the server that it
// went back, and its notes do not.
inline bool coveredOf(const panelday::DayMark &day, uint32_t began, uint32_t *covered) {
  if (day.end <= began) {
    return false;
  }
  const uint32_t reportHalf = day.end - day.end % panelday::SLOT_SEC;  // where the report's own half hour begins
  // The day's time in half hours that the profile knows, and the most that polls can have covered of the
  // rest: at first, of the report's own half hour.
  uint32_t known = 0;
  uint32_t room = day.end - (began > reportHalf ? began : reportHalf);
  for (uint8_t slot = 0; slot < panelday::SLOTS; ++slot) {
    const uint32_t ends = (panelday::heldHalf(day.end, slot) + 1UL) * panelday::SLOT_SEC;
    if (ends <= began) {
      continue;  // a half hour of the day before
    }
    const uint32_t part = ends - began < panelday::SLOT_SEC ? ends - began : panelday::SLOT_SEC;
    if (panelday::levelAt(day, slot) != panelday::LEVEL_UNKNOWN) {
      known += part;
    } else {
      room += part < panelday::SLOT_MIN_SEC ? part : panelday::SLOT_MIN_SEC - 1UL;
    }
  }
  const uint32_t profile = (uint32_t)panelday::SLOTS * panelday::SLOT_SEC;
  if (reportHalf >= profile && reportHalf - profile > began) {
    room += reportHalf - profile - began;  // a day longer than its profile
  }
  const uint32_t seen = day.seenMin * 60UL;
  if (seen > known + room + COVERED_SLACK_SEC) {
    return false;
  }
  *covered = seen < known ? seen : known;
  return true;
}

// The earliest that a panel can have had its last steady sun, for an alarm at the time `at` that tells
// of `hours` without it: in UTC seconds, 0 where the client's daily reports do not tell.
//
// The hours are the time since that sun that the client's polls covered, rounded down. What they
// missed comes on top (the client was off, or its line to the charger was down). A report tells how
// much of its day they covered, but of the time since the last report nobody knows it yet. So the
// hours are counted back from that report, through the covered time of one day after the other. In
// the day that they end in, the rest of the covered time was before that sun, which so came at least
// that long after the day began. Where the hours reach a day whose count is not its own (coveredOf()),
// they are not those since the sun either, and this gives 0.
//
// From there on, the half hours that a report shows without sun are passed over. The first that
// has sun ends this, also when it was a burst too short to be steady: five minutes of sun are enough
// for a half hour to show it, and steady sun takes ten in a row (SUN_BACK_SEC).
//
// That sun was `hours` before the alarm or longer ago. Where the reports show every half hour up to
// then without sun, they and the hours do not agree, and this gives 0. Steady sun leaves a half hour
// that shows it, unless the client had no clock, so it is most likely the hours that are too few: those
// of a client that went on from an old copy of its state are (coveredOf()), also where no count shows it.
inline uint32_t lastSunOf(const panelday::Strip &days, uint32_t at, uint32_t hours) {
  uint32_t left = (hours + 1UL) * 3600UL;
  for (uint8_t i = days.size(); i-- > 1;) {
    const panelday::DayMark &day = days.at(i);
    const panelday::DayMark &before = days.at(i - 1);
    if (day.end > at) {
      continue;  // from after the alarm
    }
    if (!panelday::hasProfile(day) || !panelday::hasProfile(before)) {
      return 0;  // its end can be when its note arrived, later than its report was made
    }
    uint32_t covered = 0;
    if (!coveredOf(day, before.end, &covered)) {
      return 0;  // the client went on from an older copy of its state: its hours are not those since the sun
    }
    if (covered < left) {
      left -= covered;
      continue;
    }
    const uint32_t earliest = before.end + (covered - left);
    // Of the ten minutes of steady sun, five or more were in the half hour that it ended in, or in
    // the one before.
    for (uint32_t half = earliest / panelday::SLOT_SEC - 1UL; half <= (at - hours * 3600UL) / panelday::SLOT_SEC;
         ++half) {
      if (!hadNoSun(days, half)) {
        return half * panelday::SLOT_SEC;
      }
    }
    return 0;  // no sun in the time that the hours leave for it
  }
  return 0;
}

// What a record says of an alarm at the time `at` of `hours` without steady sun, for its text.
// `sunAt` is the earliest that the last steady sun can have been (lastSunOf()).
//
// Snow that covers the panel fell after the last steady sun. So the periods from the one of that
// sun on count, the alarm's own among them. Snow with THAW_PERIODS of warm air since is taken to
// be gone. A tenth of an inch is snow, a trace is not.
//
// Such snow can be why the sun was lost where the first of it was forecast for the day after that
// sun: for a period that began less than FIRST_DAY_SEC after it, and before the alarm's own, as
// snow of the last few hours is not why there was no sun the day before. Only then does the text
// say to look for snow first (WEATHER_SNOW). Where all of it was forecast for later, the panel had
// been without sun for a day when it came: the text tells it as it was forecast, and where to look
// stays what the panel's input read (WEATHER_LATE_SNOW).
//
// "No snow" is said only where the record knows every period, the alarm's own among them, and
// none of them had so much as a trace, or snow that is gone.
//
// `hours` is what the client's polls covered, and does not have the time that they missed (the
// client was off, or its line to the charger was down): then the last steady sun was longer ago.
// Snow of the last `hours` is snow since that sun all the same, and snow that is late by the hours
// is later still by that sun. But that there was none is said only of all the time since `sunAt`.
// Where that is not known it is 0, which no record reaches back to.
inline void weatherOf(const char *record, uint32_t at, uint32_t hours, uint32_t sunAt, float longitude,
                      panelday::AlertWeather *weather) {
  memset(weather, 0, sizeof(*weather));  // WEATHER_NOT_KNOWN
  const uint32_t last = at / PERIOD_SEC;
  if (hours == 0 || at / 3600UL <= hours) {
    return;
  }
  const uint32_t sunBy = at - hours * 3600UL;  // the latest that the last steady sun can have been
  const uint32_t first = sunBy / PERIOD_SEC;
  bool noSnow = true;
  int warm = 0;       // warm periods between the one looked at and the alarm's
  int tenths = 0;     // of the snow that can still be there
  uint32_t snowFrom = 0;
  uint32_t snowTo = 0;
  int cloud = 0;
  int cloudPeriods = 0;
  for (uint32_t period = last;; --period) {
    const Marks marks = marksOf(record, period);
    const int snow = snowTenths(marks.snow);
    noSnow = noSnow && marks.snow == NO_SNOW;
    if (snow > 0 && warm < THAW_PERIODS) {
      snowTo = tenths == 0 ? period : snowTo;
      snowFrom = period;
      tenths += snow;
    }
    warm += period < last && isWarm(marks.air) ? 1 : 0;
    if (cloudPercent(marks.air) >= 0) {
      cloud += cloudPercent(marks.air);
      ++cloudPeriods;
    }
    if (period == first) {
      break;
    }
  }
  for (uint32_t period = first; noSnow && period > sunAt / PERIOD_SEC;) {
    noSnow = marksOf(record, --period).snow == NO_SNOW;
  }
  if (tenths > 0) {
    const bool firstDay = snowFrom < last && (uint64_t)snowFrom * PERIOD_SEC < (uint64_t)sunBy + FIRST_DAY_SEC;
    weather->snow = firstDay ? panelday::WEATHER_SNOW : panelday::WEATHER_LATE_SNOW;
    weather->snowTenths = (uint16_t)tenths;
    writeDays(snowFrom, snowTo, longitude, weather->snowDays, sizeof(weather->snowDays));
  } else if (noSnow) {
    weather->snow = panelday::WEATHER_NO_SNOW;
    weather->sky = cloudPeriods > 0 ? skyWords((cloud + cloudPeriods / 2) / cloudPeriods) : nullptr;
  }
}

}  // namespace panelweather

#endif  // TANKALARM_PANEL_WEATHER_H
