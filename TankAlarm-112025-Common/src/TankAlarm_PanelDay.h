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
 *     A day begins at the daily report that ends the day before: the first poll after that
 *     report stands in the new day only for the time since the report. A poll stands for the
 *     time before it (below), so the time from the last poll before a report to the report is
 *     read only by the poll after the report, when the day it belongs to has gone out without
 *     it: that time is in neither day. The time without steady sun counts all of it.
 *   - the time without steady sun. Steady sun is SUN_BACK_SEC of polls with sun in a row, within
 *     one day; until then the time counts as dark, so that one stray reading does not hide a dead
 *     panel. Only time covered by polls counts: the hours the client was off, or its RS-485 link
 *     was down, are not known and not counted. A poll stands for the time since the poll before
 *     it, and for none when that is longer than a few polls that failed leave between two
 *     (STEP_CAP_MS): a link that brings a poll now and then covers no time, and cannot show
 *     steady sun either. Nor does the first poll after the client stopped polling, or started
 *     its solar reader again, stand for any time, however soon it comes (pollsStopped()): what
 *     the panel did meanwhile was not read. Nor does the first good poll after the polls failed
 *     for more than 24.8 days (WRAP_GUARD_MS): the clock of the polls starts over every 49.7
 *     days, and could make it look minutes after the last. After DARK_ALERT_SEC (26 hours: the
 *     longest night in the lower 48 states is under 16) the client sends a solar alarm,
 *     "panel_dark", again every DARK_REPEAT_SEC while it lasts, and "panel_ok" when steady sun is
 *     back.
 *
 * What the alarm cannot tell apart: a dead panel, an open fuse, breaker or cable, and a panel
 * under snow all show no sun. Its text says what the panel's input read, which narrows it down:
 * close to 0 V is an open circuit or a covered panel, some volts below the battery suggest a
 * panel that has lost part of its cells, and short bursts of sun suggest a loose connection.
 * Sun at a poll of the time that the text is about is told as a burst, of a minute at the least
 * (sunMinutesOf()): the text says "no sun", and that part of the panel may have failed, only
 * when no poll of that time showed sun. That time begins DARK_SETTLE_SEC into the time without
 * steady sun, or with the alarm before: sun in the first two hours is taken for the day's last
 * light, and is not in the text. (An alarm that the client could not tell, for lack of memory,
 * is joined by the next one that falls due, and the text is then of the time of both. It stays
 * the alarm it is: the first one is never left out as a repeat may be.)
 *
 * On the server (ClientPanel), fed the day each daily report carries:
 *
 *   - the last STRIP_DAYS days of each client (Strip): 12 bytes a day, 14 days.
 *   - a day without sun (DARK_DAY_SUN_MIN), for the daily email and the site page, in case the
 *     client's alarm did not arrive.
 *   - a panel that drops out: on 2 of the last 3 days that were judged, of those that ended in
 *     the 60 hours up to the newest (DROP_WINDOW_SEC), it showed sun for less than DROP_PERCENT
 *     of what is usual for it (the median of the days kept that ended in the two weeks up to the
 *     newest: a day from before a client was away for longer is of another season, and says
 *     nothing of what is usual now). A day in those 60 hours that was not judged is neither
 *     short nor good, and lets no older day in: then both of the others must be short, and the
 *     alert can come a day later than the last 3 days that were judged would give it, or, while
 *     no two days that were judged end within 60 hours of each other, not at all. There is a
 *     usual figure only with DROP_MIN_DAYS such days that were judged and had DARK_DAY_SUN_MIN
 *     of sun or more, and a median of DROP_MIN_USUAL_MIN or more: until then nothing is
 *     compared. So the rule tells of a change, not of a panel that was never better: one that
 *     drops out from the first days the server hears of it (or from the first days after its
 *     client was away for more than two weeks) has its short days become the usual ones, and
 *     nothing is said of it. Three good days before the short ones are enough when the short
 *     days still have DARK_DAY_SUN_MIN of sun: they then make up the five. Short days with less
 *     do not count toward the five, so after fewer than five good days nothing is said of such a
 *     panel either: only the daily email's line and the badge tell of it. The client's alarm
 *     tells of a panel without steady sun whatever came before.
 *     A day with too little sun for any of it to have been steady is not one of the two: such
 *     days are the client's alarm's to report (noSteadySun(), which also says when the alarm
 *     does not reach one). Once the dropping out is said it stays said, against the same usual
 *     figure, until 2 of the last 3 days (as above) are good again: otherwise two weeks of short
 *     days would become the usual ones. That holds through a silence of the client too, however
 *     long: a panel that was dropping out when its client went quiet is not taken to be well
 *     when the client is back. (After months the figure is that of another season, and the days
 *     of a darker one may not reach it: the dropping out then stays said until they do.) Cloud
 *     does not do this (a panel under heavy overcast still shows sun by the test above); a loose
 *     or corroded connection, a failing panel or new shade does. A day whose report arrives late
 *     is looked at as a new one is: with it held, the last 3 days may begin or end the dropping
 *     out. A report that arrives a second time is not looked at again. The email that tells of a
 *     dropping out can go out days after it began (the Notecard did not take it): it tells of
 *     the last 3 days only while 2 of them are short, and else of the earlier days that began
 *     it.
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

// What a voltage, a charge current or a power may be here; anything else in a file or a note is
// not taken.
static const float VOLTS_MAX = 200.0f;
static const float AMPS_MAX = 200.0f;
static const float WATTS_MAX = 20000.0f;

inline uint32_t addCapped(uint32_t a, uint32_t b) { return b > 0xFFFFFFFFUL - a ? 0xFFFFFFFFUL : a + b; }
inline uint16_t capped16(uint32_t value) { return value > 0xFFFFUL ? (uint16_t)0xFFFF : (uint16_t)value; }
inline uint32_t minutesOf(uint32_t sec) { return sec / 60UL + (sec % 60UL >= 30UL ? 1UL : 0UL); }
// Minutes of sun: the same, and one at the least for any sun at all. So the second that
// Watch::addPoll() counts for a poll with sun that stands for no time is told: a day, and the
// time that an alarm's text is about (Change), is told as one without sun only when no poll of
// it showed any. Two cases aside, both a day's: a poll with sun before the day has covered any
// time is not counted, and a day that polls covered for under half a minute has no minutes at
// all in its report (writeDay()).
inline uint32_t sunMinutesOf(uint32_t sunSec) {
  const uint32_t minutes = minutesOf(sunSec);
  return (sunSec > 0 && minutes == 0) ? 1UL : minutes;
}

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

// One poll stands for the time since the poll before, when that is no longer than this, or than
// three and a half times the time from one poll to the next when that is longer
// (Watch::setPollInterval()). Polls come a little further apart than they are due, so that
// leaves room for two that failed between two that succeeded, however far apart the client
// takes them: the solar reader tries a poll once, not three times, after one that failed, so a
// second failure in a row is the likely one. In CRITICAL_HIBERNATE, where the client's loop
// sleeps 5 minutes between passes, that is 17.5 minutes at the least; polls a minute apart have
// the 15 minutes, in which thirteen may fail. (The client tells the watch what its settings
// give, or how far apart its last three tries at a poll really came where that is more, an
// hour at the most. So the time of two polls that failed between two that succeeded is within
// what the watch allows in any power state, around a change of state, and where a pass of the
// client's loop takes long, up to three and a half hours. See panelPollSpacingMs() in the
// client's sketch.)
// A poll that comes later than that stands for no time, as the first one after a start does: the
// link was down, or the client off, and what the panel did meanwhile is not known. (Sun at such a
// poll still counts as a second of sun, see Watch::addPoll().) Were such a
// poll given the longest step instead, a link that brings one poll in sixteen would make 22.5
// covered hours of a day, all of them without steady sun, since each of its polls also starts a
// run of sun over: the alarm of a panel that nobody watched.
static const uint32_t STEP_CAP_MS = 900000UL;
// The watch has the time of each poll as the client's millis() gives it, which starts over every
// 49.7 days. A poll 49.7 days and 11 minutes after the last one that counted then looks 11
// minutes after it, and would stand for those minutes. Where that last poll had sun and no daily
// report ended the day since (the client sends none in CRITICAL_HIBERNATE, in which it still
// polls), its run of sun would still be on, and one poll with sun would make it steady sun: it
// would end the time without it, and send "panel_ok". So the client tells the watch of every try
// at a poll that failed (Watch::tried()), as the watch tells itself of a poll that it passes
// over: once the last poll that counted is further back than this, and than a poll may stand
// for, it is let go, and the next poll comes after a gap, as the first one after a start does.
// Until then a try changes nothing. This is half of the 49.7 days, and the tries come far more
// often than the other half: polls cannot be set further apart than 65,535 seconds, about 18
// hours. Nor does it take any time from a poll that the clock has not started over for: no poll
// of the client stands for more than 3 days (three and a half times the spacing that it tells
// the watch, Watch::setPollInterval()), so one that came this long after the last stood for none.
static const uint32_t WRAP_GUARD_MS = 0x80000000UL;
// This long without steady sun is the alarm, ...
static const uint32_t DARK_ALERT_SEC = 26UL * 3600UL;
// ... which is said again this long after, while it lasts.
static const uint32_t DARK_REPEAT_SEC = 24UL * 3600UL;
// Steady sun: sun at every poll for this long, counted from the first of them, within one day
// (Watch::finishDay()). One poll with sun is never steady sun, however long ago the poll before
// it was.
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
  uint32_t sunSec;   // ... with sun on the panel (a second for a poll with sun that stands for no time)
  float panelMaxV;   // the highest panel voltage of any poll
  float bestW;       // the highest battery voltage x charge current of any poll
};

// A day with nothing in it: no time, and no reading of a poll that stood for none.
inline bool empty(const Day &day) {
  return day.seenSec == 0 && day.sunSec == 0 && day.panelMaxV == 0.0f && day.bestW == 0.0f;
}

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
  // since the event before, or since that one was told where it was told late: Watch::said()):
  float panelMaxV;   // the panel's highest voltage, of the polls that read it
  bool voltsRead;    // a poll of that time read the panel's voltage. Without one (each poll read the
                     // charge current alone), panelMaxV is 0 and no reading: writeAlert() leaves it
                     // out, and the server's text names no voltage
  uint32_t sunSec;   // the time with sun on it, in runs too short to be steady (a second for a
                     // poll with sun that stands for no time)
  // For EVENT_BACK: what the poll that brought the sun back read, with not a number for a
  // reading that it did not take (Sample), and for all three where the return was read from a
  // flash copy of the version before, which kept none. Its note gives these however late it is
  // made, or with none kept the battery's voltage of the poll at which it is made
  // (readingsToTell()).
  Sample back;
};

// What the watch keeps over a restart of the client.
struct State {
  Day day;
  uint32_t darkSec;        // without steady sun
  uint32_t sinceAlertSec;  // since EVENT_DARK or the last EVENT_STILL_DARK
  uint32_t windowSunSec;   // Change::sunSec so far
  float windowMaxV;        // Change::panelMaxV so far
  bool windowVoltsRead;    // Change::voltsRead so far
  bool alert;              // EVENT_DARK was given, and EVENT_BACK not yet
  Change owed;             // the event that is still to be told (Watch::owed()); EVENT_NONE: none
};

class Watch {
 public:
  Watch()
      : sunRunSec_(0), inRun_(false), sunAtLastPoll_(false), lastTryEmpty_(false), havePrev_(false), prevMs_(0),
        remainderMs_(0), stepCapMs_(STEP_CAP_MS), dayBeganMs_(0), dayBeganAfterPoll_(false) {
    memset(&state_, 0, sizeof(state_));
  }

  // The time from one poll to the next as the client takes them now, which may be an hour: a poll
  // then stands for up to three and a half times that (see STEP_CAP_MS). It is the time between
  // the polls, not the interval they are set to, where the two differ: a client that looks only
  // every 5 minutes whether a poll is due takes polls set to a minute 5 minutes apart, and one
  // whose pass takes a quarter of an hour takes them that far apart (the client measures how far
  // apart its tries came, panelPollSpacingMs() in its sketch).
  // It is what holds at the poll: when the client sets its polls further apart, the time since
  // the poll before would be judged by the new spacing, and hours of polls that failed could
  // count once the polls are set to an hour. So the client says pollsStopped() with that change.
  void setPollInterval(uint32_t intervalMs) {
    const uint64_t longest = (uint64_t)intervalMs * 7 / 2;
    stepCapMs_ =
        longest <= STEP_CAP_MS ? STEP_CAP_MS : (longest > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (uint32_t)longest);
  }

  // After each poll that succeeded. The first poll after a start stands for no time, and neither
  // does the first one after the polls were stopped (pollsStopped()), nor one that comes later
  // after the poll before it than a poll may stand for. A sample whose battery voltage is not a
  // number, or that has neither a panel voltage nor a charge current (Sample), is passed over, as
  // a poll that failed is (tried()). One that lacks only the panel voltage or only the charge
  // current counts, with what it has: its time is covered, and it shows sun when the reading it
  // has shows it. An event that this gives is owed until said() (a repeat joins an alarm that is
  // still owed: see owed()).
  // The first poll after a daily report (finishDay()) stands in the new day only for the time
  // since the report: the time before it was the day's that ended, which went out without it.
  // The time without steady sun takes the whole of its time, as at any poll.
  Change addPoll(uint32_t nowMs, const Sample &s) {
    Change change;
    change.event = EVENT_NONE;
    change.darkSec = state_.darkSec;
    change.panelMaxV = 0.0f;
    change.voltsRead = false;
    change.sunSec = 0;
    change.back.batteryVolts = NAN;
    change.back.panelVolts = NAN;
    change.back.chargeAmps = NAN;
    const bool haveVolts = isfinite(s.panelVolts);
    const bool haveAmps = isfinite(s.chargeAmps);
    if (!isfinite(s.batteryVolts) || (!haveVolts && !haveAmps)) {
      tried(nowMs);
      return change;
    }
    uint32_t stepMs = (uint32_t)(nowMs - prevMs_);
    // A gap: no poll before this one (since the start, or since the polls were stopped), or none
    // for longer than a poll may stand for. The poll after it stands for no time: its readings
    // count, and the time before it is not known. What was left over of a second before the gap
    // belongs to that time, and goes with it.
    const bool gap = !havePrev_ || stepMs > stepCapMs_;
    // A daily report came since the poll before (finishDay()): what of the time came before the
    // report is not the new day's. (A report whose time is not between the two polls changes
    // nothing here. The client makes one so only where its flash copy reads after a daily report,
    // just after restore(): the poll after it is then the first after a start, a gap.)
    uint32_t beforeDayMs = 0;
    if (dayBeganAfterPoll_ && !gap) {
      const uint32_t reportMs = (uint32_t)(dayBeganMs_ - prevMs_);
      if (reportMs <= stepMs) {
        beforeDayMs = reportMs;
      }
    }
    dayBeganAfterPoll_ = false;
    if (gap) {
      stepMs = 0;
      remainderMs_ = 0;
    }
    havePrev_ = true;
    prevMs_ = nowMs;
    // Whole seconds, with what is left over carried to the next poll: polls a little over a
    // minute apart would otherwise lose minutes a day.
    const uint64_t totalMs = (uint64_t)stepMs + remainderMs_;
    const uint32_t sec = (uint32_t)(totalMs / 1000U);
    // The day's seconds: those of `sec` that end after the report. What was left over before
    // this poll came before the report, so the seconds up to the report are counted with it.
    const uint32_t daySec = sec - (uint32_t)(((uint64_t)beforeDayMs + remainderMs_) / 1000U);
    remainderMs_ = (uint32_t)(totalMs % 1000U);

    // A reading that was not taken is never the highest, never sun, and gives no power, and
    // neither does one below zero.
    const float panelV = haveVolts ? s.panelVolts : 0.0f;
    const float amps = haveAmps ? s.chargeAmps : 0.0f;
    const float watts = (s.batteryVolts > 0.0f && amps > 0.0f) ? s.batteryVolts * amps : 0.0f;
    const bool sun = sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps);

    // Sun at a poll is a second of sun at the least, also at a poll that stands for no time: so
    // that a day, or an alarm's day, in which a poll showed sun is not told as one without any
    // (sunMinutesOf()). Never more sun than time, which the flash copy's reader goes by: so
    // the second is not counted while all the time so far had sun. That leaves a day whose
    // polls showed sun told as one without in two cases: a poll with sun before the day has
    // covered any time that no other poll with sun follows, and a day that polls covered for
    // under half a minute, whose report has no minutes at all (writeDay()).
    const uint32_t sunStepSec = sec > 0 ? sec : 1UL;
    // ... and in the day, of the time that is the day's (above): its readings are the day's.
    const uint32_t daySunSec = daySec > 0 ? daySec : 1UL;

    Day &day = state_.day;
    if (panelV > day.panelMaxV) day.panelMaxV = panelV;
    if (watts > day.bestW) day.bestW = watts;
    day.seenSec = addCapped(day.seenSec, daySec);
    if (sun) {
      day.sunSec = addCapped(day.sunSec, daySunSec);
      if (day.sunSec > day.seenSec) day.sunSec = day.seenSec;
      // A run of sun is as long as the time from its first poll to this one. Its first poll adds
      // nothing to it, whatever time that poll stands for, and a poll after a gap starts the run
      // over: one reading with sun after the link was down, or between polls that come far
      // apart, must not pass for steady sun.
      sunRunSec_ = (inRun_ && !gap) ? addCapped(sunRunSec_, sec) : 0;
    }
    inRun_ = sun;
    sunAtLastPoll_ = sun;
    lastTryEmpty_ = false;

    if (sun && sunRunSec_ >= SUN_BACK_SEC) {
      // Steady sun.
      if (state_.alert) {
        change.event = EVENT_BACK;
        change.darkSec = addCapped(state_.darkSec, sec);
        change.back = s;
        state_.owed = change;
      } else {
        change.darkSec = 0;
      }
      state_.darkSec = 0;
      state_.sinceAlertSec = 0;
      state_.windowSunSec = 0;
      state_.windowMaxV = 0.0f;
      state_.windowVoltsRead = false;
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
      if (haveVolts) state_.windowVoltsRead = true;
      if (sun) {
        // Of a poll that stands for time from before DARK_SETTLE_SEC in and from after, only the
        // time after: the time before is the day's last light, and its sun is not the alarm's
        // (a poll from 1 h 10 min to 2 h 10 min is 10 minutes of sun, not 60). A second at the
        // least, as for any poll with sun, also at one that ends at the mark. With the alarm on,
        // all of the time is the alarm's.
        const uint32_t afterMark = state_.darkSec - DARK_SETTLE_SEC;
        uint32_t windowSec = sunStepSec;
        if (!state_.alert && sec > afterMark) {
          windowSec = afterMark > 0 ? afterMark : 1UL;
        }
        state_.windowSunSec = addCapped(state_.windowSunSec, windowSec);
        if (state_.windowSunSec > state_.darkSec) state_.windowSunSec = state_.darkSec;
      }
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
    change.voltsRead = state_.windowVoltsRead;
    change.sunSec = state_.windowSunSec;
    state_.sinceAlertSec = 0;
    state_.windowSunSec = 0;
    state_.windowMaxV = 0.0f;
    state_.windowVoltsRead = false;
    if (change.event == EVENT_STILL_DARK &&
        (state_.owed.event == EVENT_DARK || state_.owed.event == EVENT_STILL_DARK)) {
      // A repeat falls due while the alarm before it, or the repeat before it, is still to be
      // told. The two are told as one: what is owed stays the event it is, with the hours of
      // this poll and the figures of both, which are those of all the time since the last alarm
      // that was told, up to this poll (owedNow() adds the time from here to the telling). So
      // an alarm that was never told is not made a repeat: a repeat may be left out (the client
      // leaves them out in CRITICAL_HIBERNATE), and that must not leave out the only word there
      // is of the alarm. And sun in bursts that it had to tell of is not lost behind a later
      // day without any, whose text would say "no sun" of the whole time.
      state_.owed.darkSec = change.darkSec;
      if (change.panelMaxV > state_.owed.panelMaxV) state_.owed.panelMaxV = change.panelMaxV;
      if (change.voltsRead) state_.owed.voltsRead = true;
      state_.owed.sunSec = addCapped(state_.owed.sunSec, change.sunSec);
      if (state_.owed.sunSec > state_.owed.darkSec) state_.owed.sunSec = state_.owed.darkSec;
    } else {
      state_.owed = change;
    }
    return change;
  }

  // Ends the day at a daily report, made at `nowMs` (by the clock that addPoll() is given), and
  // starts the next one there: the first poll after it stands in the new day only for the time
  // since the report (addPoll()). The time without steady sun runs on. A run of sun does not: it
  // starts over with the day, so that steady sun is SUN_BACK_SEC of sun within one day, and
  // never some minutes at the end of one and the rest in the next. The server goes by that
  // (noSteadySun()): a day with fewer minutes of sun than that in it had no steady sun, and all
  // the time that polls covered of it was time without.
  Day finishDay(uint32_t nowMs) {
    const Day day = state_.day;
    memset(&state_.day, 0, sizeof(state_.day));
    inRun_ = false;
    dayBeganMs_ = nowMs;
    dayBeganAfterPoll_ = true;
    return day;
  }

  const Day &today() const { return state_.day; }
  const State &state() const { return state_; }
  bool alert() const { return state_.alert; }
  uint32_t darkSec() const { return state_.darkSec; }

  // The event that is still to be told: the last one addPoll() gave, until said(). It is part of
  // the flash copy, so that a restart between an event and its alarm does not lose the alarm.
  // A newer event takes the place of one that was never told, as what the panel does now is
  // what has to be said: the sun's return that of an alarm or a repeat, and a new alarm that of
  // a return. A repeat does not: it joins an alarm or a repeat that is still owed, which stays
  // the event it is and tells of the time of both (addPoll()). EVENT_NONE when nothing is owed.
  const Change &owed() const { return state_.owed; }
  // What is owed, as it is told now: an alarm or a repeat tells of all the time until its
  // telling, and not of the time until the poll at which it fell due. A note that could not be
  // made then (the client had no memory for it) is made hours later, and carries the time of
  // its making. The server holds its hours against what a daily report said of the alarm in
  // between, and takes the later word (ClientPanel::say()): with the hours of the event its
  // count would go back, and the text would give fewer hours than there have been. So the hours
  // are those that the time without steady sun has reached by now. The highest voltage and the
  // sun in bursts are those of the same time: what is owed, and what the panel has shown since
  // the event. A text that named the hours of now with the figures of the event alone would say
  // "no sun" of hours in which the panel showed some. The sun's return is told as it is: its
  // hours are those of the time that it ended, and its readings those of the poll that brought
  // it back (Change::back).
  //
  // An alarm or a repeat is not told while the sun is on, which is while the last poll that
  // counted showed sun: this gives EVENT_NONE then, and the event stays owed. It falls due at a
  // poll without sun only (addPoll()), so this holds back one that is told late, and for the
  // reason that addPoll() says nothing during a run of sun: the run may yet turn steady, and
  // then the sun's return is what there is to say, and takes the alarm's place (owed()). Told
  // in the run, the alarm would count the run's sun so far as sun in bursts: its text would
  // tell of a few minutes of sun in bursts, and of a loose connection, where the sun was coming
  // back, and the return's note would follow it within minutes. When the run breaks off, the
  // next poll without sun tells the alarm, with the run's sun as the burst that it then was.
  // The day's end leaves this as it is (finishDay() starts the run over, and the sun is on all
  // the same); so do polls that are passed over and polls that stop.
  // Nor is an alarm or a repeat told at a try that gave the watch nothing: one that failed
  // (tried()), or a poll that addPoll() passed over, which read neither of the panel's readings
  // or no battery voltage. The panel's state is not known then: after a restart no poll may have
  // read it yet, and an alarm whose note found no memory as it fell due would be told of a time
  // that the try cannot say goes on. The next poll that counts tells it, unless it shows sun.
  // (Before any try since a restart (restore()), this gives what the copy owes.)
  Change owedNow() const {
    Change told = state_.owed;
    if (told.event == EVENT_DARK || told.event == EVENT_STILL_DARK) {
      if (sunAtLastPoll_ || lastTryEmpty_) {
        return Change();
      }
      if (state_.darkSec > told.darkSec) {
        told.darkSec = state_.darkSec;
      }
      if (state_.windowMaxV > told.panelMaxV) {
        told.panelMaxV = state_.windowMaxV;
      }
      if (state_.windowVoltsRead) {
        told.voltsRead = true;
      }
      told.sunSec = addCapped(told.sunSec, state_.windowSunSec);
      if (told.sunSec > told.darkSec) {
        told.sunSec = told.darkSec;
      }
    }
    return told;
  }
  // The owed event was told as owedNow() gives it, or is one that is left out on purpose. With
  // an alarm or a repeat, what the panel has shown since the event is told as well (or left out
  // with it), so it is not kept for the next repeat: that one tells of the time from here on.
  // The repeat still falls due DARK_REPEAT_SEC after the event, however late the telling was.
  // The sun's return leaves it all as it is: what is counted by then belongs to the time
  // without steady sun that began after it.
  void said() {
    if (state_.owed.event == EVENT_DARK || state_.owed.event == EVENT_STILL_DARK) {
      state_.windowSunSec = 0;
      state_.windowMaxV = 0.0f;
      state_.windowVoltsRead = false;
    }
    state_.owed = Change();
  }

  // From the flash copy (readState()). The time of the last poll is not kept: millis() starts
  // over with the client. So the first poll after it stands for no time and, as after any gap,
  // starts a run of sun over: steady sun has to show again. What the last poll showed is not
  // kept either: no poll has shown sun yet, and what is owed is told (owedNow()) at the first
  // poll that counts, unless it shows sun.
  void restore(const State &state) {
    state_ = state;
    havePrev_ = false;
    sunAtLastPoll_ = false;
    lastTryEmpty_ = false;
  }

  // The polls stop, or start over: the charger's monitoring is switched off, its reader is
  // stopped and started again (for new settings, or around a firmware update that then fails),
  // or the polls are set to come at another interval. The time until the next poll is not time
  // that polls covered, however short it is, so that poll stands for no time and starts a run
  // of sun over, as the first one after a start does. Two polls with sun on either side of the
  // stop are then not steady sun, and the time between is not time without it. Everything else
  // stays: the day's figures, the time without steady sun, an alarm that is on, and the event
  // that is owed.
  void pollsStopped() { havePrev_ = false; }

  // A try at a poll that failed, at the time it was made, by the clock that the polls are timed
  // by (addPoll() calls it for a poll that it passes over). Once the last poll that counted is
  // further back than WRAP_GUARD_MS, and than a poll may stand for now (setPollInterval()), it
  // is let go, as pollsStopped() lets it go: the next poll stands for no time and starts a run
  // of sun over, however soon after the last one the clock, which may have started over since,
  // makes it look. Before that, a try changes nothing: a poll stands for the time since the last
  // one that counted, failed tries between or none. Nor does it where no poll has counted since
  // a start or a stop. Everything else stays, as with pollsStopped(), but that an alarm or a
  // repeat that is owed is not told until a poll counts again (owedNow()).
  void tried(uint32_t nowMs) {
    lastTryEmpty_ = true;
    const uint32_t sinceMs = (uint32_t)(nowMs - prevMs_);
    if (havePrev_ && sinceMs > WRAP_GUARD_MS && sinceMs > stepCapMs_) {
      havePrev_ = false;
    }
  }

 private:
  State state_;
  uint32_t sunRunSec_;  // from the first poll of the run of sun that is on, to the latest
  bool inRun_;          // the last poll had sun, in this day: a run is on
  bool sunAtLastPoll_;  // the last poll that counted showed sun, in this day or the one before
                        // (owedNow())
  bool lastTryEmpty_;   // the last try at a poll gave the watch nothing: it failed, or addPoll()
                        // passed it over (owedNow())
  bool havePrev_;
  uint32_t prevMs_;
  uint32_t remainderMs_;
  uint32_t stepCapMs_;
  uint32_t dayBeganMs_;     // the daily report that began the day under way (finishDay())
  bool dayBeganAfterPoll_;  // ... came after the last poll that counted: the next one stands in
                            // this day only for the time since it
};

// Whether a poll ended a long time without steady sun: `before` and `after` are
// Watch::darkSec() around it. The client then writes its flash copy at once, as it does for an
// event, when that copy still holds DARK_SETTLE_SEC or more of the time. While the alarm is
// off, steady sun ends the time without it and there is no event; a copy written before that
// still holds the time, and a restart would bring it back with the sun that ended it
// forgotten: the nights after it would make an alarm of a panel that is well.
// From DARK_SETTLE_SEC on, which a night always is. A shorter time ends many times a day in
// broken weather, and each write wears the flash: one of those that a restart brings back
// makes the alarm of a panel that then does stay dark come that much sooner, and no more. The
// same goes for what the copy holds, which the client keeps track of: a copy with less than
// DARK_SETTLE_SEC of the time in it brings back less than that, and needs no write. So in
// broken weather a break in the cloud is written only when a write before it fell two hours or
// more into the cloud.
inline bool endedLongDark(uint32_t before, uint32_t after) { return after == 0 && before >= DARK_SETTLE_SEC; }

// ---------------------------------------------------------------------------------------------
// The client's JSON
// ---------------------------------------------------------------------------------------------
//
// The day in the daily report, in the solar block as "panel":
//   seen   minutes covered by polls
//   sun    ... with sun on the panel (one at the least when any poll showed sun: sunMinutesOf())
//   vMax   the highest panel voltage, V
//   wMax   the best power, W
//   dark   hours without steady sun, while the alarm for it is on (left out otherwise)
//
// About 55 characters with its key, and 81 at the very most (testSizes()).

inline void writeDay(const Day &day, bool alert, uint32_t darkSec, JsonObject out) {
  const uint32_t seenMin = minutesOf(day.seenSec);
  const uint32_t sunMin = sunMinutesOf(day.sunSec);
  out["seen"] = seenMin;
  out["sun"] = sunMin < seenMin ? sunMin : seenMin;  // never more sun than time (readDay())
  out["vMax"] = tenths(day.panelMaxV < VOLTS_MAX ? day.panelMaxV : VOLTS_MAX);
  out["wMax"] = tenths(day.bestW < WATTS_MAX ? day.bestW : WATTS_MAX);
  if (alert) {
    const uint32_t hours = darkSec / 3600UL;
    out["dark"] = hours > 0xFFFFUL ? 0xFFFFUL : (hours > 0 ? hours : 1UL);
  }
}

// The alarm, in a solar alarm note next to its "bv", "av" and "ic" (readingsToTell(); one that
// the poll did not read is left out: Sample):
//   alert  "panel_dark" (EVENT_DARK, EVENT_STILL_DARK) or "panel_ok" (EVENT_BACK)
//   h      hours without steady sun
//   avMax  the panel's highest voltage over the day before, V      (panel_dark only; 0 when no
//          poll of that day read one)
//   sunM   minutes of sun in that day, in runs too short to count  (panel_dark only, when any:
//          one at the least when a poll of that day showed sun, sunMinutesOf())
// "The day before" is the time since the alarm before was told, or was left out: the client
// leaves a repeat out in its lowest power state, and what that repeat had to tell goes with it
// (Watch::said()). Where the alarm before could not be told, this one tells of the time of both
// (Watch::owed()). An alarm that is told late tells of all the time until its telling, in all
// three (Watch::owedNow()), and the repeat after it of the time since.
static const char *const ALERT_DARK = "panel_dark";
static const char *const ALERT_OK = "panel_ok";

// What the note of `told` gives of the battery, the panel's voltage and the charge current, where
// `lastPoll` is what the poll at which the note is made read. An alarm or a repeat tells of the
// time until now, with what that poll read. The sun's return tells what the poll that brought it
// back read (Change::back): its note may be made polls later, when there was no memory for it
// at first or a restart came between, at a poll that may have no sun, and "sun again" would then
// come with the voltage of a dark panel. A return that the flash copy of an older version owed
// has no readings kept (readState()): its note gives the battery's of now, and neither of the
// other two.
inline Sample readingsToTell(const Change &told, const Sample &lastPoll) {
  if (told.event != EVENT_BACK) {
    return lastPoll;
  }
  if (isfinite(told.back.batteryVolts)) {
    return told.back;
  }
  Sample now;
  now.batteryVolts = lastPoll.batteryVolts;
  now.panelVolts = NAN;
  now.chargeAmps = NAN;
  return now;
}

// False, and nothing written, for a change without an event.
inline bool writeAlert(const Change &change, JsonObject out) {
  if (change.event == EVENT_NONE) {
    return false;
  }
  const uint32_t hours = change.darkSec / 3600UL;
  out["alert"] = change.event == EVENT_BACK ? ALERT_OK : ALERT_DARK;
  out["h"] = hours > 0xFFFFUL ? 0xFFFFUL : hours;
  if (change.event != EVENT_BACK) {
    // The highest voltage only where a poll read one: 0 V would be taken for a reading, and the
    // server would tell of an input with nothing behind it (describeAlert()).
    if (change.voltsRead) {
      out["avMax"] = tenths(change.panelMaxV < VOLTS_MAX ? change.panelMaxV : VOLTS_MAX);
    }
    const uint32_t sunMin = sunMinutesOf(change.sunSec);
    if (sunMin > 0) {
      out["sunM"] = sunMin > 0xFFFFUL ? 0xFFFFUL : sunMin;
    }
  }
  return true;
}

// The watch's flash copy: the day so far and the time without sun, in seconds, and the event
// that is still to be told, while there is one ("ev", 1 to 3 as in Event, with what it says in
// "evD", "evV" and "evS"; for the sun's return also what the poll that brought it back read, in
// "evB", "evA" and "evI", each that the poll took). The panel's highest voltage of the time that an
// alarm tells of ("dV" so far, "evV" of the owed alarm) is there only where a poll of that time
// read the panel's voltage (Change::voltsRead). It takes STATE_JSON_MAX characters at the most
// (testSizes()).
static const uint8_t STATE_VERSION = 1;
static const size_t STATE_JSON_MAX = 256;

// A reading of a poll in the flash copy, to two decimals and within what readReading() takes.
// Nothing for a reading that the poll did not take (not a number).
inline void writeReading(JsonObject out, const char *key, float value, float most) {
  if (isfinite(value)) {
    out[key] = hundredths(value < 0.0f ? 0.0f : (value < most ? value : most));
  }
}

// ... and back. Not a number for one that is not there: the poll did not take it, or the copy is
// one of a version that kept none. False for one that is no reading.
inline bool readReading(JsonVariantConst in, float most, float *value) {
  if (in.isNull()) {
    *value = NAN;
    return true;
  }
  if (!in.is<float>()) {
    return false;
  }
  const float reading = in.as<float>();
  if (!(reading >= 0.0f && reading <= most)) {
    return false;
  }
  *value = reading;
  return true;
}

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
  if (s.windowVoltsRead) {
    out["dV"] = hundredths(s.windowMaxV < VOLTS_MAX ? s.windowMaxV : VOLTS_MAX);
  }
  out["dSun"] = s.windowSunSec;
  if (s.owed.event != EVENT_NONE) {
    out["ev"] = (uint8_t)s.owed.event;
    out["evD"] = s.owed.darkSec;
    if (s.owed.voltsRead) {
      out["evV"] = hundredths(s.owed.panelMaxV < VOLTS_MAX ? s.owed.panelMaxV : VOLTS_MAX);
    }
    out["evS"] = s.owed.sunSec;
    if (s.owed.event == EVENT_BACK) {
      writeReading(out, "evB", s.owed.back.batteryVolts, VOLTS_MAX);
      writeReading(out, "evA", s.owed.back.panelVolts, VOLTS_MAX);
      writeReading(out, "evI", s.owed.back.chargeAmps, AMPS_MAX);
    }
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
  // "dV" and "evV" are left out where no poll read the panel's voltage, and are voltages where
  // they are there.
  if (!plausibleVolts(in["vMax"]) || !plausibleWatts(in["wMax"]) ||
      (!in["dV"].isNull() && !plausibleVolts(in["dV"])) || !in["al"].is<int>() ||
      (in["al"].as<int>() != 0 && in["al"].as<int>() != 1)) {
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
  if (!in["dV"].isNull()) {
    s.windowMaxV = in["dV"].as<float>();
    s.windowVoltsRead = true;
  }
  s.windowSunSec = in["dSun"].as<uint32_t>();
  if (s.day.sunSec > s.day.seenSec || s.sinceAlertSec > s.darkSec || s.windowSunSec > s.darkSec) {
    return false;
  }
  // The event still to be told: a copy without "ev" owes none.
  if (!in["ev"].isNull()) {
    if (!in["ev"].is<int>() || !in["evD"].is<uint32_t>() || (!in["evV"].isNull() && !plausibleVolts(in["evV"])) ||
        !in["evS"].is<uint32_t>()) {
      return false;
    }
    const int event = in["ev"].as<int>();
    if (event != EVENT_DARK && event != EVENT_STILL_DARK && event != EVENT_BACK) {
      return false;
    }
    s.owed.event = (Event)event;
    s.owed.darkSec = in["evD"].as<uint32_t>();
    if (!in["evV"].isNull()) {
      s.owed.panelMaxV = in["evV"].as<float>();
      s.owed.voltsRead = true;
    }
    s.owed.sunSec = in["evS"].as<uint32_t>();
    // The sun's return is owed with the alarm off, the other two with it on.
    if ((s.owed.event == EVENT_BACK) == s.alert || s.owed.sunSec > s.owed.darkSec) {
      return false;
    }
    s.owed.back.batteryVolts = NAN;
    s.owed.back.panelVolts = NAN;
    s.owed.back.chargeAmps = NAN;
    if (s.owed.event == EVENT_BACK &&
        (!readReading(in["evB"], VOLTS_MAX, &s.owed.back.batteryVolts) ||
         !readReading(in["evA"], VOLTS_MAX, &s.owed.back.panelVolts) ||
         !readReading(in["evI"], AMPS_MAX, &s.owed.back.chargeAmps))) {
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
// With fewer minutes of sun than this in it, a day cannot have had steady sun (SUN_BACK_SEC).
static const uint16_t STEADY_SUN_MIN = (uint16_t)(SUN_BACK_SEC / 60UL);
// Dropping out: less than this share of the usual sun, ...
static const uint8_t DROP_PERCENT = 60;
// ... on DROP_DAYS of the last DROP_OF_DAYS days that were judged (2 of the last 3), as far as
// they ended within DROP_WINDOW_SEC of the newest: after a client was away, a day from before is
// not one of the last three. The count is needed beside the time: days of 20 hours, as when the
// hour of the report is moved, put four of them into the 60 hours.
// A day in the 60 hours that was not judged is neither short nor good, and does not let an older
// day in, though that day may be one of the last three that were judged. With reports 24 hours
// apart, one such day leaves two, both of which must then be short to begin the dropping out (or
// good to end it), and two leave one, which begins and ends nothing. So the alert can come a day
// later than the last three days that were judged would give it (short, good, a day not judged
// and short begin nothing, as the first short day ended 72 hours before the newest; a short day
// after them does), and a panel of which no two days that were judged end within 60 hours of
// each other (two days in three not judged, say) is not said to drop out at all: only the sun
// and the usual figure in its badge's details then show its short days. A dropping out that was
// said stays said in the same way.
static const uint8_t DROP_DAYS = 2;
static const uint8_t DROP_OF_DAYS = 3;
static const uint32_t DROP_WINDOW_SEC = 60UL * 3600UL;
// The usual sun is the median of the days kept that had DARK_DAY_SUN_MIN of sun or more and that
// ended within this long of the newest (two weeks). The strip keeps a number of days, not a span
// of time: after a client was away it still holds days from before, and a summer's days are not
// what is usual in winter.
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

// The day's minutes of sun per 24 hours covered by polls. For a day that is judged. One at the
// least for a day with any sun (a minute in a day of over 48 hours would round to none, as
// would two in a day of over 96): the texts say "no sun" of a day only when its report has
// none (sunMinutesOf()).
// A day is not always 24 hours. A daily report that goes out late ends a longer day and
// begins a shorter one. The client tries a report that it lacks the memory for over a little
// more than two hours (each try comes a quarter of an hour after the one before was made),
// which makes days of about 26 hours and about 22 (up to an hour less with polls set to an
// hour, as a day lacks the time from its last poll to the report that ends it): the sun of
// the late hours counts to the long day, and where they were dark, the long day shows about
// a thirteenth less here than its sun, and the short one, with a day's sun in 22 hours, about
// an eleventh more: little against the rule for a panel that drops out, which asks for under
// DROP_PERCENT of the usual on DROP_DAYS days. A report can be later than that: the tries
// are not made while the client is in its lowest power state and do not end in its
// solar-only mode, and a report whose hour passes in the lowest power state waits for the
// end of that. The day after a report that was more than four hours late, when the next
// report comes at its hour, has under JUDGED_SEEN_MIN, and is not judged (with polls set to
// an hour, so can the day after one that was more than three hours late). A day that the
// client held over goes out with the next one as one day of 48 hours, and shows the mean of
// the two.
inline uint16_t sunPerDay(const DayMark &mark) {
  if (mark.seenMin == 0) {
    return 0;
  }
  const uint32_t perDay = ((uint32_t)mark.sunMin * 1440UL + mark.seenMin / 2U) / mark.seenMin;
  if (perDay == 0 && mark.sunMin > 0) {
    return 1;
  }
  return perDay > 1440UL ? (uint16_t)1440 : (uint16_t)perDay;
}

inline bool darkDay(const DayMark &mark) { return judged(mark) && sunPerDay(mark) < DARK_DAY_SUN_MIN; }

// A day in which the sun was never steady: it had fewer minutes of sun than steady sun takes,
// and a run of sun does not reach from one day into the next (Watch::finishDay()). By the
// minutes as the report has them, not per 24 hours covered: a run of steady sun is as long in a
// day of 20 covered hours as in one of 48. Days like this are the client's alarm's to report,
// which comes when the time without steady sun reaches DARK_ALERT_SEC. A single such day need
// not reach it: with steady sun until shortly before the report that begins it and again
// shortly after the one that ends it (reports made near noon), its 24 hours of polls stay
// under the 26. No alert tells of that day then; the daily email's line and the site page's
// badge do (darkDay()). A day without sun (darkDay()) that had more is not one of these: 10 to
// 29 minutes of steady sun a day keep the alarm off.
// (A day with 10 minutes or more, none of them steady, is not told from one with steady sun: it
// counts as a short day here, while the alarm may tell of it as well.)
inline bool noSteadySun(const DayMark &mark) { return judged(mark) && mark.sunMin < STEADY_SUN_MIN; }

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
  // A day too long for its minutes keeps its share of sun, and a minute of it at the least when
  // it had any (sunMinutesOf()).
  uint32_t seenKept = seen;
  uint32_t sunKept = sun;
  if (seen > 0xFFFFUL) {
    sunKept = (uint32_t)(((uint64_t)sun * 0xFFFFULL) / seen);
    if (sunKept == 0 && sun > 0) {
      sunKept = 1;
    }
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
  // Whether a day with this end is held.
  bool holds(uint32_t end) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (days_[i].end == end) {
        return true;
      }
    }
    return false;
  }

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
  // USUAL_WINDOW_SEC of the newest, were judged and were not days without sun (darkDay(): they
  // had DARK_DAY_SUN_MIN or more per 24 hours covered). 0 with fewer than DROP_MIN_DAYS of them,
  // or with a median under DROP_MIN_USUAL_MIN.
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

  // Of the last DROP_OF_DAYS days that were judged, as far as they ended within DROP_WINDOW_SEC
  // of the newest: how many showed less than DROP_PERCENT of `usual` (`shortDays`; `alarmDays` of
  // them cannot have had steady sun, noSteadySun()), and how many showed that much or more
  // (`goodDays`). A day that was not judged is passed over, and is not one of the three; it still
  // takes its time of the 60 hours, so a day before them is not looked at in its place.
  void lastDays(uint16_t usual, uint8_t *shortDays, uint8_t *alarmDays, uint8_t *goodDays) const {
    *shortDays = 0;
    *alarmDays = 0;
    *goodDays = 0;
    if (count_ == 0) {
      return;
    }
    const uint32_t newestEnd = days_[count_ - 1].end;
    uint8_t looked = 0;
    for (int i = (int)count_ - 1; i >= 0 && looked < DROP_OF_DAYS; --i) {
      const DayMark &m = days_[i];
      if (newestEnd - m.end > DROP_WINDOW_SEC) {
        break;
      }
      if (!judged(m)) {
        continue;
      }
      ++looked;
      if ((uint32_t)sunPerDay(m) * 100UL < (uint32_t)usual * DROP_PERCENT) {
        ++*shortDays;
        if (noSteadySun(m)) {
          ++*alarmDays;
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
  STATUS_DARK_DAY = 3,  // the newest day had under DARK_DAY_SUN_MIN of sun
  STATUS_NO_SUN = 4     // the client's alarm is on
};

// What the server keeps of a client's panel. Zeroed it is empty, and it has no constructor (see
// Strip).
struct ClientPanel {
  Strip strip;
  uint32_t saidAt;       // when the client last said whether its alarm is on, UTC seconds
  uint16_t darkHours;    // ... and for how many hours it then had no steady sun; 0: the alarm is off
  uint16_t usualSunMin;  // while it drops out: the usual sun it is held against; 0 otherwise
  uint32_t dropAt;       // ... and the end of the day that began it, UTC seconds; 0 otherwise
  uint8_t owed;          // the alerts still to send (OWED_...), until told()

  // What the client says of its alarm at `at`, in an alarm note (or in a daily report, through
  // addDay()): `hours` without steady sun, 0 for none. Something said before what is held is passed
  // over (false). Of two alarm notes of one minute the one that arrives later stands.
  bool say(uint32_t at, uint16_t hours) {
    if (at < saidAt) {
      return false;
    }
    saidAt = at;
    darkHours = hours;
    return true;
  }

  // The day a daily report carries, with what it says of the alarm. False when the day is not
  // kept: the strip is full, and the day is older than all its days. `changes` gets
  // CHANGE_DROP_BEGAN or CHANGE_DROP_ENDED when this day begins or ends the dropping out. Its
  // beginning is an alert that is owed (OWED_DROP) until told(); its end takes that back, as there
  // is then nothing to say. A day that arrives late, older than the newest day held, is looked at
  // as a new one is: with it held, the last 3 days may begin or end the dropping out. A day that
  // arrives a second time (a day with the end of one held: the server handled its report twice)
  // replaces the one held and begins or ends nothing, whatever arrived between: it was looked at
  // the first time. (Looked at again right after it ended a dropping out, it could begin one at
  // once, against the usual figure of the days held then.)
  //
  // What a new day's report says of the alarm is taken when its time is later than what is
  // held, and not at the same time. Both times are whole minutes, and the server may handle an
  // alarm note before a report that the client made first. Of a report and an alarm note of one
  // minute the note therefore stands, whichever arrives first: either it is the later of the
  // two, or the report was made after it and says the same of the alarm. What a late day's
  // report says of the alarm is not taken: it is older than what the newest day's said.
  bool addDay(const DayMark &mark, uint16_t reportedDarkHours, uint8_t *changes) {
    *changes = 0;
    const DayMark *held = strip.newest();
    const bool isNew = held == nullptr || mark.end > held->end;
    const bool again = strip.holds(mark.end);
    if (!strip.add(mark)) {
      return false;
    }
    if (isNew && mark.end > saidAt) {
      say(mark.end, reportedDarkHours);
    }
    if (!again) {
      *changes = dropChange(mark.end);
    }
    return true;
  }

  // The dropping out, after a day that was not held (the newest or a late one) and ended at `at`:
  // CHANGE_DROP_BEGAN, CHANGE_DROP_ENDED or 0. The end of the day that begins it is kept while it
  // lasts (dropAt). The server makes the alert's email id of it, so that every try at the email
  // has one id, also after a restart: one before the file was written has the server handle the
  // report again, and the same day then begins it again.
  uint8_t dropChange(uint32_t at) {
    uint8_t shortDays = 0;
    uint8_t alarmDays = 0;
    uint8_t goodDays = 0;
    if (usualSunMin == 0) {
      // With nothing usual yet (0), no day is short.
      const uint16_t usual = strip.usualSunMin();
      strip.lastDays(usual, &shortDays, &alarmDays, &goodDays);
      // Days in which the sun cannot have been steady are the alarm's to report, not this
      // rule's. Every other short day counts, also one with so little sun that it is a day
      // without (darkDay()): the alarm does not come while the sun is steady once a day.
      if (shortDays - alarmDays >= DROP_DAYS) {
        usualSunMin = usual;
        dropAt = at;
        owed |= OWED_DROP;
        return CHANGE_DROP_BEGAN;
      }
      return 0;
    }
    strip.lastDays(usualSunMin, &shortDays, &alarmDays, &goodDays);
    if (goodDays >= DROP_DAYS) {
      usualSunMin = 0;
      dropAt = 0;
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

// The time that what status() says stands for, UTC seconds: what the client last said of its
// alarm while that is on, and otherwise the end of the newest day, whose status it then is (a day
// without sun, a dropping out, OK). An alarm note that came after that day does not make the day
// any newer: a client whose daily reports no longer carry the panel's day (they are switched off,
// or do not include the solar block) still sends its alarm notes. For a panel with no day and its
// alarm off, which has no status to tell, it is lastHeard().
inline uint32_t statusAt(const ClientPanel &panel) {
  const DayMark *newest = panel.strip.newest();
  if (panel.darkHours > 0 || newest == nullptr) {
    return lastHeard(panel);
  }
  return newest->end;
}

// What the server has of a panel is old this long after the time it stands for: the daily email
// leaves the panel out once its status is older (statusAt()), and the site page shows its badge
// as old once the server has not heard of it for that long, and a badge of its newest day as old
// once that day ended that long ago (writeStatus()). That a client went quiet is the stale-client
// check's to report, which goes by the client's sensor records: of a client that has none (a
// solar charger and nothing else) only these two tell.
static const uint32_t FRESH_SEC = 48UL * 3600UL;

// Whether what status() says is recent enough to be told as the panel's state now. `now` is the
// server's clock, 0 when it has none: then nothing counts as old.
inline bool fresh(const ClientPanel &panel, double now) {
  return now <= 0.0 || now - (double)statusAt(panel) <= (double)FRESH_SEC;
}

// In a full table of panels: whether `held`, the panel that the server heard of longest ago,
// gives way to a client that the table does not hold and that the server hears of at `at`: the
// end of the day that the client's daily report carries. It does when the server had not heard
// of it for more than FRESH_SEC before that. A panel that still reports keeps its days.
// For a client's alarm note the server gives 0 as `at`, at which no panel gives way. It takes
// the alarm notes ahead of the daily reports that wait, so after a day or more without a link
// an alarm note would be held against a table that those reports had not yet brought up to
// date, and a panel whose reports were among them would give way.
// The rule cannot tell a silence of every panel at once from panels that went quiet. After more
// than FRESH_SEC in which the server heard of none of them (a route that failed, a carrier that
// was down for every site), all count as quiet: the first report of a client that the table
// does not hold then takes a place, and the panel that gave way can take the next one's with
// its own report, on through that day's reports.
// Were the one heard of longest ago to give way whatever its age, a single note of one client
// too many would take the place of the panel whose report is due next, that panel's report the
// place of the one due after it, and so on: within a day every panel would have lost its days.
inline bool givesWayTo(const ClientPanel &held, uint32_t at) {
  const uint32_t heard = lastHeard(held);
  return at > heard && at - heard > FRESH_SEC;
}

// The time a note of the client stands for, UTC seconds: its own ("t", the client's clock to the
// minute), unless that is no time or is more than CLOCK_AHEAD_SEC ahead of the reference, which
// is the time the note reached Notehub, or the server's clock for a note without one (0: no
// reference). Then it is the note's time at Notehub. Both stay the same when the server handles
// a note twice, so that a day then replaces itself. 0 when neither is a time. (A report that
// reaches the server twice comes in two notes, each with its own time: see ReportsTaken.)
static const double CLOCK_AHEAD_SEC = 600.0;

inline bool isTime(double epoch) { return epoch > 1.6e9 && epoch < 4.0e9; }

inline uint32_t noteTime(double reported, double noteEpoch, double serverNow) {
  const double reference = noteEpoch > 0.0 ? noteEpoch : serverNow;
  if (isTime(reported) && (reference <= 0.0 || reported <= reference + CLOCK_AHEAD_SEC)) {
    return (uint32_t)reported;
  }
  return isTime(noteEpoch) ? (uint32_t)noteEpoch : 0;
}

// A daily report that reaches the server twice. Notehub's route from the clients to the server
// (Route #1) passes the body of a client's note on, as it is, into a note of the server's own.
// When Notehub repeats a call to it that did not answer in time but had added the note (the
// route's automatic reroute on failure), or the call is sent again by hand from the route's log,
// the server gets a second note of the report, with a time of its own. A report that has a time
// of its own that the server takes (noteTime()) gives its day the same end in both notes, and
// the day replaces itself. One without, from a client whose clock is not set or is too far
// ahead, has the time of each note: its day would be kept twice, and a short day could count
// twice toward a dropping out. So the server knows a report by its body. It keeps the hashes
// (reportHash()) of the last REPORTS_TAKEN_MAX reports whose day it took into its table of
// panels, in RAM, and a report whose body is among them brings no day. Nor does one whose day
// waits for the file of panel days: the day holds its report's hash (Arrival::report,
// Arrivals::holdsReport()) until it is taken in its turn. One whose day was not taken (its client
// found no place in a full table, say, also in its turn after it waited, or its day gave way
// among more than wait) is not among them: when it comes again it is handled again, and may find
// room made since.
// What that cannot tell: a report sent again after REPORTS_TAKEN_MAX others were taken (each
// client sends one a day, so with every client of a full table, more than a day later), or
// after the server started again, is a day of its own once more. Two notes with the same body
// are one report: when the client did send it twice (the day is then the same), and also when
// the reports of two days from a client without a clock are the same in every figure, which
// only chance does, as a report holds the battery's voltage, the signal's strength and more.
// The second day is then not kept. And two reports that differ have the same hash about once
// in four billion: the second one's day is then not kept either, as the day of a report lost
// on the way is not.
static const uint8_t REPORTS_TAKEN_MAX = 32;

// FNV-1a, 32 bits, of what ArduinoJson writes of a note's body: ArduinoJson writes to any type
// that has these two write()s.
struct ReportHasher {
  uint32_t hash;
  size_t write(uint8_t c) {
    hash = (uint32_t)((hash ^ c) * 16777619u);
    return 1;
  }
  size_t write(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      write(s[i]);
    }
    return n;
  }
};

inline uint32_t reportHash(JsonVariantConst report) {
  ReportHasher hasher = {2166136261u};
  serializeJson(report, hasher);
  return hasher.hash;
}

// The hashes of the last REPORTS_TAKEN_MAX reports whose day was taken. Zeroed it is empty, and
// it has no constructor (see Strip).
class ReportsTaken {
 public:
  void clear() {
    count_ = 0;
    next_ = 0;
  }
  bool has(uint32_t hash) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (held_[i] == hash) {
        return true;
      }
    }
    return false;
  }
  // With REPORTS_TAKEN_MAX held, `hash` takes the place of the oldest.
  void add(uint32_t hash) {
    held_[next_] = hash;
    next_ = (uint8_t)((next_ + 1) % REPORTS_TAKEN_MAX);
    if (count_ < REPORTS_TAKEN_MAX) {
      ++count_;
    }
  }

 private:
  uint32_t held_[REPORTS_TAKEN_MAX];
  uint8_t count_;
  uint8_t next_;
};

// ---------------------------------------------------------------------------------------------
// The server's JSON
// ---------------------------------------------------------------------------------------------
//
// A client's panel in its line of the server's file of panel days (writeClientLine()): an array
// of numbers,
//   [version, usualSunMin, darkHours, saidAt, owed, dropAt, then for each day: end, seenMin,
//    sunMin, maxVTenths, bestWTenths]
// CLIENT_JSON_MAX characters at the most (testSizes()). An array, not objects, because the
// server writes the lines of up to 20 clients from one buffer.
static const uint8_t CLIENT_VERSION = 1;
static const size_t CLIENT_HEAD = 6;
static const size_t CLIENT_PER_DAY = 5;
static const size_t CLIENT_JSON_MAX = 528;

inline bool empty(const ClientPanel &panel) {
  return panel.strip.size() == 0 && panel.darkHours == 0 && panel.saidAt == 0;
}

inline void writeClient(const ClientPanel &panel, JsonArray out) {
  out.add(CLIENT_VERSION);
  out.add(panel.usualSunMin);
  out.add(panel.darkHours);
  out.add(panel.saidAt);
  out.add(panel.owed);
  out.add(panel.dropAt);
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
      !in[3].is<uint32_t>() || !in[4].is<uint8_t>() || !in[5].is<uint32_t>()) {
    return false;
  }
  ClientPanel read;
  memset(&read, 0, sizeof(read));
  read.usualSunMin = in[1].as<uint16_t>();
  read.darkHours = in[2].as<uint16_t>();
  read.saidAt = in[3].as<uint32_t>();
  read.owed = in[4].as<uint8_t>();
  read.dropAt = in[5].as<uint32_t>();
  // Only alerts this version knows, and the one for dropping out only while the panel does. A
  // panel that drops out has the day that began it, and one that does not has none.
  if ((read.owed & (uint8_t)~OWED_ALL) != 0 || ((read.owed & OWED_DROP) != 0 && read.usualSunMin == 0) ||
      (read.usualSunMin == 0) != (read.dropAt == 0)) {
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
// report with what the report says of the alarm, or what an alarm note says. And what the server
// itself does to a client's panel: it removes the client, with all it holds of it.
static const uint8_t ARRIVAL_DAY = 1;   // `day`, and `hours` without sun as its report says them
static const uint8_t ARRIVAL_SAID = 2;  // an alarm note of the time `day.end`: `hours` without sun
static const uint8_t ARRIVAL_GONE = 3;  // the client was removed: its panel goes from the table

struct Arrival {
  char uid[CLIENT_ID_MAX + 1];  // the client
  DayMark day;
  uint32_t report;  // of a day: the hash of the daily report that brought it (reportHash())
  uint16_t hours;   // 0: the alarm is off
  uint8_t kind;     // ARRIVAL_...
};

// Fills *arrival, with a `report` of 0: the server gives a day its report's hash. False, and
// nothing filled, for an id that is none or longer than CLIENT_ID_MAX.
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
// by say(). False when nothing of it is kept: a day older than all the days of a strip that is
// full, something said before what is held, or an arrival of no kind. A removal (ARRIVAL_GONE)
// is none for a panel: the server drops the client's entry when its turn comes.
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
// panel holds when it is taken. A day taken into a panel with nothing in it is the newest there;
// on top of the file's days the same day may be one that came late, which says nothing of the
// alarm, or one that is held already, which also begins or ends nothing. And what two arrivals do
// depends on their order: a dropping out is held against the usual figure of the days held when
// it begins, and of two alarm notes for the same minute the one that arrived last stands. Two
// panels put together afterwards cannot give that back. So until the file is read or given up
// nothing is taken: the arrivals wait here, and are then taken in their order (takeArrival()).
// Each then finds the panel as it would have found it at a server that had read the file at its
// start, and leaves it so. When the server tells what a day began is another matter, and its own.
//
// A client that the server removes meanwhile waits here as well, in its turn (ARRIVAL_GONE). What
// arrived of it before goes with its panel then, and what arrives after begins a panel anew.
// And in a table that is full, a day of a client without a panel has another client's panel
// give way when the server had not heard of that panel for more than two days before the day's
// end, and is not kept otherwise (givesWayTo()); an alarm note of such a client is not kept
// there. Which of the two a day does, and which panel gives way, depends on what was taken
// before it, removals too.
//
// ARRIVALS_MAX of them wait at the most. One more has the oldest day or alarm note give way: its
// day is then missing from its client's days, as that of a report lost on the way is, and what
// its alarm note said is said again by the client's next daily report that carries the panel's
// day, or else by its next alarm note. A removal gives way only when nothing but removals
// waits: nothing would say it again. Once any gave way (dropped()), the table that the rest is
// taken into lacks reports of its own panels until their clients report again. So the server
// then has no panel of a full table give way to a day that ends within FRESH_SEC of what it had
// heard by then: a day that waited, or one that arrives in the two days after.
//
// A day holds the hash of the report that brought it (`report`). While the day waits, a report
// sent again is known by it (holdsReport()) and brings no day; the server keeps the hash among
// the reports taken (ReportsTaken) only once it takes the day in its turn. A day that gives way
// here, or that its turn does not keep (no place for its client in a full table, say), takes the
// hash with it: its report is handled again when it comes again.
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

  // Puts an arrival last. True when one that waited had to give way to it: the oldest that is
  // not a removal, or the oldest when all are.
  bool add(const Arrival &arrival) {
    const bool full = count_ == ARRIVALS_MAX;
    if (full) {
      uint8_t out = 0;
      while (out < count_ && held_[out].kind == ARRIVAL_GONE) {
        ++out;
      }
      if (out == count_) {
        out = 0;
      }
      memmove(&held_[out], &held_[out + 1], (size_t)(count_ - 1 - out) * sizeof(Arrival));
      --count_;
      if (dropped_ < 0xFFFF) {
        ++dropped_;
      }
    }
    held_[count_++] = arrival;
    return full;
  }

  // True when a day that waits came with the daily report whose hash is `report` (reportHash()).
  bool holdsReport(uint32_t report) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (held_[i].kind == ARRIVAL_DAY && held_[i].report == report) {
        return true;
      }
    }
    return false;
  }

  // The kind of what waits last of the client, 0 when nothing of it waits. It tells what a
  // removal of the client that came now would find here: ARRIVAL_GONE, a removal of it waits
  // already and nothing of it arrived since; a day or an alarm note, something to take away.
  uint8_t lastOf(const char *uid) const {
    uint8_t kind = 0;
    if (uid != nullptr) {
      for (uint8_t i = 0; i < count_; ++i) {
        if (strcmp(held_[i].uid, uid) == 0) {
          kind = held_[i].kind;
        }
      }
    }
    return kind;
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
//   day    the end of the newest day (UTC seconds). Once that day ended more than FRESH_SEC ago,
//          the page shows its status as old, and the alarm without its figures, however recent
//          `at` is (statusAt())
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
    out["day"] = newest->end;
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
// The longest texts of describeAttention() and describeDropAlert() for a site name of up to 63
// characters (testAttentionTexts()) are 80 and 309 characters; the buffers hold them with their
// terminating zero.
static const size_t ATTENTION_TEXT_MAX = 128;
static const size_t DROP_ALERT_TEXT_MAX = 320;
// A panel input that stays under this is taken to have nothing behind it.
static const float OPEN_INPUT_V = 3.0f;

// What a solar alarm note says of the panel (writeAlert()).
struct Alert {
  bool dark;          // "panel_dark"; false for "panel_ok"
  uint16_t hours;     // without steady sun
  float panelMaxV;    // the panel's highest voltage over the day before (dark only) ...
  bool voltsRead;     // ... which the note gave ("avMax"): a poll of that day read the panel's
                      // voltage. Without it panelMaxV is 0, and no reading.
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
    // The highest voltage is left out where no poll of that day read the panel's voltage.
    if (!in["avMax"].isNull()) {
      if (!plausibleVolts(in["avMax"])) {
        return false;
      }
      alert->panelMaxV = in["avMax"].as<float>();
      alert->voltsRead = true;
    }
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
// beyond that the longer wording gives way to a shorter one, so that it always fits. (The
// server gives the client's id for a site without a name, which may be longer: the advice is
// then the first to go.) A shorter wording says less, and nothing else: an alarm that tells of
// sun in bursts says "no steady sun" in every one of its wordings, the bursts' minutes in all
// but the last, and "no sun" is said only of an alarm without any. (The last wording has 26
// characters at the most, 27 bytes with the zero that ends it: a buffer smaller than that cuts
// it short, as it would any text.) An alarm without sun whose note has no highest voltage (no
// poll of its day read the panel's voltage, Alert::voltsRead) names none, nor what a voltage
// would tell of the panel's input: it says that only the charge current was read, and its
// shorter wording goes without a voltage. In plain ASCII, so that a text message holds all 160
// of them.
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
    if (!fits(written, size)) {
      // Without the advice. It still says that there was sun, and how little.
      written = snprintf(out, size,
                         "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV)", site,
                         hours, (unsigned)alert.sunMin, (double)batteryVolts);
    }
  } else if (!alert.voltsRead) {
    written = snprintf(out, size,
                       "%s: no sun on the solar panel for %u h (battery %.1fV). Its voltage was not read, only "
                       "its charge current.",
                       site, hours, (double)batteryVolts);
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
  if (alert.dark && alert.sunMin == 0 && !fits(written, size)) {
    if (alert.voltsRead) {
      written = snprintf(out, size, "%s: no sun on the solar panel for %u h (%.1fV at most, battery %.1fV)", site,
                         hours, (double)alert.panelMaxV, (double)batteryVolts);
    } else {
      written = snprintf(out, size, "%s: no sun on the solar panel for %u h (battery %.1fV)", site, hours,
                         (double)batteryVolts);
    }
  }
  if (!fits(written, size)) {
    snprintf(out, size, "Solar panel: %s",
             !alert.dark ? "sun again" : (alert.sunMin > 0 ? "no steady sun" : "no sun"));
  }
}

// Hours with one decimal, from minutes: 266 gives 4 and 4 (4.4 h).
inline unsigned hoursTenths(uint16_t minutes) { return ((unsigned)minutes * 10U + 30U) / 60U; }

// What the panel's days say that needs a look, for the daily email. False, and an empty text,
// when nothing does. (The site page makes its badge of writeStatus(), in words of its own.)
// The client's alarm is "no steady sun" here: the server keeps the alarm's hours, and not whether
// the panel showed sun in bursts meanwhile, so "no sun" could be false of it.
inline bool describeAttention(const ClientPanel &panel, char *out, size_t size) {
  if (size == 0) {
    return false;
  }
  out[0] = '\0';
  const DayMark *newest = panel.strip.newest();
  switch (panel.status()) {
    case STATUS_NO_SUN:
      snprintf(out, size, "no steady sun on the solar panel for %u h", (unsigned)panel.darkHours);
      return true;
    case STATUS_DARK_DAY: {
      // Under half an hour of sun (DARK_DAY_SUN_MIN), per 24 hours covered: the minutes, when
      // there were any. Such a day can count toward a dropping out, whose email alert gives its
      // sun as a figure ("0.3 h in the last day", for 20 minutes): "no sun" here would not go
      // with that. (The alert rounds to tenths of an hour, so one or two minutes are its 0.0 h.)
      // The site page's badge gives the minutes as well (panelBadge() in the server's page).
      const unsigned sun = sunPerDay(*newest);
      if (sun > 0) {
        snprintf(out, size, "only %u min of sun on the solar panel in the last day (it read %u.%u V at most)", sun,
                 (unsigned)(newest->maxVTenths / 10U), (unsigned)(newest->maxVTenths % 10U));
      } else {
        snprintf(out, size, "no sun on the solar panel in the last day (it read %u.%u V at most)",
                 (unsigned)(newest->maxVTenths / 10U), (unsigned)(newest->maxVTenths % 10U));
      }
      return true;
    }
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
// of can be the newest when the dropping out begins (with a short day that arrived late), and one
// can arrive while the alert is still owed. The alert is told when it can be sent, which may be
// days after the dropping out began, and later days may have been good or not judged: it says
// that 2 of the last 3 days were short only while lastDays() still finds them, against the usual
// figure the dropping out is held against (days on which the sun cannot have been steady count,
// as they had less sun than that), and else tells of the earlier days that began it.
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
  uint8_t shortDays = 0;
  uint8_t alarmDays = 0;
  uint8_t goodDays = 0;
  panel.strip.lastDays(panel.usualSunMin, &shortDays, &alarmDays, &goodDays);
  char when[32];  // 27 characters at most
  if (shortDays >= DROP_DAYS) {
    snprintf(when, sizeof(when), "On %u of the last %u days it", (unsigned)DROP_DAYS, (unsigned)DROP_OF_DAYS);
  } else {
    snprintf(when, sizeof(when), "Earlier, on %u of %u days, it", (unsigned)DROP_DAYS, (unsigned)DROP_OF_DAYS);
  }
  const int written = snprintf(out, size,
                               "%s: the solar panel is dropping out. %s showed sun for less than %u%% of the usual "
                               "%u.%u h a day%s. Cloud alone should not do this: look for a loose or corroded "
                               "connection, a failing panel or new shade.",
                               site, when, (unsigned)DROP_PERCENT, usual / 10U, usual % 10U, lastDay);
  if (!fits(written, size)) {
    snprintf(out, size, "%s: the solar panel is dropping out", site);
  }
}

}  // namespace panelday

#endif  // TANKALARM_PANEL_DAY_H
