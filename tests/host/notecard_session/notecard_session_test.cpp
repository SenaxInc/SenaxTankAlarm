// Host tests for the length of the Notecard's sessions on the server and the viewer:
// TankAlarm-112025-Common/src/TankAlarm_NotecardSession.h, and serviceNotecardSession() in the
// server's and the viewer's sketch, which loop() calls at every pass. See README.md.
//
// The header is compiled as it stands. The two functions are lifted out of their sketches when the
// suite is built (../tools/lift_from_sketch.py), each with the variables it uses, and run here
// against a Notecard that answers as Blues describes (stub/Notecard.h).
#include <Arduino.h>
#include <Notecard.h>

#include <TankAlarm_NotecardSession.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// The length that this build is to give, named by the Makefile beside the header's own setting:
// 240 where the build names none.
#ifndef EXPECT_MINUTES
#error "the Makefile names EXPECT_MINUTES"
#endif

// ---- Checks ----
static int gChecks = 0;
static int gFailures = 0;
static const char *gCase = "";

#define CHECK(cond)                                                                    \
  do {                                                                                 \
    ++gChecks;                                                                         \
    if (!(cond)) {                                                                     \
      ++gFailures;                                                                     \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, gCase, #cond); \
    }                                                                                  \
  } while (0)

#define CHECK_EQ(a, b)                                                                         \
  do {                                                                                         \
    ++gChecks;                                                                                 \
    const long long checkA = static_cast<long long>(a);                                        \
    const long long checkB = static_cast<long long>(b);                                        \
    if (checkA != checkB) {                                                                    \
      ++gFailures;                                                                             \
      std::printf("%s:%d: [%s] CHECK_EQ failed: %s is %lld, %s is %lld\n", __FILE__, __LINE__, \
                  gCase, #a, checkA, #b, checkB);                                              \
    }                                                                                          \
  } while (0)

#define CHECK_TEXT(a, b)                                                                   \
  do {                                                                                     \
    ++gChecks;                                                                             \
    const std::string checkA = (a);                                                        \
    const std::string checkB = (b);                                                        \
    if (checkA != checkB) {                                                                \
      ++gFailures;                                                                         \
      std::printf("%s:%d: [%s] CHECK_TEXT failed:\n  %s is \"%s\"\n  %s is \"%s\"\n", __FILE__, \
                  __LINE__, gCase, #a, checkA.c_str(), #b, checkB.c_str());                \
    }                                                                                      \
  } while (0)

// ---- What happened ----
static void kick() { hostTrace().push_back("kick"); }

// The trace as one line.
static std::string traced() {
  std::string out;
  for (const std::string &entry : hostTrace()) {
    if (!out.empty()) {
      out += " | ";
    }
    out += entry;
  }
  return out;
}

static size_t requestsMade() {
  size_t count = 0;
  for (const std::string &entry : hostTrace()) {
    count += entry != "kick" ? 1 : 0;
  }
  return count;
}

static size_t kicksMade() { return hostTrace().size() - requestsMade(); }

static const std::string MINUTES_TEXT = std::to_string(EXPECT_MINUTES);
// The only hub.set that the code under test may send: the length, and nothing beside it.
static const std::string LENGTH_GIVEN = "hub.set {duration:" + MINUTES_TEXT + "}";

// A hub.set of any other kind (another length, the -1 that takes a length off, a setting beside
// the length), counted over every case of the run.
static int gOtherHubSets = 0;
static int gHubSets = 0;

// Before a case, and between its steps: keeps what the trace says of each hub.set that was sent
// (one that had no memory for its request was not), then empties it.
static void fresh() {
  for (const std::string &entry : hostTrace()) {
    if (entry.compare(0, 9, "hub.set {") == 0) {
      ++gHubSets;
      gOtherHubSets += entry != LENGTH_GIVEN ? 1 : 0;
    }
  }
  hostTrace().clear();
  Serial.printed.clear();
}

// ---- The sketches' own functions, each with the names it uses ----
struct Logged {
  std::string message;
  std::string level;
  std::string source;
};

namespace server {
static Notecard notecard;
static std::vector<Logged> gLogged;
static void dfuKickWatchdog() { kick(); }
static void addServerSerialLog(const char *message, const char *level, const char *source) {
  gLogged.push_back({message, level, source});
}
// The Opta's unsigned long has 32 bits, as its millis() has: the lifted code is built with
// unsigned long as 32 bits (the host's has 64), so that the clock wraps where the Opta's does.
#define long int
#include <notecard_session_server.inc>
#undef long

static void start() {
  notecard = Notecard();
  gLogged.clear();
  gNotecardAvailable = true;
  gNotecardSession = ncsession::Session();
}
}  // namespace server

namespace viewer {
static Notecard notecard;
static void dfuKickWatchdog() { kick(); }
#define long int
#include <notecard_session_viewer.inc>
#undef long

static void start() {
  notecard = Notecard();
  gNotecardAvailable = true;
  gNotecardSession = ncsession::Session();
}
}  // namespace viewer

using ncsession::ALREADY_SET;
using ncsession::NOT_ASKED;
using ncsession::NO_ANSWER;
using ncsession::NO_WIFI;
using ncsession::REFUSED;
using ncsession::SET;

// The time between two questions, five minutes, written out here: the header's is checked
// against it. In seconds too, for the passes that are a second apart.
static const uint32_t AGAIN_MS = 300000UL;
static const uint32_t AGAIN_S = 300UL;

static const std::string ASKED_NAME = "kick | card.wifi {} | kick";
static const std::string ASKED_STATUS = ASKED_NAME + " | card.status {} | kick";

// ---- The settings ----
static void testSettings() {
  gCase = "the settings";
  CHECK_EQ(ncsession::MINUTES, EXPECT_MINUTES);
  CHECK_EQ(TANKALARM_WIFI_SESSION_MINUTES, EXPECT_MINUTES);
  CHECK_EQ(ncsession::ASK_EVERY_MS, AGAIN_MS);
  CHECK_EQ(ncsession::ASK_EVERY_MINUTES, 5);
  CHECK_EQ(AGAIN_S * 1000UL, AGAIN_MS);
  CHECK(!ncsession::SWITCHED_OFF);
  // The Notecard takes no length under 15 minutes (the header refuses to build with one: the
  // Makefile tries that).
  CHECK(ncsession::MINUTES >= 15);
}

// ---- What the Notecard is asked and given, by what it is ----
static void testNetworkSetUpByName() {
  gCase = "a network set up by name";
  fresh();
  Notecard card;
  card.ssid = "HomeNetwork";
  ncsession::Session session;
  CHECK(session.outcome() == NOT_ASKED);
  CHECK(!session.done());

  // card.status is not asked: the name says enough. The length goes alone in its request.
  CHECK(session.ask(card, 1000, kick) == SET);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK(card.hasDuration);
  CHECK_EQ(card.duration, EXPECT_MINUTES);
  CHECK(session.outcome() == SET);
  CHECK(session.done());
  CHECK_EQ(J::alive(), 0);

  // The next start: the Notecard kept the length, and is not given it again.
  fresh();
  session.startOver();
  CHECK(session.outcome() == NOT_ASKED);
  CHECK(session.ask(card, 2000, kick) == ALREADY_SET);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick");
  CHECK_EQ(card.duration, EXPECT_MINUTES);
  CHECK(session.done());
  CHECK_EQ(J::alive(), 0);

  // The same on WiFi, on cellular and while it is connected to nothing: with a name, what
  // card.status would say makes no difference.
  for (int state = 0; state < 3; ++state) {
    fresh();
    Notecard other;
    other.ssid = "HomeNetwork";
    if (state == 0) {
      other.onWifi();
    } else if (state == 1) {
      other.onCellular();
    } else {
      other.connected = other.modemOn = other.radioOn = false;
    }
    ncsession::Session again;
    CHECK(again.ask(other, 0, kick) == SET);
    CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  }
}

static void testAnotherLengthIsReplaced() {
  gCase = "another length is replaced";
  const JINTEGER others[] = {15, 60, EXPECT_MINUTES - 1, EXPECT_MINUTES + 1, 1440, 0};
  for (JINTEGER other : others) {
    if (other == EXPECT_MINUTES) {
      continue;  // a build that names one of these lengths
    }
    fresh();
    Notecard card;
    card.ssid = "HomeNetwork";
    card.hasDuration = true;
    card.duration = other;
    ncsession::Session session;
    CHECK(session.ask(card, 0, kick) == SET);
    CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
    CHECK_EQ(card.duration, EXPECT_MINUTES);
  }
}

static void testListOfNetworks() {
  gCase = "networks given as a list";
  // No name to read back: a Notecard that is on WiFi now uses WiFi.
  fresh();
  Notecard card;
  card.onWifi();
  ncsession::Session session;
  CHECK(session.ask(card, 0, kick) == SET);
  CHECK_TEXT(traced(), ASKED_STATUS + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK_EQ(card.duration, EXPECT_MINUTES);
  CHECK_EQ(J::alive(), 0);

  // A start while it is on cellular: neither sign, nothing sent, and the length stays.
  fresh();
  card.onCellular();
  session.startOver();
  CHECK(session.ask(card, AGAIN_MS, kick) == NO_WIFI);
  CHECK_TEXT(traced(), ASKED_STATUS);
  CHECK(card.hasDuration);
  CHECK_EQ(card.duration, EXPECT_MINUTES);
  CHECK(!session.done());

  // Back on WiFi at a later question: it has the length already.
  fresh();
  card.onWifi();
  CHECK(session.ask(card, 2 * AGAIN_MS, kick) == ALREADY_SET);
  CHECK_TEXT(traced(), ASKED_STATUS + " | hub.get {} | kick");
  CHECK(session.done());
}

static void testOnWifiTakesAllThree() {
  // Without a name, a Notecard is on WiFi only where card.status says all three: connected to
  // Notehub, the WiFi radio on, the modem off. Every other answer leaves the sessions as they are,
  // with what is not so left out and with it named as false. Among them:
  //   - connected, modem on, radio on: a Notecard on cellular that offers its setup access point,
  //     or looks for the networks around it;
  //   - modem off, radio on, not connected: one that is trying WiFi, or offers its access point
  //     between two sessions;
  //   - connected, modem on, radio off: on cellular.
  for (int bits = 0; bits < 8; ++bits) {
    for (int said = 0; said < 2; ++said) {
      static char name[96];
      const bool connected = (bits & 1) != 0;
      const bool modemOn = (bits & 2) != 0;
      const bool radioOn = (bits & 4) != 0;
      std::snprintf(name, sizeof(name), "no name: connected %d, modem %d, radio %d%s", connected ? 1 : 0,
                    modemOn ? 1 : 0, radioOn ? 1 : 0, said == 1 ? ", the rest named false" : "");
      gCase = name;
      fresh();
      Notecard card;
      card.connected = connected;
      card.modemOn = modemOn;
      card.radioOn = radioOn;
      card.saidOff = said == 1;
      ncsession::Session session;
      const bool onWifi = connected && radioOn && !modemOn;
      CHECK(session.ask(card, 0, kick) == (onWifi ? SET : NO_WIFI));
      if (onWifi) {
        CHECK_TEXT(traced(), ASKED_STATUS + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
        CHECK_EQ(card.duration, EXPECT_MINUTES);
      } else {
        CHECK_TEXT(traced(), ASKED_STATUS);
        CHECK(!card.hasDuration);
        CHECK(!session.done());
      }
      CHECK_EQ(J::alive(), 0);
    }
  }

  // A Notecard on cellular whose radio is on at every question (an access point left open) is
  // never given a length, and one that has a length keeps it.
  for (int has = 0; has < 2; ++has) {
    gCase = has == 1 ? "on cellular with the radio on, a length there" : "on cellular with the radio on";
    fresh();
    Notecard card;
    card.onCellular();
    card.radioOn = true;
    card.hasDuration = has == 1;
    card.duration = has == 1 ? 60 : 0;
    ncsession::Session session;
    for (uint32_t turn = 0; turn < 48; ++turn) {
      CHECK(session.due(turn * AGAIN_MS));
      CHECK(session.ask(card, turn * AGAIN_MS, kick) == NO_WIFI);
    }
    CHECK_EQ(requestsMade(), 2 * 48);
    CHECK(traced().find("hub.") == std::string::npos);
    CHECK(card.hasDuration == (has == 1));
    CHECK_EQ(card.duration, has == 1 ? 60 : 0);
  }
}

static void testNoWifi() {
  gCase = "no WiFi";
  // WiFi in the Notecard, no network, on cellular: with "wifi" left out, and with it false.
  for (int said = 0; said < 2; ++said) {
    fresh();
    Notecard card;
    card.saidOff = said == 1;
    ncsession::Session session;
    CHECK(session.ask(card, 0, kick) == NO_WIFI);
    CHECK_TEXT(traced(), ASKED_STATUS);
    CHECK(!card.hasDuration);
    CHECK(!session.done());
    CHECK(session.outcome() == NO_WIFI);
    CHECK_EQ(J::alive(), 0);
  }

  // No WiFi in the Notecard at all: card.wifi answers with an error, which is no silence.
  fresh();
  Notecard cellular;
  cellular.wifiHardware = false;
  ncsession::Session session;
  CHECK(session.ask(cellular, 0, kick) == NO_WIFI);
  CHECK_TEXT(traced(), ASKED_STATUS);
  CHECK(!cellular.hasDuration);
  CHECK_EQ(J::alive(), 0);

  // An error of card.wifi whose words hold "io" without the braces is no silence either.
  fresh();
  Notecard odd;
  odd.wifiError = "no connection to the radio yet {wifi-config}";
  ncsession::Session oddSession;
  CHECK(oddSession.ask(odd, 0, kick) == NO_WIFI);
  CHECK_TEXT(traced(), ASKED_STATUS);
}

static void testLengthIsNeverTakenOff() {
  gCase = "a length is never taken off";
  // A Notecard that was given a length, this one or another, and uses no WiFi now.
  const JINTEGER lengths[] = {EXPECT_MINUTES, 60, 1440};
  for (JINTEGER length : lengths) {
    for (int hardware = 0; hardware < 2; ++hardware) {
      fresh();
      Notecard card;
      card.wifiHardware = hardware == 1;
      card.hasDuration = true;
      card.duration = length;
      ncsession::Session session;
      for (uint32_t turn = 0; turn < 48; ++turn) {
        CHECK(session.due(turn * AGAIN_MS));
        CHECK(session.ask(card, turn * AGAIN_MS, kick) == NO_WIFI);
      }
      CHECK_EQ(requestsMade(), 2 * 48);  // card.wifi and card.status, no hub request
      CHECK(traced().find("hub.") == std::string::npos);
      CHECK(card.hasDuration);
      CHECK_EQ(card.duration, length);
    }
  }
}

static void testErrorBesideAName() {
  gCase = "an error beside a name";
  // card.wifi names its network and an error with it: the name counts.
  fresh();
  Notecard card;
  card.ssid = "HomeNetwork";
  card.wifiError = "something else {unknown}";
  ncsession::Session session;
  CHECK(session.ask(card, 0, kick) == SET);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
}

static void testHubGetError() {
  gCase = "hub.get answered with an error";
  // No length can be read: the Notecard is given it.
  fresh();
  Notecard card;
  card.ssid = "HomeNetwork";
  card.hubGetError = "unknown request {not-supported}";
  ncsession::Session session;
  CHECK(session.ask(card, 0, kick) == SET);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK_EQ(card.duration, EXPECT_MINUTES);
  CHECK_EQ(J::alive(), 0);
}

static void testRefused() {
  gCase = "the length refused";
  fresh();
  Notecard card;
  card.ssid = "HomeNetwork";
  // The words hold "io" without the braces: a refusal, not silence.
  card.hubSetError = "duration: no such option in this version {not-supported}";
  ncsession::Session session;
  CHECK(session.ask(card, 500, kick) == REFUSED);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK(!card.hasDuration);
  CHECK(!session.done());
  CHECK_EQ(J::alive(), 0);

  // Asked again five minutes later, and again refused; then taken.
  CHECK(!session.due(500 + AGAIN_MS - 1));
  CHECK(session.due(500 + AGAIN_MS));
  fresh();
  CHECK(session.ask(card, 500 + AGAIN_MS, kick) == REFUSED);
  CHECK(session.due(500 + 2 * AGAIN_MS));
  fresh();
  card.hubSetError.clear();
  CHECK(session.ask(card, 500 + 2 * AGAIN_MS, kick) == SET);
  CHECK(session.done());
  CHECK_EQ(card.duration, EXPECT_MINUTES);
}

// ---- A request that gets no answer, or has no memory ----
enum Fault { SILENT, NO_REQUEST, NO_ANSWER_MEMORY };

static void testFaultAtEachRequest() {
  // The requests of a Notecard with a named network (card.wifi, hub.get, hub.set), and of one
  // with a list, on WiFi (card.wifi, card.status, hub.get, hub.set).
  for (int list = 0; list < 2; ++list) {
    const int requests = list == 1 ? 4 : 3;
    for (int fault = SILENT; fault <= NO_ANSWER_MEMORY; ++fault) {
      for (int at = 0; at < requests; ++at) {
        static char name[96];
        const char *what = "no answer";
        if (fault != SILENT) {
          what = fault == NO_REQUEST ? "no memory for it" : "no memory for its answer";
        }
        std::snprintf(name, sizeof(name), "%s, request %d, %s", list == 1 ? "a list" : "a name", at, what);
        gCase = name;
        fresh();
        Notecard card;
        if (list == 1) {
          card.onWifi();
        } else {
          card.ssid = "HomeNetwork";
        }
        if (fault == SILENT) {
          card.silentAt = at;
        } else if (fault == NO_REQUEST) {
          card.noRequestAt = at;
        } else {
          card.noAnswerAt = at;
        }
        ncsession::Session session;
        CHECK(session.ask(card, 0, kick) == NO_ANSWER);
        CHECK(session.outcome() == NO_ANSWER);
        CHECK(!session.done());
        // Nothing is asked after the request that failed; one kick before each and one after.
        CHECK_EQ(requestsMade(), at + 1);
        CHECK_EQ(kicksMade(), at + 2);
        CHECK(!hostTrace().empty() && hostTrace().back() == "kick");
        CHECK(!hostTrace().empty() && hostTrace().front() == "kick");
        CHECK_EQ(J::alive(), 0);
        // The Notecard has the length only where it took the request and the answer was lost.
        const bool took = fault == NO_ANSWER_MEMORY && at == requests - 1;
        CHECK(card.hasDuration == took);

        // Five minutes later the Notecard answers.
        CHECK(!session.due(AGAIN_MS - 1));
        CHECK(session.due(AGAIN_MS));
        fresh();
        card.silentAt = card.noRequestAt = card.noAnswerAt = -1;
        CHECK(session.ask(card, AGAIN_MS, kick) == (took ? ALREADY_SET : SET));
        CHECK(session.done());
        CHECK_EQ(card.duration, EXPECT_MINUTES);
        CHECK_EQ(J::alive(), 0);
      }
    }
  }

  // The second question of a Notecard with neither sign: a failure there is no "no WiFi".
  for (int fault = SILENT; fault <= NO_ANSWER_MEMORY; ++fault) {
    gCase = "no sign, the second question fails";
    fresh();
    Notecard card;
    if (fault == SILENT) {
      card.silentAt = 1;
    } else if (fault == NO_REQUEST) {
      card.noRequestAt = 1;
    } else {
      card.noAnswerAt = 1;
    }
    ncsession::Session session;
    CHECK(session.ask(card, 0, kick) == NO_ANSWER);
    CHECK_EQ(requestsMade(), 2);
    CHECK_EQ(kicksMade(), 3);
    CHECK(!card.hasDuration);
    CHECK_EQ(J::alive(), 0);
  }
}

static void testNoMemoryForTheLength() {
  gCase = "no memory for the length";
  // The request is not sent without its length: an empty hub.set would be answered like one that
  // was taken. It is freed, and the Notecard is asked again five minutes later.
  for (int list = 0; list < 2; ++list) {
    fresh();
    Notecard card;
    if (list == 1) {
      card.onWifi();
    } else {
      card.ssid = "HomeNetwork";
    }
    J::membersWithoutMemory() = 1;
    ncsession::Session session;
    CHECK(session.ask(card, 0, kick) == NO_ANSWER);
    CHECK_EQ(J::membersWithoutMemory(), 0);
    CHECK_TEXT(traced(), (list == 1 ? ASKED_STATUS : ASKED_NAME) + " | hub.get {} | kick | kick");
    CHECK(!card.hasDuration);
    CHECK(!session.done());
    CHECK_EQ(J::alive(), 0);
    CHECK(!session.due(AGAIN_MS - 1));
    CHECK(session.due(AGAIN_MS));
    fresh();
    CHECK(session.ask(card, AGAIN_MS, kick) == SET);
    CHECK_EQ(card.duration, EXPECT_MINUTES);
    CHECK_EQ(J::alive(), 0);
  }
}

static void testSilenceIsTheLibrarysWord() {
  gCase = "silence";
  CHECK(ncsession::silence("{io}"));
  CHECK(ncsession::silence("timeout: no response from Notecard {io}"));
  CHECK(ncsession::silence("bad {io}"));
  CHECK(ncsession::silence("{io} and more"));
  CHECK(!ncsession::silence(nullptr));
  CHECK(!ncsession::silence(""));
  CHECK(!ncsession::silence("io"));
  CHECK(!ncsession::silence("{ion}"));
  CHECK(!ncsession::silence("{i/o}"));
  CHECK(!ncsession::silence("no connection {unknown}"));
  CHECK(!ncsession::silence("this Notecard has no WiFi {wifi-unavailable}"));
}

static void testWithoutAKick() {
  gCase = "without a kick";
  fresh();
  Notecard card;
  card.onWifi();
  ncsession::Session session;
  CHECK(session.ask(card, 0, nullptr) == SET);
  CHECK_TEXT(traced(), "card.wifi {} | card.status {} | hub.get {} | " + LENGTH_GIVEN);
  fresh();
  Notecard none;
  ncsession::Session other;
  CHECK(other.ask(none, 0, nullptr) == NO_WIFI);
  CHECK_TEXT(traced(), "card.wifi {} | card.status {}");
  CHECK_EQ(J::alive(), 0);
}

// ---- When the Notecard is asked ----
static void testWhenAsked() {
  gCase = "when asked: at a start";
  {
    const ncsession::Session session;
    const uint32_t times[] = {0, 1, 999, AGAIN_MS, 0x7FFFFFFFUL, 0xFFFFFFFFUL};
    for (uint32_t now : times) {
      CHECK(session.due(now));
    }
  }

  gCase = "when asked: every five minutes while there is no WiFi";
  {
    fresh();
    Notecard card;
    ncsession::Session session;
    const uint32_t first = 12345;
    CHECK(session.ask(card, first, kick) == NO_WIFI);
    CHECK(!session.due(first));
    CHECK(!session.due(first + 1));
    CHECK(!session.due(first + AGAIN_MS - 1));
    CHECK(session.due(first + AGAIN_MS));
    CHECK(session.due(first + AGAIN_MS + 1));
    CHECK(session.due(first + 5 * AGAIN_MS));
    // The five minutes count from the last question, not from the first.
    CHECK(session.ask(card, first + AGAIN_MS + 7000, kick) == NO_WIFI);
    CHECK(!session.due(first + 2 * AGAIN_MS));
    CHECK(!session.due(first + 2 * AGAIN_MS + 6999));
    CHECK(session.due(first + 2 * AGAIN_MS + 7000));
  }

  gCase = "when asked: across the clock's wrap";
  {
    fresh();
    Notecard card;
    ncsession::Session session;
    const uint32_t before = 0xFFFFFFFFUL - 1000;  // a second before millis() starts over
    CHECK(session.ask(card, before, kick) == NO_WIFI);
    CHECK(!session.due(0xFFFFFFFFUL));
    CHECK(!session.due(0));
    CHECK(!session.due(static_cast<uint32_t>(before + AGAIN_MS - 1)));
    CHECK(static_cast<uint32_t>(before + AGAIN_MS) < before);  // the clock started over
    CHECK(session.due(static_cast<uint32_t>(before + AGAIN_MS)));
  }

  gCase = "when asked: never again once the length is there";
  for (int already = 0; already < 2; ++already) {
    fresh();
    Notecard card;
    card.ssid = "HomeNetwork";
    card.hasDuration = already == 1;
    card.duration = already == 1 ? EXPECT_MINUTES : 0;
    ncsession::Session session;
    const uint32_t first = 0xFFFFF000UL;
    CHECK(session.ask(card, first, kick) == (already == 1 ? ALREADY_SET : SET));
    // 60 days of passes, a minute apart, over the clock's wrap (49.7 days).
    bool due = false;
    uint32_t now = first;
    for (uint32_t minute = 0; minute < 60UL * 24UL * 60UL; ++minute) {
      due = due || session.due(now);
      now += 60000UL;
    }
    CHECK(!due);
    // Until the settings are given anew.
    session.startOver();
    CHECK(session.due(now));
    CHECK(session.outcome() == NOT_ASKED);
    CHECK(!session.done());
    fresh();
    CHECK(session.ask(card, now, kick) == ALREADY_SET);
    CHECK(!session.due(now + AGAIN_MS));
  }

  gCase = "when asked: a start over right after a question";
  {
    fresh();
    Notecard card;
    ncsession::Session session;
    CHECK(session.ask(card, 77, kick) == NO_WIFI);
    CHECK(!session.due(78));
    session.startOver();
    CHECK(session.due(78));  // not five minutes later
  }

  gCase = "when asked: a list, still connecting at the start";
  {
    // Server and Notecard were switched on together: at the first pass the Notecard is trying
    // WiFi and connected to nothing yet. It is seen at the next question.
    fresh();
    Notecard card;
    card.connected = false;
    card.modemOn = false;
    card.radioOn = true;
    ncsession::Session session;
    CHECK(session.ask(card, 20000, kick) == NO_WIFI);
    CHECK(!card.hasDuration);
    card.onWifi();
    CHECK(!session.due(20000 + AGAIN_MS - 1));
    CHECK(session.due(20000 + AGAIN_MS));
    fresh();
    CHECK(session.ask(card, 20000 + AGAIN_MS, kick) == SET);
    CHECK_EQ(card.duration, EXPECT_MINUTES);
    CHECK(session.done());
  }

  gCase = "when asked: WiFi set up while the device runs";
  {
    fresh();
    Notecard card;
    ncsession::Session session;
    CHECK(session.ask(card, 0, kick) == NO_WIFI);
    card.ssid = "HomeNetwork";
    CHECK(!session.due(AGAIN_MS - 1));  // seen at the next question, within five minutes
    CHECK(session.due(AGAIN_MS));
    fresh();
    CHECK(session.ask(card, AGAIN_MS, kick) == SET);
    CHECK_EQ(card.duration, EXPECT_MINUTES);
  }
}

// ---- The words for the log ----
// The line for an outcome, in a buffer as long as the server's (160 bytes) that is full of '#'
// before: a line that words() does not end shows as those.
static std::string wordsOf(ncsession::Outcome outcome) {
  char line[161];
  std::memset(line, '#', sizeof(line));
  line[160] = '\0';
  ncsession::words(outcome, line, 160);
  return line;
}

static size_t digits(unsigned long number) { return std::to_string(number).size(); }

static void testWords() {
  gCase = "the words";
  CHECK_TEXT(wordsOf(NOT_ASKED), "");
  CHECK_TEXT(wordsOf(NO_ANSWER), "Notecard gave no answer about its WiFi: asked again in 5 minutes");
  CHECK_TEXT(wordsOf(NO_WIFI), "Notecard has no WiFi network set up by name and is not on WiFi now: "
                               "its sessions are left as they are (asked again every 5 minutes)");
  CHECK_TEXT(wordsOf(REFUSED), "Notecard uses WiFi but refused a session length of " + MINUTES_TEXT +
                                   " minutes: asked again in 5 minutes");
  CHECK_TEXT(wordsOf(SET), "Notecard uses WiFi: its sessions now end after " + MINUTES_TEXT +
                               " minutes, so it goes back to WiFi after an outage");
  CHECK_TEXT(wordsOf(ALREADY_SET), "Notecard uses WiFi: its sessions end after " + MINUTES_TEXT +
                                       " minutes, so it goes back to WiFi after an outage");

  // Each line fits what the server's log keeps of an entry (159 characters), also with the
  // longest length a build could name (ten digits), and has no line end of its own.
  const ncsession::Outcome all[] = {NOT_ASKED, NO_ANSWER, NO_WIFI, REFUSED, SET, ALREADY_SET};
  for (ncsession::Outcome outcome : all) {
    const std::string line = wordsOf(outcome);
    CHECK(line.size() + (10 - digits(EXPECT_MINUTES)) <= 159);
    CHECK(line.find('\n') == std::string::npos);
    CHECK(line.find('\r') == std::string::npos);
  }

  // Room too small for the line is filled and ended, not run over. The room is handed in by a
  // variable and the buffer itself is long enough, so that the compiler cannot work the cut out
  // for itself (it stops a build where it can).
  volatile size_t room = 20;
  for (ncsession::Outcome outcome : all) {
    char line[160];
    std::memset(line, '#', sizeof(line));
    line[sizeof(line) - 1] = '\0';
    ncsession::words(outcome, line, room);
    CHECK(std::strlen(line) <= 19);
    CHECK(line[20] == '#');
    if (outcome != NOT_ASKED) {
      CHECK_TEXT(std::string(line), wordsOf(outcome).substr(0, 19));
    }
  }
  // No room, or no buffer: nothing is written. (The buffer is long enough here too, for the
  // compiler's sake.)
  volatile size_t none = 0;
  for (ncsession::Outcome outcome : all) {
    char line[160];
    std::memset(line, '#', sizeof(line));
    line[sizeof(line) - 1] = '\0';
    ncsession::words(outcome, line, none);
    CHECK_EQ(std::strlen(line), sizeof(line) - 1);
    CHECK(line[0] == '#');
    ncsession::words(outcome, nullptr, 160);
  }
}

// ---- The server's serviceNotecardSession() ----
static void testServerPasses() {
  gCase = "server: asked at the first pass, logged once";
  fresh();
  server::start();
  server::notecard.ssid = "HomeNetwork";
  server::serviceNotecardSession(5000);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK(server::gNotecardSession.outcome() == SET);
  CHECK_TEXT(Serial.printed, wordsOf(SET) + "\n");
  CHECK_EQ(server::gLogged.size(), 1);
  if (server::gLogged.size() == 1) {
    CHECK_TEXT(server::gLogged[0].message, wordsOf(SET));
    CHECK_TEXT(server::gLogged[0].level, "info");
    CHECK_TEXT(server::gLogged[0].source, "notecard");
  }
  CHECK_EQ(J::alive(), 0);

  // Every pass of 60 days after it, 10 seconds apart: nothing asked, nothing logged.
  fresh();
  uint32_t now = 5000;
  for (uint32_t pass = 0; pass < 6UL * 60UL * 24UL * 60UL; ++pass) {
    now += 10000UL;
    server::serviceNotecardSession(now);
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK_EQ(server::gLogged.size(), 1);
  CHECK_TEXT(Serial.printed, "");

  // The settings are given anew (initializeNotecard() starts the session over): asked at the
  // next pass, and the outcome, which is another now, is logged.
  server::gNotecardSession.startOver();
  server::serviceNotecardSession(now + 1);
  CHECK_TEXT(traced(), ASKED_NAME + " | hub.get {} | kick");
  CHECK_EQ(server::gLogged.size(), 2);
  if (server::gLogged.size() == 2) {
    CHECK_TEXT(server::gLogged[1].message, wordsOf(ALREADY_SET));
    CHECK_TEXT(server::gLogged[1].level, "info");
    CHECK_TEXT(server::gLogged[1].source, "notecard");
  }
  CHECK_TEXT(Serial.printed, wordsOf(ALREADY_SET) + "\n");

  gCase = "server: no WiFi, asked every five minutes, logged once";
  fresh();
  server::start();
  uint32_t asks = 0;
  now = 0xFFFF0000UL;  // over the clock's wrap
  for (uint32_t pass = 0; pass <= 5UL * AGAIN_S; ++pass) {  // 25 minutes of passes, a second apart
    const size_t before = hostTrace().size();
    server::serviceNotecardSession(now);
    if (hostTrace().size() != before) {
      ++asks;
      CHECK_EQ(pass % AGAIN_S, 0);  // every five minutes to the second, counted from the first
      CHECK_EQ(hostTrace().size() - before, 5);  // two requests, three kicks
    }
    now += 1000UL;
  }
  CHECK_EQ(asks, 6);
  CHECK(traced().find("hub.") == std::string::npos);
  CHECK_EQ(server::gLogged.size(), 1);
  if (server::gLogged.size() == 1) {
    CHECK_TEXT(server::gLogged[0].message, wordsOf(NO_WIFI));
    CHECK_TEXT(server::gLogged[0].level, "info");
    CHECK_TEXT(server::gLogged[0].source, "notecard");
  }
  CHECK_TEXT(Serial.printed, wordsOf(NO_WIFI) + "\n");

  // WiFi is set up on it: seen at the next question, logged as the new outcome.
  fresh();
  server::notecard.ssid = "HomeNetwork";
  asks = 0;
  for (uint32_t pass = 0; pass <= 2UL * AGAIN_S; ++pass) {
    const size_t before = hostTrace().size();
    server::serviceNotecardSession(now);
    asks += hostTrace().size() != before ? 1 : 0;
    now += 1000UL;
  }
  CHECK_EQ(asks, 1);
  CHECK(server::gNotecardSession.outcome() == SET);
  CHECK_EQ(server::notecard.duration, EXPECT_MINUTES);
  CHECK_EQ(server::gLogged.size(), 2);
  if (server::gLogged.size() == 2) {
    CHECK_TEXT(server::gLogged[1].message, wordsOf(SET));
    CHECK_TEXT(server::gLogged[1].level, "info");
  }

  gCase = "server: no answer and a refusal are warnings";
  fresh();
  server::start();
  server::notecard.ssid = "HomeNetwork";
  server::notecard.silentAt = 0;
  server::serviceNotecardSession(0);
  CHECK(server::gNotecardSession.outcome() == NO_ANSWER);
  CHECK_EQ(server::gLogged.size(), 1);
  if (server::gLogged.size() == 1) {
    CHECK_TEXT(server::gLogged[0].message, wordsOf(NO_ANSWER));
    CHECK_TEXT(server::gLogged[0].level, "warn");
    CHECK_TEXT(server::gLogged[0].source, "notecard");
  }
  // Silent again five minutes later: asked, and not logged a second time.
  server::notecard.silentAt = 1;  // the Notecard's next request
  fresh();
  server::serviceNotecardSession(AGAIN_MS - 1);
  CHECK_EQ(hostTrace().size(), 0);
  server::serviceNotecardSession(AGAIN_MS);
  CHECK_TEXT(traced(), ASKED_NAME);
  CHECK_EQ(server::gLogged.size(), 1);
  CHECK_TEXT(Serial.printed, "");
  // Then it answers, and refuses the length.
  server::notecard.hubSetError = "duration: no such option in this version {not-supported}";
  fresh();
  server::serviceNotecardSession(2 * AGAIN_MS);
  CHECK(server::gNotecardSession.outcome() == REFUSED);
  CHECK_EQ(server::gLogged.size(), 2);
  if (server::gLogged.size() == 2) {
    CHECK_TEXT(server::gLogged[1].message, wordsOf(REFUSED));
    CHECK_TEXT(server::gLogged[1].level, "warn");
    CHECK_TEXT(server::gLogged[1].source, "notecard");
  }
  // Then it takes it.
  server::notecard.hubSetError.clear();
  fresh();
  server::serviceNotecardSession(3 * AGAIN_MS);
  CHECK(server::gNotecardSession.outcome() == SET);
  CHECK_EQ(server::gLogged.size(), 3);
  if (server::gLogged.size() == 3) {
    CHECK_TEXT(server::gLogged[2].message, wordsOf(SET));
    CHECK_TEXT(server::gLogged[2].level, "info");
  }

  gCase = "server: not while the Notecard is marked unavailable";
  fresh();
  server::start();
  server::notecard.ssid = "HomeNetwork";
  server::gNotecardAvailable = false;
  for (uint32_t pass = 0; pass < 3UL * 3600UL; ++pass) {
    server::serviceNotecardSession(pass * 1000UL);
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK(server::gNotecardSession.outcome() == NOT_ASKED);
  CHECK_EQ(server::gLogged.size(), 0);
  // Available again: asked at that pass, not five minutes later.
  server::gNotecardAvailable = true;
  server::serviceNotecardSession(3UL * 3600UL * 1000UL + 250);
  CHECK(server::gNotecardSession.outcome() == SET);
  CHECK_EQ(server::gLogged.size(), 1);
  CHECK_EQ(J::alive(), 0);
}

// ---- The viewer's serviceNotecardSession() ----
static void testViewerPasses() {
  gCase = "viewer: asked at the first pass, printed once";
  fresh();
  viewer::start();
  viewer::notecard.onWifi();  // networks given as a list
  viewer::serviceNotecardSession(900);
  CHECK_TEXT(traced(), ASKED_STATUS + " | hub.get {} | kick | " + LENGTH_GIVEN + " | kick");
  CHECK(viewer::gNotecardSession.outcome() == SET);
  CHECK_EQ(viewer::notecard.duration, EXPECT_MINUTES);
  CHECK_TEXT(Serial.printed, wordsOf(SET) + "\n");
  CHECK_EQ(J::alive(), 0);

  fresh();
  uint32_t now = 900;
  for (uint32_t pass = 0; pass < 6UL * 60UL * 24UL * 60UL; ++pass) {  // 60 days, 10 seconds apart
    now += 10000UL;
    viewer::serviceNotecardSession(now);
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK_TEXT(Serial.printed, "");

  gCase = "viewer: no WiFi, asked every five minutes, printed once";
  fresh();
  viewer::start();
  viewer::notecard.wifiHardware = false;
  uint32_t asks = 0;
  now = 0xFFFF0000UL;
  for (uint32_t pass = 0; pass <= 5UL * AGAIN_S; ++pass) {
    const size_t before = hostTrace().size();
    viewer::serviceNotecardSession(now);
    if (hostTrace().size() != before) {
      ++asks;
      CHECK_EQ(pass % AGAIN_S, 0);
    }
    now += 1000UL;
  }
  CHECK_EQ(asks, 6);
  CHECK(traced().find("hub.") == std::string::npos);
  CHECK_TEXT(Serial.printed, wordsOf(NO_WIFI) + "\n");

  gCase = "viewer: no answer, then an answer";
  fresh();
  viewer::start();
  viewer::notecard.ssid = "HomeNetwork";
  viewer::notecard.noAnswerAt = 0;
  viewer::serviceNotecardSession(0);
  CHECK(viewer::gNotecardSession.outcome() == NO_ANSWER);
  CHECK_TEXT(Serial.printed, wordsOf(NO_ANSWER) + "\n");
  fresh();
  viewer::serviceNotecardSession(AGAIN_MS - 1);
  CHECK_EQ(hostTrace().size(), 0);
  viewer::serviceNotecardSession(AGAIN_MS);
  CHECK(viewer::gNotecardSession.outcome() == SET);
  CHECK_TEXT(Serial.printed, wordsOf(SET) + "\n");

  gCase = "viewer: not while the Notecard is marked unavailable";
  fresh();
  viewer::start();
  viewer::notecard.ssid = "HomeNetwork";
  viewer::gNotecardAvailable = false;
  for (uint32_t pass = 0; pass < 3UL * 3600UL; ++pass) {
    viewer::serviceNotecardSession(pass * 1000UL);
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK_TEXT(Serial.printed, "");
  viewer::gNotecardAvailable = true;
  viewer::serviceNotecardSession(3UL * 3600UL * 1000UL);
  CHECK(viewer::gNotecardSession.outcome() == SET);
  CHECK_EQ(J::alive(), 0);
}

// ---- A build that switches the length off (TANKALARM_WIFI_SESSION_MINUTES 0) ----
static void testSwitchedOff() {
  gCase = "switched off: the settings";
  CHECK(ncsession::SWITCHED_OFF);
  CHECK_EQ(ncsession::MINUTES, 0);
  CHECK_EQ(TANKALARM_WIFI_SESSION_MINUTES, 0);

  // Whatever the Notecard is (no WiFi, a named network, on WiFi with a list, a length there): it
  // is never due, and a question asks nothing, kicks nothing and gives nothing.
  for (int kind = 0; kind < 4; ++kind) {
    gCase = "switched off: nothing asked";
    fresh();
    Notecard card;
    if (kind == 1 || kind == 3) {
      card.ssid = "HomeNetwork";
    }
    if (kind == 2) {
      card.onWifi();
    }
    if (kind == 3) {
      card.hasDuration = true;
      card.duration = 240;
    }
    ncsession::Session session;
    const uint32_t times[] = {0, 1, AGAIN_MS, 86400000UL, 0x7FFFFFFFUL, 0xFFFFFFFFUL};
    for (uint32_t now : times) {
      CHECK(!session.due(now));
      CHECK(session.ask(card, now, kick) == NOT_ASKED);
      CHECK(!session.due(now + AGAIN_MS));
    }
    session.startOver();
    CHECK(!session.due(0));
    CHECK(session.outcome() == NOT_ASKED);
    CHECK(!session.done());
    CHECK_EQ(hostTrace().size(), 0);
    CHECK(card.hasDuration == (kind == 3));
    CHECK_EQ(card.duration, kind == 3 ? 240 : 0);
    CHECK_EQ(J::alive(), 0);
  }

  // The sketches' passes: a day of them, a second apart, across the clock's wrap, with the
  // settings given anew on the way. Nothing asked, nothing logged or printed.
  gCase = "switched off: the server's passes";
  fresh();
  server::start();
  server::notecard.ssid = "HomeNetwork";
  uint32_t now = 0xFFFF0000UL;
  for (uint32_t pass = 0; pass < 86400UL; ++pass) {
    if (pass == 40000UL) {
      server::gNotecardSession.startOver();
    }
    server::serviceNotecardSession(now);
    now += 1000UL;
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK_EQ(server::gLogged.size(), 0);
  CHECK_TEXT(Serial.printed, "");
  CHECK(!server::notecard.hasDuration);
  CHECK(server::gNotecardSession.outcome() == NOT_ASKED);

  gCase = "switched off: the viewer's passes";
  fresh();
  viewer::start();
  viewer::notecard.onWifi();
  now = 0xFFFF0000UL;
  for (uint32_t pass = 0; pass < 86400UL; ++pass) {
    viewer::serviceNotecardSession(now);
    now += 1000UL;
  }
  CHECK_EQ(hostTrace().size(), 0);
  CHECK_TEXT(Serial.printed, "");
  CHECK(!viewer::notecard.hasDuration);
  CHECK(viewer::gNotecardSession.outcome() == NOT_ASKED);
}

int main() {
  // Each line as it is printed: a run that the sanitizer ends still shows the checks that failed
  // before it.
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  if (ncsession::SWITCHED_OFF) {
    // The build that names 0 minutes: its own checks, and none of the others, which all are
    // about a Notecard that is asked.
    testSwitchedOff();
    gCase = "switched off: no hub.set in the run";
    fresh();
    CHECK_EQ(gHubSets, 0);
    CHECK_EQ(J::alive(), 0);
    std::printf("notecard_session (switched off): %d checks, %d failed\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
  }
  testSettings();
  testNetworkSetUpByName();
  testAnotherLengthIsReplaced();
  testListOfNetworks();
  testOnWifiTakesAllThree();
  testNoWifi();
  testLengthIsNeverTakenOff();
  testErrorBesideAName();
  testHubGetError();
  testRefused();
  testFaultAtEachRequest();
  testNoMemoryForTheLength();
  testSilenceIsTheLibrarysWord();
  testWithoutAKick();
  testWhenAsked();
  testWords();
  testServerPasses();
  testViewerPasses();

  // Over the whole run: every hub.set gave the length and nothing else. None took a length off.
  gCase = "every hub.set of the run";
  fresh();
  CHECK(gHubSets > 0);
  CHECK_EQ(gOtherHubSets, 0);
  CHECK_EQ(J::alive(), 0);

  std::printf("notecard_session (%d minutes): %d checks, %d failed\n", static_cast<int>(EXPECT_MINUTES),
              gChecks, gFailures);
  return gFailures ? 1 : 0;
}
