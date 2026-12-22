// TankAlarm_ClientPower.h - what a client's Notecard says of its power, and when that is worth an
// email to the admin.
//
// Includes only the C library's headers: no Arduino or Notecard dependencies, so
// tests/host/client_power compiles this exact file with a PC compiler. It lives in the server sketch
// folder, not Common, because only the server uses it.
//
// When the 12 V supply of a client goes, the Notecard goes on for a while on the capacitor of its
// expansion and writes a note of its own to _health.qo ("{usb-disabled}" in its text), and another
// when the supply is back ("{usb-enabled}"). The client turns that on (card.voltage), and Notehub's
// route PowerToServerRelay brings the notes to the server (POWER_INBOX_FILE). A Notecard whose
// capacitor ran out as well starts anew when the supply is back, and says that it does after a
// brown-out ("boot (brown-out & hard reset [17632])").
//
// The capacitor may not last until the note of a loss is sent. It then goes with the note of the
// return, once there is power again: the two come within the same minute, in either order.

#ifndef TANKALARM_CLIENT_POWER_H
#define TANKALARM_CLIENT_POWER_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace clientpower {

// An email waits this long after the first note that it has to tell of, for the notes that come
// with it.
static const uint32_t SETTLE_MS = 2UL * 60UL * 1000UL;

// No more than two emails about a client in this time: one of the loss and one of the return go
// out as they come. A supply that keeps coming and going gets one email then, with the times that
// it went.
static const uint32_t TWO_EMAILS_MS = 3UL * 60UL * 60UL * 1000UL;

// An email that the server's Notecard did not take is tried again after this long.
static const uint32_t RETRY_MS = 5UL * 60UL * 1000UL;

// The Notecard says twice that the power is back, at its start and of the supply: of two notes
// without a loss between them and less than this apart, the second is of the same return.
static const uint32_t SAME_RETURN_SEC = 10UL * 60UL;

enum Said : uint8_t {
  SAID_NOTHING = 0,  // nothing about the power
  SAID_LOST = 1,     // the supply is gone
  SAID_BACK = 2,     // the supply is there again
  SAID_STARTED = 3,  // the Notecard started after it had run out of power: the supply was gone, and is back
};

// What the text of a _health.qo note says. By the words that Blues documents, or that its Notecards
// send, wherever they stand in it: the text around them is not said to stay.
inline Said saidIn(const char *text) {
  if (text == nullptr) {
    return SAID_NOTHING;
  }
  if (strstr(text, "usb-disabled") != nullptr) {
    return SAID_LOST;
  }
  if (strstr(text, "usb-enabled") != nullptr) {
    return SAID_BACK;
  }
  return strstr(text, "brown-out") != nullptr ? SAID_STARTED : SAID_NOTHING;
}

// The power of one client. In RAM only: after a restart the server knows of none, and a first note
// that the power is back is told, without when it went.
class Supply {
 public:
  Supply()
      : known_(false), lost_(false), owed_(false), refused_(false), emails_(0), outages_(0), newestAt_(0),
        lostAt_(0), backAt_(0), backBefore_(0), owedSince_(0), refusedAt_(0) {
    sentAt_[0] = 0;
    sentAt_[1] = 0;
  }

  // Takes what a note says that the Notecard wrote at `at` (UTC seconds); `now` is the server's
  // millis(). True when it is news: an email is owed then. A note that comes again is none.
  bool take(Said said, uint32_t at, uint32_t now) {
    if (said == SAID_NOTHING) {
      return false;
    }
    if (known_ && at < newestAt_) {
      return said == SAID_LOST && !lost_ && takeLateLoss(at, now);
    }
    if (said == SAID_LOST) {
      if (known_ && lost_ && at == newestAt_) {
        return false;
      }
      lost_ = true;
      lostAt_ = at;
      countOutage();
    } else {
      const bool wasLost = known_ && lost_;
      if (known_ && !lost_ && (said == SAID_BACK || at - backAt_ < SAME_RETURN_SEC)) {
        newestAt_ = at;  // the same return, or one whose loss is still to come (takeLateLoss())
        return false;
      }
      lost_ = false;
      endOutage(at);
      if (!wasLost) {
        lostAt_ = 0;  // no note of the loss came
        countOutage();
      }
    }
    known_ = true;
    newestAt_ = at;
    owe(now);
    return true;
  }

  bool lost() const { return lost_; }
  uint32_t newestAt() const { return newestAt_; }
  bool owed() const { return owed_; }

  // Whether the email that is owed goes out now.
  bool due(uint32_t now) const {
    if (!owed_ || now - owedSince_ < SETTLE_MS || (refused_ && now - refusedAt_ < RETRY_MS)) {
      return false;
    }
    return emails_ < 2 || now - sentAt_[1] >= TWO_EMAILS_MS;
  }

  // The email went out, or there is nobody to send it to.
  void told(uint32_t now) {
    sentAt_[1] = sentAt_[0];
    sentAt_[0] = now;
    if (emails_ < 2) {
      ++emails_;
    }
    owed_ = false;
    refused_ = false;
    outages_ = 0;
  }

  void refused(uint32_t now) {
    refused_ = true;
    refusedAt_ = now;
  }

  const char *subject() const { return lost_ ? "TankAlarm Client Power Lost" : "TankAlarm Client Power Back"; }

  // The email's text, for the client named `who`, with the times by a clock `offsetMinutes` ahead
  // of UTC (0: none is set, and the text says UTC).
  void describe(const char *who, int offsetMinutes, char *out, size_t size) const;

 private:
  // The note of a loss that comes after the note of its return: Notehub sends on each by itself, and
  // does not keep their order. It is news when the return was not (a "{usb-enabled}" alone, while
  // the power was not known to be gone). When the return was told as one of unknown length, it
  // gives the time that was missing, for the email if that is still owed.
  bool takeLateLoss(uint32_t at, uint32_t now) {
    if (at > backAt_) {
      lostAt_ = at;
      endOutage(newestAt_);
      countOutage();
      owe(now);
      return true;
    }
    if (lostAt_ == 0 && at > backBefore_) {
      lostAt_ = at;
    }
    return false;
  }

  void endOutage(uint32_t at) {
    backBefore_ = backAt_;
    backAt_ = at;
  }

  void countOutage() {
    if (outages_ < 0xFFFF) {
      ++outages_;
    }
  }

  void owe(uint32_t now) {
    if (!owed_) {
      owed_ = true;
      owedSince_ = now;
    }
  }

  bool known_;           // a note was taken
  bool lost_;            // as of the newest one, written at newestAt_
  bool owed_;            // an email, since owedSince_ (millis())
  bool refused_;         // its last try, at refusedAt_ (millis())
  uint8_t emails_;       // that went out, 2 at the most
  uint16_t outages_;     // that began since the last email
  uint32_t newestAt_;    // UTC seconds, as the next three
  uint32_t lostAt_;      // when the newest outage began; 0: not known
  uint32_t backAt_;      // when the newest outage that is over ended; 0: none was seen to
  uint32_t backBefore_;  // ... and the one before it
  uint32_t owedSince_;
  uint32_t refusedAt_;
  uint32_t sentAt_[2];   // the last two emails, the newer first (millis())
};

// "10:02 AM on Dec 22", with "UTC" after the time where `offsetMinutes` is 0. `at` is 0 where neither
// the note nor the server had a time.
inline void clockText(uint32_t at, int offsetMinutes, char *out, size_t size) {
  static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const time_t local = (time_t)((int64_t)at + (int64_t)offsetMinutes * 60);
  const struct tm *parts = gmtime(&local);
  if (at == 0 || parts == nullptr || parts->tm_mon < 0 || parts->tm_mon > 11) {
    snprintf(out, size, "an unknown time");
    return;
  }
  const int hour = parts->tm_hour % 12 == 0 ? 12 : parts->tm_hour % 12;
  snprintf(out, size, "%d:%02d %s%s on %s %d", hour, parts->tm_min, parts->tm_hour < 12 ? "AM" : "PM",
           offsetMinutes == 0 ? " UTC" : "", kMonths[parts->tm_mon], parts->tm_mday);
}

// "38 min", "5 h 12 min", "3 days"
inline void spanText(uint32_t seconds, char *out, size_t size) {
  const unsigned long minutes = seconds / 60UL;
  if (minutes < 1) {
    snprintf(out, size, "less than a minute");
  } else if (minutes < 60) {
    snprintf(out, size, "%lu min", minutes);
  } else if (minutes < 48UL * 60UL) {
    snprintf(out, size, "%lu h %lu min", minutes / 60UL, minutes % 60UL);
  } else {
    snprintf(out, size, "%lu days", minutes / (24UL * 60UL));
  }
}

inline void Supply::describe(const char *who, int offsetMinutes, char *out, size_t size) const {
  char began[40];
  char ended[40];
  char span[24];
  char often[80] = "";
  clockText(lostAt_, offsetMinutes, began, sizeof(began));
  clockText(backAt_, offsetMinutes, ended, sizeof(ended));
  if (outages_ > 1) {
    snprintf(often, sizeof(often), " It lost power %u times since the last email about it.", (unsigned)outages_);
  }
  if (lost_) {
    snprintf(out, size,
             "%s lost power at %s. Its modem sent this on its backup capacitor. No readings or alarms come from "
             "this client until its power is back.%s",
             who, began, often);
  } else if (lostAt_ != 0) {
    spanText(backAt_ - lostAt_, span, sizeof(span));
    snprintf(out, size, "%s has power again since %s. It was out for %s, from %s.%s", who, ended, span, began, often);
  } else {
    snprintf(out, size, "%s has power again since %s. When it was lost is not known.%s", who, ended, often);
  }
}

}  // namespace clientpower

#endif  // TANKALARM_CLIENT_POWER_H
