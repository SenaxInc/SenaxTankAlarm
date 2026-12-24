// What a daily report's list of latched alarms does to the server's sensor registry, over days,
// restarts and a full registry.
//
// A daily report comes in parts. Part 0 lists the alarms that are latched on the client ("alarms"),
// also those of sensors that its "sensors" leave out: one with "daily" off, one that goes in a
// later part. The server makes a record for an alarm that it does not know of.
// - Such a record has no reading yet. Where the part brings none for the sensor, the record holds
//   the report's time until the reading comes, and the reading's own time then takes its place,
//   although it is the older one. That has to hold also when the server restarts in between.
// - A sensor that is not in the report's "sensors" can send nothing for days while its alarm
//   stands. Its record is not a stale one: the report says every day that the alarm is there. The
//   prune of orphaned sensors and the registry's eviction go by that as well.
//
// The code under test is the sketch's own: lift_daily.py copies the two parts of handleDaily(), and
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
#include "TankAlarm_SensorName.h"  // a note's sensor number and Display Number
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
static bool posix_write_file(const char *path, const char *data, size_t len) {
  CHECK(strcmp(path, "/fs/sensor_registry.json") == 0);
  gFile.assign(data, len);
  return true;
}

// Of a client's own record the sweep reads and writes these alone
struct ClientMetadata {
  char clientUid[48];
  bool staleAlertSent;
  bool staleDeletionPending;
};

static void addServerSerialLog(const char *, const char *, const char *) {}
static void logTransmission(const char *, const char *, const char *, const char *, const char *) {}
static void serialPrintUntrusted(const char *) {}
static void clearAlarmEvent(const char *, uint8_t) {}
static void configSensorAndTriggerFor(const char *, uint8_t, char *sensorOut, size_t, char *triggerOut, size_t) {
  sensorOut[0] = '\0';  // the server has no configuration of this client
  triggerOut[0] = '\0';
}
static float resolveLevel(const char *, uint8_t, const char *, JsonObjectConst src) { return src["lvl"] | 0.0f; }
static void recordTelemetrySnapshot(const char *, const char *, uint8_t, float, float, float, double) {}
static int gOrphanSearches = 0;  // how often the sweep went on to look for orphans
static void pruneOrphanedSensorRecords(const char *) { ++gOrphanSearches; }  // by the configuration: none
static uint8_t gTexts = 0;
static uint8_t sendServerSmsAlert(const char *) { return ++gTexts; }
static void archiveClientToFtp(const char *) {}
static void removeClientData(const char *) {}
static void saveClientMetadataCache() {}
static bool flashMetadataSaveDue() { return false; }

#include <daily_alarms_blocks.inc>  // the #defines and struct SensorRecord
static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created = nullptr);
#include <daily_alarms_lifted.inc>  // the registry's variables and functions, the sweep and the prune
#include <daily_alarms_parts.inc>   // takeAlarmList(), takeReadings()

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
  gOrphanSearches = 0;
  gFile.clear();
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
    snprintf(pending, sizeof(pending), "{\"c\":\"%s\",\"k\":2,\"s\":\"Silas\",\"n\":\"\",\"l\":0,\"a\":true,\"at\":\"high\","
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
    // The alarm is over, and its clearing note was lost: the report no longer lists it. From then
    // on the record is kept by the sensor's own notes alone, and there has been none for 15 days.
    gNow = T0 + 12 * DAY + 30.0;
    const std::string json = "{\"_sv\":2,\"p\":0,\"s\":\"Silas\",\"sensors\":[" + sensorEntry(1, T0 + 12 * DAY - 60.0) + "]}";
    report(json.c_str(), T0 + 12 * DAY);
    CHECK(sensor(2) != nullptr && !sensor(2)->alarmActive);
    checkStaleClients();
    CHECK(sensor(2) == nullptr && sensor(1) != nullptr && gSensorRecordCount == 1);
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
  // The alarm's time does not keep the record of a sensor that is not in alarm
  SensorRecord rec;
  memset(&rec, 0, sizeof(rec));
  rec.lastUpdateEpoch = T0;
  rec.alarmSeenEpoch = T0 + DAY;
  CHECK(sensorHeardEpoch(rec) == T0);
  rec.alarmActive = true;
  CHECK(sensorHeardEpoch(rec) == T0 + DAY);
  rec.lastUpdateEpoch = T0 + 2 * DAY;
  CHECK(sensorHeardEpoch(rec) == T0 + 2 * DAY);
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
  CHECK(sensor(2)->alarmSeenEpoch == T0 + 0.75);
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
  testFullRegistry();
  testDisplayNumberInReports();
  testFile();
  if (gFailures) {
    printf("digital_display (daily alarms): %lu of %lu checks FAILED\n", gFailures, gChecks);
    return 1;
  }
  printf("digital_display (daily alarms): all %lu checks passed\n", gChecks);
  return 0;
}
