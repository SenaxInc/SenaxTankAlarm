/**
 * TankAlarm_ChargerWatch.h
 *
 * What the SunSaver MPPT knows beside the four live values of a poll: whether it is about to
 * switch its LOAD output off, its faults and alarms, what the panel could give at its last sweep,
 * the amp hours into the battery and out of LOAD, and its temperatures.
 *
 * Everything here is read. Nothing is ever written to the controller.
 *
 * The client reads a few of these registers after a poll (Rounds): LOAD's state and its cut-off
 * every time, and one group of the others in turn, so that each group comes round every GROUPS
 * polls. It does so only after a poll that succeeded, and stops at the first request that gets no
 * answer (SolarManager::lastPollClean() says why). A register that the controller refuses is passed
 * over, and one that never answers costs a few rounds, not all.
 *
 * What the client makes of them (Watch), and tells the server:
 *
 *   - LOAD's cut-off. At a low battery the controller switches LOAD off, and with it whatever runs
 *     from it, often the TankAlarm itself, which then says nothing more. So an alarm goes out
 *     before that: "load_cut_near" when the controller gives its own warning, or when the battery
 *     is within NEAR_V of the cut-off at two polls in a row, because the controller's warning can
 *     be over between two polls. "load_cut_clear" follows once the battery has kept CLEAR_V above
 *     the cut-off for CLEAR_SEC. "load_cut" says that LOAD went off at the cut-off, and "load_on"
 *     that it is on again: the client can say those two only where it does not run from LOAD.
 *     Nothing of this is said while no current was seen at LOAD since the client's start.
 *     The battery's voltage and the cut-off are read on the same scale, so the unsettled x100 /
 *     x96.667 question does not touch the comparison.
 *   - the faults and alarms (CONDITIONS), as they are now and as the controller keeps them for its
 *     day. The ones that need someone raise "charger_fault" once, when they appear; the others are
 *     only in the daily report.
 *   - in the daily report's solar block, as "chg": LOAD's state and cut-off, the faults since the
 *     report before, the totals of amp hours, the best sweep and the temperatures (writeDay()).
 *
 * The server keeps what it was told of each client's charger (Record), in RAM, for the site page
 * (writePage()) and to decide which alarms get a text and an email (wantsText()), and words them
 * (describeAlert()). The amp hours of a day are the difference of two reports' totals
 * (noteTotals()): they are right also when the client restarted in between.
 *
 * The registers are the specification's, and none of those read here has been checked on our bench
 * yet. So a value is taken only where it makes sense: a word of faults with a bit that has no
 * meaning, for one, is not a word of faults.
 *
 * Header-only and free of Arduino code, tested in tests/host/charger_watch.
 *
 * Copyright (c) 2025-2026 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_CHARGER_WATCH_H
#define TANKALARM_CHARGER_WATCH_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ArduinoJson.h>

#include "TankAlarm_Solar.h"

namespace charger {

// ============================================================================
// Faults and alarms
// ============================================================================

// The controller's three words of them: of the charging side, of the LOAD output, and the alarms.
struct Words {
  uint16_t array;
  uint16_t load;
  uint32_t alarms;
};

inline Words words(uint16_t array, uint16_t load, uint32_t alarms) {
  Words w;
  w.array = array;
  w.load = load;
  w.alarms = alarms;
  return w;
}
inline Words joined(const Words &a, const Words &b) {
  return words((uint16_t)(a.array | b.array), (uint16_t)(a.load | b.load), a.alarms | b.alarms);
}
inline Words shared(const Words &a, const Words &b) {
  return words((uint16_t)(a.array & b.array), (uint16_t)(a.load & b.load), a.alarms & b.alarms);
}
inline Words without(const Words &a, const Words &b) {
  return words((uint16_t)(a.array & ~b.array), (uint16_t)(a.load & ~b.load), a.alarms & ~b.alarms);
}
inline bool any(const Words &w) { return w.array != 0 || w.load != 0 || w.alarms != 0; }

// Keeps of the words only what can be one: a bit without a meaning says that the register holds
// something else, and then nothing of that word is taken. True where all three are.
inline bool keepKnown(Words *w) {
  const bool array = (w->array & ~SS_ARRAY_FAULT_KNOWN) == 0, load = (w->load & ~SS_LOAD_FAULT_KNOWN) == 0,
             alarms = (w->alarms & ~SS_ALARM_KNOWN) == 0;
  *w = words(array ? w->array : (uint16_t)0, load ? w->load : (uint16_t)0, alarms ? w->alarms : 0ul);
  return array && load && alarms;
}

// What the bits say, in the order in which a text names them, with commas. The same trouble can
// show in more than one word. `alert`: it raises an alarm; the others are for the daily report
// only. Left out as no trouble: no remote temperature sensor, and the two limits on the current.
//
// Which of the alarms' two registers holds bits 16 and up is not confirmed yet. Were it the other
// one, bits 0 and 1 would read as 16 and 17 and the other way round, and any other bit would be out
// of place and take the whole word with it (keepKnown()). So nothing here goes by those four. That
// leaves out the alarm of the controller's 12 V supply, 16, as which "no remote sensor", 0, would
// read at every site without one; and the shorted remote sensor, 1, as which the limit at a high
// panel voltage, 17, would: the faults of the charging side tell of that one too.
struct Condition {
  uint16_t array, load;
  uint32_t alarms;
  bool alert;
  const char *name;
};
static const Condition CONDITIONS[] = {
    {0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0, true, "short circuit on LOAD"},
    {0, SS_LOAD_FAULT_OVERCURRENT, 0, true, "overload on LOAD"},
    {0, SS_LOAD_FAULT_HEATSINK_HOT, 0, true, "charger overheated"},
    {SS_ARRAY_FAULT_BATTERY_HVD, SS_LOAD_FAULT_HVD, 0, true, "battery voltage too high"},
    {SS_ARRAY_FAULT_ARRAY_HVD, 0, 0, true, "panel voltage too high"},
    {SS_ARRAY_FAULT_OVERCURRENT, 0, 0, true, "charge current too high"},
    {SS_ARRAY_FAULT_FETS_SHORTED, 0, 0, true, "charging transistor shorted"},
    {0, SS_LOAD_FAULT_FETS_SHORTED, 0, true, "LOAD transistor shorted"},
    {0, 0, SS_ALARM_FET_OPEN, true, "charger transistor open"},
    {0, 0, SS_ALARM_MISWIRE, true, "charger miswired"},
    {SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_SOFTWARE, 0, true, "charger software fault"},
    {SS_ARRAY_FAULT_LOCAL_TEMP, 0, SS_ALARM_THS_OPEN | SS_ALARM_THS_SHORTED, true,
     "charger temperature sensor failed"},
    {SS_ARRAY_FAULT_RTS_SHORTED | SS_ARRAY_FAULT_RTS_DISCONNECTED, 0, SS_ALARM_RTS_DISCONNECTED, true,
     "battery temperature sensor lost"},
    {0, 0, SS_ALARM_RTS_MISWIRE, true, "battery temperature sensor miswired"},
    {0, 0, SS_ALARM_HOT, false, "charger hot"},
    {SS_ARRAY_FAULT_EEPROM_EDIT, SS_LOAD_FAULT_EEPROM_EDIT, 0, false, "restart due for new settings"},
    {0, 0, SS_ALARM_UNCALIBRATED, false, "not calibrated"},
    {0, 0, SS_ALARM_CURRENT_OFFSET, false, "current reading off"},
};
static const uint8_t CONDITION_COUNT = (uint8_t)(sizeof(CONDITIONS) / sizeof(CONDITIONS[0]));
static_assert(sizeof(CONDITIONS) / sizeof(CONDITIONS[0]) <= 32, "a set of conditions is a word of 32 bits");

// Of a set of conditions, those that raise an alarm.
inline uint32_t alertsOf(uint32_t set) {
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (!CONDITIONS[i].alert) {
      set &= ~(1ul << i);
    }
  }
  return set;
}
// The conditions that the words show, a bit for each of CONDITIONS; only those that raise an alarm
// with `alertsOnly`.
inline uint32_t conditionsOf(const Words &w, bool alertsOnly) {
  uint32_t set = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    const Condition &c = CONDITIONS[i];
    if ((w.array & c.array) != 0 || (w.load & c.load) != 0 || (w.alarms & c.alarms) != 0) {
      set |= 1ul << i;
    }
  }
  return alertsOnly ? alertsOf(set) : set;
}

// Their names, with commas, in `size` characters: those that do not fit are counted ("+2 more").
inline void nameConditions(uint32_t set, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  out[0] = '\0';
  size_t used = 0;
  uint8_t left = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    left = (uint8_t)(left + ((set >> i) & 1u));
  }
  for (uint8_t i = 0; i < CONDITION_COUNT && left > 0; ++i) {
    if (((set >> i) & 1u) == 0) {
      continue;
    }
    // Room for the name and, where others follow, for their count.
    const size_t need = (used > 0 ? 2 : 0) + strlen(CONDITIONS[i].name);
    const size_t rest = left > 1 ? strlen(", +99 more") : 0;
    if (used + need + rest >= size) {
      const int n = snprintf(out + used, size - used, used > 0 ? ", +%u more" : "%u faults", (unsigned)left);
      if (n < 0 || (size_t)n >= size - used) {
        out[used] = '\0';
      }
      return;
    }
    snprintf(out + used, size - used, "%s%s", used > 0 ? ", " : "", CONDITIONS[i].name);
    used += need;
    --left;
  }
}

// ============================================================================
// Reading the registers (client)
// ============================================================================

// What the reads after one poll brought: each part with its mark.
struct Reads {
  bool hasState, hasCutoff, hasLive, hasDay, hasSweep, hasTemps, hasCharge, hasLoad;
  uint8_t state;        // SolarLoadState
  uint16_t cutoff;      // raw
  Words live, day;      // the faults and alarms now, and of the controller's day
  uint16_t vmp, pmax, voc;             // the last sweep, raw
  uint8_t heatsink, ambient, remote;   // the temperatures' low bytes
  uint32_t chargeTenths, loadTenths;   // the totals, 0.1 Ah
};

inline float volts(uint16_t raw) { return (float)raw * SS_SCALE_VOLTAGE_12V / SS_SCALE_DIVISOR; }
inline float watts(uint16_t raw) { return (float)raw * SS_SCALE_POWER_12V / SS_SCALE_DIVISOR; }

class Rounds {
 public:
  static const uint8_t GROUPS = 6;
  // LOAD's state and its cut-off come before the groups, and a round ends at the first request
  // without an answer. So one of the two that gave none in this many rounds in a row is left out of
  // the next GROUPS - 1, again and again until it answers: the groups are read all the same.
  static const uint8_t SILENT_ROUNDS = 3;

  Rounds() : _turn(0) {
    _state.silent = _state.rest = 0;
    _cutoff.silent = _cutoff.rest = 0;
  }

  // The reads after a poll that succeeded (SolarManager::lastPollClean()). `Bus` is the
  // SolarManager.
  template <class Bus>
  Reads next(Bus &bus) {
    Reads r;
    memset(&r, 0, sizeof(r));
    uint16_t word = 0;
    SolarManager::ExtraRead got = readFirst(bus, SS_REG_LOAD_STATE, &_state, &word);
    if (got == SolarManager::EXTRA_READ_MISSED) {
      return r;
    }
    if (got == SolarManager::EXTRA_READ_OK && word <= LOAD_STATE_DISCONNECT) {
      r.hasState = true;
      r.state = (uint8_t)word;
    }
    got = readFirst(bus, SS_REG_LOAD_CUTOFF, &_cutoff, &word);
    if (got == SolarManager::EXTRA_READ_MISSED) {
      return r;
    }
    if (got == SolarManager::EXTRA_READ_OK) {
      r.hasCutoff = true;
      r.cutoff = word;
    }
    // The group whose turn it is. The turn goes on also where a read of it fails, so that one group
    // cannot keep the others from being read.
    const uint8_t turn = _turn;
    _turn = (uint8_t)((turn + 1) % GROUPS);
    uint16_t w[4] = {0, 0, 0, 0};
    switch (turn) {
      case 0: {
        static const uint16_t LIVE[4] = {SS_REG_ARRAY_FAULT, SS_REG_LOAD_FAULT, SS_REG_ALARM_HI, SS_REG_ALARM_LO};
        r.hasLive = readAll(bus, LIVE, 4, w);
        r.live = words(w[0], w[1], ((uint32_t)w[2] << 16) | w[3]);
        break;
      }
      case 1: {
        static const uint16_t DAY[4] = {SS_REG_ARRAY_FAULT_DAILY, SS_REG_LOAD_FAULT_DAILY, SS_REG_ALARM_DAILY_HI,
                                        SS_REG_ALARM_DAILY_LO};
        r.hasDay = readAll(bus, DAY, 4, w);
        r.day = words(w[0], w[1], ((uint32_t)w[2] << 16) | w[3]);
        break;
      }
      case 2: {
        // The first register again at the end: where it changed, a new sweep came in between, and
        // the three are not of one sweep. So for the totals' high words, below.
        static const uint16_t SWEEP[4] = {SS_REG_SWEEP_VMP, SS_REG_SWEEP_PMAX, SS_REG_SWEEP_VOC, SS_REG_SWEEP_VMP};
        r.hasSweep = readAll(bus, SWEEP, 4, w) && w[0] == w[3];
        r.vmp = w[0];
        r.pmax = w[1];
        r.voc = w[2];
        break;
      }
      case 3: {
        static const uint16_t TEMPS[3] = {SS_REG_HEATSINK_TEMP, SS_REG_AMBIENT_TEMP, SS_REG_REMOTE_TEMP};
        r.hasTemps = readAll(bus, TEMPS, 3, w);
        r.heatsink = (uint8_t)(w[0] & 0xFF);
        r.ambient = (uint8_t)(w[1] & 0xFF);
        r.remote = (uint8_t)(w[2] & 0xFF);
        break;
      }
      case 4: {
        static const uint16_t CHARGE[3] = {SS_REG_CHARGE_AH_HI, SS_REG_CHARGE_AH_LO, SS_REG_CHARGE_AH_HI};
        r.hasCharge = readAll(bus, CHARGE, 3, w) && w[0] == w[2];
        r.chargeTenths = ((uint32_t)w[0] << 16) | w[1];
        break;
      }
      default: {
        static const uint16_t LOAD[3] = {SS_REG_LOAD_AH_HI, SS_REG_LOAD_AH_LO, SS_REG_LOAD_AH_HI};
        r.hasLoad = readAll(bus, LOAD, 3, w) && w[0] == w[2];
        r.loadTenths = ((uint32_t)w[0] << 16) | w[1];
        break;
      }
    }
    return r;
  }

 private:
  struct Answers {
    uint8_t silent;  // rounds in a row in which the register gave no answer
    uint8_t rest;    // rounds that still go without it
  };
  // One of the two registers that come before the groups; as if refused while it is left out.
  template <class Bus>
  static SolarManager::ExtraRead readFirst(Bus &bus, uint16_t address, Answers *a, uint16_t *word) {
    if (a->rest > 0) {
      --a->rest;
      return SolarManager::EXTRA_READ_REFUSED;
    }
    const SolarManager::ExtraRead got = bus.readExtra(address, word);
    if (got != SolarManager::EXTRA_READ_MISSED) {
      a->silent = 0;
    } else if (a->silent + 1 < SILENT_ROUNDS) {
      ++a->silent;
    } else {
      a->rest = GROUPS - 1;
    }
    return got;
  }

  // One request for each register, as the polls make them. False, and no more requests, where one
  // of them was not given.
  template <class Bus>
  static bool readAll(Bus &bus, const uint16_t *addresses, uint8_t count, uint16_t *out) {
    for (uint8_t i = 0; i < count; ++i) {
      if (bus.readExtra(addresses[i], &out[i]) != SolarManager::EXTRA_READ_OK) {
        return false;
      }
    }
    return true;
  }

  uint8_t _turn;
  Answers _state, _cutoff;
};

// ============================================================================
// The client's watch
// ============================================================================

// How the battery stands to LOAD's cut-off. Written in notes as the number.
enum Cut : uint8_t {
  CUT_NONE = 0,  // clear of it, as far as is known
  CUT_NEAR = 1,  // close to it, or the controller's own warning: LOAD is still on
  CUT_OFF  = 2   // LOAD was switched off at it
};

enum Event : uint8_t {
  EVENT_NONE  = 0,
  EVENT_NEAR  = 1,
  EVENT_CUT   = 2,
  EVENT_CLEAR = 3,  // clear of the cut-off again: LOAD never went off
  EVENT_ON    = 4,  // LOAD is on again after a cut
  EVENT_FAULT = 5
};

// The current from which something runs from LOAD. With nothing on it, it read up to 0.04 A. The
// TankAlarm takes about 0.07 A at 12 V, and at 24 V about this much, now more and now less.
static const float LOAD_USED_A = 0.05f;

// "Near" and "clear" for a 12 V bank, in volts above the cut-off, and twice that for a 24 V one.
// A lead-acid battery that nothing charges loses about 0.1 V a day down there: two days' notice.
// The voltage of a lithium battery hardly moves between nearly full and nearly empty, and its
// cut-off is set higher than a lead-acid battery's ever is (LITHIUM_CUTOFF_V): half of it there, or
// it would be near on most nights.
static const float NEAR_V = 0.2f;
static const float CLEAR_V = 0.5f;
static const float LITHIUM_CUTOFF_V = 12.4f;
static const uint8_t NEAR_POLLS = 2;
// Long enough that a pump which starts and stops does not end and begin the warning each time.
static const uint32_t CLEAR_SEC = 1800UL;
// Up to so many polls together that did not bring LOAD's state change nothing about "in a row" and
// "kept"; after more both start over, as nobody saw what the battery did meanwhile. Not at each one:
// on a line that loses one poll in five, half an hour without a lost one comes once in days, and the
// warning would stay for that long.
static const uint8_t GAP_POLLS = 3;

// A figure counts as the charger's present one for this many polls: twice around the groups. The
// faults for ten times around: the controller keeps those of its day, so that one read later has
// them too.
static const uint8_t FRESH_POLLS = 2 * Rounds::GROUPS;
static const uint8_t FAULTS_FRESH_POLLS = 10 * Rounds::GROUPS;

// Totals above this are none: a controller reaches a million amp hours in no installation of ours,
// and the two words the wrong way round would.
static const uint32_t TOTAL_TENTHS_MAX = 10000000ul;

inline bool plausibleCelsius(int16_t t) { return t >= -40 && t <= 120; }
inline double rounded(float value, double scale) { return round((double)value * scale) / scale; }

class Watch {
 public:
  Watch() { memset(&_s, 0, sizeof(_s)); }

  // A poll after which nothing more was read: it failed, or a request at its end got no answer.
  void missed() {
    age(&_s.stateFresh);
    age(&_s.liveFresh);
    age(&_s.dayFresh);
    age(&_s.chargeFresh);
    age(&_s.loadFresh);
  }

  // A poll, its battery voltage, its LOAD current (NAN where the poll did not read it) and what was
  // read after it, at `nowMs` of the client's millis().
  void add(float batteryVolts, float loadAmps, const Reads &r, uint32_t nowMs) {
    missed();
    if (isfinite(loadAmps) && loadAmps >= LOAD_USED_A) {
      _s.loadUsed = true;
    }
    if (r.hasCutoff) {
      const float v = volts(r.cutoff);
      if (v < 8.0f || v > 32.0f) {
        _s.cutoffVolts = 0.0f;  // no battery's voltage: the controller has no cut-off, or the register is another one
      } else if ((v > SOLAR_24V_SYSTEM_MIN_V) == (batteryVolts > SOLAR_24V_SYSTEM_MIN_V)) {
        _s.cutoffVolts = v;  // of the battery's own bank
      }
    }
    if (r.hasState) {
      const uint8_t unseenPolls = (uint8_t)(FRESH_POLLS - 1 - _s.stateFresh);  // since the last one that had it
      if (unseenPolls > GAP_POLLS) {
        _s.nearPolls = 0;
        _s.clearing = false;
      }
      _s.state = r.state;
      _s.stateFresh = FRESH_POLLS;
      noteState(batteryVolts, nowMs);
    }
    // The faults since the last daily report (`since`) are of the words that this poll read: what is
    // on, and what the controller's day shows that the report had not already told. (That day ends
    // after dark, the report's in the night.)
    if (r.hasLive) {
      _s.live = r.live;
      _s.liveFresh = keepKnown(&_s.live) ? FAULTS_FRESH_POLLS : (uint8_t)0;
      _s.since = joined(_s.since, _s.live);
    }
    if (r.hasDay) {
      _s.day = r.day;
      _s.dayFresh = keepKnown(&_s.day) ? FAULTS_FRESH_POLLS : (uint8_t)0;
      _s.dayReported = shared(_s.dayReported, _s.day);
      _s.since = joined(_s.since, without(_s.day, _s.dayReported));
    }
    if (r.hasLive || r.hasDay) {
      // What ended can raise an alarm again when it comes back.
      _s.faultsTold &= conditionsOf(faultsNow(), true);
    }
    if (r.hasSweep) {
      noteSweep(r);
    }
    if (r.hasTemps) {
      noteTemps(r);
    }
    if (r.hasCharge && r.chargeTenths <= TOTAL_TENTHS_MAX) {
      _s.chargeTenths = r.chargeTenths;
      _s.chargeFresh = FRESH_POLLS;
    }
    if (r.hasLoad && r.loadTenths <= TOTAL_TENTHS_MAX) {
      _s.loadTenths = r.loadTenths;
      _s.loadFresh = FRESH_POLLS;
    }
  }

  // What the server still has to be told, one event at a time, until told() says that it was.
  Event owed() const {
    if (_s.loadUsed && _s.cut != _s.cutTold) {
      return _s.cut == CUT_OFF ? EVENT_CUT
             : _s.cut == CUT_NEAR ? EVENT_NEAR
             : _s.cutTold == CUT_OFF ? EVENT_ON : EVENT_CLEAR;
    }
    return (conditionsOf(faultsNow(), true) & ~_s.faultsTold) != 0 ? EVENT_FAULT : EVENT_NONE;
  }
  void told(Event event) {
    if (event == EVENT_FAULT) {
      _s.faultsTold = conditionsOf(faultsNow(), true);
    } else if (event != EVENT_NONE) {
      _s.cutTold = _s.cut;
    }
  }

  Cut cut() const { return (Cut)_s.cut; }
  bool stateKnown() const { return _s.stateFresh > 0; }
  uint8_t state() const { return _s.state; }
  // LOAD's cut-off in volts as it was last read, 0 where it is not known. It is a setting: one that
  // was read hours ago says more than none, and the warning goes by it too (noteState()).
  float cutoffVolts() const { return _s.cutoffVolts; }
  // The faults and alarms that are on, or were on in the controller's present day.
  Words faultsNow() const { return joined(_s.live, _s.day); }

  // The day so far, into the daily report's solar block as "chg". Without a link (`linkUp` false)
  // only what the day brought before it went down, and nothing of how the charger stands now. There
  // is no "chg" where nothing was read.
  void writeDay(JsonObject solar, bool linkUp) const {
    JsonObject out = solar["chg"].to<JsonObject>();
    if (linkUp && stateKnown()) {
      out["ls"] = _s.state;
      // Not while LOAD is off for another reason, or starts up: the cut-off has no say in that,
      // and `cut` is of before it (it stays for EVENT_ON and EVENT_CLEAR).
      if (_s.cut != CUT_NONE && _s.state >= LOAD_STATE_ON && _s.state <= LOAD_STATE_LVD) {
        out["cut"] = _s.cut;
      }
    }
    if (linkUp && cutoffVolts() > 0.0f) {
      out["lvd"] = rounded(cutoffVolts(), 100.0);
    }
    // All zero says that there were none. Where not all of them could be read lately, only those that
    // were seen are told, with a mark that there may be others, and without any there is no "flt".
    const bool allRead = linkUp && _s.liveFresh > 0 && _s.dayFresh > 0;
    if (allRead || any(_s.since)) {
      writeWords(_s.since, out["flt"].to<JsonArray>());
      if (!allRead) {
        out["fltp"] = 1;
      }
    }
    if (linkUp && _s.chargeFresh > 0 && _s.loadFresh > 0) {
      out["ai"] = _s.chargeTenths;
      out["ao"] = _s.loadTenths;
    }
    if (_s.sweepRead) {
      out["pm"] = rounded(watts(_s.best.pmax), 10.0);
      out["vmp"] = rounded(volts(_s.best.vmp), 10.0);
      out["voc"] = rounded(volts(_s.best.voc), 10.0);
    }
    if (_s.ambientRead) {
      writeRange(_s.ambientMin, _s.ambientMax, out["ta"].to<JsonArray>());
    }
    if (_s.heatsinkRead) {
      out["th"] = _s.heatsinkMax;
    }
    if (_s.remoteRead) {
      writeRange(_s.remoteMin, _s.remoteMax, out["tb"].to<JsonArray>());
    }
    if (out.size() == 0) {
      solar.remove("chg");
    }
  }
  // The daily report went out: a new day begins.
  void finishDay() {
    _s.dayReported = joined(_s.day, _s.since);
    _s.since = words(0, 0, 0);
    _s.liveFresh = _s.dayFresh = 0;
    _s.sweepRead = _s.ambientRead = _s.heatsinkRead = _s.remoteRead = false;
  }

  static void writeWords(const Words &w, JsonArray out) {
    out.add(w.array);
    out.add(w.load);
    out.add(w.alarms);
  }

 private:
  struct Sweep {
    uint16_t vmp, pmax, voc;
  };
  // All zero: nothing known.
  struct State {
    // LOAD
    float cutoffVolts;
    uint32_t clearSinceMs;
    uint8_t state, stateFresh;  // "fresh": for how many polls more it is the present one
    uint8_t cut, cutTold, nearPolls;
    bool loadUsed, clearing;
    // Faults
    Words live, day, since, dayReported;
    uint8_t liveFresh, dayFresh;  // 0 also from a report to the next read, and where not all was understood
    uint32_t faultsTold;          // the conditions that an alarm went out for
    // The rest
    uint32_t chargeTenths, loadTenths;
    uint8_t chargeFresh, loadFresh;
    Sweep last, best;
    bool sweepSeen, sweepRead;
    bool ambientRead, heatsinkRead, remoteRead;
    int8_t ambientMin, ambientMax, heatsinkMax, remoteMin, remoteMax;
  };

  static void age(uint8_t *fresh) {
    if (*fresh > 0) {
      --*fresh;
    }
  }

  void noteState(float batteryVolts, uint32_t nowMs) {
    switch (_s.state) {
      case LOAD_STATE_LVD:
        setCut(CUT_OFF);
        return;
      case LOAD_STATE_LVD_WARNING:
        setCut(CUT_NEAR);
        return;
      case LOAD_STATE_ON:
        break;
      default:
        // Starting up, or off for another reason: the cut-off has no say in it.
        _s.nearPolls = 0;
        _s.clearing = false;
        return;
    }
    if (_s.cut == CUT_OFF) {
      setCut(CUT_NONE);
    }
    // The last cut-off that was read counts, however long ago: the charger may stop to give it while
    // the battery is as low as before. Where none is known, LOAD's state alone counts: on without a
    // warning is clear.
    const bool known = _s.cutoffVolts > 0.0f;
    const float bank = _s.cutoffVolts > SOLAR_24V_SYSTEM_MIN_V ? 2.0f : 1.0f;
    const float scale = _s.cutoffVolts > LITHIUM_CUTOFF_V * bank ? 0.5f * bank : bank;
    const float above = batteryVolts - _s.cutoffVolts;
    if (_s.cut == CUT_NONE) {
      _s.nearPolls = known && above <= NEAR_V * scale ? (uint8_t)(_s.nearPolls + 1) : (uint8_t)0;
      if (_s.nearPolls >= NEAR_POLLS) {
        setCut(CUT_NEAR);
      }
    } else if (known && above < CLEAR_V * scale) {
      _s.clearing = false;
    } else if (!_s.clearing) {
      _s.clearing = true;
      _s.clearSinceMs = nowMs;
    } else if ((uint32_t)(nowMs - _s.clearSinceMs) >= CLEAR_SEC * 1000UL) {
      setCut(CUT_NONE);
    }
  }
  void setCut(Cut cut) {
    _s.cut = cut;
    _s.nearPolls = 0;
    _s.clearing = false;
  }

  // A sweep counts when it is a new one. The registers keep the last sweep for as long as no other
  // is made, so that one seen again, or found at the client's start, says nothing of today's panel.
  void noteSweep(const Reads &r) {
    const bool fresh = _s.sweepSeen && (r.vmp != _s.last.vmp || r.pmax != _s.last.pmax || r.voc != _s.last.voc);
    _s.sweepSeen = true;
    _s.last.vmp = r.vmp;
    _s.last.pmax = r.pmax;
    _s.last.voc = r.voc;
    // The voltage without load is the highest that a panel gives (a volt for what changed during the
    // sweep), and with none at all there was no sweep.
    if (!fresh || r.voc == 0 || volts(r.voc) > 90.0f || volts(r.vmp) > volts(r.voc) + 1.0f) {
      return;
    }
    if (!_s.sweepRead || r.pmax > _s.best.pmax) {
      _s.best = _s.last;
      _s.sweepRead = true;
    }
  }

  void noteTemps(const Reads &r) {
    const int8_t heatsink = (int8_t)r.heatsink, ambient = (int8_t)r.ambient, remote = (int8_t)r.remote;
    if (plausibleCelsius(heatsink)) {
      if (!_s.heatsinkRead || heatsink > _s.heatsinkMax) _s.heatsinkMax = heatsink;
      _s.heatsinkRead = true;
    }
    if (plausibleCelsius(ambient)) {
      if (!_s.ambientRead || ambient < _s.ambientMin) _s.ambientMin = ambient;
      if (!_s.ambientRead || ambient > _s.ambientMax) _s.ambientMax = ambient;
      _s.ambientRead = true;
    }
    if (r.remote != SS_REMOTE_TEMP_NONE && plausibleCelsius(remote)) {
      if (!_s.remoteRead || remote < _s.remoteMin) _s.remoteMin = remote;
      if (!_s.remoteRead || remote > _s.remoteMax) _s.remoteMax = remote;
      _s.remoteRead = true;
    }
  }
  static void writeRange(int8_t least, int8_t most, JsonArray out) {
    out.add(least);
    out.add(most);
  }

  State _s;
};

// ============================================================================
// The alarm's note and its text
// ============================================================================

// The "alert" of a solar alarm note (y "solar") for each event, by its number.
static const char *const EVENT_NAMES[] = {"", "load_cut_near", "load_cut", "load_cut_clear", "load_on", "charger_fault"};

struct Alert {
  Event event;
  float batteryVolts;  // 0: not given
  float cutoffVolts;   // 0: not given
  Words faults;        // EVENT_FAULT: the faults and alarms that are on
};

// The client's note, beside who it is of and when: the event, the cut-off or the faults.
inline void writeAlert(Event event, const Watch &watch, JsonObject out) {
  out["alert"] = EVENT_NAMES[event];
  if (event == EVENT_FAULT) {
    Watch::writeWords(watch.faultsNow(), out["flt"].to<JsonArray>());
  } else if (watch.cutoffVolts() > 0.0f) {
    out["lvd"] = rounded(watch.cutoffVolts(), 100.0);
  }
}

inline float readVolts(JsonVariantConst in) {
  const float v = in | 0.0f;
  return isfinite(v) && v >= 5.0f && v <= 40.0f ? v : 0.0f;
}
// False where it is no such list, or not all of it was understood.
inline bool readWords(JsonVariantConst in, Words *out) {
  JsonArrayConst list = in.as<JsonArrayConst>();
  if (list.size() != 3 || !list[0].is<uint16_t>() || !list[1].is<uint16_t>() || !list[2].is<uint32_t>()) {
    *out = words(0, 0, 0);
    return false;
  }
  *out = words(list[0].as<uint16_t>(), list[1].as<uint16_t>(), list[2].as<uint32_t>());
  return keepKnown(out);
}

// False where the note is another alarm's.
inline bool readAlert(JsonObjectConst note, Alert *out) {
  const char *name = note["alert"] | "";
  memset(out, 0, sizeof(*out));
  for (uint8_t i = EVENT_NEAR; i <= EVENT_FAULT; ++i) {
    if (strcmp(name, EVENT_NAMES[i]) == 0) {
      out->event = (Event)i;
    }
  }
  if (out->event == EVENT_NONE) {
    return false;
  }
  out->batteryVolts = readVolts(note["bv"]);
  out->cutoffVolts = readVolts(note["lvd"]);
  readWords(note["flt"], &out->faults);
  return true;
}

// The text of an alarm, in `size` characters (160 on the server). `site` is the site's name or the
// client's id.
inline void describeAlert(const Alert &a, const char *site, char *out, size_t size) {
  char battery[24] = "", cutoff[24] = "";
  if (a.batteryVolts > 0.0f) {
    snprintf(battery, sizeof(battery), "battery %.1fV", (double)a.batteryVolts);
  }
  if (a.cutoffVolts > 0.0f) {
    snprintf(cutoff, sizeof(cutoff), "%.1fV", (double)a.cutoffVolts);
  }
  const char *open = battery[0] ? " (" : "", *close = battery[0] ? ")" : "";
  int n = 0;
  switch (a.event) {
    case EVENT_NEAR:
      if (cutoff[0]) {
        n = snprintf(out, size, "%s: %s%sat %s the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.",
                     site, battery, battery[0] ? "; " : "", cutoff);
      } else {
        n = snprintf(out, size, "%s: %s%sthe solar charger is about to switch its LOAD output off, and this TankAlarm with it if LOAD feeds it.",
                     site, battery, battery[0] ? "; " : "");
      }
      if (n < 0 || (size_t)n >= size) {
        snprintf(out, size, "%.47s: the solar charger is close to switching its LOAD output off%s%s%s.", site, open, battery, close);
      }
      break;
    case EVENT_CUT:
      snprintf(out, size, "%.47s: the solar charger switched its LOAD output off%s%s%s%s%s.", site, open, battery,
               battery[0] && cutoff[0] ? ", cut-off " : "", battery[0] ? cutoff : "", close);
      break;
    case EVENT_CLEAR:
      snprintf(out, size, "%.47s: %s%sclear of the solar charger's LOAD cut-off%s%s again.", site, battery,
               battery[0] ? ", " : "", cutoff[0] ? " at " : "", cutoff);
      break;
    case EVENT_ON:
      snprintf(out, size, "%.47s: the solar charger's LOAD output is on again%s%s%s.", site, open, battery, close);
      break;
    case EVENT_FAULT: {
      // The conditions in the room that the rest leaves.
      char named[128];
      n = snprintf(out, size, "%.47s: the solar charger reports: %s%s%s.", site, open, battery, close);
      const size_t room = n >= 0 && (size_t)n < size ? size - (size_t)n : 1;
      nameConditions(conditionsOf(a.faults, true), named, room < sizeof(named) ? room : sizeof(named));
      snprintf(out, size, "%.47s: the solar charger reports: %s%s%s%s.", site, named[0] ? named : "a fault", open, battery, close);
      break;
    }
    default:
      snprintf(out, size, "%.47s: solar charger alarm.", site);
      break;
  }
}

// ============================================================================
// What the server keeps of a client's charger
// ============================================================================

// An alarm that says the same as the last text did within this time gets no other: the client
// restarted and found it anew, or its note came twice.
static const uint32_t REPEAT_SEC = 12UL * 3600UL;

// Between two reports whose totals of amp hours are compared, and the most that the controller
// (15 A) can have moved in that time.
static const uint32_t TOTALS_APART_MIN_SEC = 3600UL;
static const uint32_t TOTALS_APART_MAX_SEC = 90UL * 86400UL;
static const uint32_t TENTHS_PER_HOUR_MAX = 200UL;

// In RAM. All zero: nothing was heard of a charger. The times are UTC seconds, of the notes, which
// need not arrive in their order: each part is of the newest note that has it.
struct Record {
  // How LOAD stands
  uint32_t cutAt;      // the time of the note that says it
  uint8_t cut;         // Cut
  uint8_t state;       // SolarLoadState + 1; 0: no note has said it
  // Its cut-off
  uint32_t cutoffAt;
  float cutoffVolts;   // 0: not known
  // The faults: for each condition the time of the newest note, a daily report or an alarm, that
  // told of it (0: none did); and the newest daily report that had read all of them, with those it
  // names: the others were over by then. One that did not read all of them says no such thing.
  uint32_t faultAt[CONDITION_COUNT];
  uint32_t faultsReadAt, faultsReadSet;
  // The last daily report's
  uint32_t dayAt;  // its time
  bool sweepRead, ambientRead, heatsinkRead, remoteRead;
  int8_t ambientMin, ambientMax, heatsinkMax, remoteMin, remoteMax;
  float sweepWatts, sweepVmp, sweepVoc;
  uint32_t chargeTenths, loadTenths;  // in the hours up to it ...
  uint16_t totalsHours;               // ... 0: not known
  // The last texts
  uint32_t cutTextAt, faultTextAt;
  uint8_t cutText;           // Event
  uint32_t faultTextSet;     // conditions
};

inline Cut cutOf(Event event) { return event == EVENT_CUT ? CUT_OFF : event == EVENT_NEAR ? CUT_NEAR : CUT_NONE; }

// What a note of time `at` says of LOAD, into the record, unless a newer one has said it.
inline void noteLoad(uint8_t state, uint8_t cut, uint32_t at, Record *r) {
  if (at >= r->cutAt) {
    r->cutAt = at;
    r->state = (uint8_t)(1 + state);
    r->cut = cut;
  }
}
// And of its cut-off (0: nothing).
inline void noteCutoff(float cutoffVolts, uint32_t at, Record *r) {
  if (cutoffVolts > 0.0f && at >= r->cutoffAt) {
    r->cutoffAt = at;
    r->cutoffVolts = cutoffVolts;
  }
}

// And of the charger's faults.
inline void noteFaults(uint32_t set, uint32_t at, Record *r) {
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (((set >> i) & 1u) != 0 && at > r->faultAt[i]) {
      r->faultAt[i] = at;
    }
  }
}
// The faults that the last daily report named, and those of the alarms since.
inline uint32_t faultsOf(const Record &r) {
  uint32_t set = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (r.faultAt[i] != 0 && r.faultAt[i] >= r.dayAt) {
      set |= 1ul << i;
    }
  }
  return set;
}

// An alarm of time `at`, into the record.
inline void noteAlert(const Alert &a, uint32_t at, Record *r) {
  if (a.event == EVENT_FAULT) {
    noteFaults(conditionsOf(a.faults, false), at, r);
  } else {
    noteLoad(a.event == EVENT_CUT ? LOAD_STATE_LVD : LOAD_STATE_ON, cutOf(a.event), at, r);
    noteCutoff(a.cutoffVolts, at, r);
  }
}

// Whether an alarm that asks for a text and an email gets them, at `now`; after noteAlert(). One
// that came late does not where a newer note says otherwise: it would say the opposite of the site
// page. (A daily report that could not read what the alarm is about says nothing of it.) Nor does
// one that says what the last text said a short time ago (REPEAT_SEC). The client's other alarms
// have no part in it.
inline bool wantsText(const Alert &a, uint32_t at, uint32_t now, Record *r) {
  if (a.event == EVENT_FAULT) {
    const uint32_t set = conditionsOf(a.faults, true);
    if (at < r->faultsReadAt && (set & r->faultsReadSet) == 0) {
      return false;
    }
    const bool recent = r->faultTextAt != 0 && (uint32_t)(now - r->faultTextAt) < REPEAT_SEC;
    if (recent && (set & ~r->faultTextSet) == 0) {
      return false;
    }
    r->faultTextSet = recent ? r->faultTextSet | set : set;
    r->faultTextAt = now;
    return true;
  }
  // "On again" is also over where LOAD is off for another reason than the battery.
  const bool off = r->state > 1 + LOAD_STATE_LVD_WARNING;
  if ((at < r->cutAt && (r->cut != cutOf(a.event) || (a.event == EVENT_ON && off))) ||
      (r->cutTextAt != 0 && r->cutText == a.event && (uint32_t)(now - r->cutTextAt) < REPEAT_SEC)) {
    return false;
  }
  r->cutText = a.event;
  r->cutTextAt = now;
  return true;
}

inline bool readRange(JsonVariantConst in, int8_t *least, int8_t *most) {
  JsonArrayConst list = in.as<JsonArrayConst>();
  if (list.size() != 2 || !list[0].is<int8_t>() || !list[1].is<int8_t>()) {
    return false;
  }
  *least = list[0].as<int8_t>();
  *most = list[1].as<int8_t>();
  return plausibleCelsius(*least) && plausibleCelsius(*most) && *least <= *most;
}

// A daily report's "chg", of time `at`, into the record. False for a report that is not newer than
// the last one: of that, only LOAD's state, its cut-off and the faults are taken, where no newer
// note had them.
inline bool noteDay(JsonObjectConst chg, uint32_t at, Record *r) {
  if (chg.isNull()) {
    return false;
  }
  const uint8_t state = chg["ls"] | (uint8_t)0xFF, cut = chg["cut"] | (uint8_t)CUT_NONE;
  if (state <= LOAD_STATE_DISCONNECT) {
    noteLoad(state, cut <= CUT_OFF ? cut : (uint8_t)CUT_NONE, at, r);
  }
  noteCutoff(readVolts(chg["lvd"]), at, r);
  Words faults;
  const bool allRead = readWords(chg["flt"], &faults) && chg["fltp"].isNull();
  const uint32_t set = conditionsOf(faults, false);
  noteFaults(set, at, r);
  if (allRead && at > r->faultsReadAt) {
    r->faultsReadAt = at;
    r->faultsReadSet = set;
  }
  if (at <= r->dayAt) {
    return false;
  }
  r->dayAt = at;
  r->sweepWatts = chg["pm"] | -1.0f;
  r->sweepVmp = chg["vmp"] | 0.0f;
  r->sweepVoc = chg["voc"] | 0.0f;
  r->sweepRead = r->sweepWatts >= 0.0f && r->sweepWatts <= 1000.0f && r->sweepVmp >= 0.0f && r->sweepVmp <= 100.0f &&
                 r->sweepVoc >= 0.0f && r->sweepVoc <= 100.0f;
  r->ambientRead = readRange(chg["ta"], &r->ambientMin, &r->ambientMax);
  r->remoteRead = readRange(chg["tb"], &r->remoteMin, &r->remoteMax);
  r->heatsinkRead = chg["th"].is<int8_t>() && plausibleCelsius(chg["th"].as<int8_t>());
  r->heatsinkMax = r->heatsinkRead ? chg["th"].as<int8_t>() : (int8_t)0;
  return true;
}

// The amp hours of the time up to a daily report: its totals less those of the report before. The
// server keeps those three (`charge`, `load` and `since`, 0 for none) in its flash, so that a
// restart costs no day; they are the report's afterwards. No figure where the totals do not follow
// on from each other: the counters were cleared, or the controller was replaced.
inline void noteTotals(JsonObjectConst chg, uint32_t at, uint32_t *charge, uint32_t *load, uint32_t *since, Record *r) {
  r->totalsHours = 0;
  if (!chg["ai"].is<uint32_t>() || !chg["ao"].is<uint32_t>() || at <= *since) {
    return;
  }
  const uint32_t nowCharge = chg["ai"].as<uint32_t>(), nowLoad = chg["ao"].as<uint32_t>();
  if (*since != 0 && nowCharge >= *charge && nowLoad >= *load) {
    const uint32_t apart = at - *since;
    const uint32_t most = (uint32_t)((uint64_t)apart * TENTHS_PER_HOUR_MAX / 3600UL);
    if (apart >= TOTALS_APART_MIN_SEC && apart <= TOTALS_APART_MAX_SEC && nowCharge - *charge <= most &&
        nowLoad - *load <= most) {
      r->chargeTenths = nowCharge - *charge;
      r->loadTenths = nowLoad - *load;
      r->totalsHours = (uint16_t)((apart + 1800UL) / 3600UL);
    }
  }
  *charge = nowCharge;
  *load = nowLoad;
  *since = at;
}

// For the site page: "chg" of the client's entry. Nothing where nothing was heard of a charger.
inline void writePage(const Record &r, JsonObject client) {
  uint32_t at = r.cutAt > r.dayAt ? r.cutAt : r.dayAt;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    at = at > r.faultAt[i] ? at : r.faultAt[i];
  }
  if (at == 0) {
    return;
  }
  JsonObject out = client["chg"].to<JsonObject>();
  out["at"] = at;
  // Not known where the last daily report could not read it: what was said before that is of
  // another time.
  if (r.state > 0 && r.cutAt >= r.dayAt) {
    out["ls"] = r.state - 1;
    if (r.cut != CUT_NONE) {
      out["cut"] = r.cut;
    }
  }
  if (r.cutoffVolts > 0.0f) {
    out["lvd"] = rounded(r.cutoffVolts, 100.0);
  }
  // The faults by name, "" where there are none. Where the last daily report could not read all of
  // them, those that are known, with a mark that there may be others; nothing where none is.
  const uint32_t faults = faultsOf(r);
  const bool allRead = r.faultsReadAt >= r.dayAt;
  if (faults != 0 || (allRead && r.dayAt != 0)) {
    char named[200];
    nameConditions(faults, named, sizeof(named));
    out["flt"] = named;
    if (alertsOf(faults) != 0) {
      out["al"] = 1;
    }
    if (!allRead) {
      out["fltp"] = 1;
    }
  }
  if (r.totalsHours > 0) {
    out["ai"] = r.chargeTenths;
    out["ao"] = r.loadTenths;
    out["ah"] = r.totalsHours;
  }
  if (r.sweepRead) {
    out["pm"] = rounded(r.sweepWatts, 10.0);
    out["vmp"] = rounded(r.sweepVmp, 10.0);
    out["voc"] = rounded(r.sweepVoc, 10.0);
  }
  if (r.ambientRead) {
    JsonArray range = out["ta"].to<JsonArray>();
    range.add(r.ambientMin);
    range.add(r.ambientMax);
  }
  if (r.heatsinkRead) {
    out["th"] = r.heatsinkMax;
  }
  if (r.remoteRead) {
    JsonArray range = out["tb"].to<JsonArray>();
    range.add(r.remoteMin);
    range.add(r.remoteMax);
  }
}

}  // namespace charger

#endif  // TANKALARM_CHARGER_WATCH_H
