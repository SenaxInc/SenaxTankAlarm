// Host tests for the time a config is sent with ("_ts") and for the server's handling of config
// ACKs (CODE REVIEW/TODO.md S-T03; review notes H-01, M-42). See README.md.
//
// The server gives each config it sends a time, and the client sets aside a config whose time is
// not later than that of the config it holds, so that a config delivered late does not replace a
// newer one. Until this change the server sent its clock with a fraction of a second, which the
// client read as 0: no config was ever set aside. Now the server sends whole seconds, each config
// to a client at least a second after the one before (nextConfigDispatchEpoch()), and the client
// takes any number, cut to its second. The server also took every ACK as an answer for the config
// it holds: one for an older config could mark a newer pending one failed, or applied.
//
// When the server has no memory for the whole of a config, it keeps and sends nothing of it
// (testDispatchShortOfMemory()).
//
// The code under test is the sketches' own text: ../tools/lift_from_sketch.py copies it, by name,
// into the build folder. From the client sketch: pollForConfigUpdates() and sendConfigAck(). From
// the server sketch: nextConfigDispatchEpoch(), dispatchClientConfig() with
// cacheClientConfigFromBuffer() and sendConfigViaNotecard(), dispatchPendingConfigs(),
// handleConfigAck(), clientConfigAnswered() and findClientConfigSnapshot(). What they call is
// faked here: the Notecard keeps the notes, the clock is what the test sets, and the rest counts
// its calls. The two sketches use the same names, so each has a namespace of its own.

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The memory that the sketches' JSON documents ask for: the test can refuse one request for it, or
// every one from there on (testDispatchShortOfMemory()). A block that is held can still be made
// smaller, as on the board.
static unsigned long memoryAsked = 0;        // how many requests there were
static unsigned long memoryRefusedFrom = 0;  // the first that is refused, and the last (0: none is)
static unsigned long memoryRefusedTo = 0;
static bool memoryRefused() {
  ++memoryAsked;
  return memoryRefusedFrom != 0 && memoryAsked >= memoryRefusedFrom && memoryAsked <= memoryRefusedTo;
}
static std::map<void *, size_t> memoryBlocks;  // how large the block at an address is
static void *hostMalloc(size_t size) {
  void *const block = memoryRefused() ? nullptr : malloc(size);
  if (block) {
    memoryBlocks[block] = size;
  }
  return block;
}
static void *hostRealloc(void *held, size_t size) {
  if (held == nullptr || size > memoryBlocks[held]) {
    if (memoryRefused()) {
      return nullptr;
    }
  }
  void *const block = realloc(held, size);
  if (block) {
    memoryBlocks[block] = size;
  }
  return block;
}
#define malloc hostMalloc
#define realloc hostRealloc
#include <ArduinoJson.h>
#undef malloc
#undef realloc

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

// The notefiles, as TankAlarm_Common.h names them.
#define CONFIG_INBOX_FILE "config.qi"
#define CONFIG_ACK_OUTBOX_FILE "config_ack.qo"
#define COMMAND_OUTBOX_FILE "command.qo"
#define NOTECARD_FAILURE_THRESHOLD 5  // TankAlarm_Config.h

// The stand-ins for the Notecard find memory always.
struct NoteMemory : ArduinoJson::Allocator {
  void *allocate(size_t size) override { return malloc(size); }
  void deallocate(void *block) override { free(block); }
  void *reallocate(void *block, size_t size) override { return realloc(block, size); }
};
static NoteMemory noteMemory;

// A note's body as the Notecard writes it (note-c's print_number(): a number that is whole is
// written as an integer, any other with its fraction), from the JSON the server parsed and the
// fields it added.
static std::string noteText(const std::string &parsedFrom, const std::map<std::string, std::string> &strings,
                            const std::map<std::string, double> &numbers) {
  JsonDocument doc(&noteMemory);
  deserializeJson(doc, parsedFrom);
  for (const auto &field : strings) {
    doc[field.first] = field.second;
  }
  for (const auto &field : numbers) {
    if (field.second == floor(field.second) && fabs(field.second) < 9.0e15) {
      doc[field.first] = (int64_t)field.second;
    } else {
      doc[field.first] = field.second;
    }
  }
  std::string text;
  serializeJson(doc, text);
  return text;
}

// ---------------------------------------------------------------------------------------------
// The client
// ---------------------------------------------------------------------------------------------
namespace client {

struct ClientConfig {
  uint32_t configEpoch;  // the time of the config that runs, as the server sent it (0: none)
};
static ClientConfig gConfig;
static char gDeviceUID[48] = "dev:client";
static char gPendingConfigAckVersion[16] = {0};  // as in the sketch, which the lifting cannot take

static double hostNow = 1780000000.0;
static double currentEpoch() { return hostNow; }

static int healthChecks = 0;
static bool checkNotecardHealth() {
  ++healthChecks;
  return false;
}

// The Notecard, as pollForConfigUpdates() and sendConfigAck() use it. config.qi holds the notes
// from the server: a note.get hands on the oldest one, and takes it away when it asks for
// "delete". A note.add to config_ack.qo is an ACK the Notecard takes, unless the test says that
// it answers an error, or nothing.
struct J {
  std::string request;  // a request: what it asks for, and its fields
  std::map<std::string, std::string> strings;
  std::map<std::string, bool> bools;
  std::map<std::string, double> numbers;
  J *body = nullptr;     // a request's "body"
  bool isNote = false;   // a response that holds a note, ...
  std::string noteJson;  // ... and the note's body, as JSON
};
static void JDelete(J *object) {
  if (object) {
    JDelete(object->body);
    delete object;
  }
}
static J *JCreateObject() { return new J(); }
static void JAddStringToObject(J *object, const char *name, const char *value) { object->strings[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->bools[name] = value; }
static void JAddNumberToObject(J *object, const char *name, double value) { object->numbers[name] = value; }
static void JAddItemToObject(J *object, const char *name, J *item) {
  if (strcmp(name, "body") == 0) {
    JDelete(object->body);
    object->body = item;
  } else {
    JDelete(item);
  }
}
static const char *JGetString(J *object, const char *name) {
  if (!object || object->strings.count(name) == 0) {
    return "";
  }
  return object->strings[name].c_str();
}
static J *JGetObject(J *object, const char *name) {
  return (object && object->isNote && strcmp(name, "body") == 0) ? object : nullptr;
}
static char *JConvertToJSONString(J *object) { return strdup(object->noteJson.c_str()); }
static void NoteFree(void *text) { free(text); }

struct Ack {
  std::string st, cv, message;
  bool hasCv;
};
enum AddAnswer { ADD_TAKEN, ADD_ERROR, ADD_NO_RESPONSE, ADD_NO_REQUEST };
static std::vector<std::string> inbox;     // the notes of config.qi, oldest first
static std::vector<std::string> requests;  // each request, as "note.get config.qi [delete]"
static std::vector<Ack> acks;              // the ACKs the Notecard took
static AddAnswer addAnswer = ADD_TAKEN;
struct HostNotecard {
  J *newRequest(const char *request) {
    if (addAnswer == ADD_NO_REQUEST && strcmp(request, "note.add") == 0) {
      requests.push_back("note.add (no request: no memory)");
      return nullptr;
    }
    J *req = new J();
    req->request = request;
    return req;
  }
  J *requestAndResponse(J *req) {
    const bool remove = req->bools.count("delete") != 0 && req->bools["delete"];
    requests.push_back(req->request + " " + req->strings["file"] + (remove ? " delete" : ""));
    J *rsp = nullptr;
    if (req->request == "note.get") {
      rsp = new J();
      if (!inbox.empty()) {
        rsp->isNote = true;
        rsp->noteJson = inbox.front();
        if (remove) {
          inbox.erase(inbox.begin());
        }
      }
    } else if (req->request == "note.add" && addAnswer != ADD_NO_RESPONSE) {
      rsp = new J();
      if (addAnswer == ADD_ERROR) {
        rsp->strings["err"] = "note.add: no room for the note";
      } else if (req->body) {
        J *b = req->body;
        const bool hasCv = b->strings.count("cv") != 0;  // before operator[] adds the key
        acks.push_back(Ack{b->strings["st"], b->strings["cv"], b->strings["message"], hasCv});
      }
    }
    JDelete(req);
    return rsp;
  }
  void deleteResponse(J *rsp) { JDelete(rsp); }
};
static HostNotecard notecard;

// applyConfigUpdate() is not run here (it sets up the hardware): below, it keeps what it was given.
static void applyConfigUpdate(const JsonDocument &doc);

// What the open PR #339 brings into pollForConfigUpdates() (a part of a config is refused while
// the saved one could not be read), so that this suite builds whichever of the two merges first.
// The saved config was read here: that branch is not taken.
__attribute__((unused)) static bool gConfigUnread = false;
__attribute__((unused)) static bool isWholeClientConfig(const JsonDocument &) { return true; }
__attribute__((unused)) static void addSerialLog(const char *) {}

#define strlcpy hostStrlcpy
#include <client_time_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

static std::vector<std::string> applied;  // each config applied, as JSON
static void applyConfigUpdate(const JsonDocument &doc) {
  std::string json;
  serializeJson(doc, json);
  applied.push_back(json);
}

// A client that holds a config of the time `held`, with nothing in config.qi.
static void start(uint32_t held) {
  gConfig.configEpoch = held;
  inbox.clear();
  requests.clear();
  acks.clear();
  applied.clear();
  addAnswer = ADD_TAKEN;
  gNotecardAvailable = true;
  gNotecardFailureCount = 0;
  gConfigDirty = false;
  gPendingConfigAck = false;
  gPendingConfigAckVersion[0] = '\0';
  gPendingConfigAckSuccess = true;
  strlcpy(gPendingConfigAckMessage, "", sizeof(gPendingConfigAckMessage));
  Serial.printed.clear();
}

static int deletes() {
  int n = 0;
  for (const std::string &r : requests) {
    n += (r == "note.get config.qi delete") ? 1 : 0;
  }
  return n;
}

// One note in config.qi, one poll: whether it was applied (and not set aside).
static bool appliedWithTime(const std::string &note, uint32_t held, uint32_t &timeAfter) {
  start(held);
  inbox.push_back(note);
  pollForConfigUpdates();
  timeAfter = gConfig.configEpoch;
  return applied.size() == 1;
}

// A config from a server before S-T03: its time has a fraction of a second. It is read in whole
// seconds and kept as the config's time, with the config.
static void testTimeWithAFraction() {
  start(0);
  inbox.push_back("{\"_cv\":\"C0000001\",\"_ts\":1780000000.75,\"site\":\"A\"}");
  pollForConfigUpdates();
  CHECK(applied.size() == 1);
  CHECK(gConfig.configEpoch == 1780000000u);
  CHECK(gConfigDirty);  // persistConfigIfDirty() saves it, with configEpoch, before the ACK goes
  CHECK(gPendingConfigAck && strcmp(gPendingConfigAckVersion, "C0000001") == 0 && gPendingConfigAckSuccess);
  CHECK(acks.empty());  // the ACK waits for the save
  CHECK(inbox.empty() && deletes() == 1);

  // A later one, also with a fraction.
  inbox.push_back("{\"_cv\":\"C0000002\",\"_ts\":1780000123.25,\"site\":\"B\"}");
  pollForConfigUpdates();
  CHECK(applied.size() == 2);
  CHECK(gConfig.configEpoch == 1780000123u);
  CHECK(strcmp(gPendingConfigAckVersion, "C0000002") == 0);
  gConfigDirty = false;  // saved (persistConfigIfDirty()); its ACK has not gone yet

  // The first one again, late: it is older than the config held, and set aside. Its ACK goes at
  // once, with its own version. The ACK owed for the config held is left as it is.
  inbox.push_back("{\"_cv\":\"C0000001\",\"_ts\":1780000000.75,\"site\":\"A\"}");
  pollForConfigUpdates();
  CHECK(applied.size() == 2);
  CHECK(gConfig.configEpoch == 1780000123u);
  CHECK(acks.size() == 1 && acks[0].st == "applied" && acks[0].hasCv && acks[0].cv == "C0000001");
  CHECK(acks.size() == 1 && acks[0].message == "Config bypassed: newer version already exists");
  CHECK(gPendingConfigAck && strcmp(gPendingConfigAckVersion, "C0000002") == 0);
  CHECK(inbox.empty() && deletes() == 3);
  CHECK(printed("Ignoring obsolete queued config"));
}

// A config from this server: its time is whole.
static void testWholeTime() {
  uint32_t after = 0;
  CHECK(appliedWithTime("{\"_cv\":\"C0000003\",\"_ts\":1780000200}", 1780000123u, after));
  CHECK(after == 1780000200u);
  // Older, whole: set aside.
  CHECK(!appliedWithTime("{\"_cv\":\"C0000002\",\"_ts\":1780000123}", 1780000200u, after));
  CHECK(after == 1780000200u);
  CHECK(acks.size() == 1 && acks[0].cv == "C0000002" && inbox.empty());
  // The highest time configEpoch holds.
  CHECK(appliedWithTime("{\"_ts\":4294967295}", 1780000200u, after));
  CHECK(after == 4294967295u);
  // The smallest.
  CHECK(appliedWithTime("{\"_ts\":1}", 0u, after));
  CHECK(after == 1u);
  // In another form a number can take.
  CHECK(appliedWithTime("{\"_ts\":1.7800003e9}", 1780000200u, after));
  CHECK(after == 1780000300u);
}

// The guard's meaning is in whole seconds: a config whose second is that of the config held is
// set aside (the server sends no two configs to a client within one second), one a second later
// is applied.
static void testSameSecond() {
  uint32_t after = 0;
  CHECK(!appliedWithTime("{\"_cv\":\"C0000004\",\"_ts\":1780000123.9}", 1780000123u, after));
  CHECK(after == 1780000123u && acks.size() == 1 && acks[0].cv == "C0000004");
  CHECK(!appliedWithTime("{\"_cv\":\"C0000004\",\"_ts\":1780000123}", 1780000123u, after));
  CHECK(after == 1780000123u && acks.size() == 1);
  CHECK(appliedWithTime("{\"_cv\":\"C0000005\",\"_ts\":1780000124}", 1780000123u, after));
  CHECK(after == 1780000124u && acks.empty());
  CHECK(appliedWithTime("{\"_cv\":\"C0000005\",\"_ts\":1780000124.01}", 1780000123u, after));
  CHECK(after == 1780000124u);
}

// No time, or one the client cannot hold: the config is applied, and the time held stays.
static void testNoTime() {
  const char *notes[] = {
      "{\"site\":\"X\"}",
      "{\"_ts\":0}",
      "{\"_ts\":0.5}",
      "{\"_ts\":0.999}",
      "{\"_ts\":-5}",
      "{\"_ts\":-1780000500}",
      "{\"_ts\":\"1780000500\"}",
      "{\"_ts\":null}",
      "{\"_ts\":true}",
      "{\"_ts\":[1780000500]}",
      "{\"_ts\":{\"s\":1780000500}}",
      "{\"_ts\":4294967296}",
      "{\"_ts\":4294967296.5}",
      "{\"_ts\":1e300}",
      "{\"_ts\":-1e300}",
      "{\"_ts\":18446744073709551615}",
  };
  for (const char *note : notes) {
    uint32_t after = 0;
    const bool wasApplied = appliedWithTime(note, 1780000123u, after);
    CHECK(wasApplied);
    CHECK(after == 1780000123u);
    CHECK(acks.empty() && inbox.empty());
    if (!wasApplied || after != 1780000123u) {
      fprintf(stderr, "  note: %s\n", note);
    }
  }
  // With no time held, no time is taken either.
  uint32_t after = 0;
  CHECK(appliedWithTime("{\"_ts\":0.5}", 0u, after));
  CHECK(after == 0u);
}

// The ACK of a config set aside does not go: the note stays in config.qi, and the next poll takes
// it again. A newer config behind it waits.
static void testSetAsideAckNotQueued() {
  const AddAnswer answers[] = {ADD_ERROR, ADD_NO_RESPONSE, ADD_NO_REQUEST};
  for (AddAnswer answer : answers) {
    start(1780000123u);
    inbox.push_back("{\"_cv\":\"C0000001\",\"_ts\":1780000000}");
    inbox.push_back("{\"_cv\":\"C0000006\",\"_ts\":1780000300}");
    addAnswer = answer;
    pollForConfigUpdates();
    CHECK(acks.empty());
    CHECK(inbox.size() == 2 && deletes() == 0);
    CHECK(applied.empty() && gConfig.configEpoch == 1780000123u);
    CHECK(printed("keeping config.qi for retry"));
    pollForConfigUpdates();  // still no
    CHECK(inbox.size() == 2 && deletes() == 0 && applied.empty());

    addAnswer = ADD_TAKEN;
    pollForConfigUpdates();
    CHECK(acks.size() == 1 && acks[0].cv == "C0000001");
    CHECK(inbox.size() == 1 && deletes() == 1 && applied.empty());
    pollForConfigUpdates();
    CHECK(applied.size() == 1 && gConfig.configEpoch == 1780000300u);
    CHECK(inbox.empty() && deletes() == 2);
  }
}

// While the config held is not saved (gConfigDirty: the flash is not there, or its save failed),
// a config set aside is not answered: an "applied" would end the server's sending of a config
// that a restart would lose (review round 5). Its note goes all the same, and a newer one behind
// it is taken. The ACK owed for the config held is left as it is, to go once it is saved.
static void testSetAsideWhileUnsaved() {
  // The config held, applied and not saved, sent again as it is (the page's retry); a newer one
  // behind it.
  start(0);
  inbox.push_back("{\"_cv\":\"C0000002\",\"_ts\":1780000123,\"site\":\"B\"}");
  pollForConfigUpdates();
  CHECK(applied.size() == 1 && gConfigDirty && gPendingConfigAck && acks.empty());
  inbox.push_back("{\"_cv\":\"C0000002\",\"_ts\":1780000123,\"site\":\"B\"}");
  inbox.push_back("{\"_cv\":\"C0000003\",\"_ts\":1780000300,\"site\":\"C\"}");
  pollForConfigUpdates();
  CHECK(applied.size() == 1 && gConfig.configEpoch == 1780000123u);
  CHECK(acks.empty() && inbox.size() == 1 && deletes() == 2);
  CHECK(gPendingConfigAck && strcmp(gPendingConfigAckVersion, "C0000002") == 0 && gPendingConfigAckSuccess);
  CHECK(printed("Ignoring obsolete queued config"));
  pollForConfigUpdates();
  CHECK(applied.size() == 2 && gConfig.configEpoch == 1780000300u && inbox.empty() && deletes() == 3);
  CHECK(acks.empty() && strcmp(gPendingConfigAckVersion, "C0000003") == 0);

  // An older one, late, while the config held is not saved: no answer either.
  start(1780000123u);
  gConfigDirty = true;
  inbox.push_back("{\"_cv\":\"C0000001\",\"_ts\":1780000000,\"site\":\"A\"}");
  pollForConfigUpdates();
  CHECK(applied.empty() && acks.empty() && inbox.empty() && deletes() == 1);
  CHECK(gConfig.configEpoch == 1780000123u);
}

// A note that does not parse is answered "failed", with no version, and taken away (as before).
static void testInvalidJson() {
  start(1780000123u);
  inbox.push_back("{\"_ts\":1780000300,");
  pollForConfigUpdates();
  CHECK(applied.empty() && gConfig.configEpoch == 1780000123u);
  CHECK(acks.size() == 1 && acks[0].st == "failed" && !acks[0].hasCv && acks[0].message == "Invalid JSON");
  CHECK(inbox.empty() && deletes() == 1);
}

// Why the server sends whole seconds: the read before this change takes a whole number and
// gives 0 for one with a fraction (ArduinoJson 7). So a client before this change sets a config
// aside by its time once the server sends whole seconds.
static void testReadBeforeThisChange() {
  JsonDocument whole, fraction;
  deserializeJson(whole, "{\"_ts\":1780000123}");
  deserializeJson(fraction, "{\"_ts\":1780000123.25}");
  CHECK((whole["_ts"] | (uint32_t)0) == 1780000123u);
  CHECK((fraction["_ts"] | (uint32_t)0) == 0u);
}

}  // namespace client

// ---------------------------------------------------------------------------------------------
// The server
// ---------------------------------------------------------------------------------------------
namespace server {

// As in the server sketch (the struct is not lifted: the test fails to build when the lifted code
// comes to use a field it does not have).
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
enum class ConfigDispatchStatus {
  Ok, OkWithPurge, PayloadTooLarge, NotecardFailure, StorageUnread, CachedOnly, OutOfMemory
};
struct SensorRecord {
  bool alarmActive;
  char alarmType[24];
};
struct ClientMetadata {
  int8_t signalBars;
};
struct ServerConfig {
  char productUid[64];
};
static ServerConfig gConfig = {"com.example.tankalarm:test"};

static double hostNow = 1780000500.25;
static double currentEpoch() { return hostNow; }

// What the lifted code calls, counted.
static std::vector<std::string> serverLog;  // addServerSerialLog()
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  serverLog.push_back(std::string(level) + " " + source + ": " + message);
}
static int snapshotSaves = 0;
// The time each client's config was last sent at, as the cache file holds it: what a restart
// brings back. saveClientConfigSnapshots() writes it (below the lifted code, whose
// gClientConfigs it reads).
static std::map<std::string, double> cacheFileTimes;
// The cache file as each save wrote it: what a restart right after that save brings back.
static std::vector<std::vector<ClientConfigSnapshot>> cacheFiles;
static void saveClientConfigSnapshots();
static int prunes = 0;
static void pruneOrphanedSensorRecords(const char *) { ++prunes; }
static int otaResults = 0;
static void handleOtaResult(const char *, const char *, JsonDocument &, double) { ++otaResults; }
// The Transmission Log's entries: what kind, its status, and what is said of it.
static std::vector<std::string> transmissions;
static void logTransmission(const char *, const char *, const char *type, const char *status, const char *detail) {
  transmissions.push_back(std::string(type) + " " + status + ": " + detail);
}
static uint8_t purgePendingConfigNotes(const char *) { return 0; }
// A calibration that the server has learned, for the first sensor
static bool calibrationLearned = false;
static void injectCalibrationIntoConfig(const char *, JsonDocument &doc) {
  if (calibrationLearned) {
    doc["sensors"][0]["calSlope"] = 1.25;
    doc["sensors"][0]["calOffset"] = -5.5;
    doc["sensors"][0]["calVersion"] = 1780000000UL;
  }
}
static SensorRecord *findSensorByHash(const char *, uint8_t) { return nullptr; }
static void clearAlarmEvent(const char *, uint8_t) {}
static ClientMetadata *metadata = nullptr;  // of every client: none, but where a test gives one
static ClientMetadata *findClientMetadata(const char *) { return metadata; }

// What open PRs bring into the lifted functions, so that this suite builds whichever merges
// first: #344's stored files (dispatchClientConfig() takes a config only while the stored
// configurations and calibrations were read: here they were), and #334's charger reports
// (handleConfigAck() hands on an ACK whose status starts with "chg-": none does here).
enum ServerStoreId : uint8_t { STORE_CLIENT_CONFIGS = 4, STORE_CALIBRATION = 5 };
__attribute__((unused)) static bool storeUsable(uint8_t) { return true; }
__attribute__((unused)) static void handleChargerReport(const char *, const char *, JsonDocument &) {}
// #348's panel estimates: cacheClientConfigFromBuffer() hands each config it caches to them
// (notePanelEstimateConfig(), which clears a client's estimate when its number of panels
// changes). None are kept here.
__attribute__((unused)) static void notePanelEstimateConfig(const char *, JsonVariantConst) {}

// The Notecard, as sendConfigViaNotecard() uses it: a note.add to command.qo is a config note
// that goes out, as its body's JSON (JParse()) and the fields added to it.
struct J {
  std::string request;
  std::map<std::string, std::string> strings;
  std::map<std::string, bool> bools;
  std::map<std::string, double> numbers;
  std::string parsedFrom;  // JParse(): the JSON it was made from
  J *body = nullptr;
};
static void JDelete(J *object) {
  if (object) {
    JDelete(object->body);
    delete object;
  }
}
static J *JParse(const char *text) {
  J *object = new J();
  object->parsedFrom = text;
  return object;
}
static void JAddStringToObject(J *object, const char *name, const char *value) { object->strings[name] = value; }
static void JAddBoolToObject(J *object, const char *name, bool value) { object->bools[name] = value; }
static void JAddNumberToObject(J *object, const char *name, double value) { object->numbers[name] = value; }
static void JAddItemToObject(J *object, const char *, J *item) {
  JDelete(object->body);
  object->body = item;
}
static const char *JGetString(J *object, const char *name) {
  if (!object || object->strings.count(name) == 0) {
    return "";
  }
  return object->strings[name].c_str();
}
static void stampSchemaVersion(J *) {}

struct SentNote {
  std::string target;
  bool hasTime;
  double time;      // "_ts" as the server wrote it
  std::string cv;   // "_cv"
  std::string text; // the body as the Notecard writes it
  double timeInCacheFile;  // the client's time in the cache file when the note went
};
static std::vector<SentNote> sent;
static bool notecardTakes = true;
struct HostNotecard {
  J *newRequest(const char *request) {
    J *req = new J();
    req->request = request;
    return req;
  }
  J *requestAndResponse(J *req) {
    J *rsp = new J();
    if (!notecardTakes) {
      rsp->strings["err"] = "note.add: no room for the note";
    } else if (req->request == "note.add" && req->strings["file"] == COMMAND_OUTBOX_FILE && req->body) {
      J *b = req->body;
      const bool hasTime = b->numbers.count("_ts") != 0;
      const double time = hasTime ? b->numbers["_ts"] : 0.0;
      const std::string text = noteText(b->parsedFrom, b->strings, b->numbers);
      const std::string target = b->strings["_target"];
      const double inCacheFile = cacheFileTimes.count(target) ? cacheFileTimes[target] : 0.0;
      sent.push_back(SentNote{target, hasTime, time, b->strings["_cv"], text, inCacheFile});
    }
    JDelete(req);
    return rsp;
  }
  void deleteResponse(J *rsp) { JDelete(rsp); }
};
static HostNotecard notecard;

#include <utils_time_lifted.inc>  // tankalarm_signalIsWeak(); made as the next
#define strlcpy hostStrlcpy
#include <server_time_lifted.inc>  // made by lift_from_sketch.py, in the build folder
#undef strlcpy

static void saveClientConfigSnapshots() {
  ++snapshotSaves;
  for (uint8_t i = 0; i < gClientConfigCount; ++i) {
    cacheFileTimes[gClientConfigs[i].uid] = gClientConfigs[i].lastDispatchEpoch;
  }
  cacheFiles.push_back(std::vector<ClientConfigSnapshot>(gClientConfigs, gClientConfigs + gClientConfigCount));
}

// A restart: the snapshots come back as `file` holds them, and nothing has been sent since.
static void restartFrom(const std::vector<ClientConfigSnapshot> &file) {
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  gClientConfigCount = (uint8_t)file.size();
  for (size_t i = 0; i < file.size(); ++i) {
    gClientConfigs[i] = file[i];
  }
  sent.clear();
}

static void start() {
  memset(gClientConfigs, 0, sizeof(gClientConfigs));
  gClientConfigCount = 0;
  serverLog.clear();
  transmissions.clear();
  sent.clear();
  snapshotSaves = 0;
  cacheFileTimes.clear();
  cacheFiles.clear();
  prunes = 0;
  otaResults = 0;
  notecardTakes = true;
  calibrationLearned = false;
  Serial.printed.clear();
}

static ConfigDispatchStatus dispatch(const char *uid, const char *config) {
  JsonDocument doc;
  deserializeJson(doc, config);
  return dispatchClientConfig(uid, doc.as<JsonVariantConst>());
}

// The log and the serial output say that a config goes to a client whose signal is especially weak,
// and only then: one bar. 0 bars is no reading, and -1 none kept.
static void testWeakSignalIsLogged() {
  for (int bars = -1; bars <= 4; ++bars) {
    start();
    ClientMetadata meta;
    meta.signalBars = (int8_t)bars;
    metadata = &meta;
    CHECK(dispatch("dev:c1", "{\"site\":\"A\"}") == ConfigDispatchStatus::Ok);
    metadata = nullptr;
    CHECK(sent.size() == 1);  // it goes all the same
    const bool said = Serial.printed.find("weak signal (") != std::string::npos;
    CHECK(said == (bars == 1));
    CHECK(std::count(serverLog.begin(), serverLog.end(), "warn config: Config pushed to weak-signal client") ==
          (bars == 1 ? 1 : 0));
  }
}

static bool whole(double x) { return x == floor(x); }

static void testNextTime() {
  hostNow = 0.0;  // the clock is not set
  CHECK(nextConfigDispatchEpoch(0.0) == 0.0);                    // no time: none had one before
  CHECK(nextConfigDispatchEpoch(-3.0) == 0.0);
  CHECK(nextConfigDispatchEpoch(NAN) == 0.0);
  CHECK(nextConfigDispatchEpoch(1780000500.0) == 1780000501.0);  // the one after the one before
  CHECK(nextConfigDispatchEpoch(1780000500.6) == 1780000501.0);
  hostNow = 1780000500.75;
  CHECK(nextConfigDispatchEpoch(0.0) == 1780000500.0);           // none before
  CHECK(nextConfigDispatchEpoch(1780000400.2) == 1780000500.0);  // one before, in an earlier second
  CHECK(nextConfigDispatchEpoch(1780000500.0) == 1780000501.0);  // within the same second
  CHECK(nextConfigDispatchEpoch(1780000500.1) == 1780000501.0);  // ... as an older file kept it
  CHECK(nextConfigDispatchEpoch(1780000600.0) == 1780000601.0);  // the clock went back
  CHECK(nextConfigDispatchEpoch(-3.0) == 1780000500.0);
  CHECK(nextConfigDispatchEpoch(NAN) == 1780000500.0);
  hostNow = 1780000501.0;
  CHECK(nextConfigDispatchEpoch(1780000500.0) == 1780000501.0);
  CHECK(nextConfigDispatchEpoch(1780000501.0) == 1780000502.0);
}

// Each config sent to a client goes with a time in whole seconds, at least a second after the
// one before, and a client before this change reads it.
static void testDispatchTimes() {
  start();
  hostNow = 1780000500.25;
  CHECK(dispatch("dev:c1", "{\"site\":\"A\",\"sampleSeconds\":1800}") == ConfigDispatchStatus::Ok);
  CHECK(sent.size() == 1 && sent[0].target == "dev:c1" && sent[0].hasTime);
  CHECK(sent.size() == 1 && sent[0].time == 1780000500.0);
  CHECK(sent.size() == 1 && sent[0].text.find("\"_ts\":1780000500}") != std::string::npos);  // an integer
  CHECK(gClientConfigCount == 1 && gClientConfigs[0].lastDispatchEpoch == 1780000500.0);

  hostNow = 1780000500.75;  // a second config within the same second
  CHECK(dispatch("dev:c1", "{\"site\":\"A\",\"sampleSeconds\":900}") == ConfigDispatchStatus::Ok);
  CHECK(sent.size() == 2 && sent[1].time == 1780000501.0 && sent[1].cv != sent[0].cv);
  CHECK(gClientConfigs[0].lastDispatchEpoch == 1780000501.0);

  hostNow = 1780000503.5;
  dispatch("dev:c1", "{\"site\":\"A\",\"sampleSeconds\":600}");
  CHECK(sent.size() == 3 && sent[2].time == 1780000503.0);

  hostNow = 1780000400.0;  // the clock went back
  dispatch("dev:c1", "{\"site\":\"A\",\"sampleSeconds\":300}");
  CHECK(sent.size() == 4 && sent[3].time == 1780000504.0);

  // Another client has times of its own.
  hostNow = 1780000600.5;
  dispatch("dev:c2", "{\"site\":\"B\"}");
  CHECK(sent.size() == 5 && sent[4].target == "dev:c2" && sent[4].time == 1780000600.0);

  for (const SentNote &note : sent) {
    CHECK(whole(note.time));
    CHECK(floor(note.timeInCacheFile) == note.time);  // in the cache file before it went
    JsonDocument doc;
    CHECK(deserializeJson(doc, note.text) == DeserializationError::Ok);
    CHECK((doc["_ts"] | (uint32_t)0) == (uint32_t)note.time);  // a client before this change reads it
  }

  // The clock not set: the config goes a second after the one before it to the same client.
  hostNow = 0.0;
  dispatch("dev:c1", "{\"site\":\"A\",\"sampleSeconds\":120}");
  CHECK(sent.size() == 6 && sent[5].hasTime && sent[5].time == 1780000505.0);
  CHECK(gClientConfigs[0].lastDispatchEpoch == 1780000505.0);
  // To a client that has had no config with a time, it goes with none.
  dispatch("dev:c3", "{\"site\":\"C\"}");
  CHECK(sent.size() == 7 && sent[6].target == "dev:c3" && sent[6].hasTime && sent[6].time == 0.0);
}

// A config went with a time from a clock that was ahead. The server restarts and sends configs
// (a page's save, the hourly retry) before the Notecard gives it the time, which then comes back
// behind the time sent first: each config still goes after the one before, and the client applies
// every one of them in turn.
static void testRestartBeforeTheClock() {
  start();
  hostNow = 1780009000.5;  // ahead
  dispatch("dev:client", "{\"site\":\"A\",\"sampleSeconds\":1800}");
  hostNow = 0.0;  // restarted, no time yet
  dispatch("dev:client", "{\"site\":\"A\",\"sampleSeconds\":900}");
  dispatchPendingConfigs();
  hostNow = 1780000500.0;  // the time, behind the first
  dispatch("dev:client", "{\"site\":\"A\",\"sampleSeconds\":600}");
  CHECK(sent.size() == 4);
  if (sent.size() == 4) {
    CHECK(sent[0].time == 1780009000.0 && sent[1].time == 1780009001.0);
    CHECK(sent[2].time == 1780009002.0 && sent[3].time == 1780009003.0);
    CHECK(sent[2].cv == sent[1].cv && sent[3].cv != sent[1].cv);
  }
}

// The hourly retry sends the config again with a later time: the client applies it.
static void testRetryTimes() {
  start();
  hostNow = 1780000500.25;
  dispatch("dev:c1", "{\"site\":\"A\"}");
  CHECK(sent.size() == 1 && sent[0].time == 1780000500.0);
  dispatchPendingConfigs();  // within the same second
  CHECK(sent.size() == 2 && sent[1].time == 1780000501.0 && sent[1].cv == sent[0].cv);
  hostNow = 1780004100.9;
  dispatchPendingConfigs();
  CHECK(sent.size() == 3 && sent[2].time == 1780004100.0);
  CHECK(gClientConfigs[0].dispatchAttempts == 3);
  for (const SentNote &note : sent) {
    CHECK(floor(note.timeInCacheFile) == note.time);  // in the cache file before it went
  }
}

// A restart right after the hourly retry's note is queued: the cache file has the time that note
// went with (dispatchPendingConfigs() saves before it sends), so a config sent after the restart,
// before the clock is set, goes after it.
static void testRestartAfterARetry() {
  start();
  hostNow = 1780000500.25;
  dispatch("dev:client", "{\"site\":\"A\"}");
  hostNow = 1780004100.5;
  dispatchPendingConfigs();
  CHECK(sent.size() == 2 && sent[1].time == 1780004100.0);
  CHECK(sent.size() == 2 && floor(sent[1].timeInCacheFile) == 1780004100.0);
  if (sent.size() != 2) {
    return;
  }
  // The restart: the snapshot comes back as the cache file held it when the note went.
  gClientConfigs[0].lastDispatchEpoch = sent[1].timeInCacheFile;
  hostNow = 0.0;
  dispatch("dev:client", "{\"site\":\"B\"}");
  CHECK(sent.size() == 3 && sent[2].time == 1780004101.0);
}

// A config sent again as it is (sendConfigViaNotecard(), as the page's retry does) keeps its
// time, in whole seconds also when the time held has a fraction (as every time had before this
// change, until a restart read it back from the cache file).
static void testSendAgainKeepsTime() {
  start();
  hostNow = 1780000500.25;
  dispatch("dev:c1", "{\"site\":\"A\"}");
  gClientConfigs[0].lastDispatchEpoch = 1780000321.6;
  CHECK(sendConfigViaNotecard("dev:c1", gClientConfigs[0].payload));
  CHECK(sent.size() == 2 && sent[1].time == 1780000321.0);
  // No time, or none that is one (a cache file can hold anything): the config goes with 0.
  const double noTimes[] = {0.0, -5.0, NAN};
  for (double noTime : noTimes) {
    gClientConfigs[0].lastDispatchEpoch = noTime;
    sent.clear();
    CHECK(sendConfigViaNotecard("dev:c1", gClientConfigs[0].payload));
    CHECK(sent.size() == 1 && sent[0].hasTime && sent[0].time == 0.0);
  }
}

// The config's time in /api/clients ("de", sendClientDataJson()) is an integer. As a double, a
// whole time that a float holds exactly would be written with 7 digits: 1780000384 (13906253 x
// 128) as 1.78e9. What is not a time is left out.
static void testTimeInJson() {
  const struct {
    double epoch;
    const char *json;
  } cases[] = {
      {1780000384.0, "{\"de\":1780000384}"}, {1780004096.0, "{\"de\":1780004096}"},
      {1780000385.0, "{\"de\":1780000385}"}, {1780000500.75, "{\"de\":1780000500}"},
      {1.0, "{\"de\":1}"},                   {4294967295.0, "{\"de\":4294967295}"},
      {0.0, "{}"},                           {0.5, "{}"},
      {-5.0, "{}"},                          {4294967296.0, "{}"},
      {NAN, "{}"},
  };
  for (const auto &c : cases) {
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    addEpochSeconds(obj, "de", c.epoch);
    char text[64] = "";
    serializeJson(doc, text, sizeof(text));
    CHECK(strcmp(text, c.json) == 0);
  }
}

// A client whose config this server holds, version "BBBB0002", sent and not answered yet.
static ClientConfigSnapshot &pendingClient() {
  start();
  gClientConfigCount = 1;
  ClientConfigSnapshot &snap = gClientConfigs[0];
  strlcpy(snap.uid, "dev:c1", sizeof(snap.uid));
  strlcpy(snap.configVersion, "BBBB0002", sizeof(snap.configVersion));
  strlcpy(snap.payload, "{\"site\":\"A\"}", sizeof(snap.payload));
  snap.pendingDispatch = true;
  snap.dispatchAttempts = 2;
  snap.lastDispatchEpoch = 1780000500.0;
  return snap;
}

static void ack(const char *json, double epoch = 1780000700.0) {
  JsonDocument doc;
  deserializeJson(doc, json);
  handleConfigAck(doc, epoch);
}

static bool unchanged(const ClientConfigSnapshot &snap, const char *status, double ackEpoch) {
  return snap.pendingDispatch && snap.dispatchAttempts == 2 && strcmp(snap.lastAckStatus, status) == 0 &&
         snap.lastAckEpoch == ackEpoch && prunes == 0 && snapshotSaves == 0 && transmissions.empty();
}

static void testAckForAnotherConfig() {
  // For an older config: failed, or applied (as the client answers one it set aside).
  const char *older[] = {
      "{\"c\":\"dev:c1\",\"st\":\"failed\",\"cv\":\"BBBB0001\",\"message\":\"Flash persistence failed\"}",
      "{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"BBBB0001\",\"message\":\"Config applied and persisted\"}",
      "{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"BBBB0001\",\"message\":\"Config bypassed: newer version already exists\"}",
  };
  for (const char *json : older) {
    ClientConfigSnapshot &snap = pendingClient();
    ack(json);
    CHECK(unchanged(snap, "", 0.0));
    CHECK(serverLog.size() == 1 && serverLog[0] == "info config: Config ACK for another config version ignored");
    CHECK(printed("Config ACK from dev:c1 ignored: not for its current config BBBB0002. Its version: BBBB0001"));
  }
  // With no version: the client could not parse a config note.
  ClientConfigSnapshot &snap = pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"failed\",\"message\":\"Invalid JSON\"}");
  CHECK(unchanged(snap, "", 0.0));
  CHECK(serverLog.size() == 1 && serverLog[0] == "info config: Config ACK without a config version ignored");
  ack("{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"\"}");
  CHECK(unchanged(snap, "", 0.0));
  // Nor when the config this server holds has no version either (a cache file from before
  // versions): an ACK that names none is not taken for it.
  ClientConfigSnapshot &unversioned = pendingClient();
  unversioned.configVersion[0] = '\0';
  ack("{\"c\":\"dev:c1\",\"st\":\"applied\"}");
  CHECK(unchanged(unversioned, "", 0.0));
  // A version that is printed as it came, within limits.
  pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"failed\",\"cv\":\"X\\u001b[2J\"}");
  CHECK(printed("Its version: X\\x1B[2J"));
}

static void testAckForTheCurrentConfig() {
  ClientConfigSnapshot &snap = pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"BBBB0002\"}");
  CHECK(!snap.pendingDispatch && snap.dispatchAttempts == 0);
  CHECK(strcmp(snap.lastAckStatus, "applied") == 0 && snap.lastAckEpoch == 1780000700.0);
  CHECK(prunes == 1 && snapshotSaves == 1);
  CHECK(serverLog.size() == 1 && serverLog[0] == "info config: Config ACK received");
  CHECK(transmissions.size() == 1 && transmissions[0] == "config applied: Client applied the config");

  // A late one for an older config, after it: the record stays.
  ack("{\"c\":\"dev:c1\",\"st\":\"failed\",\"cv\":\"BBBB0001\"}", 1780000800.0);
  CHECK(!snap.pendingDispatch && strcmp(snap.lastAckStatus, "applied") == 0 && snap.lastAckEpoch == 1780000700.0);
  CHECK(prunes == 1 && snapshotSaves == 1 && transmissions.size() == 1);

  // Failed, for the config held: its dispatch ends, as before this change.
  ClientConfigSnapshot &failed = pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"failed\",\"cv\":\"BBBB0002\",\"message\":\"Flash persistence failed\"}", 0.0);
  CHECK(!failed.pendingDispatch && failed.dispatchAttempts == 0);
  CHECK(strcmp(failed.lastAckStatus, "failed") == 0 && failed.lastAckEpoch == hostNow);
  CHECK(prunes == 0 && snapshotSaves == 1);
  // With the client's own words, and with its status when it says nothing.
  CHECK(transmissions.size() == 1 && transmissions[0] == "config failed: Flash persistence failed");
  pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"rejected\",\"cv\":\"BBBB0002\"}");
  CHECK(transmissions.size() == 1 && transmissions[0] == "config failed: rejected");
}

static std::string appliedAck(const std::string &version) {
  return "{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"" + version + "\"}";
}

// What the configuration page tells of a client's config: whether it has answered for the one that
// this server holds for it now, by the version that the ACK names, whatever the two times are.
static void testAnswered() {
  start();
  hostNow = 1780000500.25;
  dispatch("dev:c1", "{\"site\":\"A\"}");
  ClientConfigSnapshot &snap = gClientConfigs[0];
  CHECK(!clientConfigAnswered(snap));  // on its way
  hostNow += 3600.0;
  dispatchPendingConfigs();            // the second try, for the same version
  CHECK(sent.size() == 2 && sent[0].cv == sent[1].cv && !clientConfigAnswered(snap));
  if (sent.size() != 2) {
    return;
  }
  // The answer to the first try, which left the client before the second one was sent.
  ack(appliedAck(sent[0].cv).c_str(), 1780000900.0);
  CHECK(snap.lastAckEpoch < snap.lastDispatchEpoch && clientConfigAnswered(snap));

  // A new config has no answer, however new the last one is. What it says is of the config before.
  ack(appliedAck(sent[0].cv).c_str(), hostNow + 600.0);
  hostNow += 1.0;
  dispatch("dev:c1", "{\"site\":\"B\"}");
  CHECK(snap.lastAckEpoch > snap.lastDispatchEpoch && !clientConfigAnswered(snap));
  CHECK(snap.lastAckStatus[0] == '\0' && !cacheFiles.empty() && cacheFiles.back()[0].lastAckStatus[0] == '\0');
  ack(appliedAck(sent[0].cv).c_str(), hostNow + 700.0);  // the one before again
  CHECK(!clientConfigAnswered(snap));
  // Given up after the last try, and an answer that comes even then.
  for (int hour = 0; hour < 10 && snap.pendingDispatch; ++hour) {
    hostNow += 3600.0;
    dispatchPendingConfigs();
  }
  CHECK(!snap.pendingDispatch && snap.dispatchAttempts == MAX_CONFIG_DISPATCH_RETRIES);
  CHECK(!clientConfigAnswered(snap));
  ack(appliedAck(sent.back().cv).c_str(), hostNow + 60.0);
  CHECK(clientConfigAnswered(snap));

  // Called off by the user, as handleConfigCancelPost() does it: no answer has come for it.
  hostNow += 7200.0;
  dispatch("dev:c1", "{\"site\":\"C\"}");
  snap.pendingDispatch = false;
  snap.dispatchAttempts = 0;
  CHECK(!clientConfigAnswered(snap));

  // The client could not apply it: that is an answer. Sent again by the user (handleConfigRetryPost()),
  // it waits for the next one, and has none when it is given up.
  ClientConfigSnapshot &failed = pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"failed\",\"cv\":\"BBBB0002\"}");
  CHECK(clientConfigAnswered(failed) && strcmp(failed.lastAckStatus, "failed") == 0);
  failed.pendingDispatch = true;
  failed.dispatchAttempts = MAX_CONFIG_DISPATCH_RETRIES;
  CHECK(!clientConfigAnswered(failed));
  dispatchPendingConfigs();
  CHECK(!failed.pendingDispatch && !clientConfigAnswered(failed));
  // On its way, by a cache file from before the tries were counted: the answer is an older one's.
  failed.pendingDispatch = true;
  failed.dispatchAttempts = 0;
  CHECK(!clientConfigAnswered(failed));
  hostNow = 1780000500.25;
}

static void testAckOthers() {
  // A firmware update's report, whatever version it names.
  ClientConfigSnapshot &snap = pendingClient();
  ack("{\"c\":\"dev:c1\",\"st\":\"ota-applied\",\"cv\":\"BBBB0002\"}");
  CHECK(otaResults == 1 && unchanged(snap, "", 0.0) && serverLog.empty());
  // A client this server has no config for, or none named.
  ack("{\"c\":\"dev:c9\",\"st\":\"applied\",\"cv\":\"BBBB0002\"}");
  ack("{\"st\":\"applied\",\"cv\":\"BBBB0002\"}");
  CHECK(unchanged(snap, "", 0.0) && serverLog.empty());
}

// Review round 7: a new config reaches the cache file in one save, with its version,
// pendingDispatch and time. Its payload was saved alone before them (cacheClientConfigFromBuffer()),
// so a restart between the two saves brought back the new config with the version, status and
// time of the one before (testRestartWhileANewConfigIsSaved() follows it to the client).
static void testNewConfigInOneSave() {
  start();
  hostNow = 1780000500.25;
  dispatch("dev:c1", "{\"site\":\"A\"}");
  CHECK(sent.size() == 1);
  if (sent.size() != 1) {
    return;
  }
  ack(("{\"c\":\"dev:c1\",\"st\":\"applied\",\"cv\":\"" + sent[0].cv + "\"}").c_str());
  CHECK(!gClientConfigs[0].pendingDispatch && strcmp(gClientConfigs[0].lastAckStatus, "applied") == 0);
  cacheFiles.clear();
  hostNow = 1780000600.5;
  dispatch("dev:c1", "{\"site\":\"B\"}");
  CHECK(sent.size() == 2 && strstr(gClientConfigs[0].payload, "\"B\"") != nullptr);
  CHECK(!cacheFiles.empty());
  if (sent.size() != 2) {
    return;
  }
  // Every save made for it holds it whole.
  for (const std::vector<ClientConfigSnapshot> &file : cacheFiles) {
    CHECK(file.size() == 1);
    if (file.size() != 1) {
      continue;
    }
    CHECK(strcmp(file[0].payload, gClientConfigs[0].payload) == 0);
    CHECK(file[0].configVersion == sent[1].cv && file[0].pendingDispatch);
    CHECK(file[0].lastDispatchEpoch == 1780000600.0);
  }
}

// Memory runs out while a config is prepared: each request for it is refused once, and once with
// all those that come after it. The config is kept and sent whole, or the one before it stays, and
// the page is told so. A copy that was cut short was kept and sent as if it were whole: a client
// takes a sensor that is missing there for one that was removed.
static void testDispatchShortOfMemory() {
  static const char BEFORE[] = "{\"site\":\"Before\",\"sensors\":[]}";
  int whole = 0, refused = 0, moreForTheCalibration = 0;
  // The documents take their memory in steps of some hundred values. A config that just fits into
  // one needs the next one for the calibration that the server adds to its copy.
  for (int spare = 215; spare < 250; ++spare) {
    JsonDocument request(&noteMemory);
    deserializeJson(request,
                    "{\"site\":\"North field, behind the second gate\",\"sensors\":["
                    "{\"number\":1,\"name\":\"Diesel, day tank by the pump\",\"highAlarm\":100.5},"
                    "{\"number\":2,\"name\":\"Diesel, the large one at the fence\",\"lowAlarm\":12.25}]}");
    for (int i = 0; i < spare; ++i) {
      request["spare"].add(i % 10);
    }
    unsigned long asked[2];  // without a calibration, and with one
    for (int learned = 0; learned < 2; ++learned) {
      start();
      calibrationLearned = (learned == 1);
      memoryAsked = 0;
      CHECK(dispatchClientConfig("dev:c1", request.as<JsonVariantConst>()) == ConfigDispatchStatus::Ok);
      asked[learned] = memoryAsked;
    }
    moreForTheCalibration += (asked[1] > asked[0]) ? 1 : 0;
    const std::string wanted = gClientConfigs[0].payload;
    CHECK(wanted.find("\"calVersion\":1780000000") != std::string::npos);
    CHECK(wanted.find("the large one at the fence") != std::string::npos);

    for (int fromThereOn = 0; fromThereOn < 2; ++fromThereOn) {
      for (unsigned long number = 1;; ++number) {
        start();
        dispatch("dev:c1", BEFORE);
        CHECK(sent.size() == 1 && snapshotSaves == 1 && prunes == 1);
        const ClientConfigSnapshot before = gClientConfigs[0];
        calibrationLearned = true;
        memoryAsked = 0;
        memoryRefusedFrom = number;
        memoryRefusedTo = fromThereOn ? ULONG_MAX : number;
        const ConfigDispatchStatus status = dispatchClientConfig("dev:c1", request.as<JsonVariantConst>());
        memoryRefusedFrom = 0;
        const bool wasRefused = memoryAsked >= number;
        if (status == ConfigDispatchStatus::OutOfMemory) {
          CHECK(wasRefused);
          CHECK(gClientConfigCount == 1 && memcmp(&gClientConfigs[0], &before, sizeof(before)) == 0);
          CHECK(sent.size() == 1 && snapshotSaves == 1 && prunes == 1);
          CHECK(printed("Out of memory for the config of dev:c1: not cached or sent"));
          ++refused;
          // The next try
          CHECK(dispatchClientConfig("dev:c1", request.as<JsonVariantConst>()) == ConfigDispatchStatus::Ok);
        } else {
          CHECK(status == ConfigDispatchStatus::Ok);
          ++whole;
        }
        CHECK(sent.size() == 2 && snapshotSaves == 2);
        CHECK(gClientConfigs[0].payload == wanted);
        CHECK(sent.size() == 2 && sent[1].text.find("the large one at the fence") != std::string::npos);
        if (!wasRefused) break;
      }
    }
  }
  CHECK(whole >= 70 && refused >= 300 && moreForTheCalibration >= 1);
}

}  // namespace server

// The configs of server::testRestartAfterARetry(): the retry reaches the client first, then the
// config sent after the restart, which is applied.
static void testRestartAfterARetryToClient() {
  server::testRestartAfterARetry();
  CHECK(server::sent.size() == 3);
  if (server::sent.size() != 3) {
    return;
  }
  client::start(0);
  client::inbox.push_back(server::sent[1].text);
  client::inbox.push_back(server::sent[2].text);
  client::pollForConfigUpdates();
  client::pollForConfigUpdates();
  CHECK(client::applied.size() == 2 && client::gConfig.configEpoch == 1780004101u);
  CHECK(client::acks.empty() && client::inbox.empty());
}

// The configs of server::testRestartBeforeTheClock(), as the client takes them: each is applied.
static void testRestartToClient() {
  server::testRestartBeforeTheClock();
  client::start(0);
  for (const server::SentNote &note : server::sent) {
    client::inbox.push_back(note.text);
  }
  for (size_t i = 0; i < server::sent.size(); ++i) {
    client::pollForConfigUpdates();
  }
  CHECK(client::applied.size() == 4 && client::gConfig.configEpoch == 1780009003u);
  CHECK(client::acks.empty() && client::inbox.empty());
}

// Review round 7: the server restarts right after a save made for a new config, before its note
// goes. Whatever that save wrote, the client gets the new config when the server sends it again,
// by the hourly retry alone or after the page's retry, whose answer reaches the server first.
static void testRestartWhileANewConfigIsSaved() {
  // The config before it, applied by the client, saved, and acknowledged.
  server::start();
  server::hostNow = 1780000500.25;
  server::dispatch("dev:client", "{\"site\":\"A\"}");
  CHECK(server::sent.size() == 1);
  if (server::sent.size() != 1) {
    return;
  }
  const std::string cvA = server::sent[0].cv;
  server::ack(("{\"c\":\"dev:client\",\"st\":\"applied\",\"cv\":\"" + cvA + "\"}").c_str());
  server::cacheFiles.clear();
  server::hostNow = 1780000600.5;
  server::dispatch("dev:client", "{\"site\":\"B\"}");
  const std::vector<std::vector<server::ClientConfigSnapshot>> files = server::cacheFiles;
  CHECK(!files.empty());
  for (const std::vector<server::ClientConfigSnapshot> &file : files) {
    for (int pageRetry = 0; pageRetry < 2; ++pageRetry) {
      server::restartFrom(file);
      server::hostNow = 1780004200.5;
      client::start(1780000500u);  // holds the config before, of the time it went with
      server::ClientConfigSnapshot *snap = server::findClientConfigSnapshot("dev:client");
      CHECK(snap != nullptr);
      if (!snap) {
        break;
      }
      if (pageRetry) {
        // handleConfigRetryPost(): the config held, as it is; then pending again.
        CHECK(server::sendConfigViaNotecard("dev:client", snap->payload));
        snap->pendingDispatch = true;
        snap->dispatchAttempts = 1;
        client::inbox.push_back(server::sent.back().text);
        client::pollForConfigUpdates();
        for (const client::Ack &a : client::acks) {
          server::ack(("{\"c\":\"dev:client\",\"st\":\"" + a.st + "\",\"cv\":\"" + a.cv + "\"}").c_str());
        }
        client::acks.clear();
      }
      const size_t before = server::sent.size();
      server::dispatchPendingConfigs();  // the hourly retry
      for (size_t i = before; i < server::sent.size(); ++i) {
        client::inbox.push_back(server::sent[i].text);
        client::pollForConfigUpdates();
      }
      CHECK(!client::applied.empty() && client::applied.back().find("\"site\":\"B\"") != std::string::npos);
      CHECK(snap->pendingDispatch && strcmp(snap->configVersion, cvA.c_str()) != 0);
    }
  }
}

// Review round 5: the page sends the config a client holds again as it is (handleConfigRetryPost():
// sendConfigViaNotecard(), with the time it has) while the client could not save it. No answer
// reaches the server, which keeps the config pending and sends it again; the client's own ACK for
// the config goes once it is saved.
static void testResendWhileUnsaved() {
  server::start();
  server::hostNow = 1780000500.25;
  server::dispatch("dev:client", "{\"site\":\"A\"}");
  CHECK(server::sent.size() == 1);
  if (server::sent.size() != 1) {
    return;
  }
  client::start(0);
  client::inbox.push_back(server::sent[0].text);
  client::pollForConfigUpdates();  // applied; the flash is not there, so it is not saved
  CHECK(client::applied.size() == 1 && client::gConfigDirty && client::acks.empty());
  CHECK(server::sendConfigViaNotecard("dev:client", server::gClientConfigs[0].payload));
  CHECK(server::sent.size() == 2 && server::sent[1].time == server::sent[0].time);
  if (server::sent.size() != 2) {
    return;
  }
  client::inbox.push_back(server::sent[1].text);
  client::pollForConfigUpdates();
  CHECK(client::applied.size() == 1 && client::acks.empty() && client::inbox.empty());
  CHECK(client::gPendingConfigAck && server::sent[0].cv == client::gPendingConfigAckVersion);
  // Whatever the client answered goes to the server.
  for (const client::Ack &a : client::acks) {
    std::string json = "{\"c\":\"dev:client\",\"st\":\"" + a.st + "\",\"cv\":\"" + a.cv + "\"}";
    server::ack(json.c_str());
  }
  server::ClientConfigSnapshot *snap = server::findClientConfigSnapshot("dev:client");
  CHECK(snap && snap->pendingDispatch && snap->lastAckStatus[0] == '\0');
}

// The server's config notes, as the client takes them: a config delivered late is set aside,
// one sent within the same second as the one before is not.
static void testServerToClient() {
  server::start();
  server::hostNow = 1780000500.25;
  server::dispatch("dev:client", "{\"site\":\"A\",\"sampleSeconds\":1800}");
  server::hostNow = 1780000500.5;
  server::dispatch("dev:client", "{\"site\":\"A\",\"sampleSeconds\":900}");
  CHECK(server::sent.size() == 2);
  if (server::sent.size() != 2) {
    return;
  }
  client::start(0);
  client::inbox.push_back(server::sent[0].text);
  client::inbox.push_back(server::sent[1].text);
  client::pollForConfigUpdates();
  client::pollForConfigUpdates();
  client::gConfigDirty = false;  // saved (persistConfigIfDirty())
  CHECK(client::applied.size() == 2 && client::gConfig.configEpoch == 1780000501u);
  CHECK(client::acks.empty());
  // The first one again, late.
  client::inbox.push_back(server::sent[0].text);
  client::pollForConfigUpdates();
  CHECK(client::applied.size() == 2 && client::acks.size() == 1);
  if (client::acks.size() == 1) {
    // Its ACK names the older version, which the server does not take for the config it holds.
    CHECK(client::acks[0].cv == server::sent[0].cv);
    server::ClientConfigSnapshot *snap = server::findClientConfigSnapshot("dev:client");
    CHECK(snap && snap->pendingDispatch);
    std::string json = "{\"c\":\"dev:client\",\"st\":\"" + client::acks[0].st + "\",\"cv\":\"" + client::acks[0].cv + "\"}";
    server::ack(json.c_str());
    CHECK(snap && snap->pendingDispatch && snap->lastAckStatus[0] == '\0');
  }
}

int main() {
  client::testTimeWithAFraction();
  client::testWholeTime();
  client::testSameSecond();
  client::testNoTime();
  client::testSetAsideAckNotQueued();
  client::testSetAsideWhileUnsaved();
  client::testInvalidJson();
  client::testReadBeforeThisChange();
  server::testNextTime();
  server::testDispatchTimes();
  server::testRetryTimes();
  server::testSendAgainKeepsTime();
  server::testNewConfigInOneSave();
  server::testDispatchShortOfMemory();
  server::testTimeInJson();
  server::testAckForAnotherConfig();
  server::testAckForTheCurrentConfig();
  server::testAnswered();
  server::testAckOthers();
  server::testWeakSignalIsLogged();
  testRestartToClient();
  testRestartAfterARetryToClient();
  testResendWhileUnsaved();
  testRestartWhileANewConfigIsSaved();
  testServerToClient();

  if (failures) {
    fprintf(stderr, "config_time: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("config_time: all %d checks passed\n", checks);
  return 0;
}
