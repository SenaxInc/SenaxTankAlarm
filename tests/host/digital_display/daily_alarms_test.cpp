// What a daily report's list of latched alarms does to the server's sensor registry, over days,
// restarts and a full registry.
//
// A daily report comes in parts. Part 0 lists the alarms that are latched on the client ("alarms"),
// also those of sensors that its "sensors" leave out: one with "daily" off, one that goes in a
// later part. The server makes a record for an alarm that it does not know of.
// - Such a record has no reading yet. Where the part brings none for the sensor, the record holds
//   the report's time until the reading comes, and the reading's own time then takes its place,
//   although it is the older one. That has to hold also when the server restarts in between.
// - It has no value either, which is not a 0, and goes by the name and the type that the client's
//   stored configuration has for the sensor.
// - A sensor that is not in the report's "sensors" can send nothing for days while its alarm
//   stands. Its record is not a stale one: the report says every day that the alarm is there. The
//   prune of orphaned sensors, the registry's eviction and the text that a client is silent go by
//   that as well. A report that comes a second time says nothing new, and one of days ago nothing
//   of today's alarms.
//
// Then, of the same handlers: which 4-20 mA currents of a report are readings, which of its times can
// be a reading's, and what a note says of its sensor's type, whether telemetry, an alarm note or one
// that ends a "sensor-stuck" alarm.
//
// The code under test is the sketch's own: lift_daily.py copies the parts of the handlers, and
// ../tools/lift_from_sketch.py the registry's functions, the hourly sweep and the prune.

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <string>

#include <ArduinoJson.h>

#include "Arduino.h"  // the day_change suite's stand-in: F() and a Serial that keeps what is printed

#include "TankAlarm_DigitalDisplay.h"
#include "TankAlarm_FlashSave.h"  // the gates that a save of the registry goes by
#include "TankAlarm_SensorName.h"  // a note's sensor number and Display Number
#include "TankAlarm_PanelDay.h"  // panelday::noteTime(), for noteWrittenAt()
#include "WarmTierStore.h"  // warmAcquisitionEpoch() and the rules for a voltage's day

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;
#define CHECK(cond)                                        \
  do {                                                     \
    ++gChecks;                                             \
    if (!(cond)) {                                         \
      ++gFailures;                                         \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                      \
  } while (0)

// ---------------------------------------------------------------------------------------------
// What the lifted code uses and this test stands in for
// ---------------------------------------------------------------------------------------------

#define FILESYSTEM_AVAILABLE
#define ARDUINO_OPTA

// strlcpy() is not in every PC's C library.
static size_t hostStrlcpy(char *to, const char *from, size_t size) {
  const size_t length = strlen(from);
  if (size > 0) {
    const size_t n = length < size - 1 ? length : size - 1;
    memcpy(to, from, n);
    to[n] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

static double gNow = 0.0;  // the server's clock
static double currentEpoch() { return gNow; }

// The registry's file: what the last save wrote
static std::string gFile;
static const char *const mbedFS = "";
enum { STORE_REGISTRY = 0, STORE_COUNT };
enum TankAlarmStored { TANKALARM_STORED_NONE, TANKALARM_STORED_READ };
static TankAlarmStored gStored[STORE_COUNT] = {TANKALARM_STORED_READ};
static bool storeFits(uint8_t, size_t) { return true; }
static bool storeMaySave(uint8_t) { return true; }
static void flashNoteRamImageSaved(const char *path);  // the sketch's: what is saved needs no save
static bool posix_write_file(const char *path, const char *data, size_t len) {
  CHECK(strcmp(path, "/fs/sensor_registry.json") == 0);
  gFile.assign(data, len);
  flashNoteRamImageSaved(path);
  return true;
}
static uint32_t clientMetadataKeyHash() { return 0; }

// Of a client's own record the sweep reads and writes these alone
struct ClientMetadata {
  char clientUid[48];
  bool staleAlertSent;
  bool staleTextLogged;
  uint8_t staleTextTries;
  bool staleDeletionPending;
};

static void addServerSerialLog(const char *, const char *, const char *) {}
static void logTransmission(const char *, const char *, const char *, const char *, const char *) {}
static void serialPrintUntrusted(const char *) {}
static void clearAlarmEvent(const char *, uint8_t) {}
// The client's stored configuration: its text, or none, and what the client has said of it
struct ClientConfigSnapshot {
  std::string payload;
  bool pendingDispatch;
  uint8_t dispatchAttempts;
  char lastAckStatus[16];
};
static ClientConfigSnapshot gConfiguration;
static ClientConfigSnapshot *findClientConfigSnapshot(const char *) {
  return gConfiguration.payload.empty() ? nullptr : &gConfiguration;
}
// The level that a note brings: its own, or ten times its current
static float resolveLevel(const char *, uint8_t, const char *, JsonObjectConst src) {
  return src["ma"].isNull() ? (src["lvl"] | 0.0f) : src["ma"].as<float>() * 10.0f;
}
// What the report files in the history
static int gFiled = 0;
static float gFiledLevel = 0.0f;
static double gFiledAt = 0.0;
static void recordTelemetrySnapshot(const char *, const char *, uint8_t, float, float level, float, double at) {
  ++gFiled;
  gFiledLevel = level;
  gFiledAt = at;
}
static int gOrphanSearches = 0;  // how often the sweep went on to look for orphans
static void pruneOrphanedSensorRecords(const char *) { ++gOrphanSearches; }  // by the configuration: none
static uint8_t gTexts = 0;
static std::string gText;  // the last one
static uint8_t sendServerSmsAlert(const char *message, bool * = nullptr) {
  gText = message;
  return ++gTexts;
}
static void archiveClientToFtp(const char *) {}
static void removeClientData(const char *) {}
static void saveClientMetadataCache() {}
// The outdoor temperature's store (NwsTemperature.h, tests/host/nws_temp), which the sweep saves
// when it removed a client
static bool saveOutdoorTemperature() { return true; }
static bool flashMetadataSaveDue() { return false; }

#include <daily_alarms_blocks.inc>  // the #defines and the structs
static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created = nullptr);
#include <daily_alarms_lifted.inc>  // the registry's variables and functions, the sweep and the prune
#include <daily_alarms_parts.inc>   // takeAlarmList(), takeReadings(), takeTelemetryType(), endStuckAlarm(), takeNoteType(),
                                    // nameByUnload()

// ---------------------------------------------------------------------------------------------
// A client, its reports, and the server's start
// ---------------------------------------------------------------------------------------------

static const char CLIENT[] = "dev:860322068056545";
static const double HOUR = 3600.0;
static const double DAY = 86400.0;
static const double T0 = 1797379200.0;  // 2026-12-16 00:00:00 UTC

static void start() {  // an empty registry and one client
  gSensorRecordCount = 0;
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  initSensorHashTable();
  gSensorRegistryDirty = false;
  gClientMetadataCount = 1;
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  strlcpy(gClientMetadata[0].clientUid, CLIENT, sizeof(gClientMetadata[0].clientUid));
  gTexts = 0;
  gText.clear();
  gOrphanSearches = 0;
  gFile.clear();
  gConfiguration.payload.clear();
  gConfiguration.pendingDispatch = false;
  gConfiguration.dispatchAttempts = 0;
  strlcpy(gConfiguration.lastAckStatus, "applied", sizeof(gConfiguration.lastAckStatus));
  gFiled = 0;
  Serial.printed.clear();
}

// One part of a daily report, as handleDaily() takes it: first the alarms, then the readings
static void report(const char *json, double sentAt, bool isFirstPart = true) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  takeAlarmList(doc, sentAt, CLIENT, isFirstPart);
  takeReadings(doc, sentAt, CLIENT, false, 0.0f, 0.0);
}

// The server restarts: memory is what the file held (a save wrote it just before)
static void restart() {
  saveSensorRegistry();
  JsonDocument doc;
  CHECK(deserializeJson(doc, gFile) == DeserializationError::Ok);
  memset(gSensorRecords, 0xA5, sizeof(gSensorRecords));
  gSensorRegistryDirty = false;
  fillSensorRegistry(doc.as<JsonArray>());
}

static std::string sensorEntry(int k, double readAt, float level = 12.5f) {
  char text[160];
  snprintf(text, sizeof(text), "{\"k\":%d,\"n\":\"Sensor %d\",\"st\":\"analog\",\"ot\":\"gas\",\"mu\":\"psi\","
           "\"lvl\":%.1f,\"t\":%.0f}", k, k, (double)level, readAt);
  return text;
}

static SensorRecord *sensor(uint8_t k) { return findSensorByHash(CLIENT, k); }

// ---------------------------------------------------------------------------------------------

// A restart between part 0, which lists the alarm and has no reading for its sensor, and the part
// with the reading: the reading's own time takes the report's place as it does without a restart.
static void testRestartBetweenParts() {
  const double reportTime = T0 + 10 * HOUR;
  const double readAt = reportTime - 3 * HOUR;
  const std::string readings = "{\"_sv\":2,\"p\":1,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(2, readAt) + "]}";
  for (int restarts = 0; restarts <= 2; ++restarts) {
    start();
    gNow = reportTime + 40.0;
    report("{\"_sv\":2,\"p\":0,\"m\":true,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", reportTime);
    CHECK(gSensorRecordCount == 1 && sensor(2) != nullptr);
    if (sensor(2) == nullptr) continue;
    CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, "high") == 0);
    CHECK(sensor(2)->lastUpdateEpoch == reportTime);
    for (int i = 0; i < restarts; ++i) restart();
    CHECK(gSensorRecordCount == 1 && sensor(2) != nullptr);
    if (sensor(2) == nullptr) continue;
    CHECK(sensor(2)->alarmActive && sensor(2)->lastUpdateEpoch == reportTime);
    CHECK(isnan(sensor(2)->currentValue) && sensor(2)->readingEpoch == 0.0);  // no reading, after a restart either
    gNow = reportTime + 5 * 60.0;
    report(readings.c_str(), reportTime + 60.0, false);
    // Nothing of the client says that it was read after readAt: an update asked for after that
    // still waits (the pages compare the request's time with this one).
    CHECK(sensor(2)->lastUpdateEpoch == readAt);
    CHECK(sensor(2)->currentValue == 12.5f && sensor(2)->alarmActive);
    // From here on the record is one like any other: no older time takes its place again, after a
    // restart either.
    if (restarts > 0) restart();
    const std::string older = "{\"_sv\":2,\"p\":1,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(2, readAt - HOUR) + "]}";
    report(older.c_str(), reportTime + 120.0, false);
    CHECK(sensor(2)->lastUpdateEpoch == readAt);
  }
}

// The file holds a sensor twice (an older build's save could write that): the record with the later
// time counts, and what it says of that time with it.
static void testDuplicateInFile() {
  const double reportTime = T0 + 10 * HOUR;
  const double listedAt = reportTime + 2.0;
  for (int pendingFirst = 0; pendingFirst < 2; ++pendingFirst) {
    start();
    char pending[200], older[200];
    snprintf(pending, sizeof(pending), "{\"c\":\"%s\",\"k\":2,\"s\":\"Silas\",\"n\":\"\",\"l\":null,\"a\":true,\"at\":\"high\","
             "\"u\":%.0f,\"up\":true,\"as\":%.0f}", CLIENT, reportTime, listedAt);
    snprintf(older, sizeof(older), "{\"c\":\"%s\",\"k\":2,\"s\":\"Silas\",\"n\":\"\",\"l\":3,\"a\":false,\"u\":%.0f}", CLIENT,
             reportTime - DAY);
    const std::string file = std::string("[") + (pendingFirst ? pending : older) + "," +
                             (pendingFirst ? older : pending) + "]";
    JsonDocument doc;
    CHECK(deserializeJson(doc, file) == DeserializationError::Ok);
    fillSensorRegistry(doc.as<JsonArray>());
    CHECK(gSensorRecordCount == 1 && sensor(2) != nullptr);
    if (sensor(2) == nullptr) continue;
    CHECK(sensor(2)->lastUpdateEpoch == reportTime);
    CHECK(sensor(2)->alarmSeenEpoch == listedAt);
    CHECK(isnan(sensor(2)->currentValue));  // it has no reading yet, and the other's is not its own
    gNow = reportTime + HOUR;
    const std::string readings = "{\"s\":\"Silas\",\"sensors\":[" + sensorEntry(2, reportTime - 3 * HOUR) + "]}";
    report(readings.c_str(), reportTime + 60.0, false);
    CHECK(sensor(2)->lastUpdateEpoch == reportTime - 3 * HOUR);
  }
}

// Sensor 1 is read every day. Sensor 2 is left out of the reports ("daily" off) and sends nothing
// while its alarm stands: the client lists the alarm, and says so in every daily report.
static void testStandingAlarmKeepsItsRecord() {
  for (int withRestarts = 0; withRestarts < 2; ++withRestarts) {
    start();
    gConfiguration.payload = "{\"sensors\":[{\"number\":1},{\"number\":2}]}";
    gNow = T0;
    const double lastRead = T0 - 80 * HOUR;  // the alarm's note, which the server has
    SensorRecord *rec = upsertSensorRecord(CLIENT, 2);
    CHECK(rec != nullptr);
    if (rec == nullptr) return;
    rec->alarmActive = true;
    strlcpy(rec->alarmType, "triggered", sizeof(rec->alarmType));
    strlcpy(rec->label, "Float", sizeof(rec->label));
    rec->currentValue = 1.0f;
    rec->readingEpoch = lastRead;
    rec->lastUpdateEpoch = lastRead;
    for (int day = 0; day < 12; ++day) {
      const double reportTime = T0 + day * DAY;
      gNow = reportTime + 30.0;
      const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true,\"y\":\"triggered\"}],"
                               "\"sensors\":[" + sensorEntry(1, reportTime - 60.0) + "]}";
      report(json.c_str(), reportTime);
      if (withRestarts) restart();
      // On the sixth day a sensor that is gone from the client has been silent for three days: the
      // sweep finds that record then, and drops it alone.
      if (day == 5) {
        SensorRecord *gone = upsertSensorRecord(CLIENT, 3);
        CHECK(gone != nullptr);
        if (gone != nullptr) gone->lastUpdateEpoch = gNow - 3 * DAY;
      }
      CHECK(gOrphanSearches == (day > 5 ? 1 : 0));
      for (int hour = 0; hour < 24; ++hour) {
        checkStaleClients();
        gNow += HOUR;
      }
      CHECK(gSensorRecordCount == 2 && sensor(3) == nullptr);
      rec = sensor(2);
      CHECK(rec != nullptr);
      if (rec == nullptr) return;
      CHECK(rec->alarmActive && strcmp(rec->alarmType, "triggered") == 0);
      // The report brings no reading of this sensor: how old its last one is stays plain to see
      CHECK(rec->lastUpdateEpoch == lastRead && rec->readingEpoch == lastRead && rec->currentValue == 1.0f);
      CHECK(rec->alarmSeenEpoch == reportTime);
    }
    // The alarm is over, and its clearing note was lost: the report no longer lists it. The sensor
    // has sent nothing for 15 days, so its record goes, 72 hours after the last report that had it.
    for (int day = 12; day <= 14; ++day) {
      gNow = T0 + day * DAY + 30.0;
      const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0 + day * DAY - 60.0) + "]}";
      report(json.c_str(), T0 + day * DAY);
      CHECK(sensor(2) != nullptr && !sensor(2)->alarmActive);
      checkStaleClients();
      CHECK((sensor(2) != nullptr) == (day < 14) && sensor(1) != nullptr);
    }
    CHECK(gSensorRecordCount == 1);
  }
}

// A record that the report made may have a reading of days ago at once
static void testMadeWithAnOldReading() {
  start();
  gNow = T0 + 30.0;
  const double readAt = T0 - 5 * DAY;
  const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"lo\":true}],\"sensors\":[" +
                           sensorEntry(1, T0 - 60.0) + "," + sensorEntry(2, readAt) + "]}";
  report(json.c_str(), T0);
  for (int hour = 0; hour < 24; ++hour) {
    checkStaleClients();
    gNow += HOUR;
  }
  CHECK(sensor(2) != nullptr);
  if (sensor(2) != nullptr) {
    CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, "low") == 0);
    CHECK(sensor(2)->lastUpdateEpoch == readAt && sensor(2)->alarmSeenEpoch == T0);
  }
}

// An alarm that no report lists any more does not stand for ever: where the reports themselves stay
// out, and another sensor's notes still come, the record goes 72 hours after the last list.
static void testAlarmWithoutReports() {
  start();
  gNow = T0 + 30.0;
  const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[" +
                           sensorEntry(1, T0 - 60.0) + "]}";
  report(json.c_str(), T0);
  sensor(2)->lastUpdateEpoch = T0 - 80 * HOUR;
  for (int hour = 1; hour <= 74; ++hour) {
    gNow = T0 + hour * HOUR;
    sensor(1)->lastUpdateEpoch = gNow;  // its telemetry
    checkStaleClients();
    CHECK((sensor(2) != nullptr) == (hour < 72));
  }
  // The later of the two counts, whether the alarm stands or is over
  SensorRecord rec;
  memset(&rec, 0, sizeof(rec));
  for (int active = 0; active < 2; ++active) {
    rec.alarmActive = active != 0;
    rec.lastUpdateEpoch = T0;
    rec.alarmSeenEpoch = 0.0;
    CHECK(sensorHeardEpoch(rec) == T0);
    rec.alarmSeenEpoch = T0 + DAY;
    CHECK(sensorHeardEpoch(rec) == T0 + DAY);
    rec.lastUpdateEpoch = T0 + 2 * DAY;
    CHECK(sensorHeardEpoch(rec) == T0 + 2 * DAY);
  }
}

// The note that ends the alarm of a float with "daily" off was lost, so the next report does. The
// client's other sensor was read last nearly two days before. The client was heard of with the report
// that still listed the alarm: the text that it is silent comes 49 hours after that one.
static void testAnAlarmThatAReportEnds() {
  for (int withRestart = 0; withRestart < 2; ++withRestart) {
    start();
    gNow = T0 - DAY;
    for (uint8_t k = 1; k <= 2; ++k) {
      SensorRecord *rec = upsertSensorRecord(CLIENT, k);
      CHECK(rec != nullptr);
      if (rec == nullptr) return;
      strlcpy(rec->site, "Silas", sizeof(rec->site));
      rec->lastUpdateEpoch = k == 1 ? T0 - 23 * HOUR : T0 - 5 * DAY;
    }
    gNow = T0 + 30.0;
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", T0);
    gNow = T0 + DAY + 30.0;
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[],\"sensors\":[]}", T0 + DAY);
    CHECK(!sensor(2)->alarmActive);
    if (withRestart) restart();
    for (int hour = 25; hour <= 71; ++hour) {
      gNow = T0 + hour * HOUR;
      checkStaleClients();
      CHECK(gTexts == (hour < 49 ? 0 : 1) && sensor(2) != nullptr);
    }
    CHECK(gText.find("no data for 49.0 hours") != std::string::npos);
  }
}

// The registry's save may wait an hour for readings, but not where the file is many hours behind the
// last word of a sensor: a note, or a report that lists its alarm. A restart in that hour would take
// the record back to a time of days ago, and the next sweep would drop it with its alarm.
static void testTheSaveAfterALongSilence() {
  start();
  gNow = T0 + 30.0;
  static const char LIST[] = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}";
  report(LIST, T0);
  sensor(2)->lastUpdateEpoch = T0 - 5 * DAY;
  restart();
  saveSensorRegistry();
  CHECK(!sensorRegistryBehind());
  report(LIST, T0 + 5 * HOUR);
  CHECK(!sensorRegistryBehind());
  report(LIST, T0 + DAY);
  CHECK(sensorRegistryBehind() && sensor(2)->lastUpdateEpoch == T0 - 5 * DAY);
  saveSensorRegistry();
  CHECK(!sensorRegistryBehind());
  sensor(2)->lastUpdateEpoch = T0 + 2 * DAY;
  CHECK(sensorRegistryBehind());
  saveSensorRegistry();
  CHECK(!sensorRegistryBehind());
}

// The operator took sensor 2 out of the client's configuration. The client still has it, and its alarm,
// until it says that it applied the new one: the sweep looks for what the configuration left out only
// then. The record of a sensor that is silent goes all the same.
static void testConfigurationNotTakenYet() {
  struct {
    const char *payload;
    bool pending;
    uint8_t attempts;
    const char *status;
    bool taken;
  } const cases[] = {
      {"", false, 0, "", false},            // none is stored
      {"{\"sensors\":[{\"number\":1}]}", true, 1, "", false},           // on its way
      {"{\"sensors\":[{\"number\":1}]}", false, 5, "", false},          // given up after five tries
      {"{\"sensors\":[{\"number\":1}]}", false, 0, "failed", false},    // the client could not apply it
      {"{\"sensors\":[{\"number\":1}]}", false, 0, "applied", true},
  };
  for (const auto &c : cases) {
    start();
    gConfiguration.payload = c.payload;
    gConfiguration.pendingDispatch = c.pending;
    gConfiguration.dispatchAttempts = c.attempts;
    strlcpy(gConfiguration.lastAckStatus, c.status, sizeof(gConfiguration.lastAckStatus));
    gNow = T0 + 30.0;
    const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[" +
                             sensorEntry(1, T0 - 60.0) + "]}";
    upsertSensorRecord(CLIENT, 2);
    report(json.c_str(), T0);
    SensorRecord *silent = upsertSensorRecord(CLIENT, 3);
    CHECK(silent != nullptr && sensor(2) != nullptr);
    if (silent == nullptr) return;
    silent->lastUpdateEpoch = T0 - 3 * DAY;
    checkStaleClients();
    CHECK(gOrphanSearches == (c.taken ? 1 : 0));
    CHECK(sensor(3) == nullptr && sensor(1) != nullptr && sensor(2) != nullptr && sensor(2)->alarmActive);
  }
}

// A report comes late: its client has taken a configuration without sensor 2 since, and the server has
// dropped the record. The list brings neither the record nor the alarm back, and no one in a full
// registry loses its place for it. While the client has not taken that configuration, or where it says
// nothing of its sensors' numbers, the alarm counts; and so it does in a record that is there.
static void testAnAlarmOfASensorThatIsGone() {
  struct {
    const char *payload, *status;
    bool counts;
  } const cases[] = {
      {"{\"sensors\":[{\"number\":1},{\"number\":3}]}", "applied", false},
      {"{\"sensors\":[{\"number\":255}]}", "applied", false},
      {"{\"sensors\":[{\"number\":1},{\"number\":2}]}", "applied", true},
      {"{\"sensors\":[{\"number\":1},{\"number\":3}]}", "", true},  // not taken yet
      {"{\"sensors\":[{\"number\":1},{\"number\":3}]}", "failed", true},
      {"{\"sensors\":[{},{}]}", "applied", true},  // the numbers are the places, as they used to be
      {"{\"sensors\":[]}", "applied", true},
      {"{\"site\":\"Silas\"}", "applied", true},
      {"{\"sensors\":[{\"number\":1", "applied", true},  // damaged
      {"", "applied", true},
  };
  static const char LIST[] = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}";
  for (const auto &c : cases) {
    for (int full = 0; full < 2; ++full) {
      start();
      gNow = T0;
      char uid[48] = "";
      for (int i = 0; full && i < MAX_SENSOR_RECORDS; ++i) {
        snprintf(uid, sizeof(uid), "dev:%d", 1000 + i);
        upsertSensorRecord(uid, 1)->lastUpdateEpoch = T0 - i * 60.0;
      }
      gConfiguration.payload = c.payload;
      strlcpy(gConfiguration.lastAckStatus, c.status, sizeof(gConfiguration.lastAckStatus));
      report(LIST, T0 - HOUR);
      CHECK((sensor(2) != nullptr) == c.counts);
      CHECK(gSensorRecordCount == (full ? MAX_SENSOR_RECORDS : c.counts ? 1 : 0));
      if (full) CHECK((findSensorByHash(uid, 1) == nullptr) == c.counts);
    }
    start();
    gNow = T0;
    gConfiguration.payload = c.payload;
    strlcpy(gConfiguration.lastAckStatus, c.status, sizeof(gConfiguration.lastAckStatus));
    upsertSensorRecord(CLIENT, 2);
    report(LIST, T0 - HOUR);
    CHECK(sensor(2) != nullptr && sensor(2)->alarmActive);
  }
}

// The stored configuration gives sensor 2 another type, and the client has not taken it yet: its own
// notes say what the sensor is. The configuration does once the client has taken it, or where no note
// has named a type.
static void testTheTypeBeforeTheConfigurationIsTaken() {
  struct {
    const char *record, *configured, *y;
    const char *before, *after;  // the alarm's type before and after the client took the configuration
  } const cases[] = {
      {"digital", "current", "not_triggered", "not_triggered", "high"},
      {"digital", "current", "", "triggered", "high"},
      {"digital", "digital", "not_triggered", "not_triggered", "not_triggered"},
      {"currentLoop", "digital", "", "high", "triggered"},
      {"currentLoop", "digital", "triggered", "high", "triggered"},
      {"digital", "", "", "triggered", "triggered"},  // it names none
      {"", "digital", "", "triggered", "triggered"},
      {"", "current", "triggered", "high", "high"},
      {"", "", "not_triggered", "not_triggered", "not_triggered"},
  };
  for (const auto &c : cases) {
    for (int taken = 0; taken < 2; ++taken) {
      start();
      gNow = T0 + 30.0;
      gConfiguration.payload = std::string("{\"sensors\":[{\"number\":2,\"sensor\":\"") + c.configured + "\"}]}";
      gConfiguration.pendingDispatch = taken == 0;
      SensorRecord *rec = upsertSensorRecord(CLIENT, 2);
      strlcpy(rec->sensorType, c.record, sizeof(rec->sensorType));
      const std::string y = c.y[0] != '\0' ? std::string(",\"y\":\"") + c.y + "\"" : "";
      report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true" + y + "}],\"sensors\":[]}").c_str(), T0);
      CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, taken ? c.after : c.before) == 0);
      CHECK(strcmp(sensor(2)->sensorType, c.record) == 0);
    }
  }
}

// Every sensor of the client is a float with "daily" off. One has an alarm, which each daily report
// lists; the other has said nothing for days, as nothing changed. The client is there: no text says
// that it is silent, nobody is asked to approve its deletion, and the quiet float is no orphan. The
// text comes 49 hours after the last list.
static void testOnlyAStandingAlarm() {
  for (int withRestarts = 0; withRestarts < 2; ++withRestarts) {
    start();
    gNow = T0;
    for (uint8_t k = 2; k <= 3; ++k) {
      SensorRecord *rec = upsertSensorRecord(CLIENT, k);
      CHECK(rec != nullptr);
      if (rec == nullptr) return;
      strlcpy(rec->site, "Silas", sizeof(rec->site));
      strlcpy(rec->sensorType, "digital", sizeof(rec->sensorType));
      rec->currentValue = k == 2 ? 1.0f : 0.0f;
      rec->readingEpoch = rec->lastUpdateEpoch = T0 - HOUR;
    }
    static const char LIST[] = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true,\"y\":\"triggered\"}],"
                               "\"sensors\":[]}";
    for (int day = 0; day < 12; ++day) {
      gNow = T0 + day * DAY + 30.0;
      report(LIST, T0 + day * DAY);
      if (withRestarts) restart();
      for (int hour = 0; hour < 24; ++hour) {
        checkStaleClients();
        gNow += HOUR;
      }
      CHECK(gTexts == 0 && !gClientMetadata[0].staleAlertSent && !gClientMetadata[0].staleDeletionPending);
      CHECK(sensor(2) != nullptr && sensor(2)->alarmActive && sensor(2)->currentValue == 1.0f);
      CHECK(sensor(3) != nullptr && sensor(3)->currentValue == 0.0f && sensor(3)->lastUpdateEpoch == T0 - HOUR);
    }
    // The alarm is over, which the next report says: the client was heard of the day before all the same
    const double lastList = T0 + 11 * DAY;
    gNow = T0 + 12 * DAY + 30.0;
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[],\"sensors\":[]}", T0 + 12 * DAY);
    CHECK(sensor(2) != nullptr && !sensor(2)->alarmActive);
    if (withRestarts) restart();
    for (int hour = 25; hour <= 60; ++hour) {
      gNow = lastList + hour * HOUR;
      checkStaleClients();
      CHECK(gTexts == (hour < 49 ? 0 : 1));
      CHECK(sensor(2) != nullptr && sensor(3) != nullptr);
    }
    CHECK(gText.find("Silas") != std::string::npos && gText.find("no data for 49.0 hours") != std::string::npos);
  }
}

// The registry is full and a new sensor comes: a standing alarm's record is not the one that goes
static void testFullRegistry() {
  for (int allInAlarm = 0; allInAlarm < 2; ++allInAlarm) {
    start();
    gNow = T0;
    char uid[48];
    for (int i = 0; i < MAX_SENSOR_RECORDS; ++i) {
      snprintf(uid, sizeof(uid), "dev:%d", 1000 + i);
      SensorRecord *rec = upsertSensorRecord(uid, 1);
      CHECK(rec != nullptr);
      if (rec == nullptr) return;
      rec->lastUpdateEpoch = T0 - 2 * HOUR - i * 60.0;
      rec->alarmActive = allInAlarm != 0;
    }
    CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS);
    // The stalest by its readings has an alarm that its client's report listed yesterday
    SensorRecord *standing = findSensorByHash("dev:1007", 1);
    standing->lastUpdateEpoch = T0 - 9 * DAY;
    standing->alarmActive = true;
    standing->alarmSeenEpoch = T0 - DAY;
    // Where every record has an alarm of the last days, the one heard of the longest ago goes
    SensorRecord *longest = findSensorByHash("dev:1011", 1);
    longest->lastUpdateEpoch = T0 - 2 * DAY;
    CHECK(upsertSensorRecord(CLIENT, 1) != nullptr);
    CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS && sensor(1) != nullptr);
    CHECK(findSensorByHash("dev:1011", 1) == nullptr);
    standing = findSensorByHash("dev:1007", 1);
    CHECK(standing != nullptr);
    if (standing == nullptr) continue;
    // Without the list of the last 72 hours it is a stale alarm, and goes first
    standing->alarmSeenEpoch = T0 - 73 * HOUR;
    CHECK(upsertSensorRecord(CLIENT, 2) != nullptr);
    CHECK(findSensorByHash("dev:1007", 1) == nullptr);
  }
}

// The number that people know a sensor by ("un") comes with every report while it is set. A report that
// was passed on before the note that told the number last, and is read behind it, changes nothing:
// the server reads its inbox file by file. (sensor_name tests the rule itself.)
static void testDisplayNumberInReports() {
  const double AM5 = T0 + 5 * HOUR;
  const std::string with = sensorEntry(1, T0 + HOUR);
  std::string numbered = with;
  numbered.insert(1, "\"un\":7,");
  const std::string without = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + with + "]}";
  const std::string seven = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + numbered + "]}";
  for (int withRestart = 0; withRestart < 2; ++withRestart) {
    start();
    gNow = T0 + 9 * HOUR;
    report(seven.c_str(), AM5);
    CHECK(sensor(1) != nullptr);
    if (sensor(1) == nullptr) return;
    CHECK(sensor(1)->userNumber == 7 && sensor(1)->userNumberEpoch == AM5);
    if (withRestart) restart();
    report(without.c_str(), AM5 - 3 * HOUR);  // made before the number was set
    CHECK(sensor(1)->userNumber == 7 && sensor(1)->userNumberEpoch == AM5);
    report(without.c_str(), AM5 + HOUR);  // and one from after it was cleared
    CHECK(sensor(1)->userNumber == 0 && sensor(1)->userNumberEpoch == AM5 + HOUR);
    if (withRestart) restart();
    report(seven.c_str(), AM5);
    CHECK(sensor(1)->userNumber == 0 && sensor(1)->userNumberEpoch == AM5 + HOUR);
    // What is there and is no number says nothing, not that there is none
    report(seven.c_str(), AM5 + 2 * HOUR);
    for (const char *no : {"null", "\"7\"", "300", "-1", "7.5", "true"}) {
      std::string odd = seven;
      odd.replace(odd.find("\"un\":7,"), 6, std::string("\"un\":") + no);
      report(odd.c_str(), AM5 + 3 * HOUR);
      CHECK(sensor(1)->userNumber == 7 && sensor(1)->userNumberEpoch == AM5 + 2 * HOUR);
    }
  }
  // A sensor that the file holds twice: the time goes with the number
  start();
  char file[400];
  snprintf(file, sizeof(file), "[{\"c\":\"%s\",\"k\":1,\"un\":3,\"u\":%.0f,\"ne\":%.0f},"
           "{\"c\":\"%s\",\"k\":1,\"un\":7,\"u\":%.0f,\"ne\":%.0f}]", CLIENT, T0, T0, CLIENT, AM5, AM5);
  JsonDocument doc;
  CHECK(deserializeJson(doc, file) == DeserializationError::Ok);
  fillSensorRegistry(doc.as<JsonArray>());
  CHECK(gSensorRecordCount == 1 && sensor(1) != nullptr);
  if (sensor(1) != nullptr) CHECK(sensor(1)->userNumber == 7 && sensor(1)->userNumberEpoch == AM5);
}

// So it is with the site and the label. An outage ends: telemetry of 5 AM has the names that the
// configuration gave this morning, and the report of 2 AM, which is read behind it, the old ones.
static void testNamesInReports() {
  const double AM2 = T0 + 2 * HOUR;
  const double AM5 = T0 + 5 * HOUR;
  const auto entry = [](const char *site, const char *label) {
    std::string json = std::string("{\"_sv\":2,\"p\":0,\"s\":\"") + site + "\",\"sensors\":[" + sensorEntry(1, T0 + HOUR) + "]}";
    const std::string was = "\"n\":\"Sensor 1\"";
    CHECK(json.find(was) != std::string::npos);
    json.replace(json.find(was), was.size(), std::string("\"n\":\"") + label + "\"");
    return json;
  };
  const auto named = [](const char *site, const char *label, double toldAt) {
    const SensorRecord *rec = sensor(1);
    return rec != nullptr && strcmp(rec->site, site) == 0 && strcmp(rec->label, label) == 0 &&
           rec->nameEpoch == (uint32_t)toldAt;
  };
  for (int withRestart = 0; withRestart < 2; ++withRestart) {
    start();
    gNow = T0 + 9 * HOUR;
    report(entry("Silas", "Tank").c_str(), T0);
    CHECK(named("Silas", "Tank", T0));
    gSensorRegistryDirty = false;
    takeNoteNames(*sensor(1), "Silas East", "Cox Wellhead", AM5);  // telemetry
    CHECK(named("Silas East", "Cox Wellhead", AM5) && gSensorRegistryDirty);
    if (withRestart) restart();
    report(entry("Silas", "Tank").c_str(), AM2);
    CHECK(named("Silas East", "Cox Wellhead", AM5));
    CHECK(sensor(1)->readingEpoch == T0 + HOUR);  // (the reading's order is its own)
    report(entry("Silas West", "").c_str(), AM5);  // of the same second, and without a label
    CHECK(named("Silas West", "Cox Wellhead", AM5));
    if (withRestart) restart();
    report(entry("Silas", "Tank 2").c_str(), AM5 + DAY);
    CHECK(named("Silas", "Tank 2", AM5 + DAY));
    // An unload has a site alone, and does not say which of the two names is newer than the record's:
    // it changes neither, and a report from before it still brings both
    nameByUnload(sensor(1), "Silas North", "");
    CHECK(named("Silas", "Tank 2", AM5 + DAY));
    report(entry("Silas North", "Tank 3").c_str(), AM5 + DAY + HOUR);
    CHECK(named("Silas North", "Tank 3", AM5 + DAY + HOUR));
    // An alarm note tells the number and no label: the two are ordered apart
    takeNoteDisplayNumber(*sensor(1), JsonVariantConst(), true, AM5 + 2 * DAY);
    report(entry("Silas", "Tank 4").c_str(), AM5 + 2 * DAY - HOUR);
    CHECK(named("Silas", "Tank 4", AM5 + 2 * DAY - HOUR));
    CHECK(sensor(1)->userNumberEpoch == (uint32_t)(AM5 + 2 * DAY));
  }
  // It names the record that it made, and the next note that has both names changes that
  start();
  gNow = AM5;
  nameByUnload(upsertSensorRecord(CLIENT, 1), "Silas", "");
  CHECK(named("Silas", "", 0.0));
  nameByUnload(sensor(1), "Elsewhere", "Tank");  // (should one ever have a label)
  CHECK(named("Silas", "Tank", 0.0));
  report(entry("Silas East", "Tank 5").c_str(), AM2);
  CHECK(named("Silas East", "Tank 5", AM2));
  // Without a time from Notehub, the server's clock is the note's
  start();
  gNow = AM5;
  report(entry("Silas", "Tank").c_str(), 0.0);
  CHECK(named("Silas", "Tank", AM5));
  // A sensor that the file holds twice: the time goes with the names
  start();
  char file[400];
  snprintf(file, sizeof(file), "[{\"c\":\"%s\",\"k\":1,\"s\":\"Silas\",\"n\":\"Tank\",\"u\":%.0f,\"nt\":%.0f},"
           "{\"c\":\"%s\",\"k\":1,\"s\":\"Silas East\",\"n\":\"Cox Wellhead\",\"u\":%.0f,\"nt\":%.0f}]",
           CLIENT, T0, T0, CLIENT, AM5, AM5);
  JsonDocument doc;
  CHECK(deserializeJson(doc, file) == DeserializationError::Ok);
  fillSensorRegistry(doc.as<JsonArray>());
  CHECK(gSensorRecordCount == 1 && named("Silas East", "Cox Wellhead", AM5));
}

// The list has an alarm that the server does not know of before one whose sensor has said nothing for
// days. The new record needs a place in the full registry, and does not take that of the second one:
// its value, its snooze and its reminders stay.
static void testFullRegistryAndTheListsOrder() {
  static const char *const LISTS[] = {
      "[{\"k\":1,\"hi\":true},{\"k\":2,\"hi\":true}]",
      "[{\"k\":2,\"hi\":true},{\"k\":1,\"hi\":true}]",
      "[{\"k\":1,\"lo\":true},{\"k\":3,\"hi\":true},{\"k\":2,\"hi\":true},{\"k\":4,\"hi\":true}]",
  };
  for (const char *list : LISTS) {
    for (int serverKnows = 0; serverKnows < 2; ++serverKnows) {
      start();
      gNow = T0;
      char uid[48];
      for (int i = 0; i < MAX_SENSOR_RECORDS - 1; ++i) {
        snprintf(uid, sizeof(uid), "dev:%d", 1000 + i);
        SensorRecord *rec = upsertSensorRecord(uid, 1);
        CHECK(rec != nullptr);
        if (rec == nullptr) return;
        rec->lastUpdateEpoch = T0 - 2 * HOUR - i * 60.0;
      }
      SensorRecord *silent = upsertSensorRecord(CLIENT, 2);
      CHECK(silent != nullptr && gSensorRecordCount == MAX_SENSOR_RECORDS);
      if (silent == nullptr) return;
      silent->currentValue = 40.0f;
      silent->readingEpoch = silent->lastUpdateEpoch = T0 - 5 * DAY;
      silent->alarmActive = serverKnows != 0;  // or its alarm note was lost
      strlcpy(silent->alarmType, serverKnows ? "high" : "clear", sizeof(silent->alarmType));
      silent->reminderSnoozeEpoch = T0 - 4 * DAY;
      silent->lastSmsAlertEpoch = T0 - 3 * DAY;
      const std::string json = std::string("{\"_sv\":2,\"p\":0,\"m\":true,\"s\":\"Silas\",\"alarms\":") + list + ",\"sensors\":[]}";
      report(json.c_str(), T0);
      CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS);
      silent = sensor(2);
      CHECK(silent != nullptr && sensor(1) != nullptr && sensor(1)->alarmActive);
      if (silent == nullptr) continue;
      CHECK(silent->alarmActive && strcmp(silent->alarmType, "high") == 0 && silent->alarmSeenEpoch == T0);
      CHECK(silent->currentValue == 40.0f && silent->readingEpoch == T0 - 5 * DAY);
      CHECK(silent->reminderSnoozeEpoch == T0 - 4 * DAY && silent->lastSmsAlertEpoch == T0 - 3 * DAY);
      snprintf(uid, sizeof(uid), "dev:%d", 1000 + MAX_SENSOR_RECORDS - 2);
      CHECK(findSensorByHash(uid, 1) == nullptr);  // the stalest of the others went
      CHECK((strstr(list, "\"k\":4") != nullptr) == (sensor(3) != nullptr && sensor(4) != nullptr));
    }
  }
}

// Of a record that the list made, the client's stored configuration says what the sensor is called,
// and whether it is a float: "daily" off, so that no reading follows. Nothing says its value.
static void testWhatTheRecordHoldsWithoutANote() {
  struct {
    const char *configuration;  // of sensor 2
    const char *label, *type, *alarm;
    uint8_t number;  // the Display Number
  } const cases[] = {
      {"", "", "", "high", 0},  // none is stored
      {"{\"number\":1,\"name\":\"Other\",\"sensor\":\"digital\",\"userNumber\":3}", "", "", "high", 0},  // none of this sensor (nor taken)
      {"{\"name\":\"Other\",\"sensor\":\"digital\",\"userNumber\":3}", "", "", "high", 0},  // one of no sensor's number
      {"{\"number\":2,\"name\":\"High Float\",\"sensor\":\"digital\",\"digitalTrigger\":\"activated\"}", "High Float",
       "digital", "triggered", 0},
      {"{\"number\":2,\"name\":\"Low Float\",\"sensor\":\"digital\",\"digitalTrigger\":\"not_activated\",\"userNumber\":7}", "Low Float",
       "digital", "not_triggered", 7},
      {"{\"number\":2,\"name\":\"Wellhead\",\"sensor\":\"current\",\"monitorType\":\"gas\",\"userNumber\":255}", "Wellhead", "", "high", 255},
      {"{\"number\":2,\"name\":\"Wellhead\",\"userNumber\":300}", "Wellhead", "", "high", 0},
  };
  for (const auto &c : cases) {
    // One that the client has not taken tells no Display Number, and all the rest
    start();
    gNow = T0 + 30.0;
    if (c.configuration[0] != '\0') gConfiguration.payload = std::string("{\"sensors\":[") + c.configuration + "]}";
    gConfiguration.pendingDispatch = true;
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", T0);
    CHECK(sensor(2) != nullptr);
    if (sensor(2) != nullptr) {
      CHECK(strcmp(sensor(2)->label, c.label) == 0 && strcmp(sensor(2)->sensorType, c.type) == 0 && sensor(2)->userNumber == 0);
    }

    start();
    gNow = T0 + 30.0;
    if (c.configuration[0] != '\0') gConfiguration.payload = std::string("{\"sensors\":[") + c.configuration + "]}";
    gConfiguration.pendingDispatch = strstr(c.configuration, "\"number\":1,") != nullptr;
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", T0);
    for (int restarts = 0; restarts < 2; ++restarts) {
      const SensorRecord *rec = sensor(2);
      CHECK(rec != nullptr);
      if (rec == nullptr) break;
      CHECK(strcmp(rec->label, c.label) == 0 && strcmp(rec->sensorType, c.type) == 0 && rec->userNumber == c.number);
      CHECK(rec->alarmActive && strcmp(rec->alarmType, c.alarm) == 0);
      CHECK(isnan(rec->currentValue) && rec->readingEpoch == 0.0);
      restart();
      CHECK(gFile.find("\"l\":null") != std::string::npos);
    }
    // A record that a note has made keeps what the note said
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[],\"sensors\":[{\"k\":2,\"n\":\"Tank\",\"st\":\"analog\","
           "\"lvl\":0,\"t\":1797379000}]}", T0 + DAY);
    report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", T0 + 2 * DAY);
    CHECK(strcmp(sensor(2)->label, "Tank") == 0 && strcmp(sensor(2)->sensorType, "analog") == 0);
    CHECK(sensor(2)->userNumber == 0);  // the report has none
    CHECK(sensor(2)->currentValue == 0.0f && sensor(2)->readingEpoch == 1797379000.0);  // a 0 is a reading
    restart();
    CHECK(sensor(2)->currentValue == 0.0f);
  }
  // An older file has a level for every record
  start();
  JsonDocument file;
  deserializeJson(file, std::string("[{\"c\":\"") + CLIENT + "\",\"k\":2,\"l\":0,\"u\":1797379000},{\"c\":\"" + CLIENT +
                            "\",\"k\":3,\"l\":7.5,\"u\":1797379000}]");
  fillSensorRegistry(file.as<JsonArray>());
  CHECK(sensor(2)->currentValue == 0.0f && sensor(3)->currentValue == 7.5f);
}

// Nothing in part 0 says that sensor 2 is a float: the client is an older one ("y" is missing), the
// server has no configuration of it and no record, and the readings come in part 1. That one names
// the type, and the alarm then has a float's name; later reports leave it.
static void testAFloatThatIsNamedLater() {
  static const char PART0[] = "{\"_sv\":2,\"p\":0,\"m\":true,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}";
  struct {
    const char *type;  // of part 1
    const char *configuration;  // stored after part 0
    const char *alarm;
  } const cases[] = {
      {"digital", "", "triggered"},
      {"digital", "{\"sensors\":[{\"number\":2,\"sensor\":\"digital\",\"digitalTrigger\":\"not_activated\"}]}", "not_triggered"},
      {"currentLoop", "", "high"},
      {"", "", "high"},
  };
  // With "daily" off no part of a report names the type, and its telemetry is the first that does
  for (const auto &c : cases) {
    start();
    gNow = T0 + 30.0;
    report(PART0, T0);
    gConfiguration.payload = c.configuration;
    JsonDocument telemetry;
    deserializeJson(telemetry, std::string("{\"k\":2,\"st\":\"") + c.type + "\",\"fl\":1,\"lvl\":1}");
    for (int note = 0; note < 2; ++note) {
      takeTelemetryType(sensor(2), telemetry);
      CHECK(strcmp(sensor(2)->sensorType, c.type) == 0);
      CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, c.alarm) == 0);
    }
  }
  for (const auto &c : cases) {
    for (int restarts = 0; restarts < 2; ++restarts) {
      start();
      gNow = T0 + 30.0;
      report(PART0, T0);
      CHECK(sensor(2) != nullptr && strcmp(sensor(2)->alarmType, "high") == 0);
      if (restarts > 0) restart();
      gConfiguration.payload = c.configuration;
      const std::string part1 = std::string("{\"_sv\":2,\"p\":1,\"s\":\"Silas\",\"sensors\":[{\"k\":2,\"st\":\"") + c.type +
                                "\",\"fl\":1,\"lvl\":1,\"ma\":12,\"t\":1797379000}]}";
      for (int day = 0; day < 2; ++day) {
        report(part1.c_str(), T0 + 60.0, false);
        CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, c.alarm) == 0);
        report(PART0, T0 + (day + 1) * DAY);
        CHECK(sensor(2)->alarmActive && strcmp(sensor(2)->alarmType, c.alarm) == 0);
      }
    }
  }
  // It names no other alarm of a float, and none that is over
  static const char *const LEFT[] = {"triggered", "not_triggered", "low", "sensor-fault", "clear"};
  for (const char *type : LEFT) {
    start();
    SensorRecord *rec = upsertSensorRecord(CLIENT, 2);
    strlcpy(rec->sensorType, "digital", sizeof(rec->sensorType));
    strlcpy(rec->alarmType, type, sizeof(rec->alarmType));
    rec->alarmActive = strcmp(type, "clear") != 0;
    nameFloatAlarm(*rec);
    CHECK(strcmp(rec->alarmType, type) == 0);
    strlcpy(rec->alarmType, "high", sizeof(rec->alarmType));
    rec->alarmActive = false;
    nameFloatAlarm(*rec);
    CHECK(strcmp(rec->alarmType, "high") == 0);
  }
}

// The report of T0 comes a second time two days later, with the time of the delivery: Notehub sent it
// on again. The client has said nothing since, so the alarm's record goes 72 hours after T0.
static void testTheSameReportDaysLater() {
  for (int again = 0; again < 2; ++again) {
    start();
    char json[200];
    snprintf(json, sizeof(json), "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"t\":%.0f,\"alarms\":[{\"k\":2,\"hi\":true}],"
             "\"sensors\":[]}", T0);
    gNow = T0 + 30.0;
    report(json, T0 + 20.0);
    CHECK(sensor(2) != nullptr && sensor(2)->alarmSeenEpoch == T0 && sensor(2)->lastUpdateEpoch == T0);
    upsertSensorRecord(CLIENT, 1);
    for (int hour = 1; hour <= 74; ++hour) {
      gNow = T0 + hour * HOUR;
      if (again && hour == 48) {
        report(json, gNow);
        CHECK(sensor(2)->alarmSeenEpoch == T0);
      }
      sensor(1)->lastUpdateEpoch = gNow;  // its telemetry
      checkStaleClients();
      CHECK((sensor(2) != nullptr) == (hour < 72));
    }
  }
  // A client whose clock is ahead has no time that counts: the note's own at Notehub does
  start();
  gNow = T0 + 30.0;
  char ahead[200];
  snprintf(ahead, sizeof(ahead), "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"t\":%.0f,\"alarms\":[{\"k\":2,\"hi\":true}],"
           "\"sensors\":[]}", T0 + 5 * DAY);
  report(ahead, T0 + 20.0);
  CHECK(sensor(2)->alarmSeenEpoch == T0 + 20.0);
}

// A list of three days ago or more says nothing of the alarms of today. In a full registry it takes no
// one's place, it brings no alarm back that is over, and it ends none that began since.
static void testAListOfDaysAgo() {
  char listed[200], none[200];
  snprintf(listed, sizeof(listed), "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"t\":%.0f,\"alarms\":[{\"k\":2,\"hi\":true}],"
           "\"sensors\":[]}", T0);
  snprintf(none, sizeof(none), "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"t\":%.0f,\"sensors\":[]}", T0);
  for (int hours = 71; hours <= 73; ++hours) {
    const bool counts = hours < 72;
    start();
    gNow = T0;
    char uid[48];
    for (int i = 0; i < MAX_SENSOR_RECORDS; ++i) {
      snprintf(uid, sizeof(uid), "dev:%d", 1000 + i);
      upsertSensorRecord(uid, 1)->lastUpdateEpoch = T0 + 70 * HOUR - i * 60.0;
    }
    gNow = T0 + hours * HOUR;
    report(listed, gNow);
    CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS);
    CHECK((sensor(2) != nullptr) == counts && (findSensorByHash(uid, 1) == nullptr) == counts);

    start();
    SensorRecord *rec = upsertSensorRecord(CLIENT, 2);
    rec->lastUpdateEpoch = T0 + 2 * HOUR;
    strlcpy(rec->alarmType, "clear", sizeof(rec->alarmType));
    report(listed, gNow);
    CHECK(sensor(2)->alarmActive == counts && sensor(2)->alarmSeenEpoch == (counts ? T0 : 0.0));
    strlcpy(rec->alarmType, "low", sizeof(rec->alarmType));
    rec->alarmActive = true;
    report(none, gNow);
    CHECK(sensor(2)->alarmActive == !counts && strcmp(sensor(2)->alarmType, counts ? "clear" : "low") == 0);
  }
  // The same where Notehub passed it on at once and it lay in the server's own Notecard since, or where
  // the time of that is not known. A server that has no time yet goes by when Notehub passed it on.
  for (int hours = 71; hours <= 73; ++hours) {
    const double at = T0 + hours * HOUR;
    const double cases[][2] = {{at, T0 + 60.0}, {at, 0.0}, {0.0, at}};  // the server's clock, Notehub's time
    for (const auto &c : cases) {
      start();
      gNow = c[0];
      report(listed, c[1]);
      CHECK((sensor(2) != nullptr) == (hours < 72));
    }
  }
  // Without that it cannot tell, and takes a list as it comes, with a time or without
  start();
  gNow = 0.0;
  report(listed, 0.0);
  CHECK(sensor(2) != nullptr && sensor(2)->alarmActive);
  start();
  report("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}", 0.0);
  CHECK(sensor(2) != nullptr && sensor(2)->alarmActive);
}

// A client's clock was wrong for one report: its readings are of a time to come, or of before 2020.
// The report's time stands in for that, and the next right one moves the record on. A record that an
// older version saved with such a time gets the next reading's in its place.
static void testTimesThatCannotBe() {
  const double wrong[] = {T0 + 40 * DAY, T0 + DAY, 4200000000.0, 1262304000.0, 86400.0};
  for (double at : wrong) {
    for (int created = 0; created < 2; ++created) {
      start();
      gNow = T0 + 30.0;
      if (!created) {
        SensorRecord *rec = upsertSensorRecord(CLIENT, 1);
        rec->lastUpdateEpoch = T0 - DAY;
      }
      report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, at) + "]}").c_str(), T0);
      CHECK(sensor(1)->lastUpdateEpoch == T0 && sensor(1)->readingEpoch == 0.0);
      gNow = T0 + 2 * HOUR;
      report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0 + HOUR) + "]}").c_str(), T0 + 2 * HOUR);
      CHECK(sensor(1)->lastUpdateEpoch == T0 + HOUR && sensor(1)->readingEpoch == T0 + HOUR);
    }
    // ... in the record that the list of alarms makes: the report's time, until a reading's comes
    start();
    gNow = T0 + 30.0;
    JsonDocument part;
    deserializeJson(part, "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[" + sensorEntry(2, at) + "]}");
    takeAlarmList(part, T0, CLIENT, true);
    CHECK(sensor(2) != nullptr && sensor(2)->lastUpdateEpoch == T0 && sensor(2)->dailyTimePending);
    // ... and out of the file of an older version
    start();
    gNow = T0 + 30.0;
    upsertSensorRecord(CLIENT, 1)->lastUpdateEpoch = at;
    report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0 - 3 * HOUR) + "]}").c_str(), T0);
    CHECK(sensor(1)->lastUpdateEpoch == T0 - 3 * HOUR);
  }
  // Half an hour ahead is a clock that is a little off: such a time stands
  start();
  gNow = T0;
  report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0 + 1800.0) + "]}").c_str(), T0);
  CHECK(sensor(1)->lastUpdateEpoch == T0 + 1800.0);
  report(("{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0) + "]}").c_str(), T0);
  CHECK(sensor(1)->lastUpdateEpoch == T0 + 1800.0);
}

// Which currents of a report are readings: 3.6 to 21 mA, as for telemetry and alarm notes. A sensor
// may go a little past either end of its 4-20 mA. One outside of that is not filed, and does not
// take the place of the last level where the client says that its read failed.
static void testCurrents() {
  struct {
    float mA;
    bool isReading;
  } const cases[] = {{0.5f, false}, {3.59f, false}, {3.6f, true}, {3.8f, true}, {4.0f, true}, {12.0f, true},
                     {20.0f, true}, {20.5f, true}, {21.0f, true}, {21.01f, false}, {22.8f, false}};
  for (const auto &c : cases) {
    for (int flag = 0; flag < 3; ++flag) {
      start();
      gNow = T0 + 30.0;
      SensorRecord *rec = upsertSensorRecord(CLIENT, 1);
      strlcpy(rec->sensorType, "currentLoop", sizeof(rec->sensorType));
      rec->currentValue = 77.0f;
      rec->readingEpoch = T0 - DAY;
      char json[200];
      snprintf(json, sizeof(json), "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[{\"k\":1,\"st\":\"currentLoop\",\"ma\":%.2f,"
               "\"t\":1797379000%s}]}", (double)c.mA, flag == 0 ? "" : flag == 1 ? ",\"ru\":1" : ",\"sf\":1");
      report(json, T0);
      rec = sensor(1);
      const bool taken = c.isReading || flag == 0;
      CHECK(rec->currentValue == (taken ? c.mA * 10.0f : 77.0f));
      CHECK(rec->readingEpoch == (taken ? 1797379000.0 : T0 - DAY));
      CHECK(gFiled == (c.isReading ? 1 : 0));
      if (c.isReading) CHECK(gFiledLevel == c.mA * 10.0f && gFiledAt == 1797379000.0);
    }
  }
}

// Fresh telemetry ends a "sensor-stuck" alarm that the sensor's configuration has no use for: that of
// a float, and of one whose stuck detection is off. A stored configuration that makes the sensor a
// float before the client has it says nothing of the alarm while the sensor reports as another type.
static void testStuckAlarm() {
  static const char FLOAT[] = "{\"sensors\":[{\"number\":1,\"sensor\":\"analog\"},{\"number\":2,\"sensor\":\"digital\"}]}";
  static const char WATCHED[] = "{\"sensors\":[{\"number\":2,\"sensor\":\"analog\",\"stuckDetection\":true}]}";
  static const char UNWATCHED[] = "{\"sensors\":[{\"number\":2,\"sensor\":\"analog\",\"stuckDetection\":false}]}";
  struct {
    const char *reported, *configuration;
    bool ends;
  } const cases[] = {
      {"currentLoop", FLOAT, false}, {"analog", FLOAT, false}, {"pulse", FLOAT, false}, {"", FLOAT, true},
      {"digital", FLOAT, true},      {"digital", "", true},    {"digital", WATCHED, true},
      {"analog", WATCHED, false},    {"analog", UNWATCHED, true}, {"analog", "", false}, {"", "", false},
  };
  for (const auto &c : cases) {
    static const char *const TYPES[] = {"sensor-stuck", "sensor-fault", "high"};
    for (const char *type : TYPES) {
      start();
      gConfiguration.payload = c.configuration;
      SensorRecord *rec = upsertSensorRecord(CLIENT, 2);
      strlcpy(rec->sensorType, c.reported, sizeof(rec->sensorType));
      strlcpy(rec->alarmType, type, sizeof(rec->alarmType));
      rec->alarmActive = true;
      endStuckAlarm(rec, CLIENT, 2);
      const bool ended = c.ends && strcmp(type, "sensor-stuck") == 0;
      CHECK(rec->alarmActive == !ended);
      CHECK(strcmp(rec->alarmType, ended ? "clear" : type) == 0);
    }
  }
}

// An alarm note names its sensor's type, and the record takes it, also in the place of another one: a
// former float's next alarm is a level's, and the other way round. A short note names none.
static void testAnAlarmNotesType() {
  struct {
    const char *before, *note, *after;
  } const cases[] = {
      {"digital", "{\"st\":\"currentLoop\"}", "currentLoop"}, {"currentLoop", "{\"st\":\"digital\"}", "digital"},
      {"", "{\"st\":\"analog\"}", "analog"},                  {"digital", "{\"st\":\"rpm\"}", "pulse"},
      {"digital", "{\"y\":\"clear\"}", "digital"},            {"analog", "{\"st\":\"\"}", "analog"},
      {"analog", "{\"st\":7}", "analog"},                      {"digital", "{\"st\":\"digital\"}", "digital"},
  };
  for (const auto &c : cases) {
    SensorRecord rec;
    memset(&rec, 0, sizeof(rec));
    strlcpy(rec.sensorType, c.before, sizeof(rec.sensorType));
    JsonDocument doc;
    CHECK(deserializeJson(doc, c.note) == DeserializationError::Ok);
    takeNoteType(&rec, doc);
    CHECK(strcmp(rec.sensorType, c.after) == 0);
  }
}

// What the file holds of both: nothing for a record that has neither
static void testFile() {
  start();
  gNow = T0 + 30.0;
  const std::string json = "{\"_sv\":2,\"p\":0,\"m\":true,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[" +
                           sensorEntry(1, T0 - 60.0) + "]}";
  report(json.c_str(), T0 + 0.75);
  saveSensorRegistry();
  JsonDocument file;
  CHECK(deserializeJson(file, gFile) == DeserializationError::Ok);
  int seen = 0;
  for (JsonObject obj : file.as<JsonArray>()) {
    if (obj["k"] == 1) {
      CHECK(obj["up"].isNull() && obj["as"].isNull());
      ++seen;
    } else if (obj["k"] == 2) {
      CHECK(obj["up"] == true && obj["as"].as<uint32_t>() == (uint32_t)T0);
      ++seen;
    }
  }
  CHECK(seen == 2);
  // A report of before one that has been taken does not turn the time back
  const std::string before = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"alarms\":[{\"k\":2,\"hi\":true}],\"sensors\":[]}";
  report(before.c_str(), T0 - DAY);
  CHECK(sensor(2)->alarmSeenEpoch == T0);  // in whole seconds
  // A report without a time goes by the server's clock
  gNow = T0 + DAY;
  report(before.c_str(), 0.0);
  CHECK(sensor(2)->alarmSeenEpoch == T0 + DAY);
}

int main() {
  testRestartBetweenParts();
  testDuplicateInFile();
  testStandingAlarmKeepsItsRecord();
  testMadeWithAnOldReading();
  testAlarmWithoutReports();
  testConfigurationNotTakenYet();
  testAnAlarmThatAReportEnds();
  testTheSaveAfterALongSilence();
  testAnAlarmOfASensorThatIsGone();
  testTheTypeBeforeTheConfigurationIsTaken();
  testOnlyAStandingAlarm();
  testFullRegistry();
  testDisplayNumberInReports();
  testNamesInReports();
  testFullRegistryAndTheListsOrder();
  testWhatTheRecordHoldsWithoutANote();
  testAFloatThatIsNamedLater();
  testTheSameReportDaysLater();
  testAListOfDaysAgo();
  testTimesThatCannotBe();
  testCurrents();
  testStuckAlarm();
  testAnAlarmNotesType();
  testFile();
  if (gFailures) {
    printf("digital_display (daily alarms): %lu of %lu checks FAILED\n", gFailures, gChecks);
    return 1;
  }
  printf("digital_display (daily alarms): all %lu checks passed\n", gChecks);
  return 0;
}
