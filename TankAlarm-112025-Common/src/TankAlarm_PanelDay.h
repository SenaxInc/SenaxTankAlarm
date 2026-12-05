/**
 * TankAlarm_PanelDay.h
 *
 * Whether the solar panel still gives power: poll by poll, day by day, and over two weeks.
 *
 * The client polls its SunSaver MPPT every minute for the battery voltage, the panel (array)
 * voltage and the charge current. Until now it told the server the panel's figures once a day,
 * as they were when the daily report was built, which is at night. So a panel that had stopped
 * showed only weeks later, as a flat battery.
 *
 * The sun test, for each poll that succeeded (sunOn()): the panel is at least SUN_MARGIN_V above
 * the battery, or at least SUN_CHARGE_A is going into it. The voltage alone is not enough: while
 * an MPPT controller charges from a hot 36-cell panel it holds the panel close to the battery's
 * voltage. Both voltages are read on the same scale, so the unsettled x100 / x96.667 question
 * does not touch the test.
 *
 * A poll that succeeded may lack one of the two: the solar reader does not take a panel voltage
 * or a charge current that is out of range, and leaves the value of an earlier poll in its place.
 * That is no reading of this poll, and the watch is not given it (Sample). Such a poll counts
 * with the reading it has. So a poll without a panel voltage shows sun only when current goes
 * into the battery: a full battery in the sun, which takes little, then reads as no sun.
 *
 * On the client (Watch), fed every poll that succeeded:
 *
 *   - the day's figures, from one daily report to the next: the minutes covered by polls, the
 *     minutes of them with sun on the panel, the highest panel voltage and the best power
 *     (battery voltage x charge current). They go into the daily report's solar block as "panel".
 *   - the time without steady sun. Steady sun is SUN_BACK_SEC of polls with sun in a row; until
 *     then the time counts as dark, so that one stray reading does not hide a dead panel. Only
 *     time covered by polls counts: the hours the client was off, or its RS-485 link was down,
 *     are not known and not counted. After DARK_ALERT_SEC (26 hours: the longest night in the
 *     lower 48 states is under 16) the client sends a solar alarm, "panel_dark", again every
 *     DARK_REPEAT_SEC while it lasts, and "panel_ok" when steady sun is back.
 *
 * What the alarm cannot tell apart: a dead panel, an open fuse, breaker or cable, and a panel
 * under snow all show no sun. Its text says what the panel's input read, which narrows it down:
 * close to 0 V is an open circuit or a covered panel, some volts below the battery suggest a
 * panel that has lost part of its cells, and short bursts of sun suggest a loose connection.
 *
 * On the server (ClientPanel), fed the day each daily report carries:
 *
 *   - the last STRIP_DAYS days of each client (Strip): 12 bytes a day, 14 days.
 *   - a day without sun (DARK_DAY_SUN_MIN), for the daily email and the site page, in case the
 *     client's alarm did not arrive.
 *   - a panel that drops out: on 2 of the last 3 days it showed sun for less than DROP_PERCENT of
 *     what is usual for it (the median of the days kept that ended in the two weeks up to the
 *     newest: a day from before a client was away for longer is of another season, and says
 *     nothing of what is usual now). Once that is said it stays said, against the same usual
 *     figure, until 2 of the last 3 days are good again: otherwise two weeks of short days would
 *     become the usual ones. That holds through a silence of the client too, however long: a
 *     panel that was dropping out when its client went quiet is not taken to be well when the
 *     client is back. (After months the figure is that of another season, and the days of a
 *     darker one may not reach it: the dropping out then stays said until they do.) Cloud does
 *     not do this (a panel under heavy overcast still shows sun by the test above); a loose or
 *     corroded connection, a failing panel or new shade does.
 *
 * A day is judged only when polls covered JUDGED_SEEN_MIN of it, and its sun minutes are taken
 * per 24 hours covered, so that a day with a gap, or one that ran on because a report was missed,
 * compares with the others.
 *
 * What none of this sees: a panel that has lost part of its power but still fills the battery by
 * mid-morning looks the same as a healthy one, because a full battery, not the panel, then sets
 * the current. That needs the controller's charge state, which is not bench-proven yet.
 *
 * Nothing here talks to hardware, so tests/host/panel_day runs it on a PC. It needs ArduinoJson
 * (v7), so the sketches include this header themselves.
 *
 * Copyright (c) 2025-2026 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_PANEL_DAY_H
#define TANKALARM_PANEL_DAY_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ArduinoJson.h>

namespace panelday {

// ---------------------------------------------------------------------------------------------
// The sun test
// ---------------------------------------------------------------------------------------------

// Sun on the panel: it is this far above the battery ...
static const float SUN_MARGIN_V = 1.0f;
// ... or this much is going into the battery. The charge current reads up to 0.03 A at night.
static const float SUN_CHARGE_A = 0.2f;

// A reading that is not a number was not taken (Sample), and shows no sun: the other one decides.
inline bool sunOn(float panelVolts, float batteryVolts, float chargeAmps) {
  return (isfinite(panelVolts) && isfinite(batteryVolts) && panelVolts >= batteryVolts + SUN_MARGIN_V) ||
         (isfinite(chargeAmps) && chargeAmps >= SUN_CHARGE_A);
}

// ---------------------------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------------------------

// What a voltage or a power may be here; anything else in a file or a note is not taken.
static const float VOLTS_MAX = 200.0f;
static const float WATTS_MAX = 20000.0f;

inline uint32_t addCapped(uint32_t a, uint32_t b) { return b > 0xFFFFFFFFUL - a ? 0xFFFFFFFFUL : a + b; }
inline uint16_t capped16(uint32_t value) { return value > 0xFFFFUL ? (uint16_t)0xFFFF : (uint16_t)value; }
inline uint32_t minutesOf(uint32_t sec) { return sec / 60UL + (sec % 60UL >= 30UL ? 1UL : 0UL); }

// To one or two decimals, as a double, so that the JSON says 19.2 and not 19.2000008.
inline double rounded(float value, double scale) {
  const double scaled = (double)value * scale;
  return (double)(int32_t)(scaled + (scaled >= 0.0 ? 0.5 : -0.5)) / scale;
}
inline double tenths(float value) { return rounded(value, 10.0); }
inline double hundredths(float value) { return rounded(value, 100.0); }

inline bool plausibleVolts(JsonVariantConst value) {
  if (!value.is<float>()) {
    return false;
  }
  const float volts = value.as<float>();
  return volts >= 0.0f && volts <= VOLTS_MAX;
}

inline bool plausibleWatts(JsonVariantConst value) {
  if (!value.is<float>()) {
    return false;
  }
  const float watts = value.as<float>();
  return watts >= 0.0f && watts <= WATTS_MAX;
}

// ---------------------------------------------------------------------------------------------
// The client's watch
// ---------------------------------------------------------------------------------------------

// One poll stands for the time since the poll before, but for no more than this, or twice the
// poll interval when that is longer (Watch::setPollInterval()): after the link was down, the
// outage is not credited to what the next poll sees. In CRITICAL_HIBERNATE the client's loop
// sleeps 5 minutes between passes, so polls can come 10 minutes apart.
static const uint32_t STEP_CAP_MS = 900000UL;
// This long without steady sun is the alarm, ...
static const uint32_t DARK_ALERT_SEC = 26UL * 3600UL;
// ... which is said again this long after, while it lasts.
static const uint32_t DARK_REPEAT_SEC = 24UL * 3600UL;
// Steady sun: sun at every poll for this long, counted from the first of them. One poll with sun
// is never steady sun, however long ago the poll before it was.
static const uint32_t SUN_BACK_SEC = 600UL;
// The panel's highest voltage without sun is taken from this long into it: dusk on the last good
// day would otherwise pass for what a dead panel reads.
static const uint32_t DARK_SETTLE_SEC = 2UL * 3600UL;

// What one poll read. A panel voltage or a charge current that the poll did not take is given
// as not a number (NAN). The solar reader leaves the value of an earlier poll in place of one
// that is out of range (SolarData::arrayVoltageRead), and that is no reading of this poll: taken
// for one, the sun of an earlier poll would count again at every poll like it.
struct Sample {
  float batteryVolts;
  float panelVolts;
  float chargeAmps;
};

// The day so far.
struct Day {
  uint32_t seenSec;  // covered by polls
  uint32_t sunSec;   // ... with sun on the panel
  float panelMaxV;   // the highest panel voltage of any poll
  float bestW;       // the highest battery voltage x charge current of any poll
};

enum Event : uint8_t {
  EVENT_NONE = 0,
  EVENT_DARK = 1,        // DARK_ALERT_SEC without steady sun
  EVENT_STILL_DARK = 2,  // ... and DARK_REPEAT_SEC more
  EVENT_BACK = 3         // steady sun again, after one of the two above
};

// What a poll changed.
struct Change {
  Event event;
  uint32_t darkSec;  // how long without steady sun: so far, or for EVENT_BACK until it came back
  // For EVENT_DARK and EVENT_STILL_DARK, over the day before it (from DARK_SETTLE_SEC in, or
  // since the event before):
  float panelMaxV;   // the panel's highest voltage
  uint32_t sunSec;   // the time with sun on it, in runs too short to be steady
};

// What the watch keeps over a restart of the client.
struct State {
  Day day;
  uint32_t darkSec;        // without steady sun
  uint32_t sinceAlertSec;  // since EVENT_DARK or the last EVENT_STILL_DARK
  uint32_t windowSunSec;   // Change::sunSec so far
  float windowMaxV;        // Change::panelMaxV so far
  bool alert;              // EVENT_DARK was given, and EVENT_BACK not yet
  Change owed;             // the event that is still to be told (Watch::owed()); EVENT_NONE: none
};

class Watch {
 public:
  Watch()
      : sunRunSec_(0), inRun_(false), havePrev_(false), prevMs_(0), remainderMs_(0), stepCapMs_(STEP_CAP_MS) {
    memset(&state_, 0, sizeof(state_));
  }

  // The solar poll interval, which may be up to an hour: a poll then stands for up to twice that.
  void setPollInterval(uint32_t intervalMs) {
    const uint64_t twice = (uint64_t)intervalMs * 2;
    stepCapMs_ = twice <= STEP_CAP_MS ? STEP_CAP_MS : (twice > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (uint32_t)twice);
  }

  // After each poll that succeeded. The first poll after a start stands for no time. A sample
  // whose battery voltage is not a number, or that has neither a panel voltage nor a charge
  // current (Sample), is passed over, as a poll that failed is. One that lacks only the panel
  // voltage or only the charge current counts, with what it has: its time is covered, and it
  // shows sun when the reading it has shows it. An event that this gives is owed until said().
  Change addPoll(uint32_t nowMs, const Sample &s) {
    Change change;
    change.event = EVENT_NONE;
    change.darkSec = state_.darkSec;
    change.panelMaxV = 0.0f;
    change.sunSec = 0;
    const bool haveVolts = isfinite(s.panelVolts);
    const bool haveAmps = isfinite(s.chargeAmps);
    if (!isfinite(s.batteryVolts) || (!haveVolts && !haveAmps)) {
      return change;
    }
    uint32_t stepMs = havePrev_ ? (uint32_t)(nowMs - prevMs_) : 0;
    // A gap: no poll before this one, or none for longer than a poll may stand for.
    const bool gap = !havePrev_ || stepMs > stepCapMs_;
    if (stepMs > stepCapMs_) {
      stepMs = stepCapMs_;
    }
    havePrev_ = true;
    prevMs_ = nowMs;
    // Whole seconds, with what is left over carried to the next poll: polls a little over a
    // minute apart would otherwise lose minutes a day.
    const uint64_t totalMs = (uint64_t)stepMs + remainderMs_;
    const uint32_t sec = (uint32_t)(totalMs / 1000U);
    remainderMs_ = (uint32_t)(totalMs % 1000U);

    // A reading that was not taken is never the highest, never sun, and gives no power, and
    // neither does one below zero.
    const float panelV = haveVolts ? s.panelVolts : 0.0f;
    const float amps = haveAmps ? s.chargeAmps : 0.0f;
    const float watts = (s.batteryVolts > 0.0f && amps > 0.0f) ? s.batteryVolts * amps : 0.0f;
    const bool sun = sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps);

    Day &day = state_.day;
    if (panelV > day.panelMaxV) day.panelMaxV = panelV;
    if (watts > day.bestW) day.bestW = watts;
    day.seenSec = addCapped(day.seenSec, sec);
    if (sun) {
      day.sunSec = addCapped(day.sunSec, sec);
      // A run of sun is as long as the time from its first poll to this one. Its first poll adds
      // nothing to it, whatever time that poll stands for, and neither does a poll after a gap,
      // which starts the run over: one reading with sun after the link was down, or between
      // polls that come far apart, must not pass for steady sun.
      sunRunSec_ = (inRun_ && !gap) ? addCapped(sunRunSec_, sec) : 0;
    }
    inRun_ = sun;

    if (sun && sunRunSec_ >= SUN_BACK_SEC) {
      // Steady sun.
      if (state_.alert) {
        change.event = EVENT_BACK;
        change.darkSec = addCapped(state_.darkSec, sec);
        state_.owed = change;
      } else {
        change.darkSec = 0;
      }
      state_.darkSec = 0;
      state_.sinceAlertSec = 0;
      state_.windowSunSec = 0;
      state_.windowMaxV = 0.0f;
      state_.alert = false;
      return change;
    }

    state_.darkSec = addCapped(state_.darkSec, sec);
    change.darkSec = state_.darkSec;
    if (state_.alert) {
      state_.sinceAlertSec = addCapped(state_.sinceAlertSec, sec);
    }
    if (state_.alert || state_.darkSec >= DARK_SETTLE_SEC) {
      if (panelV > state_.windowMaxV) state_.windowMaxV = panelV;
      if (sun) state_.windowSunSec = addCapped(state_.windowSunSec, sec);
    }
    if (sun) {
      // Nothing is said during a run of sun: it may yet turn steady, and then there is nothing
      // to say. If it breaks off, the next poll without sun says it.
      return change;
    }
    if (!state_.alert) {
      if (state_.darkSec < DARK_ALERT_SEC) {
        return change;
      }
      state_.alert = true;
      change.event = EVENT_DARK;
    } else {
      if (state_.sinceAlertSec < DARK_REPEAT_SEC) {
        return change;
      }
      change.event = EVENT_STILL_DARK;
    }
    change.panelMaxV = state_.windowMaxV;
    change.sunSec = state_.windowSunSec;
    state_.sinceAlertSec = 0;
    state_.windowSunSec = 0;
    state_.windowMaxV = 0.0f;
    state_.owed = change;
    return change;
  }

  // Ends the day (at a daily report) and starts the next one. The time without sun runs on.
  Day finishDay() {
    const Day day = state_.day;
    memset(&state_.day, 0, sizeof(state_.day));
    return day;
  }

  const Day &today() const { return state_.day; }
  const State &state() const { return state_; }
  bool alert() const { return state_.alert; }
  uint32_t darkSec() const { return state_.darkSec; }

  // The event that is still to be told: the last one addPoll() gave, until said(). It is part of
  // the flash copy, so that a restart between an event and its alarm does not lose the alarm.
  // A newer event takes the place of one that was never told: what the panel does now is what
  // has to be said. EVENT_NONE when nothing is owed.
  const Change &owed() const { return state_.owed; }
  // The owed event was told, or is one that is left out on purpose.
  void said() { state_.owed = Change(); }

  // From the flash copy (readState()). The time of the last poll is not kept: millis() starts
  // over with the client. So the first poll after it stands for no time and, as after any gap,
  // starts a run of sun over: steady sun has to show again.
  void restore(const State &state) {
    state_ = state;
    havePrev_ = false;
    remainderMs_ = 0;
  }

 private:
  State state_;
  uint32_t sunRunSec_;  // from the first poll of the run of sun that is on, to the latest
  bool inRun_;          // the last poll had sun
  bool havePrev_;
  uint32_t prevMs_;
  uint32_t remainderMs_;
  uint32_t stepCapMs_;
};

// ---------------------------------------------------------------------------------------------
// The client's JSON
// ---------------------------------------------------------------------------------------------
//
// The day in the daily report, in the solar block as "panel":
//   seen   minutes covered by polls
//   sun    ... with sun on the panel
//   vMax   the highest panel voltage, V
//   wMax   the best power, W
//   dark   hours without steady sun, while the alarm for it is on (left out otherwise)
//
// About 55 characters with its key, and 81 at the very most (testSizes()).

inline void writeDay(const Day &day, bool alert, uint32_t darkSec, JsonObject out) {
  out["seen"] = minutesOf(day.seenSec);
  out["sun"] = minutesOf(day.sunSec);
  out["vMax"] = tenths(day.panelMaxV < VOLTS_MAX ? day.panelMaxV : VOLTS_MAX);
  out["wMax"] = tenths(day.bestW < WATTS_MAX ? day.bestW : WATTS_MAX);
  if (alert) {
    const uint32_t hours = darkSec / 3600UL;
    out["dark"] = hours > 0xFFFFUL ? 0xFFFFUL : (hours > 0 ? hours : 1UL);
  }
}

// The alarm, in a solar alarm note next to its "bv", "av" and "ic" (the client leaves "av" or
// "ic" out of the note when its last poll did not read it: Sample):
//   alert  "panel_dark" (EVENT_DARK, EVENT_STILL_DARK) or "panel_ok" (EVENT_BACK)
//   h      hours without steady sun
//   avMax  the panel's highest voltage over the day before, V      (panel_dark only; 0 when no
//          poll of that day read one)
//   sunM   minutes of sun in that day, in runs too short to count  (panel_dark only, when any)
static const char *const ALERT_DARK = "panel_dark";
static const char *const ALERT_OK = "panel_ok";

// False, and nothing written, for a change without an event.
inline bool writeAlert(const Change &change, JsonObject out) {
  if (change.event == EVENT_NONE) {
    return false;
  }
  const uint32_t hours = change.darkSec / 3600UL;
  out["alert"] = change.event == EVENT_BACK ? ALERT_OK : ALERT_DARK;
  out["h"] = hours > 0xFFFFUL ? 0xFFFFUL : hours;
  if (change.event != EVENT_BACK) {
    out["avMax"] = tenths(change.panelMaxV < VOLTS_MAX ? change.panelMaxV : VOLTS_MAX);
    const uint32_t sunMin = minutesOf(change.sunSec);
    if (sunMin > 0) {
      out["sunM"] = sunMin > 0xFFFFUL ? 0xFFFFUL : sunMin;
    }
  }
  return true;
}

// The watch's flash copy: the day so far and the time without sun, in seconds, and the event
// that is still to be told, while there is one ("ev", 1 to 3 as in Event, with what it says in
// "evD", "evV" and "evS"). It takes STATE_JSON_MAX characters at the most (testSizes()).
static const uint8_t STATE_VERSION = 1;
static const size_t STATE_JSON_MAX = 256;

inline void writeState(const Watch &watch, JsonObject out) {
  const State &s = watch.state();
  out["ver"] = STATE_VERSION;
  out["seen"] = s.day.seenSec;
  out["sun"] = s.day.sunSec;
  out["vMax"] = hundredths(s.day.panelMaxV < VOLTS_MAX ? s.day.panelMaxV : VOLTS_MAX);
  out["wMax"] = hundredths(s.day.bestW < WATTS_MAX ? s.day.bestW : WATTS_MAX);
  out["dark"] = s.darkSec;
  out["al"] = s.alert ? 1 : 0;
  out["rep"] = s.sinceAlertSec;
  out["dV"] = hundredths(s.windowMaxV < VOLTS_MAX ? s.windowMaxV : VOLTS_MAX);
  out["dSun"] = s.windowSunSec;
  if (s.owed.event != EVENT_NONE) {
    out["ev"] = (uint8_t)s.owed.event;
    out["evD"] = s.owed.darkSec;
    out["evV"] = hundredths(s.owed.panelMaxV < VOLTS_MAX ? s.owed.panelMaxV : VOLTS_MAX);
    out["evS"] = s.owed.sunSec;
  }
}

// False, and the watch left as it was, when `in` is not a flash copy this version can read.
inline bool readState(JsonObjectConst in, Watch *watch) {
  if (!in["ver"].is<int>() || in["ver"].as<int>() != STATE_VERSION) {
    return false;
  }
  const char *const kSeconds[] = {"seen", "sun", "dark", "rep", "dSun"};
  for (size_t i = 0; i < sizeof(kSeconds) / sizeof(kSeconds[0]); ++i) {
    if (!in[kSeconds[i]].is<uint32_t>()) {
      return false;
    }
  }
  if (!plausibleVolts(in["vMax"]) || !plausibleWatts(in["wMax"]) || !plausibleVolts(in["dV"]) ||
      !in["al"].is<int>() || (in["al"].as<int>() != 0 && in["al"].as<int>() != 1)) {
    return false;
  }
  State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = in["seen"].as<uint32_t>();
  s.day.sunSec = in["sun"].as<uint32_t>();
  s.day.panelMaxV = in["vMax"].as<float>();
  s.day.bestW = in["wMax"].as<float>();
  s.darkSec = in["dark"].as<uint32_t>();
  s.alert = in["al"].as<int>() == 1;
  s.sinceAlertSec = in["rep"].as<uint32_t>();
  s.windowMaxV = in["dV"].as<float>();
  s.windowSunSec = in["dSun"].as<uint32_t>();
  if (s.day.sunSec > s.day.seenSec || s.sinceAlertSec > s.darkSec || s.windowSunSec > s.darkSec) {
    return false;
  }
  // The event still to be told: a copy without "ev" owes none.
  if (!in["ev"].isNull()) {
    if (!in["ev"].is<int>() || !in["evD"].is<uint32_t>() || !plausibleVolts(in["evV"]) ||
        !in["evS"].is<uint32_t>()) {
      return false;
    }
    const int event = in["ev"].as<int>();
    if (event != EVENT_DARK && event != EVENT_STILL_DARK && event != EVENT_BACK) {
      return false;
    }
    s.owed.event = (Event)event;
    s.owed.darkSec = in["evD"].as<uint32_t>();
    s.owed.panelMaxV = in["evV"].as<float>();
    s.owed.sunSec = in["evS"].as<uint32_t>();
    // The sun's return is owed with the alarm off, the other two with it on.
    if ((s.owed.event == EVENT_BACK) == s.alert || s.owed.sunSec > s.owed.darkSec) {
      return false;
    }
  }
  watch->restore(s);
  return true;
}

// The watch from the text of its flash copy (what writeState() wrote, as JSON). False, and the
// watch left as it was, when the text is not a flash copy this version can read, and also when
// there was no memory to read it with. `noMemory` tells the two apart: a copy that could not be
// read for lack of memory may be a good one, and must not be written over as if it were none.
inline bool readStateText(const char *text, Watch *watch, bool *noMemory) {
  *noMemory = false;
  if (text == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, text);
  if (error == DeserializationError::NoMemory) {
    *noMemory = true;
    return false;
  }
  return error == DeserializationError::Ok && readState(doc.as<JsonObjectConst>(), watch);
}

// ---------------------------------------------------------------------------------------------
// The server's days
// ---------------------------------------------------------------------------------------------

static const uint8_t STRIP_DAYS = 14;
// A day is judged when polls covered this much of it (20 hours).
static const uint16_t JUDGED_SEEN_MIN = 1200;
// Less sun than this in 24 hours is a day without sun.
static const uint16_t DARK_DAY_SUN_MIN = 30;
// Dropping out: less than this share of the usual sun, ...
static const uint8_t DROP_PERCENT = 60;
// ... on this many of the days that ended within DROP_WINDOW_SEC of the newest (2 of the last 3).
static const uint8_t DROP_DAYS = 2;
static const uint32_t DROP_WINDOW_SEC = 60UL * 3600UL;
// The usual sun is the median of the days kept that had sun and that ended within this long of
// the newest (two weeks). The strip keeps a number of days, not a span of time: after a client
// was away it still holds days from before, and a summer's days are not what is usual in winter.
static const uint32_t USUAL_WINDOW_SEC = (uint32_t)STRIP_DAYS * 86400UL;
// There must be at least this many of them, ...
static const uint8_t DROP_MIN_DAYS = 5;
// ... and the median at least this much, or nothing is said.
static const uint16_t DROP_MIN_USUAL_MIN = 120;

// One day of the strip.
struct DayMark {
  uint32_t end;         // when the day ended: the time of its daily report, UTC seconds
  uint16_t seenMin;     // capped at 0xFFFF, as is the next
  uint16_t sunMin;
  uint16_t maxVTenths;  // the highest panel voltage, in tenths of a volt
  uint16_t bestWTenths; // the best power, in tenths of a watt (capped at 0xFFFF)
};

inline bool judged(const DayMark &mark) { return mark.seenMin >= JUDGED_SEEN_MIN; }

// The day's minutes of sun per 24 hours covered by polls. For a day that is judged.
inline uint16_t sunPerDay(const DayMark &mark) {
  if (mark.seenMin == 0) {
    return 0;
  }
  const uint32_t perDay = ((uint32_t)mark.sunMin * 1440UL + mark.seenMin / 2U) / mark.seenMin;
  return perDay > 1440UL ? (uint16_t)1440 : (uint16_t)perDay;
}

inline bool darkDay(const DayMark &mark) { return judged(mark) && sunPerDay(mark) < DARK_DAY_SUN_MIN; }

// The day a daily report carries (writeDay()). False when `in` is not one this version reads.
// `darkHours` is 0 unless the client's alarm is on.
inline bool readDay(JsonObjectConst in, uint32_t end, DayMark *mark, uint16_t *darkHours) {
  if (!in["seen"].is<uint32_t>() || !in["sun"].is<uint32_t>() || !plausibleVolts(in["vMax"]) ||
      !plausibleWatts(in["wMax"])) {
    return false;
  }
  const uint32_t seen = in["seen"].as<uint32_t>();
  const uint32_t sun = in["sun"].as<uint32_t>();
  if (sun > seen) {
    return false;
  }
  uint16_t dark = 0;
  if (!in["dark"].isNull()) {
    if (!in["dark"].is<uint16_t>()) {
      return false;
    }
    dark = in["dark"].as<uint16_t>();
  }
  // A day too long for its minutes keeps its share of sun.
  uint32_t seenKept = seen;
  uint32_t sunKept = sun;
  if (seen > 0xFFFFUL) {
    sunKept = (uint32_t)(((uint64_t)sun * 0xFFFFULL) / seen);
    seenKept = 0xFFFFUL;
  }
  mark->end = end;
  mark->seenMin = (uint16_t)seenKept;
  mark->sunMin = (uint16_t)sunKept;
  mark->maxVTenths = (uint16_t)(in["vMax"].as<float>() * 10.0f + 0.5f);
  mark->bestWTenths = capped16((uint32_t)(in["wMax"].as<float>() * 10.0f + 0.5f));
  *darkHours = dark;
  return true;
}

// The last STRIP_DAYS days of a client, the oldest first. Zeroed it is empty, as a global is and
// as `Strip strip{};` makes one: it has no constructor, so that the server can keep it in a struct
// that it clears with memset().
class Strip {
 public:
  void clear() { count_ = 0; }
  uint8_t size() const { return count_; }
  const DayMark &at(uint8_t i) const { return days_[i]; }
  const DayMark *newest() const { return count_ > 0 ? &days_[count_ - 1] : nullptr; }

  // Puts a day where its end puts it. A day with the end of one held is that day again (the
  // server handled its report twice) and replaces it. With STRIP_DAYS held the oldest goes, and a
  // day older than all of them is not taken: false then, and nothing changes.
  bool add(const DayMark &mark) {
    for (uint8_t i = 0; i < count_; ++i) {
      if (days_[i].end == mark.end) {
        days_[i] = mark;
        return true;
      }
    }
    uint8_t pos = count_;
    while (pos > 0 && days_[pos - 1].end > mark.end) {
      --pos;
    }
    if (count_ == STRIP_DAYS) {
      if (pos == 0) {
        return false;
      }
      memmove(&days_[0], &days_[1], (size_t)(pos - 1) * sizeof(DayMark));
      days_[pos - 1] = mark;
      return true;
    }
    memmove(&days_[pos + 1], &days_[pos], (size_t)(count_ - pos) * sizeof(DayMark));
    days_[pos] = mark;
    ++count_;
    return true;
  }

  // The usual minutes of sun in a day: the median of the days held that ended within
  // USUAL_WINDOW_SEC of the newest, were judged and had sun. 0 with fewer than DROP_MIN_DAYS of
  // them, or with a median under DROP_MIN_USUAL_MIN.
  uint16_t usualSunMin() const {
    uint16_t sorted[STRIP_DAYS];
    uint8_t n = 0;
    const uint32_t newestEnd = count_ > 0 ? days_[count_ - 1].end : 0;
    for (uint8_t i = 0; i < count_; ++i) {
      if (newestEnd - days_[i].end > USUAL_WINDOW_SEC || !judged(days_[i]) || darkDay(days_[i])) {
        continue;
      }
      const uint16_t value = sunPerDay(days_[i]);
      uint8_t pos = n;
      while (pos > 0 && sorted[pos - 1] > value) {
        sorted[pos] = sorted[pos - 1];
        --pos;
      }
      sorted[pos] = value;
      ++n;
    }
    if (n < DROP_MIN_DAYS) {
      return 0;
    }
    const uint16_t median =
        (n % 2U) != 0 ? sorted[n / 2U] : (uint16_t)(((uint32_t)sorted[n / 2U - 1U] + sorted[n / 2U]) / 2U);
    return median >= DROP_MIN_USUAL_MIN ? median : (uint16_t)0;
  }

  // Of the days that ended within DROP_WINDOW_SEC of the newest and were judged: how many showed
  // less than DROP_PERCENT of `usual` (`shortDays`; `darkDays` of them had no sun at all), and
  // how many showed that much or more (`goodDays`).
  void lastDays(uint16_t usual, uint8_t *shortDays, uint8_t *darkDays, uint8_t *goodDays) const {
    *shortDays = 0;
    *darkDays = 0;
    *goodDays = 0;
    if (count_ == 0) {
      return;
    }
    const uint32_t newestEnd = days_[count_ - 1].end;
    for (int i = (int)count_ - 1; i >= 0; --i) {
      const DayMark &m = days_[i];
      if (newestEnd - m.end > DROP_WINDOW_SEC) {
        break;
      }
      if (!judged(m)) {
        continue;
      }
      if ((uint32_t)sunPerDay(m) * 100UL < (uint32_t)usual * DROP_PERCENT) {
        ++*shortDays;
        if (darkDay(m)) {
          ++*darkDays;
        }
      } else {
        ++*goodDays;
      }
    }
  }

 private:
  DayMark days_[STRIP_DAYS];
  uint8_t count_;
};

static const uint8_t CHANGE_DROP_BEGAN = 0x01;
static const uint8_t CHANGE_DROP_ENDED = 0x02;

// The alerts the server still has to send for a panel (ClientPanel::owed). An alert that is said
// once must not be lost when the server cannot send it at that moment, so it is owed, also over
// a restart, until it is sent or there is nothing to say any more.
static const uint8_t OWED_DROP = 0x01;  // the panel began to drop out
static const uint8_t OWED_ALL = OWED_DROP;

enum Status : uint8_t {
  STATUS_NONE = 0,      // no day yet
  STATUS_OK = 1,
  STATUS_DROPPING = 2,  // dropping out
  STATUS_DARK_DAY = 3,  // the newest day had no sun
  STATUS_NO_SUN = 4     // the client's alarm is on
};

// What the server keeps of a client's panel. Zeroed it is empty, and it has no constructor (see
// Strip).
struct ClientPanel {
  Strip strip;
  uint32_t saidAt;       // when the client last said whether its alarm is on, UTC seconds
  uint16_t darkHours;    // ... and for how many hours it then had no sun; 0: the alarm is off
  uint16_t usualSunMin;  // while it drops out: the usual sun it is held against; 0 otherwise
  uint8_t owed;          // the alerts still to send (OWED_...), until told()

  // What the client says of its alarm at `at`, in a daily report or an alarm note: `hours`
  // without sun, 0 for none. Something said before what is held is passed over (false).
  bool say(uint32_t at, uint16_t hours) {
    if (at < saidAt) {
      return false;
    }
    saidAt = at;
    darkHours = hours;
    return true;
  }

  // The day a daily report carries, with what it says of the alarm. False when the day is older
  // than all the days held (not kept). `changes` gets CHANGE_DROP_BEGAN or CHANGE_DROP_ENDED when
  // this day, newer than every day held, begins or ends the dropping out. Its beginning is an
  // alert that is owed (OWED_DROP) until told(); its end takes that back, as there is then
  // nothing to say. A day that arrives late changes nothing that is said or owed, and neither
  // does one that arrives a second time (a day with the end of one held: the server handled its
  // report twice), whatever arrived between.
  bool addDay(const DayMark &mark, uint16_t reportedDarkHours, uint8_t *changes) {
    *changes = 0;
    const DayMark *held = strip.newest();
    const bool isNew = held == nullptr || mark.end > held->end;
    if (!strip.add(mark)) {
      return false;
    }
    if (isNew) {
      say(mark.end, reportedDarkHours);
      *changes = dropChange();
    }
    return true;
  }

  // The dropping out, after a new newest day: CHANGE_DROP_BEGAN, CHANGE_DROP_ENDED or 0.
  uint8_t dropChange() {
    uint8_t shortDays = 0;
    uint8_t darkDays = 0;
    uint8_t goodDays = 0;
    if (usualSunMin == 0) {
      // With nothing usual yet (0), no day is short.
      const uint16_t usual = strip.usualSunMin();
      strip.lastDays(usual, &shortDays, &darkDays, &goodDays);
      // Days without any sun are the alarm's to report, not this rule's.
      if (shortDays - darkDays >= DROP_DAYS) {
        usualSunMin = usual;
        owed |= OWED_DROP;
        return CHANGE_DROP_BEGAN;
      }
      return 0;
    }
    strip.lastDays(usualSunMin, &shortDays, &darkDays, &goodDays);
    if (goodDays >= DROP_DAYS) {
      usualSunMin = 0;
      owed &= (uint8_t)~OWED_DROP;
      return CHANGE_DROP_ENDED;
    }
    return 0;
  }

  // The alerts in `what` were sent, or have nobody to go to.
  void told(uint8_t what) { owed &= (uint8_t)~what; }

  Status status() const {
    const DayMark *newest = strip.newest();
    if (darkHours > 0) {
      return STATUS_NO_SUN;
    }
    if (newest == nullptr) {
      return STATUS_NONE;
    }
    if (darkDay(*newest)) {
      return STATUS_DARK_DAY;
    }
    return usualSunMin > 0 ? STATUS_DROPPING : STATUS_OK;
  }
};

inline const char *statusName(Status status) {
  switch (status) {
    case STATUS_OK: return "ok";
    case STATUS_DROPPING: return "drop";
    case STATUS_DARK_DAY: return "darkDay";
    case STATUS_NO_SUN: return "noSun";
    default: return "none";
  }
}

// When the server last heard of the panel, UTC seconds: the end of the newest day, or what the
// client last said of its alarm if that is later. 0 for a panel with nothing in it.
inline uint32_t lastHeard(const ClientPanel &panel) {
  const DayMark *newest = panel.strip.newest();
  const uint32_t dayEnd = newest != nullptr ? newest->end : 0;
  return panel.saidAt > dayEnd ? panel.saidAt : dayEnd;
}

// A panel the server has not heard of for this long is the stale-client check's to report: the
// daily email leaves it out, and the site page shows its badge as old.
static const uint32_t FRESH_SEC = 48UL * 3600UL;

// `now` is the server's clock, 0 when it has none: then nothing counts as old.
inline bool fresh(const ClientPanel &panel, double now) {
  return now <= 0.0 || now - (double)lastHeard(panel) <= (double)FRESH_SEC;
}

// The time a note of the client stands for, UTC seconds: its own ("t", the client's clock to the
// minute), unless that is no time or is more than CLOCK_AHEAD_SEC ahead of the reference, which
// is the time the note reached Notehub, or the server's clock for a note without one (0: no
// reference). Then it is the note's time at Notehub. Both stay the same when the server handles
// a note twice, so that a day then replaces itself. 0 when neither is a time.
static const double CLOCK_AHEAD_SEC = 600.0;

inline bool isTime(double epoch) { return epoch > 1.6e9 && epoch < 4.0e9; }

inline uint32_t noteTime(double reported, double noteEpoch, double serverNow) {
  const double reference = noteEpoch > 0.0 ? noteEpoch : serverNow;
  if (isTime(reported) && (reference <= 0.0 || reported <= reference + CLOCK_AHEAD_SEC)) {
    return (uint32_t)reported;
  }
  return isTime(noteEpoch) ? (uint32_t)noteEpoch : 0;
}

// ---------------------------------------------------------------------------------------------
// The server's JSON
// ---------------------------------------------------------------------------------------------
//
// A client's panel in its line of the server's file of panel days (writeClientLine()): an array
// of numbers,
//   [version, usualSunMin, darkHours, saidAt, owed, then for each day: end, seenMin, sunMin,
//    maxVTenths, bestWTenths]
// CLIENT_JSON_MAX characters at the most (testSizes()). An array, not objects, because the
// server writes the lines of up to 20 clients from one buffer.
static const uint8_t CLIENT_VERSION = 1;
static const size_t CLIENT_HEAD = 5;
static const size_t CLIENT_PER_DAY = 5;
static const size_t CLIENT_JSON_MAX = 512;

inline bool empty(const ClientPanel &panel) {
  return panel.strip.size() == 0 && panel.darkHours == 0 && panel.saidAt == 0;
}

inline void writeClient(const ClientPanel &panel, JsonArray out) {
  out.add(CLIENT_VERSION);
  out.add(panel.usualSunMin);
  out.add(panel.darkHours);
  out.add(panel.saidAt);
  out.add(panel.owed);
  for (uint8_t i = 0; i < panel.strip.size(); ++i) {
    const DayMark &m = panel.strip.at(i);
    out.add(m.end);
    out.add(m.seenMin);
    out.add(m.sunMin);
    out.add(m.maxVTenths);
    out.add(m.bestWTenths);
  }
}

// False, and the panel left empty, when `in` is not what writeClient() writes.
inline bool readClient(JsonArrayConst in, ClientPanel *panel) {
  memset(panel, 0, sizeof(*panel));
  const size_t size = in.size();
  if (size < CLIENT_HEAD || (size - CLIENT_HEAD) % CLIENT_PER_DAY != 0 ||
      (size - CLIENT_HEAD) / CLIENT_PER_DAY > STRIP_DAYS) {
    return false;
  }
  if (!in[0].is<int>() || in[0].as<int>() != CLIENT_VERSION || !in[1].is<uint16_t>() || !in[2].is<uint16_t>() ||
      !in[3].is<uint32_t>() || !in[4].is<uint8_t>()) {
    return false;
  }
  ClientPanel read;
  memset(&read, 0, sizeof(read));
  read.usualSunMin = in[1].as<uint16_t>();
  read.darkHours = in[2].as<uint16_t>();
  read.saidAt = in[3].as<uint32_t>();
  read.owed = in[4].as<uint8_t>();
  // Only alerts this version knows, and the one for dropping out only while the panel does.
  if ((read.owed & (uint8_t)~OWED_ALL) != 0 || ((read.owed & OWED_DROP) != 0 && read.usualSunMin == 0)) {
    return false;
  }
  uint32_t before = 0;
  for (size_t i = CLIENT_HEAD; i < size; i += CLIENT_PER_DAY) {
    if (!in[i].is<uint32_t>() || !in[i + 1].is<uint16_t>() || !in[i + 2].is<uint16_t>() ||
        !in[i + 3].is<uint16_t>() || !in[i + 4].is<uint16_t>()) {
      return false;
    }
    DayMark m;
    m.end = in[i].as<uint32_t>();
    m.seenMin = in[i + 1].as<uint16_t>();
    m.sunMin = in[i + 2].as<uint16_t>();
    m.maxVTenths = in[i + 3].as<uint16_t>();
    m.bestWTenths = in[i + 4].as<uint16_t>();
    // The days are written the oldest first, each with an end of its own.
    if (m.end <= before || m.sunMin > m.seenMin || m.maxVTenths > (uint16_t)(VOLTS_MAX * 10.0f)) {
      return false;
    }
    before = m.end;
    read.strip.add(m);
  }
  *panel = read;
  return true;
}

// One line of the server's file of panel days: {"c": the client's id, "pd": writeClient()} and a
// newline. A line for each client, so that the file is read and written a client at a time and
// never has to fit in RAM as one document. CLIENT_LINE_MAX characters at the most with the
// newline, for an id of up to CLIENT_ID_MAX characters (testSizes()).
static const size_t CLIENT_ID_MAX = 47;
static const size_t CLIENT_LINE_MAX = 600;

// The length written, the newline included. 0 when there is nothing to write (no id, an id too
// long, or a panel with nothing in it) or the line does not fit `size`.
inline size_t writeClientLine(const char *uid, const ClientPanel &panel, char *out, size_t size) {
  if (uid == nullptr || uid[0] == '\0' || strlen(uid) > CLIENT_ID_MAX || empty(panel) || size < 2) {
    return 0;
  }
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  obj["c"] = uid;
  writeClient(panel, obj["pd"].to<JsonArray>());
  if (doc.overflowed()) {
    return 0;  // out of memory: it would still serialize, without what did not fit
  }
  const size_t len = measureJson(doc);
  if (len + 2 > size) {  // the newline and the terminating zero
    return 0;
  }
  serializeJson(doc, out, size);
  out[len] = '\n';
  out[len + 1] = '\0';
  return len + 1;
}

// A line of writeClientLine() back: the client's id into `uid` (CLIENT_ID_MAX + 1 characters
// hold any) and its panel into *out. False, with both unchanged, for a line that is not one, and
// also when there was no memory to read the line with. `noMemory`, when given, tells the two
// apart: a line that could not be read for lack of memory may be a good one.
inline bool readClientLine(const char *line, char *uid, size_t uidSize, ClientPanel *out, bool *noMemory = nullptr) {
  if (noMemory != nullptr) {
    *noMemory = false;
  }
  if (line == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, line);
  if (error != DeserializationError::Ok) {
    if (noMemory != nullptr) {
      *noMemory = error == DeserializationError::NoMemory;
    }
    return false;
  }
  JsonObjectConst obj = doc.as<JsonObjectConst>();
  const char *id = obj["c"].as<const char *>();
  if (id == nullptr || id[0] == '\0' || strlen(id) > CLIENT_ID_MAX || strlen(id) + 1 > uidSize ||
      !obj["pd"].is<JsonArrayConst>()) {
    return false;
  }
  ClientPanel panel;
  if (!readClient(obj["pd"].as<JsonArrayConst>(), &panel) || empty(panel)) {
    return false;
  }
  memcpy(uid, id, strlen(id) + 1);
  *out = panel;
  return true;
}

// The server's file of lines from writeClientLine(), read a line at a time from `fp` into `buf`
// (CLIENT_LINE_MAX + 1 characters hold the longest line with its newline): take(uid, panel) for
// each line that is one. A line longer than `buf` is passed over whole. The number of lines that
// were not one, empty lines aside.
//
// `whole`, when given, is false when the file was not read to its end (a read error), or when a
// line could not be read for lack of memory. Such a line is not counted as one that is not a
// line: it may be a good one. Whoever would write the file again from what was taken has to
// read it again first, or the lines that were not read are lost.
template <typename Take>
inline unsigned readClientLines(FILE *fp, char *buf, size_t bufSize, Take take, bool *whole = nullptr) {
  unsigned refused = 0;
  bool unread = bufSize <= 1;  // a line that there was no memory to read, or nothing read at all
  bool skipping = false;       // in the rest of a line longer than `buf`
  while (bufSize > 1 && fgets(buf, (int)bufSize, fp) != nullptr) {
    const size_t len = strlen(buf);
    const bool ends = len > 0 && buf[len - 1] == '\n';
    if (skipping || (!ends && len + 1 >= bufSize)) {
      if (!skipping) {
        ++refused;
      }
      skipping = !ends;
      continue;
    }
    char uid[CLIENT_ID_MAX + 1];
    ClientPanel panel;
    bool noMemory = false;
    if (readClientLine(buf, uid, sizeof(uid), &panel, &noMemory)) {
      take((const char *)uid, (const ClientPanel &)panel);
    } else if (noMemory) {
      unread = true;
    } else if (len > (ends ? 1u : 0u)) {
      ++refused;
    }
  }
  if (whole != nullptr) {
    *whole = !unread && ferror(fp) == 0;
  }
  return refused;
}

// ---------------------------------------------------------------------------------------------
// What arrives while the server's file is still to be read
// ---------------------------------------------------------------------------------------------

// What a note of a client brings of its panel when it arrives at the server: the day of a daily
// report with what the report says of the alarm, or what an alarm note says.
static const uint8_t ARRIVAL_DAY = 1;   // `day`, and `hours` without sun as its report says them
static const uint8_t ARRIVAL_SAID = 2;  // an alarm note of the time `day.end`: `hours` without sun

struct Arrival {
  char uid[CLIENT_ID_MAX + 1];  // the client
  DayMark day;
  uint16_t hours;  // 0: the alarm is off
  uint8_t kind;    // ARRIVAL_...
};

// Fills *arrival. False, and nothing filled, for an id that is none or longer than CLIENT_ID_MAX.
inline bool arrivalOf(const char *uid, uint8_t kind, const DayMark &day, uint16_t hours, Arrival *arrival) {
  if (uid == nullptr || uid[0] == '\0' || strlen(uid) > CLIENT_ID_MAX) {
    return false;
  }
  memset(arrival, 0, sizeof(*arrival));
  memcpy(arrival->uid, uid, strlen(uid));
  arrival->day = day;
  arrival->hours = hours;
  arrival->kind = kind;
  return true;
}

// An arrival, into its client's panel: the day by addDay(), with its `changes`, or what was said
// by say(). False when nothing of it is kept: a day older than all the days held, something said
// before what is held, or an arrival of no kind.
inline bool takeArrival(const Arrival &arrival, ClientPanel *panel, uint8_t *changes) {
  *changes = 0;
  if (arrival.kind == ARRIVAL_DAY) {
    return panel->addDay(arrival.day, arrival.hours, changes);
  }
  if (arrival.kind == ARRIVAL_SAID) {
    return panel->say(arrival.day.end, arrival.hours);
  }
  return false;
}

// The arrivals that wait for the server's file of panel days, in the order they arrived: for a
// start at which the file could not be read at once. What an arrival does depends on what the
// panel holds when it is taken. A day taken into a panel with nothing in it is the newest
// there; on top of the file's days the same day may be one that came late, or one that is held
// already, which says nothing of the alarm and begins or ends nothing. And what two arrivals do
// depends on their order: a day that came late is not looked at for the dropping out, and of two
// things said of the alarm for the same minute the one that arrived last stands. Two panels put
// together afterwards cannot give that back. So until the file is read or given up nothing is
// taken: the arrivals wait here, and are then taken in their order (takeArrival()). Each then
// finds the panel as it would have found it at a server that had read the file at its start,
// and leaves it so. When the server tells what a day began is another matter, and its own.
//
// ARRIVALS_MAX of them wait at the most. One more has the oldest give way: its day is then
// missing from its client's days, as that of a report lost on the way is, and what its alarm
// note said is said again by the client's next daily report.
// Zeroed it is empty, and it has no constructor (see Strip).
static const uint8_t ARRIVALS_MAX = 40;

class Arrivals {
 public:
  void clear() {
    count_ = 0;
    dropped_ = 0;
  }
  uint8_t size() const { return count_; }
  const Arrival &at(uint8_t i) const { return held_[i]; }
  // How many gave way to a newer one since clear() (capped at 0xFFFF).
  uint16_t dropped() const { return dropped_; }

  // Puts an arrival last. True when the oldest had to give way to it.
  bool add(const Arrival &arrival) {
    const bool full = count_ == ARRIVALS_MAX;
    if (full) {
      memmove(&held_[0], &held_[1], (size_t)(ARRIVALS_MAX - 1) * sizeof(Arrival));
      --count_;
      if (dropped_ < 0xFFFF) {
        ++dropped_;
      }
    }
    held_[count_++] = arrival;
    return full;
  }

  // The arrivals of a client go, the others keep their order: for a client that is removed, whose
  // panel they would bring back. How many there were.
  uint8_t forget(const char *uid) {
    if (uid == nullptr) {
      return 0;
    }
    uint8_t kept = 0;
    for (uint8_t i = 0; i < count_; ++i) {
      if (strcmp(held_[i].uid, uid) == 0) {
        continue;
      }
      if (kept != i) {
        held_[kept] = held_[i];
      }
      ++kept;
    }
    const uint8_t gone = (uint8_t)(count_ - kept);
    count_ = kept;
    return gone;
  }

 private:
  Arrival held_[ARRIVALS_MAX];
  uint16_t dropped_;
  uint8_t count_;
};

// A client's panel for the server's site page, which makes a badge of it:
//   st     statusName()
//   at     when the server last heard of the panel: the end of the newest day, or what the
//          client last said of its alarm if that is later (UTC seconds)
//   h      hours without steady sun, while the client's alarm is on
//   sun    minutes of sun in the newest day, per 24 hours covered (when the day is judged)
//   v, w   the newest day's highest panel voltage and best power
//   usual  the minutes of sun a day that are usual for this panel, once there are days enough
// Nothing is written for a panel with nothing in it (false).
inline bool writeStatus(const ClientPanel &panel, JsonObject out) {
  if (empty(panel)) {
    return false;
  }
  out["st"] = statusName(panel.status());
  out["at"] = lastHeard(panel);
  if (panel.darkHours > 0) {
    out["h"] = panel.darkHours;
  }
  const DayMark *newest = panel.strip.newest();
  if (newest != nullptr) {
    if (judged(*newest)) {
      out["sun"] = sunPerDay(*newest);
    }
    out["v"] = (double)newest->maxVTenths / 10.0;
    out["w"] = (double)newest->bestWTenths / 10.0;
  }
  const uint16_t usual = panel.usualSunMin > 0 ? panel.usualSunMin : panel.strip.usualSunMin();
  if (usual > 0) {
    out["usual"] = usual;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// The server's words
// ---------------------------------------------------------------------------------------------

// A text message holds this many characters with its terminating zero (the server's buffer).
static const size_t SMS_TEXT_MAX = 160;
// The longest texts of describeAttention() and describeDropAlert(), with their terminating zero,
// for a site name of up to 63 characters (testAttentionTexts()): 80 and 308 characters.
static const size_t ATTENTION_TEXT_MAX = 128;
static const size_t DROP_ALERT_TEXT_MAX = 320;
// A panel input that stays under this is taken to have nothing behind it.
static const float OPEN_INPUT_V = 3.0f;

// What a solar alarm note says of the panel (writeAlert()).
struct Alert {
  bool dark;          // "panel_dark"; false for "panel_ok"
  uint16_t hours;     // without steady sun
  float panelMaxV;    // the panel's highest voltage over the day before (dark only)
  uint16_t sunMin;    // minutes of sun in that day, in short runs (dark only)
};

// True when `alert` (the note's "alert") is one of the panel's.
inline bool isPanelAlert(const char *alert) {
  return alert != nullptr && (strcmp(alert, ALERT_DARK) == 0 || strcmp(alert, ALERT_OK) == 0);
}

// False when the note is not a panel alarm this version reads.
inline bool readAlert(JsonObjectConst in, Alert *alert) {
  const char *name = in["alert"] | "";
  if (!isPanelAlert(name) || !in["h"].is<uint16_t>()) {
    return false;
  }
  memset(alert, 0, sizeof(*alert));
  alert->dark = strcmp(name, ALERT_DARK) == 0;
  alert->hours = in["h"].as<uint16_t>();
  if (alert->dark) {
    if (!plausibleVolts(in["avMax"])) {
      return false;
    }
    alert->panelMaxV = in["avMax"].as<float>();
    if (!in["sunM"].isNull()) {
      if (!in["sunM"].is<uint16_t>()) {
        return false;
      }
      alert->sunMin = in["sunM"].as<uint16_t>();
    }
  }
  return true;
}

// Whether snprintf() wrote all of its text into a buffer of `size`.
inline bool fits(int written, size_t size) { return written >= 0 && (size_t)written < size; }

// The text message and email for a panel alarm, with the battery and panel voltage the note
// carries ("bv", "av"). `panelVolts` is not a number for a note without "av", and the text then
// goes without it. With SMS_TEXT_MAX characters it has room for its advice for a site name
// of up to 31 characters (the longest there is), up to 999 hours and voltages under 100 V;
// beyond that the longer wording gives way to a shorter one, so that it always fits. In plain
// ASCII, so that a text message holds all 160 of them.
inline void describeAlert(const Alert &alert, const char *site, float batteryVolts, float panelVolts, char *out,
                          size_t size) {
  if (size == 0) {
    return;
  }
  const unsigned hours = alert.hours;
  int written = -1;
  if (!alert.dark) {
    if (isfinite(panelVolts)) {
      written = snprintf(out, size, "%s: sun on the solar panel again after %u h (panel %.1fV, battery %.1fV).",
                         site, hours, (double)panelVolts, (double)batteryVolts);
    } else {
      written = snprintf(out, size, "%s: sun on the solar panel again after %u h (battery %.1fV).", site, hours,
                         (double)batteryVolts);
    }
    if (!fits(written, size)) {
      written = snprintf(out, size, "%s: sun on the solar panel again", site);
    }
  } else if (alert.sunMin > 0) {
    written = snprintf(out, size,
                       "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV). "
                       "Look for a loose or corroded connection.",
                       site, hours, (unsigned)alert.sunMin, (double)batteryVolts);
  } else if (alert.panelMaxV < OPEN_INPUT_V) {
    written = snprintf(out, size,
                       "%s: no sun on the solar panel for %u h: it read %.1fV at most (battery %.1fV). "
                       "Check for snow, then its fuse, breaker and cable.",
                       site, hours, (double)alert.panelMaxV, (double)batteryVolts);
  } else {
    written = snprintf(out, size,
                       "%s: no sun on the solar panel for %u h: it read %.1fV at most (battery %.1fV). "
                       "Part of it may have failed, or snow covers it.",
                       site, hours, (double)alert.panelMaxV, (double)batteryVolts);
  }
  if (alert.dark && !fits(written, size)) {
    written = snprintf(out, size, "%s: no sun on the solar panel for %u h (%.1fV at most, battery %.1fV)", site, hours,
                       (double)alert.panelMaxV, (double)batteryVolts);
  }
  if (!fits(written, size)) {
    snprintf(out, size, "Solar panel: %s", alert.dark ? "no sun" : "sun again");
  }
}

// Hours with one decimal, from minutes: 266 gives 4 and 4 (4.4 h).
inline unsigned hoursTenths(uint16_t minutes) { return ((unsigned)minutes * 10U + 30U) / 60U; }

// What the panel's days say that needs a look, for the daily email and the site page. False, and
// an empty text, when nothing does.
inline bool describeAttention(const ClientPanel &panel, char *out, size_t size) {
  if (size == 0) {
    return false;
  }
  out[0] = '\0';
  const DayMark *newest = panel.strip.newest();
  switch (panel.status()) {
    case STATUS_NO_SUN:
      snprintf(out, size, "no sun on the solar panel for %u h", (unsigned)panel.darkHours);
      return true;
    case STATUS_DARK_DAY:
      snprintf(out, size, "no sun on the solar panel in the last day (it read %u.%u V at most)",
               (unsigned)(newest->maxVTenths / 10U), (unsigned)(newest->maxVTenths % 10U));
      return true;
    case STATUS_DROPPING: {
      const unsigned usual = hoursTenths(panel.usualSunMin);
      if (judged(*newest)) {
        const unsigned last = hoursTenths(sunPerDay(*newest));
        snprintf(out, size, "the solar panel drops out: sun on it for %u.%u h in the last day, %u.%u h is usual",
                 last / 10U, last % 10U, usual / 10U, usual % 10U);
      } else {
        snprintf(out, size, "the solar panel drops out: %u.%u h of sun a day is usual", usual / 10U, usual % 10U);
      }
      return true;
    }
    default:
      return false;
  }
}

// The email alert when a panel begins to drop out (CHANGE_DROP_BEGAN, owed as OWED_DROP). It
// gives the newest day's sun only when that day was judged, as describeAttention() does: the
// newest day need not be one of the short ones. A day that the client's polls covered too little
// of can begin the dropping out (after a short day that arrived late), and one can arrive while
// the alert is still owed.
inline void describeDropAlert(const ClientPanel &panel, const char *site, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  const unsigned usual = hoursTenths(panel.usualSunMin);
  const DayMark *newest = panel.strip.newest();
  char lastDay[32];  // 25 characters at most
  lastDay[0] = '\0';
  if (newest != nullptr && judged(*newest)) {
    const unsigned last = hoursTenths(sunPerDay(*newest));
    snprintf(lastDay, sizeof(lastDay), " (%u.%u h in the last day)", last / 10U, last % 10U);
  }
  const int written = snprintf(out, size,
                               "%s: the solar panel is dropping out. On 2 of the last 3 days it showed sun for less than "
                               "%u%% of the usual %u.%u h a day%s. Cloud alone should not do this: "
                               "look for a loose or corroded connection, a failing panel or new shade.",
                               site, (unsigned)DROP_PERCENT, usual / 10U, usual % 10U, lastDay);
  if (!fits(written, size)) {
    snprintf(out, size, "%s: the solar panel is dropping out", site);
  }
}

}  // namespace panelday

#endif  // TANKALARM_PANEL_DAY_H
