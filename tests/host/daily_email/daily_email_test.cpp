// Host tests for what the server's daily email says of the age of its readings.
//
//   - Each reading comes with the time at which it was taken. One of a day or more is old, as the
//     email of the day before had it already: it says for how long there has been no new one
//     (noNewReadingFor()), and the subject names its site (oldReadingsMark()).
//   - An email that is too large goes without those times, the new readings' first and the old ones'
//     last (dropReadingTimes()). Whatever could go out before the email had them still does.
//   - The reminder of an alarm that goes on says when its value was read (checkAlarmReminders()).
//
// The code is the sketch's own text, which the Makefile copies into the build folder. That a note's
// value gets the right time in the first place is for ../day_change to test, and how the script on
// the /email-setup page lays the email out is for ../email_bridge.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <string>
#include <vector>

#include "Arduino.h"  // the stub of ../viewer_notes

// The memory that the JSON documents ask for (ArduinoJson's allocator takes it through these two),
// and the Strings: the test can refuse one request for it, and every one after it.
static unsigned long memoryAsked = 0;        // how many requests there were
static unsigned long memoryRefusedFrom = 0;  // the first that is refused (0: none is)
static bool memoryRefused() { return ++memoryAsked >= memoryRefusedFrom && memoryRefusedFrom != 0; }
static void *hostMalloc(size_t size) { return memoryRefused() ? nullptr : malloc(size); }
static void *hostRealloc(void *held, size_t size) { return memoryRefused() ? nullptr : realloc(held, size); }
#define malloc hostMalloc
#define realloc hostRealloc
#include <ArduinoJson.h>
#undef malloc
#undef realloc
extern "C" {
void *tankStringRealloc(void *held, size_t size) { return hostRealloc(held, size); }
// What else String.cpp takes from the board's core, for numbers. No String here is made of one.
char *itoa(int, char *, int) { abort(); }
char *ltoa(long, char *, int) { abort(); }
char *utoa(unsigned, char *, int) { abort(); }
char *ultoa(unsigned long, char *, int) { abort(); }
char *dtostrf(double, signed char, unsigned char, char *) { abort(); }
}

#include "TankAlarm_ClientPower.h"
#include "TankAlarm_DigitalDisplay.h"
#include "TankAlarm_LocalClock.h"
#include "TankAlarm_SensorName.h"

static int failures = 0, checks = 0;
// Counts a failure. The first ones are printed: a loop can bring thousands of the same.
static bool failed() { return ++failures <= 40; }
#define CHECK(cond)                                                                                \
  do {                                                                                             \
    ++checks;                                                                                      \
    if (!(cond) && failed()) {                                                                     \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                    \
    }                                                                                              \
  } while (0)

#define CHECK_TEXT(actual, expected)                                                               \
  do {                                                                                             \
    ++checks;                                                                                      \
    const std::string got = (actual);                                                              \
    if (got != (expected) && failed()) {                                                           \
      fprintf(stderr, "%s:%d: got %s, expected %s\n", __FILE__, __LINE__, got.c_str(),            \
              std::string(expected).c_str());                                                      \
    }                                                                                              \
  } while (0)

// strlcpy() and strlcat() are not in every PC's C library.
static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  if (size > 0) snprintf(dst, size, "%s", src);
  return strlen(src);
}
static size_t hostStrlcat(char *dst, const char *src, size_t size) {
  const size_t used = strlen(dst);
  return used + hostStrlcpy(dst + used, src, size - used);
}
#define strlcpy hostStrlcpy
#define strlcat hostStrlcat

// --- The clock ---

static double now = 0.0;
unsigned long millis() { return 0; }
static void delay(unsigned long) {}
static double currentEpoch() { return now; }

static const double MINUTE = 60.0, HOUR = 3600.0, DAY = 86400.0;

// UTC, in 2026 but for `year`
static double utc(int month, int day, int hour, int minute, int second = 0, int year = 2026) {
  struct tm parts = {};
  parts.tm_year = year - 1900;
  parts.tm_mon = month - 1;
  parts.tm_mday = day;
  parts.tm_hour = hour;
  parts.tm_min = minute;
  parts.tm_sec = second;
  return (double)timegm(&parts);
}
// Tulsa in winter: six hours behind UTC
static double cst(int month, int day, int hour, int minute, int second = 0) {
  return utc(month, day, hour, minute, second) + 6 * HOUR;
}

// --- note-c's JSON objects and the Notecard, as far as the two functions use them ---

// They always find memory: note-c makes an object whole or gives none, which the sketch asks for.
struct NoteMemory : ArduinoJson::Allocator {
  void *allocate(size_t size) override { return malloc(size); }
  void deallocate(void *block) override { free(block); }
  void *reallocate(void *block, size_t size) override { return realloc(block, size); }
};
static NoteMemory noteMemory;
struct PlainDocument : JsonDocument {
  PlainDocument() : JsonDocument(&noteMemory) {}
};

struct J {
  PlainDocument doc;
};
static void JDelete(J *object) { delete object; }
static J *JParse(const char *text) {
  J *object = new J();
  if (deserializeJson(object->doc, text) || !object->doc.is<JsonObject>()) {
    delete object;
    return nullptr;
  }
  return object;
}
static void JAddStringToObject(J *object, const char *name, const char *value) { object->doc[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->doc[name] = value; }
static void JAddItemToObject(J *object, const char *name, J *item) {
  object->doc[name] = item->doc;
  delete item;
}
static const char *JGetString(J *object, const char *name) { return object->doc[name] | ""; }

static std::vector<std::string> emails;  // the bodies of the notes to email.qo
struct Notecard {
  J *newRequest(const char *) { return new J(); }
  J *requestAndResponse(J *req) {
    CHECK_TEXT(req->doc["file"] | "", "email.qo");
    std::string body;
    serializeJson(req->doc["body"], body);
    emails.push_back(body);
    delete req;
    return new J();
  }
  void deleteResponse(J *rsp) { delete rsp; }
};
static Notecard notecard;
static void stampSchemaVersion(J *body) { body->doc["_sv"] = 1; }

// --- The rest of the server, as far as the two functions ask it ---

struct Settings {
  char serverName[32];
  char dailyEmail[64];
  int16_t dailyTzOffsetMinutes;
  uint8_t dailyDstMode;
  uint8_t smsReminderHours;
  bool smsOnHigh;
  bool smsOnLow;
};
static Settings gConfig;

enum TankAlarmStored : uint8_t { TANKALARM_STORED_NONE, TANKALARM_STORED_READ };
static std::string format;  // the file of the Daily Report Editor; empty: none is stored
static TankAlarmStored loadEmailFormat(JsonDocument &doc) {
  if (format.empty()) return TANKALARM_STORED_NONE;
  CHECK(!deserializeJson(doc, format));
  return TANKALARM_STORED_READ;
}
static bool loadContactsConfig(JsonDocument &) { return false; }
static bool isEmailOptedOut(const JsonDocument &, const char *) { return false; }
static void buildEmailMessageId(char *out, size_t size) { snprintf(out, size, "dev:server-%lu-1", (unsigned long)now); }
static void logTransmission(const char *, const char *, const char *, const char *, const char *) {}
static void dfuKickWatchdog() {}
static std::string panelText;  // the line under "Solar panels:"; empty: no panel needs a look
static void addPanelsToDailyEmail(JsonDocument &doc, double) {
  if (panelText.empty()) return;
  JsonObject line = doc["panels"].to<JsonArray>().add<JsonObject>();
  line["site"] = "Silas";
  line["text"] = panelText;
}
static void addChargerLogsToDailyEmail(JsonDocument &, double) {}
static void chargerLogLinesTold() {}

static std::vector<std::string> alerts;  // the texts of the reminders, each as an SMS and as an email
static uint8_t sendSmsAlert(const char *message, const char *alarmId) {
  alerts.push_back(std::string("sms ") + alarmId + ": " + message);
  return 1;
}
static uint8_t sendEmailAlert(const char *subject, const char *message, const char *alarmId) {
  alerts.push_back(std::string(subject) + " " + alarmId + ": " + message);
  return 1;
}
static bool gSensorRegistryDirty = false;

#include <daily_email_blocks.inc>
#include <daily_email_server.inc>

// --- Helpers ---

static void freshServer() {
  gConfig = Settings();
  strlcpy(gConfig.serverName, "Tulsa", sizeof(gConfig.serverName));
  strlcpy(gConfig.dailyEmail, "ops@example.com", sizeof(gConfig.dailyEmail));
  gConfig.dailyTzOffsetMinutes = -360;
  gConfig.smsReminderHours = 6;
  gConfig.smsOnHigh = true;
  gConfig.smsOnLow = true;
  format.clear();
  panelText.clear();
  gSensorRecordCount = 0;
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  gLastDailyEmailSentEpoch = 0.0;
  gSensorRegistryDirty = false;
  emails.clear();
  alerts.clear();
  Serial.printed.clear();
}

// A sensor whose value was read at `readAt` (0: no note says when), and whose last note came at `heardAt`
static SensorRecord &sensor(const char *site, uint8_t index, double readAt, double heardAt) {
  SensorRecord &rec = gSensorRecords[gSensorRecordCount++];
  strlcpy(rec.clientUid, "dev:860000000000001", sizeof(rec.clientUid));
  strlcpy(rec.site, site, sizeof(rec.site));
  strlcpy(rec.label, "Cox Wellhead", sizeof(rec.label));
  strlcpy(rec.measurementUnit, "psi", sizeof(rec.measurementUnit));
  strlcpy(rec.alarmType, "clear", sizeof(rec.alarmType));
  rec.sensorIndex = index;
  rec.currentValue = 31.7f;
  rec.sensorMa = 14.15f;
  rec.readingEpoch = readAt;
  rec.lastUpdateEpoch = heardAt;
  return rec;
}
static SensorRecord &sensor(const char *site, uint8_t index, double readAt) { return sensor(site, index, readAt, readAt); }

// The body of the email that goes out at `at`, or "" when none does
static std::string emailAt(double at) {
  now = at;
  gLastDailyEmailSentEpoch = 0.0;
  emails.clear();
  Serial.printed.clear();
  sendDailyEmail();
  CHECK(emails.size() <= 1);
  return emails.empty() ? "" : emails[0];
}
// What that email says: the member `name` of its reading `index`, or "-" where it has none; and its subject
static std::string said(const std::string &email, size_t index, const char *name) {
  PlainDocument doc;
  CHECK(!deserializeJson(doc, email));
  JsonVariantConst value = doc["sensors"][index][name];
  return value.isNull() ? "-" : value.as<std::string>();
}
static std::string subjectOf(const std::string &email) {
  PlainDocument doc;
  CHECK(!deserializeJson(doc, email));
  return doc["subject"] | "-";
}

// --- The tests ---

// Dec 23 and 24, 2026: a client whose battery ran down after its report of 2 AM. Both emails had
// "31.7 (14.15 mA)" and nothing else, though the reading was new in the first alone.
static void testTheSameReadingInTwoEmails() {
  freshServer();
  format = "{\"emailSubject\":\"Daily Sensor Summary - {date}\"}";
  sensor("Silas", 1, cst(12, 23, 1, 15));
  const std::string head = "{\"to\":\"ops@example.com\",\"id\":\"dev:server-";
  const std::string reading =
      "\"serverName\":\"Tulsa\",\"fmt\":{\"emailSubject\":\"Daily Sensor Summary - {date}\"},"
      "\"sensors\":[{\"client\":\"dev:860000000000001\",\"site\":\"Silas\",\"label\":\"Cox Wellhead\",\"sensorIndex\":1,"
      "\"levelInches\":31.7,\"sensorMa\":14.15,\"alarm\":false,\"alarmType\":\"clear\",\"readAt\":\"1:15 AM on Dec 23\"";
  CHECK_TEXT(emailAt(cst(12, 23, 4, 0, 5)),
             head + "1798020005-1\",\"subject\":\"Daily Sensor Summary - 2026-12-23\"," + reading + "}],\"_sv\":1}");
  CHECK_TEXT(emailAt(cst(12, 24, 4, 0, 3)),
             head + "1798106403-1\",\"subject\":\"Daily Sensor Summary - 2026-12-24 - NO NEW READING: Silas\"," + reading +
                 ",\"oldFor\":\"26 h 45 min\"}],\"_sv\":1}");
  // It goes on until a reading comes
  CHECK_TEXT(said(emailAt(cst(12, 25, 4, 0, 5)), 0, "oldFor"), "2 days");
  CHECK_TEXT(said(emailAt(cst(12, 30, 4, 0, 5)), 0, "oldFor"), "7 days");
  gSensorRecords[0].readingEpoch = gSensorRecords[0].lastUpdateEpoch = cst(12, 31, 1, 45);
  const std::string back = emailAt(cst(12, 31, 4, 0, 5));
  CHECK_TEXT(said(back, 0, "readAt"), "1:45 AM on Dec 31");
  CHECK_TEXT(said(back, 0, "oldFor"), "-");
  CHECK_TEXT(subjectOf(back), "Daily Sensor Summary - 2026-12-31");
}

// A float switch has a state and no level: the script prints it as ON or OFF by its type, which no
// other sensor names. When it was read is said of it as of any other.
static void testAFloatSwitchInTheEmail() {
  freshServer();
  SensorRecord &rec = sensor("Silas", 1, cst(12, 23, 1, 15));
  strlcpy(rec.sensorType, "digital", sizeof(rec.sensorType));
  rec.currentValue = 1.0f;
  strlcpy(sensor("Silas", 2, cst(12, 24, 1, 15)).sensorType, "currentLoop", sizeof(rec.sensorType));
  const std::string email = emailAt(cst(12, 24, 4, 0));
  CHECK_TEXT(said(email, 0, "sensorType"), "digital");
  CHECK_TEXT(said(email, 0, "readAt"), "1:15 AM on Dec 23");
  CHECK_TEXT(said(email, 0, "oldFor"), "26 h 45 min");
  CHECK_TEXT(said(email, 1, "sensorType"), "-");
}

// What the script and the template of a route name a sensor by: its site and label, and its Display
// Number if it has one. The internal number goes with it for the scripts of v2.5.0 and before.
static void testWhatNamesASensorInTheEmail() {
  freshServer();
  const double at = cst(12, 24, 4, 0);
  sensor("Silas", 5, at - HOUR);
  sensor("Silas", 6, at - HOUR).userNumber = 7;
  // A client cuts a long name at a byte, also in the middle of a character
  SensorRecord &cut = sensor("Pozo Peque\xC3\xB1o", 7, at - HOUR);
  strlcpy(cut.label, "Tanque Peque\xC3", sizeof(cut.label));
  const std::string email = emailAt(at);
  CHECK_TEXT(said(email, 0, "site") + "|" + said(email, 0, "label"), "Silas|Cox Wellhead");
  CHECK_TEXT(said(email, 0, "userNumber") + "|" + said(email, 0, "sensorIndex"), "-|5");
  CHECK_TEXT(said(email, 1, "userNumber") + "|" + said(email, 1, "sensorIndex"), "7|6");
  CHECK_TEXT(said(email, 2, "site") + "|" + said(email, 2, "label"), "Pozo Peque\xC3\xB1o|Tanque Peque");
}

// The script prints a current behind each value that comes with one, so only a sensor that has a
// current sends it: 0 then says that there was no valid reading.
static void testWhichSensorsHaveACurrent() {
  freshServer();
  const double at = cst(12, 24, 4, 0);
  struct Case {
    const char *type;
    float sensorMa;
    const char *said;
  };
  const Case cases[] = {{"currentLoop", 14.15f, "14.15"}, {"currentLoop", 0.0f, "0"}, {"analog", 0.0f, "-"},
                        {"digital", 0.0f, "-"},           {"pulse", 0.0f, "-"},       {"analog", 14.15f, "-"},
                        {"", 14.15f, "14.15"},            {"", 0.0f, "-"}};  // no note named its type
  uint8_t index = 1;
  for (const Case &c : cases) {
    SensorRecord &rec = sensor("Silas", index++, at - HOUR);
    strlcpy(rec.sensorType, c.type, sizeof(rec.sensorType));
    rec.sensorMa = c.sensorMa;
  }
  const std::string email = emailAt(at);
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) CHECK_TEXT(said(email, i, "sensorMa"), cases[i].said);
}

// A sensor that the server knows from a list of alarms alone has given no reading: the email says so
// in place of a level (null, not a 0), and has no time for it. After a day the subject names its site.
static void testNoReadingYet() {
  freshServer();
  SensorRecord &rec = sensor("Silas", 1, 0.0, cst(12, 23, 5, 0));
  rec.currentValue = NAN;
  rec.sensorMa = 0.0f;
  rec.alarmActive = true;
  strlcpy(rec.alarmType, "high", sizeof(rec.alarmType));
  std::string email = emailAt(cst(12, 24, 4, 0));
  CHECK(email.find("\"levelInches\":null") != std::string::npos);
  CHECK_TEXT(said(email, 0, "readAt"), "-");
  CHECK_TEXT(said(email, 0, "oldFor"), "-");
  CHECK_TEXT(subjectOf(email), "Daily Sensor Summary");
  email = emailAt(cst(12, 25, 4, 0));
  CHECK(email.find("\"levelInches\":null") != std::string::npos);
  CHECK_TEXT(said(email, 0, "readAt"), "-");
  CHECK_TEXT(subjectOf(email), "Daily Sensor Summary - NO NEW READING: Silas");
  rec.currentValue = 0.0f;  // a 0 is a reading
  rec.readingEpoch = rec.lastUpdateEpoch = cst(12, 26, 1, 15);
  email = emailAt(cst(12, 26, 4, 0));
  CHECK_TEXT(said(email, 0, "levelInches"), "0");
  CHECK_TEXT(said(email, 0, "readAt"), "1:15 AM on Dec 26");
}

static void testWhenAReadingIsOld() {
  const double at = cst(12, 24, 4, 0);
  struct Case {
    double readAt, heardAt;
    const char *when, *oldFor;
  };
  const Case cases[] = {
      {at, at, "4:00 AM on Dec 24", "-"},
      {at - DAY + 1, at - DAY + 1, "4:00 AM on Dec 23", "-"},  // after the email of the day before
      {at - DAY, at - DAY, "4:00 AM on Dec 23", "24 h 0 min"},
      {at - 47 * HOUR - 59 * MINUTE, at - 47 * HOUR, "4:01 AM on Dec 22", "47 h 59 min"},
      {at - 48 * HOUR, at - 48 * HOUR, "4:00 AM on Dec 22", "2 days"},
      // A sensor that fails on a client that goes on: its notes come, and bring no new reading
      {at - 30 * HOUR, at - 5 * MINUTE, "10:00 PM on Dec 22", "30 h 0 min"},
      // No note said when the value was read: it is no newer than the last note
      {0.0, at - 5 * MINUTE, "an unknown time", "-"},
      {0.0, at - DAY + 1, "an unknown time", "-"},
      {0.0, at - DAY, "an unknown time", "24 h 0 min"},
      {0.0, at - 30 * DAY, "an unknown time", "30 days"},
      {0.0, 0.0, "an unknown time", "-"},
      // A client's clock that is a little ahead of the server's
      {at + 10 * MINUTE, at, "4:10 AM on Dec 24", "-"},
  };
  for (const Case &c : cases) {
    freshServer();
    sensor("Silas", 1, c.readAt, c.heardAt);
    const std::string email = emailAt(at);
    CHECK_TEXT(said(email, 0, "readAt"), c.when);
    CHECK_TEXT(said(email, 0, "oldFor"), c.oldFor);
    CHECK_TEXT(said(email, 0, "levelInches"), "31.7");
    CHECK_TEXT(subjectOf(email), strcmp(c.oldFor, "-") == 0 ? "Daily Sensor Summary"
                                                            : "Daily Sensor Summary - NO NEW READING: Silas");
  }
}

// The times and the subject's date go by the server's time zone, and say UTC until one is set
static void testTheServersClock() {
  freshServer();
  format = "{\"emailSubject\":\"{date}\"}";
  sensor("Silas", 1, utc(12, 24, 23, 30));
  const double evening = utc(12, 25, 1, 0);
  CHECK_TEXT(subjectOf(emailAt(evening)), "2026-12-24");  // 7 PM in Tulsa
  CHECK_TEXT(said(emailAt(evening), 0, "readAt"), "5:30 PM on Dec 24");
  gConfig.dailyDstMode = localclock::AHEAD_ALL_YEAR;
  CHECK_TEXT(said(emailAt(evening), 0, "readAt"), "6:30 PM on Dec 24");
  gConfig.dailyDstMode = localclock::US_DATES;
  CHECK_TEXT(said(emailAt(evening), 0, "readAt"), "5:30 PM on Dec 24");
  gConfig.dailyDstMode = localclock::STANDARD_ALL_YEAR;
  gConfig.dailyTzOffsetMinutes = 0;
  CHECK_TEXT(subjectOf(emailAt(evening)), "2026-12-25");
  CHECK_TEXT(said(emailAt(evening), 0, "readAt"), "11:30 PM UTC on Dec 24");
  gConfig.dailyTzOffsetMinutes = 330;
  CHECK_TEXT(subjectOf(emailAt(evening)), "2026-12-25");
  CHECK_TEXT(said(emailAt(evening), 0, "readAt"), "5:00 AM on Dec 25");
}

// In the email of the morning after the clock changed, each reading's time is by the clock as it was
// when that was read
static void testTheMorningAfterTheChange() {
  freshServer();
  format = "{\"emailSubject\":\"{date}\"}";
  gConfig.dailyDstMode = localclock::US_DATES;
  // 2026-03-08, 2:00 AM in Tulsa, which is then 3:00 AM: 08:00 UTC
  sensor("North", 1, utc(3, 8, 7, 45));
  sensor("Silas", 1, utc(3, 8, 8, 15));
  const std::string spring = emailAt(utc(3, 8, 9, 0));
  CHECK_TEXT(said(spring, 0, "readAt"), "1:45 AM on Mar 8");
  CHECK_TEXT(said(spring, 1, "readAt"), "3:15 AM on Mar 8");
  CHECK_TEXT(subjectOf(emailAt(utc(3, 9, 5, 30))), "2026-03-09");  // half past midnight, no more 11:30 PM
  // 2026-11-01, 2:00 AM, which is then 1:00 AM: 07:00 UTC. The hour from 1:00 on comes twice.
  gSensorRecords[0].readingEpoch = gSensorRecords[0].lastUpdateEpoch = utc(11, 1, 6, 15);
  gSensorRecords[1].readingEpoch = gSensorRecords[1].lastUpdateEpoch = utc(11, 1, 7, 15);
  const std::string fall = emailAt(utc(11, 1, 10, 0));
  CHECK_TEXT(said(fall, 0, "readAt"), "1:15 AM on Nov 1");
  CHECK_TEXT(said(fall, 1, "readAt"), "1:15 AM on Nov 1");
  gSensorRecords[0].readingEpoch = gSensorRecords[0].lastUpdateEpoch = utc(10, 31, 10, 15);
  CHECK_TEXT(said(emailAt(utc(11, 1, 10, 0)), 0, "readAt"), "5:15 AM on Oct 31");
  // 11:30 PM, no more half past midnight
  CHECK_TEXT(subjectOf(emailAt(utc(11, 2, 5, 30))), "2026-11-01 - NO NEW READING: North");

  // So does the reminder of an alarm that goes on
  SensorRecord &rec = gSensorRecords[0];
  rec.alarmActive = true;
  strlcpy(rec.alarmType, "high", sizeof(rec.alarmType));
  rec.lastSmsAlertEpoch = utc(11, 1, 6, 0);
  now = utc(11, 1, 12, 0);
  checkAlarmReminders();
  CHECK_TEXT(alerts.empty() ? std::string() : alerts[0],
             "sms dev:860000000000001_1: REMINDER: North Cox Wellhead still in high alarm (31.7 psi, read at 5:15 AM on Oct 31)");
}

static void testTheSubjectsSites() {
  const double at = cst(12, 24, 4, 0);
  const double old = at - 27 * HOUR, current = at - 2 * HOUR;
  const std::string usual = "Daily Sensor Summary";

  // Each site with an old reading once, in the order of the email
  freshServer();
  sensor("North", 1, current);
  CHECK_TEXT(subjectOf(emailAt(at)), usual);
  sensor("Silas", 1, current);
  sensor("Silas", 2, old);
  sensor("Silas", 3, old);
  sensor("West", 1, old);
  sensor("Silas", 1, old);  // another client's
  sensor("East", 1, 0.0, old);
  CHECK_TEXT(subjectOf(emailAt(at)), usual + " - NO NEW READING: Silas, West, East");
  // A site that was cut within a character is named without the part that is left of it, as in the list
  freshServer();
  sensor("Norrk\xc3\xb6ping", 1, old);
  sensor("Hall\xc3", 1, old);
  sensor("Dock 5 \xe2\x82", 1, old);
  sensor("Y\xc3\xa4", 1, old);
  CHECK_TEXT(subjectOf(emailAt(at)), usual + " - NO NEW READING: Norrk\xc3\xb6ping, Hall, Dock 5 , Y\xc3\xa4");
  // A client that has sent no site name is named by its id
  freshServer();
  sensor("", 1, old);
  sensor("", 2, old);
  CHECK_TEXT(subjectOf(emailAt(at)), usual + " - NO NEW READING: dev:860000000000001");

  // As many sites as there is room for, and how many more there are
  const char *const names[] = {"Fourteen chars", "Another of 14.", "A third one...", "And the fourth", "Five", "Six"};
  const char *const expected[] = {
      " - NO NEW READING: Fourteen chars",
      " - NO NEW READING: Fourteen chars, Another of 14.",
      " - NO NEW READING: Fourteen chars, Another of 14., A third one...",
      " - NO NEW READING: Fourteen chars, Another of 14., A third one..., And the fourth",
      " - NO NEW READING: Fourteen chars, Another of 14., A third one..., And the fourth +1 more",
      " - NO NEW READING: Fourteen chars, Another of 14., A third one..., And the fourth +2 more",
  };
  freshServer();
  for (size_t i = 0; i < 6; ++i) {
    sensor(names[i], 1, old);
    CHECK_TEXT(subjectOf(emailAt(at)), usual + expected[i]);
  }
  sensor("Six", 2, old);  // of a site that is counted, not named: not one more
  CHECK_TEXT(subjectOf(emailAt(at)), usual + expected[5]);
  sensor("Go", 1, old);  // a shorter name, for which there is room behind two that had none
  CHECK_TEXT(subjectOf(emailAt(at)), usual + expected[3] + ", Go +2 more");

  // At every length of the first two names the text ends where it should
  for (size_t first = 1; first < sizeof(SensorRecord::site); ++first) {
    for (size_t second = 1; second < sizeof(SensorRecord::site); ++second) {
      freshServer();
      const std::string a(first, 'a'), b(second, 'b');
      sensor(a.c_str(), 1, old);
      sensor(b.c_str(), 1, old);
      for (int i = 0; i < 62; ++i) sensor(("Site " + std::to_string(i)).c_str(), 1, old);
      const std::string subject = subjectOf(emailAt(at));
      const std::string mark = subject.substr(usual.size());
      CHECK(mark.rfind(" - NO NEW READING: " + a + ", " + b, 0) == 0 || mark == " - NO NEW READING: " + a + " +63 more");
      CHECK(mark.size() < OLD_READINGS_MARK_SIZE);
      // Named and counted, they are all of the 64
      const size_t rest = mark.rfind(" +");
      size_t named = 1;
      for (size_t comma = mark.find(", "); comma != std::string::npos; comma = mark.find(", ", comma + 1)) ++named;
      CHECK(rest != std::string::npos && named + (size_t)atoi(mark.c_str() + rest + 2) == 64);
      CHECK(rest != std::string::npos && mark.substr(mark.size() - 5) == " more");
    }
  }
  // The longest id has room too
  freshServer();
  const std::string id(sizeof(SensorRecord::clientUid) - 1, 'x');
  for (int i = 0; i < 64; ++i) {
    strlcpy(sensor(i == 0 ? "" : ("Site " + std::to_string(i)).c_str(), 1, old).clientUid, id.c_str(),
            sizeof(SensorRecord::clientUid));
  }
  CHECK_TEXT(subjectOf(emailAt(at)).substr(0, usual.size() + 19 + id.size()), usual + " - NO NEW READING: " + id);

  // A subject of one's own is cut at 95 characters, as before, and leaves the sites their room
  freshServer();
  const std::string mine(120, 's');
  format = "{\"emailSubject\":\"" + mine + "\"}";
  sensor("Silas", 1, old);
  CHECK_TEXT(subjectOf(emailAt(at)), mine.substr(0, 95) + " - NO NEW READING: Silas");
  format = "{\"emailSubject\":\"" + mine.substr(0, 90) + "{date}\"}";
  CHECK_TEXT(subjectOf(emailAt(at)), mine.substr(0, 90) + "2026- - NO NEW READING: Silas");
}

// An email with everything that the server can put into it but the times and the subject's sites:
// how long its body was before the email had those. (sendDailyEmail(), and Notehub's `_sv`, which the
// limit does not count.)
static size_t lengthWithoutTimes(bool id, bool panels) {
  PlainDocument doc;
  doc["to"] = gConfig.dailyEmail;
  if (id) doc["id"] = "dev:server-" + std::to_string((unsigned long)now) + "-1";
  doc["subject"] = "Daily Sensor Summary";
  for (uint8_t i = 0; i < gSensorRecordCount; ++i) {
    const SensorRecord &rec = gSensorRecords[i];
    JsonObject obj = doc["sensors"][i].to<JsonObject>();
    obj["client"] = rec.clientUid;
    obj["site"] = rec.site;
    obj["label"] = rec.label;
    obj["sensorIndex"] = rec.sensorIndex;
    if (rec.userNumber > 0) obj["userNumber"] = rec.userNumber;
    obj["levelInches"] = roundTo(rec.currentValue, 1);
    obj["sensorMa"] = roundTo(rec.sensorMa, 2);
    obj["alarm"] = rec.alarmActive;
    obj["alarmType"] = rec.alarmType;
  }
  if (panels) {
    doc["panels"][0]["site"] = "Silas";
    doc["panels"][0]["text"] = panelText;
  }
  return measureJson(doc);
}

// 64 sensors with long names, the last `oldOnes` of them old. Their labels and alarm types add `pad`
// characters, and the line under "Solar panels:" has `panel`. With 64 old ones the subject says as much
// of their sites as it ever can: three that take all the room there is for names, and "+61 more". These
// names are made of quotes, each of which takes two characters in the JSON.
static const size_t kLongestMark = 94;
static void fillServer(double at, int oldOnes, size_t panel, size_t pad) {
  freshServer();
  panelText.assign(panel, 'p');
  for (int i = 0; i < 64; ++i) {
    std::string site(sizeof(SensorRecord::site) - 1, oldOnes == 64 ? '"' : 's');
    if (oldOnes == 64 && i > 0) site = i == 1 ? site.substr(2) : i == 2 ? site.substr(29) : std::to_string(100 + i) + site.substr(3);
    SensorRecord &rec = sensor(site.c_str(), (uint8_t)(200 + i % 40), i >= 64 - oldOnes ? at - 27 * HOUR : at - 2 * HOUR);
    strlcpy(rec.clientUid, std::string(sizeof(rec.clientUid) - 1, 'c').c_str(), sizeof(rec.clientUid));
    rec.userNumber = 100;
    const size_t label = std::min(pad, sizeof(rec.label) - 1);
    strlcpy(rec.label, std::string(label, 'l').c_str(), sizeof(rec.label));
    pad -= label;
    const size_t type = std::min(pad, sizeof(rec.alarmType) - 1 - strlen("clear"));
    strlcpy(rec.alarmType, ("clear" + std::string(type, 't')).c_str(), sizeof(rec.alarmType));
    pad -= type;
  }
}

// With their times, 64 such sensors take more than the buffer has. Whatever fits without the times,
// in the 16,383 characters that an email had before it told them, still goes out, also where the
// subject names old sites now; and what goes first is what says least.
static void testAnEmailThatIsTooLarge() {
  const double at = cst(12, 24, 4, 0);
  const size_t kBefore = 16383;  // the longest body that went out
  const std::string times = ",\"readAt\":\"1:00 AM on Dec 23\",\"oldFor\":\"27 h 0 min\"";
  size_t whole = 0, withoutNew = 0, withoutId = 0, withoutPanels = 0, withoutAny = 0, none = 0;
  for (const int oldOnes : {0, 1, 5, 64}) {
    for (const size_t panel : {(size_t)0, (size_t)90, (size_t)900}) {
      // The email's length without any time, with all that may go, and without what goes first
      fillServer(at, oldOnes, panel, 0);
      now = at;
      const size_t levels = lengthWithoutTimes(false, false);
      const size_t withPanels = lengthWithoutTimes(false, panel > 0), withId = lengthWithoutTimes(true, panel > 0);
      for (size_t pad = 0; pad <= 64 * 41; ++pad) {
        // Every 40th size, and each one within three characters of the longest that went out before
        const size_t before = levels + pad;
        bool looked = pad % 40 == 0;
        for (const size_t length : {before, withPanels + pad, withId + pad}) {
          looked = looked || (length + 3 >= kBefore && length <= kBefore + 3);
        }
        if (!looked) continue;
        fillServer(at, oldOnes, panel, pad);
        now = at;
        CHECK(lengthWithoutTimes(false, false) == before);
        const std::string email = emailAt(at);
        if (email.empty()) {
          ++none;
          CHECK(before > kBefore);
          CHECK(Serial.printed.find("Daily email payload too large") != std::string::npos);
          continue;
        }
        CHECK(email.size() - strlen(",\"_sv\":1") < MAX_EMAIL_BUFFER);
        PlainDocument doc;
        CHECK(!deserializeJson(doc, email));
        CHECK(doc["sensors"].size() == 64);
        const bool id = !doc["id"].isNull(), panels = panel == 0 || !doc["panels"].isNull();
        int newTimes = 0, oldTimes = 0;
        for (JsonObjectConst entry : doc["sensors"].as<JsonArrayConst>()) {
          CHECK(entry["levelInches"].is<float>());
          if (entry["oldFor"].isNull()) {
            newTimes += entry["readAt"].isNull() ? 0 : 1;
          } else {
            CHECK_TEXT(entry["readAt"] | "-", "1:00 AM on Dec 23");
            CHECK_TEXT(entry["oldFor"] | "-", "27 h 0 min");
            ++oldTimes;
          }
        }
        // All of them, or none
        CHECK(newTimes == 0 || newTimes == 64 - oldOnes);
        CHECK(oldTimes == 0 || oldTimes == oldOnes);
        const bool allNew = newTimes == 64 - oldOnes, allOld = oldTimes == oldOnes;
        // The new readings' times go first, then the id, then the panels' lines (without which the id
        // can be back), and the old readings' times last
        if (newTimes > 0) CHECK(id && panels && allOld);
        if (!allOld) CHECK(newTimes == 0 && !id && (panel == 0 || !panels));
        // The subject says it whatever else goes
        const std::string mark = subjectOf(email).substr(strlen("Daily Sensor Summary"));
        CHECK(oldOnes == 0 ? mark.empty() : mark.rfind(oldOnes == 64 ? " - NO NEW READING: \"\"\"" : " - NO NEW READING: sss", 0) == 0);
        CHECK(oldOnes != 64 || mark.size() == kLongestMark);
        // Nothing is said to be left out that was not there
        CHECK(Serial.printed.find("when the readings of the last day were taken") == std::string::npos || (newTimes == 0 && oldOnes < 64));
        CHECK(Serial.printed.find("when the old readings were taken") == std::string::npos || (oldTimes == 0 && oldOnes > 0));
        // Where there is room for the times, nothing goes
        if (withId + pad + 64 * times.size() <= kBefore) CHECK(allNew && allOld);
        ++(!allOld ? withoutAny : !panels ? withoutPanels : !id ? withoutId : !allNew ? withoutNew : whole);
      }
    }
  }
  // Each of the ways was taken
  CHECK(whole > 0 && withoutNew > 0 && withoutId > 0 && withoutPanels > 0 && withoutAny > 0 && none > 0);
}

// Out of memory: no email, or one that calls no old reading a new one
static void testMemoryRunsOut() {
  const double at = cst(12, 24, 4, 0);
  size_t sent = 0, unsent = 0;
  for (unsigned long refused = 1; refused < 400 && sent < 3; ++refused) {
    freshServer();
    panelText = "no steady sun on the solar panel for 74 h (as of 10:33 AM on Dec 23)";
    sensor("Silas", 1, at - 27 * HOUR);
    sensor("North", 1, at - 2 * HOUR);
    memoryAsked = 0;
    memoryRefusedFrom = refused;
    const std::string email = emailAt(at);
    memoryRefusedFrom = 0;
    if (email.empty()) {
      ++unsent;
      continue;
    }
    if (memoryAsked < refused) ++sent;  // nothing was refused any more
    CHECK_TEXT(said(email, 0, "readAt"), "1:00 AM on Dec 23");
    CHECK_TEXT(said(email, 0, "oldFor"), "27 h 0 min");
    CHECK_TEXT(said(email, 1, "readAt"), "2:00 AM on Dec 24");
    CHECK_TEXT(said(email, 1, "oldFor"), "-");
    CHECK_TEXT(subjectOf(email), "Daily Sensor Summary - NO NEW READING: Silas");
  }
  CHECK(sent == 3 && unsent > 3);
}

static void testTheRemindersReading() {
  freshServer();
  SensorRecord &rec = sensor("Silas", 1, cst(12, 23, 1, 15));
  rec.currentValue = 43.8f;
  rec.alarmActive = true;
  strlcpy(rec.alarmType, "high", sizeof(rec.alarmType));
  rec.lastSmsAlertEpoch = cst(12, 23, 1, 16);
  now = cst(12, 23, 7, 15);
  checkAlarmReminders();
  CHECK(alerts.empty());
  now = cst(12, 23, 7, 16);
  checkAlarmReminders();
  const std::string words = "REMINDER: Silas Cox Wellhead still in high alarm (43.8 psi, read at 1:15 AM on Dec 23)";
  CHECK(alerts.size() == 2);
  if (alerts.size() == 2) {
    CHECK_TEXT(alerts[0], "sms dev:860000000000001_1: " + words);
    CHECK_TEXT(alerts[1], "TankAlarm Reminder dev:860000000000001_1: " + words);
  }
  CHECK(rec.lastSmsAlertEpoch == now && gSensorRegistryDirty);

  // A float switch has a state, and neither a value nor a unit
  alerts.clear();
  strlcpy(rec.sensorType, "digital", sizeof(rec.sensorType));
  strlcpy(rec.alarmType, "triggered", sizeof(rec.alarmType));
  rec.currentValue = 1.0f;
  now += 6 * HOUR;
  checkAlarmReminders();
  CHECK_TEXT(alerts.empty() ? std::string() : alerts[0],
             "sms dev:860000000000001_1: REMINDER: Silas Cox Wellhead still in triggered alarm (ON, read at 1:15 AM on Dec 23)");
  strlcpy(rec.sensorType, "", sizeof(rec.sensorType));
  strlcpy(rec.alarmType, "high", sizeof(rec.alarmType));
  rec.currentValue = 43.8f;

  // No note said when it was read
  alerts.clear();
  rec.readingEpoch = 0.0;
  now += 6 * HOUR;
  checkAlarmReminders();
  CHECK(!alerts.empty() && alerts[0].find("(43.8 psi, read at an unknown time)") != std::string::npos);

  // Nor has one come yet, of a float switch either
  for (int i = 0; i < 2; ++i) {
    alerts.clear();
    strlcpy(rec.sensorType, i == 0 ? "" : "digital", sizeof(rec.sensorType));
    rec.currentValue = NAN;
    now += 6 * HOUR;
    checkAlarmReminders();
    CHECK_TEXT(alerts.empty() ? std::string() : alerts[0],
               "sms dev:860000000000001_1: REMINDER: Silas Cox Wellhead still in high alarm (no reading yet)");
  }
  strlcpy(rec.sensorType, "", sizeof(rec.sensorType));

  // The longest one is whole, in one text message
  alerts.clear();
  gConfig.dailyTzOffsetMinutes = 0;
  strlcpy(rec.site, std::string(sizeof(rec.site) - 1, 's').c_str(), sizeof(rec.site));
  strlcpy(rec.label, std::string(sizeof(rec.label) - 1, 'l').c_str(), sizeof(rec.label));
  strlcpy(rec.alarmType, "not_triggered", sizeof(rec.alarmType));
  strlcpy(rec.measurementUnit, std::string(sizeof(rec.measurementUnit) - 1, 'u').c_str(), sizeof(rec.measurementUnit));
  rec.sensorIndex = rec.userNumber = 255;
  rec.currentValue = -9999999.0f;
  rec.readingEpoch = utc(12, 23, 12, 15);
  now += 6 * HOUR;
  checkAlarmReminders();
  CHECK(!alerts.empty());
  if (!alerts.empty()) {
    const std::string text = alerts[0].substr(alerts[0].find("REMINDER"));
    CHECK_TEXT(text, "REMINDER: " + std::string(23, 's') + " " + std::string(23, 'l') + " #255 still in not_triggered alarm "
                     "(-9999999.0 uuuuuuu, read at 12:15 PM UTC on Dec 23)");
    CHECK(text.size() < 160);
  }
}

int main() {
  testTheSameReadingInTwoEmails();
  testAFloatSwitchInTheEmail();
  testWhatNamesASensorInTheEmail();
  testWhichSensorsHaveACurrent();
  testNoReadingYet();
  testWhenAReadingIsOld();
  testTheServersClock();
  testTheMorningAfterTheChange();
  testTheSubjectsSites();
  testAnEmailThatIsTooLarge();
  testMemoryRunsOut();
  testTheRemindersReading();
  printf("daily_email: %d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
