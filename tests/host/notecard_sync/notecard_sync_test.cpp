// Host tests for the client's Notecard intervals on solar power, which follow its power state:
// notecardInboundMinutes(), notecardOutboundMinutes() and followPowerStateWithNotecard() in the
// client sketch, with the hub settings and the service window, which set the intervals too and
// keep what the Notecard was given (configureNotecardHubMode(), openServiceWindow(),
// checkServiceWindowExpiry()). See README.md.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <Arduino.h>

#include <notecard_sync_config.inc>  // SOLAR_INBOUND_INTERVAL_MINUTES, SOLAR_OUTBOUND_INTERVAL_MINUTES

// ---- What the lifted code takes from the rest of the sketch ----
enum PowerState : uint8_t {
  POWER_STATE_NORMAL = 0,
  POWER_STATE_ECO = 1,
  POWER_STATE_LOW_POWER = 2,
  POWER_STATE_CRITICAL_HIBERNATE = 3,
};
static PowerState gPowerState = POWER_STATE_NORMAL;

// The few fields of the client's configuration that the lifted code reads.
struct SolarChargerSettings {
  bool enabled;
};
struct ClientConfig {
  char productUid[64];
  char clientFleet[32];
  bool solarPowered;
  uint8_t monitorCount;
  SolarChargerSettings solarCharger;
};
static ClientConfig gConfig;
static bool gNotecardAvailable = true;

static std::vector<std::string> gSerialLogs;
static void addSerialLog(const char *message) { gSerialLogs.push_back(message); }
static int gKicks = 0;
static void dfuKickWatchdog() { ++gKicks; }

// The Notecard: each request is kept with its name and what it was given ("key=value;"). It
// answers without an error, or with one (gErrorAnswer), or not at all: the request did not reach
// it (gNoAnswer), or it took the request and its answer was lost (gAnswerLost). Or there is no
// memory for a request (gNoMemory). sendRequest() answers as note-c's NoteRequest() does: true
// only for an answer without an error. What a hub.set that it takes gives it is kept as the
// Notecard keeps it: a field that the request leaves out stays as it was.
struct J {
  std::string name;
  std::string fields;
};
struct Request {
  std::string name;
  std::string fields;
};
static std::vector<Request> gRequests;
static bool gNoMemory = false;
static bool gErrorAnswer = false;
static bool gNoAnswer = false;
static bool gAnswerLost = false;
static std::string gCardMode = "periodic";
static int gCardInbound = 0;
static int gCardOutbound = 0;
// The value of `key` in a request's fields, or "" where it has none.
static std::string fieldOf(const std::string &fields, const std::string &key) {
  const std::string head = key + "=";
  for (size_t at = 0; at < fields.size();) {
    const size_t end = fields.find(';', at);
    const std::string field = fields.substr(at, end - at);
    if (field.compare(0, head.size(), head) == 0) {
      return field.substr(head.size());
    }
    at = (end == std::string::npos) ? fields.size() : end + 1;
  }
  return "";
}
// The Notecard takes the request: unless it answers with an error, or it never reaches it.
static void take(const J *req) {
  if (gErrorAnswer || gNoAnswer || req->name != "hub.set") {
    return;
  }
  if (!fieldOf(req->fields, "mode").empty()) {
    gCardMode = fieldOf(req->fields, "mode");
  }
  if (!fieldOf(req->fields, "inbound").empty()) {
    gCardInbound = std::stoi(fieldOf(req->fields, "inbound"));
  }
  if (!fieldOf(req->fields, "outbound").empty()) {
    gCardOutbound = std::stoi(fieldOf(req->fields, "outbound"));
  }
}
struct NotecardStub {
  J *newRequest(const char *name) { return gNoMemory ? nullptr : new J{name, ""}; }
  bool sendRequest(J *req) {
    gRequests.push_back({req->name, req->fields});
    take(req);
    delete req;
    return !gNoAnswer && !gErrorAnswer && !gAnswerLost;
  }
  J *requestAndResponse(J *req) {
    gRequests.push_back({req->name, req->fields});
    take(req);
    delete req;
    if (gNoAnswer || gAnswerLost) {
      return nullptr;
    }
    return new J{"answer", gErrorAnswer ? "err" : ""};
  }
  void deleteResponse(J *rsp) { delete rsp; }
};
static NotecardStub notecard;
static void JAddStringToObject(J *req, const char *key, const char *value) {
  req->fields += std::string(key) + "=" + value + ";";
}
static void JAddIntToObject(J *req, const char *key, int value) {
  req->fields += std::string(key) + "=" + std::to_string(value) + ";";
}
static void JAddBoolToObject(J *req, const char *key, bool value) {
  req->fields += std::string(key) + (value ? "=true;" : "=false;");
}
// An answer's "err" ("" where it has none, as note-c gives it).
static const char *JGetString(J *rsp, const char *key) {
  return (rsp != nullptr && std::strcmp(key, "err") == 0 && rsp->fields == "err") ? "{io}" : "";
}

// The Opta's unsigned long has 32 bits, as its millis() has: the lifted code is built with
// unsigned long as 32 bits (the host's has 64), so that the clock wraps where the Opta's does.
#define long int
#include <notecard_sync_lifted.inc>
#undef long

// ---- Checks ----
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

#define CHECK_TEXT(a, b)                                                                     \
  do {                                                                                       \
    ++gChecks;                                                                               \
    const std::string checkA = (a);                                                          \
    const std::string checkB = (b);                                                          \
    if (checkA != checkB) {                                                                  \
      ++gFailures;                                                                           \
      std::printf("%s:%d: [%s] CHECK_TEXT failed: %s is \"%s\", %s is \"%s\"\n", __FILE__, \
                  __LINE__, gCase, #a, checkA.c_str(), #b, checkB.c_str());                  \
    }                                                                                        \
  } while (0)

// The fields of the hub.set that gives the Notecard a state's intervals.
static const char *const NORMAL_SET = "mode=periodic;outbound=360;inbound=60;";
static const char *const ECO_SET = "mode=periodic;outbound=720;inbound=240;";
static const char *const LOW_SET = "mode=periodic;outbound=1440;inbound=720;";

static const uint32_t HOLD = NOTECARD_INTERVAL_HOLD_MS;
static const uint32_t PASS = 5000;  // a pass of loop() in ECO, with its sleep

// The test's clock: the Opta's millis(), which has 32 bits.
static uint32_t gNow = 0;

static void reset(const char *name) {
  gCase = name;
  gRequests.clear();
  gSerialLogs.clear();
  Serial.printed.clear();
  gNoMemory = false;
  gErrorAnswer = false;
  gNoAnswer = false;
  gAnswerLost = false;
  gCardMode = "periodic";
  gCardInbound = 0;
  gCardOutbound = 0;
  gPowerState = POWER_STATE_NORMAL;
  std::memset(&gConfig, 0, sizeof gConfig);
  std::snprintf(gConfig.productUid, sizeof gConfig.productUid, "com.example.tank");
  gConfig.solarPowered = true;
  gConfig.monitorCount = 1;
  gNotecardAvailable = true;
  gServiceWindowActive = false;
  gServiceWindowUntil = 0;
  gNotecardInboundMinutes = 0;
  gNotecardOutboundMinutes = 0;
  gNotecardIntervalsWaiting = false;
  gNotecardWaitingInbound = 0;
  gNotecardWaitingOutbound = 0;
  gNotecardWaitingSinceMillis = 0;
  gNow = 1000;
}

// The client's start: the hub settings at the state it is in, which the Notecard takes. Its
// four requests are not kept.
static void start() {
  configureNotecardHubMode(false);
  gRequests.clear();
}

// A pass of loop() at the time it is now, which calls followPowerStateWithNotecard() after
// updatePowerState() ...
static void step() { followPowerStateWithNotecard(gNow); }

// ... and the next pass, `ms` later.
static void advance(uint32_t ms) {
  gNow += ms;
  step();
}

// Passes every PASS for `ms`.
static void passes(uint32_t ms) {
  for (uint32_t t = 0; t < ms; t += PASS) {
    advance(PASS);
  }
}

// What the Notecard has now, as the client keeps it.
static void checkKept(int inbound, int outbound) {
  CHECK_EQ(gNotecardInboundMinutes, inbound);
  CHECK_EQ(gNotecardOutboundMinutes, outbound);
}

// What the Notecard has now.
static void checkCard(const char *mode, int inbound, int outbound) {
  CHECK_TEXT(gCardMode, mode);
  CHECK_EQ(gCardInbound, inbound);
  CHECK_EQ(gCardOutbound, outbound);
}

// The intervals of each power state: an hour for the check-ins and 6 hours for the notes sent
// without a sync of their own in NORMAL, 4 and 12 hours in ECO, 12 and 24 hours in LOW_POWER and
// in CRITICAL_HIBERNATE; a client that awaits its configuration has its Notecard look for it every
// 5 minutes in every state, with 6 hours for its notes. A client with only a solar charger is
// configured.
static void testIntervalsOfEachState() {
  reset("intervals of each state");
  struct Want {
    PowerState state;
    int inbound;
    int outbound;
  };
  const Want wants[] = {{POWER_STATE_NORMAL, 60, 360},
                        {POWER_STATE_ECO, 240, 720},
                        {POWER_STATE_LOW_POWER, 720, 1440},
                        {POWER_STATE_CRITICAL_HIBERNATE, 720, 1440}};
  for (const Want &w : wants) {
    gConfig.monitorCount = 1;
    gConfig.solarCharger.enabled = false;
    CHECK_EQ(notecardInboundMinutes(w.state), w.inbound);
    CHECK_EQ(notecardOutboundMinutes(w.state), w.outbound);
    gConfig.monitorCount = 0;
    gConfig.solarCharger.enabled = true;
    CHECK_EQ(notecardInboundMinutes(w.state), w.inbound);
    CHECK_EQ(notecardOutboundMinutes(w.state), w.outbound);
    gConfig.solarCharger.enabled = false;
    CHECK_EQ(notecardInboundMinutes(w.state), 5);
    CHECK_EQ(notecardOutboundMinutes(w.state), 360);
  }
}

// ECO reaches the Notecard once it has held for the hold, at the first pass after it and not one
// pass sooner, in a hub.set of its two intervals in periodic mode; after that nothing more is sent
// while ECO lasts.
static void testEcoAfterTheHold() {
  reset("ECO after the hold");
  CHECK_EQ(HOLD, 1800000u);  // 30 minutes, as README.md gives it
  start();
  checkKept(60, 360);
  checkCard("periodic", 60, 360);
  passes(600000);
  CHECK_EQ(gRequests.size(), 0);
  gPowerState = POWER_STATE_ECO;
  step();
  CHECK(gNotecardIntervalsWaiting);
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 0);
  advance(1);
  CHECK_EQ(gRequests.size(), 1);
  if (gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].name, "hub.set");
    CHECK_TEXT(gRequests[0].fields, ECO_SET);
  }
  checkKept(240, 720);
  checkCard("periodic", 240, 720);
  CHECK(!gNotecardIntervalsWaiting);
  CHECK_EQ(gSerialLogs.size(), 1);
  if (gSerialLogs.size() == 1) {
    CHECK_TEXT(gSerialLogs[0], "Notecard sync: inbound 240 min, outbound 720 min");
  }
  // Three days of ECO, a pass every 5 seconds.
  passes(3u * 24u * 3600000u);
  CHECK_EQ(gRequests.size(), 1);
}

// A state that comes and goes within the hold changes nothing on the Notecard: NORMAL while the
// charger's link is down for a couple of minutes now and then (updatePowerState() has no voltage
// then), and NORMAL that ends a millisecond before the hold. NORMAL that lasts the hold (the link
// down for half an hour) gives the Notecard NORMAL's intervals, and ECO's come back a hold after
// ECO does.
static void testShortStatesChangeNothing() {
  reset("short states change nothing");
  gPowerState = POWER_STATE_ECO;
  start();
  checkKept(240, 720);
  for (int i = 0; i < 48; ++i) {
    gPowerState = POWER_STATE_NORMAL;
    passes(120000);
    gPowerState = POWER_STATE_ECO;
    passes(1800000);
  }
  CHECK_EQ(gRequests.size(), 0);
  gPowerState = POWER_STATE_NORMAL;
  step();
  advance(HOLD - 1);
  gPowerState = POWER_STATE_ECO;
  step();
  CHECK_EQ(gRequests.size(), 0);
  CHECK(!gNotecardIntervalsWaiting);
  gPowerState = POWER_STATE_NORMAL;
  step();
  advance(HOLD);
  CHECK_EQ(gRequests.size(), 1);
  if (gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].fields, NORMAL_SET);
  }
  checkKept(60, 360);
  gPowerState = POWER_STATE_ECO;
  step();
  passes(HOLD - PASS);
  CHECK_EQ(gRequests.size(), 1);
  advance(PASS);
  CHECK_EQ(gRequests.size(), 2);
  if (gRequests.size() == 2) {
    CHECK_TEXT(gRequests[1].fields, ECO_SET);
  }
  checkKept(240, 720);
}

// Another state within the hold starts the hold over: ECO for 20 minutes, then LOW_POWER, whose
// intervals go to the Notecard a hold after LOW_POWER began; ECO's never do.
static void testAnotherStateStartsTheHoldOver() {
  reset("another state starts the hold over");
  start();
  gPowerState = POWER_STATE_ECO;
  step();
  passes(1200000);
  gPowerState = POWER_STATE_LOW_POWER;
  step();
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 0);
  advance(1);
  CHECK_EQ(gRequests.size(), 1);
  if (gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].fields, LOW_SET);
  }
  checkKept(720, 1440);
  // CRITICAL_HIBERNATE has LOW_POWER's intervals: nothing to send.
  gPowerState = POWER_STATE_CRITICAL_HIBERNATE;
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 1);
  // The way back up goes one state at a time, each held: LOW_POWER, ECO, NORMAL.
  gPowerState = POWER_STATE_ECO;
  step();
  advance(HOLD);
  gPowerState = POWER_STATE_NORMAL;
  step();
  advance(HOLD);
  CHECK_EQ(gRequests.size(), 3);
  if (gRequests.size() == 3) {
    CHECK_TEXT(gRequests[1].fields, ECO_SET);
    CHECK_TEXT(gRequests[2].fields, NORMAL_SET);
  }
  checkKept(60, 360);
}

// A hub.set that fails is tried again a hold later, not sooner: one answered with an error, one
// that never reached the Notecard, one that it took and whose answer was lost, and one there is no
// memory for (nothing is sent then). After a request that failed the client keeps no intervals
// (the Notecard may have taken it) until one succeeds; with no memory nothing was sent, and what
// it keeps stays as it was.
static void testFailedRequestTriedAgainAHoldLater() {
  reset("failed request tried again");
  start();
  checkCard("periodic", 60, 360);
  gPowerState = POWER_STATE_ECO;
  step();
  gErrorAnswer = true;
  advance(HOLD);
  gErrorAnswer = false;
  CHECK_EQ(gRequests.size(), 1);
  checkKept(0, 0);
  checkCard("periodic", 60, 360);
  CHECK(gNotecardIntervalsWaiting);
  CHECK_EQ(gSerialLogs.size(), 0);
  gNoAnswer = true;
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 1);
  advance(1);
  gNoAnswer = false;
  CHECK_EQ(gRequests.size(), 2);
  checkKept(0, 0);
  checkCard("periodic", 60, 360);
  gAnswerLost = true;
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 2);
  advance(1);
  gAnswerLost = false;
  CHECK_EQ(gRequests.size(), 3);
  checkKept(0, 0);
  checkCard("periodic", 240, 720);
  gNoMemory = true;
  advance(HOLD);
  gNoMemory = false;
  CHECK_EQ(gRequests.size(), 3);
  checkKept(0, 0);
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 3);
  advance(1);
  CHECK_EQ(gRequests.size(), 4);
  for (const Request &request : gRequests) {
    CHECK_TEXT(request.fields, ECO_SET);
  }
  checkKept(240, 720);
  checkCard("periodic", 240, 720);
  CHECK_EQ(gSerialLogs.size(), 1);
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 4);
}

// A request that the Notecard took and whose answer was lost, and the state back where it was
// before the retry (LOW_POWER for a hold and 10 minutes, then NORMAL again): the Notecard has
// LOW_POWER's intervals and the client keeps none, so NORMAL's go to it a hold after NORMAL came
// back, and it is not left checking in every 12 hours. The same where the answer was an error:
// the Notecard has NORMAL's still, and the request is one more of the same.
static void testAnswerLostAndTheStateBack() {
  const bool lost[] = {true, false};
  for (bool answerLost : lost) {
    reset(answerLost ? "answer lost, then the state back" : "error answer, then the state back");
    start();
    gPowerState = POWER_STATE_LOW_POWER;
    step();
    (answerLost ? gAnswerLost : gErrorAnswer) = true;
    advance(HOLD);
    gAnswerLost = false;
    gErrorAnswer = false;
    CHECK_EQ(gRequests.size(), 1);
    checkKept(0, 0);
    checkCard("periodic", answerLost ? 720 : 60, answerLost ? 1440 : 360);
    passes(600000);
    CHECK_EQ(gRequests.size(), 1);
    gPowerState = POWER_STATE_NORMAL;
    step();
    advance(HOLD - 1);
    CHECK_EQ(gRequests.size(), 1);
    advance(1);
    CHECK_EQ(gRequests.size(), 2);
    if (gRequests.size() == 2) {
      CHECK_TEXT(gRequests[0].fields, LOW_SET);
      CHECK_TEXT(gRequests[1].fields, NORMAL_SET);
    }
    checkKept(60, 360);
    checkCard("periodic", 60, 360);
    passes(2 * HOLD);
    CHECK_EQ(gRequests.size(), 2);
  }
}

// Only on solar power, and while the Notecard answers: on the grid nothing is ever sent, and a
// Notecard that stops answering is sent nothing until it answers again, when the hold starts.
static void testOnlyOnSolarWithANotecard() {
  reset("grid");
  gConfig.solarPowered = false;
  start();
  checkKept(0, 0);
  gPowerState = POWER_STATE_ECO;
  passes(3 * HOLD);
  gPowerState = POWER_STATE_LOW_POWER;
  passes(3 * HOLD);
  CHECK_EQ(gRequests.size(), 0);

  reset("Notecard away");
  start();
  gPowerState = POWER_STATE_ECO;
  step();
  passes(HOLD - PASS);
  gNotecardAvailable = false;
  passes(3 * HOLD);
  CHECK_EQ(gRequests.size(), 0);
  CHECK(!gNotecardIntervalsWaiting);
  gNotecardAvailable = true;
  step();
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 0);
  advance(1);
  CHECK_EQ(gRequests.size(), 1);
  checkKept(240, 720);
}

// A service window: opened in NORMAL (continuous mode), it is left alone by the step while it is
// open, also when ECO comes meanwhile, and when a second press makes it longer than the hold; its
// end puts periodic mode back at the intervals of the state as it is then, which the client keeps,
// so the step sends nothing after it. Where that request fails, the Notecard's intervals are not
// known: the step sets periodic mode a hold later, so the Notecard is not left in continuous mode.
// Where its opening fails, the step sets periodic mode a hold later too: the Notecard may have
// taken it. In ECO no window is opened.
static void testServiceWindow() {
  reset("service window");
  start();
  openServiceWindow(gNow);
  CHECK(gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 1);
  if (gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].fields, "mode=continuous;");
  }
  checkCard("continuous", 60, 360);
  checkKept(60, 360);
  step();
  gPowerState = POWER_STATE_ECO;
  while (static_cast<int32_t>(gNow + PASS - gServiceWindowUntil) < 0) {  // to the last pass before its end
    checkServiceWindowExpiry(gNow);
    advance(PASS);
  }
  CHECK(gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 1);
  gNow = gServiceWindowUntil;
  checkServiceWindowExpiry(gNow);
  step();
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 2);
  if (gRequests.size() == 2) {
    CHECK_TEXT(gRequests[1].fields, ECO_SET);
  }
  checkKept(240, 720);
  checkCard("periodic", 240, 720);
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 2);

  // A window that a second press made longer than the hold, while the Notecard's intervals are not
  // known (the hub settings at the start were answered with an error): the step, which would set
  // periodic mode a hold after the start, waits for the window's end, which sets it.
  reset("service window longer than the hold");
  gErrorAnswer = true;
  start();
  gErrorAnswer = false;
  checkKept(0, 0);
  openServiceWindow(gNow);
  step();
  const uint32_t opened = gNow;
  while (gNow - opened < 1200000u) {  // 20 minutes
    checkServiceWindowExpiry(gNow);
    advance(PASS);
  }
  openServiceWindow(gNow);  // extended to 30 minutes from now
  CHECK(gServiceWindowActive);
  while (static_cast<int32_t>(gNow + PASS - gServiceWindowUntil) < 0) {
    checkServiceWindowExpiry(gNow);
    advance(PASS);
  }
  CHECK(gNow - opened > HOLD);
  CHECK(gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 1);
  CHECK(!gNotecardIntervalsWaiting);
  gNow = gServiceWindowUntil;
  checkServiceWindowExpiry(gNow);
  step();
  CHECK_EQ(gRequests.size(), 2);
  if (gRequests.size() == 2) {
    CHECK_TEXT(gRequests[1].fields, NORMAL_SET);
  }
  checkKept(60, 360);
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 2);

  reset("service window end fails");
  start();
  openServiceWindow(gNow);
  gNow = gServiceWindowUntil;
  gErrorAnswer = true;
  checkServiceWindowExpiry(gNow);
  gErrorAnswer = false;
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 2);
  checkKept(0, 0);
  checkCard("continuous", 60, 360);
  step();
  advance(HOLD - 1);
  CHECK_EQ(gRequests.size(), 2);
  advance(1);
  CHECK_EQ(gRequests.size(), 3);
  if (gRequests.size() == 3) {
    CHECK_TEXT(gRequests[2].fields, NORMAL_SET);
  }
  checkKept(60, 360);
  checkCard("periodic", 60, 360);

  // A window's opening that the Notecard took and whose answer was lost: no window is open, and
  // nothing would end the Notecard's continuous mode. The client keeps no intervals, so the step
  // sets periodic mode at NORMAL's a hold later. Answered with an error, the Notecard is periodic
  // still, and the step's request is one more of the same.
  const bool lost[] = {true, false};
  for (bool answerLost : lost) {
    reset(answerLost ? "window opening's answer lost" : "window opening answered with an error");
    start();
    (answerLost ? gAnswerLost : gErrorAnswer) = true;
    openServiceWindow(gNow);
    gAnswerLost = false;
    gErrorAnswer = false;
    CHECK(!gServiceWindowActive);
    CHECK_EQ(gRequests.size(), 1);
    checkKept(0, 0);
    checkCard(answerLost ? "continuous" : "periodic", 60, 360);
    step();
    advance(HOLD - 1);
    CHECK_EQ(gRequests.size(), 1);
    advance(1);
    CHECK_EQ(gRequests.size(), 2);
    if (gRequests.size() == 2) {
      CHECK_TEXT(gRequests[1].fields, NORMAL_SET);
    }
    checkKept(60, 360);
    checkCard("periodic", 60, 360);
    passes(2 * HOLD);
    CHECK_EQ(gRequests.size(), 2);
  }

  reset("no service window in ECO");
  gPowerState = POWER_STATE_ECO;
  start();
  openServiceWindow(gNow);
  CHECK(!gServiceWindowActive);
  CHECK_EQ(gRequests.size(), 0);
}

// The hub settings (the start, a config update, a Notecard that answers again) give the Notecard
// the state's intervals at once, with the product, and the client keeps them: the step sends
// nothing after. The fleet is not among them (hub.set takes none: it is set in Notehub), nor is a
// product that the client does not know, so that the Notecard keeps the one it has. An error
// answer, none, or one that was lost after the Notecard took the request leaves them not known,
// and the step gives the state's intervals a hold later. On the grid: continuous mode, and nothing
// kept.
static void testHubSettingsKeepTheIntervals() {
  reset("hub settings keep the intervals");
  gPowerState = POWER_STATE_ECO;
  std::snprintf(gConfig.clientFleet, sizeof gConfig.clientFleet, "fleet:west");
  configureNotecardHubMode(true);
  CHECK_EQ(gRequests.size(), 4);
  if (gRequests.size() == 4) {
    CHECK_TEXT(gRequests[0].name, "hub.set");
    CHECK_TEXT(gRequests[0].fields, std::string("product=com.example.tank;") + ECO_SET);
    CHECK_TEXT(gRequests[1].name, "card.location.mode");
    CHECK_TEXT(gRequests[2].name, "card.motion.sync");
    CHECK_TEXT(gRequests[3].name, "card.voltage");
  }
  checkKept(240, 720);
  step();
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 4);

  reset("hub settings without a product");
  gPowerState = POWER_STATE_ECO;
  gConfig.productUid[0] = '\0';
  configureNotecardHubMode(true);
  CHECK_EQ(gRequests.size(), 4);
  if (gRequests.size() == 4) {
    CHECK_TEXT(gRequests[0].fields, ECO_SET);
  }
  checkKept(240, 720);

  // The hub settings in LOW_POWER, with the Notecard and the client at NORMAL's intervals before:
  // answered with an error, not answered, or taken by the Notecard with its answer lost.
  enum Failure { ERROR_ANSWER, NO_ANSWER, ANSWER_LOST };
  const Failure failures[] = {ERROR_ANSWER, NO_ANSWER, ANSWER_LOST};
  for (Failure failure : failures) {
    reset(failure == ERROR_ANSWER ? "hub settings answered with an error"
          : failure == NO_ANSWER  ? "hub settings not answered"
                                  : "hub settings' answer lost");
    start();
    checkKept(60, 360);
    gPowerState = POWER_STATE_LOW_POWER;
    (failure == ERROR_ANSWER ? gErrorAnswer : failure == NO_ANSWER ? gNoAnswer : gAnswerLost) = true;
    configureNotecardHubMode(true);
    gErrorAnswer = false;
    gNoAnswer = false;
    gAnswerLost = false;
    CHECK_EQ(gRequests.size(), 4);
    checkKept(0, 0);
    checkCard("periodic", failure == ANSWER_LOST ? 720 : 60, failure == ANSWER_LOST ? 1440 : 360);
    gRequests.clear();
    step();
    advance(HOLD - 1);
    CHECK_EQ(gRequests.size(), 0);
    advance(1);
    CHECK_EQ(gRequests.size(), 1);
    if (gRequests.size() == 1) {
      CHECK_TEXT(gRequests[0].fields, LOW_SET);
    }
    checkKept(720, 1440);
    checkCard("periodic", 720, 1440);
  }

  reset("hub settings on the grid");
  gConfig.solarPowered = false;
  gPowerState = POWER_STATE_ECO;
  gNotecardInboundMinutes = 240;
  gNotecardOutboundMinutes = 720;
  configureNotecardHubMode(true);
  CHECK_EQ(gRequests.size(), 4);
  if (gRequests.size() == 4) {
    CHECK_TEXT(gRequests[0].fields, "product=com.example.tank;mode=continuous;");
  }
  checkKept(0, 0);
  checkCard("continuous", 0, 0);
}

// A client that awaits its configuration keeps its 5 minutes in every state: nothing to send.
// Once a configuration arrives in ECO, the hub settings give ECO's intervals at once.
static void testAwaitingConfiguration() {
  reset("awaiting configuration");
  gConfig.monitorCount = 0;
  start();
  checkKept(5, 360);
  const PowerState states[] = {POWER_STATE_ECO, POWER_STATE_LOW_POWER, POWER_STATE_CRITICAL_HIBERNATE,
                               POWER_STATE_NORMAL};
  for (PowerState state : states) {
    gPowerState = state;
    passes(2 * HOLD);
  }
  CHECK_EQ(gRequests.size(), 0);
  gPowerState = POWER_STATE_ECO;
  gConfig.monitorCount = 1;
  configureNotecardHubMode(true);
  CHECK_EQ(gRequests.size(), 4);
  if (gRequests.size() == 4) {
    CHECK_TEXT(gRequests[0].fields, std::string("product=com.example.tank;") + ECO_SET);
  }
  checkKept(240, 720);
  passes(2 * HOLD);
  CHECK_EQ(gRequests.size(), 4);
}

// The hub settings also turn the Notecard's power-loss alert on, on solar power and on the grid: with
// "usb", which Blues' reference says the other two need. A request that fails is in the serial log.
// Called from loop() they kick the watchdog before each request and after the last; in setup(),
// before the watchdog is started, not at all.
static void testPowerLossAlert() {
  static const char *const NOT_SET = "Power-loss alert not set (card.voltage)";
  for (bool solar : {true, false}) {
    for (bool fromLoop : {true, false}) {
      reset(solar ? "power-loss alert on solar power" : "power-loss alert on the grid");
      gConfig.solarPowered = solar;
      gKicks = 0;
      configureNotecardHubMode(fromLoop);
      CHECK_EQ(gRequests.size(), 4);
      if (gRequests.size() == 4) {
        CHECK_TEXT(gRequests[3].name, "card.voltage");
        CHECK_TEXT(gRequests[3].fields, "usb=true;alert=true;sync=true;");
      }
      CHECK_EQ(gKicks, fromLoop ? 5 : 0);
      CHECK_EQ(gSerialLogs.size(), 0);
      CHECK(Serial.printed.find("power-loss") == std::string::npos);
    }
  }
  bool *const failures[] = {&gErrorAnswer, &gNoAnswer, &gAnswerLost};
  for (bool *failure : failures) {
    reset("power-loss alert not set");
    *failure = true;
    configureNotecardHubMode(true);
    CHECK_EQ(gSerialLogs.size(), 1);
    if (gSerialLogs.size() == 1) {
      CHECK_TEXT(gSerialLogs[0], NOT_SET);
    }
    CHECK(Serial.printed.find("WARNING: the Notecard's power-loss alert was not set (card.voltage)") !=
          std::string::npos);
  }
  reset("no memory for the power-loss alert");
  gNoMemory = true;
  configureNotecardHubMode(true);
  CHECK_EQ(gRequests.size(), 0);
  CHECK_EQ(gSerialLogs.size(), 0);
}

// The hold across the wrap of the Opta's 32-bit millis(): ECO 10 minutes before the clock starts
// over still reaches the Notecard a hold later, at the first pass after it.
static void testHoldAcrossTheClockWrap() {
  reset("hold across the clock wrap");
  start();
  gNow = 0xFFFFFFFFu - 600000u;
  step();
  gPowerState = POWER_STATE_ECO;
  step();
  const uint32_t since = gNow;
  while (static_cast<uint32_t>(gNow + PASS - since) < HOLD) {
    advance(PASS);
  }
  CHECK(gNow < since);  // the clock started over
  CHECK_EQ(gRequests.size(), 0);
  advance(PASS);
  CHECK_EQ(gRequests.size(), 1);
  if (gRequests.size() == 1) {
    CHECK_TEXT(gRequests[0].fields, ECO_SET);
  }
  checkKept(240, 720);
}

int main() {
  testIntervalsOfEachState();
  testEcoAfterTheHold();
  testShortStatesChangeNothing();
  testAnotherStateStartsTheHoldOver();
  testFailedRequestTriedAgainAHoldLater();
  testAnswerLostAndTheStateBack();
  testOnlyOnSolarWithANotecard();
  testServiceWindow();
  testHubSettingsKeepTheIntervals();
  testAwaitingConfiguration();
  testPowerLossAlert();
  testHoldAcrossTheClockWrap();
  std::printf("notecard_sync: %d checks, %d failed\n", gChecks, gFailures);
  return gFailures ? 1 : 0;
}
