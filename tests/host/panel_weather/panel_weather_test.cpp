// Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_PanelWeather.h: the forecasts that the
// server keeps for a solar site, and what of them goes into the text of its solar panel alarm.
//
//   make -C tests/host/panel_weather test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
//
// The service's answers are made up here, in the shape of its own: the layers with their units,
// snow in six-hour intervals that the forecast's first hour cuts, hours that are alike put together,
// and other layers around them that are to be passed over. The walk at the end makes up a weather,
// has it forecast every six hours but for the times that the service cannot be reached, and holds
// what the record says of an alarm against that weather.

#include <TankAlarm_PanelDay.h>

#include "TankAlarm_PanelWeather.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace panelweather;
using panelday::AlertWeather;

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;

#define CHECK(cond)                                          \
  do {                                                       \
    ++gChecks;                                               \
    if (!(cond)) {                                           \
      ++gFailures;                                           \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                        \
  } while (0)

#define CHECK_TEXT(got, want)                                                                 \
  do {                                                                                        \
    ++gChecks;                                                                                \
    const std::string g(got), w(want);                                                        \
    if (g != w) {                                                                             \
      ++gFailures;                                                                            \
      printf("FAIL %s:%d: %s\n  got  %s\n  want %s\n", __FILE__, __LINE__, #got, g.c_str(), w.c_str()); \
    }                                                                                         \
  } while (0)

static uint32_t utc(const char *text) {
  double at = 0.0;
  if (!nwsParseIso8601(text, &at)) {
    printf("not a time: %s\n", text);
    exit(2);
  }
  return (uint32_t)at;
}

static std::string iso(uint32_t at) {
  int y, m, d;
  nwsCivilFromDays((int32_t)(at / 86400), &y, &m, &d);
  char out[40];
  snprintf(out, sizeof(out), "%04d-%02d-%02dT%02u:%02u:%02u+00:00", y, m, d, (unsigned)(at / 3600 % 24),
           (unsigned)(at / 60 % 60), (unsigned)(at % 60));
  return out;
}

// ---- The marks ----

static void testMarks() {
  CHECK(snowMark(0.0f) == '.' && snowMark(-1.0f) == '.' && snowMark(NAN) == '.');
  CHECK(snowMark(0.1f) == '0' && snowMark(1.26f) == '0');  // a trace: under half a tenth of an inch
  CHECK(snowMark(1.28f) == '1' && snowMark(2.54f) == '1');
  CHECK(snowMark(25.4f) == 'A' && snowMark(101.6f) == 'e');    // 1 in, 4 in
  CHECK(snowMark(154.9f) == 'z' && snowMark(156.2f) == 'z' && snowMark(1e9f) == 'z' && snowMark(INFINITY) == 'z');
  for (int tenths = 1; tenths <= 61; ++tenths) {
    CHECK(snowTenths(snowMark(2.54f * (float)tenths)) == tenths);
  }
  CHECK(airMark(0.0f, false) == 'A' && airMark(100.0f, false) == 'Z' && airMark(75.0f, true) == 't');
  CHECK(airMark(250.0f, true) == 'z' && airMark(INFINITY, false) == 'Z');
  CHECK(airMark(-1.0f, false) == '0' && airMark(-1.0f, true) == '1' && airMark(NAN, false) == '0');
  for (int cloud = 0; cloud <= 100; ++cloud) {
    for (int warm = 0; warm < 2; ++warm) {
      const char mark = airMark((float)cloud, warm != 0);
      CHECK(abs(cloudPercent(mark) - cloud) <= 2 && isWarm(mark) == (warm != 0));
    }
  }
  // What is no mark says nothing.
  for (int c = 1; c < 256; ++c) {
    const char mark = (char)c;
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    const bool digit = c >= '0' && c <= '9';
    CHECK((snowTenths(mark) >= 0) == (letter || digit));
    CHECK((cloudPercent(mark) >= 0) == letter);
    CHECK(isWarm(mark) == (c == '1' || (c >= 'a' && c <= 'z')));
    CHECK(!(letter || c == '0' || c == '1') || airMark((float)cloudPercent(mark), isWarm(mark)) == mark);
  }
}

// ---- Asking for a place ----

static std::string pointsPath(float latitude, float longitude) {
  char path[40];
  return writePointsPath(latitude, longitude, path, sizeof(path)) ? path : "none";
}

static void testPlaces() {
  CHECK_TEXT(pointsPath(36.1539f, -95.9929f), "/points/36.15,-95.99");
  CHECK_TEXT(pointsPath(38.8951f, -77.0364f), "/points/38.9,-77.04");  // no zeros at the end
  CHECK_TEXT(pointsPath(40.0f, -100.001f), "/points/40,-100");
  CHECK_TEXT(pointsPath(0.001f, -0.001f), "/points/0,0");  // a place by 0, 0, not the mark for none
  CHECK_TEXT(pointsPath(64.84f, -147.72f), "/points/64.84,-147.72");
  CHECK_TEXT(pointsPath(-14.33f, -170.7f), "/points/-14.33,-170.7");
  CHECK_TEXT(pointsPath(90.0f, 180.0f), "/points/90,180");
  CHECK_TEXT(pointsPath(0.0f, 0.0f), "none");
  CHECK_TEXT(pointsPath(90.1f, 10.0f), "none");
  CHECK_TEXT(pointsPath(10.0f, -180.1f), "none");
  CHECK_TEXT(pointsPath(NAN, 10.0f), "none");
  CHECK_TEXT(pointsPath(10.0f, INFINITY), "none");
  char path[21];
  CHECK(writePointsPath(36.1539f, -95.9929f, path, 21) && !writePointsPath(36.1539f, -95.9929f, path, 20));

  JsonDocument filter, answer;
  pointsFilter(&filter);
  const char *points =
      "{\"@context\":[\"https://geojson.org/geojson-ld/geojson-context.jsonld\",{\"@version\":\"1.1\"}],"
      "\"id\":\"https://api.weather.gov/points/36.15,-95.99\",\"type\":\"Feature\","
      "\"geometry\":{\"type\":\"Point\",\"coordinates\":[-95.99,36.15]},"
      "\"properties\":{\"cwa\":\"TSA\",\"gridId\":\"TSA\",\"gridX\":44,\"gridY\":104,"
      "\"forecast\":\"https://api.weather.gov/gridpoints/TSA/44,104/forecast\","
      "\"relativeLocation\":{\"properties\":{\"city\":\"Somewhere\",\"distance\":{\"value\":2300}}}}}";
  CHECK(deserializeJson(answer, points, DeserializationOption::Filter(filter)) == DeserializationError::Ok);
  CHECK_TEXT(answer.as<std::string>(), "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":44,\"gridY\":104}}");
  char office[4] = "";
  uint16_t x = 0, y = 0;
  CHECK(readGrid(answer, office, &x, &y) && strcmp(office, "TSA") == 0 && x == 44 && y == 104);
  char out[40];
  CHECK(writeForecastPath(office, x, y, out, sizeof(out)));
  CHECK_TEXT(out, "/gridpoints/TSA/44,104");
  CHECK(!writeForecastPath(office, x, y, out, 22) && writeForecastPath(office, x, y, out, 23));

  static const char *const kNoCell[] = {
      "{}", "[]", "null", "{\"properties\":null}", "{\"properties\":{\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"TSAX\",\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"TS\",\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"T/A\",\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"tsa\",\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":7,\"gridX\":44,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":\"44\",\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":44}}",
      "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":-1,\"gridY\":104}}",
      "{\"properties\":{\"gridId\":\"TSA\",\"gridX\":44,\"gridY\":70000}}"};
  for (const char *text : kNoCell) {
    strcpy(office, "KEP");
    x = y = 9;
    CHECK(deserializeJson(answer, text) == DeserializationError::Ok);
    CHECK(!readGrid(answer, office, &x, &y) && strcmp(office, "KEP") == 0 && x == 9 && y == 9);
  }
}

// ---- Intervals ----

static void testIntervals() {
  const uint32_t six = utc("2026-12-21T06:00:00Z");
  struct {
    const char *text;
    uint32_t start;
    uint32_t seconds;
  } const kGood[] = {
      {"2026-12-21T06:00:00+00:00/PT6H", six, 6 * 3600},
      {"2026-12-21T06:00:00Z/PT1H", six, 3600},
      {"2026-12-21T00:00:00-06:00/PT3H", six, 3 * 3600},
      {"2026-12-21T06:00:00+00:00/P1DT12H", six, 36 * 3600},
      {"2026-12-21T06:00:00+00:00/P7DT14H", six, 182 * 3600},
      {"2026-12-21T06:00:00+00:00/P2D", six, 2 * 86400},
      {"2026-12-21T06:00:00+00:00/PT90M", six, 5400},
      {"2026-12-21T06:00:00+00:00/PT1H30M15S", six, 5415},
      {"2026-12-21T06:00:00+00:00/P31D", six, 31 * 86400},
      {"2026-12-21T06:00:00+00:00/PT0H1M", six, 60},
  };
  for (const auto &good : kGood) {
    uint32_t start = 1, seconds = 1;
    CHECK(readInterval(good.text, &start, &seconds) && start == good.start && seconds == good.seconds);
  }
  static const char *const kBad[] = {
      "", "/", "/PT6H", "2026-12-21T06:00:00+00:00", "2026-12-21T06:00:00+00:00/", "2026-12-21T06:00:00+00:00/P",
      "2026-12-21T06:00:00+00:00/PT", "2026-12-21T06:00:00+00:00/P1DT", "2026-12-21T06:00:00+00:00/T6H",
      "2026-12-21T06:00:00+00:00/PT6", "2026-12-21T06:00:00+00:00/P6H", "2026-12-21T06:00:00+00:00/PT6D",
      "2026-12-21T06:00:00+00:00/PTH", "2026-12-21T06:00:00+00:00/P1W", "2026-12-21T06:00:00+00:00/P1M",
      "2026-12-21T06:00:00+00:00/PT6HT1M", "2026-12-21T06:00:00+00:00/PT-6H", "2026-12-21T06:00:00+00:00/PT6.5H",
      "2026-12-21T06:00:00+00:00/PT0H", "2026-12-21T06:00:00+00:00/P0D", "2026-12-21T06:00:00+00:00/P31DT1H",
      "2026-12-21T06:00:00+00:00/P32D", "2026-12-21T06:00:00+00:00/PT4294967297S",
      "2026-12-21T06:00:00+00:00/PT99999999999999999999H", "2026-12-21/PT6H", "2026-02-30T06:00:00+00:00/PT6H",
      "2026-12-21T06:00:00+00:00 and some more text before it/PT6H", "PT6H/2026-12-21T06:00:00+00:00",
      "2026-12-21T06:00:00+00:00/2026-12-21T12:00:00+00:00"};
  for (const char *bad : kBad) {
    uint32_t start = 7, seconds = 9;
    CHECK(!readInterval(bad, &start, &seconds) && start == 7 && seconds == 9);
  }
}

// ---- Forecasts ----

// The service's answer, put together layer by layer.
struct Answer {
  std::string layers;
  void add(const char *name, const char *uom, const std::string &values) {
    layers += std::string(layers.empty() ? "" : ",") + "\"" + name + "\":{";
    if (uom != nullptr) {
      layers += std::string("\"uom\":\"") + uom + "\",";
    }
    layers += "\"values\":[" + values + "]}";
  }
  std::string text() const {
    return "{\"@context\":[\"https://geojson.org/geojson-ld/geojson-context.jsonld\",{\"wx\":\"https://api.weather.gov/"
           "ontology#\"}],\"id\":\"https://api.weather.gov/gridpoints/TSA/44,104\",\"type\":\"Feature\",\"geometry\":"
           "{\"type\":\"Polygon\",\"coordinates\":[[[-95.9,36.1],[-95.9,36.2],[-95.8,36.2]]]},\"properties\":{" +
           layers + "}}";
  }
};

static std::string entry(const std::string &time, const char *value) {
  return "{\"validTime\":\"" + time + "\",\"value\":" + value + "}";
}

static std::string entry(uint32_t start, unsigned hours, double value) {
  char number[40];
  snprintf(number, sizeof(number), "%.15g", value);
  char lasts[24];
  if (hours >= 24 && hours % 24 == 0) {
    snprintf(lasts, sizeof(lasts), "/P%uD", hours / 24);
  } else if (hours > 24) {
    snprintf(lasts, sizeof(lasts), "/P%uDT%uH", hours / 24, hours % 24);
  } else {
    snprintf(lasts, sizeof(lasts), "/PT%uH", hours);
  }
  return entry(iso(start) + lasts, number);
}

static std::string join(const std::vector<std::string> &parts) {
  std::string out;
  for (const std::string &part : parts) {
    out += (out.empty() ? "" : ",") + part;
  }
  return out;
}

// Takes an answer into a record, as the server does. False when it says nothing of the time.
static bool take(std::string *record, const Answer &answer, uint32_t now, float longitude) {
  JsonDocument filter, doc;
  forecastFilter(&filter);
  if (deserializeJson(doc, answer.text(), DeserializationOption::Filter(filter)) != DeserializationError::Ok) {
    CHECK(false);
    return false;
  }
  Forecast forecast(now, longitude);
  if (!forecast.read(doc)) {
    return false;
  }
  char room[RECORD_SIZE];
  snprintf(room, sizeof(room), "%s", record->c_str());
  takeForecast(room, forecast);
  *record = room;
  return true;
}

// The marks of a period by its first hour, "??" from a record that does not hold it.
static std::string marksAt(const std::string &record, const char *start) {
  const uint32_t period = utc(start) / PERIOD_SEC;
  CHECK(period * PERIOD_SEC == utc(start));
  const Marks marks = marksOf(record.c_str(), period);
  return std::string(1, marks.snow) + marks.air;
}

static const float kWest = -96.0f;  // solar noon at 18:24 UTC

static void testOneForecast() {
  const uint32_t now = utc("2026-12-21T16:12:00Z");
  std::string record;
  Answer answer;
  answer.add("temperature", "wmoUnit:degC",
             join({entry(utc("2026-12-21T09:00:00Z"), 15, 3.5), entry(utc("2026-12-22T00:00:00Z"), 12, 4.0),
                   entry(utc("2026-12-22T12:00:00Z"), 3, 0.0), entry(utc("2026-12-22T15:00:00Z"), 3, 8.0)}));
  answer.add("weather", nullptr,
             "{\"validTime\":\"2026-12-21T09:00:00+00:00/PT9H\",\"value\":[{\"coverage\":\"chance\",\"weather\":\"snow\","
             "\"intensity\":\"light\",\"visibility\":{\"unitCode\":\"wmoUnit:km\",\"value\":null},\"attributes\":[]}]}");
  answer.add("skyCover", "wmoUnit:percent",
             join({entry(utc("2026-12-21T09:00:00Z"), 9, 48), entry(utc("2026-12-21T18:00:00Z"), 2, 100),
                   entry(utc("2026-12-21T20:00:00Z"), 24, 20)}));
  answer.add("snowfallAmount", "wmoUnit:mm",
             join({entry(utc("2026-12-21T09:00:00Z"), 3, 5.0), entry(utc("2026-12-21T12:00:00Z"), 6, 0),
                   entry(utc("2026-12-21T18:00:00Z"), 6, 0.3), entry(utc("2026-12-22T00:00:00Z"), 12, 50.8)}));
  answer.add("quantitativePrecipitation", "wmoUnit:mm", entry(utc("2026-12-21T09:00:00Z"), 24, 9.0));
  CHECK(take(&record, answer, now, kWest));

  // The record begins a week before the period that is on, and holds nine days.
  char first[8];
  snprintf(first, sizeof(first), "%lu:", (unsigned long)(utc("2026-12-14T12:00:00Z") / PERIOD_SEC));
  CHECK(record.compare(0, 6, first) == 0 && record.size() == 6 + 2 * PERIODS_KEPT && record.size() < RECORD_SIZE);
  CHECK_TEXT(marksAt(record, "2026-12-14T12:00:00Z"), "--");
  CHECK_TEXT(marksAt(record, "2026-12-21T00:00:00Z"), "--");
  // Three hours of the period before: at least their snow, 0.2 in, and too little of the air.
  CHECK_TEXT(marksAt(record, "2026-12-21T06:00:00Z"), "20");
  // Daylight here is 14:24 to 22:24 UTC by the sun: the hours from 14:00 to 22:00 by their middles.
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), ".M");  // 48%
  CHECK_TEXT(marksAt(record, "2026-12-21T18:00:00Z"), "0P");  // two hours of 100 and two of 20: 60%
  CHECK(cloudPercent('M') == 48 && cloudPercent('P') == 60);
  CHECK_TEXT(marksAt(record, "2026-12-22T00:00:00Z"), "A1");  // 2 in over two periods: 1 in in each
  CHECK_TEXT(marksAt(record, "2026-12-22T06:00:00Z"), "A1");
  CHECK_TEXT(marksAt(record, "2026-12-22T12:00:00Z"), "-f");  // no snow told; 20%; 4 C over its hours is warm
  CHECK_TEXT(marksAt(record, "2026-12-22T18:00:00Z"), "-F");  // two hours of its sky, and no air: not warm
  CHECK_TEXT(marksAt(record, "2026-12-23T00:00:00Z"), "--");

  // The same hours further east or west are another part of the day: in Hawaii 12:00 to 18:00 UTC
  // is night, and in Maine the day ends at 20:35.
  std::string hawaii, maine;
  CHECK(take(&hawaii, answer, now, -157.8f) && take(&maine, answer, now, -68.8f));
  CHECK_TEXT(marksAt(hawaii, "2026-12-21T12:00:00Z"), ".0");
  CHECK_TEXT(marksAt(hawaii, "2026-12-21T18:00:00Z"), "0J");  // from 18:31 on: one hour of 100, four of 20: 36%
  CHECK_TEXT(marksAt(maine, "2026-12-21T12:00:00Z"), ".M");
  CHECK_TEXT(marksAt(maine, "2026-12-21T18:00:00Z"), "0S");  // two hours of 100 and one of 20: 73%
}

static void testWhatIsPassedOver() {
  const uint32_t now = utc("2026-12-21T16:12:00Z");
  const uint32_t noon = utc("2026-12-21T12:00:00Z");
  const std::string empty = "";
  std::string record = empty;
  Answer nothing;
  CHECK(!take(&record, nothing, now, kWest) && record == empty);

  // Units it does not know, layers without values, times long past and far ahead.
  Answer strange;
  strange.add("snowfallAmount", "wmoUnit:cm", entry(noon, 6, 3));
  strange.add("skyCover", nullptr, entry(noon, 6, 50));
  strange.add("temperature", "wmoUnit:degF", entry(noon, 6, 50));
  CHECK(!take(&record, strange, now, kWest) && record == empty);
  Answer bare;
  bare.add("snowfallAmount", "wmoUnit:mm", "");
  bare.add("skyCover", "wmoUnit:percent", "");
  bare.add("temperature", "wmoUnit:degC", "");
  CHECK(!take(&record, bare, now, kWest) && record == empty);
  Answer old;
  old.add("snowfallAmount", "wmoUnit:mm", entry(utc("2026-12-10T12:00:00Z"), 48, 3));
  old.add("temperature", "wmoUnit:degC", entry(utc("2027-01-10T12:00:00Z"), 48, 3));
  CHECK(!take(&record, old, now, kWest) && record == empty);

  // An entry that cannot be read leaves its time not known; the others count.
  Answer holes;
  holes.add("snowfallAmount", "wmoUnit:mm",
            join({entry(iso(noon) + "/PT6H", "null"), entry(iso(noon + 21600) + "/PT6H", "\"7\""),
                  entry(iso(noon + 2 * 21600) + "/6H", "7"), "null", "7", "{}", "{\"value\":3}",
                  entry(noon + 3 * 21600, 6, 7.62)}));
  CHECK(take(&record, holes, now, kWest));
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), "--");
  CHECK_TEXT(marksAt(record, "2026-12-21T18:00:00Z"), "--");
  CHECK_TEXT(marksAt(record, "2026-12-22T00:00:00Z"), "--");
  CHECK_TEXT(marksAt(record, "2026-12-22T06:00:00Z"), "3-");

  // Too warm for snow, by every hour of the period: none, though the forecast leaves the snow out.
  Answer warm;
  warm.add("temperature", "wmoUnit:degC",
           join({entry(noon, 6, 4.0), entry(noon + 21600, 5, 20.0), entry(noon + 39600, 1, 3.9),
                 entry(noon + 2 * 21600, 5, 25.0)}));
  record = empty;
  CHECK(take(&record, warm, now, kWest));
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), ".1");
  CHECK_TEXT(marksAt(record, "2026-12-21T18:00:00Z"), "-1");  // one hour colder
  CHECK_TEXT(marksAt(record, "2026-12-22T00:00:00Z"), "-0");  // one hour not known: then it is no warm period either
  // But snow that is forecast is snow, however warm.
  warm.add("snowfallAmount", "wmoUnit:mm", entry(noon, 6, 2.54));
  CHECK(take(&record, warm, now, kWest));
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), "11");
}

// One forecast after another, as the server takes them.
static void testRecord() {
  const uint32_t noon = utc("2026-12-21T12:00:00Z");
  std::string record;
  Answer first;
  first.add("snowfallAmount", "wmoUnit:mm", join({entry(noon - 10800, 3, 0), entry(noon, 6, 25.4), entry(noon + 21600, 6, 0),
                                                  entry(noon + 43200, 36, 12.7)}));
  first.add("skyCover", "wmoUnit:percent", entry(noon - 10800, 57, 80));
  first.add("temperature", "wmoUnit:degC", entry(noon - 10800, 57, -3));
  CHECK(take(&record, first, noon + 3600, kWest));
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), "AU");
  CHECK_TEXT(marksAt(record, "2026-12-21T18:00:00Z"), ".U");
  CHECK_TEXT(marksAt(record, "2026-12-22T12:00:00Z"), "1U");  // half an inch over 36 hours: 0.083 in a period

  // Six hours later: another snow for the evening, and of the noon's period only its last hour,
  // which changes nothing of it.
  Answer second;
  second.add("snowfallAmount", "wmoUnit:mm", join({entry(noon + 18000, 1, 0), entry(noon + 21600, 6, 50.8)}));
  second.add("skyCover", "wmoUnit:percent", entry(noon + 18000, 7, 40));
  second.add("temperature", "wmoUnit:degC", entry(noon + 18000, 7, 5));
  CHECK(take(&record, second, noon + 25200, kWest));
  CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), "AU");
  CHECK_TEXT(marksAt(record, "2026-12-21T18:00:00Z"), "Kk");
  CHECK_TEXT(marksAt(record, "2026-12-22T12:00:00Z"), "1U");  // not told of now: as it was

  // The same forecast taken again changes nothing.
  std::string again = record;
  CHECK(take(&again, second, noon + 25200, kWest));
  CHECK_TEXT(again, record);

  // With the days the record moves on: a period leaves it a week after it began.
  Answer later;
  later.add("temperature", "wmoUnit:degC", entry(noon + 7 * 86400, 6, 0));
  std::string moved = record;
  CHECK(take(&moved, later, noon + 7 * 86400 + 21599, kWest));
  CHECK_TEXT(marksAt(moved, "2026-12-21T12:00:00Z"), "AU");
  CHECK_TEXT(marksAt(moved, "2026-12-28T12:00:00Z"), "-0");
  moved = record;
  CHECK(take(&moved, later, noon + 7 * 86400 + 21600, kWest));
  CHECK_TEXT(marksAt(moved, "2026-12-21T12:00:00Z"), "--");
  CHECK_TEXT(marksAt(moved, "2026-12-21T18:00:00Z"), "Kk");
  // After longer than that nothing of it is left.
  Answer month;
  month.add("temperature", "wmoUnit:degC", entry(noon + 30 * 86400, 6, 0));
  CHECK(take(&moved, month, noon + 30 * 86400, kWest));
  for (uint32_t period = 0; period < 200; ++period) {
    CHECK(marksOf(moved.c_str(), noon / PERIOD_SEC + period).snow == '-');
  }
  // And a clock that was set back finds what it still can.
  moved = record;
  CHECK(take(&moved, first, noon - 86400, kWest));
  CHECK_TEXT(marksAt(moved, "2026-12-21T12:00:00Z"), "AU");

  // Texts that are no record, or not a whole one, are read as far as they are one.
  static const char *const kNone[] = {"", ":", ":AU", "x", "82000", "82000;.A", "-1:.A.A.A", " ", "82000:", "82000:."};
  for (const char *text : kNone) {
    for (uint32_t period = 81990; period < 82010; ++period) {
      const Marks marks = marksOf(text, period);
      CHECK(marks.snow == '-' && marks.air == '-');
    }
  }
  CHECK(marksOf("82000:.A3", 82000).air == 'A' && marksOf("82000:.A3", 82001).snow == '-');
  char junk[RECORD_SIZE];
  memset(junk, '9', sizeof(junk) - 1);
  junk[sizeof(junk) - 1] = '\0';
  std::string fromJunk = junk;
  CHECK(take(&fromJunk, first, noon + 3600, kWest));
  std::string fromNone;
  CHECK(take(&fromNone, first, noon + 3600, kWest));
  CHECK_TEXT(fromJunk, fromNone);
}

// ---- What an alarm's text is told ----

// A record of periods that follow one another from `start`.
static std::string recordFrom(const char *start, const std::string &marks) {
  return std::to_string(utc(start) / PERIOD_SEC) + ":" + marks;
}

// `sunAt` is when the server knows of sun; kCounted for the sun that the alarm's hours count from.
static const uint32_t kCounted = 1;
static std::string toldAt(const std::string &record, uint32_t at, unsigned hours, float longitude = kWest,
                          uint32_t sunAt = kCounted) {
  AlertWeather weather;
  memset(&weather, 0x55, sizeof(weather));
  weatherOf(record.c_str(), at, hours, sunAt == kCounted ? at - hours * 3600 : sunAt, longitude, &weather);
  if (weather.snow == panelday::WEATHER_NO_SNOW) {
    CHECK(weather.snowTenths == 0 && weather.snowDays[0] == '\0');
    return std::string("no snow, ") + (weather.sky != nullptr ? weather.sky : "-");
  }
  CHECK(weather.sky == nullptr);
  if (weather.snow == panelday::WEATHER_SNOW || weather.snow == panelday::WEATHER_LATE_SNOW) {
    CHECK(weather.snowTenths > 0 && weather.snowDays[0] != '\0');
    return (weather.snow == panelday::WEATHER_SNOW ? "" : "later, ") + std::to_string(weather.snowTenths) + " on " +
           weather.snowDays;
  }
  CHECK(weather.snow == panelday::WEATHER_NOT_KNOWN && weather.snowTenths == 0 && weather.snowDays[0] == '\0');
  return "nothing";
}

static std::string told(const std::string &record, const char *at, unsigned hours, float longitude = kWest,
                        uint32_t sunAt = kCounted) {
  return toldAt(record, utc(at), hours, longitude, sunAt);
}

static void testAlarms() {
  // The alarm of issue 360: 26 hours without sun, told on 21 December at 10:12 in Tulsa, so the sun
  // was last on the panel at 8:12 the day before.
  static const char kAt[] = "2026-12-21T16:12:00Z";
  static const char kFrom[] = "2026-12-20T00:00:00Z";  // 18:00 on the 19th there
  // Its periods from there on:                               19th 20th.......... 21st
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.0.T"), kAt, 26), "no snow, mostly cloudy");  // 76%
  // Snow before the last sun, of the evening of the 19th and the night after it, does not cover it now.
  CHECK_TEXT(told(recordFrom(kFrom, "A0A0.T.T.0.0.T"), kAt, 26), "no snow, mostly cloudy");
  // In the period of that sun, and after it, it can.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0eT.T.0.0.T"), kAt, 26), "40 on Dec 20");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.030.T"), kAt, 26), "3 on Dec 21");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T2T1030.T"), kAt, 26), "6 on Dec 20 to 21");
  // That of the alarm's own hours is not why there was no sun the day before: it is told as snow that
  // came later, and with earlier snow as a part of that.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.0eT"), kAt, 26), "later, 40 on Dec 21");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T2T.0.0eT"), kAt, 26), "42 on Dec 20 to 21");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.0eT.0"), kAt, 26), "later, 40 on Dec 21");  // not what is still ahead
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.0.TeT"), kAt, 26), "no snow, mostly cloudy");
  // "No snow" is not said with a trace, and a trace is not told as snow.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T0T.0.0.T"), kAt, 26), "nothing");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.00T"), kAt, 26), "nothing");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T0T10.0.T"), kAt, 26), "1 on Dec 20");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T0T.0.01T"), kAt, 26), "later, 1 on Dec 21");
  // Nor where a period is not known. Snow in the others is told all the same.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T--.0.0.T"), kAt, 26), "nothing");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.T.T.0.0"), kAt, 26), "nothing");
  CHECK_TEXT(told(recordFrom(kFrom, ".0--.T.T.0.0.T"), kAt, 26), "no snow, mostly cloudy");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.05T--.0.0--"), kAt, 26), "5 on Dec 20");
  CHECK_TEXT(told("", kAt, 26), "nothing");
  // The snow is known and the sky is not.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.-.-.0.0.-"), kAt, 26), "no snow, -");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.0.0.0.0.0.0"), kAt, 26), "no snow, -");

  // The skies, by the mean of the days' cloud.
  static const struct {
    const char *marks;
    const char *sky;
  } kSkies[] = {{".A.A.0.0.A", "sunny"},          {".G.G.0.0.G", "sunny"},          {".H.G.0.0.G", "sunny"},
                {".H.H.0.0.H", "mostly sunny"},   {".M.M.0.0.M", "mostly sunny"},   {".N.N.0.0.N", "partly sunny"},
                {".R.R.0.0.R", "partly sunny"},   {".S.S.0.0.S", "mostly cloudy"},  {".V.V.0.0.V", "mostly cloudy"},
                {".W.W.0.0.W", "cloudy"},         {".Z.Z.0.0.Z", "cloudy"},         {".A.Z.0.0.0", "mostly sunny"},
                {".z.z.1.1.z", "cloudy"},         {".-.Z.0.0.A", "mostly sunny"}};
  for (const auto &sky : kSkies) {
    CHECK_TEXT(told(recordFrom("2026-12-20T12:00:00Z", sky.marks), kAt, 26), std::string("no snow, ") + sky.sky);
  }

  // An alarm that is told again each day looks back to the same sun.
  const std::string week = recordFrom("2026-12-14T12:00:00Z",
                                      // 14th   15th     16th     17th     18th     19th     20th     21st
                                      ".A.A.0.0.A.A.0.0.A.AA0.0.A.A.0.0.A.A.0.0.A.A.0.0.A.A.0.0.A");
  CHECK_TEXT(told(week, kAt, 26), "no snow, sunny");
  CHECK_TEXT(told(week, kAt, 106), "no snow, sunny");  // from 06:12 UTC on the 17th
  CHECK_TEXT(told(week, kAt, 107), "10 on Dec 16");    // from 05:12, in the snow's period: the evening of the 16th
  CHECK_TEXT(told(week, kAt, 122), "10 on Dec 16");
  // Snow can be why the sun was lost where its period began less than a day after that sun. This one
  // began at 00:00 UTC on the 17th: 23 h 48 min after the sun of 136 hours ago, and 24 h 48 min after
  // that of 137, when the panel had been without sun for a day.
  CHECK_TEXT(told(week, kAt, 136), "10 on Dec 16");
  CHECK_TEXT(told(week, kAt, 137), "later, 10 on Dec 16");
  CHECK_TEXT(told(week, "2026-12-21T16:00:01Z", 136), "10 on Dec 16");         // a second less than a day
  CHECK_TEXT(told(week, "2026-12-21T16:00:00Z", 136), "later, 10 on Dec 16");  // a day
  CHECK_TEXT(told(week, kAt, 173), "later, 10 on Dec 16");  // from before the record: its snow is told all the same
  // It goes by the alarm's hours, whenever the server knows of sun: with hours that the polls missed,
  // the sun was lost earlier still.
  for (uint32_t sunAt : {(uint32_t)0, utc("2026-12-14T13:00:00Z"), utc("2026-12-16T00:12:00Z")}) {
    CHECK_TEXT(told(week, kAt, 136, kWest, sunAt), "10 on Dec 16");
    CHECK_TEXT(told(week, kAt, 137, kWest, sunAt), "later, 10 on Dec 16");
  }
  // Up to the last second that the clock has, 06:28:15 UTC on 7 February 2106 in the period 198841:
  // a day after the sun of 20 hours before it is past the clock's end, and the snow is not.
  CHECK_TEXT(toldAt("198837:.A3A.0.0.A", 4294967295u, 20), "3 on Feb 6");
  CHECK_TEXT(toldAt("198833:.A.A.0.0.A3A.0.0.A", 4294967295u, 44), "later, 3 on Feb 6");
  // Snow of the first day and later snow are told together, as snow to look for first.
  const std::string twice = recordFrom("2026-12-14T12:00:00Z",
                                       // 14th   15th     16th     17th     18th     19th     20th     21st
                                       ".A.A.0.0.A.A.0.0.A.AA0.0.A.A.0.0.A.A.030.A.A.0.0.A.A.0.0.A");
  CHECK_TEXT(told(twice, kAt, 136), "13 on Dec 16 to 19");
  CHECK_TEXT(told(twice, kAt, 137), "later, 13 on Dec 16 to 19");
  CHECK_TEXT(told(twice, kAt, 106), "later, 3 on Dec 19");  // the first one was before that sun
  CHECK_TEXT(told(twice, kAt, 59), "3 on Dec 19");          // from 05:12 UTC on the 19th, in the period before the snow's
  CHECK_TEXT(told(recordFrom("2026-12-14T12:00:00Z", std::string(58, '.')), kAt, 172), "no snow, -");
  CHECK_TEXT(told(recordFrom("2026-12-14T12:00:00Z", std::string(58, '.')), kAt, 173), "nothing");
  CHECK_TEXT(told(recordFrom("2026-12-14T18:00:00Z", ".A"), kAt, 65535), "nothing");
  // And tells of none that a day of warm air has cleared: after four warm periods, not after three.
  const std::string thaw3 = recordFrom("2026-12-18T12:00:00Z", ".A.AA0.0.a.a.1.0.A.A.0.0.A");
  CHECK_TEXT(told(thaw3, kAt, 74), "10 on Dec 18");
  const std::string thaw4 = recordFrom("2026-12-18T12:00:00Z", ".A.AA0.0.a.a.1.0.A.a.0.0.A");
  CHECK_TEXT(told(thaw4, kAt, 74), "nothing");
  CHECK_TEXT(told(thaw4, kAt, 50), "no snow, sunny");  // which is not snow of the time since the sun
  // The warmth of the alarm's own hours, and of the snow's, does not count for it.
  CHECK_TEXT(told(recordFrom("2026-12-18T12:00:00Z", ".A.AA1.0.a.a.1.0.A.A.0.0.a"), kAt, 74), "10 on Dec 18");
  // Of two snows the later one can still be there. It came when the panel had been without sun for
  // two days, the thaw's among them.
  CHECK_TEXT(told(recordFrom("2026-12-18T12:00:00Z", ".A.AA0.0.a.a.1.150.A.0.0.A"), kAt, 74), "later, 5 on Dec 20");
  // With one warm period less the first snow can be there too, and both are snow to look for first.
  CHECK_TEXT(told(recordFrom("2026-12-18T12:00:00Z", ".A.AA0.0.a.a.1.050.A.0.0.A"), kAt, 74), "15 on Dec 18 to 20");

  // Days by the sun at the place, over the turn of the year.
  const std::string turn = recordFrom("2026-12-31T18:00:00Z", "5A50.0.A.A50.0.A.A.0.0.A");
  CHECK_TEXT(told(turn, "2027-01-03T16:12:00Z", 71), "15 on Dec 31 to Jan 1");
  CHECK_TEXT(told(turn, "2027-01-03T16:12:00Z", 71, 0.0f), "15 on Dec 31 to Jan 2");
  CHECK_TEXT(told(turn, "2027-01-03T16:12:00Z", 71, 140.0f), "15 on Jan 1 to 2");

  // More than fits a mark adds up over the periods.
  CHECK_TEXT(told(recordFrom("2026-12-20T12:00:00Z", "zZzZz0z0.Z"), kAt, 26), "244 on Dec 20 to 21");

  // Without a time, or hours, there is nothing to look at.
  AlertWeather weather;
  const std::string clear = recordFrom("2026-12-14T12:00:00Z", std::string(58, '.'));
  for (uint32_t hours : {0u, 26u, 65535u, 4294967295u}) {
    for (uint32_t at : {0u, 1u, 26u * 3600u, 4294967295u}) {
      memset(&weather, 0x55, sizeof(weather));
      if (hours < 100000u || at < 3600u * 27u) {
        weatherOf(clear.c_str(), at, hours, 1, kWest, &weather);
        CHECK(weather.snow == panelday::WEATHER_NOT_KNOWN && weather.sky == nullptr && weather.snowDays[0] == '\0');
      }
    }
  }
}

static void testPartOfAPeriod() {
  // An answer begins in the middle of a period. As long as not all of its air is known the period is
  // no warm one, in which snow melts for six hours. Its sky is taken as far as it is told.
  for (unsigned hours = 1; hours <= 6; ++hours) {
    std::string record;
    Answer answer;
    std::vector<std::string> air, sky;
    for (const char *start : {"2026-12-21T06:00:00Z", "2026-12-21T12:00:00Z"}) {
      air.push_back(entry(utc(start) + (6 - hours) * 3600, hours, 12));
      sky.push_back(entry(utc(start) + (6 - hours) * 3600, hours, 40));
    }
    answer.add("temperature", "wmoUnit:degC", join(air));
    answer.add("skyCover", "wmoUnit:percent", join(sky));
    CHECK(take(&record, answer, utc("2026-12-21T17:30:00Z"), kWest));
    CHECK_TEXT(marksAt(record, "2026-12-21T06:00:00Z"), hours < 6 ? "-0" : ".1");  // night
    CHECK_TEXT(marksAt(record, "2026-12-21T12:00:00Z"), hours < 6 ? "-K" : ".k");
  }

  // Snow, and after it four periods, each with the last of its hours told of and that a warm one: it
  // is still there. With all of their hours it is gone.
  for (unsigned hours : {1u, 6u}) {
    std::string record = recordFrom("2026-12-18T12:00:00Z", ".A.AA0.0");
    for (uint32_t start = utc("2026-12-19T12:00:00Z"); start < utc("2026-12-20T12:00:00Z"); start += PERIOD_SEC) {
      Answer answer;
      answer.add("temperature", "wmoUnit:degC", entry(start + (6 - hours) * 3600, hours, 12));
      CHECK(take(&record, answer, start + 6 * 3600 - 60, kWest));
    }
    CHECK_TEXT(told(record, "2026-12-21T16:12:00Z", 74), hours == 1 ? "10 on Dec 18" : "nothing");
  }
}

// An answer that tells of the last hours of the period from 18:00 UTC on 21 December: of its snow, sky
// and air, each for as many hours as given.
static Answer lastHours(unsigned snowHours, double mm, unsigned skyHours, int percent, unsigned airHours, int degrees) {
  const uint32_t end = utc("2026-12-22T00:00:00Z");
  Answer answer;
  if (snowHours > 0) {
    answer.add("snowfallAmount", "wmoUnit:mm", entry(end - snowHours * 3600, snowHours, mm));
  }
  if (skyHours > 0) {
    answer.add("skyCover", "wmoUnit:percent", entry(end - skyHours * 3600, skyHours, percent));
  }
  if (airHours > 0) {
    answer.add("temperature", "wmoUnit:degC", entry(end - airHours * 3600, airHours, degrees));
  }
  return answer;
}

// The marks of that period after the answer, from those before it.
static std::string marksAfter(const std::string &before, const Answer &answer) {
  std::string record = recordFrom("2026-12-21T18:00:00Z", before);
  CHECK(take(&record, answer, utc("2026-12-22T01:30:00Z"), kWest));
  return marksAt(record, "2026-12-21T18:00:00Z");
}

static void testEachByItself() {
  // The snow. A part of a period with snow is at least that much of it; one without says nothing of
  // the rest, unless all six hours are too warm for any.
  static const struct {
    char before;
    unsigned hours;
    double mm;
    int degrees;  // of all six hours
    char after;
  } kSnows[] = {
      {'-', 1, 2.54, 4, '1'},  {'.', 1, 2.54, 4, '1'},  {'5', 1, 2.54, 4, '5'},   // an hour of snow in mild air
      {'-', 3, 5.08, -3, '2'}, {'.', 3, 5.08, -3, '2'}, {'0', 3, 5.08, -3, '2'},  // that was not forecast before
      {'1', 3, 5.08, -3, '2'}, {'2', 3, 5.08, -3, '2'}, {'A', 3, 5.08, -3, 'A'},  // or less, as much, or more
      {'-', 5, 0.5, -3, '0'},  {'.', 5, 0.5, 9, '0'},   {'0', 5, 0.5, 9, '0'},    // a trace: neither snow nor none
      {'1', 5, 0.5, 9, '1'},   {'-', 5, 0, 3, '-'},     {'.', 5, 0, 3, '.'},
      {'0', 5, 0, 3, '0'},     {'5', 5, 0, 3, '5'},     {'-', 5, 0, 4, '.'},
      {'0', 5, 0, 4, '.'},     {'5', 5, 0, 4, '.'},     {'-', 0, 0, 4, '.'},
      {'5', 0, 0, 4, '.'},     {'5', 0, 0, 3, '5'},     {'5', 6, 5.08, 4, '2'},   // the whole of it
      {'.', 6, 5.08, 9, '2'},  {'5', 6, 0, -3, '.'},    {'-', 6, 0.5, 9, '0'},
  };
  for (const auto &snow : kSnows) {
    const Answer answer = lastHours(snow.hours, snow.mm, 0, 0, 6, snow.degrees);
    CHECK_TEXT(marksAfter(std::string(1, snow.before) + "0", answer).substr(0, 1), std::string(1, snow.after));
  }

  // The sky, with daylight to 22:00, and the air. An answer without the one leaves it as it was.
  static const struct {
    char before;
    unsigned skyHours;
    int percent;
    unsigned airHours;
    int degrees;
    char after;
  } kSkies[] = {
      {'U', 0, 0, 6, -3, 'U'},  {'U', 0, 0, 6, 4, 'u'},  {'u', 0, 0, 6, 3, 'U'},   // no sky
      {'0', 0, 0, 6, 4, '1'},   {'1', 0, 0, 6, 3, '0'},  {'-', 0, 0, 6, 4, '1'},
      {'U', 0, 0, 5, 9, 'U'},   {'u', 0, 0, 5, -3, 'u'}, {'-', 0, 0, 5, 9, '0'},   // and a part of the air
      {'U', 5, 20, 6, 4, 'u'},  {'u', 5, 20, 5, 3, 'u'}, {'-', 5, 20, 6, 4, 'f'},  // a part of the sky
      {'0', 5, 20, 5, 9, 'F'},  {'1', 5, 20, 5, 3, 'f'}, {'U', 2, 20, 6, 3, 'U'},
      {'-', 2, 20, 0, 0, '0'},  {'1', 2, 20, 0, 0, '1'},                           // its hours after sunset
      {'U', 6, 20, 0, 0, 'F'},  {'u', 6, 20, 0, 0, 'f'}, {'-', 6, 20, 0, 0, 'F'},  // the whole of it, no air
      {'u', 6, 20, 6, 3, 'F'},  {'U', 6, 20, 6, 4, 'f'}, {'1', 6, 20, 5, 3, 'f'},
  };
  for (const auto &sky : kSkies) {
    const Answer answer = lastHours(0, 0, sky.skyHours, sky.percent, sky.airHours, sky.degrees);
    CHECK_TEXT(marksAfter(std::string("5") + sky.before, answer).substr(1), std::string(1, sky.after));
  }
  // The sun of another place: a whole sky without daylight leaves none of the cloud before it.
  std::string moved = recordFrom("2026-12-21T06:00:00Z", ".U");
  Answer night;
  night.add("skyCover", "wmoUnit:percent", entry(utc("2026-12-21T06:00:00Z"), 6, 20));
  CHECK(take(&moved, night, utc("2026-12-21T16:12:00Z"), kWest));
  CHECK_TEXT(marksAt(moved, "2026-12-21T06:00:00Z"), ".0");

  // Snow that came into the forecast in the course of the evening: the next answer has only the hours
  // from 21:00 on. The alarm of the next night does not say that there was none.
  std::string record = recordFrom("2026-12-20T18:00:00Z", ".U.0.0.U.U");
  CHECK_TEXT(told(record, "2026-12-21T23:50:00Z", 26), "no snow, mostly cloudy");
  CHECK(take(&record, lastHours(3, 5.08, 3, 100, 3, -2), utc("2026-12-22T03:20:00Z"), kWest));
  Answer next;
  next.add("snowfallAmount", "wmoUnit:mm", entry(utc("2026-12-22T00:00:00Z"), 12, 0));
  CHECK(take(&record, next, utc("2026-12-22T03:20:00Z"), kWest));
  CHECK_TEXT(told(record, "2026-12-22T07:00:00Z", 26), "2 on Dec 21");
}

// A day whose report went out at `end`, with sun in the half hours of the UTC day from `from` to `to`, as
// many as they are, and none, or not known, in the others. The client's polls covered `hours` of it.
static void addDay(panelday::Strip *days, const char *end, int from, int to, double hours = 24, char others = '.') {
  std::string prof(panelday::SLOTS, others);
  for (int slot = from; slot <= to; ++slot) {
    prof[slot] = '9';
  }
  panelday::DayMark day;
  memset(&day, 0, sizeof(day));
  day.end = utc(end);
  day.seenMin = (uint16_t)(hours * 60);
  panelday::setProfile(&day, prof.c_str(), 0, 0);
  CHECK(days->add(day));
}

// What the server takes of the time that a report tells its day's polls to have covered (coveredOf()).
static void testCovered() {
  // A day of `minutes` told, from `began` to `end`, with a profile of 48 half hours of the UTC day: '.' is
  // one that the client's polls covered, '-' one that they did not.
  const auto taken = [](const std::string &profile, const char *began, const char *end, unsigned minutes) {
    panelday::DayMark day;
    memset(&day, 0, sizeof(day));
    day.end = utc(end);
    day.seenMin = (uint16_t)minutes;
    panelday::setProfile(&day, profile.c_str(), 0, 0);
    uint32_t covered = 12345;
    if (!coveredOf(day, utc(began), &covered)) {
      return covered == 12345 ? std::string("not one day's") : std::string("changed");
    }
    return std::to_string(covered / 60) + (covered % 60 != 0 ? " min " + std::to_string(covered % 60) + " s" : " min");
  };
  static const char k20[] = "2026-12-20T08:00:00Z";
  static const char k21[] = "2026-12-21T08:00:00Z";
  const std::string all(panelday::SLOTS, '.');
  // A whole day: the count, and no more than the profile knows. An hour over is the most that is let
  // through (COVERED_SLACK_SEC): a client counts its polls before it has a clock, and they are in no half hour.
  CHECK_TEXT(taken(all, k20, k21, 1440), "1440 min");
  CHECK_TEXT(taken(all, k20, k21, 1000), "1000 min");
  CHECK_TEXT(taken(all, k20, k21, 0), "0 min");
  CHECK_TEXT(taken(all, k20, k21, 1441), "1440 min");
  CHECK_TEXT(taken(all, k20, k21, 1500), "1440 min");
  CHECK_TEXT(taken(all, k20, k21, 1501), "not one day's");
  CHECK_TEXT(taken(all, k20, k21, 2880), "not one day's");  // the day before with it
  CHECK_TEXT(taken(all, k20, k21, 65535), "not one day's");
  // Half hours that the profile does not know had less than five minutes of polls each: ten of them have
  // room for 2990 seconds, with the 19 hours known that is 1189 minutes 50 seconds, and an hour more is let
  // through. Where they are in the day does not matter.
  for (const size_t at : {(size_t)0, (size_t)11, (size_t)38}) {
    std::string holes = all;
    holes.replace(at, 10, 10, '-');
    CHECK_TEXT(taken(holes, k20, k21, 1100), "1100 min");
    CHECK_TEXT(taken(holes, k20, k21, 1140), "1140 min");
    CHECK_TEXT(taken(holes, k20, k21, 1189), "1140 min");
    CHECK_TEXT(taken(holes, k20, k21, 1249), "1140 min");
    CHECK_TEXT(taken(holes, k20, k21, 1250), "not one day's");
  }
  // A profile that knows nothing: 48 times 299 seconds have room, 239 minutes 12 seconds, and an hour more
  // is let through. Nothing is taken of them.
  const std::string none(panelday::SLOTS, '-');
  CHECK_TEXT(taken(none, k20, k21, 239), "0 min");
  CHECK_TEXT(taken(none, k20, k21, 299), "0 min");
  CHECK_TEXT(taken(none, k20, k21, 300), "not one day's");
  // Sun or none is all the same to it.
  std::string sunny = all;
  sunny.replace(28, 16, "0123456789987654");
  CHECK_TEXT(taken(sunny, k20, k21, 1500), "1440 min");
  CHECK_TEXT(taken(sunny, k20, k21, 1501), "not one day's");

  // A report at 08:20: its own half hour is in no profile, and what the polls covered of it is not taken.
  // The day's first half hour is the one that the report before went out in, of which ten minutes are the day's.
  CHECK_TEXT(taken(all, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1440), "1420 min");
  CHECK_TEXT(taken(all, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1410), "1410 min");
  CHECK_TEXT(taken(all, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1500), "1420 min");
  CHECK_TEXT(taken(all, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1501), "not one day's");
  // That first half hour not known: less than five minutes of it, as of any other.
  std::string first = all;
  first[16] = '-';
  CHECK_TEXT(taken(first, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1440), "1410 min");
  // 299 seconds of it, the 20 minutes of the report's own, and the hour.
  CHECK_TEXT(taken(first, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1494), "1410 min");
  CHECK_TEXT(taken(first, "2026-12-20T08:20:00Z", "2026-12-21T08:20:00Z", 1495), "not one day's");
  // And with two minutes of the day in it, no more than those.
  CHECK_TEXT(taken(first, "2026-12-20T08:28:00Z", "2026-12-21T08:20:00Z", 1492), "1410 min");
  CHECK_TEXT(taken(first, "2026-12-20T08:28:00Z", "2026-12-21T08:20:00Z", 1493), "not one day's");

  // A day that began 12 hours ago: the profile's older half is the day before, and has no room for this one.
  CHECK_TEXT(taken(all, "2026-12-20T20:00:00Z", k21, 720), "720 min");
  CHECK_TEXT(taken(all, "2026-12-20T20:00:00Z", k21, 780), "720 min");
  CHECK_TEXT(taken(all, "2026-12-20T20:00:00Z", k21, 781), "not one day's");
  CHECK_TEXT(taken(none, "2026-12-20T20:00:00Z", k21, 179), "0 min");  // 24 times 299 seconds, and the hour
  CHECK_TEXT(taken(none, "2026-12-20T20:00:00Z", k21, 180), "not one day's");
  // One that began two days ago, after a report that was lost: the day before the profile can all have been
  // covered. No more is taken than the profile knows.
  CHECK_TEXT(taken(all, "2026-12-19T08:00:00Z", k21, 1440), "1440 min");
  CHECK_TEXT(taken(all, "2026-12-19T08:00:00Z", k21, 2880), "1440 min");
  CHECK_TEXT(taken(all, "2026-12-19T08:00:00Z", k21, 2940), "1440 min");
  CHECK_TEXT(taken(all, "2026-12-19T08:00:00Z", k21, 2941), "not one day's");
  CHECK_TEXT(taken(all, "2026-12-19T08:10:00Z", "2026-12-21T08:20:00Z", 2950), "1440 min");  // 20 minutes of its own
  CHECK_TEXT(taken(all, "2026-12-19T08:10:00Z", "2026-12-21T08:20:00Z", 2951), "not one day's");
  // Two reports in one half hour, and a day that has no time.
  CHECK_TEXT(taken(all, "2026-12-21T08:05:00Z", "2026-12-21T08:20:00Z", 15), "0 min");
  CHECK_TEXT(taken(all, "2026-12-21T08:05:00Z", "2026-12-21T08:20:00Z", 75), "0 min");
  CHECK_TEXT(taken(all, "2026-12-21T08:05:00Z", "2026-12-21T08:20:00Z", 76), "not one day's");
  CHECK_TEXT(taken(all, k21, k21, 0), "not one day's");
  CHECK_TEXT(taken(all, k21, k20, 0), "not one day's");
}

static void testLastSun() {
  static const int kNone = 1;  // sun from the half hour 1 to 0 is none
  panelday::Strip days{};
  const auto lastSun = [&](unsigned hours, const char *at = "2026-12-21T16:12:00Z") {
    const uint32_t sun = lastSunOf(days, utc(at), hours);
    return sun == 0 ? std::string("not known") : iso(sun).substr(5, 11);
  };
  CHECK_TEXT(lastSun(26), "not known");
  // The report of 2 in the morning in Tulsa has the 24 hours before it. Of the first one nobody knows when
  // its day began. The hours count from the last report back, with an hour for the minutes that they leave
  // out: 27 hours from the 21st at 08:00 UTC are the 20th at 05:00, and the half hours after that had no sun
  // up to 14:00.
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28);
  CHECK_TEXT(lastSun(26), "not known");
  addDay(&days, "2026-12-20T08:00:00Z", 28, 43);
  CHECK_TEXT(lastSun(23), "12-20T14:00");
  CHECK_TEXT(lastSun(26), "not known");
  addDay(&days, "2026-12-19T08:00:00Z", 28, 43);
  CHECK_TEXT(lastSun(26), "12-20T14:00");
  // Further back: the 19th, with sun from 14:00 to 22:00. A sun that the hours can still reach is as good
  // as any before it.
  CHECK_TEXT(lastSun(41), "12-19T14:00");  // from 14:00
  CHECK_TEXT(lastSun(37), "12-19T17:30");  // from 18:00, and what the half hour before it had counts
  CHECK_TEXT(lastSun(33), "12-19T21:30");
  CHECK_TEXT(lastSun(47), "12-19T14:00");  // from 08:00, where the first report ended
  CHECK_TEXT(lastSun(48), "not known");    // from before it
  // Hours that leave the sun a time in which the profiles show none, as the night from 23:00 is: the reports
  // and the hours do not agree, and nothing is told. So it is when a client went on from an old copy of its
  // state, whose hours are too few. The half hour of `hours` before the alarm is the last that is looked at.
  CHECK_TEXT(lastSun(32), "not known");                          // from 22:30 on the 19th to 08:12
  CHECK_TEXT(lastSun(27), "not known");                          // from 03:30 on the 20th to 13:12
  CHECK_TEXT(lastSun(27, "2026-12-21T16:59:59Z"), "not known");  // ... to 13:59
  CHECK_TEXT(lastSun(27, "2026-12-21T17:00:00Z"), "12-20T14:00");
  // Polls that missed 14 hours of the day before the alarm: the sun can have gone that much earlier.
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28, 10);
  CHECK_TEXT(lastSun(26), "12-19T14:30");  // from 15:00
  // The review's case. The client was off from 22:30 on the 19th to 18:30 on the 20th, and saw six minutes of
  // sun at 20:00 then. Its alarm of 26 hours comes on the 21st at 20:00, and a day later its repeat.
  addDay(&days, "2026-12-20T08:00:00Z", 28, 43, 14.5);
  addDay(&days, "2026-12-21T08:00:00Z", 40, 40, 13.5);
  CHECK_TEXT(lastSun(26, "2026-12-21T20:00:00Z"), "12-19T14:00");
  addDay(&days, "2026-12-22T08:00:00Z", kNone, 0);
  CHECK_TEXT(lastSun(50, "2026-12-22T20:00:00Z"), "12-19T14:00");
  // A report from after the alarm, which reached the server first, is not counted back from; one of the
  // alarm's own time is.
  CHECK_TEXT(lastSun(26, "2026-12-21T20:00:00Z"), "12-19T14:00");
  CHECK_TEXT(lastSun(38, "2026-12-22T08:00:00Z"), "12-19T20:30");
  CHECK_TEXT(lastSun(38, "2026-12-22T07:59:59Z"), "not known");

  // A lost report makes the day of the next one longer than the time that its polls covered.
  days.clear();
  addDay(&days, "2026-12-18T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-19T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28);
  CHECK_TEXT(lastSun(26), "12-19T08:00");  // from 05:00, and what no profile has is not passed over
  // The same where the client made no report on the 20th and counted on, as one does that sleeps through
  // its report's hour for want of power: of the 47 hours that it tells, the 24 that its profile has count.
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28, 47);
  CHECK_TEXT(lastSun(26), "12-19T08:00");
  CHECK_TEXT(lastSun(22), "12-19T08:30");  // an hour of the 24 came before the sun: from 09:00 on the 19th
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28, 49.5);  // more than the two days have
  CHECK_TEXT(lastSun(22), "not known");
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28);
  // Nor is a half hour that is not known: of the 20th's day only the eight hours from 14:00 are, and its
  // polls covered them. 27 hours from the 21st at 08:00 leave three of those, so five came before the sun.
  addDay(&days, "2026-12-20T08:00:00Z", 28, 43, 8, '-');
  CHECK_TEXT(lastSun(26), "12-19T12:30");  // from 13:00
  // Where no profile has a sun for the hours, nothing is told: these would have it on the 20th between
  // 05:00 and 14:12, and the last one was on the 19th up to 22:00.
  addDay(&days, "2026-12-20T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-21T08:00:00Z", kNone, 0);
  CHECK_TEXT(lastSun(26), "not known");
  CHECK_TEXT(lastSun(32), "not known");
  CHECK_TEXT(lastSun(33), "12-19T21:30");
  // A day that tells of more time than it has, as one does when the client went on from a copy of before
  // the last report (coveredOf()): the hours of its alarms are not those since the sun either. That holds
  // while the hours reach back into that day, also from a day after it. Half an hour over is no such day.
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28, 40);
  CHECK_TEXT(lastSun(26), "not known");
  CHECK_TEXT(lastSun(1), "not known");
  addDay(&days, "2026-12-22T08:00:00Z", 28, 28);
  CHECK_TEXT(lastSun(26, "2026-12-22T16:12:00Z"), "not known");
  CHECK_TEXT(lastSun(22, "2026-12-22T16:12:00Z"), "12-21T14:00");  // within the 22nd's day: from 09:00
  days.clear();
  addDay(&days, "2026-12-18T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-19T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-20T08:00:00Z", 28, 43);
  addDay(&days, "2026-12-21T08:00:00Z", 28, 28, 24.5);
  CHECK_TEXT(lastSun(26), "12-20T14:00");
  // A day without a profile, with the hours in it or with it as the one before.
  panelday::DayMark bare;
  memset(&bare, 0, sizeof(bare));
  bare.end = utc("2026-12-19T08:00:00Z");
  bare.seenMin = 1440;
  CHECK(days.add(bare));
  CHECK_TEXT(lastSun(26), "not known");
  CHECK_TEXT(lastSun(22), "12-20T14:00");
  bare.end = utc("2026-12-21T08:00:00Z");
  CHECK(days.add(bare));
  CHECK_TEXT(lastSun(22), "not known");
  // Hours from before 1970, and an alarm from before the reports.
  CHECK(lastSunOf(days, 0, 26) == 0 && lastSunOf(days, 26 * 3600, 26) == 0);
  CHECK(lastSunOf(days, 65535 * 3600u, 65535) == 0 && lastSunOf(days, utc("2026-12-21T16:12:00Z"), 65535) == 0);
  CHECK_TEXT(lastSun(1, "2026-12-17T16:12:00Z"), "not known");
}

// A client that goes back to a copy of before its last report, played poll by poll with the client's own
// watch. It is always on, with a poll every five minutes and its daily report at 05:00, and has its last
// steady sun on the 10th, up to the hour `sunEnds`. It writes its copy as the client does: every six
// hours, at each alarm, when the sun is back, and at each report, where the day ends. With kOneFails, that
// last write fails on the 12th, and half an hour later the client starts again, from the copy that it has.
// With kAllFail no write goes through after the one at the report of the 11th either: the copy that comes
// back is a day old, and has nothing of a day's count in it.
// Gives each alarm with its hours and what the server takes the last sun for.
enum Writes { kAllGood, kOneFails, kAllFail };
static std::string alarmsOfClient(unsigned sunEnds, Writes writes) {
  std::string out;
  panelday::Watch watch;
  watch.setPollInterval(300000);
  panelday::State copy = watch.state();
  panelday::Strip days{};
  const uint32_t failed = utc("2026-12-12T05:00:00Z");
  uint32_t copied = 0;
  uint32_t sun = 0;  // the last poll with steady sun
  for (uint32_t now = utc("2026-12-08T05:05:00Z"); now <= utc("2026-12-14T06:00:00Z"); now += 300) {
    if (writes != kAllGood && now == failed + 1800) {
      watch.restore(copy);
    }
    const bool dead = writes == kAllFail && now > failed - 86400 && now < failed + 1800;  // no write goes through
    const uint32_t ms = (uint32_t)((uint64_t)now * 1000);
    const uint32_t hour = now % 86400 / 3600;
    const bool sunny = now < utc("2026-12-11T00:00:00Z") && hour >= 14 && hour < sunEnds;
    const panelday::Sample sample = {12.5f, sunny ? 17.5f : 2.5f, sunny ? 1.5f : 0.0f};
    const uint32_t before = watch.darkSec();
    const panelday::Change change = watch.addPoll(ms, sample, now);
    if (watch.darkSec() == 0 && sunny) {
      sun = now;
    }
    if (change.event == panelday::EVENT_DARK || change.event == panelday::EVENT_STILL_DARK) {
      const uint32_t hours = change.darkSec / 3600;
      const uint32_t earliest = lastSunOf(days, now, hours);
      CHECK(earliest <= sun);
      out += iso(now).substr(8, 8) + " " + std::to_string(hours) + " h: " +
             (earliest == 0 ? std::string("not known") : iso(earliest).substr(8, 8)) + "; ";
      watch.said();
    }
    if (now - copied >= 6 * 3600 || change.event != panelday::EVENT_NONE ||
        (before >= panelday::DARK_SETTLE_SEC && watch.darkSec() == 0)) {
      if (!dead) {
        copy = watch.state();
      }
      copied = now;
    }
    if (now % 86400 == 5 * 3600) {
      JsonDocument doc;
      panelday::writeDay(watch.today(), watch.alert(), watch.darkSec(), doc.to<JsonObject>());
      CHECK(watch.turnTo(now) && panelday::writeProfile(watch.slots(), doc.as<JsonObject>()));
      panelday::DayMark day;
      uint16_t dark = 0;
      CHECK(panelday::readDay(doc.as<JsonObjectConst>(), now, &day, &dark));
      CHECK(days.add(day));
      watch.finishDay(ms);
      if (!dead && (writes != kOneFails || now != failed)) {
        copy = watch.state();
      }
      copied = now;
    }
  }
  CHECK(sun == utc("2026-12-10T00:00:00Z") + sunEnds * 3600 - 300);
  return out;
}

static void testCopyFromBeforeAReport() {
  // Sun until 23:00 on the 10th: the alarm comes on the 12th at 00:55, and writes the copy. Nothing more is
  // written before the report at 05:00, whose write fails. The copy that comes back at 05:30 has the 19 hours
  // 55 minutes of that day, which the next report tells again with its own 23 and a half. And the alarm's
  // hours are short of the 4 hours 35 minutes from the copy to the restart, of which the report of the 12th
  // has 4 hours 5. Counted back as they are told, the 50 hours of the repeat would end on the 11th at 02:00,
  // three hours after the sun went. The server does not tell, for as long as the hours reach back into that
  // day. (A profile shows sun from 13:30: the first poll with sun stands for the five minutes before it.)
  CHECK_TEXT(alarmsOfClient(23, kAllGood),
             "12T00:55 26 h: 10T13:30; 13T00:55 50 h: 10T13:30; 14T00:55 74 h: 10T13:30; ");
  CHECK_TEXT(alarmsOfClient(23, kOneFails),
             "12T00:55 26 h: 10T13:30; 13T05:30 50 h: not known; 14T05:30 74 h: not known; ");
  // Sun until 18:00: the alarm comes on the 11th at 19:55, and the copy from before the report is that of
  // 01:55. The repeat falls due 18 hours after the restart, before the next report: its hours are counted
  // back from the report of the 12th, which is as it was told, and the time since that report makes up for
  // what they lack. The repeat after it comes behind the report that tells a day twice.
  CHECK_TEXT(alarmsOfClient(18, kAllGood),
             "11T19:55 26 h: 10T13:30; 12T19:55 50 h: 10T13:30; 13T19:55 74 h: 10T13:30; ");
  CHECK_TEXT(alarmsOfClient(18, kOneFails),
             "11T19:55 26 h: 10T13:30; 12T23:30 50 h: 10T13:30; 13T23:30 74 h: not known; ");
  // A flash that takes no write for a day. The copy that comes back is the one from the report of the 11th:
  // it has six hours without sun and no alarm, and none of a day's count, so the next report tells nothing
  // twice and no count shows what happened. The alarm of the 12th is lost with the rest, and the client makes
  // it again 20 hours after the restart with the same 26 hours, 50 and a half after the sun went. Counted back
  // from the report of the 12th, they would end on the 11th at 02:00, three hours after that sun, and eight
  // where it went at 18:00. But they leave the sun no later time than 26 hours before the alarm, and the
  // reports show none from there back to that time: the server does not tell.
  CHECK_TEXT(alarmsOfClient(23, kAllFail),
             "12T00:55 26 h: 10T13:30; 13T01:25 26 h: not known; 14T01:25 50 h: not known; ");
  CHECK_TEXT(alarmsOfClient(18, kAllFail),
             "11T19:55 26 h: 10T13:30; 12T20:25 26 h: not known; 13T20:25 50 h: not known; ");
}

static void testMissedHours() {
  // The client counts 26 hours without sun and was off for 24 more: the sun went 50 hours before the
  // alarm, at 14:12 UTC on the 19th.
  static const char kAt[] = "2026-12-21T16:12:00Z";
  static const char kFrom[] = "2026-12-19T06:00:00Z";
  const uint32_t sun = utc("2026-12-19T14:00:00Z");
  //                                                            19th..... 20th....|.... 21st
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0.0.T.T.0.0.T"), kAt, 26, kWest, sun), "no snow, mostly cloudy");
  // Snow, a trace or a forecast that is missing in the time that was not counted: the text speaks
  // neither of snow nor of none.
  for (const char *marks : {".0.TeT.0.0.T.T.0.0.T", ".0.T.TK0.0.T.T.0.0.T", ".0.T.T.0K0.T.T.0.0.T", ".0KT.T.0.0.T.T.0.0.T",
                            ".0.T0T.0.0.T.T.0.0.T", ".0.T--.0.0.T.T.0.0.T", ".0-T.T.0.0.T.T.0.0.T"}) {
    CHECK_TEXT(told(recordFrom(kFrom, marks), kAt, 26, kWest, sun), "nothing");
  }
  // Snow from before the sun, or a forecast that begins with it, is none of its matter.
  CHECK_TEXT(told(recordFrom(kFrom, "K0.T.T.0.0.T.T.0.0.T"), kAt, 26, kWest, sun), "no snow, mostly cloudy");
  CHECK_TEXT(told(recordFrom("2026-12-19T12:00:00Z", ".T.T.0.0.T.T.0.0.T"), kAt, 26, kWest, sun),
             "no snow, mostly cloudy");
  CHECK_TEXT(told(recordFrom("2026-12-19T18:00:00Z", ".T.0.0.T.T.0.0.T"), kAt, 26, kWest, sun), "nothing");
  // Snow of the counted hours is told, and only that; the sky is theirs too.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0K0.T2T.0.0.T"), kAt, 26, kWest, sun), "2 on Dec 20");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.A.A.0.0.T.T.0.0.T"), kAt, 26, kWest, sun), "no snow, mostly cloudy");
  // Where the server cannot tell since when, of snow alone.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0.0.T.T.0.0.T"), kAt, 26, kWest, 0), "nothing");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0.0.T2T.0.0.T"), kAt, 26, kWest, 0), "2 on Dec 20");
  // A time within the counted hours takes nothing from them.
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0.0.T.T.0.0.T"), kAt, 26, kWest, utc("2026-12-21T14:30:00Z")),
             "no snow, mostly cloudy");
  CHECK_TEXT(told(recordFrom(kFrom, ".0.T.T.0.0KT.T.0.0.T"), kAt, 26, kWest, utc("2026-12-21T14:30:00Z")),
             "20 on Dec 20");
}

// ---- A whole answer, as it comes over the network ----

struct Wire {
  std::string data;
  size_t at = 0;
  uint32_t seed = 1;
};

// Gives a few bytes at a time, as records of a secure connection come in.
static int wireRead(void *context, uint8_t *out, size_t size) {
  Wire *wire = static_cast<Wire *>(context);
  wire->seed = wire->seed * 1103515245u + 12345u;
  size_t n = 1 + wire->seed / 65536u % size;
  if (n > wire->data.size() - wire->at) {
    n = wire->data.size() - wire->at;
  }
  memcpy(out, wire->data.data() + wire->at, n);
  wire->at += n;
  return (int)n;
}

// What ArduinoJson takes at most for a filtered answer.
struct CountingAllocator : ArduinoJson::Allocator {
  size_t now = 0;
  size_t most = 0;
  void *allocate(size_t size) override {
    size_t *block = static_cast<size_t *>(malloc(sizeof(size_t) * 2 + size));
    block[0] = size;
    now += size;
    most = now > most ? now : most;
    return block + 2;
  }
  void deallocate(void *pointer) override {
    if (pointer != nullptr) {
      size_t *block = static_cast<size_t *>(pointer) - 2;
      now -= block[0];
      free(block);
    }
  }
  void *reallocate(void *pointer, size_t size) override {
    if (pointer == nullptr) {
      return allocate(size);
    }
    size_t *block = static_cast<size_t *>(pointer) - 2;
    now = now - block[0] + size;
    most = now > most ? now : most;
    block = static_cast<size_t *>(realloc(block, sizeof(size_t) * 2 + size));
    block[0] = size;
    return block + 2;
  }
};

static void testWholeAnswer() {
  const uint32_t now = utc("2026-12-21T16:12:00Z");
  const uint32_t start = utc("2026-12-21T09:00:00Z");
  // The service's own size: some sixty layers, most of them passed over, of an entry for each hour.
  std::vector<std::string> hourly, sky, snow;
  for (unsigned hour = 0; hour < 182; ++hour) {
    hourly.push_back(entry(start + hour * 3600, 1, -5.0 + (double)(hour % 24) / 1.8));
    sky.push_back(entry(start + hour * 3600, 1, 30 + hour % 60));
  }
  for (unsigned period = 0; period < 20; ++period) {
    snow.push_back(entry(utc("2026-12-21T12:00:00Z") + period * 21600, 6, period == 1 ? 10.16 : 0));
  }
  Answer answer;
  answer.add("dewpoint", "wmoUnit:degC", join(hourly));
  answer.add("temperature", "wmoUnit:degC", join(hourly));
  answer.add("maxTemperature", "wmoUnit:degC", join(hourly));
  answer.add("relativeHumidity", "wmoUnit:percent", join(sky));
  answer.add("skyCover", "wmoUnit:percent", join(sky));
  answer.add("windChill", "wmoUnit:degC", join(hourly));
  answer.add("hazards", nullptr,
             "{\"validTime\":\"2026-12-21T09:00:00+00:00/P2DT3H\",\"value\":[{\"phenomenon\":\"WW\",\"significance\":\"Y\"}]}");
  answer.add("snowfallAmount", "wmoUnit:mm", join(snow));
  for (int i = 0; i < 6; ++i) {
    answer.add(("windSpeed" + std::to_string(i)).c_str(), "wmoUnit:km_h-1", join(hourly));
  }
  const std::string body = answer.text();
  CHECK(body.size() > 120000);

  std::string direct;
  CHECK(take(&direct, answer, now, kWest));
  CHECK_TEXT(marksAt(direct, "2026-12-21T12:00:00Z").substr(0, 1), ".");
  CHECK_TEXT(marksAt(direct, "2026-12-21T18:00:00Z").substr(0, 1), "4");

  for (int way = 0; way < 3; ++way) {
    Wire wire;
    wire.data = "HTTP/1.1 200 OK\r\nServer: nginx\r\nContent-Type: application/geo+json\r\n";
    if (way == 0) {
      wire.data += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    } else {
      wire.data += "Transfer-Encoding: chunked\r\n\r\n";
      for (size_t i = 0; i < body.size(); i += way == 1 ? 8192 : 701) {
        const std::string part = body.substr(i, way == 1 ? 8192 : 701);
        char size[24];
        snprintf(size, sizeof(size), "%zx\r\n", part.size());
        wire.data += size + part + "\r\n";
      }
      wire.data += "0\r\n\r\n";
    }
    const std::string whole = wire.data;
    CountingAllocator memory;
    {
      NwsHttpReader reader;
      reader.begin(wireRead, &wire, NWS_HTTP_BODY_MAX);
      CHECK(reader.readHead() && reader.status == 200);
      JsonDocument filter(&memory), doc(&memory);
      forecastFilter(&filter);
      CHECK(nwsParseBody(reader, filter, doc) == DeserializationError::Ok);
      Forecast forecast(now, kWest);
      CHECK(forecast.read(doc));
      char record[RECORD_SIZE] = "";
      takeForecast(record, forecast);
      CHECK_TEXT(record, direct);
    }
    CHECK(memory.now == 0 && memory.most < 60000);  // on this PC, whose pointers are twice the Opta's
    // Cut anywhere, it is not taken for a whole one.
    for (size_t cut = 0; cut + 5 < whole.size(); cut += 9973) {
      Wire short_;
      short_.data = whole.substr(0, cut);
      NwsHttpReader reader;
      reader.begin(wireRead, &short_, NWS_HTTP_BODY_MAX);
      JsonDocument filter, doc;
      forecastFilter(&filter);
      CHECK(!reader.readHead() || nwsParseBody(reader, filter, doc) != DeserializationError::Ok);
    }
  }
}

// ---- A made-up weather, forecast and looked back on ----

static uint32_t gSeed = 360;
static unsigned roll(unsigned below) {
  gSeed = gSeed * 1103515245u + 12345u;
  return (gSeed >> 16) % below;
}

static const float kPlaces[] = {-96.0f, -68.8f, -122.4f, -157.8f, -147.7f};
static const std::string kTenths = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

// Whether an hour of a period has daylight at a place: from 8 to 16 by the sun.
static bool hasDaylight(uint32_t period, int hour, float longitude) {
  const double solar = fmod((double)(period % 4) * 6 + hour + 0.5 + longitude / 15.0 + 48.0, 24.0);
  return solar >= 8 && solar < 16;
}

// A layer of an answer with holes in it: its entries, and what it says of each hour of the record,
// kNone where it says nothing. At times all of it is left out.
static const int kNone = -1000;
static std::vector<int> makeLayer(uint32_t from, double unit, bool amount, int (*value)(),
                                  std::vector<std::string> *entries) {
  std::vector<int> hours(PERIODS_KEPT * 6, kNone);
  if (roll(6) == 0) {
    return hours;
  }
  for (size_t at = roll(100); at < hours.size();) {
    const unsigned lasts = 1 + roll(roll(3) == 0 ? 20 : 7);
    const uint32_t start = from + (uint32_t)at * 3600;
    const int each = value();
    const unsigned hole = roll(12);
    if (hole == 0) {
      entries->push_back(entry(iso(start) + "/PT" + std::to_string(lasts) + "H", "null"));
    } else if (hole > 1) {
      entries->push_back(entry(start, lasts, each * unit * (amount ? lasts : 1)));
      for (size_t i = at; i < at + lasts && i < hours.size(); ++i) {
        hours[i] = each;
      }
    }
    at += lasts;
  }
  return hours;
}

// Clients over some weeks each, with the watch that they run (panelday::Watch): polls that miss hours, a
// clock that is not set for a while after a start, sun in long runs and in bursts, restarts that go
// back to a flash copy, a report each day, some of which are lost, and at times a copy that is not
// written when a day ends, so that a restart soon after goes back to one from before that day's report.
// At each alarm of the watch, the earliest that the server takes the last steady sun for is held against
// when it was. And at each report, what the server takes of its count (coveredOf()) is held against what
// that count is made of, which the server cannot see.
static void testLastSunOfClients() {
  unsigned long told = 0, whole = 0, near = 0, bursts = 0;
  unsigned long judged = 0, refused = 0, twice = 0, twiceRefused = 0, wentBack = 0;
  for (int client = 0; client < 300; ++client) {
    const bool steady = client % 3 == 0;  // one that is always on, with every report delivered,
    const bool lossy = client % 3 == 1;   // and one whose copy is not written at times when a day ends
    const uint32_t spacing = 60 * (1 + roll(client % 2 == 0 ? 5 : 40));
    panelday::Watch watch;
    watch.setPollInterval(spacing * 1000);
    panelday::State copy = watch.state();
    panelday::Strip days{};
    const uint32_t start = utc("2026-12-01T00:00:00Z") + roll(86400);
    uint32_t now = start, clockFrom = start, report = (start / 86400 + 1) * 86400 + 8 * 3600, copied = start;
    uint32_t sun = 0;       // the last poll with steady sun
    uint32_t burst = 0;     // the last half hour with five minutes of sun that were not steady
    uint32_t lit = 0;       // the time of sun in a row that is on
    uint32_t litUntil = 0;  // and when it ends
    // Of the count of the day under way: how much is from before the last report that the server has with a
    // profile (`reported`), and how much is of polls without a clock. And the same of the count in the copy.
    uint32_t reported = 0, oldSec = 0, noClockSec = 0, copyOldSec = 0, copyNoClockSec = 0;
    uint32_t restartAt = 0;  // a restart that is still to come, 0 for none
    const auto restart = [&]() {
      watch.restore(copy);
      oldSec = copyOldSec;
      noClockSec = copyNoClockSec;
      wentBack += copyOldSec != 0 ? 1 : 0;
    };
    while (now < start + 21 * 86400) {
      uint32_t step = spacing + roll(20);
      if (!steady && roll(86400 / spacing) == 0) {
        step += roll(3) == 0 ? roll(40 * 3600) : roll(3 * 3600);  // the client is off, or its line is down
        if (roll(2) == 0) {
          restart();
          clockFrom = now + step + (roll(3) == 0 ? roll(5 * 3600) : 0);
        }
      }
      now += step;
      if (restartAt != 0 && now >= restartAt) {
        restartAt = 0;
        restart();
      }
      const uint32_t ms = (uint32_t)((uint64_t)now * 1000);
      const bool clock = now >= clockFrom;

      // Daylight from 14:00 to 22:00. A run of sun begins in it at times, most often a burst.
      if (now >= litUntil && now % 86400 >= 14 * 3600 && now % 86400 < 22 * 3600 && roll(24 * 3600 / spacing) == 0) {
        litUntil = now + (roll(12) == 0 ? 600 + roll(4 * 3600) : roll(900));
      }
      const bool sunny = now < litUntil;
      lit = sunny ? lit + step : 0;
      const panelday::Sample sample = {12.5f, sunny ? 17.5f : 2.5f, sunny ? 1.5f : 0.0f};
      const uint32_t before = watch.darkSec();
      const uint32_t counted = watch.today().seenSec;
      const panelday::Change change = watch.addPoll(ms, sample, clock ? now : 0);
      noClockSec += clock ? 0 : watch.today().seenSec - counted;
      if (watch.darkSec() == 0 && sunny) {
        sun = now;
      } else if (lit >= 300) {
        burst = now;
      }

      if (change.event == panelday::EVENT_DARK || change.event == panelday::EVENT_STILL_DARK) {
        const uint32_t hours = change.darkSec / 3600;
        const uint32_t earliest = lastSunOf(days, now, hours);
        // Never later than it was, nor than the client's first poll where it saw no steady sun.
        CHECK(earliest <= (sun != 0 ? sun : start));
        if (clock && earliest != 0) {
          ++told;
          bursts += burst > sun ? 1 : 0;
          if (steady) {
            // With nothing missed it is no more than the time since the last report earlier.
            ++whole;
            CHECK(sun == 0 || earliest + 26 * 3600 > sun);
            near += sun / 86400 == earliest / 86400 ? 1 : 0;
          }
        }
        watch.said();
      }
      // The client writes its copy every 6 hours, after an event, and when a long time without sun ends.
      if (now - copied >= 6 * 3600 || change.event != panelday::EVENT_NONE || (before > 3 * 3600 && sun == now)) {
        copy = watch.state();
        copied = now;
        copyOldSec = oldSec;
        copyNoClockSec = noClockSec;
      }
      if (now >= report) {
        JsonDocument doc;
        panelday::writeDay(watch.today(), watch.alert(), watch.darkSec(), doc.to<JsonObject>());
        if (clock && watch.turnTo(now)) {
          panelday::writeProfile(watch.slots(), doc.as<JsonObject>());
        }
        // Without a clock the day ends when its note arrives, which can be hours later.
        const uint32_t end = clock ? now : now + roll(4 * 3600);
        panelday::DayMark day;
        uint16_t dark = 0;
        CHECK(panelday::readDay(doc.as<JsonObjectConst>(), end, &day, &dark));
        panelday::readProfile(doc.as<JsonObjectConst>(), &day);
        const bool got = watch.today().seenSec != 0 && (steady || roll(12) != 0) && days.add(day);
        if (got && panelday::hasProfile(day)) {
          // The day as the server has it now, where the report before it in the strip is the last that it got.
          for (uint8_t i = 1; i < days.size(); ++i) {
            if (days.at(i).end != day.end || days.at(i - 1).end != reported) {
              continue;
            }
            uint32_t covered = 0;
            const bool taken = coveredOf(day, reported, &covered);
            ++judged;
            refused += taken ? 0 : 1;
            twice += oldSec != 0 ? 1 : 0;
            twiceRefused += oldSec != 0 && !taken ? 1 : 0;
            // A count that is not taken has that much from before the day, or of polls that are in no half hour.
            CHECK(taken || oldSec + noClockSec + 60 > COVERED_SLACK_SEC);
            // Half a day that is told a second time does not go through, in a day that its profile has all of.
            CHECK(!taken || oldSec <= 12 * 3600 || day.end - reported > 86400 + panelday::SLOT_SEC);
            // No more is taken than was told. Of a client that is always on, all but the report's own half hour.
            CHECK(!taken || covered <= day.seenMin * 60u);
            CHECK(!steady || (taken && covered + panelday::SLOT_SEC + 60 >= day.seenMin * 60u));
          }
          reported = day.end;
        }
        watch.finishDay(ms);
        oldSec = 0;
        noClockSec = 0;
        // The write that ends the day in the copy fails at times. The copy is then one from before this report,
        // with the count that the report told, until the next write. At times a restart comes first.
        if (!lossy || roll(4) != 0) {
          copy = watch.state();
          copyOldSec = 0;
          copyNoClockSec = 0;
        } else {
          if (got && panelday::hasProfile(day)) {
            copyOldSec = copy.day.seenSec;
          }
          if (roll(2) == 0) {
            restartAt = now + 1 + roll(3 * 3600);
          }
        }
        copied = now;
        report += 86400;
        while (report <= now) {
          report += 86400;
        }
      }
    }
  }
  CHECK(told > 1000 && whole > 300 && bursts > 300 && near * 10 > whole * 7);
  // Days that told time a second time, nearly all of them refused, and others refused for their polls without a clock.
  CHECK(judged > 4000 && wentBack > 250 && twice > 150 && twiceRefused * 10 > twice * 9 && refused > twiceRefused + 40);
}

// Answers with holes, each on a record of any marks: every period after it, by the hours that the
// answer had of it.
static void testHoles() {
  unsigned long seen[3][3] = {};  // of the snow, the sky and the air: none, a part or the whole of a period
  for (int round = 0; round < 500; ++round) {
    const float longitude = kPlaces[round % 5];
    const uint32_t now = utc("2026-12-01T00:00:00Z") + roll(30000) * 3600;
    const uint32_t first = now / PERIOD_SEC - PERIODS_BACK;
    const uint32_t from = first * PERIOD_SEC;
    std::string before;
    for (int p = 0; p < PERIODS_KEPT; ++p) {
      before += "-..0015z"[roll(8)];
      before += "-01AFUZafuz"[roll(11)];
    }
    std::vector<std::string> entries[3];
    const std::vector<int> layers[3] = {
        // fiftieths of an inch in an hour, percent, degrees C
        makeLayer(from, 0.508, true, [] { return roll(2) == 0 ? 0 : (int)roll(9); }, &entries[0]),
        makeLayer(from, 1.0, false, [] { return (int)roll(101); }, &entries[1]),
        makeLayer(from, 1.0, false, [] { return (int)roll(14) - 2; }, &entries[2])};
    static const char *const kNames[3][2] = {
        {"snowfallAmount", "wmoUnit:mm"}, {"skyCover", "wmoUnit:percent"}, {"temperature", "wmoUnit:degC"}};
    Answer answer;
    bool any = false;
    for (int layer = 0; layer < 3; ++layer) {
      answer.add(kNames[layer][0], kNames[layer][1], join(entries[layer]));
      for (int hour : layers[layer]) {
        any = any || hour != kNone;
      }
    }
    std::string record = std::to_string(first) + ":" + before;
    CHECK(take(&record, answer, now, longitude) == any);

    for (int p = 0; p < PERIODS_KEPT; ++p) {
      int hours[3] = {0, 0, 0}, sums[3] = {0, 0, 0}, daylight = 0, warm = 0;
      for (int h = 0; h < 6; ++h) {
        for (int layer = 0; layer < 3; ++layer) {
          const int value = layers[layer][p * 6 + h];
          if (value != kNone) {
            ++hours[layer];
            const bool counts = layer != 1 || hasDaylight(first + (uint32_t)p, h, longitude);
            sums[layer] += counts ? value : 0;
            daylight += layer == 1 && counts ? 1 : 0;
            warm += layer == 2 && value >= 4 ? 1 : 0;
          }
        }
      }
      for (int layer = 0; layer < 3; ++layer) {
        ++seen[layer][hours[layer] == 0 ? 0 : (hours[layer] < 6 ? 1 : 2)];
      }
      const char snowBefore = before[2 * p], airBefore = before[2 * p + 1];
      const int tenths = sums[0] == 0 ? -1 : (int)fmin(61, (sums[0] * 2 + 5) / 10);
      char snow = snowBefore;
      if (hours[0] == 6 || tenths > snowTenths(snowBefore)) {
        snow = tenths < 0 ? '.' : kTenths[tenths];
      } else if (tenths < 0 && warm == 6) {
        snow = '.';
      }
      char air = airBefore;
      if (hours[1] + hours[2] > 0) {
        const double told = daylight > 0 ? (double)sums[1] / daylight : -1;
        const double cloud = hours[1] == 6 || cloudPercent(airBefore) < 0 ? told : cloudPercent(airBefore);
        const bool isWarmNow = hours[2] == 6 ? sums[2] >= 24 : isWarm(airBefore);
        air = cloud < 0 ? (isWarmNow ? '1' : '0') : (char)((isWarmNow ? 'a' : 'A') + (int)floor(cloud / 4 + 0.5));
      }
      const Marks marks = marksOf(record.c_str(), first + (uint32_t)p);
      CHECK(marks.snow == snow && marks.air == air);
    }
  }
  for (const auto &layer : seen) {
    CHECK(layer[0] > 1000 && layer[1] > 1000 && layer[2] > 1000);
  }
}

struct Weather {
  uint32_t from;                 // the first period
  std::vector<double> snowMm;    // by the period
  std::vector<int> cloud, air;   // by the hour: percent, degrees C
};

static Weather makeWeather(uint32_t from, int periods) {
  Weather weather;
  weather.from = from;
  int cloud = (int)roll(101), air = (int)roll(20) - 8;
  const unsigned snowy = 2 + roll(12);
  for (int p = 0; p < periods; ++p) {
    const unsigned r = roll(snowy);
    // The 0.003 keep the snow of any number of its hours off the half tenths of an inch.
    weather.snowMm.push_back(r == 0 ? (double)(1 + roll(1200)) / 10.0 + 0.003 : (r == 1 && roll(3) == 0 ? 0.4 : 0.0));
    for (int h = 0; h < 6; ++h) {
      cloud = roll(4) == 0 ? (int)roll(101) : cloud;
      air += (int)roll(5) - 2;
      air = air < -20 ? -20 : (air > 25 ? 25 : air);
      weather.cloud.push_back(cloud);
      weather.air.push_back(air);
    }
  }
  return weather;
}

// The forecast that is made at a time: from six hours before it on, the snow for four days, alike
// hours put together.
static Answer forecastOf(const Weather &weather, uint32_t madeAt) {
  const uint32_t start = madeAt / 3600 * 3600 - 6 * 3600;
  const uint32_t zero = weather.from * PERIOD_SEC;
  std::vector<std::string> snow, sky, air;
  for (uint32_t at = start; at < start + 90 * 3600;) {
    const uint32_t end = (at / PERIOD_SEC + 1) * PERIOD_SEC;
    const double mm = weather.snowMm[at / PERIOD_SEC - weather.from];
    snow.push_back(entry(at, (end - at) / 3600, mm * (double)(end - at) / PERIOD_SEC));
    at = end;
  }
  const std::vector<int> *const hours[2] = {&weather.cloud, &weather.air};
  std::vector<std::string> *const out[2] = {&sky, &air};
  for (int layer = 0; layer < 2; ++layer) {
    for (uint32_t at = start; at < start + 160 * 3600;) {
      const int value = (*hours[layer])[(at - zero) / 3600];
      uint32_t end = at + 3600;
      while (end < start + 160 * 3600 && (*hours[layer])[(end - zero) / 3600] == value) {
        end += 3600;
      }
      out[layer]->push_back(entry(at, (end - at) / 3600, value));
      at = end;
    }
  }
  Answer answer;
  answer.add("temperature", "wmoUnit:degC", join(air));
  answer.add("skyCover", "wmoUnit:percent", join(sky));
  answer.add("snowfallAmount", "wmoUnit:mm", join(snow));
  return answer;
}

// What the text is to be told, from the weather itself, how many hours of each of its periods were
// forecast at a time and the first period that the record still holds.
static std::string toBeTold(const Weather &weather, const std::vector<int> &known, uint32_t held, uint32_t at,
                            uint32_t hours, uint32_t sunAt, float longitude) {
  const int last = (int)(at / PERIOD_SEC - weather.from);
  const int first = (int)((at - hours * 3600) / PERIOD_SEC - weather.from);
  bool clear = sunAt != 0;
  for (int p = (int)(sunAt / PERIOD_SEC) - (int)weather.from; sunAt != 0 && p < first; ++p) {
    clear = clear && p >= (int)held - (int)weather.from && p >= 0 && known[p] == 6 && weather.snowMm[p] <= 0;
  }
  int tenths = 0, cloud = 0, days = 0, firstSnow = -1, lastSnow = -1;
  for (int p = first; p <= last; ++p) {
    clear = clear && known[p] == 6;
    const double inches = weather.snowMm[p] * known[p] / 6 / 25.4;
    int warmSince = 0;
    for (int later = p + 1; later < last; ++later) {
      int sum = 0;
      for (int h = 0; h < 6; ++h) {
        sum += weather.air[later * 6 + h];
      }
      warmSince += known[later] == 6 && sum >= 24 ? 1 : 0;
    }
    if (weather.snowMm[p] > 0) {
      clear = false;
      const int t = (int)fmin(61, floor(inches * 10 + 0.5));
      if (t > 0 && warmSince < 4) {
        tenths += t;
        firstSnow = firstSnow < 0 ? p : firstSnow;
        lastSnow = p;
      }
    }
    int sum = 0, count = 0;
    for (int h = 0; h < 6; ++h) {
      if (hasDaylight(weather.from + (uint32_t)p, h, longitude)) {
        sum += weather.cloud[p * 6 + h];
        ++count;
      }
    }
    if (count > 0) {
      cloud += 4 * (int)floor((double)sum / count / 4 + 0.5);
      ++days;
    }
  }
  if (tenths > 0) {
    // Snow to look for first: the first of it was forecast for a period before the alarm's own that
    // began less than a day after the sun that the hours count from.
    const double sinceSun = (weather.from + (double)firstSnow) * 21600.0 - ((double)at - hours * 3600.0);
    const char *const kind = firstSnow < last && sinceSun < 86400.0 ? "" : "later, ";
    char text[64];
    int y, m1, d1, m2, d2;
    static const char *const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const double shift = longitude * 240.0 + 10800.0;
    nwsCivilFromDays((int32_t)floor(((weather.from + (uint32_t)firstSnow) * 21600.0 + shift) / 86400.0), &y, &m1, &d1);
    nwsCivilFromDays((int32_t)floor(((weather.from + (uint32_t)lastSnow) * 21600.0 + shift) / 86400.0), &y, &m2, &d2);
    if (m1 != m2) {
      snprintf(text, sizeof(text), "%s%d on %s %d to %s %d", kind, tenths, kMonths[m1 - 1], d1, kMonths[m2 - 1], d2);
    } else if (d1 != d2) {
      snprintf(text, sizeof(text), "%s%d on %s %d to %d", kind, tenths, kMonths[m1 - 1], d1, d2);
    } else {
      snprintf(text, sizeof(text), "%s%d on %s %d", kind, tenths, kMonths[m1 - 1], d1);
    }
    return text;
  }
  if (!clear) {
    return "nothing";
  }
  if (days == 0) {
    return "no snow, -";
  }
  const int mean = (cloud + days / 2) / days;
  return std::string("no snow, ") + (mean <= 25   ? "sunny"
                                     : mean <= 50 ? "mostly sunny"
                                     : mean <= 69 ? "partly sunny"
                                     : mean <= 87 ? "mostly cloudy"
                                                  : "cloudy");
}

static void testWalk() {
  unsigned long said[4] = {0, 0, 0, 0};
  for (int walk = 0; walk < 40; ++walk) {
    const float longitude = kPlaces[walk % 5];
    const uint32_t from = utc("2026-12-01T00:00:00Z") / PERIOD_SEC + roll(400);
    const Weather weather = makeWeather(from, 200);
    std::vector<int> known(200, 0);
    std::string record;
    uint32_t now = (from + 4) * PERIOD_SEC + roll(PERIOD_SEC);
    uint32_t outageEnds = 0;
    uint32_t held = 0;
    while (now / PERIOD_SEC < from + 150) {
      if (now >= outageEnds) {
        // The forecast at hand was made up to three hours ago. It tells of the periods from six hours
        // before that on, of the first at times in part, up to the last that the record keeps.
        const uint32_t madeAt = now - roll(3 * 3600);
        CHECK(take(&record, forecastOf(weather, madeAt), now, longitude));
        held = now / PERIOD_SEC - PERIODS_BACK;
        const uint32_t begins = madeAt / 3600 * 3600 - 6 * 3600;
        const int on = (int)(now / PERIOD_SEC - from);
        for (int p = on - 2; p < on + PERIODS_KEPT - PERIODS_BACK; ++p) {
          const int64_t hours = ((int64_t)(from + (uint32_t)p + 1) * PERIOD_SEC - begins) / 3600;
          known[p] = (int)std::max<int64_t>(known[p], std::min<int64_t>(hours, 6));
        }
        if (roll(20) == 0) {
          outageEnds = now + 3600 + roll(6 * 86400);
        }
      }
      // An alarm at any time of the next hours, of any length that the record can tell of.
      for (int i = 0; i < 6; ++i) {
        const uint32_t at = now + roll(6 * 3600);
        const uint32_t on = at / PERIOD_SEC;
        const uint32_t hours = 26 + 24 * roll(6);
        const uint32_t counted = at - hours * 3600;
        if (counted / PERIOD_SEC < now / PERIOD_SEC - PERIODS_BACK || counted / PERIOD_SEC < from ||
            (now < outageEnds && on - now / PERIOD_SEC > 0)) {
          continue;
        }
        // The sun that the server knows of: most often the one that the hours count from, at times one
        // of some days before, later bursts, or none.
        const unsigned which = roll(8);
        const uint32_t sunAt = which == 0   ? 0
                               : which == 1 ? counted + roll(20 * 3600)
                               : which < 4  ? counted - roll(5 * 86400)
                                            : counted - roll(3600);
        const std::string got = told(record, iso(at).c_str(), hours, longitude, sunAt);
        CHECK_TEXT(got, toBeTold(weather, known, held, at, hours, sunAt, longitude));
        ++said[got == "nothing" ? 0 : (got.compare(0, 7, "no snow") == 0 ? 1 : (got.compare(0, 5, "later") == 0 ? 3 : 2))];
      }
      now += 6 * 3600 - 300 + roll(600);
    }
  }
  // Each of the four came up often enough to have been tested.
  CHECK(said[0] > 1000 && said[1] > 1000 && said[2] > 1000 && said[3] > 1000);
}

int main() {
  testMarks();
  testPlaces();
  testIntervals();
  testOneForecast();
  testWhatIsPassedOver();
  testRecord();
  testAlarms();
  testPartOfAPeriod();
  testEachByItself();
  testCovered();
  testLastSun();
  testCopyFromBeforeAReport();
  testMissedHours();
  testWholeAnswer();
  testLastSunOfClients();
  testHoles();
  testWalk();

  printf("panel_weather: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
