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
 * polls. What LOAD's call for is sent before the others are read, and the controller's own warning
 * before its cut-off is: a client that runs from LOAD may have little time left. The client reads
 * only after a poll that succeeded, and stops at the first request that gets no answer
 * (SolarManager::lastPollClean() says why). A register that the controller refuses is passed over,
 * and one that never answers costs a few rounds, not all. What was read before either counts.
 *
 * What the client makes of them (Watch), and tells the server:
 *
 *   - LOAD's cut-off. At a low battery the controller switches LOAD off, and with it whatever runs
 *     from it, often the TankAlarm itself, which then says nothing more. So an alarm goes out
 *     before that: "load_cut_near" when the controller gives its own warning, or when the battery
 *     is within NEAR_V of the cut-off at two polls in a row, because the controller's warning can
 *     be over between two polls (at more of them where they come within NEAR_SEC). "load_cut_clear"
 *     follows once the battery has kept CLEAR_V above the cut-off for CLEAR_SEC. "load_cut" says
 *     that LOAD went off at the cut-off, and "load_on" that it has been on again for CLEAR_SEC, also
 *     where the note of the first was lost: the client can say those two only where it does not run
 *     from LOAD.
 *     Nothing of this is said while no current was seen at LOAD since the client's start.
 *     The battery's voltage and the cut-off are read on the same scale, so the unsettled x100 /
 *     x96.667 question does not touch the comparison, and the margins by 3 % only, but for a cut-off
 *     just above LITHIUM_CUTOFF_V where the settings do not tell the battery's kind (see there). The
 *     cut-off can move with the current that LOAD gives (CUTOFF_AMPS).
 *   - the faults and alarms (CONDITIONS), as they are now and as the controller keeps them for its
 *     day. The ones that need someone raise "charger_fault" once, when they appear, and the alarm
 *     names those alone that no alarm has named; the others are only in the daily report.
 *   - in the daily report's solar block, as "chg": LOAD's state and cut-off, and since the report
 *     before the faults, the amp hours, the best sweep and the temperatures (writeDay()). The amp
 *     hours are what the controller's totals grew by from read to read, with the hours of it.
 *
 * The server keeps what it was told of each client's charger (Record), in RAM, for the site page
 * (writePage()) and to decide which alarms get a text and an email (wantsText()), and words them
 * (describeAlert()). A text or an email that its Notecard did not take is kept, each by itself, to
 * be tried again (Owed), and each with the site that its note gave (Owed::site): a later try has
 * no note, and a newer note of another site is not what it is of.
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
// Some of the three: a bit for each.
enum WordSet : uint8_t { WORD_ARRAY = 1, WORD_LOAD = 2, WORD_ALARMS = 4, ALL_WORDS = 7 };
static const uint8_t WORD_COUNT = 3;

// Those of the words that are in `set`, the others empty.
inline Words only(const Words &w, uint8_t set) {
  return words((set & WORD_ARRAY) != 0 ? w.array : (uint16_t)0, (set & WORD_LOAD) != 0 ? w.load : (uint16_t)0,
               (set & WORD_ALARMS) != 0 ? w.alarms : 0ul);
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
// The words but for those in `set`, which are empty.
inline Words without(const Words &w, uint8_t set) { return only(w, (uint8_t)(ALL_WORDS & ~set)); }
inline bool any(const Words &w) { return w.array != 0 || w.load != 0 || w.alarms != 0; }

// Keeps of the words only what can be one: a bit without a meaning says that the register holds
// something else, and then nothing of that word is taken. Returns the set of those that are kept.
inline uint8_t keepKnown(Words *w) {
  uint8_t known = 0;
  known |= (w->array & ~SS_ARRAY_FAULT_KNOWN) == 0 ? WORD_ARRAY : 0;
  known |= (w->load & ~SS_LOAD_FAULT_KNOWN) == 0 ? WORD_LOAD : 0;
  known |= (w->alarms & ~SS_ALARM_KNOWN) == 0 ? WORD_ALARMS : 0;
  *w = only(*w, known);
  return known;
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
// Room for all of them by their names at once, with the commas between them and the end mark
// (nameConditions(); tests/host/charger_watch holds it against CONDITIONS).
static const size_t CONDITION_NAMES_MAX = 441;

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

// Of the words, the bits of the conditions in a set.
inline Words bitsOf(uint32_t set, const Words &w) {
  Words bits = words(0, 0, 0);
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (((set >> i) & 1u) != 0) {
      bits = joined(bits, words(CONDITIONS[i].array, CONDITIONS[i].load, CONDITIONS[i].alarms));
    }
  }
  return shared(w, bits);
}

// Their names, with commas, in `size` characters: those that do not fit are counted ("+2 more"), and
// CONDITION_NAMES_MAX has room for any set of them.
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

// What was read after a poll: each part with its mark.
struct Reads {
  bool hasState, hasCutoff, hasSweep, hasHeatsink, hasAmbient, hasRemote, hasCharge, hasLoad;
  uint8_t state;        // SolarLoadState
  uint16_t cutoff;      // raw
  Words live, day;      // the faults and alarms now, and of the controller's day ...
  uint8_t liveRead, dayRead;           // ... which of the words (WordSet); the others are empty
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
  // A round ends as well where the reader makes no request (SolarManager::EXTRA_READ_NOT_ASKED: the
  // answers before it took all the time that the reads beside a poll have). That says nothing of the
  // register: it counts as no round without an answer, and a group of which nothing was asked for
  // keeps its turn.
  static const uint8_t SILENT_ROUNDS = 3;

  Rounds() : _turn(0), _lap(0), _cutoffLeft(false) {
    _state.silent = _state.rest = 0;
    _cutoff.silent = _cutoff.rest = 0;
  }

  // The reads after a poll that succeeded (SolarManager::lastPollClean()) come in two parts, and
  // what the first calls for goes out before the second: a request without an answer takes up to 4
  // seconds, and a client that runs from LOAD may not have them. `Bus` is the SolarManager.
  // The first part is LOAD's state and its cut-off, ...
  template <class Bus>
  Reads readLoad(Bus &bus) {
    Reads r;
    memset(&r, 0, sizeof(r));
    uint16_t word = 0;
    const SolarManager::ExtraRead got = readFirst(bus, SS_REG_LOAD_STATE, &_state, &word);
    if (got == SolarManager::EXTRA_READ_OK && word <= LOAD_STATE_DISCONNECT) {
      r.hasState = true;
      r.state = (uint8_t)word;
    }
    // The controller's own warning needs no cut-off, and LOAD can go off at any moment: the cut-off
    // is left to the second part.
    _cutoffLeft = r.hasState && r.state == LOAD_STATE_LVD_WARNING;
    if (!over(got) && !_cutoffLeft) {
      readCutoff(bus, &r);
    }
    return r;
  }

  // ... and the second the group whose turn it is, after a cut-off that the first left. Not where the
  // first ended without an answer: the group would lose its turn, which it keeps too where that
  // cut-off gets none, and where no request of its own was made. The turn goes on where a read of
  // the group itself fails, so that one group cannot keep the others from being read.
  template <class Bus>
  Reads readGroup(Bus &bus) {
    Reads r;
    memset(&r, 0, sizeof(r));
    if (_cutoffLeft && !readCutoff(bus, &r)) {
      return r;
    }
    const uint8_t turn = _turn;
    Asked<Bus> asked = {bus, false};
    uint16_t w[6] = {0, 0, 0, 0, 0, 0};
    switch (turn) {
      case 0: {
        static const uint16_t LIVE[4] = {SS_REG_ARRAY_FAULT, SS_REG_LOAD_FAULT, SS_REG_ALARM_HI, SS_REG_ALARM_LO};
        r.liveRead = readFaults(asked, LIVE, &r.live);
        break;
      }
      case 1: {
        static const uint16_t DAY[4] = {SS_REG_ARRAY_FAULT_DAILY, SS_REG_LOAD_FAULT_DAILY, SS_REG_ALARM_DAILY_HI,
                                        SS_REG_ALARM_DAILY_LO};
        r.dayRead = readFaults(asked, DAY, &r.day);
        break;
      }
      case 2: {
        // All three a second time: where one of them changed, a new sweep came in between, and the
        // three may not be of one sweep. The first alone would not show a sweep that gave the same
        // voltage with another power. (The totals' high words are read twice for the like, below.)
        static const uint16_t SWEEP[6] = {SS_REG_SWEEP_VMP, SS_REG_SWEEP_PMAX, SS_REG_SWEEP_VOC,
                                          SS_REG_SWEEP_VMP, SS_REG_SWEEP_PMAX, SS_REG_SWEEP_VOC};
        r.hasSweep = readAll(asked, SWEEP, 6, w) && w[0] == w[3] && w[1] == w[4] && w[2] == w[5];
        r.vmp = w[0];
        r.pmax = w[1];
        r.voc = w[2];
        break;
      }
      case 3: {
        static const uint16_t TEMPS[3] = {SS_REG_HEATSINK_TEMP, SS_REG_AMBIENT_TEMP, SS_REG_REMOTE_TEMP};
        const uint8_t read = readEach(asked, TEMPS, 3, w);
        r.hasHeatsink = (read & 1u) != 0;
        r.hasAmbient = (read & 2u) != 0;
        r.hasRemote = (read & 4u) != 0;
        r.heatsink = (uint8_t)(w[0] & 0xFF);
        r.ambient = (uint8_t)(w[1] & 0xFF);
        r.remote = (uint8_t)(w[2] & 0xFF);
        break;
      }
      case 4: {
        static const uint16_t CHARGE[3] = {SS_REG_CHARGE_AH_HI, SS_REG_CHARGE_AH_LO, SS_REG_CHARGE_AH_HI};
        r.hasCharge = readAll(asked, CHARGE, 3, w) && w[0] == w[2];
        r.chargeTenths = ((uint32_t)w[0] << 16) | w[1];
        break;
      }
      default: {
        static const uint16_t LOAD[3] = {SS_REG_LOAD_AH_HI, SS_REG_LOAD_AH_LO, SS_REG_LOAD_AH_HI};
        r.hasLoad = readAll(asked, LOAD, 3, w) && w[0] == w[2];
        r.loadTenths = ((uint32_t)w[0] << 16) | w[1];
        break;
      }
    }
    if (asked.any) {
      _turn = (uint8_t)((turn + 1) % GROUPS);
      if (_turn == 0) {
        ++_lap;
      }
    }
    return r;
  }

 private:
  struct Answers {
    uint8_t silent;  // rounds in a row in which the register gave no answer
    uint8_t rest;    // rounds that still go without it
  };
  // The bus, and whether a request was made of it.
  template <class Bus>
  struct Asked {
    Bus &bus;
    bool any;
    SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word) {
      const SolarManager::ExtraRead got = bus.readExtra(address, word);
      any = any || got != SolarManager::EXTRA_READ_NOT_ASKED;
      return got;
    }
  };
  // After these the round is over: a request that got no answer, and one that was not made.
  static bool over(SolarManager::ExtraRead got) {
    return got == SolarManager::EXTRA_READ_MISSED || got == SolarManager::EXTRA_READ_NOT_ASKED;
  }
  // One of the two registers that come before the groups; as if refused while it is left out.
  template <class Bus>
  static SolarManager::ExtraRead readFirst(Bus &bus, uint16_t address, Answers *a, uint16_t *word) {
    if (a->rest > 0) {
      --a->rest;
      return SolarManager::EXTRA_READ_REFUSED;
    }
    const SolarManager::ExtraRead got = bus.readExtra(address, word);
    if (got == SolarManager::EXTRA_READ_NOT_ASKED) {
      return got;  // nothing was asked of the register, so nothing is known of it
    }
    if (got != SolarManager::EXTRA_READ_MISSED) {
      a->silent = 0;
    } else if (a->silent + 1 < SILENT_ROUNDS) {
      ++a->silent;
    } else {
      a->rest = GROUPS - 1;
    }
    return got;
  }

  // LOAD's cut-off. False where the round is over: the request got no answer, or none was made.
  template <class Bus>
  bool readCutoff(Bus &bus, Reads *r) {
    const SolarManager::ExtraRead got = readFirst(bus, SS_REG_LOAD_CUTOFF, &_cutoff, &r->cutoff);
    r->hasCutoff = got == SolarManager::EXTRA_READ_OK;
    return !over(got);
  }

  // One request for each register, as the polls make them. Returns a bit for each that was given,
  // the first one's the lowest: after a refusal the next is asked for, and after a request without
  // an answer none. It begins with another one each time the group comes round, so that one that
  // never answers does not keep the others of its group from being read.
  template <class Bus>
  uint8_t readEach(Bus &bus, const uint16_t *addresses, uint8_t count, uint16_t *out) const {
    uint8_t read = 0;
    for (uint8_t n = 0; n < count; ++n) {
      const uint8_t i = (uint8_t)((_lap + n) % count);
      const SolarManager::ExtraRead got = bus.readExtra(addresses[i], &out[i]);
      if (over(got)) {
        break;
      }
      read |= (uint8_t)(got == SolarManager::EXTRA_READ_OK ? 1u << i : 0u);
    }
    return read;
  }
  // The words of faults, from the registers of the first two and of the alarms' two halves, which
  // count only together. Returns the set of those that were given.
  template <class Bus>
  uint8_t readFaults(Bus &bus, const uint16_t *addresses, Words *out) const {
    uint16_t w[4] = {0, 0, 0, 0};
    const uint8_t read = readEach(bus, addresses, 4, w);
    uint8_t set = 0;
    set |= (read & 1u) != 0 ? WORD_ARRAY : 0;
    set |= (read & 2u) != 0 ? WORD_LOAD : 0;
    set |= (read & 12u) == 12u ? WORD_ALARMS : 0;
    *out = only(words(w[0], w[1], ((uint32_t)w[2] << 16) | w[3]), set);
    return set;
  }
  // For registers that count only together: false, and no more requests, where one of them was not
  // given.
  template <class Bus>
  static bool readAll(Bus &bus, const uint16_t *addresses, uint8_t count, uint16_t *out) {
    for (uint8_t i = 0; i < count; ++i) {
      if (bus.readExtra(addresses[i], &out[i]) != SolarManager::EXTRA_READ_OK) {
        return false;
      }
    }
    return true;
  }

  uint8_t _turn, _lap;  // the group that is next, and how often all of them had their turn
  bool _cutoffLeft;     // the first part left the cut-off to the second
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
// The voltage of a lithium battery hardly moves between nearly full and nearly empty: half of it
// there, or it would be near on most nights. The client's settings say which battery it is
// (Chemistry). Where they do not tell, a cut-off above LITHIUM_CUTOFF_V makes it a lithium one too:
// a lead-acid battery's is hardly ever set so high. (12.8 V is above it also where the scale, see
// above, makes 12.37 V of it. One set between 12.3 V and 12.72 V is not, if these readings are 3 %
// low: the margins are then a lead-acid battery's, twice as wide, until its type is entered.)
static const float NEAR_V = 0.2f;
static const float CLEAR_V = 0.5f;
static const float LITHIUM_CUTOFF_V = 12.3f;
// What the client's settings say of the battery. They say AGM where nobody entered a type, so AGM
// tells nothing, and neither does a type that is no kind of 12 V or 24 V bank: the cut-off decides
// then. A lead-acid type that only a person can have set (flooded, gel, sealed) is taken at its
// word: its margins are a lead-acid battery's, however high its cut-off is set.
enum Chemistry : uint8_t {
  CHEMISTRY_UNKNOWN   = 0,
  CHEMISTRY_LEAD_ACID = 1,
  CHEMISTRY_LITHIUM   = 2
};
// So long between the first poll that shows "near" and the one that makes a warning of it. Polls come a
// minute apart by default, but can be set to 5 seconds, and one can be due right after the reading that
// the reader made at its start: a battery that sags while a pump starts is not one that runs down.
static const uint32_t NEAR_SEC = 30UL;
// Good news has to last for so long before it is told, that the battery is clear of the cut-off or that
// LOAD is on again; and if it does not last, its end is no news either. Long enough that a pump which
// starts and stops does not end and begin the warning each time, and that a battery which is worn out
// does not send an alarm with every cloud: LOAD then goes off, and comes on again with the sun, all day.
static const uint32_t CLEAR_SEC = 3600UL;
// Up to so many polls together that did not show how the battery stands to the cut-off change
// nothing about how long it has been near, or clear; after more both start over, as nobody saw what
// the battery did meanwhile. So does how long LOAD has been on, for polls that did not show it. Not at
// each one: on a line that loses one poll in five, an hour without a lost one hardly ever comes, and
// the warning would stay.
static const uint8_t GAP_POLLS = 3;
// The register has the cut-off that is in effect, and a controller can be set to lower it as LOAD
// gives more current (ER_icomp: at the most that OptaView sets, by 0.2 V for an ampere). So one that
// was read earlier stands only while the current is within so much of what it was then. What the
// TankAlarm itself takes moves by less.
static const float CUTOFF_AMPS = 1.0f;

// A figure counts as the charger's present one for this many polls: twice around the groups. The
// faults for ten times around: the controller keeps those of its day, so that one read later has
// them too.
static const uint8_t FRESH_POLLS = 2 * Rounds::GROUPS;
static const uint8_t FAULTS_FRESH_POLLS = 10 * Rounds::GROUPS;

// Totals above this are none: a controller reaches a million amp hours in no installation of ours,
// and the two words the wrong way round would.
static const uint32_t TOTAL_TENTHS_MAX = 10000000ul;
// More than the controller (15 A) can add to one of them in an hour.
static const uint32_t TENTHS_PER_HOUR_MAX = 200ul;
static const uint32_t HOUR_MS = 3600000ul;

inline bool plausibleCelsius(int16_t t) { return t >= -40 && t <= 120; }
inline double rounded(float value, double scale) { return round((double)value * scale) / scale; }

class Watch {
 public:
  Watch() { memset(&_s, 0, sizeof(_s)); }

  // A poll after which nothing more was read: it failed, or a request at its end got no answer. It
  // has no current of LOAD's either, so the cut-off that was read before stands no more
  // (CUTOFF_AMPS), until a poll shows that it does: a daily report in between names none.
  void missed() {
    if (_s.unseenPolls < 0xFF) {
      ++_s.unseenPolls;
    }
    _s.cutoffStands = false;
    age(&_s.stateFresh);
    for (uint8_t i = 0; i < WORD_COUNT; ++i) {
      age(&_s.liveFresh[i]);
      age(&_s.dayFresh[i]);
    }
  }

  // A poll, its battery voltage, its LOAD current (NAN where the poll did not read it) and what was
  // read of LOAD after it (Rounds::readLoad()). `nowMs`: when the poll's reading came to the client,
  // by its millis(), taken before those reads of LOAD: NEAR_SEC and CLEAR_SEC are between polls, and
  // an answer of LOAD's registers that takes seconds is no part of them. `battery`: what the
  // client's settings say that the battery is.
  void addLoad(float batteryVolts, float loadAmps, const Reads &r, Chemistry battery, uint32_t nowMs) {
    missed();
    if (isfinite(loadAmps) && loadAmps >= LOAD_USED_A) {
      _s.loadUsed = true;
    }
    _s.poll.ms = nowMs;
    _s.poll.batteryVolts = batteryVolts;
    _s.loadAmps = loadAmps;
    // With a current that was not read there is nothing to compare: false. Nor does a cut-off stand
    // for a battery of the other bank: the controller was put on a bank of 12 V after one of 24 V, or
    // the other way round, while the client went on. Until its cut-off is read again, the one from
    // before would be held against a battery that it is not of: every voltage of a 12 V battery is
    // below a 24 V bank's cut-off, and every voltage of a 24 V battery is clear of a 12 V bank's.
    _s.cutoffStands = fabsf(loadAmps - _s.cutoffAmps) <= CUTOFF_AMPS && ofBank(_s.cutoffVolts, batteryVolts);
    noteCutoff(r);
    if (r.hasState) {
      const bool wasOn = loadOn() && FRESH_POLLS - _s.stateFresh <= GAP_POLLS + 1;  // this poll is counted too
      _s.state = r.state;
      _s.stateFresh = FRESH_POLLS;
      if (!loadOn() || !wasOn) {
        _s.onSinceMs = nowMs;
        _s.lasting = false;
      } else if ((uint32_t)(nowMs - _s.onSinceMs) >= CLEAR_SEC * 1000UL) {
        _s.lasting = true;
      }
      noteState(batteryVolts, battery, nowMs);
      if (_s.state == LOAD_STATE_ON && !_s.loadUsed) {
        _s.wentOff = false;  // nothing hung on it: that is no news when something does, some day
      }
    }
  }

  // And what was read of the others after that (Rounds::readGroup()).
  void addGroup(const Reads &r) {
    if (r.hasCutoff) {
      // Of the poll that showed the controller's own warning: Rounds::readLoad() left it for now.
      noteCutoff(r);
      _s.cutSeen = _s.poll;
    }
    // The faults since the last daily report (`since`) are of the words that this poll read: what is
    // on, and what the controller's day shows that the report had not already told. (That day ends
    // after dark, the report's in the night.) A word that it did not read, or did not understand,
    // stays as it was.
    Words live = r.live, day = r.day;
    const uint8_t liveRead = (uint8_t)(r.liveRead & keepKnown(&live));
    const uint8_t dayRead = (uint8_t)(r.dayRead & keepKnown(&day));
    refresh(_s.liveFresh, r.liveRead, liveRead);
    refresh(_s.dayFresh, r.dayRead, dayRead);
    _s.live = joined(without(_s.live, liveRead), live);
    _s.day = joined(without(_s.day, dayRead), day);
    // What is on, the controller's day has from now on, and shows when it is read next (finishDay()).
    _s.liveAfterDay = joined(without(_s.liveAfterDay, dayRead), live);
    _s.dayReported = joined(without(_s.dayReported, dayRead), shared(_s.dayReported, day));
    _s.since = joined(_s.since, joined(live, without(day, _s.dayReported)));
    // What ended can raise an alarm again when it comes back.
    const uint32_t alerts = conditionsOf(faultsNow(), true);
    _s.faultsTold &= alerts;
    _s.owed = joined(_s.owed, bitsOf(alerts & ~_s.faultsTold, faultsNow()));
    if ((conditionsOf(joined(live, day), true) & ~_s.faultsTold) != 0) {
      _s.faultsSeen = _s.poll;
    }
    if (r.hasSweep) {
      noteSweep(r);
    }
    noteTemps(r);
    if (r.hasCharge) {
      noteTotal(r.chargeTenths, &_s.charge);
    }
    if (r.hasLoad) {
      noteTotal(r.loadTenths, &_s.load);
    }
  }

  // What the server still has to be told, one event at a time, until told() says that it was. An
  // event of LOAD's waits while the cut-off has no say in how LOAD is, as the server would take LOAD
  // to be on, or off, as the event says. So does a warning that did not get out before the battery
  // came up again. A fault is told of also where it was over before that got out.
  Event owed() const {
    const Event ofLoad = _s.loadUsed && cutCounts() ? loadOwed() : EVENT_NONE;
    return ofLoad != EVENT_NONE ? ofLoad : any(_s.owed) ? EVENT_FAULT : EVENT_NONE;
  }
  void told(Event event) {
    if (event == EVENT_FAULT) {
      _s.faultsTold = conditionsOf(faultsNow(), true);
      _s.owed = words(0, 0, 0);
    } else if (event != EVENT_NONE) {
      _s.cutTold = _s.cut;
      _s.wentOff = _s.cut == CUT_OFF;
    }
  }

  // The last poll that showed what the event says. An alarm whose note was lost goes out later with
  // the time and the voltages of that one, also when nothing was heard of the charger since: with
  // those of its new try it would pass for news, and the server would take it for newer than what it
  // heard in between. (For a warning: that it stands, see noteState().)
  struct Sight {
    uint32_t ms;         // by the client's millis()
    float batteryVolts;
    float cutoffVolts;   // 0: not known
  };
  const Sight &sightOf(Event event) const { return event == EVENT_FAULT ? _s.faultsSeen : _s.cutSeen; }

  Cut cut() const { return (Cut)_s.cut; }
  // Whether LOAD's state is the present one: one of the last polls read it, with up to GAP_POLLS
  // since then that did not, as for how long LOAD has been on. It is asked for at every poll, so it
  // does not count for as long as what the groups bring (FRESH_POLLS). The daily report says how
  // LOAD is at its own time, and to the server an older state there would be news of that time.
  // What is owed goes on by the state that was read last.
  bool stateKnown() const { return FRESH_POLLS - _s.stateFresh <= GAP_POLLS; }
  uint8_t state() const { return _s.state; }
  // LOAD's cut-off in volts, 0 where it is not known: the last one that was read, however long ago,
  // while it stands (CUTOFF_AMPS, and for a battery of its own bank), which the last poll has to
  // show: not after one that failed.
  float cutoffVolts() const { return _s.cutoffStands ? _s.cutoffVolts : 0.0f; }
  // The faults and alarms that are on, or were on in the controller's present day, ...
  Words faultsNow() const { return joined(_s.live, _s.day); }
  // ... and those that an alarm still has to tell of (EVENT_FAULT), also where they are over by now.
  Words faultsOwed() const { return _s.owed; }

  // The day so far, into the daily report's solar block as "chg". Without a link (`linkUp` false) only
  // what the day brought before it went down, and nothing of how the charger stands now. Where nothing
  // was read it is empty, and tells the server of a charger that does not answer. (A client of before
  // these reads gives none.)
  void writeDay(JsonObject solar, bool linkUp) {
    JsonObject out = solar["chg"].to<JsonObject>();
    _s.saidOn = linkUp && stateKnown() && loadOn();
    if (linkUp && stateKnown()) {
      out["ls"] = _s.state;
      if (_s.cut != CUT_NONE && cutCounts()) {
        out["cut"] = _s.cut;
      }
    }
    if (linkUp && cutoffVolts() > 0.0f) {
      out["lvd"] = rounded(cutoffVolts(), 100.0);
    }
    // All zero says that there were none. Where not all of them could be read lately, only those that
    // were seen are told, with a mark that there may be others, and without any there is no "flt".
    bool allRead = linkUp;
    for (uint8_t i = 0; i < WORD_COUNT; ++i) {
      allRead = allRead && _s.liveFresh[i] > 0 && _s.dayFresh[i] > 0;
    }
    if (allRead || any(_s.since)) {
      writeWords(_s.since, out["flt"].to<JsonArray>());
      if (!allRead) {
        out["fltp"] = 1;
      }
    }
    writeCounted(_s.charge, "ai", "aih", out);
    writeCounted(_s.load, "ao", "aoh", out);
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
  }
  // The report that writeDay() wrote into went out without the day, or not at all: the day goes on, and
  // what that report would have said of LOAD was said to nobody. A day that ends later without a report
  // of its own (finishDay()) does not go by it.
  void holdDayOver() { _s.saidOn = false; }
  // The daily report went out, or there is none to send: a new day begins. Where the report said that
  // LOAD is on, and no alarm has told yet that it is so again, LOAD that goes off once more is news.
  void finishDay() {
    if (_s.saidOn && _s.cutTold == CUT_OFF) {
      _s.cutTold = CUT_NONE;
    }
    _s.saidOn = false;
    // Of the controller's day, the reports have told what its words showed when they were last read,
    // and what was on at a read after that, which they show when they are read next. Not what they had
    // shown before and showed no more at the last read: that day of the controller's was over, and the
    // same fault in its next day is told of, also where it comes before the words are read again.
    _s.dayReported = joined(_s.day, _s.liveAfterDay);
    _s.liveAfterDay = words(0, 0, 0);
    _s.since = words(0, 0, 0);
    memset(_s.liveFresh, 0, sizeof(_s.liveFresh));
    memset(_s.dayFresh, 0, sizeof(_s.dayFresh));
    _s.sweepRead = _s.ambientRead = _s.heatsinkRead = _s.remoteRead = false;
    endDay(&_s.charge);
    endDay(&_s.load);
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
  // One of the controller's totals of amp hours, and what came to it in the day so far.
  struct Counter {
    uint32_t tenths;            // the last one that was read, in 0.1 Ah
    uint32_t readMs, movedMs;   // when that was, by the client's millis(), and when it last was another one
    uint32_t dayTenths;
    uint64_t dayMs;             // between the reads that these are of
    bool read;
  };
  // All zero: nothing known.
  struct State {
    Sight poll, cutSeen, faultsSeen;  // the last poll, and the ones that sightOf() gives
    // LOAD
    float loadAmps;                 // LOAD's current at the last poll
    float cutoffVolts, cutoffAmps;  // the last cut-off that was read, and LOAD's current at that poll
    uint32_t nearSinceMs, clearSinceMs;
    uint32_t onSinceMs;             // the first poll that showed LOAD on, after one that did not or a gap (GAP_POLLS)
    uint8_t state, stateFresh;      // "fresh": FRESH_POLLS at the poll that read it, one less at each poll since
    uint8_t cut, cutTold;
    uint8_t unseenPolls;            // since the last one that showed how the battery stands to the cut-off
    bool wentOff;                   // LOAD, at the cut-off, since the last event of its that was told
    bool lasting;                   // it has been on for CLEAR_SEC since then
    bool saidOn;                    // by the daily report that writeDay() made, for finishDay(); not once held over
    bool nearing, clearing;         // on the way to CUT_NEAR, or from it, since the times above
    bool loadUsed, cutoffStands;
    // Faults
    Words live, day, since, dayReported;
    // Of `since`, what was on at a read that its word of the controller's day was not read after:
    Words liveAfterDay;
    Words owed;                     // of those that raise an alarm, what none has told of
    // 0 also from a report to the next read, and where the word was not understood:
    uint8_t liveFresh[WORD_COUNT], dayFresh[WORD_COUNT];
    uint32_t faultsTold;            // the conditions that an alarm went out for
    // The rest
    Counter charge, load;           // into the battery, and out of LOAD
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
  // Of the words that were read, those that are understood are the present ones.
  static void refresh(uint8_t *fresh, uint8_t read, uint8_t known) {
    for (uint8_t i = 0; i < WORD_COUNT; ++i) {
      if (((read >> i) & 1u) != 0) {
        fresh[i] = ((known >> i) & 1u) != 0 ? FAULTS_FRESH_POLLS : (uint8_t)0;
      }
    }
  }

  bool loadOn() const { return _s.state == LOAD_STATE_ON || _s.state == LOAD_STATE_LVD_WARNING; }

  // Whether a cut-off is of the bank, of 12 V or of 24 V, that a battery of this voltage is of.
  static bool ofBank(float cutoffVolts, float batteryVolts) {
    return (cutoffVolts > SOLAR_24V_SYSTEM_MIN_V) == (batteryVolts > SOLAR_24V_SYSTEM_MIN_V);
  }

  // The cut-off that this poll read, if it did, and the one of the poll with it. What is no battery's
  // voltage, or another bank's, is as if it had not been read: a warning that went by the one before
  // must not be over because that one is gone.
  void noteCutoff(const Reads &r) {
    const float v = volts(r.cutoff);
    if (r.hasCutoff && v >= 8.0f && v <= 32.0f && ofBank(v, _s.poll.batteryVolts)) {
      _s.cutoffVolts = v;
      _s.cutoffAmps = _s.loadAmps;
      _s.cutoffStands = true;
    }
    _s.poll.cutoffVolts = cutoffVolts();
  }

  // Not while LOAD is off for another reason than the battery, or starts up: the cut-off has no say
  // in that, and `cut` is of before it (it stays for EVENT_ON and EVENT_CLEAR).
  bool cutCounts() const { return _s.state >= LOAD_STATE_ON && _s.state <= LOAD_STATE_LVD; }
  // What is to be told of LOAD: how it is, where the last event that was told says otherwise. And that
  // it is on again after it was off, also where no note got out that it went off: whatever runs from
  // it had no power, and "clear of the cut-off again" would say that it had. Nothing of a LOAD that was
  // off until it has been on for CLEAR_SEC: it may go off again before that.
  Event loadOwed() const {
    if (_s.cut == CUT_OFF) {
      return _s.cutTold != CUT_OFF ? EVENT_CUT : EVENT_NONE;
    }
    if (_s.wentOff && !_s.lasting) {
      return EVENT_NONE;
    }
    if (_s.cut == CUT_NEAR) {
      return _s.cutTold != CUT_NEAR && !_s.clearing ? EVENT_NEAR : EVENT_NONE;
    }
    return _s.wentOff ? EVENT_ON : _s.cutTold != CUT_NONE ? EVENT_CLEAR : EVENT_NONE;
  }

  void noteState(float batteryVolts, Chemistry battery, uint32_t nowMs) {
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
        _s.nearing = _s.clearing = false;
        return;
    }
    if (_s.cut == CUT_OFF) {
      setCut(CUT_NONE);
    }
    // The last cut-off that was read counts, however long ago, while it stands: the charger may stop
    // to give it while the battery is as low as before. With one that does not stand, the poll says
    // nothing of the battery. Where none was ever read, LOAD's state alone counts: on without a
    // warning is clear.
    const bool known = _s.cutoffVolts > 0.0f;
    if (known && !_s.cutoffStands) {
      // That LOAD is on it does say. Where that is what waits to be told, after LOAD was off, this is
      // the last poll that showed it: with the first one's time the server could take the note for
      // older than what it heard in between.
      if (_s.cut == CUT_NONE && _s.wentOff) {
        _s.cutSeen = _s.poll;
      }
      return;
    }
    if (_s.unseenPolls > GAP_POLLS + 1) {  // this one is counted too
      _s.nearing = _s.clearing = false;
    }
    _s.unseenPolls = 0;
    const float bank = _s.cutoffVolts > SOLAR_24V_SYSTEM_MIN_V ? 2.0f : 1.0f;
    const bool lithium = battery == CHEMISTRY_LITHIUM ||
                         (battery == CHEMISTRY_UNKNOWN && _s.cutoffVolts > LITHIUM_CUTOFF_V * bank);
    const float scale = lithium ? 0.5f * bank : bank;
    const float above = batteryVolts - _s.cutoffVolts;
    if (_s.cut == CUT_NONE) {
      if (!known || above > NEAR_V * scale) {
        _s.nearing = false;
      } else if (!_s.nearing) {
        _s.nearing = true;
        _s.nearSinceMs = nowMs;
      } else if ((uint32_t)(nowMs - _s.nearSinceMs) >= NEAR_SEC * 1000UL) {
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
    // This poll shows what stands, near or clear, unless the battery is on its way to the other one. A
    // warning stands until the all-clear, so also at a poll that has the battery above NEAR_V again and
    // not yet CLEAR_V above: the daily report of that time says "near" as well (writeDay()), and a
    // warning that gets out only then has this poll's time and voltage. (It waited for the device UID,
    // or for something to run from LOAD, which can be days: the text has no time, and with the voltage of
    // the last poll within NEAR_V it would give one of back then as the battery's.)
    if (!_s.nearing && !_s.clearing) {
      _s.cutSeen = _s.poll;
    }
  }
  void setCut(Cut cut) {
    _s.cut = cut;
    _s.wentOff = _s.wentOff || cut == CUT_OFF;
    _s.cutSeen = _s.poll;
    _s.nearing = _s.clearing = false;
  }

  // What came to a total since its last read, however long ago that was: the controller counts on while
  // nobody reads it. The day has it with its hours, and neither where the controller cannot have done
  // that: the total was cleared, or another controller answers. What it can have done goes by the time
  // since the total last moved, as it may bring the register up to date less often than we read it.
  void noteTotal(uint32_t tenths, Counter *counter) const {
    if (tenths > TOTAL_TENTHS_MAX) {
      return;
    }
    const uint32_t readForMs = _s.poll.ms - counter->readMs, movedForMs = _s.poll.ms - counter->movedMs;
    // One more for the part of a tenth that the last read did not show.
    const uint32_t most = 1 + (uint32_t)((uint64_t)movedForMs * TENTHS_PER_HOUR_MAX / HOUR_MS);
    if (counter->read && tenths >= counter->tenths && tenths - counter->tenths <= most) {
      counter->dayTenths += tenths - counter->tenths;
      counter->dayMs += readForMs;
    }
    if (!counter->read || tenths != counter->tenths) {
      counter->movedMs = _s.poll.ms;
    }
    counter->tenths = tenths;
    counter->readMs = _s.poll.ms;
    counter->read = true;
  }
  // A day has a figure once it has an hour of it. The time is counted in milliseconds: a sum of
  // fractions of an hour can come out a hair under a full one. Less stays for the next day, and the
  // hours are told to the nearest one.
  static bool counted(const Counter &counter) { return counter.dayMs >= HOUR_MS; }
  static void writeCounted(const Counter &counter, const char *name, const char *hoursName, JsonObject out) {
    if (counted(counter)) {
      out[name] = counter.dayTenths;
      out[hoursName] = (uint32_t)((counter.dayMs + HOUR_MS / 2) / HOUR_MS);
    }
  }
  static void endDay(Counter *counter) {
    if (counted(*counter)) {
      counter->dayTenths = 0;
      counter->dayMs = 0;
    }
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
    if (r.hasHeatsink && plausibleCelsius(heatsink)) {
      if (!_s.heatsinkRead || heatsink > _s.heatsinkMax) _s.heatsinkMax = heatsink;
      _s.heatsinkRead = true;
    }
    if (r.hasAmbient && plausibleCelsius(ambient)) {
      if (!_s.ambientRead || ambient < _s.ambientMin) _s.ambientMin = ambient;
      if (!_s.ambientRead || ambient > _s.ambientMax) _s.ambientMax = ambient;
      _s.ambientRead = true;
    }
    if (r.hasRemote && r.remote != SS_REMOTE_TEMP_NONE && plausibleCelsius(remote)) {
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
  uint32_t faults;     // EVENT_FAULT: those that it tells of, a bit for each of CONDITIONS
};

// The client's note, beside who it is of and when (Watch::sightOf()): the event, the cut-off where it
// is known, or the faults that no alarm has told of, and the battery's voltage.
inline void writeAlert(Event event, const Watch &watch, JsonObject out) {
  const Watch::Sight &seen = watch.sightOf(event);
  out["alert"] = EVENT_NAMES[event];
  if (event == EVENT_FAULT) {
    Watch::writeWords(watch.faultsOwed(), out["flt"].to<JsonArray>());
  } else if (seen.cutoffVolts > 0.0f) {
    out["lvd"] = rounded(seen.cutoffVolts, 100.0);
  }
  out["bv"] = rounded(seen.batteryVolts, 100.0);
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
  return keepKnown(out) == ALL_WORDS;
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
  Words faults;
  readWords(note["flt"], &faults);
  out->faults = conditionsOf(faults, false);
  return true;
}

// Room for an alarm's text in a text message, and for the longest text there is: a fault's, with a
// site's name of 47 characters, the battery's voltage, and every condition that raises an alarm by
// its name (tests/host/charger_watch holds it against CONDITIONS).
static const size_t ALERT_SMS_MAX = 160;
static const size_t ALERT_TEXT_MAX = 480;

// The text of an alarm, in `size` characters with its end. `site` is the site's name or the client's
// id. The server gives a text message ALERT_SMS_MAX, where an alarm of many faults names those that
// fit and counts the others ("+2 more"), and an email ALERT_TEXT_MAX, where it names them all, and
// where a warning with a long name has room for its whole sentence.
inline void describeAlert(const Alert &a, const char *site, char *out, size_t size) {
  if (size == 0) {
    return;
  }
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
      // The conditions in the room that the rest leaves, written in their place.
      char tail[40];
      snprintf(tail, sizeof(tail), "%s%s%s.", open, battery, close);
      n = snprintf(out, size, "%.47s: the solar charger reports: ", site);
      const size_t head = n >= 0 && (size_t)n < size ? (size_t)n : size - 1;
      const size_t rest = strlen(tail);
      nameConditions(alertsOf(a.faults), out + head, size - head > rest ? size - head - rest : 1);
      if (out[head] == '\0') {
        snprintf(out + head, size - head, "a fault");
      }
      const size_t named = strlen(out + head);
      snprintf(out + head + named, size - head - named, "%s", tail);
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

// What a text or an email told is not told again within this time: the client restarted and found it
// anew, or its note came twice. For LOAD that goes by what the last text said, and for the faults by
// when each of them was told. Not where a note of after what was told says otherwise: then the same is
// news (changedSince(), notTold()). The controller keeps a fault for up to a day, which is longer: a
// client that restarts later than this finds it once more, and it is told again. It may have come
// back, and a client that runs from LOAD may have restarted because it did.
static const uint32_t REPEAT_SEC = 12UL * 3600UL;

// An alarm is told in two ways, and is one of two kinds. The client tells it only once, so where the
// server's Notecard did not take the text or the email, the server keeps what is still to go out: for
// each kind and way by itself (Record::owed), as one of the two can go out where the other does not,
// and the next alarm of the kind then finds something owed in one way and nothing in the other. A text
// of the faults that some of its numbers have already is a third kind: another alarm of the faults does
// not join it, or those numbers would be told twice of the same.
enum Way : uint8_t { BY_TEXT = 0, BY_EMAIL = 1 };
static const uint8_t WAYS = 2;
enum Kind : uint8_t { OF_LOAD = 0, OF_FAULTS = 1, REST_OF_FAULTS = 2 };
static const uint8_t KINDS = 3;
inline Kind kindOf(Event event) { return event == EVENT_FAULT ? OF_FAULTS : OF_LOAD; }

// The phone numbers that have a text, by the hash of each. A text is a note of its own for every number,
// and the Notecard can take it for some and not for others: the next try is for those alone. There is
// room for the most that one goes to: ten contacts, and the two numbers of the server's own settings,
// which get it while the contacts cannot be read. Where the contacts change between two tries there can
// be more: it goes to no others once it is full, as it would to them again at every try.
struct Texted {
  static const uint8_t MAX = 12;
  uint32_t numbers[MAX];
  uint8_t count;

  bool has(uint32_t number) const {
    for (uint8_t i = 0; i < count; ++i) {
      if (numbers[i] == number) {
        return true;
      }
    }
    return false;
  }
  bool full() const { return count == MAX; }
  void add(uint32_t number) {
    if (!full()) {
      numbers[count++] = number;
    }
  }
  // Without those that `other` does not have.
  void keepShared(const Texted &other) {
    uint8_t kept = 0;
    for (uint8_t i = 0; i < count; ++i) {
      if (other.has(numbers[i])) {
        numbers[kept++] = numbers[i];
      }
    }
    count = kept;
  }
};

// A site's name with its end mark: as long as a client's settings hold one.
static const size_t SITE_MAX = 32;

// The site that a note gives, kept with what is still to be told of that note: a text or an email at a
// later try, and an alarm that is held back, have no note any more, and a newer note can be of the
// client under another name. "" where the note gives none. Copied character by character and not by
// snprintf(), whose source must not overlap what it writes: owe() copies one entry's site into another
// entry of the same record, and GCC cannot see that the two are apart (-Wrestrict).
inline void keepSite(const char *site, char into[SITE_MAX]) {
  size_t length = 0;
  if (site != nullptr) {
    for (; length < SITE_MAX - 1 && site[length] != '\0'; ++length) {
      into[length] = site[length];
    }
  }
  into[length] = '\0';
}

// An alarm of the faults that is held back (hold()), by its note: the note's time (0: none), the
// battery's voltage in it and the site that it gave.
struct HeldNote {
  uint32_t at;
  float batteryVolts;
  char site[SITE_MAX];
};
// As many of them are kept, the newest ones. Of each fault the newest alarm that names it is held, so
// there can be as many notes as faults. But an alarm names all the faults that its client had not told
// of yet: more than one or two notes at a time need a client that starts again and again, each time
// with other faults.
static const uint8_t HELD_NOTES = 4;

struct Owed {
  Alert alert;        // EVENT_NONE: nothing is owed
  uint32_t at;        // its time (0: none came with it, and the server's clock was not set)
  // The site that its note gave ("": none), which the text and the email name at every try. As the
  // time and the voltage, it is the newer one's where two were joined (owe()).
  char site[SITE_MAX];
  // The time that its email's id has: `at` when it came to say what it says (owe()), or without one
  // that of the first try
  uint32_t mailAt;
  uint32_t triedMs;   // the last try, by the server's millis()
  Texted texted;      // who has its text already
};

// Amp hours that a client counted in a day, in 0.1 Ah, and in how many hours (0: not known).
struct Counted {
  uint32_t tenths;
  uint16_t hours;
};

// For how many seconds the client had run at a moment that its millis() gave as `ms`, where it has run
// for `runMs` milliseconds by now: the `up` of what it says of its charger (runTime()). millis() starts
// over every 49.7 days and this figure does not: the alarm after that would else be the older word, by
// 49.7 days. The moment is less than 49.7 days ago; one from before the run began is its beginning.
inline uint32_t upSeconds(uint64_t runMs, uint32_t ms) {
  const uint32_t ago = (uint32_t)runMs - ms;
  return ago > runMs ? 0u : (uint32_t)((runMs - ago) / 1000u);
}

// The mark of a run of the client, which all that it says of its charger has beside `up` (runTime()):
// `up` starts at nothing with the client, and the mark tells one run's figures from another's. The
// client makes it once, with the run's first such note: of the microseconds that it had run by then
// (`ranMicros`), of its clock's second where the clock is set (`clockSecond`, 0: it is not), and of
// the run's number in its count of its runs where it keeps one (`number`, 0: it keeps none;
// nextRunNumber()). Never 0, which says that there is none.
// The microseconds alone are the same in two runs more easily than their number has it: a client that
// starts again goes the same way to a note that it makes as it starts. Its number is another then, and
// so is its clock's second. Both are stirred first, so that each tells in every bit of the mark
// (stirBits()): put in as they are, two starts a few seconds apart would differ in a few low bits, as
// two times a few microseconds apart do, and the one could undo the other. Of two runs that differ in
// the number or in the second, whatever their timing, about one pair in two thousand million has the
// same mark. Two runs with the same number and the same second, or with neither, have the same mark
// where they made that note in the same two microseconds of their own time.
// The last step of MurmurHash3: no two numbers are stirred to the same one, and 0 stays 0.
inline uint32_t stirBits(uint32_t number) {
  number ^= number >> 16;
  number *= 0x85EBCA6BUL;
  number ^= number >> 13;
  number *= 0xC2B2AE35UL;
  number ^= number >> 16;
  return number;
}
inline uint32_t runMark(uint32_t ranMicros, uint32_t clockSecond, uint32_t number) {
  return (ranMicros ^ stirBits(clockSecond ^ stirBits(number))) | 1UL;
}

// The number of a run in its client's count of its runs, which what the run says of its charger has
// beside the mark where the client keeps a count (`rn`): the mark tells two runs apart, and the number
// says which of them came first (ranBefore()). `last` is the number of the run before, as the client's
// register has kept it (0: it kept none); the client makes the number with the mark, of the same
// microseconds and the same second.
// The count is in the lower half, one more with each run, from 1. The upper half is a tag of the
// counting, never 0: a register that lost its value counts anew, from 1, and its runs must not pass
// for the early ones of the counting before. So a counting begins with a tag of its own, made of the
// time at which it begins, and so does the one after a count that is at its end. Two countings come
// to the same tag about once in 65,535 times; with a clock that is not set, more often where both
// begin at the same point of a start, by as much as the microseconds are alike there.
static const uint32_t RUN_COUNT_MAX = 0xFFFFUL;
inline uint32_t nextRunNumber(uint32_t last, uint32_t ranMicros, uint32_t clockSecond) {
  if ((last >> 16) != 0 && (last & RUN_COUNT_MAX) != RUN_COUNT_MAX) {
    return last + 1;
  }
  uint32_t tag = stirBits(ranMicros ^ stirBits(clockSecond)) >> 16;
  while (tag == 0 || tag == (last >> 16)) {
    tag = (tag + 1) & RUN_COUNT_MAX;
  }
  return (tag << 16) | 1UL;
}
// Whether the run of number `a` came before the run of number `b`: where both have a number, of one
// counting. False says nothing of the two.
inline bool ranBefore(uint32_t a, uint32_t b) {
  return (a >> 16) != 0 && (a >> 16) == (b >> 16) && (a & RUN_COUNT_MAX) < (b & RUN_COUNT_MAX);
}

// Where the runs of a client stand, by what it said of its charger: its alarms, and its daily reports'
// part on the charger. Each goes by its own time, or, where the client's clock was not set, by the time
// at which its note reached Notehub, and neither need be the order in which the client found things: a
// note that it could not hand to its Notecard waits in its flash, and goes out after a newer one that the
// Notecard took at once. An older warning would then count as the newer word, with its text and on the
// site page, after an all-clear or after a daily report that says how LOAD is by now. So the client says
// in each of them which of its runs it is of (`run`, a mark that is never 0) and for how many seconds
// that run had gone (`up`: at the poll that showed an alarm, and at the time of a report): of one run,
// the one with the greater `up` is the newer. And where the client counts its runs, which of them came
// first (`rn`, nextRunNumber()): all that a run said is older than what a later run says. All zero: none
// came.
static const uint8_t RUN_CLOCKS = 3;  // the runs of a client whose order is kept: those heard of last
static const uint8_t RUN_MARKS = 4;   // the alarms and reports kept of each: its newest by `up`
struct RunClock {
  uint32_t run;             // the run's mark (0: none)
  uint32_t number;          // its number in the client's count of its runs (0: it gave none)
  uint32_t began;           // the latest time at which the run can have begun, by what it said so far
  uint32_t ups[RUN_MARKS];  // its newest alarms and reports, by `up` in rising order, ...
  uint32_t ats[RUN_MARKS];  // ... and the time by which each went
  uint8_t count;            // how many of them are kept
};
struct RunClocks {
  RunClock runs[RUN_CLOCKS];  // the run that was heard of last is the first
};
// An alarm or a report is put no further than this from where its own time, or its note's, has it. A
// note that waited for longer is not expected. What could put one further is a run's beginning that is
// wrong: by a clock that was far off when an alarm took its time from it, or by another run that came
// to the same mark, of which the later one would else be put where the earlier one began.
static const uint32_t RUN_BACK_SEC = 7UL * 86400UL;

// runTime()'s own, which has the rule: the time by which one of a run goes in the run's order as
// `clock` has it, earlier than `until` and later than `since` (0: no such bound), the last where the
// run's own order leaves room for it. The run's beginning goes by it, and `above` gets its place among
// the run's kept ones: the next newer one, or their count.
inline uint32_t runPlace(RunClock *clock, uint32_t up, uint32_t time, bool own, uint32_t since, uint32_t until, uint8_t *above) {
  const uint32_t began = time - up;
  if (clock->count == 0 || began < clock->began) {
    clock->began = began;
  }
  uint32_t at = own ? time : clock->began + up;
  uint8_t next = 0;
  while (next < clock->count && clock->ups[next] <= up) {
    ++next;
  }
  *above = next;
  // The next older time and the next newer one: of the run first, ...
  uint32_t older = 0;
  if (next > 0) {
    const uint32_t least = clock->ats[next - 1] + (clock->ups[next - 1] == up ? 0u : 1u);
    at = at > least ? at : least;
    older = clock->ats[next - 1];
  }
  uint32_t newer = next < clock->count ? clock->ats[next] : 0;
  // ... then of the runs before it, where the run's own order leaves room for that: the newest word
  // of an earlier run has no say where the run's own next newer one goes by no later time, ...
  if (since != 0 && (newer == 0 || since < newer)) {
    if (at <= since) {
      at = since + 1;
    }
    if (older < since) {
      older = since;
    }
  }
  // ... and of the runs after it.
  if (until != 0 && (newer == 0 || until < newer)) {
    newer = until;
  }
  if (newer != 0 && at >= newer) {
    at = newer - 1;
    if (at < older) {
      at = older;
    }
  }
  return at;
}

// The time by which an alarm goes, or a daily report's part on the charger, in the order of its run.
// `time` is its own, where it has one that the server takes (`own`), and else the time at which its note
// reached Notehub.
// Nothing is found before its run begins, so each one says when the run began at the latest: `up`
// before its time. One with a time of its own says when it began. One without goes by the earliest
// beginning that the run's alarms and reports so far allow, and its `up` after that: no later than its
// note came, and at its own time once one of the run had a time. One with a time of its own goes by
// that.
// Both give way to the run's order: each goes by a later time than the next older one that is kept
// (the same time where both are of one second of the run), and by an earlier one than the next newer
// one. So a warning that waited in the client's flash, and comes after the all-clear, or after a report
// that the client made later, is the older word, which is over (overruled()); and an all-clear or a
// report with a time of its own is the newer word also where the warning before it came so late that
// its note's time is the later of the two. Where the neighbours' times leave no second between them,
// it goes by the older one's, and counts as the newer of those two because it comes later.
// The order of a run starts anew, with the alarm or report at its own time or its note's, where it
// would be put further than RUN_BACK_SEC from that. One that says nothing of its run (`run` 0, or an
// `up` that no run has at that time) goes by its time and leaves the order as it is. Two runs with the
// same mark are one run here. The order of RUN_CLOCKS runs is kept, as an alarm of the run before can
// come after one of the next, and RUN_MARKS alarms and reports of each: one that is older than all of
// those goes by an earlier time than the oldest of them.
// The runs themselves are in order where the client numbers them (`number`, 0: it gave none;
// ranBefore()). Of a run that was not heard of before, the server knows only what the note says, and a
// note without a time of its own would go by the time at which it came: a warning from before the
// client started again, which waited in its flash, would be the newer word after a report of the new
// run that says how LOAD is by now. With the numbers, all that a run says was found before the next
// run began: its alarms and reports go by an earlier time than that beginning, whatever their own
// time or their note's, and by a later time than the newest word of a run before it, as a report with a
// time of its own can come after an older run's warning that went by its note's time. Where the two
// leave no second, it goes by the older one's time and counts as the newer because it comes later.
// The run's own order comes first: where the run's next newer one goes by no later time than that
// word of the run before, the word has no say, and the alarm or report goes where its run has it. It
// would else go by the second of its run's newer one, and be the newer of those two because it comes
// later: a daily report, which the server reads after the alarms, over the alarm that the client
// found after it. A run that would put it further than RUN_BACK_SEC from its own time or its note's
// has no say: a note that waited for so long is not expected, and two countings can have come to the
// same tag.
// A run that is not among those kept takes a place that is free, or else the place of the run that was
// heard of longest ago, but never the place of a run that began after it by the numbers: a client
// that started again several times, each time with a warning that waited in its flash, sends those
// after the first word of the run that goes on, and the third of them would else take that run's
// place, after which the fourth would be the newer word. Where every run that is kept began after it,
// nothing is kept of its run, and what it says goes by the second before the first of those
// beginnings, in the order in which it comes.
inline uint32_t runTime(uint32_t run, uint32_t up, uint32_t time, bool own, RunClocks *clocks, uint32_t number = 0) {
  if (run == 0 || time <= up) {
    return time;  // of no run; at no time that the server knows; or with an `up` from before all time
  }
  // Among the runs that are kept: the run's own place, or else the place that it takes (RUN_CLOCKS:
  // none); the newest word of the runs before it (`since`); and the beginning of the first run after
  // it (`until`). 0: there is none.
  const uint32_t reached = time;
  uint32_t since = 0, until = 0;
  uint8_t place = RUN_CLOCKS;
  bool kept = false;
  for (uint8_t i = 0; i < RUN_CLOCKS; ++i) {
    const RunClock &other = clocks->runs[i];
    if (other.run == run) {
      kept = true;
      place = i;
      continue;
    }
    if (other.count != 0 && ranBefore(number, other.number) && (other.began > reached || reached - other.began < RUN_BACK_SEC)) {
      if (until == 0 || other.began < until) {
        until = other.began;
      }
      continue;  // and it keeps its place
    }
    if (!kept) {
      place = i;  // the last of them: free, or heard of longest ago
    }
    if (other.count != 0 && ranBefore(other.number, number)) {
      const uint32_t newest = other.ats[other.count - 1];
      if (newest > since && (newest < reached || newest - reached < RUN_BACK_SEC)) {
        since = newest;
      }
    }
  }
  RunClock clock = RunClock();
  if (kept) {
    clock = clocks->runs[place];
  }
  clock.run = run;
  clock.number = number;
  // What was found before a run began has no later time than that, and none of its own that says so.
  if (until != 0 && time >= until && until - 1 > up) {
    time = until - 1;
    own = false;
  }

  uint8_t above = 0;
  uint32_t at = runPlace(&clock, up, time, own, since, until, &above);
  if ((at > reached ? at - reached : reached - at) > RUN_BACK_SEC) {
    clock.count = 0;  // the run's order starts anew with it
    at = runPlace(&clock, up, time, own, since, until, &above);
  }

  if (above > 0 && clock.ups[above - 1] == up) {
    clock.ats[above - 1] = at;
  } else if (clock.count < RUN_MARKS) {
    for (uint8_t i = clock.count; i > above; --i) {
      clock.ups[i] = clock.ups[i - 1];
      clock.ats[i] = clock.ats[i - 1];
    }
    clock.ups[above] = up;
    clock.ats[above] = at;
    ++clock.count;
  } else if (above > 0) {
    // The oldest one gives way.
    for (uint8_t i = 1; i < above; ++i) {
      clock.ups[i - 1] = clock.ups[i];
      clock.ats[i - 1] = clock.ats[i];
    }
    clock.ups[above - 1] = up;
    clock.ats[above - 1] = at;
  }
  // The run becomes the first of those kept, where it has a place among them.
  if (place < RUN_CLOCKS) {
    for (; place > 0; --place) {
      clocks->runs[place] = clocks->runs[place - 1];
    }
    clocks->runs[0] = clock;
  }
  return at;
}

// In RAM. All zero: nothing was heard of a client's solar block. The times are UTC seconds, of the
// notes, which need not arrive in their order: each part is of the newest note that has it.
struct Record {
  bool told;           // a note told of a charger. (A client may not read these registers at all.)
  // How LOAD stands by the newest note that says it: its SolarLoadState + 1 (0: none has), and the Cut
  uint8_t state, cut;
  // The time of the newest note for each Cut (0: none said it), and of the newest one that has LOAD off,
  // at the cut-off or for another reason
  uint32_t cutAt[CUT_OFF + 1], offAt;
  // Its cut-off
  uint32_t cutoffAt;
  float cutoffVolts;   // 0: the client knew none then
  // The faults: for each condition the time of the newest note, a daily report or an alarm, that
  // told of it (0: none did), and that of the newest daily report that had read all of them and does
  // not name it: it was over by then. One that did not read all of them says no such thing.
  uint32_t faultAt[CONDITION_COUNT], overAt[CONDITION_COUNT];
  uint32_t faultsReadAt;  // the newest daily report that had read all of them
  // The last daily report's
  uint32_t dayAt;  // its time
  bool sweepRead, ambientRead, heatsinkRead, remoteRead;
  int8_t ambientMin, ambientMax, heatsinkMax, remoteMin, remoteMax;
  float sweepWatts, sweepVmp, sweepVoc;
  Counted charged, used;    // the amp hours into the battery, and out of LOAD
  // What was told, when by the server's clock (...At, 0: never), and the time of the note that said it
  // (...Of): of LOAD the last event, of the faults each condition by itself
  uint8_t cutTold;     // Event
  uint32_t cutToldAt, cutToldOf;
  uint32_t faultToldAt[CONDITION_COUNT], faultToldOf[CONDITION_COUNT];
  // What alarms said that was not told, as the same had been a short time ago (hold()): of LOAD the newest
  // one and its time (EVENT_NONE: there is none), with the site that its note gave (keepSite()); of the
  // faults for each the time of the newest one that names it (0: none), and the notes of those newest
  // ones, each with its battery's voltage and its site (keepHeld()): what is told of them later can be
  // of the older of two (tellsHeld()).
  Alert held;
  uint32_t heldAt, faultHeldAt[CONDITION_COUNT];
  char heldSite[SITE_MAX];
  HeldNote faultHeld[HELD_NOTES];
  Owed owed[KINDS][WAYS];
  RunClocks runs;      // the order of the alarms within the client's last runs (runTime())
};

// The alarms that went by their notes' times, by the hashes of their notes' bodies and those times.
// An alarm without a time of its own that the server takes (its client's clock is not set, or is too
// far ahead) has the time at which its note reached Notehub, and Notehub's route can bring a note
// twice, each time in a note of the server's own (panelday::ReportsTaken): the second would be a newer
// alarm, and after what came between the two it would say once more how things stood before that, on
// the site page and in a text. So a note with the body of one of these, that reached Notehub less than
// REPEAT_SEC before it or after it, is that one again and brings nothing. Later than that it is
// taken, as what a client says again is: one that starts without a clock every morning, when LOAD
// comes back on, can say the same of a fault each time, down to the battery's voltage. In RAM, for the
// last MAX of them. All zero: none came.
struct Undated {
  static const uint8_t MAX = 16;
  uint32_t hashes[MAX], times[MAX];
  uint8_t count, next;

  // Whether a note with this hash, that reached Notehub at `at` (0: at no time that the server
  // knows, and two such notes are one), is one that is kept here.
  bool has(uint32_t hash, uint32_t at) const {
    for (uint8_t i = 0; i < count; ++i) {
      if (hashes[i] == hash && (at > times[i] ? at - times[i] : times[i] - at) < REPEAT_SEC) {
        return true;
      }
    }
    return false;
  }

  // Keeps a note that went by this time, in a place of its own: the one that was filled first where
  // MAX are kept. One with the same body that came too long before to be this one stays as it is, as
  // its note can still come a second time.
  void keep(uint32_t hash, uint32_t at) {
    hashes[next] = hash;
    times[next] = at;
    next = (uint8_t)((next + 1) % MAX);
    if (count < MAX) {
      ++count;
    }
  }
};

inline Cut cutOf(Event event) { return event == EVENT_CUT ? CUT_OFF : event == EVENT_NEAR ? CUT_NEAR : CUT_NONE; }

// The time of the newest note that says how LOAD stands, ...
inline uint32_t loadAt(const Record &r) {
  uint32_t at = r.offAt;
  for (uint32_t cutAt : r.cutAt) {
    at = cutAt > at ? cutAt : at;
  }
  return at;
}
// ... and of the newest one that says otherwise than an event. (LOAD is not "on again" either while it is
// off for another reason than the battery.)
inline uint32_t otherwiseAt(Event event, const Record &r) {
  uint32_t at = event == EVENT_ON ? r.offAt : 0;
  for (uint8_t cut = CUT_NONE; cut <= CUT_OFF; ++cut) {
    at = cut != cutOf(event) && r.cutAt[cut] > at ? r.cutAt[cut] : at;
  }
  return at;
}
// What a note of time `at` says of LOAD, into the record. How LOAD stands is what the newest one says,
// and of one time the last that comes. One of LOAD off after a fault or by a command does not say how
// the battery stands to the cut-off: a warning of before it is not over.
inline void noteLoad(uint8_t state, uint8_t cut, uint32_t at, Record *r) {
  if (at >= loadAt(*r)) {
    r->state = (uint8_t)(1 + state);
    r->cut = cut;
  }
  if (state <= LOAD_STATE_LVD && at > r->cutAt[cut]) {
    r->cutAt[cut] = at;
  }
  if (state > LOAD_STATE_LVD_WARNING && at > r->offAt) {
    r->offAt = at;
  }
}
// And of its cut-off. An alarm of LOAD's or a daily report that gives none (0) says that the client
// knows none: LOAD's current is another one than when it was read (CUTOFF_AMPS), say. The one that the
// server has is then none any more either.
// Of two notes of one time the last that comes, as for LOAD's state, but one that gives none takes
// none away that the other one gives: which of them the client made first is not known, and what it
// knew in that second is the cut-off. The charger's own warning goes out before its cut-off is read
// (Rounds::readLoad()), and a daily report that the client makes in the same second of its run, after
// that read, names it (runTime() puts the two at one time): the warning's note can be the later one
// to come. And a report that was made before a poll of its second can name none where the poll's alarm
// does.
inline void noteCutoff(float cutoffVolts, uint32_t at, Record *r) {
  if (at > r->cutoffAt || (at == r->cutoffAt && cutoffVolts > 0.0f)) {
    r->cutoffAt = at;
    r->cutoffVolts = cutoffVolts;
  }
}

// And of the charger's faults: for each of a set of conditions the newest time, `at` or the one that is
// there.
inline void noteNewest(uint32_t set, uint32_t at, uint32_t (&times)[CONDITION_COUNT]) {
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (((set >> i) & 1u) != 0 && at > times[i]) {
      times[i] = at;
    }
  }
}
// The faults that a note of time `from` or later told of.
inline uint32_t faultsSince(uint32_t from, const Record &r) {
  uint32_t set = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (r.faultAt[i] != 0 && r.faultAt[i] >= from) {
      set |= 1ul << i;
    }
  }
  return set;
}
// Of the faults that an alarm of time `at` names, those that no newer daily report says are over: one
// that came back since has an alarm of its own. Where alarms were joined (owe()) the time is the newest
// one's, and a fault of an older one is over where a report after its own newest note does not name it.
// (One that a still newer note names again is there again, and as nobody was told of it yet it is told.)
inline uint32_t standing(uint32_t set, uint32_t at, const Record &r) {
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (at < r.overAt[i] || r.faultAt[i] < r.overAt[i]) {
      set &= ~(1ul << i);
    }
  }
  return set;
}

// An alarm of time `at`, into the record.
inline void noteAlert(const Alert &a, uint32_t at, Record *r) {
  r->told = true;
  if (a.event == EVENT_FAULT) {
    noteNewest(a.faults, at, r->faultAt);
  } else {
    noteLoad(a.event == EVENT_CUT ? LOAD_STATE_LVD : LOAD_STATE_ON, cutOf(a.event), at, r);
    noteCutoff(a.cutoffVolts, at, r);
  }
}

// Whether a newer note says otherwise than the alarm of time `at`, which came late or is owed. What it
// tells is over then: its text would say the opposite of the site page, or LOAD came to be that way once
// more since, of which another alarm tells. (A daily report that could not read what the alarm is about
// says nothing of it.) An alarm of the faults stands while one of those that it names does.
inline bool overruled(const Alert &a, uint32_t at, const Record &r) {
  if (a.event == EVENT_FAULT) {
    return at < r.faultsReadAt && alertsOf(standing(a.faults, at, r)) == 0;
  }
  return at < otherwiseAt(a.event, r);
}

inline bool within(uint32_t sinceSec, uint32_t now) { return sinceSec != 0 && (uint32_t)(now - sinceSec) < REPEAT_SEC; }

// Whether a note of after what was told says otherwise: of LOAD's last event, ...
inline bool changedSince(const Record &r) { return otherwiseAt((Event)r.cutTold, r) > r.cutToldOf; }
// ... and of a fault, by its place in CONDITIONS: it was over then.
inline bool overSince(uint8_t i, const Record &r) { return r.overAt[i] > r.faultToldOf[i]; }

// Whether an event of LOAD's is what was told last, and a short time ago (REPEAT_SEC), ...
inline bool toldLately(Event event, uint32_t now, const Record &r) {
  return within(r.cutToldAt, now) && r.cutTold == event && !changedSince(r);
}
// ... and of a set of faults those that were not.
inline uint32_t notTold(uint32_t set, uint32_t now, const Record &r) {
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (within(r.faultToldAt[i], now) && !overSince(i, r)) {
      set &= ~(1ul << i);
    }
  }
  return set;
}

// What is news of the faults that an alarm of time `at` names.
inline uint32_t newsOf(uint32_t set, uint32_t at, uint32_t now, const Record &r) {
  return notTold(standing(set, at, r), now, r);
}

// Whether an alarm that asks for a text and an email gets them, at `now`; after noteAlert(). Not one
// that is overruled, or that says only what was told a short time ago, nor one of LOAD's that is older
// than one still owed. One of the faults tells of those alone that newsOf() leaves. The client's
// other alarms have no part in it.
inline bool wantsText(const Alert &a, uint32_t at, uint32_t now, const Record &r) {
  if (overruled(a, at, r)) {
    return false;
  }
  if (a.event == EVENT_FAULT) {
    return alertsOf(newsOf(a.faults, at, now, r)) != 0;
  }
  if (toldLately(a.event, now, r)) {
    return false;
  }
  for (uint8_t way = 0; way < WAYS; ++way) {
    const Owed &owed = r.owed[OF_LOAD][way];
    if (owed.alert.event != EVENT_NONE && at < owed.at) {
      return false;
    }
  }
  return true;
}

// An alarm of time `at`, to one that waits already, of time `*intoAt`. One of LOAD's says how LOAD is
// now, and takes the place of the one before it. One of the faults joins the others, as they may be of
// an earlier day of the controller's than its own: the time and the voltage are the newer one's, and
// what is over by the time it is told goes by each fault's own time (standing()). Returns whether it is
// the newer one.
inline bool join(const Alert &a, uint32_t at, Alert *into, uint32_t *intoAt) {
  const uint32_t faults = into->event == EVENT_FAULT ? a.faults | into->faults : a.faults;
  const bool newer = into->event == EVENT_NONE || at >= *intoAt;
  if (newer) {
    *into = a;
    *intoAt = at;
  }
  into->faults = faults;
  return newer;
}

// The time by which a kept note counts among the others: its own while a fault's newest held alarm is of
// it, and 0 once none is, or where there is no note.
inline uint32_t heldSince(const HeldNote &note, const Record &r) {
  for (uint32_t heldAt : r.faultHeldAt) {
    if (heldAt == note.at) {
      return note.at;
    }
  }
  return 0;
}
// The note of a held alarm of the faults, of time `at`: its voltage and its site, kept for the faults
// whose newest held alarm it is. In the place of the one of its own time (of two of one time, the last
// that comes), else in one that no fault goes by any more, else in that of the oldest note, unless it is
// older than that one itself. The faults of a note that is not kept are held all the same, and what is
// told of them alone has no voltage, and names the site by which the server knows the client
// (tellsHeld()).
inline void keepHeld(float batteryVolts, uint32_t at, const char *site, Record *r) {
  HeldNote *into = &r->faultHeld[0];
  for (HeldNote &note : r->faultHeld) {
    if (note.at == at) {
      into = &note;
      break;
    }
    if (heldSince(note, *r) < heldSince(*into, *r)) {
      into = &note;
    }
  }
  if (heldSince(*into, *r) > at) {
    return;
  }
  into->at = at;
  into->batteryVolts = batteryVolts;
  keepSite(site, into->site);
}

// What an alarm that asks for a text and an email says that was told a short time ago is kept: a note that
// comes late can still show that it was otherwise in between. After noteAlert(), and before what is news of
// it is told. With it the site that its note gives: the note that shows it to be news can be of another.
// Of the faults each goes by the newest alarm that names it, and that alarm's note is kept where it is the
// newest one of a fault: a late note can show one fault to be news and not another, of a newer alarm. (One
// without a time is the newest of none: noteNewest().)
inline void hold(const Alert &a, uint32_t at, uint32_t now, const char *site, Record *r) {
  if (a.event == EVENT_FAULT) {
    const uint32_t known = a.faults & ~notTold(a.faults, now, *r);
    noteNewest(known, at, r->faultHeldAt);
    bool newest = false;
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      newest = newest || (((known >> i) & 1u) != 0 && at != 0 && r->faultHeldAt[i] == at);
    }
    if (newest) {
      keepHeld(a.batteryVolts, at, site, r);
    }
  } else if (toldLately(a.event, now, *r) && join(a, at, &r->held, &r->heldAt)) {
    keepSite(site, r->heldSite);
  }
}
// After a note was taken: whether it shows that, and what was kept gets its text and its email now, at
// `now`: LOAD's event, where nothing newer of LOAD was told since, or those faults that an alarm of after
// that names. It is then kept no more. To be asked until it says no, as both can have come of the one note.
// `*site` is the site that the note of what is told gave (in the record: to be used before the next note).
// Of the faults the time, the voltage and the site are those of the newest note among the ones whose
// faults are told: another fault's alarm that stays held can be newer, and is of another voltage, and of
// another site where the client has another name by then.
inline bool tellsHeld(uint32_t now, Alert *a, uint32_t *at, const char **site, Record *r) {
  if (r->held.event != EVENT_NONE && changedSince(*r)) {
    *a = r->held;
    *at = r->heldAt;
    *site = r->heldSite;
    r->held.event = EVENT_NONE;
    if (*at > r->cutToldOf && wantsText(*a, *at, now, *r)) {
      return true;
    }
  }
  memset(a, 0, sizeof(*a));
  a->event = EVENT_FAULT;
  *site = "";
  *at = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    uint32_t *heldAt = &r->faultHeldAt[i];
    if (overSince(i, *r) && *heldAt >= r->overAt[i]) {
      a->faults |= 1ul << i;
      *at = *heldAt > *at ? *heldAt : *at;
      *heldAt = 0;
    }
  }
  for (const HeldNote &note : r->faultHeld) {
    if (note.at == *at) {
      a->batteryVolts = note.batteryVolts;
      *site = note.site;
    }
  }
  return wantsText(*a, *at, now, *r);
}

// An alarm of time `at` that gets a text and an email, to what is owed of its kind in one of the two
// ways (join()). It is news to everybody. So a text of the faults that some numbers have already goes to
// the others by itself, without what the new one names. Where there is one of those already, the two are
// joined, and go to each number that lacks one of them. Returns false where the alarm is owed as it is, as
// its note came twice: that is tried again in its own time. `site` is the one that the alarm's note gives:
// what is owed names it at every try, and where two are joined the newer one's, as their time and voltage
// are. Another kind's text or email keeps its own.
inline bool owe(const Alert &a, uint32_t at, uint8_t way, const char *site, Record *r) {
  Owed *owed = &r->owed[kindOf(a.event)][way], *rest = &r->owed[REST_OF_FAULTS][way];
  if (owed->alert.event == a.event && owed->at == at && (a.faults & ~owed->alert.faults) == 0) {
    return false;
  }
  if (owed->alert.event == EVENT_FAULT && owed->texted.count > 0) {
    if (rest->alert.event == EVENT_NONE) {
      *rest = *owed;
    } else {
      if (join(owed->alert, owed->at, &rest->alert, &rest->at)) {
        keepSite(owed->site, rest->site);
      }
      rest->texted.keepShared(owed->texted);
    }
    owed->alert.event = EVENT_NONE;
  }
  rest->alert.faults &= ~a.faults;
  if (alertsOf(rest->alert.faults) == 0) {
    rest->alert.event = EVENT_NONE;
  }
  // The email that waits keeps the time that its message id has where the alarm leaves it saying the
  // same: the same event, and of the faults the same ones. The Notecard may have taken it at a try whose
  // answer was lost, and the bridge would send one with another id a second time.
  const Event waits = owed->alert.event;
  const uint32_t named = alertsOf(owed->alert.faults);
  if (join(a, at, &owed->alert, &owed->at)) {
    keepSite(site, owed->site);
    if (waits != a.event || named != alertsOf(owed->alert.faults)) {
      owed->mailAt = at;
    }
  }
  owed->texted.count = 0;
  return true;
}
// The time that the id of an owed email has: the one at which it came to say what it says (owe()), or
// that of a newer note by which it was otherwise: a daily report that has one of its faults over, or word
// that LOAD was another way. The email is still owed, so an alarm of after that note says the same once
// more (standing(), overruled()): the fault is back, or LOAD is that way again, and this is the email of
// that. With the id of before, the bridge would take it for the email that the Notecard may have at a try
// whose answer was lost, and nobody would be told. For the email as it goes out, after standing().
inline uint32_t mailTime(const Owed &owed, const Record &r) {
  uint32_t at = owed.mailAt;
  if (owed.alert.event != EVENT_FAULT) {
    const uint32_t otherwise = otherwiseAt(owed.alert.event, r);
    return otherwise > at ? otherwise : at;
  }
  const uint32_t named = alertsOf(owed.alert.faults);
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (((named >> i) & 1u) != 0 && r.overAt[i] > at) {
      at = r.overAt[i];
    }
  }
  return at;
}

// Whether a text or an email is still to go out.
inline bool owesAny(const Record &r) {
  for (uint8_t kind = 0; kind < KINDS; ++kind) {
    for (uint8_t way = 0; way < WAYS; ++way) {
      if (r.owed[kind][way].alert.event != EVENT_NONE) {
        return true;
      }
    }
  }
  return false;
}
// Its text or its email went out at `now`. (What goes out in only one of the two ways stays owed in
// the other, so that one time does for both.) `at` is the alarm's time, where alarms of the faults were
// joined that of the newest: each fault goes by the time of its own note.
inline void noteTold(const Alert &a, uint32_t at, uint32_t now, Record *r) {
  if (a.event != EVENT_FAULT) {
    r->cutTold = a.event;
    r->cutToldAt = now;
    r->cutToldOf = at;
    return;
  }
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (((a.faults >> i) & 1u) != 0) {
      r->faultToldAt[i] = now;
      r->faultToldOf[i] = at < r->faultAt[i] ? at : r->faultAt[i];
    }
  }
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

// None without its hours, or where it is more than any controller has counted.
inline Counted readCounted(JsonVariantConst tenths, JsonVariantConst hours) {
  Counted counted;
  counted.tenths = tenths | (uint32_t)0;
  counted.hours = tenths.is<uint32_t>() && counted.tenths <= TOTAL_TENTHS_MAX ? hours | (uint16_t)0 : (uint16_t)0;
  if (counted.hours == 0) {
    counted.tenths = 0;
  }
  return counted;
}

// The time of the newest note that told of the charger, or said that nothing of it could be read.
inline uint32_t heardAt(const Record &r) {
  uint32_t at = loadAt(r) > r.dayAt ? loadAt(r) : r.dayAt;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    at = at > r.faultAt[i] ? at : r.faultAt[i];
  }
  return at;
}

// A daily report's "chg", of time `at`, into the record. An empty one says that the client could read
// nothing of its charger in the day: how LOAD stands is not known then either, nor is it by one of a
// controller that was starting up. A report without one says nothing of the charger, and leaves the
// record as it is: of a client's firmware of before these readings, of a client that had no memory for
// the block and sends the day with its next report, or of one that went by a label that is another
// client's id. Of a report that is not newer than the last one, only LOAD's state, its cut-off and the
// faults are taken, where no newer note had them.
inline void noteDay(JsonObjectConst chg, uint32_t at, Record *r) {
  if (chg.isNull()) {
    return;
  }
  r->told = true;
  const uint8_t state = chg["ls"] | (uint8_t)0xFF, cut = chg["cut"] | (uint8_t)CUT_NONE;
  if (state > LOAD_STATE_START && state <= LOAD_STATE_DISCONNECT) {
    noteLoad(state, cut <= CUT_OFF ? cut : (uint8_t)CUT_NONE, at, r);
  }
  noteCutoff(readVolts(chg["lvd"]), at, r);
  Words faults;
  const bool allRead = readWords(chg["flt"], &faults) && chg["fltp"].isNull();
  const uint32_t set = conditionsOf(faults, false);
  noteNewest(set, at, r->faultAt);
  if (allRead) {
    r->faultsReadAt = at > r->faultsReadAt ? at : r->faultsReadAt;
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      if (((set >> i) & 1u) == 0 && at > r->overAt[i]) {
        r->overAt[i] = at;
      }
    }
  }
  if (at <= r->dayAt) {
    return;
  }
  r->dayAt = at;
  r->charged = readCounted(chg["ai"], chg["aih"]);
  r->used = readCounted(chg["ao"], chg["aoh"]);
  r->sweepWatts = chg["pm"] | -1.0f;
  r->sweepVmp = chg["vmp"] | 0.0f;
  r->sweepVoc = chg["voc"] | 0.0f;
  r->sweepRead = r->sweepWatts >= 0.0f && r->sweepWatts <= 1000.0f && r->sweepVmp >= 0.0f && r->sweepVmp <= 100.0f &&
                 r->sweepVoc >= 0.0f && r->sweepVoc <= 100.0f;
  r->ambientRead = readRange(chg["ta"], &r->ambientMin, &r->ambientMax);
  r->remoteRead = readRange(chg["tb"], &r->remoteMin, &r->remoteMax);
  r->heatsinkRead = chg["th"].is<int8_t>() && plausibleCelsius(chg["th"].as<int8_t>());
  r->heatsinkMax = r->heatsinkRead ? chg["th"].as<int8_t>() : (int8_t)0;
}

// What was said longer ago than this is not how things are now.
static const uint32_t RECENT_SEC = 48UL * 3600UL;

// For the site page, at `now` (0: the server's clock is not set): "chg" of the client's entry. Nothing
// where no note told of a charger. Each part goes by its own time, as an alarm of a fault says nothing
// new of LOAD, nor one of LOAD's of the faults, and neither anything of the day's figures: what is older
// than RECENT_SEC is left out beside newer word. Where all of it is, the badge says so, and what it said
// before.
inline void writePage(const Record &r, uint32_t now, JsonObject client) {
  const uint32_t at = heardAt(r);
  if (!r.told || at == 0) {
    return;
  }
  const uint32_t recent = now > RECENT_SEC && at >= now - RECENT_SEC ? now - RECENT_SEC : 0;
  // Nor does anything count of before the last daily report, where that could not read it: what was said
  // before is of another time.
  const uint32_t from = r.dayAt > recent ? r.dayAt : recent;
  JsonObject out = client["chg"].to<JsonObject>();
  out["at"] = at;
  if (r.state > 0 && loadAt(r) >= from) {
    out["ls"] = r.state - 1;
    if (r.cut != CUT_NONE) {
      out["cut"] = r.cut;
    }
  }
  if (r.cutoffVolts > 0.0f && r.cutoffAt >= from) {
    out["lvd"] = rounded(r.cutoffVolts, 100.0);
  }
  // The faults by name, every one of them, as the page is where someone looks up which they are; ""
  // where there are none. Where not all of them are known, those that are, with a mark that there may be
  // others; nothing where none is.
  const uint32_t faults = faultsSince(from, r);
  const bool allRead = r.faultsReadAt != 0 && r.faultsReadAt >= from;
  if (faults != 0 || allRead) {
    char named[CONDITION_NAMES_MAX];
    nameConditions(faults, named, sizeof(named));
    out["flt"] = named;
    if (alertsOf(faults) != 0) {
      out["al"] = 1;
    }
    if (!allRead) {
      out["fltp"] = 1;
    }
  }
  // The rest is the last daily report's.
  if (r.dayAt < recent) {
    return;
  }
  if (r.charged.hours > 0) {
    out["ai"] = r.charged.tenths;
    out["aih"] = r.charged.hours;
  }
  if (r.used.hours > 0) {
    out["ao"] = r.used.tenths;
    out["aoh"] = r.used.hours;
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
