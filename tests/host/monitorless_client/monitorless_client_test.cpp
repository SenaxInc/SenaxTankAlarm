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
// ("cm"), and the metadata a client with readings gets (addConfigOnlyClientFields()). The client's
// own alarms (solar, battery, power, ...) keep that time too: handleAlarm() keeps them on its
// metadata (noteClientHeard()) and returns before the code that keeps it for a reading or a
// sensor's alarm.
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder, and lift_starts.py the starts of handleTelemetry() and handleAlarm(),
// through the blocks that take a client's check-in and keep its own alarm (handleTelemetryStart()
// and handleAlarmStart()). The rest of each (a reading's sensor record; an alarm's text and email,
// and a sensor's alarm), which other branches change, is not run: a note that goes on past the
// check-in's block is counted here instead (telemetryGoesOn()). What the lifted code calls is
// faked here: the clock is what the test sets, and the rest counts its calls.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <utility>
#include <vector>

#include <ArduinoJson.h>
#include <TankAlarm_ChargerWatch.h>  // charger::Record, and whether it still owes a text or an email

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
  charger::Record solarCharger;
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

// The rest of handleTelemetry(), past the check-in's block (a reading's sensor record), is not run:
// each note that goes on to it is kept here, by the client id the start read, its time and its
// sensor ("k", -1 when it names none).
struct WentOn {
  std::string uid;
  double epoch;
  int sensor;
};
static std::vector<WentOn> wentOn;
static void telemetryGoesOn(const char *clientUid, JsonDocument &doc, double epoch) {
  wentOn.push_back(WentOn{clientUid, epoch, doc["k"] | -1});
}

// The outdoor temperature's store (NwsTemperature.h, tests/host/nws_temp): a client's entry that
// findOrCreateClientMetadata() gives to another client takes the first one's samples with it.
struct NwsTempStore {
  std::vector<std::string> forgotten;
};
static NwsTempStore gNwsTemp;
static bool gNwsTempDirty = false;
static bool nwsForgetClient(NwsTempStore &store, const char *uid) {
  store.forgotten.push_back(uid);
  return false;  // none of this suite's clients has samples
}

#include <monitorless_utils.inc>  // tankalarm_signalIsWeak(); made as the next
#define strlcpy hostStrlcpy
#include <monitorless_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#include <monitorless_starts.inc>  // made by lift_starts.py, there too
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
  wentOn.clear();
  reconciled.clear();
  serverLog.clear();
  gClientMetadataDirty = false;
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

// A note as processNotefile() hands it on: the body, and the time the Notecard gives it. note()
// is one of the telemetry file (to the start of handleTelemetry()), alarm() one of the alarm file
// (to the start of handleAlarm()).
static void parse(const char *body, JsonDocument &doc) {
  if (deserializeJson(doc, body) != DeserializationError::Ok) {
    fprintf(stderr, "bad note in the test: %s\n", body);
    exit(2);
  }
}
static void note(const char *body, double epoch) {
  JsonDocument doc;
  parse(body, doc);
  handleTelemetryStart(doc, epoch);
}
static void alarm(const char *body, double epoch) {
  JsonDocument doc;
  parse(body, doc);
  handleAlarmStart(doc, epoch);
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
  handleTelemetryStart(doc, epoch);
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

  CHECK(wentOn.empty());  // taken: it goes on to no sensor record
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
  CHECK(wentOn.empty());
}

static void testCheckInOfADeviceTheServerDoesNotKnow() {
  reset();
  configure("dev:solar1", NO_MONITORS);
  registration("dev:stranger", "boot", 1780000100.0);

  CHECK(findClientMetadata("dev:stranger") == nullptr);  // no metadata slot, as before
  CHECK(gClientMetadataCount == 0);
  CHECK(!gClientMetadataDirty);
  CHECK(wentOn.empty());  // taken all the same: dropped, as no reading
  CHECK(reconciled.empty());
  CHECK(printed("Registration note dropped"));

  // Nor one without a client id.
  Serial.printed.clear();
  note("{\"s\":\"North Pad\",\"r\":\"boot\",\"mc\":0,\"fv\":\"2.3.1\"}", 1780000200.0);
  CHECK(gClientMetadataCount == 0);
  CHECK(wentOn.empty());
  CHECK(printed("Registration note dropped"));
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
  CHECK(wentOn.empty());
}

static void testNotesThatAreNotCheckIns() {
  // Every other note goes on, untouched, to the rest of handleTelemetry() (a reading's sensor
  // record, which keeps the client's firmware and heard time by noteClientFirmwareAndReconcile();
  // a note without a sensor it drops, as before).
  reset();
  configure("dev:tank1", TWO_MONITORS);
  const double t = 1780000400.0;

  // A reading.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":1,\"l\":42.5,\"fv\":\"2.3.1\"}", t);
  CHECK(wentOn.size() == 1);
  CHECK(!wentOn.empty() && wentOn[0].uid == "dev:tank1" && wentOn[0].epoch == t && wentOn[0].sensor == 1);

  // "mc" 0 with a sensor is a reading, not a check-in.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":2,\"mc\":0,\"l\":3.5,\"fv\":\"2.3.1\"}", t + 60.0);
  CHECK(wentOn.size() == 2 && wentOn[1].sensor == 2 && wentOn[1].epoch == t + 60.0);
  // So is one with a sensor that is no number, or 0: the rest drops it.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":\"1\",\"mc\":0,\"fv\":\"2.3.1\"}", t + 90.0);
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":0,\"mc\":0,\"fv\":\"2.3.1\"}", t + 100.0);
  CHECK(wentOn.size() == 4);

  // A note with no sensor that is no check-in: no number of monitors, one other than 0, or one
  // that is not a whole number.
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"l\":3.5}", t + 120.0);
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":2,\"fv\":\"2.3.1\"}", t + 180.0);
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":\"0\",\"fv\":\"2.3.1\"}", t + 240.0);
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":0.5,\"fv\":\"2.3.1\"}", t + 300.0);
  note("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"mc\":null,\"fv\":\"2.3.1\"}", t + 360.0);
  CHECK(wentOn.size() == 9);
  CHECK(wentOn.size() == 9 && wentOn[4].sensor == -1 && wentOn[8].uid == "dev:tank1" && wentOn[8].epoch == t + 360.0);

  // The start keeps nothing for any of them: that is the rest's to do.
  CHECK(gClientMetadataCount == 0);
  CHECK(!gClientMetadataDirty);
  CHECK(reconciled.empty());
  CHECK(!printed("Registration note dropped"));

  // A check-in after them is taken, and goes no further.
  registration("dev:tank1", "heartbeat", t + 420.0);
  CHECK(wentOn.size() == 9);
  ClientMetadata *meta = findClientMetadata("dev:tank1");
  CHECK(meta && meta->lastHeardEpoch == t + 420.0);
}

static void testReadingsAreHeard() {
  // A reading, a sensor's alarm and a daily report keep the client's firmware and the time it was
  // heard by noteClientFirmwareAndReconcile(), past the starts run here, as before this change.
  reset();
  const double t = 1780000400.0;

  // With a firmware version, a client the server has not heard from gets a slot.
  noteClientFirmwareAndReconcile("dev:tank1", "2.3.1", t);
  ClientMetadata *meta = findClientMetadata("dev:tank1");
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(meta->lastHeardEpoch == t);
  CHECK(strcmp(meta->firmwareVersion, "2.3.1") == 0);
  CHECK(reconciled.size() == 1 && reconciled[0].now == t);

  // A late note leaves the time; one without the Notecard's time is heard now.
  noteClientFirmwareAndReconcile("dev:tank1", "2.3.1", t - 60.0);
  CHECK(meta->lastHeardEpoch == t);
  CHECK(reconciled.size() == 2 && reconciled[1].now == t - 60.0);
  hostNow = t + 600.0;
  noteClientFirmwareAndReconcile("dev:tank1", "2.3.1", 0.0);
  CHECK(meta->lastHeardEpoch == t + 600.0);

  // Without a firmware version: a client with a slot is heard, one without gets none.
  noteClientFirmwareAndReconcile("dev:tank1", "", t + 1200.0);
  CHECK(meta->lastHeardEpoch == t + 1200.0);
  CHECK(strcmp(meta->firmwareVersion, "2.3.1") == 0);
  noteClientFirmwareAndReconcile("dev:tank2", "", t + 1200.0);
  CHECK(findClientMetadata("dev:tank2") == nullptr);
  CHECK(gClientMetadataCount == 1);
}

// ---------------------------------------------------------------------------------------------
// Alarms
// ---------------------------------------------------------------------------------------------

// The client's own alarms name no sensor (handleAlarm()'s isSystemAlarm): they are kept on its
// metadata, and handleAlarm() returns before it looks for a sensor. For a client without monitors
// they are, with its check-ins, the notes it sends. (Their text and email, which come after, are
// not run here.)
static const char *const SYSTEM_ALARMS[] = {"solar", "battery", "power", "battery_failure", "solar_sunset",
                                            "i2c-error-rate"};

static void testSystemAlarmsAreHeard() {
  reset();
  ClientConfigSnapshot &snap = configure("dev:solar1", NO_MONITORS);
  ClientConfigSnapshot &other = configure("dev:solar2", NO_MONITORS);
  registration("dev:solar2", "boot", 1780000050.0);  // another client, heard first
  double t = 1780000100.0;
  for (const char *type : SYSTEM_ALARMS) {
    char body[160];
    snprintf(body, sizeof(body), "{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"%s\",\"fv\":\"2.3.1\"}", type);
    t += 600.0;
    alarm(body, t);
    ClientMetadata *meta = findClientMetadata("dev:solar1");
    CHECK(meta != nullptr);
    if (!meta) return;
    CHECK(strcmp(meta->lastSystemAlarmType, type) == 0);
    CHECK(meta->lastHeardEpoch == t);
  }
  CHECK(has(configOnlyEntry(snap), "\"cm\":0,\"lh\":1780003700}"));  // the last alarm's time
  CHECK(has(configOnlyEntry(other), "\"cm\":0,\"lh\":1780000050}"));  // by its own note alone
}

static void testSystemAlarmHeardTimeIsTheLatest() {
  reset();
  ClientConfigSnapshot &snap = configure("dev:solar1", NO_MONITORS);
  const double t1 = 1780000100.0, t2 = t1 + 3600.0;
  alarm("{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"power\",\"from\":\"NORMAL\",\"to\":\"ECO\",\"v\":12.1}",
        t2);
  ClientMetadata *meta = findClientMetadata("dev:solar1");
  CHECK(meta != nullptr);
  if (!meta) return;
  CHECK(meta->lastHeardEpoch == t2);
  CHECK(has(configOnlyEntry(snap), "\"lh\":1780003700}"));

  // An alarm that comes late (one the client sent while it was out of reach) leaves the time.
  alarm("{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"battery\",\"alert\":\"low\",\"v\":11.6}", t1);
  CHECK(strcmp(meta->lastSystemAlarmType, "battery") == 0);
  CHECK(meta->lastHeardEpoch == t2);

  // A check-in and an alarm keep the later of their times, whichever comes first.
  registration("dev:solar1", "heartbeat", t2 + 600.0);
  alarm("{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"solar\",\"alert\":\"fault\",\"bv\":12.0}", t2 + 300.0);
  CHECK(meta->lastHeardEpoch == t2 + 600.0);
  alarm("{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"solar\",\"alert\":\"ok\",\"bv\":12.9}", t2 + 900.0);
  CHECK(meta->lastHeardEpoch == t2 + 900.0);
  registration("dev:solar1", "heartbeat", t2 + 800.0);
  CHECK(meta->lastHeardEpoch == t2 + 900.0);

  // An alarm without the Notecard's time is taken as heard now.
  hostNow = t2 + 7200.0;
  alarm("{\"c\":\"dev:solar1\",\"s\":\"North Pad\",\"y\":\"battery_failure\",\"v\":10.9}", 0.0);
  CHECK(meta->lastHeardEpoch == t2 + 7200.0);
  CHECK(has(configOnlyEntry(snap), "\"lh\":1780010900}"));
}

static void testAlarmsThatAreNotTheClientsOwn() {
  // A sensor's alarm is kept on its sensor's record, past the start of handleAlarm(): that part
  // (not run here) hears the client by it as by a reading (noteClientFirmwareAndReconcile()).
  reset();
  configure("dev:tank1", TWO_MONITORS);
  const double t = 1780000400.0;
  alarm("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":1,\"y\":\"high\",\"l\":96.0,\"fv\":\"2.3.1\"}", t);
  alarm("{\"c\":\"dev:tank1\",\"s\":\"North Pad\",\"k\":1,\"y\":\"sensor-fault\",\"fv\":\"2.3.1\"}", t);
  CHECK(gClientMetadataCount == 0);
  CHECK(!gClientMetadataDirty);

  // An alarm from an id that is no device's makes nothing.
  alarm("{\"c\":\"tank1\",\"s\":\"North Pad\",\"y\":\"battery\",\"v\":11.6}", t + 60.0);
  CHECK(gClientMetadataCount == 0);
  CHECK(printed("Rejected non-device UID"));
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
  meta->signalBars = 1;
  meta->signalRssi = -89;
  meta->signalRsrp = -112;
  meta->signalRsrq = -14;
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
  // Its times are whole seconds. As doubles ArduinoJson wrote them in exponent form, and one that a
  // float holds exactly with 7 digits only: minutes off.
  const std::string expected =
      "{\"c\":\"dev:full1\",\"v\":12.5,\"ve\":1779996400,\"fv\":\"2.3.1\",\"os\":\"pending\",\"efv\":\"2.3.2\","
      "\"od\":\"staged\",\"dp\":true,\"ureq\":1779990000,\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,"
      "\"rat\":\"lte\",\"epoch\":1779990100},\"sol\":{\"init\":1,\"ok\":1,\"last\":0,\"spv\":1,\"ever\":1,\"impl\":1,"
      "\"err\":\"to\",\"resMs\":120,\"maddr\":49,\"lastOkS\":400,\"epoch\":1779990200},\"cm\":0}";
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

  // The signal is given only while it is especially weak, one bar: more bars are none of it, nor is a
  // reading of none (0), nor no signal known (-1).
  CHECK(has(configOnlyEntry(snap), "\"sig\":{\"bars\":1,"));
  for (int bars = -1; bars <= 4; ++bars) {
    meta->signalBars = (int8_t)bars;
    CHECK(has(configOnlyEntry(snap), "\"sig\":") == (bars == 1));
  }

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
  testReadingsAreHeard();
  testSystemAlarmsAreHeard();
  testSystemAlarmHeardTimeIsTheLatest();
  testAlarmsThatAreNotTheClientsOwn();
  testEntryOfAClientWithoutMonitors();
  testEntryHeardByItsConfigAck();
  testEntryMonitorCount();
  testMetadataFields();

  printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
