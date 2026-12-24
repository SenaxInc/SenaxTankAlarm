// Host tests for what the server tells its History page of each sensor's type and unit (see
// README.md).
//
// /api/history listed each sensor's readings with its site and label and nothing of what the
// readings measure, and the History page showed every one as a tank's level in feet and inches: a
// wellhead's 32.9 psi as 2' 8.9". sendHistoryJson() now asks addHistorySensorDisplay() for each
// sensor's object type ("objectType") and measurement unit ("measurementUnit"), which resolves
// them as sendSensorJson() and sendClientDataJson() do for the dashboard: the operator's
// configuration first (the client's cached config, by the sensor's number), then what the client
// last reported (its sensor record). A key is left out when neither says.
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder (addHistorySensorDisplay() with what it calls: the lookups of a sensor's
// record and of a client's config, and the reading of that config). That sendHistoryJson() calls
// it for each sensor is held by history_page_test.js, which reads the call out of the sketch.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include <ArduinoJson.h>

#include "Arduino.h"  // the suite's stub: F() and a Serial that keeps what is printed

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

#define CHECK_TEXT(actual, expected)                                                        \
  do {                                                                                      \
    ++checks;                                                                               \
    const std::string got = (actual);                                                       \
    if (got != (expected)) {                                                                \
      ++failures;                                                                           \
      fprintf(stderr, "%s:%d: got %s, expected %s\n", __FILE__, __LINE__, got.c_str(),     \
              std::string(expected).c_str());                                               \
    }                                                                                       \
  } while (0)

// strlcpy() is not in every PC's C library.
static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = strlen(src);
  if (size > 0) {
    const size_t copied = (length < size - 1) ? length : size - 1;
    memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}

namespace server {

// The fields of the sketch's SensorRecord that the lifted code reads, with the sketch's sizes
// (the structs are not lifted: the test fails to build when the lifted code comes to use a field
// they do not have).
struct SensorRecord {
  char clientUid[48];
  char site[32];
  char label[24];
  uint8_t sensorIndex;
  char objectType[16];
  char sensorType[16];
  char measurementUnit[8];
};

// As in the server sketch.
#define CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX 4096
struct ClientConfigSnapshot {
  char uid[48];
  char site[32];
  char payload[CLIENT_CONFIG_SNAPSHOT_PAYLOAD_MAX];
  bool pendingDispatch;
  char configVersion[16];
  double lastAckEpoch;
  char lastAckStatus[16];
  uint8_t dispatchAttempts;
  double lastDispatchEpoch;
};

struct ConfiguredSensorDisplay {
  char name[24];
  uint8_t userNumber;
  char monitorType[16];
  char measurementUnit[8];
  char contents[24];
  bool found;
};

#include <history_units_common.inc>  // MAX_SENSOR_RECORDS, out of TankAlarm_Common.h
#define strlcpy hostStrlcpy
#include <history_units_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

// As the sketch asserts beside the table.
static_assert(SENSOR_HASH_TABLE_SIZE >= 2 * MAX_SENSOR_RECORDS, "the sensors' hash table is too small");

}  // namespace server

using namespace server;

// ---------------------------------------------------------------------------------------------
// Set-up
// ---------------------------------------------------------------------------------------------

static void reset() {
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  gSensorRecordCount = 0;
  initSensorHashTable();
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  gClientConfigCount = 0;
  Serial.printed.clear();
}

// A sensor as the server keeps it once its client has reported: what the client last said its
// readings are of.
static SensorRecord &reported(const char *uid, uint8_t sensorIndex, const char *objectType, const char *unit) {
  SensorRecord &rec = gSensorRecords[gSensorRecordCount];
  memset(&rec, 0, sizeof(rec));
  hostStrlcpy(rec.clientUid, uid, sizeof(rec.clientUid));
  rec.sensorIndex = sensorIndex;
  hostStrlcpy(rec.objectType, objectType, sizeof(rec.objectType));
  hostStrlcpy(rec.measurementUnit, unit, sizeof(rec.measurementUnit));
  insertSensorIntoHash(gSensorRecordCount++);
  return rec;
}

// The config the server holds for a client (what the operator saved on the Client Configuration
// page), as cacheClientConfigFromBuffer() leaves it.
static ClientConfigSnapshot &configured(const char *uid, const char *payload) {
  ClientConfigSnapshot &snap = gClientConfigs[gClientConfigCount++];
  memset(&snap, 0, sizeof(snap));
  hostStrlcpy(snap.uid, uid, sizeof(snap.uid));
  hostStrlcpy(snap.payload, payload, sizeof(snap.payload));
  return snap;
}

// A sensor's entry of /api/history as sendHistoryJson() makes it: the keys before the call (one
// stands for them here), the call, the keys after it.
static std::string entry(const char *uid, uint8_t sensorIndex) {
  JsonDocument doc;
  JsonObject sensorObj = doc["sensors"].to<JsonArray>().add<JsonObject>();
  sensorObj["label"] = "Sensor";
  addHistorySensorDisplay(sensorObj, uid, sensorIndex);
  sensorObj["heightInches"] = 120;
  std::string text;
  serializeJson(sensorObj, text);
  return text;
}

static std::string with(const char *keys) {
  return std::string("{\"label\":\"Sensor\",") + keys + "\"heightInches\":120}";
}

static const char *const WELLSITE = "dev:860000000000001";
static const char *const YARD = "dev:860000000000002";

// ---------------------------------------------------------------------------------------------
// What the client reported, with no config held
// ---------------------------------------------------------------------------------------------

static void testReported() {
  reset();
  reported(WELLSITE, 1, "gas", "psi");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));

  reset();
  reported(YARD, 1, "tank", "inches");
  CHECK_TEXT(entry(YARD, 1), with("\"objectType\":\"tank\",\"measurementUnit\":\"inches\","));

  // What a record does not say is left out, each key by itself.
  reset();
  reported(YARD, 1, "", "");
  CHECK_TEXT(entry(YARD, 1), with(""));
  reset();
  reported(YARD, 1, "gas", "");
  CHECK_TEXT(entry(YARD, 1), with("\"objectType\":\"gas\","));
  reset();
  reported(YARD, 1, "", "rpm");
  CHECK_TEXT(entry(YARD, 1), with("\"measurementUnit\":\"rpm\","));

  // A sensor with history and no record (and no config): neither key, and the entry is whole.
  reset();
  CHECK_TEXT(entry(WELLSITE, 1), with(""));
  CHECK(Serial.printed.empty());
}

// ---------------------------------------------------------------------------------------------
// The operator's configuration comes first
// ---------------------------------------------------------------------------------------------

static const char *const WELLHEAD_CONFIG =
    "{\"site\":\"Wellsite\",\"sensors\":[{\"number\":1,\"name\":\"Wellhead\",\"monitorType\":\"gas\","
    "\"measurementUnit\":\"psi\",\"contents\":\"\"}]}";

static void testConfigured() {
  // A client keeps reporting its factory defaults (a tank, in inches) until it applies the
  // configuration: the page is told what the operator configured, as the dashboard is.
  reset();
  reported(WELLSITE, 1, "tank", "inches");
  configured(WELLSITE, WELLHEAD_CONFIG);
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));

  // The config alone, for a sensor whose record is gone.
  reset();
  configured(WELLSITE, WELLHEAD_CONFIG);
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));

  // Each of the two by itself: what the config leaves open, the client's report fills.
  reset();
  reported(WELLSITE, 1, "tank", "psi");
  configured(WELLSITE, "{\"sensors\":[{\"number\":1,\"monitorType\":\"gas\"}]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));
  reset();
  reported(WELLSITE, 1, "gas", "inches");
  configured(WELLSITE, "{\"sensors\":[{\"number\":1,\"measurementUnit\":\"psi\"}]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));
  reset();
  reported(WELLSITE, 1, "gas", "psi");
  configured(WELLSITE, "{\"sensors\":[{\"number\":1,\"monitorType\":\"\",\"measurementUnit\":\"\"}]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));

  // A config that names other sensors, or none, says nothing of this one.
  reset();
  reported(WELLSITE, 1, "gas", "psi");
  configured(WELLSITE, "{\"sensors\":[{\"number\":2,\"monitorType\":\"tank\",\"measurementUnit\":\"inches\"}]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));
  reset();
  reported(WELLSITE, 1, "gas", "psi");
  configured(WELLSITE, "{\"sensors\":[{\"monitorType\":\"tank\",\"measurementUnit\":\"inches\"}]}");  // no number
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));
  reset();
  reported(WELLSITE, 1, "gas", "psi");
  configured(WELLSITE, "{\"site\":\"Wellsite\",\"sensors\":[]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));

  // A config that cannot be read says nothing: the client's report stands.
  static const char *const UNREADABLE[] = {"", "{\"sensors\":[{\"number\":1,\"monitorType\":\"tank\"",
                                           "not json", "{\"sensors\":5}", "[1,2,3]", "{}"};
  for (const char *payload : UNREADABLE) {
    reset();
    reported(WELLSITE, 1, "gas", "psi");
    configured(WELLSITE, payload);
    CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\","));
  }

  // A unit is at most 7 characters and a type at most 15, as the server keeps them: the page is
  // given no more than that of whatever was typed.
  reset();
  configured(WELLSITE, "{\"sensors\":[{\"number\":1,\"monitorType\":\"a-type-of-twenty-char\","
                    "\"measurementUnit\":\"kilopascals\"}]}");
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"a-type-of-twent\",\"measurementUnit\":\"kilopas\","));
  CHECK(Serial.printed.empty());
}

// ---------------------------------------------------------------------------------------------
// Each sensor its own
// ---------------------------------------------------------------------------------------------

static void testEachItsOwn() {
  reset();
  reported(YARD, 1, "tank", "inches");
  reported(YARD, 2, "gas", "psi");
  reported(YARD, 3, "rpm", "rpm");
  reported(WELLSITE, 1, "flow", "gpm");
  reported(WELLSITE, 2, "tank", "inches");
  // The yard's config names its sensors 2 and 3 anew; Wellsite has none.
  configured(YARD, "{\"sensors\":[{\"number\":3,\"monitorType\":\"flow\",\"measurementUnit\":\"gpm\"},"
                   "{\"number\":2,\"monitorType\":\"gas\",\"measurementUnit\":\"bar\"}]}");
  CHECK_TEXT(entry(YARD, 1), with("\"objectType\":\"tank\",\"measurementUnit\":\"inches\","));
  CHECK_TEXT(entry(YARD, 2), with("\"objectType\":\"gas\",\"measurementUnit\":\"bar\","));
  CHECK_TEXT(entry(YARD, 3), with("\"objectType\":\"flow\",\"measurementUnit\":\"gpm\","));
  CHECK_TEXT(entry(WELLSITE, 1), with("\"objectType\":\"flow\",\"measurementUnit\":\"gpm\","));
  CHECK_TEXT(entry(WELLSITE, 2), with("\"objectType\":\"tank\",\"measurementUnit\":\"inches\","));
  CHECK_TEXT(entry(WELLSITE, 3), with(""));
  CHECK_TEXT(entry("dev:unknown", 1), with(""));

  // A full table of sensors: each is still found, the last one too.
  reset();
  char uid[48];
  for (int i = 0; i < MAX_SENSOR_RECORDS; i++) {
    snprintf(uid, sizeof(uid), "dev:%015d", i / 8);
    reported(uid, (uint8_t)(1 + i % 8), (i % 2) ? "gas" : "tank", (i % 2) ? "psi" : "inches");
  }
  for (int i = 0; i < MAX_SENSOR_RECORDS; i++) {
    snprintf(uid, sizeof(uid), "dev:%015d", i / 8);
    CHECK_TEXT(entry(uid, (uint8_t)(1 + i % 8)),
               (i % 2) ? with("\"objectType\":\"gas\",\"measurementUnit\":\"psi\",")
                       : with("\"objectType\":\"tank\",\"measurementUnit\":\"inches\","));
  }
  CHECK(Serial.printed.empty());
}

// ---------------------------------------------------------------------------------------------
// The document keeps its own copies
// ---------------------------------------------------------------------------------------------

// sendHistoryJson() serializes the document after every sensor is added: the strings in it must
// not be the function's own (its ConfiguredSensorDisplay is gone by then), and a record that
// changes meanwhile must not change an entry already made.
static void testCopies() {
  reset();
  SensorRecord &rec = reported(WELLSITE, 1, "gas", "psi");
  JsonDocument doc;
  JsonObject fromRecord = doc["sensors"].to<JsonArray>().add<JsonObject>();
  addHistorySensorDisplay(fromRecord, WELLSITE, 1);
  hostStrlcpy(rec.objectType, "tank", sizeof(rec.objectType));
  hostStrlcpy(rec.measurementUnit, "inches", sizeof(rec.measurementUnit));

  ClientConfigSnapshot &snap = configured(YARD, "{\"sensors\":[{\"number\":4,\"monitorType\":\"rpm\","
                                                "\"measurementUnit\":\"rpm\"}]}");
  JsonObject fromConfig = doc["sensors"].add<JsonObject>();
  addHistorySensorDisplay(fromConfig, YARD, 4);
  memset(snap.payload, 'x', sizeof(snap.payload) - 1);

  // Stack that the calls above used is written over before the document is read.
  char scribble[4096];
  memset(scribble, '#', sizeof(scribble));
  CHECK(scribble[sizeof(scribble) - 1] == '#');

  std::string text;
  serializeJson(doc, text);
  CHECK_TEXT(text, "{\"sensors\":[{\"objectType\":\"gas\",\"measurementUnit\":\"psi\"},"
                   "{\"objectType\":\"rpm\",\"measurementUnit\":\"rpm\"}]}");
}

int main() {
  testReported();
  testConfigured();
  testEachItsOwn();
  testCopies();
  if (failures) {
    fprintf(stderr, "history_units: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("history_units: all %d checks passed\n", checks);
  return 0;
}
