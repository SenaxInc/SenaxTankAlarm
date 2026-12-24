// Host tests for the client's firmware update watch: a press of the USER button looks for a
// firmware update at once, then once a minute for 30 minutes and once more when they are up, in
// any power state, and applies the first one that it finds. A look stands for the check that
// loop() makes in that power state (the hourly one, or the daily one in LOW_POWER and
// CRITICAL_HIBERNATE), which counts its time from it. See README.md.
#include <cstdio>
#include <string>
#include <vector>

#include <Arduino.h>

// The sketch as it is built for the Opta (mbed), with the watchdog and the USER button (BTN_USER,
// in stub/Arduino.h).
#define ARDUINO_OPTA 1
#define TANKALARM_WATCHDOG_AVAILABLE 1

#include <update_watch_config.inc>  // SOLAR_INBOUND_INTERVAL_MINUTES, from TankAlarm_Config.h
#include <update_watch_solar.inc>   // SOLAR_LATE_REPLY_MS, from TankAlarm_Solar.h
#include <update_watch_enum.inc>    // the sketch's PowerState

// ---- The watchdog: counts its kicks ----
struct MbedWatchdogStandIn {
  int kicks = 0;
  void kick() { ++kicks; }
};
static MbedWatchdogStandIn mbedWatchdog;

// ---- The Notecard library, as far as the requests go: it keeps their names in order, and the
// mode that each hub.set asks for. While `answers` is false every request fails ----
struct J {
  std::string name;
  std::string mode;
};
static void JAddStringToObject(J *req, const char *key, const char *value) {
  if (std::string(key) == "mode") req->mode = value;
}
class Notecard {
 public:
  J *newRequest(const char *name) { return new J{name, ""}; }
  bool sendRequest(J *req) {
    requests.push_back(req->name);
    if (req->name == "hub.set") hubModes.push_back(req->mode);
    delete req;
    return answers;
  }
  J *requestAndResponse(J *req) {
    requests.push_back(req->name);
    delete req;
    return answers ? new J{"response", ""} : nullptr;
  }
  void deleteResponse(J *rsp) { delete rsp; }
  bool answers = true;
  std::vector<std::string> requests;
  std::vector<std::string> hubModes;
};

// ---- The client's configuration, as far as the hourly check goes ----
struct ClientConfig {
  bool solarPowered = true;
};
static ClientConfig gConfig;

// ---- The reader of the solar charger, as far as a pass's sleep goes (loopSleepMs()): whether a
// poll of the charger is still without its answer ----
struct SolarManagerStandIn {
  bool underWay = false;
  bool pollUnderWay() const { return underWay; }
};
static SolarManagerStandIn gSolarManager;

// ---- What the lifted code calls besides: declared here, defined below (they use its variables) ----
static void checkForFirmwareUpdate();
static void enableDfuMode();
static void addSerialLog(const char *message);

// The sketch's code, with the Opta's 32-bit unsigned long: its times start over after 49.7 days.
#define long int
#include <update_watch_lifted.inc>  // the button, the watch, the service window and what they use
#include <update_watch_loop.inc>    // dfuPass(now): loop()'s firmware update checks, as it has them
#undef long

// What the Notecard holds of a firmware update, as its dfu.status tells it.
enum CardUpdate { CARD_NONE, CARD_DOWNLOADING, CARD_READY };
static CardUpdate gCard = CARD_NONE;
static uint32_t gReadyAt = 0;   // a download is ready from this time on (with CARD_DOWNLOADING)
static bool gReadyAtSet = false;

static std::vector<uint32_t> gLooks;    // when checkForFirmwareUpdate() was called
static std::vector<uint32_t> gApplies;  // when enableDfuMode() was called
static bool gStagingWorks = true;       // enableDfuMode() stages the update (or fails)
static bool gRestarted = false;         // it did: the client restarts into the update
static std::vector<std::string> gRestoreModes;  // the hub mode that each try would put back
static std::vector<std::string> gSerialLog;

// checkForFirmwareUpdate(), as far as the sketch's sets its flag: an update that the Notecard has
// ready (newer than the firmware that runs, and not refused) is available. One that it is still
// downloading is not, nor is one that it does not have.
static void checkForFirmwareUpdate() {
  if (gCard == CARD_DOWNLOADING && gReadyAtSet && static_cast<int32_t>(hostMillis - gReadyAt) >= 0) {
    gCard = CARD_READY;
  }
  gLooks.push_back(hostMillis);
  gDfuUpdateAvailable = (gCard == CARD_READY);
}

// enableDfuMode(): stages the update and restarts the client into it, or fails, clears the flag
// and comes back, as the sketch's does. The Notecard still has the update after a staging that
// failed: the sketch's tells it to stop that update, but the request can be lost with the ones
// before it, and Notehub can send the update again. It keeps the hub mode that the sketch's would
// put back when the staging fails, which the sketch's takes from dfuRestoreHubMode() as it begins
// (extract.py checks that).
static void enableDfuMode() {
  gApplies.push_back(hostMillis);
  gRestoreModes.push_back(dfuRestoreHubMode());
  if (gStagingWorks) {
    gRestarted = true;
    return;
  }
  gDfuUpdateAvailable = false;
}

static void addSerialLog(const char *message) { gSerialLog.push_back(message); }

static int gChecks = 0;
static int gFailures = 0;
static const char *gCase = "";

#define CHECK(cond)                                                                  \
  do {                                                                               \
    ++gChecks;                                                                       \
    if (!(cond)) {                                                                   \
      ++gFailures;                                                                   \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, gCase, #cond); \
    }                                                                                \
  } while (0)

#define CHECK_EQ(a, b)                                                                     \
  do {                                                                                     \
    ++gChecks;                                                                             \
    const unsigned long checkA = static_cast<unsigned long>(a);                            \
    const unsigned long checkB = static_cast<unsigned long>(b);                            \
    if (checkA != checkB) {                                                                \
      ++gFailures;                                                                         \
      std::printf("%s:%d: [%s] CHECK_EQ failed: %s is %lu, %s is %lu\n", __FILE__, __LINE__, \
                  gCase, #a, checkA, #b, checkB);                                          \
    }                                                                                      \
  } while (0)

static bool printed(const char *text) { return Serial.printed.find(text) != std::string::npos; }

static int printedTimes(const char *text) {
  int n = 0;
  for (size_t at = Serial.printed.find(text); at != std::string::npos; at = Serial.printed.find(text, at + 1)) {
    ++n;
  }
  return n;
}

static int requestsNamed(const char *name) {
  int n = 0;
  for (const std::string &request : notecard.requests) n += (request == name);
  return n;
}

// What a pass of loop() does besides sleeping, in milliseconds.
static const uint32_t PASS_WORK_MS = 40;

// From the start of a pass to the start of the next, in the power state the client is in.
static uint32_t passMs() { return PASS_WORK_MS + loopSleepMs(); }

// One pass of loop(), as far as this goes: it reads the USER button, runs its firmware update
// checks, in that order as loop() does (extract.py checks it), and sleeps for its power state's
// time.
static void loopPass() {
  const uint32_t now = millis();
  checkUserButton(now);
  dfuPass(now);
  hostMillis += passMs();
}

// Passes until ms have gone by, or until the client restarts into new firmware.
static void runFor(uint32_t ms) {
  const uint32_t end = hostMillis + ms;
  while (static_cast<int32_t>(end - hostMillis) > 0 && !gRestarted) loopPass();
}

// The USER button held down for holdMs, then let go. Returns the time of the pass that takes the
// press: the second pass that reads the button down (the first begins its debounce).
static uint32_t press(uint32_t holdMs) {
  CHECK(holdMs > passMs());
  const uint32_t takenAt = hostMillis + passMs();
  hostButtonDown = true;
  runFor(holdMs);
  hostButtonDown = false;
  return takenAt;
}

// The client as the test begins: the button set up, in `state`, `start` ms after its start, its
// Notecard there and with no update, and the hourly and the daily check just made (so that only
// the watch looks, unless a test says otherwise).
static void reset(const char *name, PowerState state = POWER_STATE_NORMAL, uint32_t start = 3600000UL) {
  gCase = name;
  hostMillis = start;
  Serial.printed.clear();
  notecard = Notecard();
  mbedWatchdog = MbedWatchdogStandIn();
  gConfig = ClientConfig();
  gSolarManager = SolarManagerStandIn();
  gPowerState = state;
  gNotecardAvailable = true;
  gDfuUpdateAvailable = false;
  gDfuInProgress = false;
  gUpdateWatchOn = false;
  gUpdateWatchStart = 0;
  gUpdateWatchLastLook = 0;
  gCard = CARD_NONE;
  gReadyAt = 0;
  gReadyAtSet = false;
  gLooks.clear();
  gApplies.clear();
  gStagingWorks = true;
  gRestarted = false;
  gRestoreModes.clear();
  gServiceWindowActive = false;
  gServiceWindowUntil = 0;
  gNotecardInboundMinutes = 60;  // the Notecard has NORMAL's intervals
  gNotecardOutboundMinutes = 360;
  gSerialLog.clear();
  hostButtonDown = false;
  hostButtonMode = -1;
  initializeUserButton();
  gLastDfuCheckMillis = hostMillis;
  gLastDailyDfuCheckMillis = hostMillis;
}

// An update that the Notecard has ready when the button is pressed is applied in the pass that
// takes the press: the press syncs, starts the watch, and the watch looks at once.
static void testPressLooksAtOnce() {
  reset("a press looks at once");
  CHECK(Serial.printed == "USER button enabled (press to force hub.sync and look for a firmware update)\n");
  CHECK_EQ(hostButtonMode, INPUT_PULLUP);
  gCard = CARD_READY;
  runFor(10000);
  CHECK(gLooks.empty());  // no look without a press
  const uint32_t pressAt = press(300);
  CHECK_EQ(requestsNamed("hub.sync"), 1);
  CHECK(gServiceWindowActive);  // the press opened the service window: continuous mode
  CHECK_EQ(notecard.hubModes.size(), 1);
  if (notecard.hubModes.size() == 1) CHECK(notecard.hubModes[0] == "continuous");
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  if (gLooks.size() == 1) CHECK_EQ(gLooks[0], pressAt);
  if (gApplies.size() == 1) CHECK_EQ(gApplies[0], pressAt);
  CHECK(gRestarted);
  CHECK(!gUpdateWatchOn);
  CHECK(mbedWatchdog.kicks >= 1);
  CHECK(printed("USER button pressed - forcing hub.sync\n"
                "  Looking for a firmware update now and each minute for 30 min\n"
                "  hub.sync command sent\n"));
  CHECK(printed("USER button: applying available firmware update (MCUboot)...\n"));
  CHECK_EQ(gSerialLog.size(), 3);
  if (gSerialLog.size() == 3) {
    CHECK(gSerialLog[0] == "USER button hub.sync triggered");
    CHECK(gSerialLog[1] == "Service window opened (continuous mode)");
    CHECK(gSerialLog[2] == "USER button: applying firmware update");
  }
}

// With no update, the watch looks once a minute (at the first pass a minute or more after the
// last look) for 30 minutes from the press, then once more in the first pass after them, its last
// look, and ends. The hourly check counts its hour from the watch's last look: it looks an hour
// after it, and not before.
static void testLooksEachMinuteForHalfAnHour() {
  reset("a look a minute for 30 min");
  const uint32_t pressAt = press(300);
  runFor(31UL * 60000UL);
  CHECK_EQ(gLooks.size(), 31);
  if (!gLooks.empty()) CHECK_EQ(gLooks[0], pressAt);
  for (size_t k = 1; k + 1 < gLooks.size(); ++k) {
    CHECK(gLooks[k] - gLooks[k - 1] >= 60000UL);
    CHECK(gLooks[k] - gLooks[k - 1] < 60000UL + passMs());
  }
  if (gLooks.size() == 31) {
    CHECK(gLooks[29] - pressAt < 1800000UL);
    CHECK(gLooks[29] - pressAt >= 1800000UL - 60000UL - passMs());
    CHECK(gLooks[30] - pressAt >= 1800000UL);  // the last look, in the first pass after them
    CHECK(gLooks[30] - pressAt < 1800000UL + passMs());
  }
  CHECK(!gUpdateWatchOn);
  CHECK_EQ(printedTimes("USER button: no firmware update found, update watch ended\n"), 1);
  CHECK(gApplies.empty());
  CHECK_EQ(requestsNamed("hub.sync"), 1);
  // The hourly check, an hour after the watch's last look.
  const uint32_t lastLook = gLooks.empty() ? 0 : gLooks.back();
  CHECK_EQ(gLastDfuCheckMillis, lastLook);
  const uint32_t hourAt = lastLook + 3600000UL;
  runFor(hourAt - hostMillis);
  CHECK_EQ(gLooks.size(), 31);
  runFor(2UL * 60000UL);
  CHECK_EQ(gLooks.size(), 32);
  if (gLooks.size() == 32) {
    CHECK(gLooks.back() - lastLook > 3600000UL);
    CHECK(gLooks.back() - lastLook <= 3600000UL + passMs());
  }
}

// An update that the Notecard is still downloading at the press is applied at the first look
// after the download is done: within a minute and a pass of it.
static void testDownloadThenReady() {
  reset("download, then ready");
  gCard = CARD_DOWNLOADING;
  const uint32_t pressAt = hostMillis + passMs();
  gReadyAt = pressAt + 270000UL;  // 4.5 minutes after the press
  gReadyAtSet = true;
  press(300);
  runFor(10UL * 60000UL);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) {
    CHECK(gApplies[0] - gReadyAt < 60000UL + passMs());
    CHECK(static_cast<int32_t>(gApplies[0] - gReadyAt) >= 0);
  }
  CHECK_EQ(gLooks.size(), 6);  // at 0, 1, 2, 3 and 4 minutes, and the one that finds it ready
  CHECK(gRestarted);
}

// A staging that fails ends the watch: the same update is not tried each minute, though the
// Notecard still has it. The hourly check counts its hour from that look. Another press tries again.
static void testFailedStagingOncePerPress() {
  reset("failed staging, once per press");
  gCard = CARD_READY;
  gStagingWorks = false;
  const uint32_t pressAt = press(300);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) CHECK_EQ(gApplies[0], pressAt);
  runFor(20UL * 60000UL);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  CHECK(!gUpdateWatchOn);
  CHECK(!gRestarted);
  CHECK_EQ(gLastDfuCheckMillis, pressAt);
  const uint32_t againAt = press(300);
  CHECK_EQ(gLooks.size(), 2);
  CHECK_EQ(gApplies.size(), 2);
  if (gApplies.size() == 2) CHECK_EQ(gApplies[1], againAt);
  CHECK_EQ(requestsNamed("hub.sync"), 2);
}

// The hourly check falls due in the pass that takes the press (NORMAL): the watch's look stands
// for it, so it does not look again, nor try the update a second time after a staging that failed.
static void testHourlyDueAtThePress() {
  reset("hourly check due at the press");
  // Due from the press's second pass on (an hour and a millisecond after the last check), which
  // takes the press, and not in its first, which only begins the debounce.
  gLastDfuCheckMillis = hostMillis + passMs() - 3600000UL - 1UL;
  gCard = CARD_READY;
  gStagingWorks = false;
  const uint32_t pressAt = press(300);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  if (gLooks.size() == 1) CHECK_EQ(gLooks[0], pressAt);
  CHECK_EQ(gLastDfuCheckMillis, pressAt);
  runFor(5UL * 60000UL);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  CHECK(!printed("Auto-DFU: Applying"));
}

// The same for the daily check in LOW_POWER, with none made since the start: the watch's look
// stands for it, which then comes a day later. (The press is held over two passes, 30 s apart.)
static void testDailyDueAtThePress() {
  reset("daily check due at the press", POWER_STATE_LOW_POWER, DAILY_DFU_BOOT_GRACE_MS - 30040UL);
  CHECK_EQ(passMs(), 30040UL);
  // None since the start: due from the end of the grace after the start on, which is the second
  // pass of the press.
  gLastDailyDfuCheckMillis = 0;
  gCard = CARD_READY;
  gStagingWorks = false;
  const uint32_t pressAt = press(passMs() + 1000);
  CHECK_EQ(pressAt, DAILY_DFU_BOOT_GRACE_MS);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) CHECK_EQ(gApplies[0], pressAt);
  CHECK_EQ(gLastDailyDfuCheckMillis, pressAt);
  runFor(10UL * 60000UL);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  CHECK_EQ(requestsNamed("hub.sync"), 1);  // the press's, and no daily check's
  CHECK(!printed("Daily DFU window"));
  // The daily check comes a day after the watch's look.
  runFor(pressAt + 86400000UL - hostMillis);
  CHECK_EQ(gLooks.size(), 1);
  runFor(2UL * passMs());
  CHECK_EQ(gLooks.size(), 2);
  CHECK_EQ(requestsNamed("hub.sync"), 2);
}

// The watch runs in every power state, at the client's passes there (30 s apart in LOW_POWER,
// 5 min in CRITICAL_HIBERNATE), and its looks stand for the check of that state. The button is
// held over two passes.
static void testEveryPowerState() {
  const PowerState states[] = {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER,
                               POWER_STATE_CRITICAL_HIBERNATE};
  const char *names[] = {"every power state: NORMAL", "every power state: ECO",
                         "every power state: LOW_POWER", "every power state: CRITICAL_HIBERNATE"};
  for (int i = 0; i < 4; ++i) {
    reset(names[i], states[i]);
    const uint32_t hourly = gLastDfuCheckMillis;
    const uint32_t daily = gLastDailyDfuCheckMillis;
    gCard = CARD_DOWNLOADING;
    gReadyAt = hostMillis + passMs() + 3UL * 60000UL + 30000UL;  // 3.5 min after the press
    gReadyAtSet = true;
    const uint32_t pressAt = press(passMs() + 1000);
    CHECK(!gLooks.empty());
    if (!gLooks.empty()) CHECK_EQ(gLooks[0], pressAt);
    runFor(31UL * 60000UL);
    CHECK_EQ(gApplies.size(), 1);
    if (gApplies.size() == 1) {
      const uint32_t step = passMs() > 60000UL ? passMs() : 60000UL + passMs();
      CHECK(gApplies[0] - gReadyAt < step);
    }
    const uint32_t lastLook = gLooks.empty() ? 0 : gLooks.back();
    if (states[i] <= POWER_STATE_ECO) {
      CHECK_EQ(gLastDfuCheckMillis, lastLook);
      CHECK_EQ(gLastDailyDfuCheckMillis, daily);
    } else {
      CHECK_EQ(gLastDailyDfuCheckMillis, lastLook);
      CHECK_EQ(gLastDfuCheckMillis, hourly);
    }
  }
}

// A press while the Notecard does not answer starts the watch all the same: it looks as soon as
// the Notecard is back, and not before.
static void testNotecardAbsentAtThePress() {
  reset("Notecard absent at the press");
  gCard = CARD_READY;
  gNotecardAvailable = false;
  press(300);
  CHECK(printed("  (Notecard unavailable - sync deferred)\n"));
  CHECK_EQ(requestsNamed("hub.sync"), 0);
  CHECK(gUpdateWatchOn);
  runFor(5UL * 60000UL);
  CHECK(gLooks.empty());
  gNotecardAvailable = true;
  const uint32_t backAt = hostMillis;
  runFor(1000);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) CHECK_EQ(gApplies[0], backAt);
}

// A press whose requests the Notecard does not take (it counts as there until its next health
// check): the hub.sync and the service window's hub.set fail, and the watch looks all the same, at
// once and a minute later.
static void testRequestsFailAtThePress() {
  reset("requests fail at the press");
  notecard.answers = false;
  const uint32_t pressAt = press(300);
  CHECK(printed("  hub.sync command failed\n"));
  CHECK(printed("  Service window: hub.set continuous failed\n"));
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gNotecardInboundMinutes, 0);  // not known, so loop() sends the intervals again
  CHECK_EQ(gNotecardOutboundMinutes, 0);
  CHECK_EQ(gLooks.size(), 1);
  if (gLooks.size() == 1) CHECK_EQ(gLooks[0], pressAt);
  CHECK(gUpdateWatchOn);
  notecard.answers = true;
  gCard = CARD_READY;
  runFor(61000);
  CHECK_EQ(gLooks.size(), 2);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) CHECK(gApplies[0] - pressAt < 60000UL + passMs());
}

// While a poll of the solar charger is without its answer, loop() sleeps for 5 s in every power
// state (loopSleepMs()), so in CRITICAL_HIBERNATE passes come close together at a wake whose poll
// is tried again. A press held over two of those is taken, and the watch still looks once at each
// wake, not in each pass.
static void testWhileTheChargerIsPolled() {
  reset("while the charger is polled: CRITICAL_HIBERNATE", POWER_STATE_CRITICAL_HIBERNATE);
  gSolarManager.underWay = true;
  CHECK_EQ(passMs(), PASS_WORK_MS + SOLAR_LATE_REPLY_MS);
  const uint32_t pressAt = press(passMs() + 1000);  // over two passes: about 6 s
  CHECK_EQ(gLooks.size(), 1);
  if (gLooks.size() == 1) CHECK_EQ(gLooks[0], pressAt);
  gSolarManager.underWay = false;
  loopPass();  // the poll is over: a pass that sleeps for 5 minutes
  CHECK_EQ(gLooks.size(), 1);
  // Wakes 5 minutes apart, with the poll's three tries at each.
  for (size_t wake = 1; wake <= 7; ++wake) {
    const uint32_t wakeAt = hostMillis;
    gSolarManager.underWay = true;
    loopPass();
    loopPass();
    gSolarManager.underWay = false;
    loopPass();
    // The last look is at the first wake after the 30 minutes, the sixth.
    CHECK_EQ(gLooks.size(), 1 + (wake < 6 ? wake : 6));
    if (wake <= 6 && !gLooks.empty()) CHECK_EQ(gLooks.back(), wakeAt);
    CHECK_EQ(gUpdateWatchOn, wake < 6);
  }
  CHECK_EQ(gLastDailyDfuCheckMillis, gLooks.empty() ? 0 : gLooks.back());
  CHECK_EQ(printedTimes("USER button: no firmware update found, update watch ended\n"), 1);
}

// No look while an update is being staged (enableDfuMode() under way).
static void testNoLookWhileStaging() {
  reset("no look while staging");
  gCard = CARD_READY;
  gDfuInProgress = true;
  press(300);
  runFor(3UL * 60000UL);
  CHECK(gLooks.empty());
  gDfuInProgress = false;
  runFor(1000);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gApplies.size(), 1);
}

// A press within 30 s of the last one is not taken: it starts nothing over. A later one starts the
// watch over, with a look at once, and the watch then ends 30 min after that press (with its last
// look, in the first pass after them).
static void testThrottledPress() {
  reset("throttled press");
  const uint32_t firstAt = press(300);
  runFor(20000);
  press(300);  // about 20 s after the first
  CHECK(printed("USER button: hub.sync throttled ("));
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(gUpdateWatchStart, firstAt);
  CHECK_EQ(requestsNamed("hub.sync"), 1);
  runFor(firstAt + 10UL * 60000UL - hostMillis);
  const size_t looksBefore = gLooks.size();
  CHECK(looksBefore >= 10);
  const uint32_t againAt = press(300);  // 10 min after the first
  CHECK_EQ(gUpdateWatchStart, againAt);
  CHECK_EQ(gLooks.size(), looksBefore + 1);
  if (!gLooks.empty()) CHECK_EQ(gLooks.back(), againAt);
  CHECK_EQ(requestsNamed("hub.sync"), 2);
  // Past 30 min from the first press the watch still looks; it ends 30 min after the second.
  runFor(firstAt + 1800000UL + 2UL * 60000UL - hostMillis);
  CHECK(gUpdateWatchOn);
  CHECK(!gLooks.empty() && gLooks.back() - firstAt >= 1800000UL);
  runFor(againAt + 1800000UL + 2UL * 60000UL - hostMillis);
  CHECK(!gUpdateWatchOn);
  CHECK(!gLooks.empty() && gLooks.back() - againAt >= 1800000UL);
  CHECK(!gLooks.empty() && gLooks.back() - againAt < 1800000UL + passMs());
  CHECK_EQ(gLooks.size(), looksBefore + 31);
  CHECK_EQ(printedTimes("USER button: no firmware update found, update watch ended\n"), 1);
}

// The client's clock starts over after 49.7 days: a watch across that still looks once a minute
// and ends 30 minutes after the press, with its last look.
static void testAcrossTheClockWrap() {
  reset("across the clock's wrap", POWER_STATE_NORMAL, 0xFFFFFFFFUL - 90000UL);
  const uint32_t pressAt = press(300);
  runFor(31UL * 60000UL);
  CHECK(hostMillis < pressAt);  // the clock started over
  CHECK_EQ(gLooks.size(), 31);
  for (size_t k = 1; k + 1 < gLooks.size(); ++k) {
    CHECK(gLooks[k] - gLooks[k - 1] >= 60000UL);
    CHECK(gLooks[k] - gLooks[k - 1] < 60000UL + passMs());
  }
  if (!gLooks.empty()) {
    CHECK(gLooks.back() - pressAt >= 1800000UL);
    CHECK(gLooks.back() - pressAt < 1800000UL + passMs());
  }
  CHECK(!gUpdateWatchOn);
  CHECK_EQ(printedTimes("USER button: no firmware update found, update watch ended\n"), 1);
}

// An update that the Notecard gets ready after the watch's last look a minute apart, and before
// its 30 minutes are up, is found by the last look that the watch makes when they are up, in the
// first pass after them: in each power state. (In CRITICAL_HIBERNATE, whose passes are 5 minutes
// apart, the look before was more than 4.5 minutes earlier.)
static void testReadyLateInTheWatch() {
  const PowerState states[] = {POWER_STATE_NORMAL, POWER_STATE_ECO, POWER_STATE_LOW_POWER,
                               POWER_STATE_CRITICAL_HIBERNATE};
  const char *names[] = {"ready late in the watch: NORMAL", "ready late in the watch: ECO",
                         "ready late in the watch: LOW_POWER",
                         "ready late in the watch: CRITICAL_HIBERNATE"};
  for (int i = 0; i < 4; ++i) {
    reset(names[i], states[i]);
    const uint32_t takenAt = hostMillis + passMs();  // the press's second pass takes it
    gCard = CARD_DOWNLOADING;
    gReadyAt = takenAt + UPDATE_WATCH_MS - 20000UL;  // 20 s before the 30 minutes are up
    gReadyAtSet = true;
    const uint32_t pressAt = press(passMs() + 1000);
    CHECK_EQ(pressAt, takenAt);
    runFor(UPDATE_WATCH_MS + 2UL * passMs());
    // The look before the last came before the update was ready.
    CHECK(gLooks.size() >= 2);
    if (gLooks.size() >= 2) CHECK(static_cast<int32_t>(gReadyAt - gLooks[gLooks.size() - 2]) > 0);
    CHECK_EQ(gApplies.size(), 1);
    if (gApplies.size() == 1) {
      CHECK(gApplies[0] - pressAt >= UPDATE_WATCH_MS);
      CHECK(gApplies[0] - pressAt < UPDATE_WATCH_MS + passMs());
    }
    CHECK(gRestarted);
    CHECK(!gUpdateWatchOn);
    CHECK_EQ(printedTimes("update watch ended"), 0);
  }
  // In CRITICAL_HIBERNATE, an update ready 26 minutes after the press: the watch looked at 25.
  reset("ready 26 min after the press: CRITICAL_HIBERNATE", POWER_STATE_CRITICAL_HIBERNATE);
  const uint32_t takenAt = hostMillis + passMs();
  gCard = CARD_DOWNLOADING;
  gReadyAt = takenAt + 26UL * 60000UL;
  gReadyAtSet = true;
  const uint32_t pressAt = press(passMs() + 1000);
  runFor(UPDATE_WATCH_MS + 2UL * passMs());
  CHECK_EQ(gLooks.size(), 7);  // at 0, 5, 10, 15, 20 and 25 minutes (a pass each), and at 30
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) {
    CHECK(gApplies[0] - pressAt >= UPDATE_WATCH_MS);
    CHECK(gApplies[0] - pressAt < UPDATE_WATCH_MS + passMs());
  }
  CHECK_EQ(gLastDailyDfuCheckMillis, gApplies.empty() ? 0 : gApplies.back());
}

// When the Notecard does not answer in the first pass after the watch's 30 minutes are up, the
// watch ends without its last look, and says so: it does not wait for the Notecard. The hourly
// check comes an hour after the watch's last look, as before.
static void testNoLastLookWithoutTheNotecard() {
  reset("no last look without the Notecard");
  const uint32_t pressAt = press(300);
  runFor(pressAt + UPDATE_WATCH_MS - 30000UL - hostMillis);  // to 30 s before the end
  CHECK_EQ(gLooks.size(), 30);
  gNotecardAvailable = false;
  runFor(60000UL);
  CHECK(!gUpdateWatchOn);
  CHECK_EQ(gLooks.size(), 30);
  CHECK_EQ(printedTimes("USER button: update watch ended, no last look (Notecard unavailable)\n"), 1);
  CHECK_EQ(printedTimes("USER button: no firmware update found, update watch ended\n"), 0);
  gNotecardAvailable = true;
  gCard = CARD_READY;
  runFor(5UL * 60000UL);
  CHECK_EQ(gLooks.size(), 30);
  CHECK(gApplies.empty());
}

// While the watch is on, it alone looks: the hourly and the daily check wait. Otherwise a change
// of power state between two of its looks lets the other state's check, when it is due, stage
// the update, and the watch try it a second time at its next look when the staging failed and
// the Notecard still has the update. Each way here: the press, then the change of state 30 s
// later with that state's check due, and the update ready 20 s after the press.
static void testChecksWaitForTheWatch() {
  // NORMAL, then LOW_POWER, with no daily check since the start (so it is due there).
  reset("the checks wait for the watch: NORMAL, then LOW_POWER", POWER_STATE_NORMAL, 10UL * 3600000UL);
  gLastDailyDfuCheckMillis = 0;
  gStagingWorks = false;
  gCard = CARD_DOWNLOADING;
  const uint32_t takenAt = hostMillis + passMs();
  gReadyAt = takenAt + 20000UL;
  gReadyAtSet = true;
  const uint32_t pressAt = press(300);
  CHECK_EQ(pressAt, takenAt);
  CHECK_EQ(gLooks.size(), 1);  // the press's look: not ready yet
  runFor(pressAt + 30000UL - hostMillis);
  gPowerState = POWER_STATE_LOW_POWER;
  runFor(30UL * 60000UL);
  CHECK_EQ(gApplies.size(), 1);  // one try for the press: the watch's, at its look a minute on
  if (gApplies.size() == 1) {
    CHECK(gApplies[0] - pressAt >= 60000UL);
    CHECK(gApplies[0] - pressAt < 60000UL + passMs());
    CHECK_EQ(gLastDailyDfuCheckMillis, gApplies[0]);  // that look stands for the daily check
  }
  CHECK(!printed("Daily DFU window"));
  CHECK_EQ(requestsNamed("hub.sync"), 1);  // the press's
  CHECK(!gUpdateWatchOn);

  // LOW_POWER, then NORMAL, with the hourly check 2 hours late (so it is due there).
  reset("the checks wait for the watch: LOW_POWER, then NORMAL", POWER_STATE_LOW_POWER, 10UL * 3600000UL);
  gLastDfuCheckMillis = hostMillis - 2UL * 3600000UL;
  gStagingWorks = false;
  gCard = CARD_DOWNLOADING;
  const uint32_t takenAt2 = hostMillis + passMs();
  gReadyAt = takenAt2 + 20000UL;
  gReadyAtSet = true;
  const uint32_t pressAt2 = press(passMs() + 1000);  // ends at the pass 30 s after the press
  CHECK_EQ(pressAt2, takenAt2);
  CHECK_EQ(gLooks.size(), 1);
  CHECK_EQ(hostMillis - pressAt2, passMs());
  gPowerState = POWER_STATE_NORMAL;
  runFor(30UL * 60000UL);
  CHECK_EQ(gApplies.size(), 1);
  if (gApplies.size() == 1) {
    CHECK(gApplies[0] - pressAt2 >= 60000UL);
    CHECK(gApplies[0] - pressAt2 < 60000UL + passMs());
    CHECK_EQ(gLastDfuCheckMillis, gApplies[0]);  // that look stands for the hourly check
  }
  CHECK(!printed("Auto-DFU: Applying"));
  CHECK(!gUpdateWatchOn);
}

// A staging that fails puts back the Notecard hub mode that dfuRestoreHubMode() gives: on a solar
// client, continuous mode while the service window that a press opens is open, so the window
// still has the Notecard take what comes in at once until its time is up, and periodic mode
// otherwise; on grid power, continuous mode.
static void testFailedStagingKeepsTheServiceWindow() {
  // Solar, NORMAL: the press opens the window, and the watch's look at once stages the update.
  reset("failed staging, service window open: solar, NORMAL");
  gCard = CARD_READY;
  gStagingWorks = false;
  press(300);
  CHECK(gServiceWindowActive);
  CHECK_EQ(gRestoreModes.size(), 1);
  if (gRestoreModes.size() == 1) CHECK(gRestoreModes[0] == "continuous");
  // Solar, NORMAL, no press: the hourly check stages it, with no window open.
  reset("failed staging, no service window: solar, NORMAL");
  gCard = CARD_READY;
  gStagingWorks = false;
  gLastDfuCheckMillis = hostMillis - 3600000UL - 1UL;
  runFor(1000);
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gRestoreModes.size(), 1);
  if (gRestoreModes.size() == 1) CHECK(gRestoreModes[0] == "periodic");
  // Solar, ECO: the press opens no window there.
  reset("failed staging, no service window: solar, ECO", POWER_STATE_ECO);
  gCard = CARD_READY;
  gStagingWorks = false;
  press(passMs() + 1000);
  CHECK(printed("  Service window: skipped (power state degraded)\n"));
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gRestoreModes.size(), 1);
  if (gRestoreModes.size() == 1) CHECK(gRestoreModes[0] == "periodic");
  // Grid power: no window (the Notecard is in continuous mode already), and continuous mode back.
  reset("failed staging: grid power");
  gConfig.solarPowered = false;
  gCard = CARD_READY;
  gStagingWorks = false;
  press(300);
  CHECK(!gServiceWindowActive);
  CHECK(notecard.hubModes.empty());
  CHECK_EQ(gRestoreModes.size(), 1);
  if (gRestoreModes.size() == 1) CHECK(gRestoreModes[0] == "continuous");
}

int main() {
  testPressLooksAtOnce();
  testLooksEachMinuteForHalfAnHour();
  testDownloadThenReady();
  testFailedStagingOncePerPress();
  testHourlyDueAtThePress();
  testDailyDueAtThePress();
  testEveryPowerState();
  testNotecardAbsentAtThePress();
  testRequestsFailAtThePress();
  testWhileTheChargerIsPolled();
  testNoLookWhileStaging();
  testThrottledPress();
  testAcrossTheClockWrap();
  testReadyLateInTheWatch();
  testNoLastLookWithoutTheNotecard();
  testChecksWaitForTheWatch();
  testFailedStagingKeepsTheServiceWindow();
  std::printf("update_watch: %d checks, %d failed\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
