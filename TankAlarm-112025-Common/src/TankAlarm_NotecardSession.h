// TankAlarm_NotecardSession.h - how long a session of the Notecard with Notehub lasts on a device
// that keeps one open (the server and the viewer), so that a Notecard that uses WiFi goes back to
// WiFi after an outage.
//
// Includes <Notecard.h> and the C library's headers, no Arduino or mbed ones:
// tests/host/notecard_session compiles this exact file with a PC compiler, on a stand-in for the
// Notecard library. In Common because the server and the viewer both use it; the client, whose
// Notecard checks in at intervals, does not include it.
//
// A Notecard Cell+WiFi uses WiFi first and falls back to cellular after one failed WiFi attempt.
// It tries WiFi again once an hour has passed since that failure, but only the next time it
// connects: in continuous mode it "doesn't drop a working cellular connection when the retry
// window passes", and a session there has no time limit of its own. So after a WiFi outage of a
// few minutes the Notecard stayed on cellular for as long as that cellular session lasted (seen
// on a server on 2026-12-30: still on cellular six hours after an outage of three minutes).
// Blues' answer is a session length: hub.set "duration", in minutes. When it has passed, the
// Notecard ends the session and starts a new one, and that one tries WiFi first.
// (https://dev.blues.io/support/connection-retry-and-fallback-behaviors/, read 2026-12-30.)
//
// The length is given only to a Notecard that uses WiFi. Each new session over cellular costs
// data, about 4 KB (Blues: a cellular Notecard in continuous mode connects over TLS, and "each
// TLS connection adds about 4KB of overhead"), and a Notecard without WiFi has nothing to go back
// to: it is left as it is. Two signs say that a Notecard uses WiFi, and either is enough:
//   - card.wifi names an "ssid": a network was set up by name (on the Notecard's own setup page,
//     or by card.wifi with "ssid" and "password");
//   - card.status says that the Notecard is on WiFi now: "connected" to Notehub, its WiFi radio
//     on ("wifi") and its modem off (no "cell"). Networks given as a list (card.wifi "text", or
//     Notehub's _wifi variable) are "stored separately from the ssid and password arguments", and
//     Blues does not say that card.wifi names one of them. A Notecard with such a list is seen
//     as soon as it is on WiFi at one of the questions, which come every five minutes until
//     then, and keeps its length from then on. While it is on cellular it is not seen: that
//     Notecard has to be on WiFi once, after a start of its own if need be.
//     The radio alone is no sign. It is also on while the Notecard offers its setup access point
//     (card.wifi "start") and while it looks for the networks around it (card.triangulate), and
//     both can be while a Notecard without any network of its own is connected over cellular.
//     So a Notecard that names its modem as on is taken to be on cellular. An answer on Blues'
//     forum calls card.status, with these two members, the best way to tell which of the two a
//     Notecard Cell+WiFi is on, and says that they are set only while a connection is active
//     (https://discuss.blues.com/t/managing-state-of-cell-vs-wifi-connection-with-notecard-cell-wifi/2405,
//     read 2026-12-30); Blues names no setting that keeps both on. No Notecard has shown it here.
//     One that uses WiFi and is not seen by either sign is left as it was before this file, and
//     can be given its length by hand ({"req":"hub.set","duration":240}): nothing here takes it
//     off.
// Nothing here takes a session length off a Notecard again (hub.set "duration" -1 does): an
// answer read wrong would then end the way back for good. So a Notecard whose WiFi was taken away
// keeps its length until someone takes it off. One that still names its network is given the
// length again at the next start: the network has to be cleared from it too (card.wifi with
// "ssid" and "password" "-"), or the build has to switch the length off (below).

#ifndef TANKALARM_NOTECARD_SESSION_H
#define TANKALARM_NOTECARD_SESSION_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <Notecard.h>

// The length of a session, in minutes, on a Notecard that uses WiFi. After a WiFi outage the
// Notecard is back on WiFi when the cellular session that the outage began has lasted this long
// (Blues' hour since the failed attempt has passed by then; a build that names less than 60 is
// back no sooner than with the first session that begins after that hour). While WiFi stays away
// each session ends after this long too, and the next one, over cellular again, costs its 4 KB:
// six a day at 240 minutes. On WiFi a new session costs no cellular data. The Notecard takes no
// less than 15.
// A build can name another length in its ServerConfig.h or ViewerConfig.h, which each sketch
// includes before this file. 0 switches all of this off: the Notecard is then asked nothing and
// given nothing, and a length that it has stays until someone takes it off.
#ifndef TANKALARM_WIFI_SESSION_MINUTES
#define TANKALARM_WIFI_SESSION_MINUTES 240
#endif

namespace ncsession {

static const uint32_t MINUTES = TANKALARM_WIFI_SESSION_MINUTES;
static const bool SWITCHED_OFF = TANKALARM_WIFI_SESSION_MINUTES == 0;
static_assert(TANKALARM_WIFI_SESSION_MINUTES == 0 || TANKALARM_WIFI_SESSION_MINUTES >= 15,
              "the Notecard takes no session length under 15 minutes (0 switches the length off)");

// The Notecard is asked at a start and then this often, until it uses WiFi and its sessions have
// their length: a Notecard that did not answer is asked again, one that is given its WiFi network
// while the device runs is seen, and so is one with a list of networks that was still connecting
// at the start (an outage before it is seen would leave it on cellular without a length). The
// questions use no radio and no data, and are two requests where there is no WiFi.
static const uint32_t ASK_EVERY_MINUTES = 5;
static const uint32_t ASK_EVERY_MS = ASK_EVERY_MINUTES * 60UL * 1000UL;

enum Outcome : uint8_t {
  NOT_ASKED = 0,    // not asked yet since the start
  NO_ANSWER = 1,    // a request was not answered, or there was no memory for it or for its answer
  NO_WIFI = 2,      // no WiFi network set up by name, and not on WiFi now: sessions left as they are
  REFUSED = 3,      // it uses WiFi, and answered the session length with an error
  SET = 4,          // it uses WiFi, and took the session length
  ALREADY_SET = 5,  // it uses WiFi, and its sessions had that length already
};

// Whether an answer of the Notecard library is its word for a Notecard that did not answer. The
// library (note-c) gives an answer of its own then, with "{io}" in its "err": a null pointer is no
// memory for the request or its answer, not silence.
inline bool silence(const char *err) { return err != nullptr && strstr(err, "{io}") != nullptr; }

class Session {
 public:
  Session() : outcome_(NOT_ASKED), asked_(false), askedAt_(0) {}

  // The Notecard's settings are given anew (a start, another Product UID): asked at the next pass.
  void startOver() {
    outcome_ = NOT_ASKED;
    asked_ = false;
  }

  Outcome outcome() const { return outcome_; }

  // The sessions have their length: nothing more is asked until the settings are given anew.
  bool done() const { return outcome_ == SET || outcome_ == ALREADY_SET; }

  // Whether to ask at `now` (millis(), which may have wrapped since the last time). Never in a
  // build that switches the length off.
  bool due(uint32_t now) const {
    return !SWITCHED_OFF && !done() && (!asked_ || (uint32_t)(now - askedAt_) >= ASK_EVERY_MS);
  }

  // Asks the Notecard whether it uses WiFi, and where it does, gives its sessions their length
  // unless they have it. Up to four requests: card.wifi, card.status, hub.get, hub.set. `kick`
  // (the watchdog's kick, or nullptr) is called before each request and after the last: the
  // library waits up to 30 seconds for an answer to begin, which is the watchdog's whole time.
  // A build that switches the length off asks nothing here either.
  Outcome ask(Notecard &card, uint32_t now, void (*kick)()) {
    if (SWITCHED_OFF) {
      return outcome_;
    }
    asked_ = true;
    askedAt_ = now;
    outcome_ = asking(card, kick);
    kicked(kick);
    return outcome_;
  }

 private:
  enum Sign : uint8_t { UNANSWERED, ABSENT, THERE };

  static void kicked(void (*kick)()) {
    if (kick != nullptr) {
      kick();
    }
  }

  // Is a WiFi network set up by name? card.wifi without arguments reads the setting back and
  // changes nothing. A Notecard without WiFi answers with an error ("{wifi-unavailable}"), one
  // with WiFi and no network set up by name names no "ssid".
  static Sign networkNamed(Notecard &card) {
    J *req = card.newRequest("card.wifi");
    if (req == nullptr) {
      return UNANSWERED;
    }
    J *rsp = card.requestAndResponse(req);
    if (rsp == nullptr) {
      return UNANSWERED;
    }
    const bool silent = silence(JGetString(rsp, "err"));
    const bool named = JGetString(rsp, "ssid")[0] != '\0';
    card.deleteResponse(rsp);
    return silent ? UNANSWERED : (named ? THERE : ABSENT);
  }

  // Is the Notecard on WiFi now? card.status says so in three members together: "connected" (to
  // Notehub), "wifi" (the WiFi radio is on) and no "cell" (the modem is off). A member that is
  // left out reads as false.
  static Sign onWifi(Notecard &card) {
    J *req = card.newRequest("card.status");
    if (req == nullptr) {
      return UNANSWERED;
    }
    J *rsp = card.requestAndResponse(req);
    if (rsp == nullptr) {
      return UNANSWERED;
    }
    const bool silent = silence(JGetString(rsp, "err"));
    const bool on = JGetBool(rsp, "connected") && JGetBool(rsp, "wifi") && !JGetBool(rsp, "cell");
    card.deleteResponse(rsp);
    return silent ? UNANSWERED : (on ? THERE : ABSENT);
  }

  static Outcome asking(Notecard &card, void (*kick)()) {
    // 1. Does the Notecard use WiFi? A network set up by name says so; without one, a Notecard
    //    that is on WiFi now.
    kicked(kick);
    Sign wifi = networkNamed(card);
    if (wifi == ABSENT) {
      kicked(kick);
      wifi = onWifi(card);
    }
    if (wifi == UNANSWERED) {
      return NO_ANSWER;
    }
    if (wifi == ABSENT) {
      return NO_WIFI;
    }

    // 2. What length do its sessions have? Asked first, so that a Notecard that has the length is
    //    not given it again at every start. An answer that names none, or an error, is none.
    kicked(kick);
    J *req = card.newRequest("hub.get");
    if (req == nullptr) {
      return NO_ANSWER;
    }
    J *rsp = card.requestAndResponse(req);
    if (rsp == nullptr) {
      return NO_ANSWER;
    }
    const bool getSilent = silence(JGetString(rsp, "err"));
    const bool has = JGetInt(rsp, "duration") == (JINTEGER)MINUTES;
    card.deleteResponse(rsp);
    if (getSilent) {
      return NO_ANSWER;
    }
    if (has) {
      return ALREADY_SET;
    }

    // 3. The length, alone in its request: the Notecard keeps its other hub settings as they are.
    kicked(kick);
    req = card.newRequest("hub.set");
    if (req == nullptr) {
      return NO_ANSWER;
    }
    if (JAddIntToObject(req, "duration", (JINTEGER)MINUTES) == nullptr) {
      // No memory for the length. Sent without it, the request would change nothing, and its
      // answer would read as "taken".
      JDelete(req);
      return NO_ANSWER;
    }
    rsp = card.requestAndResponse(req);
    if (rsp == nullptr) {
      return NO_ANSWER;
    }
    const char *err = JGetString(rsp, "err");
    const Outcome outcome = silence(err) ? NO_ANSWER : (err[0] != '\0' ? REFUSED : SET);
    card.deleteResponse(rsp);
    return outcome;
  }

  Outcome outcome_;
  bool asked_;
  uint32_t askedAt_;
};

// What an outcome means, for the serial log: one line, without a line end. Nothing for NOT_ASKED.
// tests/host/notecard_session holds each line to the 159 characters that the server's log keeps.
inline void words(Outcome outcome, char *out, size_t size) {
  if (out == nullptr || size == 0) {
    return;
  }
  out[0] = '\0';
  switch (outcome) {
    case NO_ANSWER:
      snprintf(out, size, "Notecard gave no answer about its WiFi: asked again in %lu minutes",
               (unsigned long)ASK_EVERY_MINUTES);
      break;
    case NO_WIFI:
      snprintf(out, size, "Notecard has no WiFi network set up by name and is not on WiFi now: "
                          "its sessions are left as they are (asked again every %lu minutes)",
               (unsigned long)ASK_EVERY_MINUTES);
      break;
    case REFUSED:
      snprintf(out, size, "Notecard uses WiFi but refused a session length of %lu minutes: "
                          "asked again in %lu minutes",
               (unsigned long)MINUTES, (unsigned long)ASK_EVERY_MINUTES);
      break;
    case SET:
      snprintf(out, size, "Notecard uses WiFi: its sessions now end after %lu minutes, "
                          "so it goes back to WiFi after an outage",
               (unsigned long)MINUTES);
      break;
    case ALREADY_SET:
      snprintf(out, size, "Notecard uses WiFi: its sessions end after %lu minutes, "
                          "so it goes back to WiFi after an outage",
               (unsigned long)MINUTES);
      break;
    case NOT_ASKED:
      break;
  }
}

}  // namespace ncsession

#endif  // TANKALARM_NOTECARD_SESSION_H
