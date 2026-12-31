/**
 * TankAlarm_ChargerLog.h
 *
 * The SunSaver MPPT's own log of its days: 32 records, as a rule one for each day, so about the last
 * 30 days. The controller writes it by itself, so it has the days on which the TankAlarm hibernated,
 * or was off because LOAD was. (Whether the log outlives a time in which the controller itself has no
 * power, as when a battery is changed, is in no document of Morningstar's that we have. At the Silas
 * site the records from before a change of the battery were still there, 11 days after it.)
 *
 * Everything here is read. Nothing is ever written to the controller.
 *
 * The client (Reader) holds a copy of the log in RAM and keeps it up to date: a few registers after
 * each poll until it has gone through all of it, then again every PASS_SEC, when it reads only what
 * can have changed. It sends the records as they are, and makes nothing of them but the hourmeter,
 * which says whether a record is one and which is the newest. It sends
 *   - all of them once after a start, when it has them, and once the log was cleared (not where the
 *     controller itself let the oldest record go: Reader::gaveWay()),
 *   - before each daily report those that are new or have changed since they were sent,
 *   - all of them when the server asks ("Read charger log" on the server's page).
 *
 * The server (Copy) keeps what came of each client's log in RAM, and nothing of it in flash: the
 * controller has it. Each note with a part of the log names the one before it. Where the server has
 * not had that one, after a start of its own or because the note was lost, it asks the client for the
 * whole log. It gives the records their dates and makes figures of them, for its page, and for a line
 * in the daily email after a time without daily reports (describeGap()).
 *
 * The records travel in notes of their own in the daily reports' file, which every installation's
 * route already carries, marked with "y" (NOTE_TYPE):
 *
 *   "log":{"h":4886,"ago":0,"all":1,"n":4294836223,"b":["EX0AAAgACuEM...","EZUA..."]}
 *
 *   h    the controller's hourmeter as it was read, and
 *   ago  how many seconds before the note that was: with the note's own time ("t", to the second here)
 *        it dates the records
 *   all  1: these are all the records that the log has
 *   prev where they are not: the time ("t") of the client's last note with records before this one
 *   n    which of the 32 places in the log they are from, a bit for each, place 0 the lowest
 *   b    the records in the order of those bits, 32 bytes each in base64 (textOf())
 *   no   instead of n and b: why there is none (NoLog)
 *
 * What is in a record is the specification's word (Morningstar's "SunSaver MPPT MODBUS Specification"
 * v11, "Logged Data"), and that has two versions of it: see Record. The first log that a real
 * controller gave (the Silas site, 2026-12-28, 31 records) has the hourmeter in other bytes than
 * this code had taken from it. So the words travel as they are, the figures are made of them on
 * the server alone, and its page shows the words beside the figures.
 *
 * Header-only and free of Arduino code, tested in tests/host/charger_log.
 *
 * Copyright (c) 2025-2026 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_CHARGER_LOG_H
#define TANKALARM_CHARGER_LOG_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <ArduinoJson.h>

#include "TankAlarm_ChargerWatch.h"
#include "TankAlarm_Solar.h"

namespace chargerlog {

static const uint8_t RECORDS = SS_LOG_RECORDS;
static const uint8_t WORDS = SS_LOG_RECORD_WORDS;
static_assert(RECORDS == 32, "a set of records is a word of 32 bits");

// "y" of a note with records. A daily report has none.
static const char NOTE_TYPE[] = "chglog";
// The "request" by which the server asks for the log, in the file of the Update button's requests.
static const char REQUEST[] = "charger_log";

// Why a note has no records although the server asked for them ("no").
enum NoLog : uint8_t {
  NO_LOG_NONE    = 0,
  NO_LOG_REFUSED = 1,  // the controller answers that it has no such registers
  NO_LOG_SILENT  = 2   // the client got no answer of the controller, or does not read it
};

// Whether a note's "log" is what a server that asked waits for: all of the log, or why there is none.
inline bool answers(JsonObjectConst log) { return log["no"].is<uint8_t>() || log["all"].as<uint8_t>() == 1; }

// ============================================================================
// A record
// ============================================================================

// 16 registers, 32 bytes. The specification's C structure, in the controller's own bytes:
//
//   byte 0   hourmeter, 3 bytes: the hours that the controller had run. 0 and 0xFFFFFF: no record
//        3   alarm_daily, 3 bytes: bits 0 to 23 of the day's alarms (SS_ALARM_...)
//        6   Vb_min_daily   8   Vb_max_daily: the battery's lowest and highest voltage
//        10  Ahc_daily      12  Ahl_daily: 0.1 Ah into the battery, and out of LOAD
//        14  array_fault_daily (SS_ARRAY_FAULT_...)   16  load_fault_daily (SS_LOAD_FAULT_...)
//        18  Va_max_daily: the panel's highest voltage
//        20  time_ab_daily  22  time_eq_daily  24  time_fl_daily: minutes in absorption, equalize, float
//        26  not used, 6 bytes
//
// The controller keeps each of these with its lowest byte first, and a register is two of its bytes
// with the second one as the higher. So a figure of two bytes is its register as it is read, and
// the first three registers hold the two of three bytes like this:
//
//   w[0]              the hourmeter's bits 0 to 15
//   w[1], low byte    the hourmeter's bits 16 to 23
//   w[1], high byte   the alarms' bits 0 to 7
//   w[2]              the alarms' bits 8 to 23
//
// The specification does not say so, and this code first read the six bytes as they come over the
// line, highest first, which made the hours 256 times too many: the server then gave no record a
// date. The log of the controller at the Silas site showed it (2026-12-28, tests/host/charger_log
// has it as it came): its 31 records have 4142 to 4864 in w[0], 23 to 27 apart, when its hourmeter
// stood at 4886. That much is seen. Where the hourmeter's highest byte and the alarms lie follows
// from it, by the one order of bytes that gives the figures of two bytes as they are, and fits
// what that log has there: nothing in the low byte of w[1] (the hourmeter passes 65535 after seven
// years), 0x00 or 0x80 in the high one, and 0, 0x0400 or 0x0800 in w[2]. So bits 18 and 19 of the
// alarms were set in it, for which the specification has no names ("Alarm 19", "Alarm 20"): bit 19
// in the record of each day on which LOAD was off for a low battery, bit 18 in that of the first
// day of a new battery. dayOf() passes over these two (DAY_ALARMS_UNNAMED).
//
// That log had 31 records and none at place 17, the one after the newest. At the next dusk the
// controller wrote the day's record into that place, and the log had 32. At the dusk after that it
// wrote into place 18, over the oldest record, and place 19, with the oldest but one, read as empty
// from then on (2026-12-29). So this controller empties the place after the one that it writes:
// after places 16 and 18, not after 17, as if it kept two places together and emptied both to write
// the first. That much is seen, of three days, and is in no document. The oldest day so goes a day
// before its place is written again, and the Reader does not take that for a log that was cleared
// (Reader::gaveWay()).
//
// The specification's table has the last four at 18, 19, 20 and 21, with two bytes for each, which
// cannot be; the C structure beside it has them one after the other, as here. "v0.7 code and later"
// writes them: an older controller has something else there. (At Silas the first of them had 1 to 9
// on days without any charge, so it is not, or not only, minutes in absorption.)
struct Record {
  uint16_t w[WORDS];
};

inline uint32_t hoursOf(const Record &r) { return (uint32_t)r.w[0] | ((uint32_t)(r.w[1] & 0xFFu) << 16); }
// The day's alarms, bits 0 to 23.
inline uint32_t alarmsOf(const Record &r) { return (uint32_t)(r.w[1] >> 8) | ((uint32_t)r.w[2] << 8); }
inline bool isRecord(uint32_t hours) { return hours != 0 && hours != 0xFFFFFFul; }
inline bool same(const Record &a, const Record &b) { return memcmp(&a, &b, sizeof(a)) == 0; }

// As text, in the usual base64 without the filling at its end: 43 characters for 256 bits.
static const uint8_t TEXT_LENGTH = 43;
static const char BASE64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

inline void textOf(const Record &r, char out[TEXT_LENGTH + 1]) {
  uint32_t bits = 0;
  uint8_t left = 0;  // how many of the lowest bits are still to be written
  char *next = out;
  for (uint8_t i = 0; i < WORDS; ++i) {
    bits = (bits << 16) | r.w[i];
    left = (uint8_t)(left + 16);
    while (left >= 6) {
      left = (uint8_t)(left - 6);
      *next++ = BASE64[(bits >> left) & 63u];
    }
  }
  *next++ = BASE64[(bits << (6 - left)) & 63u];  // four bits are left, and two empty ones after them
  *next = '\0';
}

// False where the text is not one that textOf() makes. `r` is of no use then.
inline bool recordOf(const char *text, Record *r) {
  if (text == nullptr || strlen(text) != TEXT_LENGTH) {
    return false;
  }
  uint32_t bits = 0;
  uint8_t have = 0;
  uint8_t word = 0;
  for (uint8_t i = 0; i < TEXT_LENGTH; ++i) {
    const char *at = strchr(BASE64, text[i]);
    if (at == nullptr) {
      return false;
    }
    bits = (bits << 6) | (uint32_t)(at - BASE64);
    have = (uint8_t)(have + 6);
    if (have >= 16) {
      have = (uint8_t)(have - 16);
      r->w[word++] = (uint16_t)(bits >> have);
    }
  }
  return (bits & 3u) == 0;  // the two empty bits
}

// Its words as a person reads them, "4F79 0000 ...", as the log's registers have them one after the other.
static const uint8_t HEX_LENGTH = WORDS * 5 - 1;

inline void hexOf(const Record &r, char out[HEX_LENGTH + 1]) {
  for (uint8_t i = 0; i < WORDS; ++i) {
    snprintf(out + i * 5, (size_t)(HEX_LENGTH + 1 - i * 5), i + 1 < WORDS ? "%04X " : "%04X", (unsigned)r.w[i]);
  }
}

inline uint8_t countOf(uint32_t places) {
  uint8_t count = 0;
  for (; places != 0; places &= places - 1) {
    ++count;
  }
  return count;
}

// ============================================================================
// The client's copy
// ============================================================================

class Reader {
 public:
  // The most registers that are asked for after one poll. A record takes 18 requests, so the first pass
  // over a full log takes 579 of them and 37 polls; the next ones take 67 and 32 for the records that are
  // read whole again, and 16 for a new one.
  static const uint8_t READS_PER_POLL = 16;
  // From one pass to the next. The controller writes a record a day.
  static const uint32_t PASS_SEC = 3UL * 3600UL;
  // Nothing says when in the day the controller writes a record, nor whether it does so once or
  // while the day goes on, with the hourmeter of the day's beginning. So the newest records are read
  // whole at every pass: two of them, as the one before the newest can have had its last figures after
  // the pass before read it.
  static const uint8_t READ_AGAIN = 2;
  // After so many polls in a row at which the register that is next gave no answer a pass is given up,
  // and the next one begins PASS_SEC later. A line that loses one request in five comes that far once
  // in several hundred passes.
  static const uint8_t SILENT_POLLS = 8;

  Reader() { reset(); }

  // The charger may be another one from here on.
  void reset() { memset(static_cast<void *>(&_s), 0, sizeof(_s)); }

  // The next requests, after a poll that succeeded (SolarManager::lastPollClean()) and after those of
  // charger::Rounds: what the watch reads counts for more. It ends at the first request without an
  // answer, and where the bus makes none. `Bus` is the SolarManager; `nowSec`: how long the client
  // has run. True where a pass through the log ended with this call, whatever came of it.
  template <class Bus>
  bool read(Bus &bus, uint32_t nowSec) {
    if (!_s.underWay) {
      if (_s.passed && (uint32_t)(nowSec - _s.passSec) < PASS_SEC) {
        return false;
      }
      begin();
    }
    for (uint8_t n = 0; n < READS_PER_POLL && _s.underWay; ++n) {
      uint16_t word = 0;
      switch (bus.readExtra(address(), &word, _s.otherFunction)) {
        case SolarManager::EXTRA_READ_OK:
          _s.silent = 0;
          _s.triedOther = false;
          take(word, nowSec);
          break;
        case SolarManager::EXTRA_READ_REFUSED:
          _s.silent = 0;
          refused(nowSec);
          break;
        case SolarManager::EXTRA_READ_MISSED:
          if (++_s.silent >= SILENT_POLLS) {
            // Without the hourmeter alone the records have no dates, but are all there.
            end(_s.place == RECORDS, NO_LOG_SILENT, nowSec);
          }
          return !_s.underWay;
        default:
          return false;  // no request was made: nothing is known of the register
      }
    }
    return !_s.underWay;
  }

  // The record at a place in the log, nullptr where none is held.
  const Record *at(uint8_t place) const {
    return place < RECORDS && ((_s.held >> place) & 1u) != 0 ? &_s.records[place] : nullptr;
  }
  // The places in the log from which a record is held, a bit for each, ...
  uint32_t held() const { return _s.held; }
  // ... and those of them whose record is new or has changed since it was sent.
  uint32_t unsent() const { return _s.unsent; }
  // A pass has gone through the log: what is held is all that it has.
  bool whole() const { return _s.whole; }
  // All of it is owed to the server, also where nothing is held: it was not sent yet, or records are gone
  // since, and only a note with all of the log tells that. A pass says so when it is over, and not of the
  // oldest record where the controller let that go (gaveWay()).
  bool wholeOwed() const { return !_s.wholeSent; }
  // A pass has ended, whatever came of it.
  bool passed() const { return _s.passed; }

  // Writes the records of `places` into a note's "log", or why there is none. `nowSec`: as in read().
  // Where the document has no memory for all of it, it says so itself.
  void write(JsonObject log, uint32_t places, uint32_t nowSec) const {
    if (none()) {
      log["no"] = (uint8_t)(_s.no != NO_LOG_NONE ? _s.no : NO_LOG_SILENT);
      return;
    }
    if (_s.hours != 0) {
      log["h"] = _s.hours;
      log["ago"] = nowSec - _s.hoursSec;
    }
    places &= _s.held;
    if (isAll(places)) {
      log["all"] = 1;
    } else if (_s.sentAt != 0) {
      log["prev"] = _s.sentAt;
    }
    log["n"] = places;
    JsonArray texts = log["b"].to<JsonArray>();
    for (uint8_t i = 0; i < RECORDS; ++i) {
      if (((places >> i) & 1u) != 0) {
        char text[TEXT_LENGTH + 1];
        textOf(_s.records[i], text);
        texts.add((const char *)text);  // copied
      }
    }
  }

  // They are on their way to the server, in a note of the time `at` (its "t").
  void sent(uint32_t places, uint32_t at) {
    if (none()) {
      return;  // it said why there are no records
    }
    _s.unsent &= ~places;
    if (isAll(places)) {
      _s.wholeSent = true;
      // The note has no record from the places that the pass under way found empty, nor from one whose
      // record gave way: the server has what is held, and nothing else. A place that this pass finds
      // empty from here on is not its only one (end()).
      _s.goneTold = _s.goneTold || _s.gone != 0;
      _s.gone = 0;
      _s.kept = 0;
    }
    _s.sentAt = at;
  }

 private:
  // The steps of a place in the log: its words, and the first two of them once more. The controller can
  // write a record while it is read, one of 32 days ago is then followed by one of today.
  static const uint8_t HEAD_WORDS = 2;  // with the hourmeter in them, and 8 of the alarms' bits
  static const uint8_t STEPS = WORDS + HEAD_WORDS;
  // After the places comes the hourmeter of now: its high word, its low word, and the high one again.
  static const uint8_t HOUR_STEPS = 3;

  // A note with the records of these places has all that there are.
  bool isAll(uint32_t places) const { return _s.whole && (_s.held & ~places) == 0; }
  // There are no records to tell of, and it is not known that the log has none.
  bool none() const { return _s.held == 0 && !_s.whole; }

  uint16_t address() const {
    if (_s.place == RECORDS) {
      return _s.step == 1 ? SS_REG_HOURMETER_LO : SS_REG_HOURMETER_HI;
    }
    return (uint16_t)(SS_LOG_FIRST_REGISTER + _s.place * WORDS + (_s.step < WORDS ? _s.step : _s.step - WORDS));
  }

  void begin() {
    _s.underWay = true;
    _s.place = 0;
    _s.step = 0;
    _s.cutShort = false;
    _s.goneTold = false;
    _s.again = 0;
    for (uint8_t n = 0; n < READ_AGAIN; ++n) {
      uint32_t most = 0;
      uint32_t newest = 0;
      for (uint8_t i = 0; i < RECORDS; ++i) {
        const uint32_t bit = 1ul << i;
        if ((_s.held & bit) != 0 && (_s.again & bit) == 0 && hoursOf(_s.records[i]) > most) {
          most = hoursOf(_s.records[i]);
          newest = bit;
        }
      }
      _s.again |= newest;
    }
  }

  // The pass is over. `through`: it came to the end of the log.
  void end(bool through, NoLog no, uint32_t nowSec) {
    _s.underWay = false;
    _s.passed = true;
    _s.passSec = nowSec;
    _s.silent = 0;
    _s.triedOther = false;
    _s.whole = _s.whole || through;
    _s.no = through ? NO_LOG_NONE : no;
    // Records that were held are gone from their places. As a rule the log was cleared, or is another
    // controller's: all that is held goes out again, as all that there is, or the server would keep
    // what is gone. Not before the pass is over: a note in between has what is new alone, and a pass
    // that stands still, at a controller that answers no poll, says it when it has gone on to its end.
    // Nothing is owed where the controller itself let its oldest record go (gaveWay()), and that is all
    // that the pass found gone: a note with all of the log, sent inside the pass, has told the server of
    // the places that were empty until then (sent()), and one that is found after it is not the only one.
    if (_s.gone != 0) {
      if (through && !_s.cutShort && !_s.goneTold && gaveWay(_s.gone)) {
        _s.kept |= _s.gone;
      } else {
        oweAll();
      }
    } else if (_s.kept != 0 && (_s.fresh & ~_s.again) != 0) {
      // The server still has a record that gave way, as a day of this log. The controller's next day goes
      // to its place, which ends the keeping (keep()). A record anew at another place before that, but for
      // the last figures of the two that are read whole, says that the log is not the one of which it
      // was a day: the server is to have what is held, and no more.
      oweAll();
    }
    _s.gone = 0;
    if (through && !_s.cutShort) {
      _s.fresh = 0;  // this pass came to every place: the next one says what is anew by itself
    }
  }

  void oweAll() {
    _s.unsent = _s.held;
    _s.wholeSent = false;
  }

  // What was taken anew is what a controller writes from one pass to the next: its newest days, one
  // after the other in their places, the last of them at `last`; and at least one record is as it was.
  // So the log is the one that the client knew, with some days more. Besides those days, the two records
  // that this pass read whole in any case (`again`) can be anew: each can have had its last figures
  // since, also the older of them alone. The log is not that one where a record stands anew at another
  // place, or at every place: that is another controller's log, put in this one's place while the client
  // ran on (nobody told it: reset()), or a log that changed as no controller's is known to. Seen in
  // review, at no site.
  //
  // "Anew" counts from the last pass that came to every place (State::fresh). A pass that was given up
  // on the way has a part of another controller's log only, and the pass after it the rest: neither has
  // all of it anew by itself.
  //
  // One such log is not told from this one's: another controller that has run for more hours, put in
  // while a pass is under way, right after the pass read the place that follows the other's newest
  // record and that the other has empty. The pass after it takes the other's newest days anew, one after
  // the other up to that place, and finds the place empty. The server then keeps this controller's
  // record of that place until the other writes its next day, which goes there (CODE REVIEW/TODO.md, at
  // "The place that the charger empties").
  bool anewUpTo(uint8_t last) const {
    uint32_t run = 0;
    for (uint8_t i = last; (((_s.fresh & ~run) >> i) & 1u) != 0; i = (uint8_t)((i + RECORDS - 1) % RECORDS)) {
      run |= 1ul << i;
    }
    return (_s.fresh & ~run & ~_s.again) == 0 && (_s.held & ~_s.fresh) != 0;
  }

  // The controller itself let the oldest record go: of the places that this pass found empty, `gone`,
  // there is one, its record was older than all that are held now, and the newest of those stands at the
  // place before it. A controller does that which empties the place after the one that it writes (see
  // Record: the one at the Silas site did, on two days of three). Nothing is owed for it. The server
  // keeps that oldest day until it has the next day's record, which is written to that place, and it
  // was a day of this controller's (State::kept). All of the log each time instead would be about 1.6 KB.
  //
  // That it is this controller's log still, the pass has to show by what it took anew (anewUpTo()): the
  // hours alone do not. Another controller that has run for more hours, with its newest record before an
  // empty place, has only records that are newer than the one which this client held from that place.
  //
  // Only a pass that came to every place can say that there is one. Where the controller writes while the
  // pass is between the two places, the place before still has the oldest record of all at the end of
  // the pass: that goes as a cleared log, once.
  bool gaveWay(uint32_t gone) const {
    if (gone == 0 || (gone & (gone - 1)) != 0) {
      return false;
    }
    uint8_t place = 0;
    while (((gone >> place) & 1u) == 0) {
      ++place;
    }
    const uint8_t before = (uint8_t)((place + RECORDS - 1) % RECORDS);
    if (((_s.held >> before) & 1u) == 0) {
      return false;
    }
    if (!anewUpTo(before)) {
      return false;
    }
    // As the client held it: the pass found the place empty and put nothing there.
    const uint32_t oldest = hoursOf(_s.records[place]);
    const uint32_t newest = hoursOf(_s.records[before]);
    for (uint8_t i = 0; i < RECORDS; ++i) {
      if (((_s.held >> i) & 1u) != 0 && (hoursOf(_s.records[i]) <= oldest || hoursOf(_s.records[i]) > newest)) {
        return false;
      }
    }
    return true;
  }

  void nextPlace() {
    ++_s.place;
    _s.step = 0;
  }

  void take(uint16_t word, uint32_t nowSec) {
    if (_s.place == RECORDS) {
      takeHours(word, nowSec);
      return;
    }
    const uint32_t bit = 1ul << _s.place;
    if (_s.step >= WORDS) {
      if (word != _s.draft.w[_s.step - WORDS]) {
        nextPlace();  // written meanwhile: the next pass reads it
      } else if (++_s.step == STEPS) {
        keep(bit);
        nextPlace();
      }
      return;
    }
    _s.draft.w[_s.step] = word;
    if (++_s.step != HEAD_WORDS) {
      return;
    }
    if (!isRecord(hoursOf(_s.draft))) {
      if ((_s.held & bit) != 0) {
        // Its record is gone. What is owed for that is settled when the pass is over: end().
        _s.held &= ~bit;
        _s.unsent &= ~bit;
        _s.gone |= bit;
      }
      nextPlace();
    } else if ((_s.held & ~_s.again & bit) != 0 &&
               memcmp(_s.draft.w, _s.records[_s.place].w, HEAD_WORDS * sizeof(uint16_t)) == 0) {
      nextPlace();  // as it was
    }
  }

  void keep(uint32_t bit) {
    if ((_s.held & bit) == 0 || !same(_s.draft, _s.records[_s.place])) {
      _s.records[_s.place] = _s.draft;
      _s.held |= bit;
      _s.unsent |= bit;
      _s.fresh |= bit;
      _s.kept &= ~bit;
    }
  }

  void takeHours(uint16_t word, uint32_t nowSec) {
    _s.draft.w[_s.step] = word;
    if (++_s.step < HOUR_STEPS) {
      return;
    }
    // Where the high word went on between the two, once in seven years, the hours of the pass before stay.
    if (_s.draft.w[0] == _s.draft.w[2]) {
      _s.hours = ((uint32_t)_s.draft.w[0] << 16) | _s.draft.w[1];
      _s.hoursSec = nowSec;
    }
    end(true, NO_LOG_NONE, nowSec);
  }

  // The controller does not give the register. The other function code may do, once for each register.
  // Where neither does, the log is over before its last place, or there is none.
  void refused(uint32_t nowSec) {
    _s.otherFunction = !_s.otherFunction;
    _s.triedOther = !_s.triedOther;
    if (_s.triedOther) {
      return;
    }
    if (_s.place == RECORDS) {
      end(true, NO_LOG_NONE, nowSec);
    } else if (_s.place == 0) {
      end(false, NO_LOG_REFUSED, nowSec);
    } else {
      _s.place = RECORDS;
      _s.step = 0;
      _s.cutShort = true;
    }
  }

  struct State {
    Record records[RECORDS];
    Record draft;       // the record that is being read
    uint32_t held, unsent;
    uint32_t gone;      // the places that this pass found empty and that had a record, and of which no
                        // note with all of the log has told since: see end()
    uint32_t fresh;     // the places whose record was taken anew since the last pass that came to every
                        // place, this pass's among them: see anewUpTo()
    uint32_t kept;      // the places whose record gave way and at which the client has taken none since:
                        // the server has the old one, until that one reaches it or a note with all of the log
    uint32_t again;     // the places that this pass reads whole, also where their head is as it was
    uint32_t hours;     // the controller's hourmeter, 0 until it was read ...
    uint32_t hoursSec;  // ... and when that was
    uint32_t passSec;   // when the last pass ended
    uint32_t sentAt;    // the time of the last note with records, 0: there was none
    uint8_t place, step;  // the next request
    uint8_t silent;     // polls in a row at which it got no answer
    bool underWay, passed, whole;
    bool cutShort;      // this pass did not come to every place: the controller gave no more of them
    bool goneTold;      // a note with all of the log has told of places that this pass found empty
    bool wholeSent;     // all of it went to the server, and no pass since has ended that owes it again (end())
    bool otherFunction, triedOther;
    NoLog no;           // what the last pass ended with
  } _s;
};

// ============================================================================
// The figures of a record (server)
// ============================================================================

// What cannot be is NAN, or -1 for the minutes: the layout is known from one controller's log (see
// Record), and an older controller has something else in the last four.
struct Day {
  uint32_t hours;
  float batteryMin, batteryMax, panelMax;  // V, on the same scale as the live voltages
  float ampHoursIn, ampHoursOut;
  int16_t absorption, equalize, floating;  // minutes
  uint32_t conditions;                     // charger::CONDITIONS, a bit for each
};

// Two bits of a day's alarms that the specification does not name, and that a real controller sets (see
// Record). They name nothing here, and are no sign that the word holds something else: the faults
// beside them are told.
static const uint32_t DAY_ALARMS_UNNAMED = (1ul << 18) | (1ul << 19);

// As the poll takes the live ones (SolarManager::readRegisters()).
static const float BATTERY_MIN_V = 5.0f;
static const float BATTERY_MAX_V = 40.0f;
static const float PANEL_MAX_V = 80.0f;
// The controller gives 15 A at the most: 360 Ah in a day.
static const float DAY_MAX_AH = 400.0f;
static const uint16_t DAY_MAX_MINUTES = 1500;

inline Day dayOf(const Record &r) {
  Day d;
  d.hours = hoursOf(r);
  d.batteryMin = charger::volts(r.w[3]);
  d.batteryMax = charger::volts(r.w[4]);
  if (!(d.batteryMin >= BATTERY_MIN_V && d.batteryMin <= d.batteryMax && d.batteryMax <= BATTERY_MAX_V)) {
    d.batteryMin = d.batteryMax = NAN;
  }
  const float in = (float)r.w[5] / 10.0f;
  const float out = (float)r.w[6] / 10.0f;
  d.ampHoursIn = in <= DAY_MAX_AH ? in : NAN;
  d.ampHoursOut = out <= DAY_MAX_AH ? out : NAN;
  const float panel = charger::volts(r.w[9]);
  d.panelMax = panel <= PANEL_MAX_V ? panel : NAN;
  d.absorption = r.w[10] <= DAY_MAX_MINUTES ? (int16_t)r.w[10] : (int16_t)-1;
  d.equalize = r.w[11] <= DAY_MAX_MINUTES ? (int16_t)r.w[11] : (int16_t)-1;
  d.floating = r.w[12] <= DAY_MAX_MINUTES ? (int16_t)r.w[12] : (int16_t)-1;
  charger::Words faults = charger::words(r.w[7], r.w[8], alarmsOf(r) & ~DAY_ALARMS_UNNAMED);
  charger::keepKnown(&faults);
  d.conditions = charger::conditionsOf(faults, false);
  return d;
}

// What some days come to.
struct Total {
  uint8_t days;                  // how many they are
  float batteryMin, batteryMax;  // V, NAN without a day
  float ampHoursIn, ampHoursOut;
};

// ============================================================================
// The server's copy
// ============================================================================

// Of one client's log: what its notes brought.
class Copy {
 public:
  // The hourmeter and the newest record are no further apart than this, about 40 days: see settled().
  static const uint32_t HOURS_APART = 1000ul;

  Copy() { memset(static_cast<void *>(&_s), 0, sizeof(_s)); }

  // Takes a note's "log" in. `when`: the time of the note (panelday::noteTime()), 0: not known. False
  // where the note is none of those that Reader::write() makes: nothing of it is taken then.
  //
  // Notes can come late and twice. So each place in the log goes by the newest note that told of it, and
  // a whole log tells of every place: those that it does not name are empty.
  bool take(JsonObjectConst log, uint32_t when) {
    if (log["no"].is<uint8_t>()) {
      if (when >= _s.when) {
        _s.when = when;
        _s.no = log["no"].as<uint8_t>() == NO_LOG_REFUSED ? NO_LOG_REFUSED : NO_LOG_SILENT;
      }
      return true;
    }
    if (!log["n"].is<uint32_t>()) {
      return false;
    }
    const uint32_t places = log["n"].as<uint32_t>();
    const JsonArrayConst texts = log["b"].as<JsonArrayConst>();
    if (texts.isNull() || texts.size() != countOf(places)) {
      return false;
    }
    Record record;
    for (JsonVariantConst text : texts) {
      if (!recordOf(text.as<const char *>(), &record) || !isRecord(hoursOf(record))) {
        return false;
      }
    }
    const bool all = log["all"].as<uint8_t>() == 1;
    // One that comes late changes nothing here: where it was missed, the server asks for the whole log.
    if (all ? when >= _s.last : when > _s.last) {
      const uint32_t before = log["prev"].is<uint32_t>() ? log["prev"].as<uint32_t>() : 0ul;
      _s.whole = all || (_s.whole && before == _s.last);
      _s.last = when;
    }
    JsonArrayConst::iterator text = texts.begin();
    for (uint8_t i = 0; i < RECORDS; ++i) {
      const bool there = ((places >> i) & 1u) != 0;
      if (there) {
        recordOf((*text).as<const char *>(), &record);
        ++text;
      }
      if ((there || all) && when >= _s.told[i]) {
        _s.told[i] = when;
        put(i, there ? &record : nullptr);
      }
    }
    const uint32_t hours = settled(log["h"].is<uint32_t>() ? log["h"].as<uint32_t>() : 0ul);
    const uint32_t ago = log["ago"].is<uint32_t>() ? log["ago"].as<uint32_t>() : 0ul;
    const uint32_t read = when > ago ? when - ago : 0ul;
    date(hours, read);
    if (when >= _s.when) {
      _s.when = when;
      _s.no = NO_LOG_NONE;
      _s.read = read;
      _s.hours = hours;
    }
    return true;
  }

  // All of the client's log is here, as its newest note left it: a whole one came, and of the notes after
  // that none is missing.
  bool whole() const { return _s.whole; }
  bool empty() const { return _s.held == 0; }
  NoLog no() const { return _s.no; }
  // The time of the newest note that was taken, 0: none was, or its time was not known.
  uint32_t when() const { return _s.when; }

  // What the days come to that ended after `after` and up to `until` (UTC seconds). A record without a
  // date, or with a figure that cannot be, is left out of all of it.
  Total total(uint32_t after, uint32_t until) const {
    Total t = {0, NAN, NAN, 0.0f, 0.0f};
    for (uint8_t i = 0; i < RECORDS; ++i) {
      if (((_s.held >> i) & 1u) == 0 || _s.ends[i] <= after || _s.ends[i] > until) {
        continue;
      }
      const Day day = dayOf(_s.records[i]);
      if (isnan(day.batteryMin) || isnan(day.ampHoursIn) || isnan(day.ampHoursOut)) {
        continue;
      }
      t.batteryMin = t.days == 0 || day.batteryMin < t.batteryMin ? day.batteryMin : t.batteryMin;
      t.batteryMax = t.days == 0 || day.batteryMax > t.batteryMax ? day.batteryMax : t.batteryMax;
      t.ampHoursIn += day.ampHoursIn;
      t.ampHoursOut += day.ampHoursOut;
      ++t.days;
    }
    return t;
  }

  // For the page: "read" and "hours", when the client last read the hourmeter by the newest note, and what
  // it said, "whole", "no", and "days", the newest first. A figure that cannot be is left out.
  void writePage(JsonObject out) const {
    if (_s.read != 0) {
      out["read"] = _s.read;
    }
    if (_s.hours != 0) {
      out["hours"] = _s.hours;
    }
    out["whole"] = _s.whole;
    if (_s.no != NO_LOG_NONE) {
      out["no"] = (uint8_t)_s.no;
    }
    JsonArray days = out["days"].to<JsonArray>();
    for (uint32_t left = _s.held; left != 0;) {
      const uint8_t newest = newestOf(left);
      left &= ~(1ul << newest);
      writeDay(days.add<JsonObject>(), newest);
    }
  }

 private:
  // Puts a record at its place, or none. It has no date yet (date()), unless one with its hours was there:
  // the date that this one came with stays, as it is from before any later time without power.
  void put(uint8_t place, const Record *record) {
    const uint32_t bit = 1ul << place;
    const uint32_t before = (_s.held & bit) != 0 ? hoursOf(_s.records[place]) : 0ul;
    if (record == nullptr) {
      _s.held &= ~bit;
      return;
    }
    if (hoursOf(*record) != before) {
      _s.ends[place] = 0;
    }
    _s.records[place] = *record;
    _s.held |= bit;
  }

  // The place of the newest of some records.
  uint8_t newestOf(uint32_t places) const {
    uint8_t newest = 0;
    uint32_t most = 0;
    for (uint8_t i = 0; i < RECORDS; ++i) {
      if (((places >> i) & 1u) != 0 && hoursOf(_s.records[i]) > most) {
        most = hoursOf(_s.records[i]);
        newest = i;
      }
    }
    return newest;
  }

  // The hourmeter's two words are read with the high one first, as the specification's table has them;
  // its worked example has the low one first. The newest record tells which it is: the hourmeter is
  // little ahead of it. 0: neither way fits, or there is no record: nothing is dated by it then.
  // (The controller at the Silas site has the high one first, 22 hours ahead of its newest record.)
  uint32_t settled(uint32_t hours) const {
    if (_s.held == 0) {
      return 0;
    }
    const uint32_t newest = hoursOf(_s.records[newestOf(_s.held)]);
    const uint32_t turned = (hours << 16) | (hours >> 16);
    return fits(hours, newest) ? hours : fits(turned, newest) ? turned : 0ul;
  }
  static bool fits(uint32_t hours, uint32_t newest) {
    // Behind it by a few hours where the client read the record after its last look at the hourmeter.
    return hours != 0 && hours + HOURS_APART >= newest && hours <= newest + HOURS_APART;
  }

  // Gives the records that have none their dates: when the controller's hourmeter stood at their hours,
  // by its hours at a known time. It counts while the controller has power, so the date of a record from
  // before a time without it comes out too late by that time.
  void date(uint32_t hours, uint32_t read) {
    if (hours == 0 || read == 0) {
      return;
    }
    for (uint8_t i = 0; i < RECORDS; ++i) {
      if (((_s.held >> i) & 1u) != 0 && _s.ends[i] == 0) {
        const double end = (double)read + ((double)hoursOf(_s.records[i]) - (double)hours) * 3600.0;
        _s.ends[i] = end > 0.0 && end < 4294967295.0 ? (uint32_t)end : 0ul;
      }
    }
  }

  static double hundredths(float value) { return charger::rounded(value, 100.0); }
  static double tenths(float value) { return charger::rounded(value, 10.0); }

  void writeDay(JsonObject out, uint8_t place) const {
    const Day day = dayOf(_s.records[place]);
    out["h"] = day.hours;
    if (_s.ends[place] != 0) {
      out["end"] = _s.ends[place];
    }
    if (!isnan(day.batteryMin)) {
      out["bMin"] = hundredths(day.batteryMin);
      out["bMax"] = hundredths(day.batteryMax);
    }
    if (!isnan(day.ampHoursIn)) {
      out["in"] = tenths(day.ampHoursIn);
    }
    if (!isnan(day.ampHoursOut)) {
      out["out"] = tenths(day.ampHoursOut);
    }
    if (!isnan(day.panelMax)) {
      out["pMax"] = tenths(day.panelMax);
    }
    if (day.absorption >= 0) {
      out["ab"] = day.absorption;
    }
    if (day.equalize >= 0) {
      out["eq"] = day.equalize;
    }
    if (day.floating >= 0) {
      out["fl"] = day.floating;
    }
    if (day.conditions != 0) {
      char names[charger::CONDITION_NAMES_MAX];
      charger::nameConditions(day.conditions, names, sizeof(names));
      out["faults"] = (const char *)names;  // copied
    }
    // The words as they came, and where in the log they are.
    char words[HEX_LENGTH + 1];
    hexOf(_s.records[place], words);
    out["place"] = place;
    out["raw"] = (const char *)words;  // copied
  }

  struct State {
    Record records[RECORDS];
    uint32_t ends[RECORDS];  // when the hourmeter stood at the record's hours, 0: not known
    uint32_t told[RECORDS];  // the time of the newest note that told of the place
    uint32_t held;           // the places at which there is a record
    uint32_t when;           // the time of the newest note, ...
    uint32_t hours, read;    // ... the hourmeter in it, and when that was read
    uint32_t last;           // the time of the newest note with records
    bool whole;
    NoLog no;
  } _s;
};

// ============================================================================
// What the log says of a time without daily reports (server)
// ============================================================================

// Two daily reports further apart than this have at least one missing between them: they are 24 hours
// apart, and their hour can be moved.
static const uint32_t REPORTS_APART_SEC = 36UL * 3600UL;

// "Dec 8", on a clock `offsetMin` minutes ahead of UTC.
inline void dateText(uint32_t at, int offsetMin, char *out, size_t size) {
  static const char *const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const time_t there = (time_t)((int64_t)at + (int64_t)offsetMin * 60);
  const struct tm *t = gmtime(&there);
  if (t == nullptr) {
    snprintf(out, size, "?");
    return;
  }
  snprintf(out, size, "%s %d", MONTHS[t->tm_mon % 12], t->tm_mday);
}

// Room for the longest text of describeGap().
static const size_t GAP_TEXT_MAX = 256;

// A line for the daily email on the days between two daily reports that had the solar charger's
// readings, `from` and `until` (UTC seconds), where the reports between them did not come: the client
// hibernated, was off with LOAD, or had no link. The dates are on a clock that is `offsetAt(t)` minutes
// ahead of UTC at the time t. False, and nothing to tell, where the reports follow each other, or where
// the log has no day of that time whose figures can all be.
//
// The amp hours out of LOAD are told where the log has any. The first log of a real controller had none
// on any day, also on those on which the client ran from LOAD the day long (under 0.1 A): 0.0 may so
// only say that the controller does not count a load that small.
inline bool describeGap(const Copy &copy, uint32_t from, uint32_t until, int (*offsetAt)(uint32_t), char *out,
                        size_t size) {
  if (from == 0 || until <= from || until - from <= REPORTS_APART_SEC) {
    return false;
  }
  const Total t = copy.total(from, until);
  if (t.days == 0) {
    return false;
  }
  char first[16];
  char last[16];
  dateText(from, offsetAt(from), first, sizeof(first));
  dateText(until, offsetAt(until), last, sizeof(last));
  const int length = snprintf(
      out, size,
      "no daily report told of the solar charger between %s and %s. By the charger's own log (%u day%s) the "
      "battery was between %.2f and %.2f V in that time, %.1f Ah went into it",
      first, last, (unsigned)t.days, t.days == 1 ? "" : "s", (double)t.batteryMin, (double)t.batteryMax,
      (double)t.ampHoursIn);
  if (t.ampHoursOut >= 0.05f && length > 0 && (size_t)length < size) {
    snprintf(out + length, size - (size_t)length, " and %.1f Ah out of LOAD", (double)t.ampHoursOut);
  }
  return true;
}

// Which of these times the daily emails told of, so that each is told once. Each has a mark of its own:
// where there are two, the log's days of the earlier one can come after an email told of the later one.
class GapsTold {
 public:
  // An email is being made. What the one before it had is news still, unless that went out.
  void begin() {
    for (Gap &gap : _gaps) {
      if (!gap.told) {
        gap = Gap();
      }
    }
  }
  // An email told of the time between these two reports, or of a longer one that it was a part of until
  // a report from in between came late.
  bool has(uint32_t from, uint32_t until) const {
    for (const Gap &gap : _gaps) {
      if (gap.told && gap.from <= from && until <= gap.until) {
        return true;
      }
    }
    return false;
  }
  // The email that is being made tells of it.
  void add(uint32_t from, uint32_t until) {
    Gap &older = _gaps[_gaps[0].until <= _gaps[1].until ? 0 : 1];
    older.from = from;
    older.until = until;
    older.told = false;
  }
  // It went out.
  void sent() {
    for (Gap &gap : _gaps) {
      gap.told = true;
    }
  }

 private:
  struct Gap {
    uint32_t from = 0;
    uint32_t until = 0;  // 0: the place is free
    bool told = false;
  };
  // Two are enough: each is longer than REPORTS_APART_SEC, and an email tells only of those that ended in
  // the two days before it.
  Gap _gaps[2];
};

}  // namespace chargerlog

#endif  // TANKALARM_CHARGER_LOG_H
