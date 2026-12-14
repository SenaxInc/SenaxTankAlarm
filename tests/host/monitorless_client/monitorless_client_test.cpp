// Host tests for a client without monitors on the server (see README.md).
//
// A client with no monitor configured sends no reading. It checks in instead: at boot and every
// 6 hours it sends a note to the telemetry file that names no sensor, "mc" 0 and no "k"
// (sendRegistration() in the client sketch). Since #313-1a (v2.2.11) the server dropped every
// telemetry note without "k", so it never heard such a client: the pages showed it as awaiting its
// first report for good, and the site page made up a sensor for it. Now handleTelemetry()
// takes that note first (takeRegistrationNote()): from a client the server knows, it keeps the
// firmware version and the time the client was heard, and makes no sensor record. The entry of
// /api/clients for a client known only from its config carries that time ("lh", the later of it
// and the last config ACK, which a restart keeps), the number of monitors its config gives it
// ("cm"), and the metadata a client with readings gets (addConfigOnlyClientFields()).
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder. What it calls is faked here: the clock is what the test sets, the sensor
// records are a small table, and the rest counts its calls.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <utility>
#include <vector>

#include <ArduinoJson.h>

#include "Arduino.h"  // the suite's stub: F(), HEX, a Serial that keeps what is printed, millis()

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

static bool printed(const std::string &what) {
  return Serial.printed.find(what) != std::string::npos;
}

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

// As in the server sketch (the structs are not lifted: the test fails to build when the lifted
// code comes to use a field they do not have).
struct SensorRecord {
  char clientUid[48];
  char site[32];
  char label[24];
  char contents[24];
  uint8_t sensorIndex;
  uint8_t userNumber;
  float currentValue;
  float sensorMa;
  float sensorVoltage;
  char sensorFault[16];
  char objectType[16];
  char sensorType[16];
  char measurementUnit[8];
  bool alarmActive;
  char alarmType[24];
  double lastUpdateEpoch;
  double firstSeenEpoch;
  float previousValue;
  double previousLevelEpoch;
  double lastSmsAlertEpoch;
  uint8_t smsAlertsInLastHour;
  double smsAlertTimestamps[10];
  double reminderSnoozeEpoch;
  double fileUpdateEpoch;
};

struct ClientMetadata {
  char clientUid[48];
  float vinVoltage;
  double vinVoltageEpoch;
  float latitude;
  float longitude;
  double locationEpoch;
  char nwsGridOffice[4];
  uint16_t nwsGridX;
  uint16_t nwsGridY;
  bool nwsGridValid;
  float cachedTemperatureF;
  double tempCacheEpoch;
  char firmwareVersion[16];
  char expectedFirmwareVersion[16];
  char otaState[16];
  char otaDetail[48];
  double otaStateEpoch;
  uint8_t otaAttempts;
  bool staleAlertSent;
  bool staleDeletionPending;
  char lastSystemAlarmType[16];
  double lastSystemAlarmEpoch;
  double lastSystemSmsEpoch;
  int8_t signalBars;
  int16_t signalRssi;
  int16_t signalRsrp;
  int16_t signalRsrq;
  char signalRat[8];
  double signalEpoch;
  double dailyReportEpoch;
  uint8_t dailyPartsReceived;
  bool dailyComplete;
  uint8_t dailyExpectedParts;
  double updateRequestedEpoch;
  double lastHeardEpoch;
  bool solarTelemetrySeen;
  bool solarInitOk;
  bool solarCommOk;
  bool solarLastPollOk;
  bool solarSetpointsOk;
  bool solarEverOk;
  bool solarImplausible;
  char solarErrTag[8];
  uint16_t solarLastResMs;
  uint16_t solarLastMaddr;
  uint32_t solarLastOkAgoS;
  double solarTelemetryEpoch;
};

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

static double hostNow = 1780000000.0;
static double currentEpoch() { return hostNow; }

// What the lifted code calls, counted.
static std::vector<std::string> serverLog;  // addServerSerialLog()
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  serverLog.push_back(std::string(level) + " " + source + ": " + message);
}
struct Reconciled {
  std::string uid;
  double now;
};
static std::vector<Reconciled> reconciled;  // reconcileClientOta(): each note a client is known by
static void reconcileClientOta(ClientMetadata *meta, double now) {
  reconciled.push_back(Reconciled{meta->clientUid, now});
}

// The sensor records, as far as handleTelemetry() goes with them: a note with a sensor makes one.
static SensorRecord records[4];
static int recordCount = 0;
static int upserts = 0;
static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex) {
  ++upserts;
  for (int i = 0; i < recordCount; ++i) {
    if (strcmp(records[i].clientUid, clientUid) == 0 && records[i].sensorIndex == sensorIndex) {
      return &records[i];
    }
  }
  if (recordCount >= 4) {
    return nullptr;
  }
  SensorRecord *rec = &records[recordCount++];
  memset(rec, 0, sizeof(*rec));
  hostStrlcpy(rec->clientUid, clientUid, sizeof(rec->clientUid));
  rec->sensorIndex = sensorIndex;
  return rec;
}
static float resolveLevel(const char *, uint8_t, const char *, JsonObjectConst src) { return src["l"] | 0.0f; }
static int telemetrySnapshots = 0;  // recordTelemetrySnapshot(): a reading kept in the history
static void recordTelemetrySnapshot(const char *, const char *, uint8_t, float, float, float, double) {
  ++telemetrySnapshots;
}
static void clearAlarmEvent(const char *, uint8_t) {}
static bool warmVinOnReadingDay(double, double, double) { return true; }
static bool warmSameUtcDayWithin(double, double, double) { return true; }
static int compareFirmwareVersions(const char *, const char *) { return 1; }

#define strlcpy hostStrlcpy
#include <monitorless_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

}  // namespace server

using namespace server;

// ---------------------------------------------------------------------------------------------
// Set-up
// ---------------------------------------------------------------------------------------------

static void reset() {
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  gClientConfigCount = 0;
  memset(records, 0, sizeof(records));
  recordCount = 0;
  upserts = 0;
  telemetrySnapshots = 0;
  reconciled.clear();
  serverLog.clear();
  gClientMetadataDirty = false;
  gSensorRegistryDirty = false;
  Serial.printed.clear();
  hostNow = 1780000000.0;
}

// A client the server holds a config for, as cacheClientConfigFromBuffer() and a config ACK
// leave it.
static ClientConfigSnapshot &configure(const char *uid, const char *payload, double lastAckEpoch = 0.0) {
  ClientConfigSnapshot &snap = gClientConfigs[gClientConfigCount++];
  memset(&snap, 0, sizeof(snap));
  hostStrlcpy(snap.uid, uid, sizeof(snap.uid));
  hostStrlcpy(snap.site, "North Pad", sizeof(snap.site));
  hostStrlcpy(snap.payload, payload, sizeof(snap.payload));
  snap.lastAckEpoch = lastAckEpoch;
  return snap;
}

static const char *const NO_MONITORS = "{\"site\":\"North Pad\",\"deviceLabel\":\"Solar\",\"sensors\":[]}";
static const char *const TWO_MONITORS =
    "{\"site\":\"North Pad\",\"sensors\":[{\"number\":1,\"monitorType\":\"tank\"},"
    "{\"number\":2,\"monitorType\":\"gas\"}]}";

// A note as processNotefile() hands it on: the body, and the time the Notecard gives it.
static void note(const char *body, double epoch) {
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok) {
    fprintf(stderr, "bad note in the test: %s\n", body);
    exit(2);
  }
  handleTelemetry(doc, epoch);
}

// The client's check-in note, as sendRegistration() writes it.
static void registration(const char *uid, const char *reason, double epoch, const char *fv = "2.3.1") {
  JsonDocument doc;
  doc["c"] = uid;
  doc["s"] = "North Pad";
  doc["r"] = reason;
  doc["t"] = epoch;
  doc["mc"] = 0;
  if (fv) {
    doc["fv"] = fv;
  }
  handleTelemetry(doc, epoch);
}

// The entry /api/clients gives a client known only from its config, as sendClientDataJson()
// starts it and addConfigOnlyClientFields() fills it, written out.
static std::string configOnlyEntry(const ClientConfigSnapshot &snap) {
  JsonDocument doc;
  JsonObject clientObj = doc.to<JsonObject>();
  clientObj["c"] = snap.uid;
  addConfigOnlyClientFields(clientObj, snap);
  std::string text;
  serializeJson(doc, text);
  return text;
}

static bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

// ---------------------------------------------------------------------------------------------
// The check-in note
// ---------------------------------------------------------------------------------------------

static void testCheckInOfAConfiguredClient() {
  reset();
  configure("dev:solar1", NO_MONITORS);
  const double t1 = 1780000100.0;
  registration("dev:solar1", "boot", t1);

  CHECK(upserts == 0);  // no sensor record
  CHECK(recordCount == 0);
  CHECK(!gSensorRegistryDirty);
  CHECK(!printed("Telemetry dropped"));
  ClientMetadata *meta = findClientMetadata("dev:solar1");
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(strcmp(meta->firmwareVersion, "2.3.1") == 0);
  CHECK(meta->lastHeardEpoch == t1);
  CHECK(gClientMetadataDirty);  // a new client's firmware is saved, as before for a reading
  CHECK(reconciled.size() == 1 && reconciled[0].uid == "dev:solar1" && reconciled[0].now == t1);
}

static void testHeardTimeIsTheLatestNotesTime() {
  reset();
  configure("dev:solar1", NO_MONITORS);
  const double t1 = 1780000100.0, t2 = t1 + 6 * 3600.0;
  registration("dev:solar1", "boot", t1);
  gClientMetadataDirty = false;

  registration("dev:solar1", "heartbeat", t2);
  ClientMetadata *meta = findClientMetadata("dev:solar1");
  CHECK(meta && meta->lastHeardEpoch == t2);
  CHECK(!gClientMetadataDirty);  // the heard time is kept in RAM alone: nothing to save

  // A note that comes late (one the client sent while it was out of reach) leaves the time.
  registration("dev:solar1", "heartbeat", t1 + 60.0);
  CHECK(meta && meta->lastHeardEpoch == t2);

  // A note without the Notecard's time is taken as heard now.
  hostNow = t2 + 600.0;
  registration("dev:solar1", "heartbeat", 0.0);
  CHECK(meta && meta->lastHeardEpoch == t2 + 600.0);
  CHECK(!reconciled.empty() && reconciled.back().now == t2 + 600.0);

  // A new firmware version is saved, as from any note.
  gClientMetadataDirty = false;
  registration("dev:solar1", "boot", t2 + 700.0, "2.3.2");
  CHECK(meta && strcmp(meta->firmwareVersion, "2.3.2") == 0);
  CHECK(gClientMetadataDirty);
  CHECK(upserts == 0);
}

static void testCheckInOfADeviceTheServerDoesNotKnow() {
  reset();
  configure("dev:solar1", NO_MONITORS);
  registration("dev:stranger", "boot", 1780000100.0);

  CHECK(findClientMetadata("dev:stranger") == nullptr);  // no metadata slot, as before
  CHECK(gClientMetadataCount == 0);
  CHECK(!gClientMetadataDirty);
  CHECK(upserts == 0);
  CHECK(reconciled.empty());
  CHECK(printed("Registration note dropped"));

  // Nor one without a client id.
  Serial.printed.clear();
  note("{\"s\":\"North Pad\",\"r\":\"boot\",\"mc\":0,\"fv\":\"2.3.1\"}", 1780000200.0);
  CHECK(gClientMetadataCount == 0);
  CHECK(upserts == 0);
}

static void testCheckInOfAClientKnownByItsMetadata() {
  // A client the server has heard from before, whose config it does not hold (one whose
  // readings came before any config was made for it, or whose config was lost).
  reset();
  ClientMetadata *meta = findOrCreateClientMetadata("dev:old1");
  CHECK(meta != nullptr);
  if (!meta) return;
  gClientMetadataDirty = false;
  registration("dev:old1", "heartbeat", 1780000300.0);
  CHECK(meta->lastHeardEpoch == 1780000300.0);
  CHECK(strcmp(meta->firmwareVersion, "2.3.1") == 0);
  CHECK(upserts == 0);
}

static void testNotesThatAreNotCheckIns() {
  reset();
  configure("dev:tank1", TWO_MONITORS);
  const double t = 1780000400.0;

  // A reading: a sensor record, and the client is heard by it too.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":1,\"l\":42.5,\"fv\":\"2.3.1\"}", t);
  CHECK(upserts == 1 && recordCount == 1);
  CHECK(recordCount == 1 && records[0].sensorIndex == 1 && records[0].currentValue == 42.5f);
  CHECK(telemetrySnapshots == 1);
  ClientMetadata *meta = findClientMetadata("dev:tank1");
  CHECK(meta && meta->lastHeardEpoch == t);

  // "mc" 0 with a sensor is a reading, not a check-in.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":2,\"mc\":0,\"l\":3.0,\"fv\":\"2.3.1\"}", t + 60.0);
  CHECK(upserts == 2 && recordCount == 2);
  CHECK(meta && meta->lastHeardEpoch == t + 60.0);

  // A note with no sensor that is no check-in is dropped, as before.
  Serial.printed.clear();
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"l\":3.0}", t + 120.0);
  CHECK(printed("Telemetry dropped: missing/invalid sensor index k"));
  CHECK(upserts == 2);
  CHECK(meta && meta->lastHeardEpoch == t + 60.0);

  // Nor are a number of monitors other than 0, or one that is not a number, a check-in.
  Serial.printed.clear();
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":2,\"fv\":\"2.3.1\"}", t + 180.0);
  CHECK(printed("Telemetry dropped"));
  Serial.printed.clear();
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":\"0\",\"fv\":\"2.3.1\"}", t + 240.0);
  CHECK(printed("Telemetry dropped"));
  CHECK(upserts == 2);
  CHECK(meta && meta->lastHeardEpoch == t + 60.0);
}

// ---------------------------------------------------------------------------------------------
// The entry of a client known only from its config
// ---------------------------------------------------------------------------------------------

static void testEntryOfAClientWithoutMonitors() {
  reset();
  ClientConfigSnapshot &snap = configure("dev:solar1", NO_MONITORS);

  // Before it is heard: no monitors, no time, no metadata.
  std::string entry = configOnlyEntry(snap);
  CHECK(entry == "{\"c\":\"dev:solar1\",\"cm\":0}");

  // Heard by its check-in: the time in whole seconds, and its firmware.
  registration("dev:solar1", "boot", 1780000123.0);
  entry = configOnlyEntry(snap);
  CHECK(entry == "{\"c\":\"dev:solar1\",\"fv\":\"2.3.1\",\"cm\":0,\"lh\":1780000123}");

  // The time of a note with a fraction of a second is written in whole seconds, as "u" is.
  registration("dev:solar1", "heartbeat", 1780021723.75);
  entry = configOnlyEntry(snap);
  CHECK(has(entry, "\"lh\":1780021723}"));
}

static void testEntryHeardByItsConfigAck() {
  // A config ACK is kept on flash (lastAckEpoch): after a restart, until the client checks in
  // again, the entry gives that time. The heard time from notes is not kept (lastHeardEpoch is
  // RAM only), and the later of the two is given.
  reset();
  ClientConfigSnapshot &snap = configure("dev:solar1", NO_MONITORS, 1780000500.0);
  CHECK(configOnlyEntry(snap) == "{\"c\":\"dev:solar1\",\"cm\":0,\"lh\":1780000500}");

  registration("dev:solar1", "heartbeat", 1780000400.0);  // before the ACK
  CHECK(has(configOnlyEntry(snap), "\"lh\":1780000500}"));
  registration("dev:solar1", "heartbeat", 1780009000.0);  // after it
  CHECK(has(configOnlyEntry(snap), "\"lh\":1780009000}"));

  // A restart: the metadata comes back from its file without the heard time.
  ClientMetadata *meta = findClientMetadata("dev:solar1");
  CHECK(meta != nullptr);
  if (meta) meta->lastHeardEpoch = 0.0;
  CHECK(configOnlyEntry(snap) == "{\"c\":\"dev:solar1\",\"fv\":\"2.3.1\",\"cm\":0,\"lh\":1780000500}");
}

static void testEntryMonitorCount() {
  reset();
  CHECK(configuredMonitorCount(NO_MONITORS) == 0);
  CHECK(configuredMonitorCount(TWO_MONITORS) == 2);
  // Not known: the client keeps the monitors it has when a config has no list.
  CHECK(configuredMonitorCount("{\"site\":\"North Pad\"}") == -1);
  CHECK(configuredMonitorCount("{\"site\":\"North Pad\",\"sensors\":{}}") == -1);
  CHECK(configuredMonitorCount("{\"site\":\"North Pad\",\"monitors\":[]}") == -1);  // a client's own name
  CHECK(configuredMonitorCount("{\"site\":\"North") == -1);
  CHECK(configuredMonitorCount("") == -1);
  CHECK(configuredMonitorCount(nullptr) == -1);

  ClientConfigSnapshot &two = configure("dev:tank1", TWO_MONITORS, 1780000500.0);
  CHECK(configOnlyEntry(two) == "{\"c\":\"dev:tank1\",\"cm\":2,\"lh\":1780000500}");
  ClientConfigSnapshot &unknown = configure("dev:tank2", "{\"site\":\"North Pad\"}");
  CHECK(configOnlyEntry(unknown) == "{\"c\":\"dev:tank2\"}");
  ClientConfigSnapshot &empty = configure("dev:tank3", "");
  CHECK(configOnlyEntry(empty) == "{\"c\":\"dev:tank3\"}");
}

// The metadata of a client with readings and of one known only from its config is written the
// same way, by one function: every field it had when it was written in sendClientDataJson().
static void testMetadataFields() {
  reset();
  CHECK(configOnlyEntry(configure("dev:none", NO_MONITORS)) == "{\"c\":\"dev:none\",\"cm\":0}");

  ClientMetadata *meta = findOrCreateClientMetadata("dev:full1");
  CHECK(meta != nullptr);
  if (!meta) return;
  meta->vinVoltage = 12.5f;
  meta->vinVoltageEpoch = hostNow - 3600.0;
  hostStrlcpy(meta->firmwareVersion, "2.3.1", sizeof(meta->firmwareVersion));
  hostStrlcpy(meta->otaState, "pending", sizeof(meta->otaState));
  hostStrlcpy(meta->expectedFirmwareVersion, "2.3.2", sizeof(meta->expectedFirmwareVersion));
  hostStrlcpy(meta->otaDetail, "staged", sizeof(meta->otaDetail));
  meta->staleDeletionPending = true;
  meta->updateRequestedEpoch = 1779990000.0;
  meta->signalBars = 3;
  meta->signalRssi = -71;
  meta->signalRsrp = -98;
  meta->signalRsrq = -11;
  hostStrlcpy(meta->signalRat, "lte", sizeof(meta->signalRat));
  meta->signalEpoch = 1779990100.0;
  meta->solarTelemetrySeen = true;
  meta->solarInitOk = true;
  meta->solarCommOk = true;
  meta->solarLastPollOk = false;
  meta->solarSetpointsOk = true;
  meta->solarEverOk = true;
  meta->solarImplausible = true;
  hostStrlcpy(meta->solarErrTag, "to", sizeof(meta->solarErrTag));
  meta->solarLastResMs = 120;
  meta->solarLastMaddr = 0x31;
  meta->solarLastOkAgoS = 400;
  meta->solarTelemetryEpoch = 1779990200.0;
  ClientConfigSnapshot &snap = configure("dev:full1", NO_MONITORS);
  // Its times are written as they always were, as doubles: ArduinoJson writes one of 10^7 or more
  // in exponent form, with nine digits after the point (1.7799964e9 is 1779996400; the pages read
  // either form). Only "lh" is written in whole seconds (addEpochSeconds()).
  const std::string expected =
      "{\"c\":\"dev:full1\",\"v\":12.5,\"ve\":1.7799964e9,\"fv\":\"2.3.1\",\"os\":\"pending\",\"efv\":\"2.3.2\","
      "\"od\":\"staged\",\"dp\":true,\"ureq\":1.77999e9,\"sig\":{\"bars\":3,\"rssi\":-71,\"rsrp\":-98,\"rsrq\":-11,"
      "\"rat\":\"lte\",\"epoch\":1.7799901e9},\"sol\":{\"init\":1,\"ok\":1,\"last\":0,\"spv\":1,\"ever\":1,\"impl\":1,"
      "\"err\":\"to\",\"resMs\":120,\"maddr\":49,\"lastOkS\":400,\"epoch\":1.7799902e9},\"cm\":0}";
  const std::string entry = configOnlyEntry(snap);
  CHECK(entry == expected);
  if (entry != expected) {
    fprintf(stderr, "  got      %s\n  expected %s\n", entry.c_str(), expected.c_str());
  }

  // A battery voltage older than 48 hours, or below 6 V (the Notecard's own 5 V rail), is left out.
  meta->vinVoltageEpoch = hostNow - 49 * 3600.0;
  CHECK(!has(configOnlyEntry(snap), "\"v\":"));
  meta->vinVoltageEpoch = hostNow - 3600.0;
  meta->vinVoltage = 5.1f;
  CHECK(!has(configOnlyEntry(snap), "\"v\":"));

  // Nothing from no metadata at all.
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  addClientMetadataFields(obj, nullptr);
  CHECK(obj.size() == 0);
}

int main() {
  testCheckInOfAConfiguredClient();
  testHeardTimeIsTheLatestNotesTime();
  testCheckInOfADeviceTheServerDoesNotKnow();
  testCheckInOfAClientKnownByItsMetadata();
  testNotesThatAreNotCheckIns();
  testEntryOfAClientWithoutMonitors();
  testEntryHeardByItsConfigAck();
  testEntryMonitorCount();
  testMetadataFields();

  printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
