// The text that a client is silent ("Client stale: ..."), over restarts of the server, and what a
// SNOOZE that answers that text is told.
//
// Once an hour the server looks at when each client's sensors were last heard of
// (checkStaleClients()). A client that has been silent for 49 hours brings one text to the
// recipients of server events, and one more when it reports again. Whether the first went out is
// a mark in the client's record (ClientMetadata.staleAlertSent). That mark was kept in memory
// alone: every restart of the server took it back, the first look after the restart, an hour
// later, sent the text again, and a restart in a silence lost the text that the client reports
// again. The mark is saved now, in the sweep that sets or clears it.
//
// A saved mark says for good that somebody was told. So it is set only with a text that somebody
// got: one that the Notecard took for no number is tried again by the next sweep, and none is
// tried while the Notecard is known not to answer. Three sweeps try a text at the most. One that
// is given up leaves the mark as the truth has it: none for a silence that nobody was told of,
// and none any more for a client that reports again. A text that nobody is there to get, with no
// number on the list, stays owed without a mark until somebody is; the one that a client reports
// again is owed no more then. The dashboard's log has its line of a client that is silent, or
// back, from the first sweep that finds it so, whatever becomes of the text.
//
// A SNOOZE reply pauses the reminders of an alarm (handleSmsInbound()). The text that a client is
// silent is no reminder, so there is nothing to pause. Whoever answers it with SNOOZE was told "No
// active alarms are associated with this number.", which says nothing of the text that was
// answered. While such a text stands, the answer goes on to say what that text is: sent once, with
// one more when the client reports again, so that it needs no snooze.
//
// The code under test is the sketch's own: ../tools/lift_from_sketch.py copies the sweep, the
// record's save and load, the hash that decides which of its fields may not wait, the registry's
// functions and the handler of a reply, and ../ftp_transfer/lift_blocks.py the two records. What
// they talk to is here: the two files as the last save wrote them, the server's clock, what
// becomes of a text that goes out, whether the Notecard answers, the dashboard's log, and the
// contacts.

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "Arduino.h"  // the day_change suite's stand-in: F(), a Serial that keeps what is printed, millis()

#include "TankAlarm_FlashSave.h"     // the gates that a save goes by, and the hash of what may not wait
#include "TankAlarm_ChargerWatch.h"  // what a client's record has of its solar charger
#include "TankAlarm_PanelWeather.h"  // and of the weather at its site
#include "WarmTierStore.h"           // warmAcquisitionEpoch(), for a reading's time in the registry's file

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;
static std::string gCase;  // the run that is under way, for a failed check's line
#define CHECK(cond)                                                                        \
  do {                                                                                     \
    ++gChecks;                                                                             \
    if (!(cond)) {                                                                         \
      ++gFailures;                                                                         \
      if (gFailures <= 40) {                                                               \
        printf("FAIL %s:%d: %s%s%s\n", __FILE__, __LINE__, #cond, gCase.empty() ? "" : "   in: ", \
               gCase.c_str());                                                             \
        fflush(stdout); /* so that the line is there if a sanitizer stops the run later */ \
      }                                                                                    \
    }                                                                                      \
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

// The server's clock. The time since its start (millis(), the stand-in's hostMillis) goes on with
// it: serverRuns().
static double gNow = 0.0;
static double currentEpoch() { return gNow; }

// The two files: what the last save of each wrote, and how many saves there were. A save of the
// clients' entries can be made to fail, as a full or a failing chip makes it.
static std::string gRegistryFile;
static std::string gMetadataFile;
static unsigned gMetadataSaves = 0;
static bool gMetadataSaveFails = false;
static const char *const mbedFS = "";
enum { STORE_REGISTRY = 0, STORE_METADATA, STORE_COUNT };
enum TankAlarmStored { TANKALARM_STORED_NONE, TANKALARM_STORED_READ };
static TankAlarmStored gStored[STORE_COUNT] = {TANKALARM_STORED_NONE, TANKALARM_STORED_NONE};
static bool storeFits(uint8_t, size_t) { return true; }
static bool storeMaySave(uint8_t) { return true; }
static void flashNoteRamImageSaved(const char *path);  // the sketch's: what is saved needs no save
static bool posix_write_file(const char *path, const char *data, size_t len) {
  if (strcmp(path, "/fs/client_metadata.json") == 0) {
    if (gMetadataSaveFails) {
      return false;
    }
    gMetadataFile.assign(data, len);
    ++gMetadataSaves;
  } else {
    CHECK(strcmp(path, "/fs/sensor_registry.json") == 0);
    gRegistryFile.assign(data, len);
  }
  flashNoteRamImageSaved(path);
  return true;
}
// A start's read of one of the two: the file's entries, or none where there is no file yet
static bool loadStoreJson(uint8_t store, JsonDocument &doc, uint8_t, bool wantArray) {
  const std::string &file = (store == STORE_REGISTRY) ? gRegistryFile : gMetadataFile;
  CHECK(wantArray && (store == STORE_REGISTRY || store == STORE_METADATA));
  if (file.empty()) {
    gStored[store] = TANKALARM_STORED_NONE;
    return false;
  }
  CHECK(deserializeJson(doc, file) == DeserializationError::Ok && doc.is<JsonArray>());
  gStored[store] = TANKALARM_STORED_READ;
  return true;
}

// The server's log on the dashboard, which is kept in memory: every line with its level and with
// where it is from
struct LogLine {
  std::string text;
  std::string level;
  std::string source;
};
static std::vector<LogLine> gLog;
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  gLog.push_back(LogLine{message, level, source});
}
static void logTransmission(const char *, const char *, const char *, const char *, const char *) {}
static void serialPrintUntrusted(const char *) {}

// The clients' stored configurations: none. The sweep's look for sensors that a new configuration
// left behind (../digital_display has its cases) finds nothing to do, and no client is removed.
static bool clientHasTakenConfig(const char *) { return false; }
static void pruneOrphanedSensorRecords(const char *) {}
static void archiveClientToFtp(const char *) {}
static void removeClientData(const char *) {}

// The outdoor temperature's store (NwsTemperature.h, tests/host/nws_temp): a client's entry that
// findOrCreateClientMetadata() gives to another client takes the first one's samples with it, and
// the sweep saves the store when it removed a client. None of this suite's clients has samples.
struct NwsTempStore {};
static NwsTempStore gNwsTemp;
static bool gNwsTempDirty = false;
static bool nwsForgetClient(NwsTempStore &, const char *) { return false; }
static bool saveOutdoorTemperature() { return true; }

// The texts that go out. To the recipients of the server's own events: the sweep's two, through
// the sketch's own sendServerSmsAlert(), which picks the list. What becomes of a text is set
// here, and told as sendSmsAlert() tells it: for how many numbers the Notecard took the text, and
// whether a later try is worth it.
enum TextFate {
  TEXT_OUT,         // the Notecard took it for the number on the list
  TEXT_NOT_TAKEN,   // ... for no number: nobody has it, and a later try may bring it
  TEXT_FOR_SOME,    // ... for one number and not for another, which a later try may reach
  TEXT_FOR_NOBODY   // no number is on a list, or each opted out: nothing is asked of the Notecard
};
static TextFate gTextFate = TEXT_OUT;
static std::vector<std::string> gServerTexts;  // the texts that somebody got
static std::vector<std::string> gTextLists;    // the list that each try went to
static unsigned gTextTries = 0;                // every try, also one that reached nobody
static unsigned gSweeps = 0;                   // how often the sweep has run (serverRuns())
// (As the sketch declares it: testTheSketchIsAsTheTestTakesIt() holds this against the sketch's.)
static uint8_t sendSmsAlert(const char *message, const char *alarmId = nullptr, const char *listKey = "smsAlertRecipients",
                            bool *failed = nullptr, charger::Texted *texted = nullptr);
// To one number: the answer to a reply.
struct Answer {
  std::string to;
  std::string text;
};
static std::vector<Answer> gAnswers;
static bool sendSingleSms(const char *phone, const char *message) {
  gAnswers.push_back(Answer{phone, message});
  return true;
}
// To an alarm's recipients: that its reminders are paused, or go on.
static std::vector<std::string> gBroadcasts;
struct SensorRecord;
static void broadcastSnoozeChange(const SensorRecord &rec, bool snoozed, const char *who);

// The contacts, as the server has them stored
static std::string gContacts;
static bool loadContactsConfig(JsonDocument &doc) {
  return deserializeJson(doc, gContacts) == DeserializationError::Ok;
}
// A STOP or a START that waits for the stored contacts: none does
static int8_t heldOptOut(const char *, bool) { return -1; }
static void holdOptOut(const char *, bool, bool) {}
static uint8_t setSmsOptOut(const char *, bool) { return 1; }
// The two numbers of the server's first settings, which get a text where no contact does
struct HostConfig {
  char smsPrimary[20];
  char smsSecondary[20];
};
static HostConfig gConfig;

#include <silent_client_blocks.inc>  // the #defines and the two records
static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created = nullptr);
static uint8_t sendServerSmsAlert(const char *message, bool *failed = nullptr);
static bool phoneReceivesAlarm(JsonDocument &contactsDoc, const char *phone, const char *alarmId,
                               const char *listKey = "smsAlertRecipients");
// The times that the save of the clients' entries goes by, as the sketch has them
// (testTheSketchIsAsTheTestTakesIt() holds these lines against the sketch's).
static const flashsave::GateTimes kMetadataSaveTimes = {
  REGISTRY_SAVE_INTERVAL_MS, FLASH_METADATA_READINGS_SAVE_MS, REGISTRY_SAVE_INTERVAL_MS, FLASH_SAVE_LOOK_MS
};
#include <silent_client_lifted.inc>  // the sweep, the entries' save and load, the registry, the reply's handler

static void broadcastSnoozeChange(const SensorRecord &rec, bool snoozed, const char *who) {
  gBroadcasts.push_back(std::string(snoozed ? "snoozed " : "resumed ") + rec.site + " by " + who);
}

static uint8_t sendSmsAlert(const char *message, const char *alarmId, const char *listKey, bool *failed,
                            charger::Texted *texted) {
  ++gTextTries;
  gTextLists.push_back(listKey != nullptr ? listKey : "");
  // A text of the server's own, of which nobody keeps who got it, so that every number on the
  // list is asked at every try; the sweep asks whether a later try is worth it
  CHECK(alarmId == nullptr && texted == nullptr && failed != nullptr);
  if (failed != nullptr) {
    *failed = gTextFate == TEXT_NOT_TAKEN || gTextFate == TEXT_FOR_SOME;
  }
  if (gTextFate == TEXT_NOT_TAKEN || gTextFate == TEXT_FOR_NOBODY) {
    return 0;
  }
  gServerTexts.push_back(message);
  return 1;
}

// ---------------------------------------------------------------------------------------------
// A server, its clients and its contacts
// ---------------------------------------------------------------------------------------------

static const char NORTH[] = "dev:864000000000011";  // the client at "North Lease"
static const char CREEK[] = "dev:864000000000022";  // the client at "Creek Pad"
static const double MINUTE = 60.0;
static const double HOUR = 3600.0;
static const double T0 = 1798000000.0;  // a day in December 2026

// Dana gets the server's own texts and every alarm's, Lee the alarms' alone. Nobody has entered
// the third number.
static const char DANA[] = "+15555550101";
static const char LEE[] = "+15555550102";
static const char STRANGER[] = "+15555550199";
static const char kContacts[] =
    "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Dana\",\"phone\":\"+15555550101\"},"
    "{\"id\":\"c2\",\"name\":\"Lee\",\"phone\":\"(555) 555-0102\"}],"
    "\"smsAlertRecipients\":[\"c1\",\"c2\"],\"serverSmsRecipients\":[\"c1\"]}";

static const char kNoAlarms[] = "No active alarms are associated with this number.";
// ... and what the answer adds for a number that the text that a client is silent went to, while
// that text stands
static const char kNoAlarmsAndTheText[] =
    "No active alarms are associated with this number. A \"Client stale\" text needs no "
    "snooze: it is sent once, and one more follows when that client reports again.";

// A new server: nothing in memory, no file yet
static void start(const char *name) {
  gCase = name;
  gRegistryFile.clear();
  gMetadataFile.clear();
  gMetadataSaves = 0;
  gMetadataSaveFails = false;
  gStored[STORE_REGISTRY] = TANKALARM_STORED_NONE;
  gStored[STORE_METADATA] = TANKALARM_STORED_NONE;
  gServerTexts.clear();
  gTextLists.clear();
  gTextTries = 0;
  gTextFate = TEXT_OUT;
  gSweeps = 0;
  gNotecardAvailable = true;
  gLog.clear();
  gAnswers.clear();
  gBroadcasts.clear();
  gContacts = kContacts;
  strlcpy(gConfig.smsPrimary, "+15555555555", sizeof(gConfig.smsPrimary));  // as a first start leaves them
  strlcpy(gConfig.smsSecondary, "+15555555555", sizeof(gConfig.smsSecondary));
  gNow = T0;
  hostMillis = 0;
  gLastStaleCheckMillis = 0;
  gSensorRecordCount = 0;
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
  initSensorHashTable();
  gSensorRegistryDirty = false;
  gClientMetadataCount = 0;
  memset(gClientMetadata, 0, sizeof(gClientMetadata));
  gClientMetadataDirty = false;
  gRegistrySaveGate = flashsave::SaveGate();
  gMetadataSaveGate = flashsave::SaveGate();
  Serial.printed.clear();
}

// Time passes, a minute to a pass of loop(), with loop()'s own lines for the sweep
// (testTheSketchIsAsTheTestTakesIt() holds them against the sketch's): the first sweep comes an
// hour after a start. loop()'s periodic saves are not run here. So what a restart finds of the
// clients' entries is what the sweep itself saved, and no save of another kind can stand in for
// one that the sweep owes.
static void serverRuns(double seconds) {
  for (double left = seconds; left > 0.0; left -= MINUTE) {
    const double step = left < MINUTE ? left : MINUTE;
    gNow += step;
    hostMillis += (unsigned long)(step * 1000.0);
    const unsigned long now = millis();
    if (now - gLastStaleCheckMillis > STALE_CHECK_INTERVAL_MS) {
      gLastStaleCheckMillis = now;
      ++gSweeps;
      checkStaleClients();
    }
    Serial.printed.clear();
  }
}

// ... until the sweep has sent `count` texts in all, for four days at the most
static void serverRunsUntilTexts(size_t count) {
  for (int minute = 0; minute < 4 * 24 * 60 && gServerTexts.size() < count; ++minute) {
    serverRuns(MINUTE);
  }
  CHECK(gServerTexts.size() == count);
}

// ... until it has tried `count` texts in all, those that reached nobody too
static void serverRunsUntilTries(unsigned count) {
  for (int minute = 0; minute < 4 * 24 * 60 && gTextTries < count; ++minute) {
    serverRuns(MINUTE);
  }
  CHECK(gTextTries == count);
}

// A client's daily report, as the handlers leave the server: its sensor's reading with its time,
// and the client's supply voltage, both of which wait for their periodic saves.
static void report(const char *clientUid, const char *site) {
  SensorRecord *rec = upsertSensorRecord(clientUid, 1);
  CHECK(rec != nullptr);
  if (rec == nullptr) return;
  strlcpy(rec->site, site, sizeof(rec->site));
  strlcpy(rec->label, "Tank", sizeof(rec->label));
  rec->currentValue = 31.7f;
  rec->readingEpoch = gNow;
  rec->lastUpdateEpoch = gNow;
  gSensorRegistryDirty = true;
  ClientMetadata *meta = findOrCreateClientMetadata(clientUid);
  CHECK(meta != nullptr);
  if (meta == nullptr) return;
  meta->vinVoltage = 12.4f;
  meta->vinVoltageEpoch = gNow;
  gClientMetadataDirty = true;
}

// The server restarts. Memory is gone, and what it starts with is what the two files hold. The
// registry's is saved here, as loop()'s periodic save has it within five minutes of a report: that
// save is not what this test is about. Nothing saves the clients' entries here: a mark that only
// memory had is gone, and one that the file has is back.
static void restart() {
  saveSensorRegistry();
  memset(gSensorRecords, 0xA5, sizeof(gSensorRecords));
  gSensorRecordCount = 0;
  initSensorHashTable();
  gSensorRegistryDirty = false;
  memset(gClientMetadata, 0xA5, sizeof(gClientMetadata));
  gClientMetadataCount = 0;
  gClientMetadataDirty = false;
  gRegistrySaveGate = flashsave::SaveGate();
  gMetadataSaveGate = flashsave::SaveGate();
  hostMillis = 0;
  gLastStaleCheckMillis = 0;
  gNotecardAvailable = true;
  gLog.clear();
  loadSensorRegistry();
  loadClientMetadataCache();
  Serial.printed.clear();
}

// Whether the mark stands in a client's entry in memory, and in its entry in the file
static bool marked(const char *clientUid) {
  const ClientMetadata *meta = findClientMetadata(clientUid);
  CHECK(meta != nullptr);
  return meta != nullptr && meta->staleAlertSent;
}
static bool markedInFile(const char *clientUid) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, gMetadataFile) == DeserializationError::Ok);
  for (JsonObjectConst entry : doc.as<JsonArrayConst>()) {
    if (strcmp(entry["c"] | "", clientUid) == 0) {
      // (written as `true` and nothing else, and left out while it is not set)
      CHECK(entry["sas"].isNull() || (entry["sas"].is<bool>() && entry["sas"].as<bool>()));
      return !entry["sas"].isNull();
    }
  }
  CHECK(false);  // no entry of that client in the file
  return false;
}

static const char kNorthSilent[] = "Client stale: North Lease (dev:864000000000011) - no data for 49.8 hours.";
static const char kNorthBack[] = "Client recovered: North Lease (dev:864000000000011) - reporting again.";

// ---------------------------------------------------------------------------------------------

// One silence, one text, and one more when the client reports again. The next silence is a new one.
static void testOneTextForOneSilence() {
  start("one text for one silence");
  report(NORTH, "North Lease");
  serverRuns(48 * HOUR + 59 * MINUTE);
  CHECK(gServerTexts.empty() && !marked(NORTH));  // not before 49 hours have passed
  serverRuns(2 * HOUR);
  // (the sweeps come 61 minutes apart here, a minute to a pass: the first after 49 hours is the 49th)
  CHECK(gServerTexts.size() == 1 && gServerTexts[0] == kNorthSilent);
  CHECK(marked(NORTH));
  serverRuns(200 * HOUR);
  CHECK(gServerTexts.size() == 1);  // hour after hour of the same silence
  report(NORTH, "North Lease");
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack);
  CHECK(!marked(NORTH));
  serverRuns(40 * HOUR);
  CHECK(gServerTexts.size() == 2);
  serverRuns(12 * HOUR);  // 54 hours since that report
  CHECK(gServerTexts.size() == 3 && gServerTexts.back().compare(0, 27, "Client stale: North Lease (") == 0);
  CHECK(marked(NORTH));
}

// The server restarts in the silence, once or often, at once after the text or days later: the text
// does not come again. (It came again an hour after every restart: v2.5.0 sent it for a client that
// had been silent for 49.9 hours, and v2.6.0, installed a day later, for the same silence at 81.0.)
static void testARestartRepeatsNothing() {
  static const int kMinutesToTheRestart[] = {0, 1, 59, 60, 61, 62, 300, 31 * 60, 6000};
  for (int minutes : kMinutesToTheRestart) {
    start(("a restart " + std::to_string(minutes) + " minutes after the text").c_str());
    report(NORTH, "North Lease");
    serverRunsUntilTexts(1);
    serverRuns(minutes * MINUTE);
    restart();
    CHECK(marked(NORTH));
    serverRuns(120 * HOUR);
    CHECK(gServerTexts.size() == 1 && gServerTexts[0] == kNorthSilent);
    // ... and the text that the client reports again follows it, once
    report(NORTH, "North Lease");
    serverRuns(3 * HOUR);
    CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack);
  }
  start("a restart every seven hours");
  report(NORTH, "North Lease");
  for (int n = 0; n < 60; ++n) {  // 17 days, the text falls among them
    serverRuns(7 * HOUR);
    restart();
  }
  CHECK(gServerTexts.size() == 1 && gServerTexts[0].compare(0, 27, "Client stale: North Lease (") == 0);
  CHECK(marked(NORTH));
  start("a restart every half hour after the text");  // no sweep comes between two of them
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  for (int n = 0; n < 20; ++n) {
    serverRuns(30 * MINUTE);
    restart();
  }
  serverRuns(5 * HOUR);
  CHECK(gServerTexts.size() == 1);
}

// The sweep that sends the text saves the mark itself, in the same pass, whatever the wait of the
// periodic save is at that moment: a restart may come before that save's turn. It saves once, and
// nothing more for as long as the silence lasts.
static void testTheSweepSavesTheMark() {
  start("the sweep saves the mark");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  CHECK(!gClientMetadataDirty);
  // (two saves so far: the client's first entry at the first sweep, and the mark)
  CHECK(gMetadataSaves == 2);
  serverRuns(100 * HOUR);
  CHECK(gMetadataSaves == 2);  // four more days of the silence, hour after hour
  // After seven days the sweep asks for the client's removal to be approved, and saves that as
  // well. The two marks are apart: the text does not come again for it.
  serverRuns(200 * HOUR);
  const ClientMetadata *meta = findClientMetadata(NORTH);
  CHECK(meta != nullptr && meta->staleDeletionPending && meta->staleAlertSent);
  CHECK(gMetadataSaves == 3 && gServerTexts.size() == 1);
  restart();
  meta = findClientMetadata(NORTH);
  CHECK(meta != nullptr && meta->staleDeletionPending && meta->staleAlertSent);

  // The file was saved a moment before every pass, as a page's save of an entry does: by the gate
  // alone a change would have to wait for five minutes after such a save.
  start("the mark does not wait for the periodic save");
  report(NORTH, "North Lease");
  for (int minute = 0; minute < 60 * 60 && gServerTexts.empty(); ++minute) {
    gClientMetadataDirty = true;
    saveClientMetadataCache();
    CHECK(!markedInFile(NORTH));
    serverRuns(MINUTE);
  }
  CHECK(gServerTexts.size() == 1);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  restart();
  serverRuns(100 * HOUR);
  CHECK(gServerTexts.size() == 1);
}

// The server restarts in the silence, and the client reports again after that: the text that it
// does comes all the same (it was lost with the mark), once, and the sweep saves that the mark
// is gone.
static void testTheClientReportsAgainAfterARestart() {
  for (int saveEachMinute = 0; saveEachMinute < 2; ++saveEachMinute) {
    start(saveEachMinute ? "reports again after a restart, the file saved before every pass"
                         : "reports again after a restart");
    report(NORTH, "North Lease");
    serverRunsUntilTexts(1);
    serverRuns(10 * HOUR);
    restart();
    serverRuns(5 * HOUR);
    report(NORTH, "North Lease");
    for (int minute = 0; minute < 3 * 60 && gServerTexts.size() < 2; ++minute) {
      if (saveEachMinute) {  // (as in testTheSweepSavesTheMark(): the sweep's save does not wait for the gate)
        gClientMetadataDirty = true;
        saveClientMetadataCache();
        CHECK(markedInFile(NORTH));
      }
      serverRuns(MINUTE);
    }
    CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack);
    CHECK(!marked(NORTH) && !markedInFile(NORTH));
    restart();
    CHECK(!marked(NORTH));
    serverRuns(30 * HOUR);
    CHECK(gServerTexts.size() == 2);  // neither text again
  }
  // The restart falls between the report and the sweep that sees it
  start("a restart between the report and the sweep");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  serverRuns(10 * HOUR + 20 * MINUTE);
  report(NORTH, "North Lease");
  restart();
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack);
  restart();
  serverRuns(30 * HOUR);
  CHECK(gServerTexts.size() == 2);
}

// A file that a server from before the mark was saved wrote has none. Nothing says whether the text
// of a silence that is under way went out, and the text is not held back on a guess: it comes once
// more, an hour after the start of the first build that saves the mark, and not after that.
static void testAFileFromBeforeTheMark() {
  start("a file from before the mark");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  serverRuns(30 * HOUR);
  const std::string mark = ",\"sas\":true";
  const size_t at = gMetadataFile.find(mark);
  CHECK(at != std::string::npos && gMetadataFile.find(mark, at + 1) == std::string::npos);
  if (at == std::string::npos) return;
  gMetadataFile.erase(at, mark.size());  // as the older server wrote the entry
  restart();
  CHECK(!marked(NORTH));
  serverRuns(59 * MINUTE);
  CHECK(gServerTexts.size() == 1);
  serverRuns(3 * MINUTE);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back().compare(0, 27, "Client stale: North Lease (") == 0);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  restart();
  serverRuns(100 * HOUR);
  CHECK(gServerTexts.size() == 2);
}

// Two clients: the mark is its client's own, in memory and in the file.
static void testEachClientsOwnMark() {
  start("each client's own mark");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  for (int day = 0; day < 3; ++day) {  // Creek Pad reports every day, North Lease is silent
    serverRuns(24 * HOUR);
    report(CREEK, "Creek Pad");
  }
  CHECK(gServerTexts.size() == 1 && gServerTexts[0] == kNorthSilent);
  CHECK(marked(NORTH) && !marked(CREEK));
  CHECK(markedInFile(NORTH) && !markedInFile(CREEK));
  restart();
  CHECK(marked(NORTH) && !marked(CREEK));
  // Now Creek Pad is silent too
  serverRuns(60 * HOUR);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back().compare(0, 25, "Client stale: Creek Pad (") == 0);
  CHECK(markedInFile(NORTH) && markedInFile(CREEK));
  restart();
  report(NORTH, "North Lease");
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 3 && gServerTexts.back() == kNorthBack);
  CHECK(!markedInFile(NORTH) && markedInFile(CREEK));
  restart();
  CHECK(!marked(NORTH) && marked(CREEK));
  serverRuns(20 * HOUR);
  CHECK(gServerTexts.size() == 3);
}

// The mark is one of the fields that may not wait like a reading (clientMetadataKeyHash()). The
// sweep's own save can fail. The text is not sent again for that while the server runs on. And
// the mark is saved at the first sweep after anything raises the file's flag again, and not hours
// later with the readings: until then a restart would bring the text again.
static void testAMarkWhoseSaveFailed() {
  start("the hash reads the mark");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  ClientMetadata *meta = findClientMetadata(NORTH);
  CHECK(meta != nullptr);
  if (meta == nullptr) return;
  const uint32_t without = clientMetadataKeyHash();
  meta->staleAlertSent = true;
  const uint32_t with = clientMetadataKeyHash();
  meta->staleAlertSent = false;
  CHECK(with != without && clientMetadataKeyHash() == without);

  start("a mark whose save failed");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(24 * HOUR);
  report(CREEK, "Creek Pad");
  serverRuns(23 * HOUR + 30 * MINUTE);
  report(CREEK, "Creek Pad");
  saveClientMetadataCache();  // a save of the file two hours before the text, which works
  const unsigned saves = gMetadataSaves;
  gMetadataSaveFails = true;
  serverRunsUntilTexts(1);
  gMetadataSaveFails = false;
  CHECK(gServerTexts.size() == 1 && gServerTexts[0].compare(0, 27, "Client stale: North Lease (") == 0);
  CHECK(marked(NORTH) && !markedInFile(NORTH) && gMetadataSaves == saves);
  serverRuns(30 * MINUTE);
  report(CREEK, "Creek Pad");  // a reading of another client's: the file's flag is up again
  CHECK(!markedInFile(NORTH));
  serverRuns(62 * MINUTE);  // the next sweep, three and a half hours after the file's last save
  CHECK(markedInFile(NORTH) && gMetadataSaves == saves + 1);
  CHECK(gServerTexts.size() == 1);
  restart();
  serverRuns(20 * HOUR);
  CHECK(gServerTexts.size() == 1);
}

// ---------------------------------------------------------------------------------------------
// A text that nobody got
// ---------------------------------------------------------------------------------------------

static std::string answerTo(const char *from, const char *words);  // (below, with the replies)

static std::string silentFor(const char *site, const char *clientUid, double since) {
  char text[160];
  snprintf(text, sizeof(text), "Client stale: %s (%s) - no data for %.1f hours.", site, clientUid,
           (gNow - since) / 3600.0);
  return text;
}

// The mark says that the text is out. A text that the Notecard took for no number is not: the
// mark stays as it was, and the next sweep tries again, an hour later (three sweeps at the most:
// testThreeTriesAtTheMost()). With the mark saved, nothing else would bring such a text: before,
// a restart did, as it brought every text again.
static void testATextThatNobodyGot() {
  start("a text that the Notecard did not take");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  CHECK(gNow - T0 >= 49 * HOUR && gNow - T0 < 50 * HOUR + 2 * MINUTE);
  // Nobody has it, and nothing says that anybody does, in memory or in the file
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  // The next sweep tries once more
  unsigned sweeps = gSweeps;
  serverRunsUntilTries(2);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);  // no text of the client's silence stands yet
  // The Notecard takes it at the third: the text is out, with the silence as long as it is by
  // then, and the mark is set and saved in the same sweep
  gTextFate = TEXT_OUT;
  sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 1 && gServerTexts[0] == silentFor("North Lease", NORTH, T0));
  CHECK(gNow - T0 > 51 * HOUR);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  // ... and that was this silence's last try
  serverRuns(60 * HOUR);
  CHECK(gTextTries == 3 && gServerTexts.size() == 1);

  // A restart while the text waits loses nothing: the file has no mark, and the first sweep
  // after the start tries again. The count of the tries is in memory and starts over: two more
  // that reach nobody leave the text owed.
  start("a restart while a text waits");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  restart();
  CHECK(!marked(NORTH));
  serverRunsUntilTries(4);
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(5);
  CHECK(gServerTexts.size() == 1 && gServerTexts[0] == silentFor("North Lease", NORTH, T0));
  CHECK(marked(NORTH) && markedInFile(NORTH));
  restart();
  serverRuns(60 * HOUR);
  CHECK(gTextTries == 5 && gServerTexts.size() == 1 && marked(NORTH));

  // (Nobody is there to send it to: testNobodyIsThereToGetTheText().)

  // A text that one of its recipients got is out: who got it is not kept, and another try would
  // bring it to that number again
  start("a text that one of two numbers got");
  report(NORTH, "North Lease");
  gTextFate = TEXT_FOR_SOME;
  serverRunsUntilTries(1);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && markedInFile(NORTH));
  serverRuns(60 * HOUR);
  CHECK(gTextTries == 1 && gServerTexts.size() == 1);

  // The text that the client reports again waits in the same way. Its mark stays until it is
  // out, in memory and in the file, so that a restart does not lose it either
  start("the text that the client reports again is not taken");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(gTextTries == 1 && marked(NORTH));
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 2);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && markedInFile(NORTH));
  restart();
  CHECK(marked(NORTH));
  serverRunsUntilTries(4);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && markedInFile(NORTH));
  gTextFate = TEXT_OUT;
  sweeps = gSweeps;
  serverRunsUntilTries(5);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 2 && gServerTexts[1] == kNorthBack);
  CHECK(!marked(NORTH) && !markedInFile(NORTH));
  restart();
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 5 && gServerTexts.size() == 2);
}

// While the Notecard does not answer, the sweep sends no text at all: each try would hold loop()
// for as long as the Notecard's library takes to give its requests up, and a server whose
// Notecard is silent hears of no client, so every client's text would come due. The texts wait
// for the first sweep after the Notecard is back.
static void testNoTextWhileTheNotecardIsSilent() {
  start("no text while the Notecard does not answer");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(40 * HOUR);
  gNotecardAvailable = false;
  serverRuns(40 * HOUR);
  CHECK(gTextTries == 0 && !marked(NORTH) && !marked(CREEK));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  // It is back, and nothing was heard of the two clients: both texts go out in the next sweep
  gNotecardAvailable = true;
  unsigned sweeps = gSweeps;
  serverRunsUntilTries(2);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 2 && gServerTexts[0] == silentFor("North Lease", NORTH, T0));
  CHECK(gServerTexts.size() == 2 && gServerTexts[1] == silentFor("Creek Pad", CREEK, T0));
  CHECK(marked(NORTH) && marked(CREEK) && markedInFile(NORTH) && markedInFile(CREEK));
  // The text that a client reports again waits for the Notecard as well, with its mark
  report(NORTH, "North Lease");
  gNotecardAvailable = false;
  serverRuns(5 * HOUR);
  CHECK(gTextTries == 2 && marked(NORTH) && markedInFile(NORTH));
  gNotecardAvailable = true;
  sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 3 && gServerTexts[2] == kNorthBack && !marked(NORTH) && marked(CREEK));

  // A client that was heard of when the Notecard came back, before the sweep ran, was never
  // silent to the server's knowledge beyond what it then knows: no text of it
  start("heard again before the sweep after the Notecard is back");
  report(NORTH, "North Lease");
  serverRuns(40 * HOUR);
  gNotecardAvailable = false;
  serverRuns(40 * HOUR);
  gNotecardAvailable = true;
  report(NORTH, "North Lease");
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 0 && !marked(NORTH));
}

// One try in a sweep that reaches nobody is the most. With two texts due, the second waits
// behind the first that was not taken, whichever of the two kinds each is, and both go out in
// the first sweep whose first try is taken.
static void testOneLostTryInASweep() {
  start("two texts are due and the first is not taken");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  unsigned sweeps = gSweeps;
  serverRunsUntilTries(2);
  CHECK(gSweeps == sweeps + 1);  // one try in a sweep, not one for each client
  CHECK(gServerTexts.empty() && !marked(NORTH) && !marked(CREEK));
  gTextFate = TEXT_OUT;
  sweeps = gSweeps;
  serverRunsUntilTries(4);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 2 && marked(NORTH) && marked(CREEK) && markedInFile(NORTH) && markedInFile(CREEK));
  CHECK(gServerTexts.size() == 2 && gServerTexts[0] == silentFor("North Lease", NORTH, T0) &&
        gServerTexts[1] == silentFor("Creek Pad", CREEK, T0));

  // The first client's text that it reports again is owed, and the second client's silence is
  // past its 49 hours at the same sweep
  start("a text is owed and another comes due");
  report(NORTH, "North Lease");
  serverRuns(10 * HOUR);
  const double creekHeard = gNow;
  report(CREEK, "Creek Pad");
  serverRunsUntilTexts(1);
  CHECK(marked(NORTH) && gTextTries == 1);
  serverRuns(550 * MINUTE);  // to the minute after the last sweep before the second one's 49 hours are over
  CHECK(gTextTries == 1 && gNow - creekHeard < 49 * HOUR && gNow + 60 * MINUTE - creekHeard > 49 * HOUR);
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 2);  // the first client's text at each, and the second one's waits behind it
  CHECK(gNow - creekHeard > 50 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && !marked(CREEK));
  gTextFate = TEXT_OUT;
  sweeps = gSweeps;
  serverRunsUntilTexts(3);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 3 && gServerTexts[1] == kNorthBack &&
        gServerTexts[2] == silentFor("Creek Pad", CREEK, creekHeard));
  CHECK(!marked(NORTH) && marked(CREEK) && !markedInFile(NORTH) && markedInFile(CREEK));

  // ... and the other way round: the second client's text is the one that is not taken, after
  // the first one's went out in the same sweep
  start("the second of two texts is not taken");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(48 * HOUR);
  gTextFate = TEXT_FOR_SOME;  // (out for the stand-in's count, with a number left that a later try may reach)
  serverRunsUntilTries(2);
  CHECK(gServerTexts.size() == 2 && marked(NORTH) && marked(CREEK));
}

// ---------------------------------------------------------------------------------------------
// Three sweeps try a text, and no more
// ---------------------------------------------------------------------------------------------

// How many lines of the log begin with these words. They are the sweep's, with this level.
static size_t logged(const char *begins, const char *level) {
  size_t count = 0;
  for (const LogLine &line : gLog) {
    if (line.text.compare(0, strlen(begins), begins) == 0) {
      CHECK(line.level == level && line.source == "stale");
      ++count;
    }
  }
  return count;
}

// A text that reaches nobody is tried by the next sweep, and by the one after it. The third try
// that reaches nobody is the last of this run of the server: the text is given up. Tried hour
// after hour without an end, a text would hold loop() at every sweep for as long as the
// Notecard's library takes to give its requests up; and a try whose answer was lost may have
// gone out, so the same text would come hour after hour, which the mark is there to end.
static void testThreeTriesAtTheMost() {
  start("a text that nobody ever gets");
  CHECK(STALE_TEXT_TRIES == 3);
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  unsigned sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 1);
  // Given up. Nobody was told, and nothing says that anybody was: no mark, in memory or in the
  // file, and a SNOOZE is answered as where nobody is silent. No sweep of this run tries
  // again, also once the Notecard takes texts
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  gTextFate = TEXT_OUT;
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 3 && gServerTexts.empty() && !marked(NORTH));
  // ... and no text follows when the client reports again: nobody was told that it was silent
  report(NORTH, "North Lease");
  serverRuns(5 * HOUR);
  CHECK(gTextTries == 3 && gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));

  // A restart of the server starts the count over. Its sweeps try the text of a silence that is
  // still under way, three of them at the most again, and the mark follows the text that goes out
  start("a restart after a text was given up");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(3);
  serverRuns(10 * HOUR);
  restart();
  CHECK(!marked(NORTH));
  sweeps = gSweeps;
  serverRunsUntilTries(6);
  CHECK(gSweeps == sweeps + 3);
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 6 && gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  restart();
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(7);
  CHECK(gServerTexts.size() == 1 && gServerTexts.back() == silentFor("North Lease", NORTH, T0));
  CHECK(marked(NORTH) && markedInFile(NORTH));
  report(NORTH, "North Lease");
  serverRunsUntilTries(8);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack && !marked(NORTH) && !markedInFile(NORTH));

  // The text that a client reports again is given up after three tries as well. Its mark, which
  // says that the text of the silence went out, is taken back with the third: the client's next
  // silence is to have its text
  start("a text that the client reports again, which nobody ever gets");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  const double heard = gNow;
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(3);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  sweeps = gSweeps;
  serverRunsUntilTries(4);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 1 && !marked(NORTH) && !markedInFile(NORTH));
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 4);
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(5);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == silentFor("North Lease", NORTH, heard));
  CHECK(marked(NORTH) && markedInFile(NORTH));

  // The count is the client's own: the second client's text has its three tries after the
  // first one's, one in a sweep
  start("two clients' texts that nobody ever gets");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  sweeps = gSweeps;
  serverRunsUntilTries(3);
  CHECK(gSweeps == sweeps + 2);
  CHECK(logged("No text after 3 tries: Client stale: North Lease (", "warn") == 1 && logged("No text after ", "warn") == 1);
  serverRunsUntilTries(5);
  CHECK(gSweeps == sweeps + 4 && logged("No text after ", "warn") == 1);
  serverRunsUntilTries(6);
  CHECK(gSweeps == sweeps + 5);
  CHECK(logged("No text after 3 tries: Client stale: Creek Pad (", "warn") == 1 && logged("No text after ", "warn") == 2);
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 6 && gServerTexts.empty());
  CHECK(!marked(NORTH) && !marked(CREEK) && !markedInFile(NORTH) && !markedInFile(CREEK));

  // ... and of the text that is owed: each text begins at none, also after one that went out
  // at its third try
  start("the count starts over with every text");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(3);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(5);
  CHECK(marked(NORTH) && markedInFile(NORTH));  // two tries of the next text that reached nobody
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(6);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack && !marked(NORTH));

  // A sweep that tries nothing counts nothing: while the Notecard is known not to answer, a
  // text waits for as long as that lasts
  start("sweeps without a try are not counted");
  report(NORTH, "North Lease");
  serverRuns(40 * HOUR);
  gNotecardAvailable = false;
  serverRuns(40 * HOUR);
  CHECK(gTextTries == 0 && !marked(NORTH));
  gNotecardAvailable = true;
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  CHECK(!marked(NORTH));
  gNotecardAvailable = false;
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 2 && !marked(NORTH) && !markedInFile(NORTH));
  gNotecardAvailable = true;
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(3);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && markedInFile(NORTH));
}

// ---------------------------------------------------------------------------------------------
// The dashboard's log
// ---------------------------------------------------------------------------------------------

// The server's log on the dashboard has a line for a client that is silent, and one for a client
// that reports again, from the first sweep that finds it so: with the text where that goes out
// at once, and without it where the text waits, for the Notecard or behind another client's.
// The log is not the text, and works where the Notecard does not. One line each, not one with
// every try, and one more for a text that is given up.
static void testTheLogHasItsLineAtOnce() {
  start("the log: a text that goes out at once");
  report(NORTH, "North Lease");
  serverRuns(49 * HOUR);
  CHECK(gLog.empty());
  serverRunsUntilTexts(1);
  CHECK(gLog.size() == 1 && gLog.back().text == kNorthSilent && logged("Client stale: ", "warn") == 1);
  serverRuns(30 * HOUR);
  CHECK(gLog.size() == 1);
  report(NORTH, "North Lease");
  serverRunsUntilTexts(2);
  CHECK(gLog.size() == 2 && gLog.back().text == kNorthBack && logged("Client recovered: ", "info") == 1);
  serverRuns(30 * HOUR);
  CHECK(gLog.size() == 2);

  start("the log: a text that nobody ever gets");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  CHECK(gLog.size() == 1 && gLog.back().text == kNorthSilent && logged("Client stale: ", "warn") == 1);
  serverRunsUntilTries(2);
  CHECK(gLog.size() == 1);
  serverRunsUntilTries(3);  // given up, which the log says with the text as it then was
  CHECK(gLog.size() == 2 && logged("Client stale: ", "warn") == 1);
  CHECK(gLog.back().text == "No text after 3 tries: " + silentFor("North Lease", NORTH, T0) &&
        logged("No text after ", "warn") == 1);
  serverRuns(30 * HOUR);
  CHECK(gLog.size() == 2);
  report(NORTH, "North Lease");
  serverRuns(3 * HOUR);  // back: the log says so, and no text does
  CHECK(gLog.size() == 3 && gLog.back().text == kNorthBack && gLog.back().level == "info" && gTextTries == 3);
  serverRuns(30 * HOUR);
  CHECK(gLog.size() == 3);

  start("the log: a text that the client reports again, which nobody ever gets");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(4);
  CHECK(gLog.size() == 3 && gLog[1].text == kNorthBack && logged("Client recovered: ", "info") == 1);
  CHECK(gLog.back().text == std::string("No text after 3 tries: ") + kNorthBack && logged("No text after ", "warn") == 1);
  serverRuns(30 * HOUR);
  CHECK(gLog.size() == 3);

  start("the log: a text that goes out at a later try");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(3);
  // (the line is the first sweep's, with the hours of then)
  CHECK(gServerTexts.size() == 1 && gLog.size() == 1 && gLog.back().text == kNorthSilent);

  start("the log: while the Notecard is known not to answer");
  report(NORTH, "North Lease");
  serverRuns(48 * HOUR);
  gNotecardAvailable = false;
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 0 && gLog.size() == 1 && gLog.back().text == kNorthSilent && gLog.back().level == "warn");
  gNotecardAvailable = true;
  serverRunsUntilTexts(1);
  CHECK(gLog.size() == 1);
  report(NORTH, "North Lease");
  gNotecardAvailable = false;
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 1 && gLog.size() == 2 && gLog.back().text == kNorthBack && gLog.back().level == "info");
  gNotecardAvailable = true;
  serverRunsUntilTexts(2);
  CHECK(gLog.size() == 2);

  start("the log: behind another client's text");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  // The first sweep tried the first client's text alone, and the log has both lines
  CHECK(gLog.size() == 2 && logged("Client stale: North Lease (", "warn") == 1 &&
        logged("Client stale: Creek Pad (", "warn") == 1);
  gTextFate = TEXT_OUT;
  serverRunsUntilTexts(2);
  CHECK(gLog.size() == 2);

  // The log is in memory. After a restart it has no line of a silence whose text is out, as
  // nothing is owed of that; and of a text that is still owed it has this run's own line
  start("the log after a restart");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  restart();
  serverRuns(30 * HOUR);
  CHECK(gLog.empty());
  start("the log after a restart while a text waits");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(1);
  restart();
  CHECK(gLog.empty());
  serverRunsUntilTries(2);
  CHECK(gLog.size() == 1 && gLog.back().text == silentFor("North Lease", NORTH, T0));
}

// ---------------------------------------------------------------------------------------------
// A text that is owed no more
// ---------------------------------------------------------------------------------------------

// What a text would have told can be over before the text is out.
static void testATextThatIsOwedNoMore() {
  // A client that reports again while the text that it was silent waits: that text is owed no
  // more. The log, which had its line, says that the client is back. No text says so: nobody
  // was told that it was silent. Its next silence is a new one, with a line and three tries.
  start("heard again while the text that it is silent waits");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  report(NORTH, "North Lease");
  const double heard = gNow;
  serverRuns(3 * HOUR);
  CHECK(gTextTries == 2 && gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(gLog.size() == 2 && gLog.back().text == kNorthBack && gLog.back().level == "info");
  serverRuns(40 * HOUR);
  CHECK(gLog.size() == 2 && gTextTries == 2);
  serverRunsUntilTries(4);  // two tries of the new silence's text reach nobody, and a third is made
  CHECK(!marked(NORTH) && gLog.size() == 3 && logged("Client stale: ", "warn") == 2);
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(5);
  CHECK(gServerTexts.size() == 1 && gServerTexts.back() == silentFor("North Lease", NORTH, heard));
  CHECK(marked(NORTH) && markedInFile(NORTH) && gLog.size() == 3);

  // A client that falls silent again while the text that it reports again waits, which takes a
  // Notecard that is known not to answer for those 49 hours: the text that it is silent stands,
  // and is so again. Nothing more is owed, and the log says that the client is silent again.
  start("silent again while the text that it reports again waits");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  gNotecardAvailable = false;
  serverRuns(2 * HOUR);
  CHECK(gLog.size() == 2 && gLog.back().text == kNorthBack && marked(NORTH));
  serverRuns(50 * HOUR);
  CHECK(gTextTries == 1 && marked(NORTH) && markedInFile(NORTH));
  CHECK(gLog.size() == 3 && gLog.back().level == "warn" &&
        gLog.back().text.compare(0, 27, "Client stale: North Lease (") == 0);
  gNotecardAvailable = true;
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 1 && gLog.size() == 3);  // no text and no line: the one of the first silence stands
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  report(NORTH, "North Lease");
  serverRunsUntilTexts(2);
  CHECK(gServerTexts.back() == kNorthBack && !marked(NORTH) && !markedInFile(NORTH));
  // (with the reply's own line between them)
  CHECK(gLog.size() == 5 && gLog[3].source != "stale" && gLog.back().text == kNorthBack);
  CHECK(logged("Client stale: ", "warn") == 2 && logged("Client recovered: ", "info") == 2);

  // ... and the tries that the text had are not counted against the one that follows the
  // second silence
  start("silent again after two tries of the text that it reports again");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(3);
  gNotecardAvailable = false;
  serverRuns(52 * HOUR);
  CHECK(gTextTries == 3 && marked(NORTH) && logged("Client stale: ", "warn") == 2);
  gNotecardAvailable = true;
  serverRuns(5 * HOUR);
  CHECK(gTextTries == 3);
  report(NORTH, "North Lease");
  serverRunsUntilTries(5);
  CHECK(marked(NORTH) && markedInFile(NORTH) && logged("Client recovered: ", "info") == 2);
  gTextFate = TEXT_OUT;
  serverRunsUntilTries(6);
  CHECK(gServerTexts.size() == 2 && gServerTexts.back() == kNorthBack && !marked(NORTH));
}

// ---------------------------------------------------------------------------------------------
// Nobody is there to get the text
// ---------------------------------------------------------------------------------------------

// No number is on the list that the text goes to, or each of them opted out. The mark says that
// somebody was told, and nobody was: it was set all the same, and saved since this change, so
// that the first number entered during the silence heard nothing of it, and was told later that
// the client reports again.
static void testNobodyIsThereToGetTheText() {
  // Nothing says that anybody was told, in memory or in the file, and the text stays owed: every
  // sweep looks whether somebody is there by now, which asks nothing of the Notecard and is no
  // try that counts. The log has the line of the first sweep, and no other.
  start("nobody is there to get the text");
  report(NORTH, "North Lease");
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(1);
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  unsigned sweeps = gSweeps;
  serverRunsUntilTries(11);
  CHECK(gSweeps == sweeps + 10);  // one look with every sweep
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(logged("Client stale: ", "warn") == 1 && logged("No text after ", "warn") == 0);
  // A restart changes nothing of it: the file has no mark, and the sweeps look on
  restart();
  CHECK(!marked(NORTH));
  serverRunsUntilTries(13);
  CHECK(gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(logged("Client stale: ", "warn") == 1 && logged("No text after ", "warn") == 0);
  // Somebody is entered. The next sweep's text is theirs, with the silence as long as it is by
  // then, and the mark is set and saved with it
  gTextFate = TEXT_OUT;
  sweeps = gSweeps;
  serverRunsUntilTexts(1);
  CHECK(gSweeps == sweeps + 1 && gTextTries == 14);
  CHECK(gServerTexts[0] == silentFor("North Lease", NORTH, T0) && gNow - T0 > 60 * HOUR);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 14 && gServerTexts.size() == 1);

  // A look that finds nobody there is no try: the three that a text has are all still to come
  start("nobody there, and then a Notecard that takes no text");
  report(NORTH, "North Lease");
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(6);
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(8);
  CHECK(logged("No text after ", "warn") == 0);
  serverRunsUntilTries(9);
  CHECK(logged("No text after ", "warn") == 1 && !marked(NORTH) && !markedInFile(NORTH));
  serverRuns(20 * HOUR);
  CHECK(gTextTries == 9 && gServerTexts.empty());

  // ... and the tries that reached nobody are kept over such looks: it is the same text
  start("two tries that reach nobody, and then nobody there");
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(2);
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(7);
  CHECK(logged("No text after ", "warn") == 0 && logged("Client stale: ", "warn") == 1);
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(8);
  CHECK(logged("No text after ", "warn") == 1);
  serverRuns(20 * HOUR);
  CHECK(gTextTries == 8 && gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));

  // Nothing waits behind a text that nobody is there to get: the sweep goes on to the next
  // client's, which the same list answers at once
  start("two clients' texts, and nobody there to get them");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  gTextFate = TEXT_FOR_NOBODY;
  serverRuns(49 * HOUR);
  CHECK(gTextTries == 0);
  sweeps = gSweeps;
  serverRunsUntilTries(2);
  CHECK(gSweeps == sweeps + 1);  // both in the first sweep that finds the two silent
  serverRunsUntilTries(4);
  CHECK(gSweeps == sweeps + 2 && !marked(NORTH) && !marked(CREEK));
  gTextFate = TEXT_OUT;
  serverRunsUntilTexts(2);
  CHECK(gSweeps == sweeps + 3 && gTextTries == 6);
  CHECK(marked(NORTH) && marked(CREEK) && markedInFile(NORTH) && markedInFile(CREEK));

  // A client that reports again while nobody is there to be told that it was silent: nothing is
  // owed any more, and no text of either kind goes out once somebody is entered. The log says
  // that the client is back.
  start("heard again while nobody is there to get the text");
  report(NORTH, "North Lease");
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(3);
  report(NORTH, "North Lease");
  gTextFate = TEXT_OUT;
  serverRuns(10 * HOUR);
  CHECK(gTextTries == 3 && gServerTexts.empty() && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(gLog.size() == 2 && gLog.back().text == kNorthBack && gLog.back().level == "info");

  // The text that a client reports again is for those who were told that it was silent. With
  // none of them left on the list it is owed no more: the mark is taken back at the first look,
  // in memory and in the file, the log has its line, and the sweeps do not come back to it.
  start("the text that the client reports again, and nobody left to get it");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  report(NORTH, "North Lease");
  const double heard = gNow;
  gTextFate = TEXT_FOR_NOBODY;
  sweeps = gSweeps;
  serverRunsUntilTries(2);
  CHECK(gSweeps == sweeps + 1);
  CHECK(gServerTexts.size() == 1 && !marked(NORTH) && !markedInFile(NORTH));
  CHECK(logged("Client recovered: ", "info") == 1);
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 2 && logged("Client recovered: ", "info") == 1);
  // The client's next silence has its text, once somebody is there to get it
  serverRunsUntilTries(5);
  CHECK(gServerTexts.size() == 1 && !marked(NORTH) && logged("Client stale: ", "warn") == 2);
  gTextFate = TEXT_OUT;
  serverRunsUntilTexts(2);
  CHECK(gServerTexts.back() == silentFor("North Lease", NORTH, heard));
  CHECK(marked(NORTH) && markedInFile(NORTH));

  // ... the same where the server restarted in between, by the file's mark
  start("nobody left to get it, after a restart");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  restart();
  CHECK(marked(NORTH));
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(2);
  CHECK(gServerTexts.size() == 1 && !marked(NORTH) && !markedInFile(NORTH));
  restart();
  CHECK(!marked(NORTH));
  serverRuns(30 * HOUR);
  CHECK(gTextTries == 2);

  // ... and after tries that reached nobody. The text is not given up: it is owed no more, and
  // the text of the client's next silence has three tries of its own
  start("two tries of the text that the client reports again, and then nobody left");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  report(NORTH, "North Lease");
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(3);
  CHECK(marked(NORTH) && markedInFile(NORTH));
  gTextFate = TEXT_FOR_NOBODY;
  serverRunsUntilTries(4);
  CHECK(!marked(NORTH) && !markedInFile(NORTH) && logged("No text after ", "warn") == 0);
  gTextFate = TEXT_NOT_TAKEN;
  serverRunsUntilTries(6);
  CHECK(logged("No text after ", "warn") == 0 && !marked(NORTH));
  serverRunsUntilTries(7);
  CHECK(logged("No text after ", "warn") == 1 && !marked(NORTH) && !markedInFile(NORTH));
}

// The sweep's texts go through the sketch's own sendServerSmsAlert(): to the list for the
// server's events where it has an entry, to the alarms' list otherwise, also where the contacts
// do not read. phoneReceivesServerTexts() finds the numbers of an answer in the same way.
static void testTheListOfTheSweepsTexts() {
  start("the list that the sweep's texts go to");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(gTextLists.size() == 1 && gTextLists[0] == "serverSmsRecipients");
  report(NORTH, "North Lease");
  serverRunsUntilTexts(2);
  CHECK(gTextLists.size() == 2 && gTextLists[1] == "serverSmsRecipients");

  start("the alarms' list where the server's own is empty");
  gContacts = "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Dana\",\"phone\":\"+15555550101\"}],"
              "\"smsAlertRecipients\":[\"c1\"],\"serverSmsRecipients\":[]}";
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(gTextLists.size() == 1 && gTextLists[0] == "smsAlertRecipients");

  start("the alarms' list where there is no list of the server's own");
  gContacts = "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Dana\",\"phone\":\"+15555550101\"}],"
              "\"smsAlertRecipients\":[\"c1\"]}";
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(gTextLists.size() == 1 && gTextLists[0] == "smsAlertRecipients");

  start("the alarms' list where the contacts do not read");
  gContacts = "{\"contacts\":[";
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(gTextLists.size() == 1 && gTextLists[0] == "smsAlertRecipients");
}

// ---------------------------------------------------------------------------------------------
// A SNOOZE that answers the text
// ---------------------------------------------------------------------------------------------

static void reply(const char *from, const char *words) {
  JsonDocument doc;
  doc["from"] = from;
  doc["body"] = words;
  handleSmsInbound(doc, gNow);
}

// The one answer that a reply brought, "" for none (and a failed check for more than one)
static std::string answerTo(const char *from, const char *words) {
  gAnswers.clear();
  reply(from, words);
  CHECK(gAnswers.size() <= 1);
  if (gAnswers.empty()) return "";
  CHECK(gAnswers[0].to == from);
  return gAnswers[0].text;
}

static void testASnoozeThatAnswersTheText() {
  start("a SNOOZE that answers the text");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  // Nobody is silent
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  serverRuns(30 * HOUR);
  report(CREEK, "Creek Pad");
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);  // silent for 30 hours: no text of that has gone out
  serverRuns(21 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  // The text stands. Dana got it, and is told what that text is
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  CHECK(answerTo(DANA, " snooze\n") == kNoAlarmsAndTheText);
  CHECK(answerTo("5555550101", "Snooze please") == kNoAlarmsAndTheText);  // her number, another way
  // ... and the reply paused nothing and saved nothing of the client
  CHECK(gBroadcasts.empty() && marked(NORTH) && gServerTexts.size() == 1);
  // An UNSNOOZE is no answer to that text
  CHECK(answerTo(DANA, "UNSNOOZE") == kNoAlarms);
  // Lee gets the alarms' texts alone, so never got this one
  CHECK(answerTo(LEE, "SNOOZE") == kNoAlarms);
  // A number that nobody entered gets no answer at all
  CHECK(answerTo(STRANGER, "SNOOZE") == "");
  CHECK(answerTo(STRANGER, "UNSNOOZE") == "");
  // Other words are as before
  CHECK(answerTo(DANA, "HELP") == "" && answerTo(DANA, "thanks") == "");
  // After a restart in the silence the answer is the same: the mark is back
  restart();
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  // Dana has replied STOP: no text of the server's goes to her number
  gContacts = std::string(kContacts);
  gContacts.insert(gContacts.size() - 1, ",\"smsOptOut\":[\"+15555550101\"]");
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  gContacts = kContacts;
  // The client reports again, and the sweep takes the mark back
  report(NORTH, "North Lease");
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 2 && !marked(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);

  // Where the server's own list is empty, its texts go to the alarms' list: Lee got this one too
  start("the server's texts go to the alarms' list");
  gContacts = "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Dana\",\"phone\":\"+15555550101\"},"
              "{\"id\":\"c2\",\"name\":\"Lee\",\"phone\":\"(555) 555-0102\"}],"
              "\"smsAlertRecipients\":[\"c2\"],\"serverSmsRecipients\":[]}";
  report(NORTH, "North Lease");
  serverRunsUntilTexts(1);
  CHECK(answerTo(LEE, "SNOOZE") == kNoAlarmsAndTheText);
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);  // a contact who is on neither list
  // ... and where no contact is on a list, to the two numbers of the server's first settings
  gContacts = "{\"contacts\":[{\"id\":\"c1\",\"name\":\"Dana\",\"phone\":\"+15555550101\"},"
              "{\"id\":\"c2\",\"name\":\"Lee\",\"phone\":\"(555) 555-0102\"}]}";
  CHECK(answerTo(LEE, "SNOOZE") == kNoAlarms);
  strlcpy(gConfig.smsSecondary, "555-555-0102", sizeof(gConfig.smsSecondary));
  CHECK(answerTo(LEE, "SNOOZE") == kNoAlarmsAndTheText);
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);

  // The silent client is any one of the server's, not its first
  start("the second client is the silent one");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  for (int day = 0; day < 3; ++day) {
    serverRuns(24 * HOUR);
    report(NORTH, "North Lease");
  }
  CHECK(gServerTexts.size() == 1 && !marked(NORTH) && marked(CREEK));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
}

// The hourly look goes by a client's sensors, and passes a client over none of whose sensors is
// left in the registry with a time: they were removed, or a full registry gave their places to
// other sensors. Such a client's mark stays, and brings the text that it reports again once a
// sensor of it is heard. Until then the look follows no text of it up, and a SNOOZE is answered
// as it is where nobody is silent: a mark that nothing looks at does not change the answers.
static void testAMarkedClientWithoutSensors() {
  start("a marked client whose sensor made room");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(30 * HOUR);
  report(CREEK, "Creek Pad");
  serverRuns(21 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH) && markedInFile(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  // The other client's sensors fill the registry, and one more takes the place of the sensor that
  // was heard of longest ago: the silent client's only one
  for (unsigned sensor = 2; sensor <= MAX_SENSOR_RECORDS; ++sensor) {
    SensorRecord *more = upsertSensorRecord(CREEK, (uint8_t)sensor);
    CHECK(more != nullptr);
    if (more == nullptr) return;
    strlcpy(more->site, "Creek Pad", sizeof(more->site));
  }
  CHECK(gSensorRecordCount == MAX_SENSOR_RECORDS && findSensorByHash(NORTH, 1) == nullptr);
  CHECK(marked(NORTH));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  // The look passes the client over: no text of it, and its mark stays, over a restart too
  serverRuns(30 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  restart();
  CHECK(marked(NORTH) && findSensorByHash(NORTH, 1) == nullptr);
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  // The other client falls silent in its turn. Its text stands, behind an entry that is passed over
  serverRunsUntilTexts(2);
  CHECK(marked(NORTH) && marked(CREEK));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  // The first client reports again: the text of that comes, and its mark is taken back
  report(NORTH, "North Lease");
  serverRunsUntilTexts(3);
  CHECK(gServerTexts.size() == 3 && gServerTexts[2] == kNorthBack);
  CHECK(!marked(NORTH) && !markedInFile(NORTH) && marked(CREEK));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  report(CREEK, "Creek Pad");
  serverRunsUntilTexts(4);
  CHECK(!marked(NORTH) && !marked(CREEK));
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);

  // A record without a time is no word of its client either: the look takes a client's silence
  // from the latest time of its sensors, and passes a client over that has none
  start("a marked client whose sensor has no time");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(30 * HOUR);
  report(CREEK, "Creek Pad");
  serverRuns(21 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  SensorRecord *rec = findSensorByHash(NORTH, 1);
  CHECK(rec != nullptr);
  if (rec == nullptr) return;
  const double heard = rec->lastUpdateEpoch;
  rec->lastUpdateEpoch = 0.0;
  CHECK(sensorHeardEpoch(*rec) == 0.0);
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  // One sensor with a time is enough, whichever of the client's it is: the look watches the
  // client then, and the text stands
  SensorRecord *second = upsertSensorRecord(NORTH, 2);
  CHECK(second != nullptr);
  if (second == nullptr) return;
  second->lastUpdateEpoch = heard;
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  serverRuns(2 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  rec = findSensorByHash(NORTH, 1);
  second = findSensorByHash(NORTH, 2);
  CHECK(rec != nullptr && second != nullptr);
  if (rec == nullptr || second == nullptr) return;
  rec->lastUpdateEpoch = heard;
  second->lastUpdateEpoch = 0.0;
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  // ... and the time of a daily report that listed an alarm of the sensor is one
  rec->lastUpdateEpoch = 0.0;
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarms);
  second->alarmSeenEpoch = heard;
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
}

// A SNOOZE from a number that an active alarm texts pauses that alarm's reminders, as before, also
// while the text that a client is silent stands: the answer about that text is for a reply that
// found no alarm.
static void testASnoozeOfAnAlarm() {
  start("a SNOOZE of an alarm");
  report(NORTH, "North Lease");
  report(CREEK, "Creek Pad");
  serverRuns(30 * HOUR);
  report(CREEK, "Creek Pad");
  serverRuns(21 * HOUR);
  CHECK(gServerTexts.size() == 1 && marked(NORTH));
  SensorRecord *rec = findSensorByHash(CREEK, 1);
  CHECK(rec != nullptr);
  if (rec == nullptr) return;
  rec->alarmActive = true;
  strlcpy(rec->alarmType, "high", sizeof(rec->alarmType));
  CHECK(answerTo(LEE, "SNOOZE") == "");
  CHECK(gBroadcasts.size() == 1 && gBroadcasts[0] == "snoozed Creek Pad by Lee");
  rec = findSensorByHash(CREEK, 1);
  CHECK(rec != nullptr && rec->reminderSnoozeEpoch == gNow);
  CHECK(answerTo(DANA, "SNOOZE") == "Reminders are already snoozed.");
  CHECK(answerTo(DANA, "UNSNOOZE") == "");
  CHECK(gBroadcasts.size() == 2 && gBroadcasts[1] == "resumed Creek Pad by Dana");
  CHECK(marked(NORTH) && gServerTexts.size() == 1);
  // The alarm is over: what is left to answer is the text
  rec = findSensorByHash(CREEK, 1);
  if (rec == nullptr) return;
  rec->alarmActive = false;
  CHECK(answerTo(DANA, "SNOOZE") == kNoAlarmsAndTheText);
  CHECK(answerTo(LEE, "SNOOZE") == kNoAlarms);
}

// The answer is one text message's worth, in characters that every phone shows, and names the
// text as the text names itself. It begins with the whole of the answer that a reply gets which
// found no alarm: the server cannot tell which of its texts a SNOOZE answers, and that much is
// true of a SNOOZE that was meant for another one.
static void testTheAnswersWords() {
  gCase = "the answer's words";
  CHECK(strlen(kNoAlarmsAndTheText) <= 160);
  for (const char *c = kNoAlarmsAndTheText; *c != '\0'; ++c) {
    CHECK(isalnum((unsigned char)*c) || *c == ' ' || *c == '"' || *c == ':' || *c == '.' || *c == ',');
  }
  CHECK(strncmp(kNoAlarmsAndTheText, kNoAlarms, strlen(kNoAlarms)) == 0);
  CHECK(kNoAlarmsAndTheText[strlen(kNoAlarms)] == ' ');
  CHECK(strstr(kNoAlarmsAndTheText, "\"Client stale\"") != nullptr);
  CHECK(strncmp(kNorthSilent, "Client stale: ", 14) == 0);
}

// ---------------------------------------------------------------------------------------------
// The sketch's text, where the test takes something of it for granted
// ---------------------------------------------------------------------------------------------

static size_t countOf(const std::string &text, const char *what) {
  size_t count = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
    ++count;
  }
  return count;
}

static void testTheSketchIsAsTheTestTakesIt() {
  gCase = "the sketch's text";
  std::string text;
  FILE *file = fopen(SERVER_SKETCH, "rb");
  CHECK(file != nullptr);
  if (file == nullptr) return;
  char block[65536];
  for (size_t got; (got = fread(block, 1, sizeof(block), file)) > 0;) {
    text.append(block, got);
  }
  fclose(file);
  // The times of the gate, which the test writes out (kMetadataSaveTimes)
  CHECK(countOf(text, "static const flashsave::GateTimes kMetadataSaveTimes = {\n"
                      "  REGISTRY_SAVE_INTERVAL_MS, FLASH_METADATA_READINGS_SAVE_MS, REGISTRY_SAVE_INTERVAL_MS, "
                      "FLASH_SAVE_LOOK_MS\n"
                      "};\n") == 1);
  // loop()'s lines for the sweep, which serverRuns() runs
  CHECK(countOf(text, "  if (now - gLastStaleCheckMillis > STALE_CHECK_INTERVAL_MS) {\n"
                      "    gLastStaleCheckMillis = now;\n"
                      "    checkStaleClients();\n"
                      "  }\n") == 1);
  CHECK(countOf(text, "checkStaleClients();") == 2);  // with its declaration: nothing else runs the sweep
  // The sweep's two texts go to the recipients of the server's own events and nowhere else, so
  // those are the numbers that an answer about the text is for (phoneReceivesServerTexts())
  CHECK(countOf(text, "\"Client stale: %s (%s) - no data for %.1f hours.\",") == 1);
  CHECK(countOf(text, "        if (staleSweepTextOutNow(meta, message, \"warn\", &textsWait) > 0) {\n") == 1);
  CHECK(countOf(text, "        } else if (staleSweepTextOutNow(meta, recoveryMsg, \"info\", &textsWait) >= 0 || "
                      "staleSweepTextGivenUp(meta)) {\n") == 1);
  CHECK(countOf(text, "staleSweepTextOutNow(") == 5);  // nothing else sends them
  CHECK(countOf(text, "  const int out = staleSweepTextOut(message);\n") == 1);
  CHECK(countOf(text, "staleSweepTextOut(") == 4);
  CHECK(countOf(text, "  const uint8_t queued = sendServerSmsAlert(message, &failed);\n") == 1);
  // What is kept of a text that is owed, which nothing but the sweep's own functions touches
  CHECK(countOf(text, "staleTextLogged = ") == 2 && countOf(text, "staleTextTries") == 4);
  CHECK(countOf(text, "    meta.staleTextLogged = true;\n") == 1 && countOf(text, "  meta.staleTextLogged = false;\n") == 1);
  CHECK(countOf(text, "  ++meta.staleTextTries;\n") == 1 && countOf(text, "  meta.staleTextTries = 0;\n") == 1 &&
        countOf(text, "  return meta.staleTextTries >= STALE_TEXT_TRIES;\n") == 1);
  // sendSmsAlert() as the test's stand-in takes it, with what is left out of a call
  CHECK(countOf(text, "static uint8_t sendSmsAlert(const char *message, const char *alarmId = nullptr, "
                      "const char *listKey = \"smsAlertRecipients\",\n"
                      "                            bool *failed = nullptr, charger::Texted *texted = nullptr);\n") == 1);
  CHECK(countOf(text, "static uint8_t sendServerSmsAlert(const char *message, bool *failed = nullptr);\n") == 1);
  // The clients that the sweep passes over, which silentClientTextStands() passes over as well
  CHECK(countOf(text, "    if (totalSensors == 0 || latestUpdate <= 0.0) continue;\n") == 1);
  // Nothing but the sweep sets or clears the mark, and a start takes it from the file
  CHECK(countOf(text, "staleAlertSent = ") == 3);
  CHECK(countOf(text, "          meta.staleAlertSent = true;\n") == 1);
  CHECK(countOf(text, "          meta.staleAlertSent = false;\n") == 1);
  CHECK(countOf(text, "      meta.staleAlertSent = obj[\"sas\"] | false;\n") == 1);
}

int main() {
  testOneTextForOneSilence();
  testARestartRepeatsNothing();
  testTheSweepSavesTheMark();
  testTheClientReportsAgainAfterARestart();
  testAFileFromBeforeTheMark();
  testEachClientsOwnMark();
  testAMarkWhoseSaveFailed();
  testATextThatNobodyGot();
  testNoTextWhileTheNotecardIsSilent();
  testOneLostTryInASweep();
  testThreeTriesAtTheMost();
  testTheLogHasItsLineAtOnce();
  testATextThatIsOwedNoMore();
  testNobodyIsThereToGetTheText();
  testTheListOfTheSweepsTexts();
  testASnoozeThatAnswersTheText();
  testAMarkedClientWithoutSensors();
  testASnoozeOfAnAlarm();
  testTheAnswersWords();
  testTheSketchIsAsTheTestTakesIt();
  printf("silent_client: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
