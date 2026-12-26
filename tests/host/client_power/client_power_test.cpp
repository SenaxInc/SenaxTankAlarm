// Host tests for what a client's Notecard says of its power, and for the emails to the admin that
// this brings: the rules in TankAlarm_ClientPower.h (clientpower::saidIn(), clientpower::Supply and
// the email's text), and the functions of the server sketch that go by them (clientPowerOf(),
// handlePowerNote(), sendOwedPowerEmails()). And for the two that keep and log what a daily report
// says of the client's cellular signal and of its Notecard's time without contact with Notehub
// (noteClientSignal(), logClientLinkGap()). See README.md.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include <Arduino.h>

#include <TankAlarm_ClientPower.h>
#include <TankAlarm_PanelDay.h>  // panelday::noteTime()
#include <client_power_utils.inc>  // tankalarm_signalIsWeak()

using clientpower::NOTES_HELD;
using clientpower::RETRY_MS;
using clientpower::SAID_BACK;
using clientpower::SAID_LOST;
using clientpower::SAID_NOTHING;
using clientpower::SAID_STARTED;
using clientpower::Said;
using clientpower::saidIn;
using clientpower::SAME_RETURN_SEC;
using clientpower::SETTLE_MS;
using clientpower::Supply;
using clientpower::TWO_EMAILS_MS;

// ---- What the lifted code takes from the rest of the sketch ----

// The Opta's millis() has 32 bits.
static uint32_t gNow = 1000;
static uint32_t millis() { return gNow; }
static double gClock = 0.0;
static double currentEpoch() { return gClock; }

static char gServerUid[48] = "dev:server";
static std::string gNotecardUid = "dev:server";  // that the server's Notecard gives when it is asked; empty: none
static std::vector<bool> gUidAsked;  // each time that it was asked, and whether the watchdog was kicked
static bool learnServerUid(bool kickWatchdog) {
  gUidAsked.push_back(kickWatchdog);
  if (!gNotecardUid.empty()) {
    strlcpy(gServerUid, gNotecardUid.c_str(), sizeof(gServerUid));
  }
  return gServerUid[0] != '\0';
}
static bool gPaused = false;
static bool gNotecardAvailable = true;
static bool gClientMetadataDirty = false;

// The clients that the server knows: by their metadata, or by the settings that it holds for them.
struct ClientMetadata {
  char clientUid[48];
  int8_t signalBars;
  int16_t signalRssi;
  int16_t signalRsrp;
  int16_t signalRsrq;
  char signalRat[8];
  double signalEpoch;
};
static std::map<std::string, ClientMetadata> gMetadata;
static bool gMetadataFull = false;
static ClientMetadata *findClientMetadata(const char *clientUid) {
  const auto at = gMetadata.find(clientUid);
  return at == gMetadata.end() ? nullptr : &at->second;
}
static ClientMetadata *findOrCreateClientMetadata(const char *clientUid) {
  if (ClientMetadata *held = findClientMetadata(clientUid)) {
    return held;
  }
  if (gMetadataFull) {
    return nullptr;
  }
  ClientMetadata fresh;
  memset(&fresh, 0, sizeof(fresh));
  strlcpy(fresh.clientUid, clientUid, sizeof(fresh.clientUid));
  fresh.signalBars = -1;
  return &(gMetadata[clientUid] = fresh);
}
struct ClientConfigSnapshot {
  char site[32];
};
static std::map<std::string, ClientConfigSnapshot> gConfigs;
static const ClientConfigSnapshot *findClientConfigSnapshot(const char *clientUid) {
  const auto at = gConfigs.find(clientUid);
  return at == gConfigs.end() ? nullptr : &at->second;
}
static const char *panelSiteName(const char *clientUid) {
  const ClientConfigSnapshot *config = findClientConfigSnapshot(clientUid);
  return config != nullptr ? config->site : "";
}
// The server's clock: so many minutes ahead of UTC, and an hour more from gAheadFrom on. (Its own rules
// are in TankAlarm_LocalClock.h: ../local_clock.)
static int gOffsetMinutes = -360;  // US Central, in winter
static uint32_t gAheadFrom = UINT32_MAX;
static int localOffsetMinutes(uint32_t at) { return gOffsetMinutes + (at >= gAheadFrom ? 60 : 0); }

static std::vector<std::string> gLog;  // the server's log: "warn power: ..."
static void addServerSerialLog(const char *message, const char *level = "info", const char *source = "server") {
  gLog.push_back(std::string(level) + " " + source + ": " + message);
}
static std::vector<std::string> gTransmissions;  // the transmission log: "UID|site|type|status|detail"
static void logTransmission(const char *clientUid, const char *site, const char *messageType, const char *status,
                            const char *detail) {
  gTransmissions.push_back(std::string(clientUid) + "|" + site + "|" + messageType + "|" + status + "|" + detail);
}
static int gKicks = 0;
static void dfuKickWatchdog() { ++gKicks; }

// The email alert: each call is kept, and answered as the case sets it: the number of recipients that
// the email went to, or that it was not taken (gEmailRefused, or for the client gRefuseFor alone).
struct Email {
  std::string subject, message, id, list;
  bool alarmId, asksWhetherFailed;
  uint32_t when;
};
static std::vector<Email> gEmails;
static uint8_t gRecipients = 1;
static bool gEmailRefused = false;
static std::string gRefuseFor;
static uint8_t sendEmailAlert(const char *subject, const char *message, const char *alarmId, bool *failed,
                              const char *messageId, const char *listKey) {
  gEmails.push_back({subject, message, messageId, listKey, alarmId != nullptr, failed != nullptr, gNow});
  const bool refused =
      gEmailRefused || (!gRefuseFor.empty() && std::string(message).find(gRefuseFor) != std::string::npos);
  if (failed != nullptr) {
    *failed = refused;
  }
  return refused ? 0 : gRecipients;
}

// As in the server sketch (the script lifts no struct): the test fails to build when the lifted code
// comes to use a field that it does not have.
struct ClientPower {
  char clientUid[48];
  clientpower::Supply supply;
};

#include <client_power_lifted.inc>

// ---- Checks ----
static unsigned long gChecks = 0;
static unsigned long gFailures = 0;
static std::string gCase;

#define CHECK(cond)                                                                                  \
  do {                                                                                               \
    ++gChecks;                                                                                       \
    if (!(cond)) {                                                                                   \
      ++gFailures;                                                                                   \
      std::printf("%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, gCase.c_str(), #cond);       \
    }                                                                                                \
  } while (0)

#define CHECK_NUM(got, want)                                                                         \
  do {                                                                                               \
    ++gChecks;                                                                                       \
    const long long got_ = (long long)(got);                                                         \
    const long long want_ = (long long)(want);                                                       \
    if (got_ != want_) {                                                                             \
      ++gFailures;                                                                                   \
      std::printf("%s:%d: [%s] %s is %lld, want %lld\n", __FILE__, __LINE__, gCase.c_str(), #got,    \
                  got_, want_);                                                                      \
    }                                                                                                \
  } while (0)

#define CHECK_TEXT(got, want)                                                                        \
  do {                                                                                               \
    ++gChecks;                                                                                       \
    const std::string got_ = (got);                                                                  \
    const std::string want_ = (want);                                                                \
    if (got_ != want_) {                                                                             \
      ++gFailures;                                                                                   \
      std::printf("%s:%d: [%s] %s is\n  \"%s\", want\n  \"%s\"\n", __FILE__, __LINE__, gCase.c_str(), \
                  #got, got_.c_str(), want_.c_str());                                                \
    }                                                                                                \
  } while (0)

static const uint32_t MIN_MS = 60000u;
static const uint32_t HOUR_MS = 3600000u;
// 2026-12-22 10:02:00 UTC-06:00, a Tuesday.
static const uint32_t TEN_02 = 1797955320u;
static const char *const LOST_TEXT = "USB power has been disconnected {usb-disabled}";
static const char *const BACK_TEXT = "USB power has been connected {usb-enabled}";
static const char *const STARTED_TEXT = "boot (brown-out & hard reset [17632])";

static std::string told(const Supply &supply, const char *who = "Ridge (dev:1)") {
  char text[480];
  supply.describe(who, localOffsetMinutes, text, sizeof(text));
  return text;
}

// ---- The rules ----

static void testWhatANoteSays() {
  gCase = "what a note says";
  CHECK_NUM(saidIn(LOST_TEXT), SAID_LOST);
  CHECK_NUM(saidIn(BACK_TEXT), SAID_BACK);
  CHECK_NUM(saidIn(STARTED_TEXT), SAID_STARTED);
  // Whatever stands around the words.
  CHECK_NUM(saidIn("{usb-disabled}"), SAID_LOST);
  CHECK_NUM(saidIn("battery: 4.9V {usb-enabled} {normal}"), SAID_BACK);
  // More than one of them: a supply that is gone comes first, then a start.
  CHECK_NUM(saidIn("boot (brown-out & hard reset [17632]) {usb-disabled}"), SAID_LOST);
  CHECK_NUM(saidIn("boot (brown-out & hard reset [17632]) {usb-enabled}"), SAID_STARTED);
  CHECK_NUM(saidIn("{usb-enabled} boot (brown-out & hard reset [17632])"), SAID_STARTED);
  // Other notes of the Notecard's health.
  CHECK_NUM(saidIn("boot (hard reset [17632])"), SAID_NOTHING);
  CHECK_NUM(saidIn("boot (soft reset [17632])"), SAID_NOTHING);
  CHECK_NUM(saidIn("battery voltage is low {low}"), SAID_NOTHING);
  CHECK_NUM(saidIn(""), SAID_NOTHING);
  CHECK_NUM(saidIn(nullptr), SAID_NOTHING);
}

// The waits as the README gives them. The cases below go by their names.
static void testWaits() {
  gCase = "the waits";
  CHECK_NUM(SETTLE_MS, 2 * MIN_MS);
  CHECK_NUM(TWO_EMAILS_MS, 3 * HOUR_MS);
  CHECK_NUM(RETRY_MS, 5 * MIN_MS);
  CHECK_NUM(SAME_RETURN_SEC, 2 * 60);
  CHECK_NUM(NOTES_HELD, 16);
}

// The email of a loss, and the one of its return: each two minutes after its note, and once.
static void testLossAndReturn() {
  gCase = "a loss and its return";
  Supply s;
  uint32_t now = 5000;
  CHECK(!s.lost() && !s.owed() && !s.due(now + 10 * HOUR_MS));
  CHECK_NUM(s.newestAt(), 0);
  CHECK(!s.take(SAID_NOTHING, TEN_02, now));
  CHECK(!s.owed());
  CHECK_NUM(s.newestAt(), 0);
  CHECK(s.take(SAID_LOST, TEN_02, now));
  CHECK(s.lost() && s.owed());
  CHECK_NUM(s.newestAt(), TEN_02);
  CHECK(!s.due(now));
  CHECK(!s.due(now + SETTLE_MS - 1));
  CHECK(s.due(now + SETTLE_MS));
  CHECK_TEXT(s.subject(), "TankAlarm Client Power Lost");
  CHECK_TEXT(told(s), "Ridge (dev:1) lost power at 10:02 AM on Dec 22. Its modem sent this on its backup capacitor. "
                      "No readings or alarms come from this client until its power is back.");
  now += SETTLE_MS;
  s.told(now);
  CHECK(!s.owed() && !s.due(now + 10 * HOUR_MS));
  // The same note again, as Notehub's route may send it twice: nothing new.
  CHECK(!s.take(SAID_LOST, TEN_02, now + 1000));
  CHECK(!s.owed());

  now += 5 * HOUR_MS;
  const uint32_t back = TEN_02 + 5 * 3600 + 12 * 60 + 30;
  CHECK(s.take(SAID_BACK, back, now));
  CHECK(!s.lost() && s.owed());
  CHECK(!s.due(now + SETTLE_MS - 1) && s.due(now + SETTLE_MS));
  CHECK_TEXT(s.subject(), "TankAlarm Client Power Back");
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 3:14 PM on Dec 22. It was out for 5 h 12 min, from "
                      "10:02 AM on Dec 22.");
  s.told(now + SETTLE_MS);
  CHECK(!s.take(SAID_BACK, back, now + SETTLE_MS + 1000));
  CHECK(!s.owed());
}

// An outage over the hour in which the clock changes: each time is told as the clock was at that time.
static void testOutageOverTheClocksChange() {
  gCase = "an outage over the clock's change";
  const uint32_t change = 1805011200u;  // 2027-03-14, 2:00 AM in Tulsa, which is then 3:00 AM
  gAheadFrom = change;
  Supply s;
  s.take(SAID_LOST, change - 58 * 60, 5000);
  s.take(SAID_BACK, change + 14 * 60, 5000 + 72 * MIN_MS);
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 3:14 AM on Mar 14. It was out for 1 h 12 min, from 1:02 AM on "
                      "Mar 14.");
  gAheadFrom = UINT32_MAX;
}

// The capacitor did not last until the note of the loss was sent: both notes come together once the
// power is back, in either order, and make one email of the whole outage.
static void testBothNotesTogether() {
  const uint32_t started = TEN_02 + 38 * 60, back = started + 2;
  const char *const WANT = "Ridge (dev:1) has power again since 10:40 AM on Dec 22. It was out for 38 min, from "
                           "10:02 AM on Dec 22.";
  for (int turned = 0; turned <= 1; ++turned) {
    for (int start = 0; start <= 2; ++start) {
      gCase = std::string("both notes together, ") + (turned ? "the return first" : "the loss first") +
              (start == 0 ? "" : start == 1 ? ", with the start's note after them" : ", with the start's note first");
      Supply s;
      uint32_t now = 5000;
      if (start == 2) {
        CHECK(s.take(SAID_STARTED, started, now));
      }
      if (turned) {
        s.take(SAID_BACK, back, now);
        s.take(SAID_LOST, TEN_02, now + 4000);
      } else {
        s.take(SAID_LOST, TEN_02, now);
        s.take(SAID_BACK, back, now + 4000);
      }
      if (start == 1) {
        CHECK(!s.take(SAID_STARTED, started, now + 8000));
      }
      CHECK(!s.lost() && s.owed());
      CHECK(!s.due(now + SETTLE_MS - 1) && s.due(now + SETTLE_MS));
      CHECK_TEXT(told(s), WANT);
      s.told(now + SETTLE_MS);
      CHECK(!s.owed());
    }
  }
}

// A Notecard that starts after it had run out of power as well tells of no loss: how long the power
// was out is not known. Its own two notes of the return, of its start and of the supply, make one
// email.
static void testReturnWithoutALoss() {
  gCase = "a return without a loss";
  const char *const WANT = "Ridge (dev:1) has power again since 10:02 AM on Dec 22. When it was lost is not known.";
  for (Said first : {SAID_STARTED, SAID_BACK}) {
    Supply s;
    CHECK(s.take(first, TEN_02, 5000));
    CHECK(!s.lost() && s.owed());
    CHECK(!s.take(first == SAID_BACK ? SAID_STARTED : SAID_BACK, TEN_02 + 5, 6000));
    CHECK_TEXT(told(s), WANT);
    s.told(5000 + SETTLE_MS);
    // A later "{usb-enabled}" without a loss before it is no news (the client's settings say it again).
    CHECK(!s.take(SAID_BACK, TEN_02 + 5 * 3600, 5000 + 5 * HOUR_MS));
    CHECK(!s.owed());
    // The Notecard started once more, a day later: its power was out again.
    CHECK(s.take(SAID_STARTED, TEN_02 + 86400, 5000 + 24 * HOUR_MS));
    CHECK(s.owed());
    CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 10:02 AM on Dec 23. When it was lost is not known.");
  }
}

// The Notecard writes one note of each start. However soon after another one it comes, it tells of one
// more outage: the capacitor had not been charged again, so its loss left no note. Alone, or with a
// "{usb-enabled}" after or before it, which is of the same return.
static void testStartsCloseTogether() {
  for (const uint32_t apart : {1u, 60u, SAME_RETURN_SEC - 1, SAME_RETURN_SEC, 300u, 599u, 600u, 3600u}) {
    for (int supply = -1; supply <= 1; ++supply) {
      gCase = "two starts " + std::to_string(apart) + " s apart, " +
              (supply == 0 ? "alone" : supply < 0 ? "each after its {usb-enabled}" : "each before its {usb-enabled}");
      const auto comesBack = [supply](Supply &s, uint32_t at, uint32_t now) {
        bool news = supply < 0 && s.take(SAID_BACK, at - 1, now);
        news = s.take(SAID_STARTED, at, now) || news;
        CHECK(supply <= 0 || !s.take(SAID_BACK, at + 1, now));
        return news;
      };
      char again[40];
      clientpower::clockText(TEN_02 + apart, -360, again, sizeof(again));
      const std::string want =
          std::string("Ridge (dev:1) has power again since ") + again + ". When it was lost is not known.";
      Supply both;
      CHECK(comesBack(both, TEN_02, 5000));
      CHECK(comesBack(both, TEN_02 + apart, 5000 + apart * 1000));
      CHECK_TEXT(told(both), want + " It lost power 2 times in all.");
      // ... and with an email between them, which told of the first.
      Supply told_;
      CHECK(comesBack(told_, TEN_02, 5000));
      told_.told(5000 + SETTLE_MS);
      const uint32_t now = 5000 + std::max(apart * 1000, SETTLE_MS + 1000);
      CHECK(!told_.owed());
      CHECK(comesBack(told_, TEN_02 + apart, now));
      CHECK(!told_.lost() && told_.owed() && !told_.due(now + SETTLE_MS - 1) && told_.due(now + SETTLE_MS));
      CHECK_TEXT(told(told_), want);
    }
  }

  // A return that only the supply's notes have told of so far, one or two of them: the start right
  // after them is of the same return, a later one is not, nor is a second one.
  for (const bool withLoss : {false, true}) {
    for (const bool withEmail : {false, true}) {
      gCase = std::string("a start after {usb-enabled}") + (withLoss ? ", with the loss" : "") +
              (withEmail ? ", after the email" : "");
      Supply s;
      if (withLoss) CHECK(s.take(SAID_LOST, TEN_02 - 600, 5000));
      CHECK(s.take(SAID_BACK, TEN_02, 5000));
      if (withEmail) s.told(5000 + SETTLE_MS);
      Supply later = s;
      CHECK(later.take(SAID_STARTED, TEN_02 + SAME_RETURN_SEC, 700000));
      CHECK(later.owed());
      for (const uint32_t after : {1u, 2u, 20u, SAME_RETURN_SEC - 1}) {
        for (const bool twice : {false, true}) {
          Supply same = s;
          if (twice) CHECK(!same.take(SAID_BACK, TEN_02 + 1, 699000));
          CHECK(!same.take(SAID_STARTED, TEN_02 + after, 700000));
          CHECK(same.owed() == !withEmail);
          CHECK_TEXT(told(same), told(s));
          CHECK(same.take(SAID_STARTED, TEN_02 + after + 1, 701000));
          CHECK(same.owed());
        }
      }
    }
  }

  // Whatever the Notecard writes of a start after an email about a return went out is news, however
  // late the note of that return had come.
  for (const Said first : {SAID_STARTED, SAID_BACK}) {
    for (uint32_t late = 0; late <= 300; ++late) {
      gCase = "a start in the second of the email, the note before it " + std::to_string(late) + " s late";
      Supply s;
      uint32_t now = 5000 + late * 1000;
      CHECK(s.take(first, TEN_02, now));
      while (!s.due(now)) now += 1000;
      s.told(now);
      CHECK(s.take(SAID_STARTED, TEN_02 + (now - 5000) / 1000, now + 15000));
      CHECK(s.owed());
    }
  }
}

// Notes that come out of their order are read in the order in which they were written. A loss that is
// older than what the last email told of does not turn the power off again, and owes no email: when
// that email had a return of unknown length, it was this one's. When the return was no news, the loss
// is.
static void testLateNotes() {
  gCase = "the note of a loss comes long after its return's";
  Supply s;
  CHECK(s.take(SAID_BACK, TEN_02 + 3600, 5000));  // the first note of all
  s.told(5000 + SETTLE_MS);
  CHECK(!s.take(SAID_LOST, TEN_02, 5000 + HOUR_MS));
  CHECK(!s.lost() && !s.owed());
  CHECK_NUM(s.newestAt(), TEN_02 + 3600);

  gCase = "... whose return was no news";
  CHECK(!s.take(SAID_BACK, TEN_02 + 7200, 5000 + 2 * HOUR_MS));
  CHECK(!s.owed());
  CHECK(s.take(SAID_LOST, TEN_02 + 7000, 5000 + 2 * HOUR_MS + 1000));
  CHECK(!s.lost() && s.owed());
  CHECK(!s.due(5000 + 2 * HOUR_MS + 1000 + SETTLE_MS - 1) && s.due(5000 + 2 * HOUR_MS + 1000 + SETTLE_MS));
  CHECK_NUM(s.newestAt(), TEN_02 + 7200);
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 12:02 PM on Dec 22. It was out for 3 min, from "
                      "11:58 AM on Dec 22.");
  s.told(5000 + 2 * HOUR_MS + 1000 + SETTLE_MS);
  // ... which comes again: nothing new.
  CHECK(!s.take(SAID_LOST, TEN_02 + 7000, 5000 + 3 * HOUR_MS));
  CHECK(!s.owed());
  // An outage before the one that was told: that email said how it is now.
  CHECK(!s.take(SAID_LOST, TEN_02 + 5000, 5000 + 3 * HOUR_MS));
  CHECK(!s.take(SAID_BACK, TEN_02 + 5100, 5000 + 3 * HOUR_MS));
  CHECK(!s.lost() && !s.owed());

  // The Notecard's start, and then the supply's return, while the power was known to be there. The
  // note of the start is the only one that tells of the outage, and it comes last.
  gCase = "a start after the return that it was written before";
  Supply b;
  CHECK(b.take(SAID_BACK, TEN_02, 5000));
  b.told(5000 + SETTLE_MS);
  CHECK(!b.take(SAID_BACK, TEN_02 + 3605, 5000 + HOUR_MS));
  CHECK(!b.owed());
  CHECK(b.take(SAID_STARTED, TEN_02 + 3600, 9000 + HOUR_MS));
  CHECK(!b.lost() && b.owed());
  CHECK(!b.due(9000 + HOUR_MS + SETTLE_MS - 1) && b.due(9000 + HOUR_MS + SETTLE_MS));
  CHECK_TEXT(told(b), "Ridge (dev:1) has power again since 11:02 AM on Dec 22. When it was lost is not known.");
  // ... and the note of the loss after all.
  CHECK(!b.take(SAID_LOST, TEN_02 + 3000, 10000 + HOUR_MS));
  CHECK_TEXT(told(b), "Ridge (dev:1) has power again since 11:02 AM on Dec 22. It was out for 10 min, from "
                      "10:52 AM on Dec 22.");

  gCase = "an old return after a newer loss";
  Supply t;
  CHECK(t.take(SAID_STARTED, TEN_02, 5000));
  t.told(5000 + SETTLE_MS);
  CHECK(t.take(SAID_LOST, TEN_02 + 3600, 5000 + HOUR_MS));
  CHECK(!t.take(SAID_BACK, TEN_02 + 1, 6000 + HOUR_MS));
  CHECK(!t.take(SAID_BACK, TEN_02 + 1800, 6000 + HOUR_MS));
  CHECK(t.lost());
  CHECK_TEXT(told(t), "Ridge (dev:1) lost power at 11:02 AM on Dec 22. Its modem sent this on its backup capacitor. "
                      "No readings or alarms come from this client until its power is back.");
  // A start between the two is one of another outage, whose loss left no note.
  CHECK(t.take(SAID_STARTED, TEN_02 + 1800, 7000 + HOUR_MS));
  CHECK(t.lost() && told(t).find(" lost power at 11:02 AM on Dec 22. ") != std::string::npos);
  CHECK(told(t).find(" It lost power 2 times since the last email about it.") != std::string::npos);

  gCase = "a loss of an outage before the last one";
  Supply u;
  CHECK(u.take(SAID_STARTED, TEN_02 + 60, 6000));    // no note of its loss
  CHECK(u.take(SAID_STARTED, TEN_02 + 7200, 7000));  // nor of this one's
  const char *const WANT_ONE = "Ridge (dev:1) has power again since 12:02 PM on Dec 22. When it was lost is not known. "
                               "It lost power 2 times in all.";
  CHECK_TEXT(told(u), WANT_ONE);
  CHECK(!u.take(SAID_LOST, TEN_02 + 30, 8000));  // of the first outage: not of this one
  CHECK_TEXT(told(u), WANT_ONE);
  CHECK(!u.take(SAID_LOST, TEN_02 + 7000, 9000));  // this one's
  const std::string LAST_OF_TWO = "Ridge (dev:1) has power again since 12:02 PM on Dec 22. It was out for 3 min, from "
                                  "11:58 AM on Dec 22. It lost power 2 times";
  CHECK_TEXT(told(u), LAST_OF_TWO + " in all.");  // there was no email before

  gCase = "two outages, the return of each before its loss";
  Supply v;
  CHECK(v.take(SAID_BACK, TEN_02, 5000));
  v.told(5000 + SETTLE_MS);
  CHECK(!v.take(SAID_BACK, TEN_02 + 3600, 5000 + HOUR_MS));
  CHECK(v.take(SAID_LOST, TEN_02 + 3000, 6000 + HOUR_MS));
  CHECK(!v.take(SAID_BACK, TEN_02 + 7200, 7000 + HOUR_MS));
  CHECK(v.take(SAID_LOST, TEN_02 + 7000, 8000 + HOUR_MS));
  CHECK_TEXT(told(v), LAST_OF_TWO + " since the last email about it.");

  // Each loss belongs to the return that was written after it, not to the one that came last.
  for (int turned = 0; turned <= 1; ++turned) {
    gCase = std::string("two outages, both returns before both losses, ") + (turned ? "the later first" : "in turn");
    Supply w;
    CHECK(w.take(SAID_BACK, TEN_02, 5000));
    w.told(5000 + SETTLE_MS);
    CHECK(!w.take(SAID_BACK, TEN_02 + 3600, 5000 + HOUR_MS));
    CHECK(!w.take(SAID_BACK, TEN_02 + 7200, 6000 + HOUR_MS));
    CHECK(!w.owed());
    CHECK(w.take(SAID_LOST, TEN_02 + (turned ? 7000 : 3000), 7000 + HOUR_MS));
    CHECK(w.take(SAID_LOST, TEN_02 + (turned ? 3000 : 7000), 8000 + HOUR_MS));
    CHECK(!w.lost() && w.owed());
    CHECK_TEXT(told(w), LAST_OF_TWO + " since the last email about it.");
  }
}

// More notes than are held. In their order all count, and what the oldest said is not lost with
// them: how often the power went, and that it is gone when no newer note says anything else. One that
// is older than all that are held is left alone.
static void testMoreNotesThanAreHeld() {
  gCase = "more notes than are held, in order";
  const uint32_t outages = 20;
  const auto lostAt = [](uint32_t i) { return TEN_02 + i * 1200; };
  const auto backAt = [](uint32_t i) { return TEN_02 + i * 1200 + 600; };
  Supply s;
  for (uint32_t i = 0; i < outages; ++i) {
    CHECK(s.take(SAID_LOST, lostAt(i), 5000));
    CHECK(s.take(SAID_BACK, backAt(i), 5000));
  }
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 4:32 PM on Dec 22. It was out for 10 min, from 4:22 PM on "
                      "Dec 22. It lost power 20 times in all.");
  s.told(5000 + SETTLE_MS);
  CHECK(!s.owed());
  // ... and none of them counts once more as the later ones push it out.
  for (uint32_t i = outages; i < 2 * outages; ++i) {
    const uint32_t since = i - outages + 1;
    CHECK(s.take(SAID_LOST, lostAt(i), 900000));
    const size_t often = told(s).find(" It lost power " + std::to_string(since) + " times since the last email");
    CHECK((often != std::string::npos) == (since > 1));
    CHECK(s.take(SAID_BACK, backAt(i), 900000));
  }

  gCase = "more notes than are held, the newest first";
  Supply t;
  uint32_t news = 0;
  for (uint32_t i = outages; i-- > 0;) {
    const bool back = t.take(SAID_BACK, backAt(i), 5000), loss = t.take(SAID_LOST, lostAt(i), 5000);
    // Of the first return the loss is not known yet: an outage is counted for it. Each further one
    // is the first note of all in its turn, and its loss is of the same outage.
    CHECK(!loss);
    news += back ? 1 : 0;
  }
  CHECK_NUM(news, NOTES_HELD / 2);
  CHECK_NUM(t.newestAt(), backAt(outages - 1));
  CHECK_TEXT(told(t), "Ridge (dev:1) has power again since 4:32 PM on Dec 22. It was out for 10 min, from 4:22 PM on "
                      "Dec 22. It lost power 8 times in all.");

  // A loss that is no longer held itself, as the returns after it take every place: it ends at the
  // first of them all the same. Another one that comes late is read in its place.
  gCase = "a loss, as many notes after it as are held, and one that comes late";
  Supply u;
  CHECK(u.take(SAID_LOST, TEN_02, 5000));
  for (uint32_t i = 1; i <= NOTES_HELD; ++i) CHECK(u.take(SAID_BACK, TEN_02 + i * 60, 5000) == (i == 1));
  CHECK(!u.take(SAID_LOST, TEN_02 + 59, 5000));  // older than all of them
  CHECK_TEXT(told(u), "Ridge (dev:1) has power again since 10:03 AM on Dec 22. It was out for 1 min, from 10:02 AM on "
                      "Dec 22.");
  CHECK(u.take(SAID_LOST, TEN_02 + 90, 5000));  // among them
  CHECK_TEXT(told(u), "Ridge (dev:1) has power again since 10:04 AM on Dec 22. It was out for less than a minute, from "
                      "10:03 AM on Dec 22. It lost power 2 times in all.");
  // ... or in the second of the oldest one.
  Supply v;
  v.take(SAID_LOST, TEN_02, 5000);
  for (uint32_t i = 1; i <= NOTES_HELD; ++i) v.take(SAID_BACK, TEN_02 + i * 60, 5000);
  CHECK(v.take(SAID_LOST, TEN_02 + 60, 5000));
  CHECK_TEXT(told(v), "Ridge (dev:1) has power again since 10:04 AM on Dec 22. It was out for 1 min, from 10:03 AM on "
                      "Dec 22. It lost power 2 times in all.");
}

// What the notes say does not hang on the order in which they come. Random histories, as a Notecard
// may write them: losses and returns in turn, a start with some of the returns, before or after its
// note of the supply, and some notes missing. Each is read in its own order, and in another one with
// some of the notes twice: whether the power is there, whether an email is owed, and its text are the
// same. Of up to as many notes as are held in any order, and of more when none comes behind more than
// half as many that were written after it. An email may have gone out after the first few.
static void testOrderOfArrival() {
  gCase = "the order of arrival";
  std::mt19937 random(369);
  const auto upTo = [&random](uint32_t most) { return (uint32_t)(random() % (most + 1)); };
  struct Written {
    Said said;
    uint32_t at;
  };
  unsigned long read = 0, longOnes = 0, withEmail = 0;
  for (int history = 0; history < 30000; ++history) {
    std::vector<Written> notes;
    uint32_t t = TEN_02;
    const uint32_t outages = 1 + upTo(history % 2 == 0 ? 4 : 24);
    for (uint32_t i = 0; i < outages; ++i) {
      t += 1 + upTo(upTo(1) == 0 ? 30 : 5000);
      if (upTo(4) != 0) notes.push_back({SAID_LOST, t});
      t += 1 + upTo(upTo(1) == 0 ? 30 : 5000);
      const uint32_t of = upTo(5);  // which notes there are of the return
      if (of == 1 || of == 2) notes.push_back({SAID_STARTED, t++});
      if (of != 1 && of != 0) notes.push_back({SAID_BACK, t++});
      if (of == 3) notes.push_back({SAID_STARTED, t + upTo(20)});
      t += 21;
    }
    if (notes.empty()) continue;
    const size_t told_ = upTo(2) == 0 ? upTo((uint32_t)notes.size()) : 0;  // that an email told of
    // The rest, each with the place in which it comes.
    std::vector<std::pair<uint32_t, Written>> rest;
    const bool isLong = notes.size() > NOTES_HELD;
    for (size_t i = told_; i < notes.size(); ++i) {
      const uint32_t place = isLong ? 100 * (uint32_t)i + upTo(100 * NOTES_HELD / 2) : upTo(1000000);
      rest.push_back({place, notes[i]});
      if (upTo(5) == 0) rest.push_back({place + upTo(100), notes[i]});  // twice
    }
    std::stable_sort(rest.begin(), rest.end(), [](const std::pair<uint32_t, Written> &a,
                                                  const std::pair<uint32_t, Written> &b) { return a.first < b.first; });
    Supply inOrder, asTheyCame;
    for (size_t i = 0; i < told_; ++i) {
      inOrder.take(notes[i].said, notes[i].at, 5000);
      asTheyCame.take(notes[i].said, notes[i].at, 5000);
    }
    if (told_ > 0) {
      inOrder.told(6000);
      asTheyCame.told(6000);
      CHECK(!inOrder.owed());
      ++withEmail;
    }
    for (size_t i = told_; i < notes.size(); ++i) inOrder.take(notes[i].said, notes[i].at, 7000);
    for (const auto &note : rest) asTheyCame.take(note.second.said, note.second.at, 7000);
    CHECK(inOrder.lost() == (notes.back().said == SAID_LOST));
    CHECK(asTheyCame.lost() == inOrder.lost() && asTheyCame.owed() == inOrder.owed());
    CHECK_NUM(asTheyCame.newestAt(), notes.back().at);
    CHECK_TEXT(told(asTheyCame), told(inOrder));
    ++read;
    longOnes += isLong ? 1 : 0;
  }
  std::printf("  the order of arrival: %lu histories, %lu of them longer than what is held, %lu with an email before\n",
              read, longOnes, withEmail);
  CHECK(longOnes > 5000 && withEmail > 5000);
}

// Every outage counts once, whatever notes it left (of its loss, of the Notecard's start, or of both,
// and of the supply's return after or before that of the start), and the email names the last one's
// times. Random histories, whose text the test writes itself: of up to as many notes as are held, in
// any order, and longer ones in their own. An email may have gone out after some of the outages. One
// thing the notes do not tell, and it is left out: a start without a loss within SAME_RETURN_SEC of a
// return that had no start.
static void testEveryOutageCounts() {
  gCase = "every outage counts";
  std::mt19937 random(1222);
  const auto upTo = [&random](uint32_t most) { return (uint32_t)(random() % (most + 1)); };
  unsigned long withoutLoss = 0, soonAfter = 0, withEmail = 0;
  for (int history = 0; history < 30000; ++history) {
    std::vector<std::pair<uint32_t, Said>> notes;
    const bool isLong = history % 4 == 0;
    const uint32_t wanted = 1 + upTo(isLong ? 40 : 7), told_ = upTo(1) == 0 ? upTo(wanted - 1) : 0;
    uint32_t t = TEN_02, lostAt = 0, backAt = 0, outages = 0;
    size_t emailAfter = 0;
    bool hadStart = true, lasts = false;
    for (uint32_t i = 0; i < wanted; ++i) {
      const bool loss = upTo(2) != 0, start = !loss || upTo(1) == 0, supply = !start || upTo(1) == 0;
      if (!isLong && notes.size() + 3 > NOTES_HELD) break;
      lasts = loss && i + 1 == wanted && upTo(2) == 0;
      const uint32_t before = t;
      if (!loss && !hadStart) t += SAME_RETURN_SEC;
      t += 1 + upTo(upTo(1) == 0 ? 60 : 5000);
      lostAt = loss ? t : 0;
      if (loss) notes.push_back({t, SAID_LOST});
      ++outages;
      if (lasts) break;
      t += 1 + upTo(upTo(1) == 0 ? 60 : 5000);
      withoutLoss += loss ? 0 : 1;
      soonAfter += !loss && i > 0 && t - before < SAME_RETURN_SEC ? 1 : 0;
      const uint32_t second = t + (start && supply ? upTo(20) : 0);
      const bool startFirst = start && (!supply || upTo(2) != 0);
      // Without a loss the note of the supply is no news, unless it is the first of all.
      backAt = startFirst || loss || notes.empty() ? t : second;
      if (start) notes.push_back({startFirst ? t : second, SAID_STARTED});
      if (supply) notes.push_back({startFirst ? second : t, SAID_BACK});
      t = second;
      hadStart = start;
      if (i + 1 == told_) {
        emailAfter = notes.size();
        outages = 0;
      }
    }
    if (outages == 0) continue;
    Supply s;
    const auto give = [&](size_t from, size_t to) {
      std::vector<std::pair<uint32_t, Said>> some(notes.begin() + from, notes.begin() + to);
      if (!isLong) std::shuffle(some.begin(), some.end(), random);
      for (const auto &note : some) s.take(note.second, note.first, 5000);
    };
    if (emailAfter > 0) {
      give(0, emailAfter);
      CHECK(s.owed());
      s.told(6000);
      CHECK(!s.owed());
      ++withEmail;
    }
    give(emailAfter, notes.size());
    char began[40], ended[40], span[24];
    clientpower::clockText(lostAt, -360, began, sizeof(began));
    clientpower::clockText(backAt, -360, ended, sizeof(ended));
    clientpower::spanText(backAt - lostAt, span, sizeof(span));
    std::string want = "Ridge (dev:1) ";
    if (lasts) {
      want += std::string("lost power at ") + began + ". Its modem sent this on its backup capacitor. No readings or "
                                                      "alarms come from this client until its power is back.";
    } else if (lostAt == 0) {
      want += std::string("has power again since ") + ended + ". When it was lost is not known.";
    } else {
      want += std::string("has power again since ") + ended + ". It was out for " + span + ", from " + began + ".";
    }
    if (outages > 1) {
      want += " It lost power " + std::to_string(outages) + " times " +
              (emailAfter > 0 ? "since the last email about it." : "in all.");
    }
    CHECK(s.owed() && s.lost() == lasts);
    CHECK_TEXT(told(s), want);
  }
  std::printf("  every outage counts: %lu without the note of its loss, %lu of them within two minutes of the return "
              "before; %lu histories with an email\n",
              withoutLoss, soonAfter, withEmail);
  CHECK(withoutLoss > 20000 && soonAfter > 2000 && withEmail > 8000);
}

// The times of the notes are whole seconds. Of notes of the same one, that which comes later was
// written later.
static void testSameSecond() {
  gCase = "a loss and its return in one second";
  Supply s;
  CHECK(s.take(SAID_LOST, TEN_02, 5000));
  CHECK(s.take(SAID_BACK, TEN_02, 6000));
  CHECK(!s.lost());
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 10:02 AM on Dec 22. It was out for less than a minute, "
                      "from 10:02 AM on Dec 22.");
  gCase = "a return in the second of the next loss";
  Supply t;
  CHECK(t.take(SAID_LOST, TEN_02 - 3600, 5000));
  CHECK(t.take(SAID_BACK, TEN_02, 6000));
  CHECK(t.take(SAID_LOST, TEN_02, 7000));
  CHECK(t.lost());
  // ... whose own return is known already.
  Supply u;
  CHECK(u.take(SAID_LOST, TEN_02 - 3600, 5000));
  CHECK(u.take(SAID_BACK, TEN_02, 6000));
  CHECK(!u.take(SAID_BACK, TEN_02 + 300, 7000));
  CHECK(u.take(SAID_LOST, TEN_02, 8000));
  CHECK(!u.lost());
  CHECK_TEXT(told(u), "Ridge (dev:1) has power again since 10:07 AM on Dec 22. It was out for 5 min, from 10:02 AM on "
                      "Dec 22. It lost power 2 times in all.");
  // ... and which an email told of before the note of that loss came. The loss is told, as the power is
  // gone, and counts for none: with its return things are as the email had them. Both notes are news.
  // The same with nobody there to tell of the loss.
  for (int nobody = 0; nobody <= 1; ++nobody) {
    Supply v;
    CHECK(v.take(SAID_BACK, TEN_02, 5000));
    v.told(5000 + SETTLE_MS);
    CHECK(v.take(SAID_LOST, TEN_02, 5000 + 5 * MIN_MS) && v.lost() && v.owed());
    if (nobody != 0) v.nobodyToTell();
    CHECK(v.take(SAID_BACK, TEN_02 + 600, 5000 + 6 * MIN_MS) && !v.lost() && !v.owed());
  }
}

// A supply that keeps coming and going: two emails, and then none before three hours after the
// first of the two, with how often it went meanwhile. It counts what the last email did not tell.
static void testComingAndGoing() {
  gCase = "coming and going";
  Supply s;
  std::vector<uint32_t> sent;
  std::vector<std::string> texts;
  // Ten minutes off, ten minutes on, for six hours: 18 times.
  for (uint32_t m = 0; m < 24 * 60; ++m) {
    const uint32_t now = 5000 + m * MIN_MS;
    if (m < 6 * 60 && m % 20 == 0) CHECK(s.take(SAID_LOST, TEN_02 + m * 60, now));
    if (m < 6 * 60 && m % 20 == 10) CHECK(s.take(SAID_BACK, TEN_02 + m * 60, now));
    if (s.due(now)) {
      sent.push_back(m);
      texts.push_back(told(s));
      s.told(now);
    }
  }
  // Two minutes after the first loss and the first return; then each three hours after the one
  // before the last. The last of them tells that the power is back for good.
  const std::vector<uint32_t> want = {2, 12, 182, 192, 362};
  CHECK(sent == want);
  if (texts.size() == want.size()) {
    CHECK(texts[0].find("times") == std::string::npos && texts[1].find("times") == std::string::npos);
    CHECK(texts[2].find(" lost power at 1:02 PM on Dec 22. ") != std::string::npos);
    CHECK(texts[2].find(" It lost power 9 times since the last email about it.") != std::string::npos);
    CHECK(texts[3].find("times") == std::string::npos);
    CHECK_TEXT(texts[4], "Ridge (dev:1) has power again since 3:52 PM on Dec 22. It was out for 10 min, from 3:42 PM on "
                         "Dec 22. It lost power 8 times since the last email about it.");
  }
  CHECK(!s.lost() && !s.owed());

  // A loss a day for a year and a half, and then two in an hour: the limit holds after any number of
  // emails.
  gCase = "after many emails";
  Supply t;
  uint32_t now = 5000;
  for (uint32_t day = 0; day < 600; ++day) {
    now += 24 * HOUR_MS;
    CHECK(t.take(day % 2 == 0 ? SAID_LOST : SAID_BACK, TEN_02 + day * 86400u, now));
    CHECK(t.due(now + SETTLE_MS));
    t.told(now + SETTLE_MS);
    if (day > 250) {
      Supply next = t;
      CHECK(next.take(day % 2 == 0 ? SAID_BACK : SAID_LOST, TEN_02 + day * 86400u + 1200, now + 20 * MIN_MS));
      CHECK(next.due(now + 20 * MIN_MS + SETTLE_MS));
      next.told(now + 20 * MIN_MS + SETTLE_MS);
      CHECK(next.take(day % 2 == 0 ? SAID_LOST : SAID_BACK, TEN_02 + day * 86400u + 2400, now + 40 * MIN_MS));
      CHECK(!next.due(now + 40 * MIN_MS + SETTLE_MS));
      CHECK(next.due(now + SETTLE_MS + TWO_EMAILS_MS));
    }
  }
}

// The server's Notecard did not take an email: it is tried again after five minutes, with what there
// is to tell by then. And the times across the wrap of the server's 32-bit clock.
static void testRefusedAndTheClocksWrap() {
  for (const uint32_t start : {5000u, 0xFFFFFFFFu - 60000u, 0xFFFFFFFFu - 200000u, 0xFFFFFFFFu - 2u * HOUR_MS}) {
    gCase = "refused, from " + std::to_string(start);
    Supply s;
    CHECK(s.take(SAID_LOST, TEN_02, start));
    CHECK(!s.due(start + SETTLE_MS - 1) && s.due(start + SETTLE_MS));
    uint32_t now = start + SETTLE_MS;
    s.refused(now);
    CHECK(s.owed() && !s.due(now) && !s.due(now + RETRY_MS - 1) && s.due(now + RETRY_MS));
    now += RETRY_MS;
    s.refused(now);
    CHECK(!s.due(now + RETRY_MS - 1));
    CHECK(s.take(SAID_BACK, TEN_02 + 480, now + 1000));
    CHECK(!s.due(now + RETRY_MS - 1) && s.due(now + RETRY_MS));  // no new wait for the news
    CHECK(told(s).find("It was out for 8 min") != std::string::npos);
    now += RETRY_MS;
    s.told(now);  // the first
    CHECK(s.take(SAID_LOST, TEN_02 + 900, now + 1000));
    CHECK(s.due(now + 1000 + SETTLE_MS));  // no wait is left of the refusal
    // ... nor 49.7 days later, when the clock shows the time of the refusal once more.
    const uint32_t refusedAt = now - RETRY_MS;
    Supply later = s;
    CHECK(later.take(SAID_BACK, TEN_02 + 50 * 86400u, refusedAt - SETTLE_MS));
    CHECK(later.due(refusedAt));
    s.told(now + 1000 + SETTLE_MS);        // the second
    CHECK(s.take(SAID_BACK, TEN_02 + 1200, now + 10 * MIN_MS));
    CHECK(!s.due(now + TWO_EMAILS_MS - 1) && s.due(now + TWO_EMAILS_MS));
  }
}

// After 49.7 days the server's clock shows the times of two emails once more. loop() has asked at every
// pass, so they are long forgotten, and no email waits for them, that of a loss nor that of its return,
// wherever in the three hours after them it falls. A third one waits, for the first of these two.
static void testTheClockComesRound() {
  const uint64_t round = 0x100000000ull;
  for (const uint32_t start : {5000u, 0xFFFFFFFFu - 6u * MIN_MS, 0xFFFFFFFFu - 2u * HOUR_MS}) {
    for (uint32_t minutes = 0; minutes <= 200; minutes += 10) {
      gCase = "a loss " + std::to_string(minutes) + " min after the clock came round, from " + std::to_string(start);
      Supply s;
      const uint64_t first = start + (uint64_t)SETTLE_MS, second = first + 10 * MIN_MS;
      CHECK(s.take(SAID_LOST, TEN_02, start));
      CHECK(s.due((uint32_t)first));
      s.told((uint32_t)first);
      CHECK(s.take(SAID_BACK, TEN_02 + 600, (uint32_t)(second - SETTLE_MS)));
      CHECK(s.due((uint32_t)second));
      s.told((uint32_t)second);
      const uint64_t loss = first + round + minutes * MIN_MS;
      bool quiet = true;
      for (uint64_t pass = second + MIN_MS; pass < loss; pass += MIN_MS) quiet = quiet && !s.due((uint32_t)pass);
      CHECK(quiet);
      const auto writtenAt = [start](uint64_t ms) { return TEN_02 + (uint32_t)((ms - start) / 1000); };
      CHECK(s.take(SAID_LOST, writtenAt(loss), (uint32_t)loss));
      CHECK(!s.due((uint32_t)loss + SETTLE_MS - 1) && s.due((uint32_t)loss + SETTLE_MS));
      s.told((uint32_t)loss + SETTLE_MS);
      const uint64_t back = loss + 5 * MIN_MS, again = loss + 10 * MIN_MS;
      CHECK(s.take(SAID_BACK, writtenAt(back), (uint32_t)back));
      CHECK(!s.due((uint32_t)back + SETTLE_MS - 1) && s.due((uint32_t)back + SETTLE_MS));
      s.told((uint32_t)back + SETTLE_MS);
      CHECK(s.take(SAID_LOST, writtenAt(again), (uint32_t)again));
      CHECK(!s.due((uint32_t)loss + SETTLE_MS + TWO_EMAILS_MS - 1) && s.due((uint32_t)loss + SETTLE_MS + TWO_EMAILS_MS));
    }
  }
}

// An email of the day before no longer holds back another, and what it told of stays told all the same:
// a loss from before it that comes now is not counted, and the next email counts from it.
static void testEmailOfTheDayBefore() {
  gCase = "an email of the day before";
  Supply s;
  CHECK(s.take(SAID_LOST, TEN_02, 5000));
  s.told(5000 + SETTLE_MS);
  const uint32_t now = 5000 + 24 * HOUR_MS, today = TEN_02 + 86400;
  CHECK(!s.due(now));
  CHECK(!s.take(SAID_LOST, TEN_02 - 600, now) && !s.owed());
  CHECK(s.take(SAID_BACK, today, now));
  for (uint32_t i = 1; i <= 2; ++i) {
    CHECK(s.take(SAID_LOST, today + i * 1200 - 600, now) && s.take(SAID_BACK, today + i * 1200, now));
  }
  CHECK(!s.due(now + SETTLE_MS - 1) && s.due(now + SETTLE_MS));
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 10:42 AM on Dec 23. It was out for 10 min, from 10:32 AM on "
                      "Dec 23. It lost power 2 times since the last email about it.");
}

// Nobody to send an email to: it is owed no more, whatever time goes by and also when its note comes
// again, until there is news. That goes out after two minutes, whatever nobody heard before, and tells of
// all the outages since the last email that did go out.
static void testNobodyToTell() {
  gCase = "nobody to tell";
  Supply s;
  CHECK(s.take(SAID_LOST, TEN_02, 5000));
  CHECK(s.due(5000 + SETTLE_MS));
  s.nobodyToTell();
  CHECK(!s.owed() && s.lost());
  bool quiet = true;
  for (uint32_t m = 0; m < 5 * 60; ++m) quiet = quiet && !s.due(5000 + SETTLE_MS + m * MIN_MS);
  CHECK(quiet);
  uint32_t now = 5000 + 5 * HOUR_MS;
  CHECK(!s.take(SAID_LOST, TEN_02, now) && !s.owed());
  // The return: again nobody. The next loss: somebody is there.
  CHECK(s.take(SAID_BACK, TEN_02 + 5 * 3600, now) && s.owed());
  CHECK(!s.due(now + SETTLE_MS - 1) && s.due(now + SETTLE_MS));
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 3:02 PM on Dec 22. It was out for 5 h 0 min, from 10:02 AM on "
                      "Dec 22.");
  s.nobodyToTell();
  CHECK(!s.owed() && !s.lost());
  const auto loss = [&s](uint32_t minutes, uint32_t at) {
    return s.take(minutes % 20 == 0 ? SAID_LOST : SAID_BACK, TEN_02 + 5 * 3600 + minutes * 60, at + minutes * MIN_MS);
  };
  CHECK(loss(20, now) && !s.due(now + 20 * MIN_MS + SETTLE_MS - 1) && s.due(now + 20 * MIN_MS + SETTLE_MS));
  CHECK_TEXT(told(s), "Ridge (dev:1) lost power at 3:22 PM on Dec 22. Its modem sent this on its backup capacitor. No "
                      "readings or alarms come from this client until its power is back. It lost power 2 times in all.");
  s.told(now + 20 * MIN_MS + SETTLE_MS);
  CHECK(loss(30, now) && !s.due(now + 30 * MIN_MS + SETTLE_MS - 1) && s.due(now + 30 * MIN_MS + SETTLE_MS));
  CHECK_TEXT(told(s), "Ridge (dev:1) has power again since 3:32 PM on Dec 22. It was out for 10 min, from 3:22 PM on "
                      "Dec 22.");
  s.told(now + 30 * MIN_MS + SETTLE_MS);
  // These two count. Nobody is there for the third, which waited, and somebody for the one after it.
  CHECK(loss(40, now) && !s.due(now + 20 * MIN_MS + SETTLE_MS + TWO_EMAILS_MS - 1));
  now += 20 * MIN_MS + SETTLE_MS + TWO_EMAILS_MS;
  CHECK(s.due(now));
  s.nobodyToTell();
  CHECK(!s.owed() && s.lost());
  CHECK(s.take(SAID_BACK, TEN_02 + 9 * 3600, now) && s.take(SAID_LOST, TEN_02 + 9 * 3600 + 60, now));
  CHECK(!s.due(now + SETTLE_MS - 1) && s.due(now + SETTLE_MS));
  CHECK(told(s).find(" lost power at 7:03 PM on Dec 22. ") != std::string::npos);
  CHECK(told(s).find(" It lost power 2 times since the last email about it.") != std::string::npos);

  // An outage that only the start after it tells of is news as well: the power is there, as it was.
  Supply starts = s;
  starts.nobodyToTell();
  CHECK(starts.take(SAID_BACK, TEN_02 + 9 * 3600 + 120, now + MIN_MS) && starts.owed());
  starts.nobodyToTell();
  CHECK(starts.take(SAID_STARTED, TEN_02 + 10 * 3600, now + HOUR_MS) && !starts.lost() && starts.owed());
  CHECK(told(starts).find(" It lost power 3 times since the last email about it.") != std::string::npos);

  // An email told of the loss, and nobody is there for the return. No news: a start that is of it.
  gCase = "nobody to tell of the return";
  Supply t;
  CHECK(t.take(SAID_LOST, TEN_02, 5000));
  t.told(5000 + SETTLE_MS);
  CHECK(t.take(SAID_BACK, TEN_02 + 300, 5000 + 5 * MIN_MS) && t.owed());
  t.nobodyToTell();
  CHECK(!t.take(SAID_STARTED, TEN_02 + 310, 5000 + 6 * MIN_MS) && !t.owed());
  CHECK(t.take(SAID_LOST, TEN_02 + 600, 5000 + 10 * MIN_MS) && t.due(5000 + 10 * MIN_MS + SETTLE_MS));
  CHECK(told(t).find(" lost power at 10:12 AM on Dec 22. ") != std::string::npos);
  CHECK(told(t).find("times") == std::string::npos);

  // After a try that failed: what comes next does not wait for the time of the next one.
  gCase = "nobody to tell after a try that failed";
  Supply u;
  CHECK(u.take(SAID_LOST, TEN_02, 5000));
  u.refused(5000 + SETTLE_MS);
  CHECK(u.due(5000 + SETTLE_MS + RETRY_MS));
  u.nobodyToTell();
  Supply later = u;
  CHECK(later.take(SAID_BACK, TEN_02 + 50 * 86400u, 5000));  // the clock shows the time of the try again
  CHECK(!later.due(5000 + SETTLE_MS - 1) && later.due(5000 + SETTLE_MS));

  // Of more outages than there are notes held, each one counts.
  gCase = "forty outages and nobody to tell";
  Supply v;
  for (uint32_t i = 0; i < 40; ++i) {
    CHECK(v.take(SAID_LOST, TEN_02 + i * 600, 5000 + i * 10 * MIN_MS));
    CHECK(v.due(5000 + i * 10 * MIN_MS + SETTLE_MS));
    v.nobodyToTell();
    CHECK(v.take(SAID_BACK, TEN_02 + i * 600 + 300, 5000 + (i * 10 + 5) * MIN_MS));
    CHECK(v.due(5000 + (i * 10 + 5) * MIN_MS + SETTLE_MS));
    if (i < 39) v.nobodyToTell();
  }
  CHECK(told(v).find(" It lost power 40 times in all.") != std::string::npos);
}

// Random histories in which somebody is ticked at times. An email that goes out tells of all the
// outages since the one before it that did, and waits for two minutes after the first news for it, or
// for as long as it would be the third within three hours. When somebody is ticked to the end, the last
// one tells how it is then.
static void testNobodyAtTimes() {
  gCase = "nobody at times";
  std::mt19937 random(369);
  const auto upTo = [&random](uint32_t most) { return (uint32_t)(random() % (most + 1)); };
  const uint32_t PASS = 10000;
  unsigned long emails = 0, unheard = 0, soon = 0;
  for (int history = 0; history < 3000; ++history) {
    Supply s;
    const uint32_t began = (uint32_t)random();  // the server's clock, which may come round
    const uint32_t changes = 2 + upTo(20);
    uint64_t t = 0, newsAt = 0;
    std::vector<uint64_t> sent;
    uint32_t outages = 0;
    bool lost = false, somebody = upTo(1) == 0, waiting = false, tellsHow = false;
    std::string last;
    const auto passes = [&](uint64_t until) {
      for (; t < until; t += PASS) {
        if (!s.due(began + (uint32_t)t)) continue;
        CHECK(waiting);
        waiting = false;
        if (!somebody) {
          s.nobodyToTell();
          ++unheard;
          continue;
        }
        last = told(s);
        const std::string want = outages > 1 ? " It lost power " + std::to_string(outages) + " times " +
                                                   (sent.empty() ? "in all." : "since the last email about it.")
                                             : "";
        CHECK_TEXT(last.find(" It lost power ") == std::string::npos ? "" : last.substr(last.find(" It lost power ")),
                   want);
        const size_t n = sent.size();
        const uint64_t limit = n < 2 ? 0 : sent[n - 2] + TWO_EMAILS_MS, settled = newsAt + SETTLE_MS;
        const uint64_t from = limit > settled ? limit : settled;
        CHECK(t >= from && t < from + PASS);
        soon += t < settled + PASS ? 1 : 0;
        s.told(began + (uint32_t)t);
        sent.push_back(t);
        outages = 0;
        tellsHow = lost;
        ++emails;
      }
    };
    for (uint32_t i = 0; i < changes; ++i) {
      passes(t + PASS * (1 + upTo(upTo(2) == 0 ? 1000 : 60)));
      if (upTo(3) == 0) somebody = !somebody;
      if (i + 1 == changes) somebody = true;
      lost = !lost;
      outages += lost ? 1 : 0;
      CHECK(s.take(lost ? SAID_LOST : SAID_BACK, TEN_02 + (uint32_t)(t / 1000), began + (uint32_t)t));
      if (!waiting && s.owed()) newsAt = t;
      waiting = waiting || s.owed();
    }
    passes(t + TWO_EMAILS_MS + SETTLE_MS + PASS);
    CHECK(!s.owed() && outages == 0);
    CHECK(!sent.empty() && tellsHow == lost);
    CHECK(last.find(lost ? " lost power at " : " has power again since ") != std::string::npos);
  }
  std::printf("  nobody at times: %lu emails, %lu of them two minutes after the news; %lu with nobody to go to\n", emails,
              soon, unheard);
  CHECK(emails > 8000 && soon > 5000 && unheard > 5000);
}

// The clock's words, and the time that the power was out.
static void testWords() {
  gCase = "the clock's words";
  struct Clock {
    uint32_t at;
    int offset;
    const char *want;
  };
  const Clock clocks[] = {
      {TEN_02, -360, "10:02 AM on Dec 22"},
      {TEN_02, 0, "4:02 PM UTC on Dec 22"},
      {TEN_02, 330, "9:32 PM on Dec 22"},
      {1798178400u, -360, "12:00 AM on Dec 25"},  // midnight
      {1798221600u, -360, "12:00 PM on Dec 25"},  // noon
      {1798178399u, -360, "11:59 PM on Dec 24"},
      {1798783200u, -360, "12:00 AM on Jan 1"},
      {1798783199u, -360, "11:59 PM on Dec 31"},
      {1772344800u, -360, "12:00 AM on Mar 1"},
      {0xFFFFFFFFu, 840, "8:28 PM on Feb 7"},
      {0, -360, "an unknown time"},
      {0, 0, "an unknown time"},
  };
  for (const Clock &c : clocks) {
    char text[40];
    clientpower::clockText(c.at, c.offset, text, sizeof(text));
    CHECK_TEXT(text, c.want);
  }
  gCase = "the time it was out";
  struct Span {
    uint32_t seconds;
    const char *want;
  };
  const Span spans[] = {{0, "less than a minute"},   {59, "less than a minute"},  {60, "1 min"},
                        {3599, "59 min"},            {3600, "1 h 0 min"},         {5 * 3600 + 12 * 60, "5 h 12 min"},
                        {48 * 3600 - 1, "47 h 59 min"}, {48 * 3600, "2 days"},    {30 * 86400, "30 days"},
                        {0xFFFFFFFFu, "49710 days"}};
  for (const Span &c : spans) {
    char text[24];
    clientpower::spanText(c.seconds, text, sizeof(text));
    CHECK_TEXT(text, c.want);
  }
}

// Whatever the order in which the notes of a power that comes and goes reach the server (each a few
// minutes late, and some twice, as Notehub's route tries again), once all of them are in it knows
// whether the power is there; the last email says the same; and no three emails go out within three
// hours. Of a history in which the Notecard tells of every loss and every return. The last email
// also names the time of the last loss, when the note of that has come by then.
static void testAnyOrder() {
  gCase = "any order";
  std::mt19937 random(20261222);
  const auto upTo = [&random](uint32_t most) { return (uint32_t)(random() % (most + 1)); };
  unsigned long emailsInAll = 0, outagesInAll = 0, named = 0;
  for (int history = 0; history < 20000; ++history) {
    struct Arrival {
      uint32_t when;  // seconds after TEN_02
      Said said;
      uint32_t at;
    };
    std::vector<Arrival> arrivals;
    const uint32_t outages = 1 + upTo(5);
    uint32_t t = 0;
    bool lost = false;
    uint32_t lastLoss = 0, lastLossCame = 0;
    const uint32_t events = 2 * outages - upTo(1);  // the last loss may last
    for (uint32_t i = 0; i < events; ++i) {
      t += 1 + (upTo(3) == 0 ? upTo(6 * 3600) : upTo(600));
      lost = i % 2 == 0;
      if (lost) lastLoss = t;
      const int copies = upTo(4) == 0 ? 2 : 1;
      uint32_t came = 0xFFFFFFFFu;
      for (int copy = 0; copy < copies; ++copy) {
        arrivals.push_back({t + upTo(upTo(2) == 0 ? 400 : 20), lost ? SAID_LOST : SAID_BACK, TEN_02 + t});
        came = std::min(came, arrivals.back().when);
      }
      if (lost) lastLossCame = came;
    }
    const uint32_t lastEvent = TEN_02 + t;
    std::stable_sort(arrivals.begin(), arrivals.end(),
                     [](const Arrival &a, const Arrival &b) { return a.when < b.when; });
    Supply s;
    const uint32_t start = upTo(0xFFFFFFFEu);
    std::vector<uint32_t> sent;
    std::string last;
    bool lastLost = false;
    size_t next = 0;
    const uint32_t end = arrivals.back().when + 4 * 3600;
    for (uint32_t second = 0; second <= end; second += 20) {
      const uint32_t now = start + second * 1000u;
      while (next < arrivals.size() && arrivals[next].when <= second) {
        s.take(arrivals[next].said, arrivals[next].at, now);
        ++next;
      }
      if (s.due(now)) {
        last = told(s);
        lastLost = s.lost();
        s.told(now);
        sent.push_back(second);
      }
    }
    CHECK(s.lost() == lost);
    CHECK_NUM(s.newestAt(), lastEvent);
    CHECK(!s.owed() && !sent.empty() && lastLost == lost);
    // The last email names the last outage: when it began, and for how long, where it is over.
    char began[40];
    clientpower::clockText(TEN_02 + lastLoss, -360, began, sizeof(began));
    if (!sent.empty() && lastLossCame <= sent.back()) {
      CHECK(last.find((lost ? "lost power at " : "from ") + std::string(began)) != std::string::npos);
      ++named;
    }
    for (size_t i = 2; i < sent.size(); ++i) CHECK(sent[i] - sent[i - 2] >= 3 * 3600);
    emailsInAll += sent.size();
    outagesInAll += outages;
  }
  std::printf("  any order: %lu emails for %lu outages; the last loss named in %lu of 20000 histories\n", emailsInAll,
              outagesInAll, named);
  CHECK(named > 19000);
}

// No two emails about a loss tell of the same second, nor two about a return: by it the id of an email
// differs from that of every other one, while two texts can be the same, as they give the minute. Random
// notes of a supply that comes and goes within minutes, some of them hours late and some twice.
static void testTheSecondOfAnEmail() {
  gCase = "the second that an email tells of";
  std::mt19937 random(1002);
  const auto upTo = [&random](uint32_t most) { return (uint32_t)(random() % (most + 1)); };
  const Said kinds[] = {SAID_LOST, SAID_BACK, SAID_STARTED};
  struct Arrival {
    uint32_t when;  // seconds after TEN_02
    Said said;
    uint32_t at;
  };
  unsigned long emails = 0, sameText = 0;
  for (int history = 0; history < 20000; ++history) {
    std::vector<Arrival> arrivals;
    uint32_t t = 0;
    for (uint32_t notes = 2 + upTo(8); notes > 0; --notes) {
      t += 1 + upTo(upTo(2) == 0 ? 600 : 30);
      const Said said = kinds[upTo(2)];
      for (uint32_t copies = upTo(4) == 0 ? 2 : 1; copies > 0; --copies) {
        arrivals.push_back({t + upTo(upTo(1) == 0 ? 20 : 12 * 3600), said, TEN_02 + t});
      }
    }
    std::stable_sort(arrivals.begin(), arrivals.end(),
                     [](const Arrival &a, const Arrival &b) { return a.when < b.when; });
    Supply s;
    std::set<std::pair<bool, uint32_t>> seconds;
    std::set<std::string> texts;
    const uint32_t start = upTo(0xFFFFFFFEu);
    size_t next = 0;
    for (uint32_t second = 0; second <= arrivals.back().when + 4 * 3600; second += 20) {
      const uint32_t now = start + second * 1000u;
      for (; next < arrivals.size() && arrivals[next].when <= second; ++next) {
        s.take(arrivals[next].said, arrivals[next].at, now);
      }
      if (s.due(now)) {
        CHECK(seconds.insert({s.lost(), s.changedAt()}).second);
        sameText += texts.insert(told(s)).second ? 0 : 1;
        ++emails;
        s.told(now);
      }
    }
  }
  std::printf("  the second of an email: %lu emails, %lu of them with the text of an earlier one\n", emails, sameText);
  CHECK(sameText > 500);
}

// ---- The sketch's functions ----

static void reset(const char *name) {
  gCase = name;
  gNow = 1000;
  gClock = TEN_02 + 30.0;
  gNotecardUid = "dev:server";
  strlcpy(gServerUid, gNotecardUid.c_str(), sizeof(gServerUid));
  gUidAsked.clear();
  gPaused = false;
  gNotecardAvailable = true;
  gClientMetadataDirty = false;
  gMetadata.clear();
  gMetadataFull = false;
  gConfigs.clear();
  gOffsetMinutes = -360;
  gAheadFrom = UINT32_MAX;
  gLog.clear();
  gTransmissions.clear();
  gKicks = 0;
  gEmails.clear();
  gRecipients = 1;
  gEmailRefused = false;
  gRefuseFor.clear();
  Serial.printed.clear();
  for (ClientPower &held : gClientPower) held = ClientPower();
  gClientPowerCount = 0;
}

static void know(const char *clientUid, const char *site) {
  ClientConfigSnapshot config;
  strlcpy(config.site, site, sizeof(config.site));
  gConfigs[clientUid] = config;
}

// A note as Notehub's route makes it (Route #6 in NOTEHUB_ROUTES_SETUP.md), with the time that Notehub
// gave it, TEN_02 + 5 s where the case gives none.
static void note(const std::string &body, double epoch = TEN_02 + 5.0) {
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok) {
    std::printf("bad note in the test: %s\n", body.c_str());
    std::exit(2);
  }
  handlePowerNote(doc, epoch);
}
static std::string noteOf(const char *clientUid, const char *text, uint32_t at) {
  return std::string("{\"c\":\"") + clientUid + "\",\"t\":" + std::to_string(at) + ",\"x\":\"" + text + "\",\"v\":4.93}";
}
// The id of an email: the server, the client, the second of the loss or the return that it tells of, and
// the 32-bit FNV-1a hash of the text.
static std::string idOf(const char *clientUid, uint32_t at, const std::string &text) {
  uint32_t hash = 2166136261u;
  for (const char c : text) hash = (hash ^ (uint8_t)c) * 16777619u;
  char hex[9];
  snprintf(hex, sizeof(hex), "%08x", (unsigned)hash);
  return std::string(gServerUid) + "-power-" + clientUid + "-" + std::to_string(at) + "-" + hex;
}
// loop() for `ms`, a pass a second.
static void passes(uint32_t ms) {
  for (uint32_t t = 0; t < ms; t += 1000) {
    gNow += 1000;
    gClock += 1.0;
    sendOwedPowerEmails();
  }
}

static void testPowerNoteToEmail() {
  reset("from the note to the email");
  know("dev:1", "Ridge");
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  CHECK_NUM(gClientPowerCount, 1);
  CHECK_NUM(gLog.size(), 1);
  if (gLog.size() == 1) CHECK_TEXT(gLog[0], std::string("warn power: Power lost at Ridge: ") + LOST_TEXT + " (4.9 V)");
  CHECK_TEXT(Serial.printed, std::string("Power lost at Ridge: ") + LOST_TEXT + " (4.9 V)\n");
  CHECK_NUM(gTransmissions.size(), 1);
  if (gTransmissions.size() == 1) CHECK_TEXT(gTransmissions[0], std::string("dev:1|Ridge|power|lost|") + LOST_TEXT);
  passes(SETTLE_MS - 1000);
  CHECK_NUM(gEmails.size(), 0);
  passes(1000);
  CHECK_NUM(gEmails.size(), 1);
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 1);
  CHECK_NUM(gKicks, 1);
  if (gEmails.size() == 1) {
    const Email &email = gEmails[0];
    CHECK_TEXT(email.subject, "TankAlarm Client Power Lost");
    CHECK_TEXT(email.message, "Ridge (dev:1) lost power at 10:02 AM on Dec 22. Its modem sent this on its backup "
                              "capacitor. No readings or alarms come from this client until its power is back.");
    // To the admin's list alone, not that of the alarms, and told apart from every other email.
    CHECK_TEXT(email.list, "adminEmailRecipients");
    CHECK_TEXT(email.id, idOf("dev:1", TEN_02, email.message));
    CHECK(!email.alarmId && email.asksWhetherFailed);
  }
  // The note again, as the route sends it when it tries again.
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  CHECK_NUM(gTransmissions.size(), 1);
  CHECK_TEXT(gLog.back(), std::string("warn power: Power lost at Ridge, no news: ") + LOST_TEXT + " (4.9 V)");
  // The return.
  const uint32_t back = TEN_02 + 3700;
  note(noteOf("dev:1", BACK_TEXT, back), back + 3.0);
  CHECK_TEXT(gLog.back(), std::string("info power: Power back at Ridge: ") + BACK_TEXT + " (4.9 V)");
  CHECK_NUM(gTransmissions.size(), 2);
  CHECK_TEXT(gTransmissions.back(), std::string("dev:1|Ridge|power|back|") + BACK_TEXT);
  passes(SETTLE_MS + HOUR_MS);
  CHECK_NUM(gEmails.size(), 2);
  CHECK_TEXT(gEmails.back().subject, "TankAlarm Client Power Back");
  CHECK_TEXT(gEmails.back().message,
             "Ridge (dev:1) has power again since 11:03 AM on Dec 22. It was out for 1 h 1 min, from 10:02 AM on Dec 22.");
  CHECK_TEXT(gEmails.back().id, idOf("dev:1", back, gEmails.back().message));
  CHECK(gEmails.back().id != gEmails.front().id);
  CHECK_NUM(gLog.size(), 3);
}

// A supply that comes, goes before the capacitor is charged again, and comes once more: the second loss
// leaves no note, and the Notecard's second start gets an email of its own, minutes after the first.
static void testSecondStartInLoop() {
  reset("a second start within minutes");
  know("dev:1", "Ridge");
  gClock = TEN_02 + 15.0;
  note(noteOf("dev:1", STARTED_TEXT, TEN_02), gClock);
  passes(5 * MIN_MS - 1000);
  CHECK_NUM(gEmails.size(), 1);
  note(noteOf("dev:1", STARTED_TEXT, TEN_02 + 300), gClock);
  CHECK_TEXT(gLog.back(), std::string("info power: Power back at Ridge: ") + STARTED_TEXT + " (4.9 V)");
  CHECK_NUM(gTransmissions.size(), 2);
  passes(SETTLE_MS - 1000);
  CHECK_NUM(gEmails.size(), 1);
  passes(1000);
  CHECK_NUM(gEmails.size(), 2);
  CHECK_TEXT(gEmails.back().subject, "TankAlarm Client Power Back");
  CHECK_TEXT(gEmails.back().message, "Ridge (dev:1) has power again since 10:07 AM on Dec 22. When it was lost is not known.");
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 2);
}

// Two outages in one minute. An email gives its times to the minute, so that about the second outage can
// have the text of that about the first. It has an id of its own all the same: the email bridge skips an
// id that it had within the last six hours, for a second try of the same email.
static void testOutagesOfOneMinute() {
  reset("two starts in one minute, the second one's note after the email about the first");
  know("dev:1", "Ridge");
  note(noteOf("dev:1", STARTED_TEXT, TEN_02 + 5));
  passes(SETTLE_MS);
  note(noteOf("dev:1", STARTED_TEXT, TEN_02 + 50));
  passes(SETTLE_MS);
  CHECK_NUM(gEmails.size(), 2);
  if (gEmails.size() == 2) {
    CHECK_TEXT(gEmails[0].message, "Ridge (dev:1) has power again since 10:02 AM on Dec 22. When it was lost is not known.");
    CHECK_TEXT(gEmails[1].message, gEmails[0].message);
    CHECK_TEXT(gEmails[0].id, idOf("dev:1", TEN_02 + 5, gEmails[0].message));
    CHECK_TEXT(gEmails[1].id, idOf("dev:1", TEN_02 + 50, gEmails[1].message));
    CHECK(gEmails[1].id != gEmails[0].id);
  }

  reset("two losses in one minute, each note after the email about the one before");
  know("dev:1", "Ridge");
  note(noteOf("dev:1", LOST_TEXT, TEN_02 + 5));
  passes(SETTLE_MS);
  note(noteOf("dev:1", BACK_TEXT, TEN_02 + 20));
  passes(SETTLE_MS);
  note(noteOf("dev:1", LOST_TEXT, TEN_02 + 50));
  passes(TWO_EMAILS_MS);
  CHECK_NUM(gEmails.size(), 3);
  if (gEmails.size() == 3) {
    CHECK(gEmails[2].when - gEmails[0].when < 6 * HOUR_MS);
    CHECK_TEXT(gEmails[1].subject, "TankAlarm Client Power Back");
    CHECK_TEXT(gEmails[2].subject, "TankAlarm Client Power Lost");
    CHECK_TEXT(gEmails[2].message, gEmails[0].message);
    CHECK(gEmails[2].id != gEmails[0].id && gEmails[2].id != gEmails[1].id);
  }
}

// Only the notes of a client that the server knows, by its settings or its metadata, and that say
// something of the power. The server's own Notecard and a viewer's write such notes too.
static void testNotesLeftAlone() {
  reset("notes left alone");
  know("dev:1", "Ridge");
  findOrCreateClientMetadata("dev:2");
  note(noteOf("dev:server", LOST_TEXT, TEN_02));
  note(noteOf("dev:viewer", STARTED_TEXT, TEN_02));
  note("{\"t\":1797955320,\"x\":\"{usb-disabled}\"}");
  note("{}");
  note("{\"c\":17,\"x\":18}");
  CHECK_NUM(gClientPowerCount, 0);
  CHECK_NUM(gLog.size(), 5);
  CHECK_TEXT(gLog[0], std::string("info power: Power note left alone, not from a client of this server: dev:server ") +
                          LOST_TEXT);
  CHECK(Serial.printed.find("Power note left alone, not from a client of this server: dev:viewer ") != std::string::npos);
  note(noteOf("dev:1", "boot (hard reset [17632])", TEN_02));
  note("{\"c\":\"dev:1\",\"t\":1797955320}");
  CHECK_NUM(gClientPowerCount, 0);
  CHECK_NUM(gLog.size(), 7);
  CHECK_TEXT(gLog[5], "info power: Power note left alone, nothing of the power in it: dev:1 boot (hard reset [17632])");
  CHECK(gTransmissions.empty());
  passes(HOUR_MS);
  CHECK(gEmails.empty());
  // A client known by its metadata alone has no site name: its UID stands for it.
  note(noteOf("dev:2", STARTED_TEXT, TEN_02));
  CHECK_NUM(gClientPowerCount, 1);
  CHECK_TEXT(gLog.back(), std::string("info power: Power back at dev:2: ") + STARTED_TEXT + " (4.9 V)");
  passes(SETTLE_MS);
  CHECK_NUM(gEmails.size(), 1);
  if (gEmails.size() == 1) {
    CHECK_TEXT(gEmails[0].message, "dev:2 has power again since 10:02 AM on Dec 22. When it was lost is not known.");
  }
}

// The time of a note: its own, else the one that Notehub gave it, else the server's; without any,
// the email says so.
static void testTheNotesTime() {
  struct Time {
    const char *title;
    std::string body;
    double epoch, clock;
    const char *want;
  };
  const std::string plain = "{\"c\":\"dev:1\",\"x\":\"{usb-disabled}\"}";
  const Time times[] = {
      {"its own", noteOf("dev:1", LOST_TEXT, TEN_02), TEN_02 + 7200.0, TEN_02 + 7300.0, "10:02 AM on Dec 22"},
      {"Notehub's", plain, TEN_02 + 7200.0, TEN_02 + 7300.0, "12:02 PM on Dec 22"},
      {"Notehub's, for a clock that is not set", noteOf("dev:1", LOST_TEXT, 0), TEN_02 + 7200.0, TEN_02 + 7300.0,
       "12:02 PM on Dec 22"},
      {"the server's", plain, 0.0, TEN_02 + 7300.0, "12:03 PM on Dec 22"},
      {"none", plain, 0.0, 0.0, "an unknown time"},
  };
  for (const Time &t : times) {
    reset(t.title);
    know("dev:1", "Ridge");
    gClock = t.clock;
    note(t.body, t.epoch);
    passes(SETTLE_MS);
    CHECK_NUM(gEmails.size(), 1);
    if (gEmails.size() == 1) {
      CHECK(gEmails[0].message.find("Ridge (dev:1) lost power at " + std::string(t.want) + ". ") == 0);
    }
  }
}

// An email that the Notecard did not take is tried again five minutes later under the same id, so
// that the email bridge skips it when the first did go out; with more to tell by then, under another.
// The pass stops at it, and the next one goes on with the next client. Nobody ticked: no email, no
// further try, and the server's log says why. While the server is paused, or its Notecard does not
// answer, none is tried.
static void testEmailsNotSent() {
  reset("an email refused");
  know("dev:1", "Ridge");
  know("dev:2", "North Pad");
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  note(noteOf("dev:2", LOST_TEXT, TEN_02 + 1));
  gRefuseFor = "Ridge";
  passes(SETTLE_MS);
  CHECK_NUM(gEmails.size(), 1);
  CHECK(Serial.printed.find("Power email for dev:1 not sent, to be tried again\n") != std::string::npos);
  passes(1000);
  CHECK_NUM(gEmails.size(), 2);
  CHECK_TEXT(gEmails.back().id, idOf("dev:2", TEN_02 + 1, gEmails.back().message));
  note(noteOf("dev:1", LOST_TEXT, TEN_02));  // again, as Notehub's route may send it
  passes(RETRY_MS - 2000);
  CHECK_NUM(gEmails.size(), 2);
  passes(1000);
  CHECK_NUM(gEmails.size(), 3);
  CHECK_TEXT(gEmails.back().id, gEmails[0].id);
  CHECK_NUM(gEmails.back().when - gEmails[0].when, RETRY_MS);
  CHECK_NUM(gKicks, 3);
  note(noteOf("dev:1", BACK_TEXT, TEN_02 + 480));
  gRefuseFor.clear();
  passes(RETRY_MS);
  CHECK_NUM(gEmails.size(), 4);
  CHECK_TEXT(gEmails.back().subject, "TankAlarm Client Power Back");
  CHECK_TEXT(gEmails.back().id, idOf("dev:1", TEN_02 + 480, gEmails.back().message));
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 4);
  for (const std::string &line : gLog) CHECK(line.find("not sent") == std::string::npos);

  // A note that is no news comes between the two tries, here of the Notecard's start at the same return.
  reset("a note between two tries of an email");
  know("dev:1", "Ridge");
  note(noteOf("dev:1", BACK_TEXT, TEN_02));
  gEmailRefused = true;
  passes(SETTLE_MS);
  note(noteOf("dev:1", STARTED_TEXT, TEN_02 + 5));
  gEmailRefused = false;
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 2);
  if (gEmails.size() == 2) CHECK_TEXT(gEmails[1].id, gEmails[0].id);

  // Nobody ticked, for a loss and its return. Those cost none of the two emails in three hours: once
  // somebody is, the next loss goes out after two minutes, with how often there was one, and so does its
  // return. The loss after that is the third.
  reset("nobody ticked");
  know("dev:1", "Ridge");
  gRecipients = 0;
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  passes(10 * MIN_MS);
  CHECK_NUM(gEmails.size(), 1);
  const std::string nobody = "warn power: Power email not sent: no contact with an address is ticked as an admin email "
                             "recipient";
  CHECK_TEXT(gLog.back(), nobody);
  note(noteOf("dev:1", BACK_TEXT, TEN_02 + 600), TEN_02 + 605.0);
  passes(10 * MIN_MS);
  CHECK_NUM(gEmails.size(), 2);
  CHECK_TEXT(gLog.back(), nobody);
  gRecipients = 1;
  passes(10 * MIN_MS);
  CHECK_NUM(gEmails.size(), 2);  // nothing new
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t cameAt = gNow, writtenAt = TEN_02 + 1800 + i * 600;
    note(noteOf("dev:1", i == 1 ? BACK_TEXT : LOST_TEXT, writtenAt), writtenAt + 5.0);
    passes(10 * MIN_MS);
    CHECK_NUM(gEmails.size(), i < 2 ? 3 + i : 4);
    if (i < 2) CHECK_NUM(gEmails.back().when - cameAt, SETTLE_MS);
    CHECK(gLog.back() != nobody);
  }
  if (gEmails.size() == 4) {
    CHECK_TEXT(gEmails[2].message, "Ridge (dev:1) lost power at 10:32 AM on Dec 22. Its modem sent this on its backup "
                                   "capacitor. No readings or alarms come from this client until its power is back. It "
                                   "lost power 2 times in all.");
    CHECK_TEXT(gEmails[3].message, "Ridge (dev:1) has power again since 10:42 AM on Dec 22. It was out for 10 min, from "
                                   "10:32 AM on Dec 22.");
  }

  for (int paused = 0; paused <= 1; ++paused) {
    reset(paused ? "the server is paused" : "the server's Notecard does not answer");
    know("dev:1", "Ridge");
    note(noteOf("dev:1", LOST_TEXT, TEN_02));
    (paused ? gPaused : gNotecardAvailable) = paused == 1;
    passes(HOUR_MS);
    CHECK_NUM(gEmails.size(), 0);
    gPaused = false;
    gNotecardAvailable = true;
    passes(1000);
    CHECK_NUM(gEmails.size(), 1);
  }
}

// The id of an email names the server by its Notecard's device UID. While the server has none, as its
// Notecard gave none at the start, the Notecard is asked again, and the email waits for the UID like
// one that was not sent: else the tries before it is known and those after it had two ids, and the
// email bridge would send the email twice.
static void testServerWithoutItsUid() {
  reset("the server does not know its device UID yet");
  know("dev:1", "Ridge");
  gServerUid[0] = '\0';
  gNotecardUid.clear();
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  passes(SETTLE_MS - 1000);
  CHECK(gUidAsked.empty());  // not before an email is due
  passes(1000);
  CHECK_NUM(gUidAsked.size(), 1);
  CHECK(Serial.printed.find("Power email for dev:1 not sent, to be tried again\n") != std::string::npos);
  passes(RETRY_MS - 1000);
  CHECK_NUM(gUidAsked.size(), 1);
  CHECK(gEmails.empty());
  gNotecardUid = "dev:server";
  gEmailRefused = true;  // the Notecard takes the email, and its answer is lost
  passes(1000);
  CHECK_NUM(gEmails.size(), 1);
  gEmailRefused = false;
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 2);
  CHECK_TEXT(gServerUid, "dev:server");
  for (const Email &email : gEmails) CHECK_TEXT(email.id, idOf("dev:1", TEN_02, email.message));
  // Not asked again once it is known. The watchdog was kicked around each of the two questions.
  CHECK(gUidAsked == std::vector<bool>({true, true}));
}

// 49.7 days after two emails about a client the server's clock shows their time again. The next one does
// not wait for them, also when the server was paused all the while, or its Notecard did not answer.
static void testTheClockComesRoundInLoop() {
  for (int held = 0; held <= 2; ++held) {
    reset(held == 0 ? "the clock came round" : held == 1 ? "the clock came round to a paused server"
                                                         : "the clock came round to a server whose Notecard is silent");
    know("dev:1", "Ridge");
    note(noteOf("dev:1", LOST_TEXT, TEN_02));
    passes(SETTLE_MS);
    note(noteOf("dev:1", BACK_TEXT, TEN_02 + 300));
    passes(SETTLE_MS);
    CHECK_NUM(gEmails.size(), 2);
    gPaused = held == 1;
    gNotecardAvailable = held != 2;
    for (uint64_t ms = 0; ms < 0x100000000ull; ms += HOUR_MS) {
      gNow += HOUR_MS;
      gClock += HOUR_MS / 1000;
      sendOwedPowerEmails();
    }
    gPaused = false;
    gNotecardAvailable = true;
    CHECK(gEmails.size() == 2 && gNow - gEmails[0].when < TWO_EMAILS_MS - SETTLE_MS);  // so the clock shows
    note(noteOf("dev:1", LOST_TEXT, (uint32_t)gClock), gClock);
    passes(SETTLE_MS - 1000);
    CHECK_NUM(gEmails.size(), 2);
    passes(1000);
    CHECK_NUM(gEmails.size(), 3);
  }
}

// A client is removed (removeClientData() calls forgetClientPower()): what its Notecard said goes with
// it, and no email goes out about it, be it one that waits for the notes that belong together or one
// that is held back after two others. The other clients' stay, wherever they stand in the table, and a
// note of the removed client that comes late is none of a client that the server knows.
static void testRemovedClient() {
  const char *const uids[] = {"dev:1", "dev:2", "dev:3"};
  const char *const sites[] = {"Ridge", "North Pad", "South Pad"};
  for (int gone = 0; gone < 3; ++gone) {
    reset("a client removed while its email waits");
    for (int i = 0; i < 3; ++i) {
      know(uids[i], sites[i]);
      note(noteOf(uids[i], LOST_TEXT, TEN_02 + 60 * i));
    }
    passes(SETTLE_MS - 1000);
    CHECK(gEmails.empty());
    forgetClientPower("dev:9");  // not in the table, as most clients
    CHECK_NUM(gClientPowerCount, 3);
    for (int twice = 0; twice < 2; ++twice) {
      forgetClientPower(uids[gone]);
      CHECK_NUM(gClientPowerCount, 2);
    }
    gConfigs.erase(uids[gone]);
    note(noteOf(uids[gone], LOST_TEXT, TEN_02 + 60 * gone));
    CHECK_NUM(gClientPowerCount, 2);
    passes(HOUR_MS);
    CHECK_NUM(gEmails.size(), 2);
    for (int i = 0; i < 3; ++i) {
      if (i != gone) note(noteOf(uids[i], BACK_TEXT, TEN_02 + 3600), TEN_02 + 3605.0);
    }
    passes(HOUR_MS);
    CHECK_NUM(gEmails.size(), 4);
    for (int i = 0; i < 3; ++i) {
      std::string subjects, last;
      for (const Email &email : gEmails) {
        if (email.message.find(uids[i]) == std::string::npos) continue;
        subjects += email.subject + ". ";
        last = email.message;
      }
      CHECK_TEXT(subjects, i == gone ? "" : "TankAlarm Client Power Lost. TankAlarm Client Power Back. ");
      const std::string began = "from 10:0" + std::to_string(2 + i) + " AM on Dec 22.";  // its own loss
      CHECK(i == gone || last.find(began) != std::string::npos);
    }
  }

  reset("a client removed while its third email is held back");
  know("dev:1", "Ridge");
  note(noteOf("dev:1", LOST_TEXT, TEN_02));
  passes(SETTLE_MS);
  note(noteOf("dev:1", BACK_TEXT, TEN_02 + 300));
  passes(SETTLE_MS);
  CHECK_NUM(gEmails.size(), 2);
  note(noteOf("dev:1", LOST_TEXT, TEN_02 + 600));
  passes(HOUR_MS);
  CHECK_NUM(gEmails.size(), 2);
  forgetClientPower("dev:1");
  CHECK_NUM(gClientPowerCount, 0);
  passes(TWO_EMAILS_MS);
  CHECK_NUM(gEmails.size(), 2);
  forgetClientPower("dev:1");  // an empty table
  CHECK_NUM(gClientPowerCount, 0);
}

// The table of clients is full: the one whose last note is the oldest gives way, and one that still
// owes an email only when all of them do.
static void testFullTable() {
  reset("a full table");
  const auto uid = [](int i) { return "dev:" + std::to_string(i); };
  for (int i = 0; i < MAX_CLIENT_METADATA; ++i) {
    know(uid(i).c_str(), "Site");
    note(noteOf(uid(i).c_str(), LOST_TEXT, TEN_02 + (i == 3 ? 0 : i == 5 ? 1 : 10 + i)));
  }
  CHECK_NUM(gClientPowerCount, MAX_CLIENT_METADATA);
  // Every one of them owes an email: the oldest note is dev:3's.
  know("dev:new1", "Site");
  note(noteOf("dev:new1", LOST_TEXT, TEN_02 + 100));
  CHECK_NUM(gClientPowerCount, MAX_CLIENT_METADATA);
  CHECK_TEXT(gClientPower[3].clientUid, "dev:new1");
  CHECK(gClientPower[3].supply.lost() && gClientPower[3].supply.owed());
  CHECK_NUM(gClientPower[3].supply.newestAt(), TEN_02 + 100);
  // dev:5's email and dev:7's have gone out. dev:5's note is the older of the two.
  gClientPower[5].supply.told(gNow);
  gClientPower[7].supply.told(gNow);
  gClientPower[0].supply.take(SAID_BACK, TEN_02 + 200, gNow);
  know("dev:new2", "Site");
  note(noteOf("dev:new2", BACK_TEXT, TEN_02 + 101));
  CHECK_TEXT(gClientPower[5].clientUid, "dev:new2");
  CHECK(!gClientPower[5].supply.lost());
  // A client that is in the table keeps its place, and nobody else's is touched.
  note(noteOf("dev:7", BACK_TEXT, TEN_02 + 300));
  CHECK_TEXT(gClientPower[7].clientUid, "dev:7");
  CHECK(!gClientPower[7].supply.lost() && gClientPower[7].supply.owed());
  for (int i = 0; i < MAX_CLIENT_METADATA; ++i) {
    if (i != 3 && i != 5) CHECK_TEXT(gClientPower[i].clientUid, uid(i));
  }
  // The one that takes a place starts anew: a note that is older than the last of the client before it
  // is news, and its email does not wait for that client's.
  gClientPower[7].supply.told(gNow);
  know("dev:new3", "Site");
  note(noteOf("dev:new3", LOST_TEXT, TEN_02 + 50));
  CHECK_TEXT(gClientPower[7].clientUid, "dev:new3");
  CHECK(gClientPower[7].supply.lost() && gClientPower[7].supply.owed());
  CHECK_NUM(gClientPower[7].supply.newestAt(), TEN_02 + 50);
  CHECK(gClientPower[7].supply.due(gNow + SETTLE_MS));
}

// The longest names, times and counts: no text is cut short.
static void testLongestTexts() {
  reset("the longest texts");
  const std::string uid = "dev:" + std::string(43, '9');  // 47 characters, what the sketch keeps of one
  const std::string site(31, 'W');
  strlcpy(gServerUid, ("dev:" + std::string(43, '8')).c_str(), sizeof(gServerUid));
  know(uid.c_str(), site.c_str());
  gOffsetMinutes = 0;  // "UTC" in the times
  // 22:22 UTC on Dec 22, two characters for each figure.
  const uint32_t at = 1797978120u;
  Supply &supply = clientPowerOf(uid.c_str());
  supply.take(SAID_LOST, at, gNow);
  passes(SETTLE_MS);  // a first email, so that the next one speaks of it
  CHECK_NUM(gEmails.size(), 1);
  for (uint32_t i = 1; i <= 70000; ++i) {
    supply.take(SAID_BACK, at + 2 * i - 1, gNow);
    supply.take(SAID_LOST, at + 2 * i, gNow);
  }
  gClock = at + 140000.0;
  passes(SETTLE_MS);
  CHECK_NUM(gEmails.size(), 2);
  const std::string who = site + " (" + uid + ")";
  if (gEmails.size() == 2) {
    CHECK_TEXT(gEmails[1].message,
               who + " lost power at 1:15 PM UTC on Dec 24. Its modem sent this on its backup capacitor. No readings or "
                     "alarms come from this client until its power is back. It lost power 65535 times since the last "
                     "email about it.");
    CHECK_TEXT(gEmails[1].id, idOf(uid.c_str(), at + 140000, gEmails[1].message));
  }
}

// ---- The signal and the link, from a daily report ----

static void signalOf(const char *clientUid, const std::string &json, uint32_t at = TEN_02) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) std::exit(2);
  noteClientSignal(clientUid, doc["sig"], at);
}

static void testSignal() {
  reset("a weak signal");
  know("dev:1", "Ridge");
  signalOf("dev:1", "{\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"emtc\"}}");
  ClientMetadata *meta = findClientMetadata("dev:1");
  CHECK(meta != nullptr);
  if (meta == nullptr) return;
  CHECK_NUM(meta->signalBars, 1);
  CHECK_NUM(meta->signalRssi, -89);
  CHECK_NUM(meta->signalRsrp, -112);
  CHECK_NUM(meta->signalRsrq, -14);
  CHECK_TEXT(meta->signalRat, "emtc");
  CHECK(meta->signalEpoch == TEN_02);
  CHECK(gClientMetadataDirty);
  CHECK_NUM(gLog.size(), 1);
  CHECK_TEXT(gLog.back(), "warn signal: Weak cellular signal at Ridge: 1/4 bars, RSRP -112 dBm");
  CHECK_TEXT(Serial.printed, "Weak cellular signal at Ridge: 1/4 bars, RSRP -112 dBm\n");

  gCase = "the next one has fewer figures";
  signalOf("dev:1", "{\"sig\":{\"bars\":1,\"rat\":\"a longer name\"}}", TEN_02 + 86400);
  CHECK(meta->signalRssi == 0 && meta->signalRsrp == 0 && meta->signalRsrq == 0);
  CHECK_TEXT(meta->signalRat, "a longe");
  CHECK(meta->signalEpoch == TEN_02 + 86400.0);
  CHECK_TEXT(gLog.back(), "warn signal: Weak cellular signal at Ridge: 1/4 bars, RSRP 0 dBm");

  // What an older server stored of a client without reception, and of one with a good signal.
  for (const int stored : {0, 3}) {
    gCase = "stored by an older server: " + std::to_string(stored);
    meta->signalBars = (int8_t)stored;
    gClientMetadataDirty = false;
    signalOf("dev:1", "{}", TEN_02 + 2 * 86400);
    CHECK_NUM(meta->signalBars, -1);
    CHECK(gClientMetadataDirty);
  }

  // A report without one ends it, and so does what an older client sends: a signal that is not weak,
  // or none (0 bars). After that there is nothing to end, but each report's time is saved.
  const char *const notWeak[] = {"{}", "{\"sig\":null}", "{\"sig\":{}}", "{\"sig\":{\"bars\":0,\"rsrp\":-140}}",
                                 "{\"sig\":{\"bars\":2,\"rsrp\":-95}}", "{\"sig\":{\"bars\":4,\"rsrp\":-70}}",
                                 "{\"sig\":{\"bars\":-1}}", "{\"sig\":{\"bars\":\"1\"}}", "{\"sig\":7}"};
  uint32_t day = 3;
  for (const char *json : notWeak) {
    gCase = std::string("not weak: ") + json;
    signalOf("dev:1", "{\"sig\":{\"bars\":1,\"rssi\":-89,\"rsrp\":-112,\"rsrq\":-14,\"rat\":\"emtc\"}}",
             TEN_02 + 86400 * day++);
    CHECK_NUM(meta->signalBars, 1);
    gClientMetadataDirty = false;
    gLog.clear();
    for (int twice = 0; twice < 2; ++twice) {
      signalOf("dev:1", json, TEN_02 + 86400 * day);
      CHECK_NUM(meta->signalBars, -1);
      CHECK(meta->signalRssi == 0 && meta->signalRsrp == 0 && meta->signalRsrq == 0 && meta->signalRat[0] == '\0');
      CHECK(meta->signalEpoch == TEN_02 + 86400.0 * day);
      CHECK(gClientMetadataDirty && gLog.empty());
      gClientMetadataDirty = false;
      ++day;
    }
  }

  // A client that has no name yet, and one that no metadata can be kept of.
  reset("a client without a site name");
  signalOf("dev:3", "{\"sig\":{\"bars\":1,\"rsrp\":-112}}");
  CHECK_TEXT(gLog.empty() ? "" : gLog.back(), "warn signal: Weak cellular signal at dev:3: 1/4 bars, RSRP -112 dBm");
  reset("no metadata to be kept");
  gMetadataFull = true;
  signalOf("dev:3", "{\"sig\":{\"bars\":1,\"rsrp\":-112}}");
  CHECK(!gClientMetadataDirty && gLog.empty());
}

// After a time without contact the reports of several days reach the server at once, and in any
// order: the newest one counts. An older one neither ends a weak signal that the newest tells of,
// nor brings back one that it ended, and is not logged.
static void testSignalOfLateReports() {
  int order[] = {0, 1, 2};
  do {
    for (int weakDays = 0; weakDays < 8; ++weakDays) {
      const auto isWeak = [weakDays](int day) { return ((weakDays >> day) & 1) != 0; };
      reset("late reports");
      know("dev:1", "Ridge");
      int newest = -1;
      for (const int day : order) {
        const bool counts = day > newest;
        if (counts) newest = day;
        gLog.clear();
        gClientMetadataDirty = false;
        signalOf("dev:1", isWeak(day) ? "{\"sig\":{\"bars\":1,\"rsrp\":" + std::to_string(-110 - day) + "}}" : "{}",
                 TEN_02 + 86400u * (uint32_t)day);
        const ClientMetadata *meta = findClientMetadata("dev:1");
        CHECK(meta != nullptr);
        if (meta == nullptr) return;
        CHECK_NUM(meta->signalBars, isWeak(newest) ? 1 : -1);
        CHECK_NUM(meta->signalRsrp, isWeak(newest) ? -110 - newest : 0);
        CHECK(meta->signalEpoch == TEN_02 + 86400.0 * newest);
        CHECK_NUM(gLog.size(), counts && isWeak(day) ? 1 : 0);
        CHECK(gClientMetadataDirty == counts);
      }
    }
  } while (std::next_permutation(std::begin(order), std::end(order)));
}

static void gapOf(const char *clientUid, const std::string &json) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) std::exit(2);
  logClientLinkGap(clientUid, doc["link"]);
}

static void testLinkGap() {
  reset("a time without contact");
  know("dev:1", "Ridge");
  for (const char *json : {"{}", "{\"link\":null}", "{\"link\":{}}", "{\"link\":{\"gap\":0,\"rst\":2}}", "{\"link\":5}"}) {
    gapOf("dev:1", json);
  }
  CHECK(gLog.empty() && gTransmissions.empty() && Serial.printed.empty());

  gapOf("dev:1", "{\"link\":{\"gap\":840}}");
  CHECK_TEXT(gTransmissions.back(), "dev:1|Ridge|out_of_contact|over|14 h or more");
  CHECK_TEXT(gLog.back(), "warn link: Ridge was out of contact with Notehub for 14 h or more");
  CHECK_TEXT(Serial.printed, "Ridge was out of contact with Notehub for 14 h or more\n");
  gapOf("dev:2", "{\"link\":{\"gap\":1859,\"rst\":1,\"why\":\"{network}{no-coverage}\"}}");
  CHECK_TEXT(gTransmissions.back(), "dev:2||out_of_contact|over|30 h or more, 1 restart {network}{no-coverage}");
  CHECK_TEXT(gLog.back(),
             "warn link: dev:2 was out of contact with Notehub for 30 h or more, 1 restart {network}{no-coverage}");
  gapOf("dev:1", "{\"link\":{\"gap\":6000,\"rst\":4,\"why\":\"{network}\"}}");
  CHECK_TEXT(gLog.back(), "warn link: Ridge was out of contact with Notehub for 100 h or more, 4 restarts {network}");

  // The longest that the client sends, whole.
  const std::string uid = "dev:" + std::string(43, '9');
  const std::string why(95, '}');
  gapOf(uid.c_str(), "{\"link\":{\"gap\":4294967295,\"rst\":255,\"why\":\"" + why + "\"}}");
  CHECK_TEXT(gLog.back(), "warn link: " + uid + " was out of contact with Notehub for 71582788 h or more, 255 restarts " +
                              why);
}

int main() {
  testWhatANoteSays();
  testWaits();
  testLossAndReturn();
  testOutageOverTheClocksChange();
  testBothNotesTogether();
  testReturnWithoutALoss();
  testStartsCloseTogether();
  testLateNotes();
  testMoreNotesThanAreHeld();
  testOrderOfArrival();
  testEveryOutageCounts();
  testSameSecond();
  testComingAndGoing();
  testRefusedAndTheClocksWrap();
  testTheClockComesRound();
  testEmailOfTheDayBefore();
  testNobodyToTell();
  testNobodyAtTimes();
  testWords();
  testAnyOrder();
  testTheSecondOfAnEmail();
  testPowerNoteToEmail();
  testSecondStartInLoop();
  testOutagesOfOneMinute();
  testNotesLeftAlone();
  testTheNotesTime();
  testEmailsNotSent();
  testServerWithoutItsUid();
  testTheClockComesRoundInLoop();
  testRemovedClient();
  testFullTable();
  testLongestTexts();
  testSignal();
  testSignalOfLateReports();
  testLinkGap();
  std::printf("client_power: %lu checks, %lu failed\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
