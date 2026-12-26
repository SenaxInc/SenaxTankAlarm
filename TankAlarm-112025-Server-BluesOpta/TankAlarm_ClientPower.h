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
// out as they come. A supply that keeps coming and going gets one email then, with how often it
// went.
static const uint32_t TWO_EMAILS_MS = 3UL * 60UL * 60UL * 1000UL;

// An email that the server's Notecard did not take is tried again after this long.
static const uint32_t RETRY_MS = 5UL * 60UL * 1000UL;

// The Notecard may say twice that the power is back, at its start and of the supply: its start less
// than this after "{usb-enabled}" is of the same return. Not longer than an email waits, so that a
// start after an email about a return is always one more.
static const uint32_t SAME_RETURN_SEC = SETTLE_MS / 1000UL;

enum Said : uint8_t {
  SAID_NOTHING = 0,  // nothing about the power
  SAID_LOST = 1,     // the supply is gone
  SAID_BACK = 2,     // the supply is there again
  SAID_STARTED = 3,  // the Notecard started after it had run out of power: the supply was gone, and is back
};

// What the text of a _health.qo note says. By the words that Blues documents, or that its Notecards
// send, wherever they stand in it: the text around them is not said to stay. A start whose text names
// the supply as well is a start: that says more, an outage whose loss may have left no note.
inline Said saidIn(const char *text) {
  if (text == nullptr) {
    return SAID_NOTHING;
  }
  if (strstr(text, "usb-disabled") != nullptr) {
    return SAID_LOST;
  }
  if (strstr(text, "brown-out") != nullptr) {
    return SAID_STARTED;
  }
  return strstr(text, "usb-enabled") != nullptr ? SAID_BACK : SAID_NOTHING;
}

// How many of a client's newest notes are held, so that one that comes late takes its place among
// them. Notehub sends on each note by itself and does not keep their order, least of all of the many
// that a client sends at once after a night of a failing supply.
static const uint8_t NOTES_HELD = 16;

// The power of one client: what its Notecard's notes say when they are read in the order in which
// they were written, whatever the order in which they came. In RAM only: after a restart the server
// knows of none, and a first note that the power is back is told, without when it went.
class Supply {
 public:
  Supply()
      : before_(), state_(), notes_(), held_(0), told_(false), toldLost_(false), refused_(false), nobody_(false),
        recent_(0), toldThrough_(0), owedSince_(0), refusedAt_(0), sentAt_() {}

  // Takes what a note says that the Notecard wrote at `at` (UTC seconds); `now` is the server's
  // millis(). True when it is news: one more outage to tell of, or the power is not as it was. A
  // note that comes again is none, nor is one that is older than all those held.
  bool take(Said said, uint32_t at, uint32_t now) {
    if (said == SAID_NOTHING || isHeld(said, at) || (held_ == NOTES_HELD && at < notes_[0].at)) {
      return false;
    }
    const State was = state_;
    const bool wasOwed = owed();
    hold(said, at);
    readAll();
    const bool news = state_.outages != was.outages || state_.lost != was.lost;
    if (news) {
      nobody_ = false;
    }
    if (owed() && !wasOwed) {
      owedSince_ = now;
    }
    return news;
  }

  bool lost() const { return state_.lost; }
  // When the newest note was written; 0: there is none.
  uint32_t newestAt() const { return held_ > 0 ? notes_[held_ - 1].at : 0; }
  // When the power went that the email tells of, or came back: the second, of which the text gives the
  // minute. No two emails about a loss have the same one, nor two about a return.
  uint32_t changedAt() const { return state_.lost ? state_.lostAt : state_.backAt; }

  // Whether there is something to tell: an outage since the last email, or the end of the one that it
  // told of. Nothing is while there was nobody to tell it to (nobodyToTell()).
  bool owed() const { return !nobody_ && (state_.outages > 0 || state_.lost != toldLost_); }

  // Whether the email that is owed goes out now. loop() asks at every pass, also while none is owed or
  // none can be sent: an email is forgotten here once it is TWO_EMAILS_MS old, so that it does not
  // hold back another when millis() comes round to its time again, 49.7 days on.
  bool due(uint32_t now) {
    while (recent_ > 0 && now - sentAt_[recent_ - 1] >= TWO_EMAILS_MS) {
      --recent_;
    }
    if (!owed() || now - owedSince_ < SETTLE_MS || (refused_ && now - refusedAt_ < RETRY_MS)) {
      return false;
    }
    return recent_ < 2;
  }

  // The email went out.
  void told(uint32_t now) {
    sentAt_[1] = sentAt_[0];
    sentAt_[0] = now;
    recent_ = recent_ > 0 ? 2 : 1;
    told_ = true;
    refused_ = false;
    toldLost_ = state_.lost;
    toldThrough_ = changedAt();
    before_.outages = 0;
    readAll();
  }

  // It could not be sent.
  void refused(uint32_t now) {
    refused_ = true;
    refusedAt_ = now;
  }

  // There was nobody to send it to. The next news is told to whoever is there by then, with all the
  // outages since the last email that did go out. This one is none of the two of TWO_EMAILS_MS: who
  // tries this out before anybody is ticked would else hear nothing for hours after that.
  void nobodyToTell() {
    nobody_ = true;
    refused_ = false;
  }

  const char *subject() const { return state_.lost ? "TankAlarm Client Power Lost" : "TankAlarm Client Power Back"; }

  // The email's text, for the client named `who`. Its times are told by the clock that is
  // `offsetAt(t)` minutes ahead of UTC at the time t (0: none is set, and the text says UTC).
  void describe(const char *who, int (*offsetAt)(uint32_t), char *out, size_t size) const;

 private:
  struct Note {
    uint32_t at;  // UTC seconds
    Said said;
  };

  // What the notes say up to one of them.
  struct State {
    bool known;        // there is a note
    bool lost;         // the supply is gone
    bool started;      // the newest return has the note of the Notecard's start
    uint16_t outages;  // that the last email did not tell of (toldThrough_)
    uint32_t lostAt;   // when the newest outage began, UTC seconds; 0: not known
    uint32_t backAt;   // when the newest outage that is over ended; 0: none is
  };

  bool isHeld(Said said, uint32_t at) const {
    for (uint8_t i = 0; i < held_; ++i) {
      if (notes_[i].at == at && notes_[i].said == said) {
        return true;
      }
    }
    return false;
  }

  // Puts a note in its place among those that are held: by its time, and after those of the same
  // second. Where every place is taken, the oldest note makes room. What it says stays in before_.
  void hold(Said said, uint32_t at) {
    if (held_ == NOTES_HELD) {
      read(before_, notes_[0]);
      --held_;
      for (uint8_t i = 0; i < held_; ++i) {
        notes_[i] = notes_[i + 1];
      }
    }
    uint8_t place = held_++;
    for (; place > 0 && notes_[place - 1].at > at; --place) {
      notes_[place] = notes_[place - 1];
    }
    notes_[place].at = at;
    notes_[place].said = said;
  }

  void readAll() {
    state_ = before_;
    for (uint8_t i = 0; i < held_; ++i) {
      read(state_, notes_[i]);
    }
  }

  // Reads the next note, in the order of their times. One outage begins with each note of a loss. A
  // return that ends none is that of an outage without such a note when it is the first note of all,
  // or a start of the Notecard. It writes one note of each start, so a second one is of another
  // outage however soon it comes: the capacitor had not been charged again when that began. Only the
  // first start after a return may be that return's own (SAME_RETURN_SEC). Else a return says nothing
  // new, or belongs to a loss whose note is still to come. An outage that is older than the one that
  // the last email told of is not counted: that email said how it is now.
  void read(State &state, const Note &note) const {
    const bool first = !state.known;
    const bool start = note.said == SAID_STARTED;
    state.known = true;
    if (note.said == SAID_LOST) {
      state.lost = true;
      state.lostAt = note.at;
    } else if (state.lost) {
      state.lost = false;
      state.started = start;
      state.backAt = note.at;
      return;
    } else if (first || (start && (state.started || note.at - state.backAt >= SAME_RETURN_SEC))) {
      state.started = start;
      state.lostAt = 0;
      state.backAt = note.at;
    } else {
      state.started = state.started || start;
      return;
    }
    if ((!told_ || note.at > toldThrough_) && state.outages < 0xFFFF) {
      ++state.outages;
    }
  }

  State before_;            // what the notes said that are no longer held
  State state_;             // ... and with those that are
  Note notes_[NOTES_HELD];  // by their times
  uint8_t held_;            // how many of them there are
  bool told_;               // there was an email: told()
  bool toldLost_;           // the last email said that the power is lost
  bool refused_;            // the last try at an email, at refusedAt_ (millis())
  bool nobody_;             // there was nobody to send it to, and no news since
  uint8_t recent_;          // emails of the last TWO_EMAILS_MS, 2 at the most: the first of sentAt_[]
  uint32_t toldThrough_;    // the time in the last email at which the power went, or came back
  uint32_t owedSince_;      // millis()
  uint32_t refusedAt_;
  uint32_t sentAt_[2];      // the last two emails, the newer first (millis())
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

inline void Supply::describe(const char *who, int (*offsetAt)(uint32_t), char *out, size_t size) const {
  char began[40];
  char ended[40];
  char span[24];
  char often[80] = "";
  clockText(state_.lostAt, offsetAt(state_.lostAt), began, sizeof(began));
  clockText(state_.backAt, offsetAt(state_.backAt), ended, sizeof(ended));
  if (state_.outages > 1) {
    snprintf(often, sizeof(often), " It lost power %u times %s.", (unsigned)state_.outages,
             told_ ? "since the last email about it" : "in all");
  }
  if (state_.lost) {
    snprintf(out, size,
             "%s lost power at %s. Its modem sent this on its backup capacitor. No readings or alarms come from "
             "this client until its power is back.%s",
             who, began, often);
  } else if (state_.lostAt != 0) {
    spanText(state_.backAt - state_.lostAt, span, sizeof(span));
    snprintf(out, size, "%s has power again since %s. It was out for %s, from %s.%s", who, ended, span, began, often);
  } else {
    snprintf(out, size, "%s has power again since %s. When it was lost is not known.%s", who, ended, often);
  }
}

}  // namespace clientpower

#endif  // TANKALARM_CLIENT_POWER_H
