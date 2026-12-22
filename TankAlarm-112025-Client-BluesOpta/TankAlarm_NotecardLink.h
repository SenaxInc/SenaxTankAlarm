// TankAlarm_NotecardLink.h - whether the client's Notecard still gets through to Notehub, and what
// to ask of it when it does not.
//
// Includes only <stddef.h>, <stdint.h> and <string.h>: no Arduino, mbed or Notecard dependencies,
// so tests/host/notecard_link compiles this exact file with a PC compiler. It lives in the client
// sketch folder, not Common, because only the client uses it.
//
// A note that the Notecard has taken is a note in its queue, no more. Whether the Notecard has had
// a session with Notehub since is told by two of its answers, which cost no radio time:
//   - card.usage.get "bytes_received": what it has received from Notehub in all, counted at the end
//     of each session. When it is higher than at the last look, there was a session in between.
//   - hub.status "connected": a session is open. On grid power the Notecard keeps one open, and the
//     count stands still for as long. A connection that failed is an error there ("err").
// hub.sync.status is not asked for it: its "completed" counts the time since a sync that failed as
// well, and neither its "alert" nor its status text tells a failed one every time (samples of all
// three are on Blues' forum). It is asked for the reason, once no session was seen for too long.

#ifndef TANKALARM_NOTECARD_LINK_H
#define TANKALARM_NOTECARD_LINK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace notecardlink {

// Without a session for this long the Notecard is late: twice its longest wait between two
// check-ins of its own and an hour more, so that one check-in may fail, and three hours at least.
static const uint32_t LATE_MINUTES = 3UL * 60UL;
static const uint32_t LATE_SLACK_MINUTES = 60UL;

// While it is late it is asked for a sync this often (or at its own check-ins' interval, when that
// is longer). The request also takes it out of a penalty box: after failed tries the Notecard
// waits longer and longer, up to three days, also when the network is back long since. Blues asks
// not to do that too often, for the network's sake: this is far less than a check-in every hour.
static const uint32_t SYNC_EVERY_MINUTES = 6UL * 60UL;

// Without a session for this long (or for twice as long as makes it late, when that is longer) the
// Notecard is restarted, and its modem with it, and again after as long each time. Its notes stay:
// they are in its flash.
static const uint32_t RESTART_MINUTES = 24UL * 60UL;

enum Step : uint8_t {
  STEP_NONE = 0,
  STEP_SYNC = 1,     // ask for a sync, out of a penalty box too (hub.sync "allow")
  STEP_RESTART = 2,  // restart the Notecard (card.restart)
};

// The codes in a status text of the Notecard, "{network}{extended-network-failure}" of "modem:
// can't connect (111 min remaining) {network}{extended-network-failure}": they stay the same
// across its firmware, the words around them do not. Each once, in their order, and only whole
// ones: those that `size` has no room for are left out.
inline void statusCodes(const char *status, char *out, size_t size) {
  if (out == nullptr || size == 0) {
    return;
  }
  out[0] = '\0';
  size_t used = 0;
  const char *at = status;
  while (at != nullptr && (at = strchr(at, '{')) != nullptr) {
    const char *end = strchr(at, '}');
    if (end == nullptr) {
      return;
    }
    const size_t length = (size_t)(end - at) + 1;
    if (used + length < size) {
      memcpy(out + used, at, length);
      out[used + length] = '\0';
      const char *first = strstr(out, out + used);
      if (first == out + used) {
        used += length;
      } else {
        out[used] = '\0';  // it is there already
      }
    }
    at = end + 1;
  }
}

class Watch {
 public:
  // The silence counts from millis() 0, the client's start, until the first session is seen.
  Watch()
      : silentMs_(0), lastLook_(0), longestCheckIn_(0), received_(0), asked_(false), askedAt_(0),
        restarts_(0), restartAt_(0), why_(), gapMinutes_(0), gapRestarts_(0), gapWhy_() {}

  // One look at `now` (millis()): `connected` as hub.status gives it, false when it does not say, and
  // `received`, the count of card.usage.get, 0 when it gave none. Without both there is nothing to
  // look at: leave the look out then. `checkInMinutes` is the Notecard's longest wait between
  // two check-ins of its own at present (0: it keeps a session open). Returns what to ask of the
  // Notecard. There may be any time up to 49 days between two looks: the next one makes up for one
  // that could not be made.
  Step look(uint32_t now, bool connected, uint32_t received, uint32_t checkInMinutes) {
    const uint32_t sinceLastLook = now - lastLook_;
    lastLook_ = now;
    // The first count is only what the later ones are held against, and so is one that is lower than
    // the last: another Notecard, or one that was set back to new.
    const bool session = connected || (received_ > 0 && received > received_);
    if (received > 0) {
      received_ = received;
    }
    if (session) {
      endSilence();
      longestCheckIn_ = checkInMinutes;
      return STEP_NONE;
    }
    silentMs_ += sinceLastLook;
    // The longest wait since the last session holds: after LOW_POWER the Notecard is given its
    // hourly check-ins back, and has then not missed the hours before.
    if (checkInMinutes > longestCheckIn_) {
      longestCheckIn_ = checkInMinutes;
    }
    return nextStep();
  }

  // How long there was no session, as of the last look (at least: the last one ended some time
  // before the first look without one).
  uint32_t silentMinutes() const { return (uint32_t)(silentMs_ / 60000ULL); }

  // After how long without a session the Notecard is late.
  uint32_t lateMinutes() const {
    const uint32_t byCheckIns = 2UL * longestCheckIn_ + LATE_SLACK_MINUTES;
    return byCheckIns > LATE_MINUTES ? byCheckIns : LATE_MINUTES;
  }
  bool late() const { return silentMinutes() >= lateMinutes(); }

  // Whether it was late at one of the looks of this silence (the first such look asks something of it).
  // Only a session ends that: a Notecard that is given longer check-ins meanwhile is late no more by
  // those, and has not got through all the same.
  bool wasLate() const { return asked_ || restarts_ > 0; }

  // Why there is no session, as the Notecard's own answers have it when it is asked (hub.status,
  // hub.sync.status): the codes in them, the newest that there were in this silence. Words without a
  // code say no more than those before.
  void heardWhy(const char *status) {
    char codes[sizeof(why_)] = "";
    statusCodes(status, codes, sizeof(codes));
    if (codes[0] != '\0') {
      memcpy(why_, codes, sizeof(why_));
    }
  }
  const char *why() const { return why_; }

  // The longest silence that was late and has ended, with the restarts that it took and the last
  // that was heard of why, for the next daily report; 0 minutes when there was none since the last.
  // While the Notecard is late nothing is told of that: a report made then would reach the server
  // after the silence only, and the one after it tells all.
  uint32_t gapMinutes() const { return gapMinutes_; }
  uint8_t gapRestarts() const { return gapRestarts_; }
  const char *gapWhy() const { return gapWhy_; }
  void gapTold() {
    gapMinutes_ = 0;
    gapRestarts_ = 0;
    gapWhy_[0] = '\0';
  }

 private:
  void endSilence() {
    if (wasLate() && silentMinutes() > gapMinutes_) {
      gapMinutes_ = silentMinutes();
      gapRestarts_ = restarts_;
      memcpy(gapWhy_, why_, sizeof(gapWhy_));
    }
    silentMs_ = 0;
    asked_ = false;
    restarts_ = 0;
    why_[0] = '\0';
  }

  Step nextStep() {
    if (!late()) {
      return STEP_NONE;
    }
    const uint32_t silent = silentMinutes();
    const uint32_t restartAfter = 2UL * lateMinutes() > RESTART_MINUTES ? 2UL * lateMinutes() : RESTART_MINUTES;
    if (silent - (restarts_ > 0 ? restartAt_ : 0) >= restartAfter) {
      restartAt_ = silent;
      if (restarts_ < 255) {
        ++restarts_;
      }
      asked_ = false;  // the next look asks for a sync: a restart alone may leave it in its penalty box
      return STEP_RESTART;
    }
    const uint32_t askEvery = longestCheckIn_ > SYNC_EVERY_MINUTES ? longestCheckIn_ : SYNC_EVERY_MINUTES;
    if (!asked_ || silent - askedAt_ >= askEvery) {
      asked_ = true;
      askedAt_ = silent;
      return STEP_SYNC;
    }
    return STEP_NONE;
  }

  uint64_t silentMs_;
  uint32_t lastLook_;        // millis()
  uint32_t longestCheckIn_;  // minutes, since the last session
  uint32_t received_;        // the Notecard's count at the last look that had one (0: none yet)
  bool asked_;               // a sync was asked for in this silence, at askedAt_
  uint32_t askedAt_;         // minutes of silence
  uint8_t restarts_;         // in this silence, the last at restartAt_
  uint32_t restartAt_;       // minutes of silence
  char why_[96];             // of this silence
  uint32_t gapMinutes_;      // the longest silence that is over and not told of yet, and its own
  uint8_t gapRestarts_;      // restarts and reason
  char gapWhy_[96];
};

}  // namespace notecardlink

#endif  // TANKALARM_NOTECARD_LINK_H
