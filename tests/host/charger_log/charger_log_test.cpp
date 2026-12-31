// Host tests of TankAlarm-112025-Common/src/TankAlarm_ChargerLog.h: the SunSaver MPPT's own log of its
// days, as the client reads it from a simulated controller and writes it into notes, and as the server
// keeps what they bring and shows it.
//
//   make -C tests/host/charger_log test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
//
// The client's own code around it, on a simulated charger, is in ../charger_watch, and the server's in
// ../panel_server.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <ArduinoJson.h>

#include "TankAlarm_ChargerLog.h"

using namespace chargerlog;

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    ++gChecks;                                                         \
    if (!(cond)) {                                                     \
      ++gFailures;                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
    }                                                                  \
  } while (0)
#define CHECK_TEXT(got, want)                                                                               \
  do {                                                                                                      \
    ++gChecks;                                                                                              \
    const std::string got_ = (got);                                                                         \
    const std::string want_ = (want);                                                                       \
    if (got_ != want_) {                                                                                    \
      ++gFailures;                                                                                          \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                                       \
  } while (0)
#define CHECK_NUM(got, want)                                                                \
  do {                                                                                      \
    ++gChecks;                                                                              \
    const long long got_ = (long long)(got);                                                \
    const long long want_ = (long long)(want);                                              \
    if (got_ != want_) {                                                                    \
      ++gFailures;                                                                          \
      printf("FAIL %s:%d: %s is %lld, want %lld\n", __FILE__, __LINE__, #got, got_, want_); \
    }                                                                                       \
  } while (0)

static std::string jsonOf(JsonVariantConst v) {
  std::string text;
  serializeJson(v, text);
  return text;
}
// A fixed sequence of pseudo-random numbers.
static uint32_t gSeed = 1;
static uint32_t randomBelow(uint32_t n) {
  gSeed = gSeed * 1664525UL + 1013904223UL;
  return (gSeed >> 8) % n;
}

static const uint32_t ALL = 0xFFFFFFFFul;
static const uint32_t T0 = 1798000042ul;  // December 2026

// ---------------------------------------------------------------------------------------------
// Records
// ---------------------------------------------------------------------------------------------

// A record from the bytes of its registers as they come over the line, the higher one of each first.
static Record fromBytes(const std::vector<uint8_t> &bytes) {
  Record r;
  memset(&r, 0, sizeof(r));
  for (size_t i = 0; i < bytes.size(); ++i) {
    r.w[i / 2] = (uint16_t)(r.w[i / 2] | bytes[i] << (i % 2 == 0 ? 8 : 0));
  }
  return r;
}

// A day's record at some hours, with figures that tell it from every other.
static Record someDay(uint32_t hours, uint32_t salt = 0) {
  Record r;
  memset(&r, 0, sizeof(r));
  r.w[0] = (uint16_t)hours;
  r.w[1] = (uint16_t)((hours >> 16) & 0xFFu);
  r.w[3] = (uint16_t)(4100 + (hours * 7 + salt * 13) % 200);  // about 12.1 to 12.7 V
  r.w[4] = (uint16_t)(4700 + (hours * 11 + salt) % 200);
  r.w[5] = (uint16_t)((hours * 3 + salt * 5) % 300);
  r.w[6] = (uint16_t)((hours * 5 + salt * 3) % 100);
  r.w[9] = (uint16_t)(6800 + (hours + salt) % 500);
  r.w[10] = (uint16_t)((hours + salt * 17) % 300);
  r.w[12] = (uint16_t)((hours * 2 + salt) % 400);
  return r;
}

// Base64 the plain way: the record's bits as a row of 0 and 1, six at a time.
static std::string plainBase64(const Record &r) {
  std::string bits;
  for (uint8_t i = 0; i < WORDS; ++i) {
    for (int bit = 15; bit >= 0; --bit) {
      bits += ((r.w[i] >> bit) & 1) != 0 ? '1' : '0';
    }
  }
  bits += "00";
  std::string text;
  for (size_t i = 0; i < bits.size(); i += 6) {
    text += "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"[strtol(bits.substr(i, 6).c_str(), nullptr, 2)];
  }
  return text;
}
static std::string textOf(const Record &r) {
  char text[TEXT_LENGTH + 1];
  memset(text, 'x', sizeof(text));
  chargerlog::textOf(r, text);
  CHECK_NUM(text[TEXT_LENGTH], 0);
  return text;
}

static void testText() {
  Record r;
  memset(&r, 0, sizeof(r));
  CHECK_TEXT(textOf(r), std::string(43, 'A'));
  memset(&r, 0xFF, sizeof(r));
  CHECK_TEXT(textOf(r), std::string(42, '/') + "8");
  // By hand: 0x00 0x4F 0x79 is AE95, and the last four bits are the last figure's upper ones.
  CHECK_TEXT(textOf(fromBytes({0x00, 0x4F, 0x79})).substr(0, 5), "AE95A");
  memset(&r, 0, sizeof(r));
  r.w[WORDS - 1] = 0x0005;
  CHECK_TEXT(textOf(r), std::string(42, 'A') + "U");

  for (int i = 0; i < 3000; ++i) {
    for (uint8_t w = 0; w < WORDS; ++w) {
      r.w[w] = (uint16_t)randomBelow(0x10000);
    }
    const std::string text = textOf(r);
    CHECK_TEXT(text, plainBase64(r));
    Record back;
    memset(&back, 0x5A, sizeof(back));
    CHECK(recordOf(text.c_str(), &back));
    CHECK(same(r, back));
    // One character of it changed: another record, or none.
    std::string other = text;
    const size_t at = randomBelow(TEXT_LENGTH);
    other[at] = other[at] == 'A' ? 'B' : 'A';
    if (recordOf(other.c_str(), &back)) {
      CHECK(!same(r, back));
    }
  }

  // What is none.
  const std::string text = textOf(someDay(20345));
  Record back;
  CHECK(recordOf(text.c_str(), &back));
  CHECK(!recordOf(nullptr, &back));
  CHECK(!recordOf("", &back));
  CHECK(!recordOf(text.substr(0, 42).c_str(), &back));
  CHECK(!recordOf((text + "A").c_str(), &back));
  CHECK(!recordOf((text + "=").c_str(), &back));
  for (const char bad : {'=', ' ', '-', '_', '.', '\n', '"', '\x7F', '\x80', '\xFF'}) {
    for (const size_t at : {(size_t)0, (size_t)21, (size_t)42}) {
      std::string wrong = text;
      wrong[at] = bad;
      CHECK(!recordOf(wrong.c_str(), &back));
    }
  }
  // The two bits after the record's 256 are empty: only every fourth character can be the last.
  size_t taken = 0;
  for (size_t i = 0; i < 64; ++i) {
    std::string end = text;
    end[42] = BASE64[i];
    const bool ok = recordOf(end.c_str(), &back);
    CHECK_NUM(ok, i % 4 == 0);
    taken += ok;
  }
  CHECK_NUM(taken, 16);
}

static void testHoursAndPlaces() {
  // The hours are the first register and the low byte of the second, whatever is in the bytes around
  // them; the alarms are the second one's high byte and the third.
  CHECK_NUM(hoursOf(fromBytes({0x4F, 0x79, 0xFF, 0x00, 0xFF, 0xFF, 0xFF})), 20345);
  CHECK_NUM(hoursOf(fromBytes({0x34, 0x56, 0x00, 0x12})), 0x123456);
  CHECK_NUM(hoursOf(fromBytes({0xFF, 0xFF, 0x00, 0xFF})), 0xFFFFFF);
  CHECK_NUM(hoursOf(fromBytes({0x00, 0x00, 0xFF, 0x00, 0xFF, 0xFF})), 0);
  CHECK_NUM(alarmsOf(fromBytes({0xFF, 0xFF, 0x56, 0xFF, 0x12, 0x34, 0xFF})), 0x123456);
  CHECK_NUM(alarmsOf(fromBytes({0x4F, 0x79, 0x80, 0x00, 0x08, 0x00})), 0x080080);
  CHECK_NUM(alarmsOf(fromBytes({0xFF, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0xFF})), 0);
  // As the code first read them, from the specification: the six bytes as they come, highest first.
  CHECK(hoursOf(fromBytes({0x00, 0x4F, 0x79})) != 20345);
  CHECK(!isRecord(0));
  CHECK(isRecord(1));
  CHECK(isRecord(0xFFFFFE));
  CHECK(!isRecord(0xFFFFFF));
  CHECK_NUM(countOf(0), 0);
  CHECK_NUM(countOf(1), 1);
  CHECK_NUM(countOf(0x80000001ul), 2);
  CHECK_NUM(countOf(ALL), 32);
  CHECK_NUM(countOf(0x00F0F000ul), 8);
}

// ---------------------------------------------------------------------------------------------
// The client's reads
// ---------------------------------------------------------------------------------------------

// The controller at the other end of SolarManager::readExtra(), with its log.
struct Charger {
  Record log[RECORDS];
  uint32_t hours = 0;
  uint8_t next = 0;  // the place of the next record
  // What becomes of a request, by its number: an answer, if nothing else is said.
  std::map<size_t, SolarManager::ExtraRead> fate;
  // The registers that the function of the polls gives, and the other one: every one of them, if
  // nothing else is said.
  std::set<uint16_t> refusedByFirst, refusedByOther;
  std::set<uint16_t> silent;                  // no answer for these
  std::map<size_t, Record> writtenBefore;     // the controller writes a record right before a request
  // A controller that empties the place after the one that it writes: after every second place (2), as
  // the one at the Silas site was seen to do on three days (TankAlarm_ChargerLog.h, at Record), or after
  // every place (1). 0: one that writes over the oldest record and empties nothing.
  uint8_t empties = 0;
  uint16_t emptyWord = 0x0000;  // what an emptied place reads as, in each of its words
  int emptied = -1;             // the last place that lost a record so, ...
  std::map<int, Record> gaveWay;  // ... the record that each place lost so last, ...
  unsigned long letGo = 0;      // ... and how many records went so

  struct Asked {
    uint16_t address;
    bool other;
  };
  std::vector<Asked> asked;

  Charger() { memset(log, 0, sizeof(log)); }

  void write(const Record &r) {
    log[next] = r;
    emptyAfter(next);
    next = (uint8_t)((next + 1) % RECORDS);
  }
  // What the controller does to the place after the one that it has begun to write.
  void emptyAfter(uint8_t place) {
    if (empties == 0 || place % empties != 0) {
      return;
    }
    const uint8_t after = (uint8_t)((place + 1) % RECORDS);
    if (isRecord(hoursOf(log[after]))) {
      emptied = after;
      gaveWay[after] = log[after];
      ++letGo;
    }
    for (uint8_t w = 0; w < WORDS; ++w) {
      log[after].w[w] = emptyWord;
    }
  }

  SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word, bool otherFunction) {
    const size_t number = asked.size();
    if (fate.count(number) != 0 && fate[number] == SolarManager::EXTRA_READ_NOT_ASKED) {
      fate.erase(number);
      return SolarManager::EXTRA_READ_NOT_ASKED;
    }
    asked.push_back({address, otherFunction});
    if (writtenBefore.count(number) != 0) {
      write(writtenBefore[number]);
    }
    const bool ofLog = address >= 0x8000 && address <= 0x81FF;
    CHECK(ofLog || address == 0x0021 || address == 0x0022);  // it asks for nothing else
    if (silent.count(address) != 0) {
      return SolarManager::EXTRA_READ_MISSED;
    }
    if (fate.count(number) != 0 && fate[number] != SolarManager::EXTRA_READ_OK) {
      return fate[number];
    }
    if ((otherFunction ? refusedByOther : refusedByFirst).count(address) != 0) {
      return SolarManager::EXTRA_READ_REFUSED;
    }
    *word = ofLog ? log[(address - 0x8000) / 16].w[address % 16]
                  : (uint16_t)(address == 0x0021 ? hours >> 16 : hours);
    return SolarManager::EXTRA_READ_OK;
  }
};

// The whole log: a record a day, the last at `newest` hours, the oldest at place `first`.
static void fillLog(Charger *c, uint32_t newest, uint8_t first = 0, uint8_t count = RECORDS) {
  c->next = first;
  for (uint8_t i = 0; i < count; ++i) {
    c->write(someDay(newest - 24u * (count - 1u - i)));
  }
  c->hours = newest + 5;
}

struct Poll {
  uint32_t nowSec;
  size_t requests;
};
// Polls a minute apart until the pass is over, or `most` of them. Returns how many there were.
template <class Bus>
static unsigned pass(Reader *reader, Bus *c, uint32_t *nowSec, unsigned most = 10000) {
  unsigned polls = 0;
  bool begun = false, over = false;
  while (polls < most) {
    const size_t before = c->asked.size();
    const bool ended = reader->read(*c, *nowSec);
    CHECK(c->asked.size() - before <= Reader::READS_PER_POLL);
    *nowSec += 60;
    ++polls;
    // A pass that has ended asks for nothing, and says that it has ended at its last poll alone.
    const size_t after = c->asked.size();
    begun = begun || after > before;
    if (begun && after == before) {
      CHECK(over && !ended);
      return polls - 1;
    }
    CHECK(!over);
    CHECK(!ended || reader->passed());
    over = ended;
  }
  return polls;
}

// What the reader holds, by its own note.
static std::map<int, std::string> heldBy(const Reader &reader) {
  JsonDocument doc;
  reader.write(doc.to<JsonObject>(), reader.held(), 0);
  std::map<int, std::string> records;
  const uint32_t places = doc["n"] | 0u;
  size_t n = 0;
  for (int i = 0; i < RECORDS; ++i) {
    if (((places >> i) & 1u) != 0) {
      records[i] = doc["b"][n++] | "";
    }
  }
  CHECK_NUM(n, doc["b"].size());
  CHECK_NUM(places, reader.held());
  return records;
}
static std::map<int, std::string> heldByCharger(const Charger &c) {
  std::map<int, std::string> records;
  for (int i = 0; i < RECORDS; ++i) {
    if (isRecord(hoursOf(c.log[i]))) {
      records[i] = plainBase64(c.log[i]);
    }
  }
  return records;
}

static void testFirstPass() {
  for (const uint8_t first : {0, 7, 31}) {
    Charger c;
    fillLog(&c, 20340, first);
    Reader reader;
    CHECK_NUM(reader.held(), 0);
    CHECK_NUM(reader.unsent(), 0);
    CHECK(!reader.whole() && !reader.passed());
    CHECK(reader.at(0) == nullptr);

    uint32_t now = 12;
    reader.read(c, now);
    CHECK_NUM(c.asked.size(), 16);
    CHECK(!reader.whole() && !reader.passed());
    const unsigned polls = pass(&reader, &c, &now);
    CHECK_NUM(polls + 1, 37);
    CHECK(reader.whole() && reader.passed());
    CHECK_NUM(reader.held(), ALL);
    CHECK_NUM(reader.unsent(), ALL);
    CHECK(heldBy(reader) == heldByCharger(c));
    for (uint8_t place = 0; place < RECORDS; ++place) {
      CHECK(reader.at(place) != nullptr && same(*reader.at(place), c.log[place]));
    }
    CHECK(reader.at(RECORDS) == nullptr);

    // Each record in turn, its first two words once more after it, then the hourmeter.
    CHECK_NUM(c.asked.size(), 32 * 18 + 3);
    size_t n = 0;
    for (int record = 0; record < 32; ++record) {
      for (int word = 0; word < 18; ++word, ++n) {
        CHECK_NUM(c.asked[n].address, 0x8000 + record * 16 + word % 16);
        CHECK(!c.asked[n].other);
      }
    }
    CHECK_NUM(c.asked[n].address, 0x0021);
    CHECK_NUM(c.asked[n + 1].address, 0x0022);
    CHECK_NUM(c.asked[n + 2].address, 0x0021);

    reader.sent(0x0000FFFFul, 0);
    CHECK_NUM(reader.unsent(), 0xFFFF0000ul);
    CHECK_NUM(reader.held(), ALL);
    reader.sent(ALL, 0);
    CHECK_NUM(reader.unsent(), 0);

    reader.reset();
    CHECK_NUM(reader.held(), 0);
    CHECK_NUM(reader.unsent(), 0);
    CHECK(!reader.whole() && !reader.passed());
    c.asked.clear();
    reader.read(c, now);
    CHECK_NUM(c.asked.size(), 16);  // at once
  }
}

static void testLaterPasses() {
  Charger c;
  fillLog(&c, 20340, 5);  // the newest is at place 4
  CHECK_NUM(hoursOf(c.log[4]), 20340);
  Reader reader;
  uint32_t now = 100;
  pass(&reader, &c, &now);
  reader.sent(ALL, 0);

  // Nothing for three hours after the end of a pass, by the client's time.
  const uint32_t ended = 100 + 36 * 60;
  c.asked.clear();
  for (uint32_t at = ended; at < ended + 10800; at += 59) {
    reader.read(c, at);
  }
  reader.read(c, ended + 10799);
  CHECK_NUM(c.asked.size(), 0);

  // Then the first two words of each record, and the newest two whole.
  now = ended + 10800;
  CHECK_NUM(pass(&reader, &c, &now), 7);
  CHECK_NUM(c.asked.size(), 32 * 2 + 2 * 16 + 3);
  CHECK_NUM(reader.unsent(), 0);
  CHECK(reader.whole());
  std::map<uint16_t, int> times;
  for (const Charger::Asked &a : c.asked) {
    ++times[a.address];
  }
  for (int record = 0; record < 32; ++record) {
    const bool newest = record == 4 || record == 3;
    CHECK_NUM(times[(uint16_t)(0x8000 + record * 16)], newest ? 2 : 1);
    CHECK_NUM(times[(uint16_t)(0x8001 + record * 16)], newest ? 2 : 1);
    CHECK_NUM(times[(uint16_t)(0x8002 + record * 16)], newest ? 1 : 0);
    CHECK_NUM(times[(uint16_t)(0x800F + record * 16)], newest ? 1 : 0);
  }

  // A new record takes the place of the oldest.
  c.hours += 24;
  c.write(someDay(20364));
  c.asked.clear();
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(c.asked.size(), 32 * 2 + 3 * 16 + 3);
  CHECK_NUM(reader.unsent(), 1ul << 5);
  CHECK(heldBy(reader) == heldByCharger(c));
  // It stays unsent until it is sent, however many passes there are.
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 1ul << 5);
  reader.sent(1ul << 5, 0);

  // The newest gets other figures at the same hours, and so does the one before it, whose last ones can
  // have come after a pass. Of the older ones such a change is not looked for.
  c.log[5].w[5] ^= 1;
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 1ul << 5);
  c.log[4].w[15] ^= 1;
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 3ul << 4);
  CHECK(heldBy(reader) == heldByCharger(c));
  reader.sent(ALL, 0);
  // By their hours, not by their place: the newest two around the ring's end.
  fillLog(&c, 21000, 1);  // the newest at place 0, the one before it at 31
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), ALL);
  CHECK(heldBy(reader) == heldByCharger(c));
  reader.sent(ALL, 0);
  c.log[0].w[2] ^= 0x0100;
  c.log[31].w[14] ^= 0x8000;
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 0x80000001ul);
  CHECK(heldBy(reader) == heldByCharger(c));

  // A new head alone is enough: its second word has eight bits of the alarms.
  reader.sent(ALL, 0);
  c.log[12].w[1] ^= 0x0100;
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 1ul << 12);
  CHECK(heldBy(reader) == heldByCharger(c));

  // The client's time in seconds starts over after 136 years.
  Charger d;
  fillLog(&d, 500);
  Reader late;
  uint32_t at = 0xFFFFFFFFul - 37 * 60;
  pass(&late, &d, &at);
  CHECK(late.whole());
  d.asked.clear();
  const uint32_t before = at;
  late.read(d, before + 9000);
  CHECK_NUM(d.asked.size(), 0);
  late.read(d, before + 10800);
  CHECK_NUM(d.asked.size(), 16);
}

static void testEmptyPlaces() {
  // A controller that is some days old. Both words that say "no record" do.
  Charger c;
  for (int i = 0; i < RECORDS; ++i) {
    memset(&c.log[i], i % 2 == 0 ? 0x00 : 0xFF, sizeof(Record));
  }
  c.log[9].w[7] = 0x1234;  // the hourmeter alone says it
  fillLog(&c, 60, 0, 3);
  Reader reader;
  uint32_t now = 0;
  pass(&reader, &c, &now);
  CHECK_NUM(c.asked.size(), 3 * 18 + 29 * 2 + 3);
  CHECK_NUM(reader.held(), 7);
  CHECK_NUM(reader.unsent(), 7);
  CHECK(reader.whole());
  CHECK(heldBy(reader) == heldByCharger(c));
  // All of them went out only where none is left out.
  reader.sent(5, 0);
  CHECK(reader.wholeOwed());
  CHECK_NUM(reader.unsent(), 2);
  // Passes go on in the same way, and find the next one.
  reader.sent(7, 0);
  CHECK(!reader.wholeOwed());
  c.write(someDay(84));
  c.asked.clear();
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(c.asked.size(), 32 * 2 + 3 * 16 + 3);
  CHECK_NUM(reader.unsent(), 8);
  CHECK(!reader.wholeOwed());
  reader.sent(8, 0);
  CHECK(!reader.wholeOwed());

  // One that has none.
  Charger none;
  Reader empty;
  now = 0;
  none.hours = 3;
  CHECK_NUM(pass(&empty, &none, &now), 5);
  CHECK_NUM(none.asked.size(), 67);
  CHECK(empty.whole());
  CHECK_NUM(empty.held(), 0);
  CHECK_NUM(empty.unsent(), 0);
  CHECK(empty.wholeOwed());
  empty.sent(0, 0);
  CHECK(!empty.wholeOwed());
}

static void testClearedLog() {
  // The records are gone, or the controller is another one while the client went on.
  Charger c;
  fillLog(&c, 20340);
  Reader reader;
  uint32_t now = 0;
  pass(&reader, &c, &now);
  reader.sent(ALL, 0);
  for (int i = 10; i < RECORDS; ++i) {
    memset(&c.log[i], 0, sizeof(Record));
  }
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.held(), 0x3FF);
  // All that is left goes out again, and says that it is all.
  CHECK(reader.wholeOwed());
  CHECK_NUM(reader.unsent(), 0x3FF);
  JsonDocument doc;
  reader.write(doc.to<JsonObject>(), reader.unsent(), 0);
  CHECK_NUM(doc["all"] | 0, 1);
  // Once: the places that stay empty change nothing.
  reader.sent(ALL, 0);
  now += 10800;
  pass(&reader, &c, &now);
  CHECK_NUM(reader.unsent(), 0);
  CHECK(!reader.wholeOwed());

  // Where nothing is left there is nothing new either, and yet something to tell, or the server would keep the
  // days until the controller writes the next one.
  Charger wiped;
  fillLog(&wiped, 20340);
  Reader owes;
  now = 0;
  CHECK(owes.wholeOwed());
  pass(&owes, &wiped, &now);
  CHECK(owes.wholeOwed());
  owes.sent(ALL, 0);
  CHECK(!owes.wholeOwed());
  memset(wiped.log, 0xFF, sizeof(wiped.log));
  now += 10800;
  pass(&owes, &wiped, &now);
  CHECK(owes.wholeOwed() && owes.whole());
  CHECK_NUM(owes.held(), 0);
  CHECK_NUM(owes.unsent(), 0);
  owes.write(doc.to<JsonObject>(), owes.held(), now);
  CHECK_NUM(doc["all"] | 0, 1);
  CHECK(doc["n"].is<uint32_t>() && doc["n"] == 0 && doc["b"].size() == 0);
  owes.sent(owes.held(), 0);
  CHECK(!owes.wholeOwed());
  // And so it is of another charger from the start.
  owes.reset();
  CHECK(owes.wholeOwed());

  Charger other;
  fillLog(&other, 100, 0, 2);
  now += 10800;
  pass(&reader, &other, &now);
  CHECK_NUM(reader.held(), 3);
  CHECK_NUM(reader.unsent(), 3);
  CHECK(heldBy(reader) == heldByCharger(other));
  // Its newest two are read whole at each pass, though those of before had higher hours.
  reader.sent(ALL, 0);
  ++other.log[0].w[6];
  ++other.log[1].w[5];
  now += 10800;
  pass(&reader, &other, &now);
  CHECK_NUM(reader.unsent(), 3);
  CHECK(heldBy(reader) == heldByCharger(other));

  // A record that is gone at one pass, as after a wrong reading, and there again at the next.
  Charger back;
  fillLog(&back, 20340);
  Reader r;
  now = 0;
  pass(&r, &back, &now);
  const Record kept = back.log[5];
  memset(&back.log[5], 0, sizeof(Record));
  r.sent(ALL, 0);
  now += 10800;
  pass(&r, &back, &now);
  CHECK_NUM(r.held(), ALL & ~(1ul << 5));
  CHECK(r.wholeOwed());
  CHECK_NUM(r.unsent(), ALL & ~(1ul << 5));
  r.sent(ALL, 0);
  back.log[5] = kept;
  now += 10800;
  pass(&r, &back, &now);
  CHECK_NUM(r.held(), ALL);
  CHECK_NUM(r.unsent(), 1ul << 5);
  CHECK(heldBy(r) == heldByCharger(back));
}

// The controller writes a record while the client reads the log: before each request of a pass in turn.
static void testWrittenMeanwhile() {
  size_t caught = 0;
  for (size_t at = 0; at < 32 * 18 + 3; ++at) {
    for (const int first : {0, 13}) {
      Charger c;
      fillLog(&c, 20340, (uint8_t)first);  // the oldest is at `first`, and gives way
      const std::map<int, std::string> before = heldByCharger(c);
      Record written = someDay(20365, 1);  // another first word than the old one's ...
      written.w[1] ^= 0x8000;              // ... and another second: one of the alarms' lower eight bits
      c.writtenBefore[at] = written;
      Reader reader;
      uint32_t now = 0;
      pass(&reader, &c, &now);
      const std::map<int, std::string> after = heldByCharger(c);
      CHECK(reader.whole());
      // Each record that it has is the old one or the new one, never some of both.
      const std::map<int, std::string> held = heldBy(reader);
      for (const auto &record : held) {
        CHECK(record.second == before.at(record.first) || record.second == after.at(record.first));
      }
      // The one that was written meanwhile can be left for the next pass, no other.
      CHECK(held.size() == 32 || (held.size() == 31 && held.count(first) == 0));
      caught += held.size() == 31;
      now += 10800;
      pass(&reader, &c, &now);
      CHECK(heldBy(reader) == after);
      CHECK_NUM(reader.unsent(), ALL);
    }
  }
  CHECK_NUM(caught, 2 * 17);  // between the first word's two reads, or the second's

  // The same in a later pass: the old record stays until the new one was read whole.
  for (size_t at = 0; at < 32 * 2 + 2 * 16 + 3; ++at) {
    Charger c;
    fillLog(&c, 20340, 13);
    Reader reader;
    uint32_t now = 0;
    pass(&reader, &c, &now);
    reader.sent(ALL, 0);
    const std::map<int, std::string> before = heldByCharger(c);
    c.asked.clear();
    c.writtenBefore[at] = someDay(20365, 1);
    now += 10800;
    pass(&reader, &c, &now);
    const std::map<int, std::string> after = heldByCharger(c);
    CHECK(heldBy(reader) == before || heldBy(reader) == after);
    CHECK_NUM(reader.unsent(), heldBy(reader) == after ? 1ul << 13 : 0);
    now += 10800;
    pass(&reader, &c, &now);
    CHECK(heldBy(reader) == after);
    CHECK_NUM(reader.unsent(), 1ul << 13);
  }
}

static void testMisses() {
  // Any request without an answer ends its poll, and is made again at the next.
  for (size_t at = 0; at < 32 * 18 + 3; at += 7) {
    Charger c;
    fillLog(&c, 20340);
    c.fate[at] = SolarManager::EXTRA_READ_MISSED;
    Reader reader;
    uint32_t now = 0;
    const unsigned polls = pass(&reader, &c, &now);
    CHECK_NUM(c.asked.size(), 32 * 18 + 4);
    CHECK_NUM(c.asked[at].address, c.asked[at + 1].address);
    CHECK(polls == 37 || polls == 38);
    CHECK(reader.whole());
    CHECK(heldBy(reader) == heldByCharger(c));
  }
  {
    Charger c;
    fillLog(&c, 20340);
    c.fate[3] = SolarManager::EXTRA_READ_MISSED;
    Reader reader;
    reader.read(c, 0);
    CHECK_NUM(c.asked.size(), 4);
    reader.read(c, 60);
    CHECK_NUM(c.asked.size(), 20);
  }

  // One that is never answered: the pass is given up after eight polls, and begins again from the first
  // record three hours later. What was read before it is there.
  Charger c;
  fillLog(&c, 20340);
  c.silent.insert(0x8000 + 3 * 16 + 5);
  Reader reader;
  uint32_t now = 0;
  unsigned polls = pass(&reader, &c, &now);
  CHECK_NUM(polls, 3 + 8);  // 59 requests before it: three polls and a part of the first of the eight
  CHECK_NUM(c.asked.size(), 3 * 18 + 5 + 8);
  CHECK_NUM(reader.held(), 7);
  CHECK_NUM(reader.unsent(), 7);
  CHECK(reader.at(2) != nullptr && reader.at(3) == nullptr);
  CHECK(!reader.whole() && reader.passed());
  const uint32_t ended = (polls - 1) * 60;
  c.asked.clear();
  reader.read(c, ended + 10799);
  CHECK_NUM(c.asked.size(), 0);
  reader.read(c, ended + 10800);
  CHECK_NUM(c.asked.size(), 16);
  CHECK_NUM(c.asked[0].address, 0x8000);
  CHECK(!reader.whole());

  // Seven are not eight, and an answer in between starts the count over.
  for (const int misses : {7, 8}) {
    Charger d;
    fillLog(&d, 20340);
    for (int i = 0; i < misses; ++i) {
      d.fate[20 + i] = SolarManager::EXTRA_READ_MISSED;
      d.fate[20 + misses + 1 + i] = SolarManager::EXTRA_READ_MISSED;
    }
    Reader r;
    now = 0;
    pass(&r, &d, &now);
    CHECK_NUM(r.whole(), misses == 7);
  }
  // A refusal is an answer too.
  {
    Charger d;
    fillLog(&d, 20340);
    for (int i = 0; i < 7; ++i) {
      d.fate[20 + i] = SolarManager::EXTRA_READ_MISSED;
      d.fate[28 + i] = SolarManager::EXTRA_READ_MISSED;
    }
    d.fate[27] = SolarManager::EXTRA_READ_REFUSED;
    Reader r;
    now = 0;
    pass(&r, &d, &now);
    CHECK(r.whole());
    CHECK(heldBy(r) == heldByCharger(d));
  }

  // The last record was read, and the hourmeter gives no answer: the log is whole, without it.
  Charger e;
  fillLog(&e, 20340);
  e.silent.insert(0x0022);
  Reader dateless;
  now = 0;
  pass(&dateless, &e, &now);
  CHECK(dateless.whole());
  CHECK_NUM(dateless.held(), ALL);
  JsonDocument doc;
  dateless.write(doc.to<JsonObject>(), 1, now);
  CHECK(doc["h"].isNull() && doc["ago"].isNull());
  // A pass later it does.
  e.silent.clear();
  now += 10800;
  pass(&dateless, &e, &now);
  doc.clear();
  dateless.write(doc.to<JsonObject>(), 1, now);
  CHECK_NUM(doc["h"] | 0, 20345);

  // A controller that says nothing at all.
  Charger dead;
  for (uint16_t i = 0; i < 512; ++i) {
    dead.silent.insert((uint16_t)(0x8000 + i));
  }
  Reader silent;
  now = 0;
  CHECK_NUM(pass(&silent, &dead, &now), 8);
  CHECK_NUM(dead.asked.size(), 8);
  CHECK(!silent.whole() && silent.passed());
  // The next pass has its own eight polls.
  now += 10800;
  CHECK_NUM(pass(&silent, &dead, &now), 8);
  CHECK_NUM(dead.asked.size(), 16);
}

static void testRefusals() {
  // The log by one function, the hourmeter by the other, in all four ways.
  for (int way = 0; way < 4; ++way) {
    Charger c;
    fillLog(&c, 20340);
    std::set<uint16_t> &logRefused = (way & 1) != 0 ? c.refusedByFirst : c.refusedByOther;
    for (uint16_t i = 0; i < 512; ++i) {
      logRefused.insert((uint16_t)(0x8000 + i));
    }
    std::set<uint16_t> &hoursRefused = (way & 2) != 0 ? c.refusedByFirst : c.refusedByOther;
    hoursRefused.insert(0x0021);
    hoursRefused.insert(0x0022);
    Reader reader;
    uint32_t now = 0;
    pass(&reader, &c, &now);
    CHECK(reader.whole());
    CHECK(heldBy(reader) == heldByCharger(c));
    JsonDocument doc;
    reader.write(doc.to<JsonObject>(), 1, 0);
    CHECK_NUM(doc["h"] | 0, 20345);
    // It keeps to the one that was answered: one request more at the first record, and at the
    // hourmeter where that one is of the other.
    CHECK_NUM(c.asked.size(), 32 * 18 + 3 + (way == 1 ? 2 : way == 0 ? 0 : 1));
  }

  // No log at all: it is asked for once by each function, and again three hours later.
  Charger none;
  fillLog(&none, 20340);
  for (uint16_t i = 0; i < 512; ++i) {
    none.refusedByFirst.insert((uint16_t)(0x8000 + i));
    none.refusedByOther.insert((uint16_t)(0x8000 + i));
  }
  Reader reader;
  uint32_t now = 0;
  CHECK_NUM(pass(&reader, &none, &now), 1);
  CHECK_NUM(none.asked.size(), 2);
  CHECK(none.asked[0].other != none.asked[1].other);
  CHECK(!reader.whole() && reader.passed());
  CHECK_NUM(reader.held(), 0);
  JsonDocument doc;
  reader.write(doc.to<JsonObject>(), reader.held(), now);
  CHECK_TEXT(jsonOf(doc), "{\"no\":1}");
  none.asked.clear();
  now += 10800;
  pass(&reader, &none, &now);
  CHECK_NUM(none.asked.size(), 2);

  // Refused by one function, no answer by the other, so that the pass is given up: the next one tries both
  // again, and here it is the first one that gives the log then.
  Charger late;
  fillLog(&late, 20340);
  late.fate[0] = SolarManager::EXTRA_READ_REFUSED;
  for (int i = 1; i <= 8; ++i) {
    late.fate[i] = SolarManager::EXTRA_READ_MISSED;
  }
  late.fate[9] = SolarManager::EXTRA_READ_REFUSED;
  Reader patient;
  now = 0;
  CHECK_NUM(pass(&patient, &late, &now), 8);
  CHECK_NUM(late.asked.size(), 9);
  CHECK(!patient.whole());
  now += 10800;
  pass(&patient, &late, &now);
  CHECK(!late.asked[0].other && late.asked[1].other && late.asked[9].other && !late.asked[10].other);
  CHECK(patient.whole());
  CHECK(heldBy(patient) == heldByCharger(late));

  // A log that is shorter, also by a part of a record: what is there, and the hourmeter.
  for (const uint16_t more : {0, 1, 5, 15}) {
    Charger shorter;
    fillLog(&shorter, 20340);
    for (uint16_t i = (uint16_t)(20 * 16 + more); i < 512; ++i) {
      shorter.refusedByFirst.insert((uint16_t)(0x8000 + i));
      shorter.refusedByOther.insert((uint16_t)(0x8000 + i));
    }
    Reader some;
    now = 0;
    pass(&some, &shorter, &now);
    CHECK_NUM(shorter.asked.size(), 20 * 18 + more + 2 + 3);
    CHECK(some.whole());
    CHECK_NUM(some.held(), 0xFFFFF);
    doc.clear();
    some.write(doc.to<JsonObject>(), 1, now);
    CHECK_NUM(doc["h"] | 0, 20345);
  }

  // The hourmeter refused: the log is whole, without dates.
  Charger dateless;
  fillLog(&dateless, 20340);
  dateless.refusedByFirst.insert(0x0021);
  dateless.refusedByOther.insert(0x0021);
  Reader r;
  now = 0;
  pass(&r, &dateless, &now);
  CHECK(r.whole());
  CHECK_NUM(r.held(), ALL);
  doc.clear();
  r.write(doc.to<JsonObject>(), 1, now);
  CHECK(doc["h"].isNull() && doc["ago"].isNull());
}

// Polls at which no request is made, or only some of the sixteen.
static void testRequestsNotMade() {
  Charger c;
  fillLog(&c, 20340);
  Reader reader;
  for (int i = 0; i < 50; ++i) {
    c.fate[0] = SolarManager::EXTRA_READ_NOT_ASKED;
    CHECK(!reader.read(c, (uint32_t)i * 60));
    CHECK_NUM(c.asked.size(), 0);
  }
  CHECK(!reader.passed());
  // Each poll is cut short after one request more than the one before it.
  uint32_t now = 50 * 60;
  size_t made = 0;
  for (size_t part = 1; !reader.passed(); part = part % 16 + 1) {
    c.fate[made + part] = SolarManager::EXTRA_READ_NOT_ASKED;
    CHECK_NUM(reader.read(c, now), reader.passed());
    now += 60;
    made = std::min(made + part, (size_t)(32 * 18 + 3));
    CHECK_NUM(c.asked.size(), made);
    if (made < 32 * 18 + 3 && part == 16) {
      c.fate.erase(made);  // sixteen are made in any case
    }
  }
  CHECK(reader.whole());
  CHECK(heldBy(reader) == heldByCharger(c));
}

// The hourmeter's high word goes on between its two reads: neither half of the old count and half of the
// new one, nor a time that is not its own.
static void testHourmeterTurns() {
  struct Turning : Charger {
    SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word, bool other) {
      const SolarManager::ExtraRead got = Charger::readExtra(address, word, other);
      if (address == 0x0022) {
        ++hours;
      }
      return got;
    }
  } c;
  fillLog(&c, 65530);
  c.hours = 65534;
  Reader reader;
  const auto hoursAndAgo = [&reader](uint32_t nowSec) {
    JsonDocument doc;
    reader.write(doc.to<JsonObject>(), 1, nowSec);
    return std::to_string(doc["h"] | 0) + " " + std::to_string(doc["ago"] | 0);
  };
  uint32_t now = 0;
  pass(&reader, &c, &now);
  CHECK_NUM(c.hours, 65535);
  CHECK_TEXT(hoursAndAgo(36 * 60), "65534 0");  // the pass has 37 polls, a minute apart
  now = 20000;
  pass(&reader, &c, &now);                      // 65535, and then 65536
  CHECK_NUM(c.hours, 65536);
  CHECK_TEXT(hoursAndAgo(20000 + 6 * 60), "65534 " + std::to_string(20000 + 6 * 60 - 36 * 60));
  now = 40000;
  pass(&reader, &c, &now);
  CHECK_TEXT(hoursAndAgo(40000 + 6 * 60 + 5), "65536 5");
}

// ---------------------------------------------------------------------------------------------
// The note
// ---------------------------------------------------------------------------------------------

static void testWrite() {
  Charger c;
  fillLog(&c, 20340, 0, 3);
  Reader reader;
  uint32_t now = 1000;
  pass(&reader, &c, &now);
  const std::string first = plainBase64(c.log[0]), second = plainBase64(c.log[1]), third = plainBase64(c.log[2]);
  // The hourmeter was read at the end of the pass, seven minutes after its beginning.
  const uint32_t readAt = 1000 + 7 * 60;
  JsonDocument doc;
  reader.write(doc.to<JsonObject>(), reader.unsent(), readAt);
  CHECK_TEXT(jsonOf(doc), "{\"h\":20345,\"ago\":0,\"all\":1,\"n\":7,\"b\":[\"" + first + "\",\"" + second + "\",\"" + third + "\"]}");
  doc.clear();
  reader.write(doc.to<JsonObject>(), 5, readAt + 7201);
  CHECK_TEXT(jsonOf(doc), "{\"h\":20345,\"ago\":7201,\"n\":5,\"b\":[\"" + first + "\",\"" + third + "\"]}");
  // Only what it holds.
  doc.clear();
  reader.write(doc.to<JsonObject>(), 0xFFF2, 0);
  CHECK_NUM(doc["n"] | 0, 2);
  CHECK_NUM(doc["b"].size(), 1);
  doc.clear();
  reader.write(doc.to<JsonObject>(), ALL, 0);
  CHECK_NUM(doc["n"] | 0, 7);
  CHECK_NUM(doc["all"] | 0, 1);

  // All that it has read is not all that there is before the first pass is over.
  Charger full;
  fillLog(&full, 20340);
  Reader early;
  early.read(full, 0);
  early.read(full, 60);
  early.read(full, 120);
  CHECK_NUM(early.held(), 3);
  doc.clear();
  early.write(doc.to<JsonObject>(), early.held(), 120);
  CHECK_TEXT(jsonOf(doc), "{\"n\":3,\"b\":[\"" + plainBase64(full.log[0]) + "\",\"" + plainBase64(full.log[1]) + "\"]}");

  // The whole of a full log, with the highest place's bit. In 1,500 characters or so.
  now = 180;
  pass(&early, &full, &now);
  const uint32_t read = now;
  doc.clear();
  early.write(doc.to<JsonObject>(), ALL, read);
  CHECK_NUM(doc["n"] | 0u, 4294967295ul);
  CHECK_NUM(doc["b"].size(), 32);
  const std::string text = jsonOf(doc);
  CHECK(text.find("\"n\":4294967295,") != std::string::npos);
  CHECK(text.size() > 1400 && text.size() < 1560);

  // An empty log is one, and nothing read is not.
  Charger none;
  none.hours = 3;
  Reader empty;
  now = 0;
  pass(&empty, &none, &now);
  doc.clear();
  empty.write(doc.to<JsonObject>(), empty.held(), 4 * 60);
  CHECK_TEXT(jsonOf(doc), "{\"h\":3,\"ago\":0,\"all\":1,\"n\":0,\"b\":[]}");
  Reader never;
  doc.clear();
  never.write(doc.to<JsonObject>(), 0, 60);
  CHECK_TEXT(jsonOf(doc), "{\"no\":2}");

  // Without memory the document says so, and the reader is as it was.
  struct NoMemory : Allocator {
    size_t left;
    explicit NoMemory(size_t bytes) : left(bytes) {}
    void *allocate(size_t n) override {
      if (n > left) return nullptr;
      left -= n;
      return malloc(n);
    }
    void deallocate(void *p) override { free(p); }
    void *reallocate(void *p, size_t n) override {
      if (n > left) return nullptr;
      left -= n;
      return realloc(p, n);
    }
  };
  bool some = false, whole = false;
  for (size_t bytes = 0; bytes < 60000; bytes += 500) {
    NoMemory memory(bytes);
    JsonDocument tight(&memory);
    early.write(tight["log"].to<JsonObject>(), ALL, read);
    const bool ok = !tight.overflowed();
    CHECK(!ok || jsonOf(tight["log"]) == text);
    some = some || !ok;
    whole = whole || ok;
    CHECK(!whole || ok);
  }
  CHECK(some && whole);
}

// ---------------------------------------------------------------------------------------------
// The figures of a record
// ---------------------------------------------------------------------------------------------

static uint16_t rawVolts(float v) { return (uint16_t)lroundf(v * SS_SCALE_DIVISOR / SS_SCALE_VOLTAGE_12V); }
static bool near(float a, float b) { return fabsf(a - b) < 0.002f; }

static void testDay() {
  // Each figure at its bytes, by the specification's structure, as the controller keeps it: the lowest
  // byte of a figure first, and of the two bytes of a register the second one comes first over the line.
  std::vector<uint8_t> bytes(32, 0);
  const auto put = [&bytes](size_t at, uint32_t value, size_t count) {
    for (size_t i = 0; i < count; ++i) {
      bytes[(at + i) ^ 1u] = (uint8_t)(value >> (8 * i));
    }
  };
  put(0, 20345, 3);
  put(3, SS_ALARM_FET_OPEN | SS_ALARM_P12, 3);
  put(6, rawVolts(12.10f), 2);
  put(8, rawVolts(14.40f), 2);
  put(10, 123, 2);
  put(12, 45, 2);
  put(14, SS_ARRAY_FAULT_OVERCURRENT, 2);
  put(16, SS_LOAD_FAULT_SHORT_CIRCUIT, 2);
  put(18, rawVolts(21.50f), 2);
  put(20, 121, 2);
  put(22, 7, 2);
  put(24, 305, 2);
  put(26, 0xFFFF, 2);  // not used
  Day d = dayOf(fromBytes(bytes));
  CHECK_NUM(d.hours, 20345);
  CHECK(near(d.batteryMin, 12.10f));
  CHECK(near(d.batteryMax, 14.40f));
  CHECK(near(d.ampHoursIn, 12.3f));
  CHECK(near(d.ampHoursOut, 4.5f));
  CHECK(near(d.panelMax, 21.50f));
  CHECK_NUM(d.absorption, 121);
  CHECK_NUM(d.equalize, 7);
  CHECK_NUM(d.floating, 305);
  char names[charger::CONDITION_NAMES_MAX];
  charger::nameConditions(d.conditions, names, sizeof(names));
  CHECK_TEXT(names, "short circuit on LOAD, charge current too high, charger transistor open");

  // The alarms' third byte is bits 16 to 23.
  put(3, 0x030000, 3);
  put(14, 0, 2);
  put(16, 0, 2);
  CHECK_NUM(dayOf(fromBytes(bytes)).conditions, 0);  // the 12 V supply and a limit: not told, but known
  put(3, 0x108000, 3);                               // bit 20 has no meaning: nothing of the word is taken
  CHECK_NUM(dayOf(fromBytes(bytes)).conditions, 0);
  put(3, 0x028000, 3);
  CHECK(dayOf(fromBytes(bytes)).conditions != 0);
  // Bits 18 and 19 have no names either, but a real controller sets them: what stands beside them is told.
  for (const uint32_t unnamed : {0x040000ul, 0x080000ul, 0x0C0000ul}) {
    put(3, unnamed, 3);
    CHECK_NUM(dayOf(fromBytes(bytes)).conditions, 0);
    put(3, unnamed | SS_ALARM_FET_OPEN | SS_ALARM_CURRENT_OFFSET, 3);
    charger::nameConditions(dayOf(fromBytes(bytes)).conditions, names, sizeof(names));
    CHECK_TEXT(names, "charger transistor open, current reading off");
    put(3, unnamed | 0x100000ul | SS_ALARM_FET_OPEN, 3);  // not beside one of the others
    CHECK_NUM(dayOf(fromBytes(bytes)).conditions, 0);
  }
  // Of the other two words each stands by itself.
  put(3, 0, 3);
  put(14, 0x8000, 2);
  put(16, SS_LOAD_FAULT_OVERCURRENT, 2);
  charger::nameConditions(dayOf(fromBytes(bytes)).conditions, names, sizeof(names));
  CHECK_TEXT(names, "overload on LOAD");
  // Those that raise no alarm belong to the day as well.
  put(3, SS_ALARM_HOT, 3);
  put(14, SS_ARRAY_FAULT_EEPROM_EDIT, 2);
  put(16, 0, 2);
  charger::nameConditions(dayOf(fromBytes(bytes)).conditions, names, sizeof(names));
  CHECK_TEXT(names, "charger hot, restart due for new settings");

  // What cannot be is none.
  const auto battery = [&](float low, float high) {
    put(6, rawVolts(low), 2);
    put(8, rawVolts(high), 2);
    const Day day = dayOf(fromBytes(bytes));
    CHECK_NUM(isnan(day.batteryMin), isnan(day.batteryMax));
    return !isnan(day.batteryMin);
  };
  CHECK(battery(12.0f, 14.0f));
  CHECK(battery(12.5f, 12.5f));
  CHECK(battery(5.01f, 39.99f));
  CHECK(!battery(4.99f, 14.0f));
  CHECK(!battery(12.0f, 40.01f));
  CHECK(!battery(12.6f, 12.5f));
  CHECK(!battery(0.0f, 0.0f));
  put(10, 4000, 2);
  put(12, 4001, 2);
  d = dayOf(fromBytes(bytes));
  CHECK(near(d.ampHoursIn, 400.0f));
  CHECK(isnan(d.ampHoursOut));
  put(10, 0xFFFF, 2);
  put(12, 0, 2);
  d = dayOf(fromBytes(bytes));
  CHECK(isnan(d.ampHoursIn));
  CHECK(near(d.ampHoursOut, 0.0f));
  put(18, rawVolts(79.99f), 2);
  CHECK(!isnan(dayOf(fromBytes(bytes)).panelMax));
  put(18, rawVolts(80.01f), 2);
  CHECK(isnan(dayOf(fromBytes(bytes)).panelMax));
  for (const size_t at : {20, 22, 24}) {
    for (const uint16_t minutes : {(uint16_t)0, (uint16_t)1500, (uint16_t)1501, (uint16_t)0xFFFF}) {
      put(20, 11, 2);
      put(22, 12, 2);
      put(24, 13, 2);
      put(at, minutes, 2);
      d = dayOf(fromBytes(bytes));
      const int want = minutes <= 1500 ? minutes : -1;
      CHECK_NUM(d.absorption, at == 20 ? want : 11);
      CHECK_NUM(d.equalize, at == 22 ? want : 12);
      CHECK_NUM(d.floating, at == 24 ? want : 13);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The server's copy
// ---------------------------------------------------------------------------------------------

// A note's "log", as Reader::write() makes it.
struct Note {
  uint32_t hours = 0, ago = 0;
  bool all = false;
  uint32_t prev = 0;
  std::map<int, Record> records;

  std::string json() const {
    JsonDocument doc;
    if (hours != 0) {
      doc["h"] = hours;
      doc["ago"] = ago;
    }
    if (all) {
      doc["all"] = 1;
    }
    if (prev != 0) {
      doc["prev"] = prev;
    }
    uint32_t places = 0;
    JsonArray texts = doc["b"].to<JsonArray>();
    for (const auto &r : records) {
      places |= 1ul << r.first;
      texts.add(plainBase64(r.second));
    }
    doc["n"] = places;
    return jsonOf(doc);
  }
};
static bool take(Copy *copy, const std::string &json, uint32_t when) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  return copy->take(doc.as<JsonObjectConst>(), when);
}
static bool take(Copy *copy, const Note &note, uint32_t when) { return take(copy, note.json(), when); }

static std::string pageOf(const Copy &copy) {
  JsonDocument doc;
  copy.writePage(doc.to<JsonObject>());
  return jsonOf(doc);
}
// What it holds: the place, the hours and the date of each record, the newest first, and its words.
struct Held {
  int place;
  uint32_t hours, end;
  std::string words;
  bool operator==(const Held &o) const {
    return place == o.place && hours == o.hours && end == o.end && words == o.words;
  }
};
static std::string wordsOf(const Record &r) {
  std::string text;
  for (uint8_t i = 0; i < WORDS; ++i) {
    char word[8];
    snprintf(word, sizeof(word), "%s%04X", i > 0 ? " " : "", (unsigned)r.w[i]);
    text += word;
  }
  return text;
}
static std::vector<Held> heldBy(const Copy &copy) {
  JsonDocument doc;
  copy.writePage(doc.to<JsonObject>());
  std::vector<Held> held;
  for (JsonObjectConst day : doc["days"].as<JsonArrayConst>()) {
    held.push_back({day["place"] | -1, day["h"] | 0u, day["end"] | 0u, day["raw"] | ""});
  }
  CHECK_NUM(copy.empty(), held.empty());
  for (size_t i = 1; i < held.size(); ++i) {
    CHECK(held[i - 1].hours >= held[i].hours);
  }
  return held;
}
static std::string placesOf(const Copy &copy) {
  std::string text;
  for (const Held &h : heldBy(copy)) {
    text += (text.empty() ? "" : " ") + std::to_string(h.place) + ":" + std::to_string(h.hours);
  }
  return text;
}
// The date of the record at some hours; 0: none, or no such record.
static uint32_t dateAt(const Copy &copy, uint32_t hours) {
  for (const Held &h : heldBy(copy)) {
    if (h.hours == hours) {
      return h.end;
    }
  }
  return 0;
}

static void testPage() {
  Copy copy;
  CHECK(copy.empty() && !copy.whole());
  CHECK_NUM(copy.no(), NO_LOG_NONE);
  CHECK_TEXT(pageOf(copy), "{\"whole\":false,\"days\":[]}");

  std::vector<uint8_t> bytes = {0x4F, 0x64, 0x00, 0x00, 0x00, 0x00, 0x10, 0x05, 0x13, 0x13, 0x00, 0x7B, 0x00, 0x2D,
                                0x00, 0x00, 0x00, 0x02, 0x1C, 0x78, 0x00, 0x79, 0x00, 0x00, 0x01, 0x31};
  Note note;
  note.hours = 20345;
  note.all = true;
  note.records[3] = fromBytes(bytes);
  bytes[1] = 0x4C;                                  // the day before
  bytes[6] = 0xFF;                                  // and nothing in it that can be
  bytes[10] = bytes[12] = bytes[18] = bytes[20] = bytes[22] = bytes[24] = 0xFF;
  bytes[17] = 0;
  note.records[2] = fromBytes(bytes);
  CHECK(take(&copy, note, T0));
  CHECK(copy.whole() && !copy.empty());
  CHECK_TEXT(pageOf(copy),
             "{\"read\":1798000042,\"hours\":20345,\"whole\":true,\"days\":["
             "{\"h\":20324,\"end\":1797924442,\"bMin\":12.52,\"bMax\":14.9,\"in\":12.3,\"out\":4.5,\"pMax\":22.2,"
             "\"ab\":121,\"eq\":0,\"fl\":305,\"faults\":\"overload on LOAD\",\"place\":3,"
             "\"raw\":\"4F64 0000 0000 1005 1313 007B 002D 0000 0002 1C78 0079 0000 0131 0000 0000 0000\"},"
             "{\"h\":20300,\"end\":1797838042,\"place\":2,"
             "\"raw\":\"4F4C 0000 0000 FF05 1313 FF7B FF2D 0000 0000 FF78 FF79 FF00 FF31 0000 0000 0000\"}]}");
}

static void testTake() {
  // A whole log, then the days.
  Copy copy;
  Note whole;
  whole.hours = 20345;
  whole.all = true;
  for (int i = 0; i < RECORDS; ++i) {
    whole.records[i] = someDay(20340 - 24u * (31u - (uint32_t)i));
  }
  CHECK(take(&copy, whole, T0));
  CHECK(copy.whole());
  std::vector<Held> held = heldBy(copy);
  CHECK_NUM(held.size(), 32);
  for (int i = 0; i < 32 && i < (int)held.size(); ++i) {
    const uint32_t hours = 20340 - 24u * (uint32_t)i;
    CHECK(held[i] == (Held{31 - i, hours, T0 - (20345 - hours) * 3600, wordsOf(someDay(hours))}));
  }
  // The same again changes nothing.
  const std::string page = pageOf(copy);
  CHECK(take(&copy, whole, T0));
  CHECK_TEXT(pageOf(copy), page);

  Note day;
  day.hours = 20369;
  day.records[0] = someDay(20364);
  CHECK(take(&copy, day, T0 + 86400));
  held = heldBy(copy);
  CHECK_NUM(held.size(), 32);
  CHECK(held[0] == (Held{0, 20364, T0 + 86400 - 5 * 3600, wordsOf(someDay(20364))}));
  CHECK_NUM(held[31].place, 1);
  CHECK_NUM(dateAt(copy, 20340), T0 - 5 * 3600);

  // A part, to a server that had nothing.
  Copy fresh;
  CHECK(take(&fresh, day, T0 + 86400));
  CHECK(!fresh.whole());
  CHECK_TEXT(placesOf(fresh), "0:20364");

  // A whole log takes away what it does not have, a part does not.
  Note few;
  few.hours = 110;
  few.all = true;
  few.records[0] = someDay(81);
  few.records[1] = someDay(105);
  CHECK(take(&copy, few, T0 + 90000));
  CHECK_TEXT(placesOf(copy), "1:105 0:81");
  CHECK_NUM(dateAt(copy, 105), T0 + 90000 - 5 * 3600);
  // ... down to nothing at all.
  Note nothing;
  nothing.hours = 3;
  nothing.all = true;
  CHECK(take(&copy, nothing, T0 + 95000));
  CHECK(copy.empty() && copy.whole());
  CHECK_TEXT(pageOf(copy), "{\"read\":1798095042,\"whole\":true,\"days\":[]}");
}

static void testLateNotes() {
  Note monday, tuesday, wednesday;
  monday.hours = 1005;
  monday.records[7] = someDay(1000);
  tuesday.hours = 1029;
  tuesday.records[8] = someDay(1024);
  tuesday.records[7] = someDay(1000, 1);  // the same day with its last figures
  wednesday.hours = 1053;
  wednesday.records[9] = someDay(1048);
  const uint32_t at = T0, later = T0 + 86400, last = T0 + 2 * 86400;

  // In any order, and each of them twice, they come to the same, and so do the dates.
  std::vector<int> order = {0, 1, 2};
  std::string want;
  do {
    for (int twice = 0; twice < 4; ++twice) {
      Copy copy;
      const Note *notes[] = {&monday, &tuesday, &wednesday};
      const uint32_t times[] = {at, later, last};
      for (const int n : order) {
        CHECK(take(&copy, *notes[n], times[n]));
        if (twice == n) {
          CHECK(take(&copy, *notes[n], times[n]));
        }
      }
      if (twice == 3) {
        for (int n = 0; n < 3; ++n) {
          CHECK(take(&copy, *notes[n], times[n]));
        }
      }
      if (want.empty()) {
        want = pageOf(copy);
        CHECK_TEXT(placesOf(copy), "9:1048 8:1024 7:1000");
        CHECK_TEXT(heldBy(copy)[2].words, wordsOf(someDay(1000, 1)));
        CHECK_NUM(dateAt(copy, 1000), at - 5 * 3600);
        CHECK_NUM(dateAt(copy, 1048), last - 5 * 3600);
      }
      CHECK_TEXT(pageOf(copy), want);
    }
  } while (std::next_permutation(order.begin(), order.end()));

  // A whole log that comes late brings what no newer note told of, and takes away only what is older.
  Note whole;
  whole.hours = 1010;
  whole.all = true;
  whole.records[7] = someDay(1000, 2);
  whole.records[6] = someDay(976);
  whole.records[8] = someDay(400);  // of 32 days before
  Note old;
  old.hours = 981;
  old.records[20] = someDay(970);
  Copy copy;
  CHECK(take(&copy, old, at));
  CHECK(take(&copy, tuesday, later));
  CHECK(!copy.whole());
  CHECK_TEXT(placesOf(copy), "8:1024 7:1000 20:970");
  CHECK(take(&copy, whole, at + 18000));
  CHECK(!copy.whole());  // the notes between the two can have been lost
  CHECK_TEXT(placesOf(copy), "8:1024 7:1000 6:976");
  CHECK_TEXT(heldBy(copy)[1].words, wordsOf(someDay(1000, 1)));
  // Its time does not take the newest note's place.
  CHECK(pageOf(copy).find("\"read\":" + std::to_string(later) + ",\"hours\":1029,") != std::string::npos);

  // What is older than a whole log brings nothing: it had all that there was.
  CHECK(take(&copy, old, at + 18000 - 1));
  CHECK_TEXT(placesOf(copy), "8:1024 7:1000 6:976");
  // Between the whole log and the newest note it does.
  CHECK(take(&copy, old, at + 18000 + 1));
  CHECK_TEXT(placesOf(copy), "8:1024 7:1000 6:976 20:970");
  // Until another whole log comes that is newer than it.
  CHECK(take(&copy, whole, at + 18000 + 1));
  CHECK_TEXT(placesOf(copy), "8:1024 7:1000 6:976");

  // Two notes of the same time are in order: the second one's figures stand.
  Copy same;
  CHECK(take(&same, monday, at));
  Note second = monday;
  second.hours = 1006;
  second.records[7] = someDay(1000, 9);
  CHECK(take(&same, second, at));
  CHECK_TEXT(heldBy(same)[0].words, wordsOf(someDay(1000, 9)));
  CHECK(pageOf(same).find("\"hours\":1006,") != std::string::npos);
}

// Each note with a part of the log names the last one before it, ...
static void testNamingTheNoteBefore() {
  Charger c;
  fillLog(&c, 20340, 0, 3);
  Reader reader;
  const auto prev = [&](uint32_t places) {
    JsonDocument doc;
    reader.write(doc.to<JsonObject>(), places, 0);
    CHECK(doc["all"].isNull() || doc["prev"].isNull());
    return doc["prev"].isNull() ? std::string("none") : jsonOf(doc["prev"]);
  };
  // Before the first pass is over. A note without records is none that the next one names.
  CHECK_TEXT(prev(0), "none");
  reader.sent(0, T0);
  reader.read(c, 0);
  reader.read(c, 60);
  CHECK_NUM(reader.held(), 1);
  CHECK_TEXT(prev(1), "none");
  reader.sent(1, T0 + 100);
  CHECK_TEXT(prev(1), std::to_string(T0 + 100));
  uint32_t now = 120;
  pass(&reader, &c, &now);
  CHECK_TEXT(prev(7), "none");  // all of it
  CHECK_TEXT(prev(6), std::to_string(T0 + 100));
  reader.sent(7, T0 + 200);
  CHECK_TEXT(prev(6), std::to_string(T0 + 200));
  reader.sent(4, T0 + 300);
  CHECK_TEXT(prev(6), std::to_string(T0 + 300));
  reader.reset();  // another charger
  reader.read(c, 0);
  reader.read(c, 60);
  CHECK_TEXT(prev(1), "none");
}

// ... so the server knows where one is missing: it does not have all of the log then, until a whole one comes.
static void testMissingNotes() {
  for (const uint32_t t0 : {T0, 0x80000000u}) {  // the second one is in the year 2038
    const uint32_t t1 = t0 + 86400, t2 = t1 + 86400, t3 = t2 + 86400;
    const auto part = [](int place, uint32_t hours, uint32_t before) {
      Note note;
      note.hours = hours + 5;
      note.prev = before;
      note.records[place] = someDay(hours);
      return note;
    };
    const Note one = part(8, 1024, t0), two = part(9, 1048, t1), three = part(10, 1072, t2);
    Note start;
    start.hours = 1005;
    start.all = true;
    start.records[7] = someDay(1000);
    Note again = start;  // the whole log on the third day
    again.hours = 1077;
    again.records[8] = someDay(1024);
    again.records[9] = someDay(1048);
    again.records[10] = someDay(1072);
    const auto whole = [](const std::vector<std::pair<const Note *, uint32_t>> &notes) {
      Copy copy;
      for (const auto &note : notes) {
        CHECK(take(&copy, *note.first, note.second));
      }
      return copy.whole();
    };
    CHECK(whole({{&start, t0}}));
    CHECK(whole({{&start, t0}, {&one, t1}, {&two, t2}, {&three, t3}}));
    // Notes that come twice.
    CHECK(whole({{&start, t0}, {&start, t0}, {&one, t1}, {&one, t1}, {&start, t0}, {&two, t2}, {&one, t1}, {&three, t3}}));
    // One is lost: the next one shows it. Also where that is the whole log.
    CHECK(!whole({{&start, t0}, {&two, t2}}));
    CHECK(!whole({{&start, t0}, {&two, t2}, {&three, t3}}));
    CHECK(!whole({{&start, t0}, {&one, t1}, {&three, t3}}));
    CHECK(!whole({{&one, t1}, {&two, t2}, {&three, t3}}));
    // One with all of the log makes up for it, but not where it is an old one that comes late.
    CHECK(whole({{&start, t0}, {&two, t2}, {&again, t3}}));
    CHECK(!whole({{&two, t2}, {&start, t0}}));
    CHECK(!whole({{&two, t2}, {&start, t0}, {&three, t3}}));
    // What else comes late then changes nothing.
    CHECK(whole({{&start, t0}, {&two, t2}, {&again, t3}, {&one, t1}, {&start, t0}}));
    CHECK(whole({{&three, t3}, {&again, t3}}));  // in the same second
    CHECK(whole({{&again, t3}, {&three, t3}}));
    // One that names none is of a client that was started again, and has not read all of its log yet.
    const Note first = part(9, 1048, 0);
    CHECK(!whole({{&start, t0}, {&one, t1}, {&first, t2}}));
    // A note that says why there are no records is none of them.
    Copy copy;
    CHECK(take(&copy, start, t0));
    CHECK(take(&copy, "{\"no\":2}", t0 + 100));
    CHECK(copy.whole());
    CHECK(take(&copy, one, t1));
    CHECK(copy.whole());
    // And a text is no time.
    std::string odd = two.json();
    const std::string name = "\"prev\":" + std::to_string(t1);
    CHECK(odd.find(name) != std::string::npos);
    odd.replace(odd.find(name), name.size(), "\"prev\":\"" + std::to_string(t1) + "\"");
    CHECK(take(&copy, odd, t2));
    CHECK(!copy.whole() && placesOf(copy) == "9:1048 8:1024 7:1000");
  }
}

static void testDates() {
  // A record keeps the date that it came with. A later note would date it by hours that the controller
  // did not count while it had no power.
  Copy copy;
  Note first;
  first.hours = 1005;
  first.records[4] = someDay(1000);
  CHECK(take(&copy, first, T0));
  CHECK_NUM(dateAt(copy, 1000), T0 - 5 * 3600);
  Note after;
  after.hours = 1010;
  after.all = true;
  after.records[3] = someDay(976);
  after.records[4] = someDay(1000);
  const uint32_t later = T0 + 4 * 86400;  // three days and more without power
  CHECK(take(&copy, after, later));
  CHECK_NUM(dateAt(copy, 1000), T0 - 5 * 3600);
  CHECK_NUM(dateAt(copy, 976), later - 34 * 3600);
  // Also when its figures change, but not when another record takes its place.
  after.records[4] = someDay(1000, 5);
  after.hours = 1012;
  CHECK(take(&copy, after, later + 100));
  CHECK_NUM(dateAt(copy, 1000), T0 - 5 * 3600);
  after.records[4] = someDay(1008);
  CHECK(take(&copy, after, later + 200));
  CHECK_NUM(dateAt(copy, 1008), later + 200 - 4 * 3600);
  // Nor when the place was empty meanwhile.
  after.records.erase(4);
  CHECK(take(&copy, after, later + 300));
  after.hours = 1020;
  after.records[4] = someDay(1008);
  CHECK(take(&copy, after, later + 400));
  CHECK_NUM(dateAt(copy, 1008), later + 400 - 12 * 3600);
  after.records.erase(4);
  CHECK(take(&copy, after, later + 500));
  Note young;  // another controller, in its first hours
  young.hours = 3;
  young.all = true;
  young.records[4] = someDay(1);
  CHECK(take(&copy, young, later + 600));
  CHECK_NUM(dateAt(copy, 1), later + 600 - 2 * 3600);

  // The hourmeter was read some time before the note.
  Copy aged;
  Note old = first;
  old.ago = 7200;
  CHECK(take(&aged, old, T0));
  CHECK_NUM(dateAt(aged, 1000), T0 - 7200 - 5 * 3600);
  CHECK(pageOf(aged).find("\"read\":" + std::to_string(T0 - 7200) + ",\"hours\":1005,") != std::string::npos);
  // A note that does not say how long before counts from its own time.
  Copy at;
  CHECK(take(&at, "{\"h\":1005,\"n\":16,\"b\":[\"" + plainBase64(someDay(1000)) + "\"]}", T0));
  CHECK_NUM(dateAt(at, 1000), T0 - 5 * 3600);
  // The order of the notes goes by their own times all the same.
  Note fresher = first;
  fresher.records[4] = someDay(1000, 3);
  CHECK(take(&aged, fresher, T0 - 1));
  CHECK_TEXT(heldBy(aged)[0].words, wordsOf(someDay(1000)));
  CHECK(take(&aged, fresher, T0 + 1));
  CHECK_TEXT(heldBy(aged)[0].words, wordsOf(someDay(1000, 3)));
  Copy before;  // before 1970
  old.ago = T0;
  CHECK(take(&before, old, T0));
  CHECK_NUM(dateAt(before, 1000), 0);
  CHECK(pageOf(before).find("\"read\"") == std::string::npos);

  // Without the hourmeter, or a time, there is no date, until a note has both.
  Copy dateless;
  Note none = first;
  none.hours = 0;
  CHECK(take(&dateless, none, T0));
  CHECK_NUM(dateAt(dateless, 1000), 0);
  CHECK(pageOf(dateless).find("\"end\"") == std::string::npos);
  CHECK(pageOf(dateless).find("\"hours\"") == std::string::npos);
  Copy timeless;
  CHECK(take(&timeless, first, 0));
  CHECK_NUM(dateAt(timeless, 1000), 0);
  CHECK(pageOf(timeless).find("\"read\"") == std::string::npos);
  CHECK(take(&timeless, first, T0));
  CHECK_NUM(dateAt(timeless, 1000), T0 - 5 * 3600);
  Note second;
  second.hours = 1006;
  second.records[5] = someDay(1003);
  CHECK(take(&dateless, second, T0 + 3600));
  CHECK_NUM(dateAt(dateless, 1000), T0 + 3600 - 6 * 3600);

  // The client read the record after its last look at the hourmeter.
  Note new_;
  new_.hours = 998;
  new_.records[4] = someDay(1000);
  const auto dateAhead = [&new_](uint32_t when) {
    Copy ahead;
    CHECK(take(&ahead, new_, when));
    return dateAt(ahead, 1000);
  };
  CHECK_NUM(dateAhead(T0), T0 + 2 * 3600);
  CHECK_NUM(dateAhead(0), 0);  // of no known time

  // Dates that a word of 32 bits does not hold are none.
  CHECK_NUM(dateAhead(4294967294ul - 7200), 4294967294ul);
  CHECK_NUM(dateAhead(4294967295ul - 7200), 0);
  CHECK_NUM(dateAhead(4294967295ul), 0);
  for (const uint32_t early : {1u, 5u * 3600, 5u * 3600 + 1}) {
    Copy copyOf1970;
    CHECK(take(&copyOf1970, first, early));  // the record is five hours older than the note
    CHECK_NUM(dateAt(copyOf1970, 1000), early <= 5 * 3600 ? 0 : 1);
  }

  // The hourmeter's words the other way round, as the specification's example has them; and one that fits
  // neither way, which dates nothing.
  for (const uint32_t hours : {1005u, 60000u, 65540u, 131072u + 7u}) {
    Copy turned;
    Note note;
    note.hours = (hours << 16) | (hours >> 16);
    note.records[4] = someDay(hours - 5);
    CHECK(take(&turned, note, T0));
    CHECK_NUM(dateAt(turned, hours - 5), T0 - 5 * 3600);
    CHECK(pageOf(turned).find("\"hours\":" + std::to_string(hours) + ",") != std::string::npos);
  }
  const auto dated = [](uint32_t newest, uint32_t hours) {
    Copy c;
    Note note;
    note.hours = hours;
    note.records[1] = someDay(newest);
    CHECK(take(&c, note, T0));
    CHECK_NUM(pageOf(c).find("\"hours\"") != std::string::npos, dateAt(c, newest) != 0);
    return dateAt(c, newest) != 0;
  };
  CHECK(dated(5000, 5000));
  CHECK(dated(5000, 6000));
  CHECK(!dated(5000, 6001));
  CHECK(dated(5000, 4000));
  CHECK(!dated(5000, 3999));
  CHECK(!dated(5000, 0xFFFFFFFFul));
  CHECK(dated(10, 1));
}

static void testNoLog() {
  Copy copy;
  CHECK(take(&copy, "{\"no\":1}", T0));
  CHECK_NUM(copy.no(), NO_LOG_REFUSED);
  CHECK_TEXT(pageOf(copy), "{\"whole\":false,\"no\":1,\"days\":[]}");
  CHECK(take(&copy, "{\"no\":2}", T0));
  CHECK_NUM(copy.no(), NO_LOG_SILENT);
  CHECK(take(&copy, "{\"no\":7}", T0));  // one that this server does not know
  CHECK_NUM(copy.no(), NO_LOG_SILENT);
  // What came before stays, and a log that comes after it ends it.
  Note note;
  note.hours = 1005;
  note.all = true;
  note.records[4] = someDay(1000);
  CHECK(take(&copy, note, T0 + 10));
  CHECK_NUM(copy.no(), NO_LOG_NONE);
  CHECK(take(&copy, "{\"no\":2}", T0 + 20));
  CHECK_NUM(copy.no(), NO_LOG_SILENT);
  CHECK(copy.whole());
  CHECK_TEXT(placesOf(copy), "4:1000");
  CHECK(pageOf(copy).find("\"read\":" + std::to_string(T0 + 10)) != std::string::npos);
  CHECK(take(&copy, note, T0 + 30));
  CHECK_NUM(copy.no(), NO_LOG_NONE);
  // One that comes late says nothing.
  CHECK(take(&copy, "{\"no\":1}", T0 + 29));
  CHECK_NUM(copy.no(), NO_LOG_NONE);
}

static void testNotesThatAreNone() {
  Copy copy;
  Note note;
  note.hours = 1005;
  note.all = true;
  note.records[4] = someDay(1000);
  CHECK(take(&copy, note, T0));
  const std::string page = pageOf(copy);
  const std::string text = plainBase64(someDay(1024)), other = plainBase64(someDay(1048));
  const auto refused = [&](const std::string &json) {
    CHECK(!take(&copy, json, T0 + 100));
    CHECK_TEXT(pageOf(copy), page);
  };
  refused("{}");
  refused("{\"h\":1029}");
  refused("{\"n\":1}");
  refused("{\"b\":[\"" + text + "\"]}");
  refused("{\"n\":\"1\",\"b\":[\"" + text + "\"]}");
  refused("{\"n\":-1,\"b\":[\"" + text + "\"]}");
  refused("{\"n\":4294967296,\"b\":[\"" + text + "\"]}");
  refused("{\"n\":1,\"b\":[]}");
  refused("{\"n\":0,\"b\":[\"" + text + "\"]}");
  refused("{\"n\":3,\"b\":[\"" + text + "\"]}");
  refused("{\"n\":1,\"b\":[\"" + text + "\",\"" + other + "\"]}");
  refused("{\"n\":1,\"b\":\"" + text + "\"}");
  refused("{\"n\":1,\"b\":[17]}");
  refused("{\"n\":3,\"b\":[\"" + text + "\",\"" + other.substr(1) + "\"]}");  // the first of the two neither
  refused("{\"n\":3,\"b\":[\"" + text + "\",\"" + plainBase64(someDay(0)) + "\"]}");
  refused("{\"n\":1,\"b\":[\"" + plainBase64(someDay(0xFFFFFF)) + "\"]}");
  refused("{\"no\":\"x\"}");
  CHECK(take(&copy, "{\"n\":1,\"b\":[\"" + text + "\"]}", T0 + 100));
  CHECK_TEXT(placesOf(copy), "0:1024 4:1000");
}

// Whether a note is what a server waits for that asked for the log, and when the newest note was.
static void testAnswers() {
  const auto isAnswer = [](const char *json) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
    return answers(doc["log"].as<JsonObjectConst>());
  };
  CHECK(isAnswer("{\"log\":{\"no\":1}}"));
  CHECK(isAnswer("{\"log\":{\"no\":2}}"));
  CHECK(isAnswer("{\"log\":{\"h\":5,\"ago\":0,\"all\":1,\"n\":0,\"b\":[]}}"));
  CHECK(!isAnswer("{\"log\":{\"h\":5,\"ago\":0,\"n\":0,\"b\":[]}}"));
  CHECK(!isAnswer("{\"log\":{\"all\":0}}"));
  CHECK(!isAnswer("{\"log\":{\"no\":\"x\"}}"));
  CHECK(!isAnswer("{\"log\":{}}"));
  CHECK(!isAnswer("{\"log\":7}"));
  CHECK(!isAnswer("{}"));

  Copy copy;
  CHECK_NUM(copy.when(), 0);
  Note day;
  day.hours = 1005;
  day.records[4] = someDay(1000);
  CHECK(!take(&copy, "{}", T0 + 50));
  CHECK_NUM(copy.when(), 0);
  CHECK(take(&copy, day, T0));
  CHECK_NUM(copy.when(), T0);
  CHECK(take(&copy, day, T0 - 100));
  CHECK_NUM(copy.when(), T0);
  CHECK(take(&copy, "{\"no\":2}", T0 + 7));
  CHECK_NUM(copy.when(), T0 + 7);
}

// ---------------------------------------------------------------------------------------------
// What the log says of a time without daily reports
// ---------------------------------------------------------------------------------------------

// A day with these figures: V, and Ah.
static Record dayWith(uint32_t hours, double low, double high, double in, double out) {
  Record r;
  memset(&r, 0, sizeof(r));
  r.w[0] = (uint16_t)hours;
  r.w[1] = (uint16_t)((hours >> 16) & 0xFFu);
  r.w[3] = (uint16_t)lround(low * 32768.0 / 100.0);
  r.w[4] = (uint16_t)lround(high * 32768.0 / 100.0);
  r.w[5] = (uint16_t)lround(in * 10.0);
  r.w[6] = (uint16_t)lround(out * 10.0);
  return r;
}

static void testTotal() {
  // Ten days that end 24 hours apart, the last of them at T0, day 0 at place 20 of the log.
  const uint32_t day = 86400;
  const double low[] = {12.4, 12.2, 11.9, 11.6, 11.3, 11.5, 12.0, 12.2, 12.3, 12.5};
  const double high[] = {13.9, 14.1, 12.8, 12.6, 12.4, 13.2, 14.3, 14.2, 14.1, 14.0};
  Note note;
  note.hours = 5000;
  note.all = true;
  for (int i = 0; i < 10; ++i) {
    note.records[20 + i] = dayWith(5000 - 24u * (uint32_t)(9 - i), low[i], high[i], 10 + i, 5.5);
  }
  Copy copy;
  Total t = copy.total(0, 0xFFFFFFFFul);
  CHECK_NUM(t.days, 0);
  CHECK(isnan(t.batteryMin) && isnan(t.batteryMax) && t.ampHoursIn == 0.0f && t.ampHoursOut == 0.0f);
  CHECK(take(&copy, note, T0));
  // Every span of them: those that end after its beginning, up to its end.
  for (int first = 0; first < 10; ++first) {
    for (int last = first; last < 10; ++last) {
      const uint32_t from = T0 - (uint32_t)(9 - first) * day, until = T0 - (uint32_t)(9 - last) * day;
      for (const uint32_t after : {from - 1, from - day}) {
        for (const uint32_t upTo : {until, until + day - 1}) {
          t = copy.total(after, upTo);
          CHECK_NUM(t.days, last - first + 1);
          CHECK(near(t.batteryMin, (float)*std::min_element(low + first, low + last + 1)));
          CHECK(near(t.batteryMax, (float)*std::max_element(high + first, high + last + 1)));
          double in = 0.0;
          for (int i = first; i <= last; ++i) {
            in += 10 + i;
          }
          CHECK(near(t.ampHoursIn, (float)in) && near(t.ampHoursOut, 5.5f * (float)t.days));
        }
      }
    }
  }
  CHECK_NUM(copy.total(T0, 0xFFFFFFFFul).days, 0);
  CHECK_NUM(copy.total(0, T0 - 9 * day - 1).days, 0);

  // A day with a figure that cannot be is left out of all of it, whichever of them it is.
  const auto without = [&](const Record &r) {
    Copy other;
    Note changed = note;
    changed.records[24] = r;
    CHECK(take(&other, changed, T0));
    const Total all = other.total(0, 0xFFFFFFFFul);
    CHECK_NUM(all.days, 9);
    CHECK(near(all.batteryMin, 11.5f) && near(all.batteryMax, 14.3f));
    CHECK(near(all.ampHoursIn, 145.0f - 14.0f) && near(all.ampHoursOut, 49.5f));
  };
  const uint32_t hours = 5000 - 24u * 5;
  without(dayWith(hours, 0.0, 12.4, 14, 5.5));
  without(dayWith(hours, 11.3, 41.0, 14, 5.5));
  without(dayWith(hours, 11.3, 12.4, 401, 5.5));
  without(dayWith(hours, 11.3, 12.4, 14, 401));
  // And one without a date: the hourmeter of its note is none of this log's.
  Copy undated;
  Note other = note;
  other.hours = 9999999;
  CHECK(take(&undated, other, T0));
  CHECK_NUM(undated.total(0, 0xFFFFFFFFul).days, 0);
  Note next;
  next.hours = 5024;
  next.records[30] = dayWith(5024, 12.0, 14.0, 20, 6);
  CHECK(take(&undated, next, T0 + day));  // it dates them all
  CHECK_NUM(undated.total(0, 0xFFFFFFFFul).days, 11);
  // Nor one that was there with its date, and that the log no longer has.
  note.records.erase(24);
  CHECK(take(&copy, note, T0 + 1));
  t = copy.total(0, 0xFFFFFFFFul);
  CHECK_NUM(t.days, 9);
  CHECK(near(t.batteryMin, 11.5f) && near(t.ampHoursIn, 145.0f - 14.0f));
}

static std::string dateOf(uint32_t at, int offsetMin) {
  char text[16];
  dateText(at, offsetMin, text, sizeof(text));
  return text;
}
static void testDateText() {
  CHECK_TEXT(dateOf(T0, 0), "Dec 23");  // 04:27:22 UTC
  CHECK_TEXT(dateOf(T0, -267), "Dec 23");
  CHECK_TEXT(dateOf(T0, -268), "Dec 22");
  CHECK_TEXT(dateOf(T0, 1172), "Dec 23");
  CHECK_TEXT(dateOf(T0, 1173), "Dec 24");
  CHECK_TEXT(dateOf(1798761599ul, 0), "Dec 31");  // the last second of 2026
  CHECK_TEXT(dateOf(1798761600ul, 0), "Jan 1");
  CHECK_TEXT(dateOf(1798761600ul, -360), "Dec 31");
  CHECK_TEXT(dateOf(1835395200ul, 0), "Feb 29");  // 2028
  CHECK_TEXT(dateOf(0, 0), "Jan 1");
  CHECK_TEXT(dateOf(0, -360), "Dec 31");
  CHECK_TEXT(dateOf(4294967295ul, 720), "Feb 7");  // 2106, past the range of 32 bits
  const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  uint32_t at = 1798761600ul;
  const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  for (int month = 0; month < 12; ++month) {
    for (int day = 1; day <= lengths[month]; ++day, at += 86400) {
      CHECK_TEXT(dateOf(at, 0), std::string(months[month]) + " " + std::to_string(day));
    }
  }
}

// How many minutes a clock is ahead of UTC at a time
static int utc(uint32_t) { return 0; }
static int central(uint32_t) { return -360; }

static std::string gapText(const Copy &copy, uint32_t from, uint32_t until, int (*offsetAt)(uint32_t) = utc) {
  char text[GAP_TEXT_MAX];
  snprintf(text, sizeof(text), "untouched");
  const bool told = describeGap(copy, from, until, offsetAt, text, sizeof(text));
  CHECK(told == (strcmp(text, "untouched") != 0));
  return told ? text : "";
}
static void testDescribeGap() {
  // The charger's days end at 21:00, the reports are at 04:27.
  const uint32_t day = 86400;
  Note note;
  note.hours = 5007;  // as the client reads it for the report at T0
  note.all = true;
  for (int i = 0; i < 6; ++i) {  // day 5 ended seven hours before T0
    note.records[i] = dayWith(5000 - 24u * (uint32_t)(5 - i), 12.0 - 0.2 * i, 14.0 - 0.3 * i, 1.5 * i, 9.5);
  }
  Copy copy;
  CHECK(take(&copy, note, T0));
  // Reports that follow each other leave nothing to tell, nor do those whose hour was moved.
  CHECK_TEXT(gapText(copy, T0 - day, T0), "");
  CHECK_TEXT(gapText(copy, T0 - 36 * 3600, T0), "");
  const std::string two = gapText(copy, T0 - 2 * day, T0);
  CHECK_TEXT(two, "no daily report told of the solar charger between Dec 21 and Dec 23. By the charger's own log (2 days) the "
                  "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it and 19.0 Ah out of LOAD");
  CHECK_TEXT(gapText(copy, T0 - 36 * 3600 - 1, T0),
             "no daily report told of the solar charger between Dec 21 and Dec 23. By the charger's own log (2 days) the "
             "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it and 19.0 Ah out of LOAD");
  CHECK_TEXT(gapText(copy, T0 - 2 * day, T0, central),
             "no daily report told of the solar charger between Dec 20 and Dec 22. By the charger's own log (2 days) the "
             "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it and 19.0 Ah out of LOAD");
  CHECK_TEXT(gapText(copy, T0 - 20 * day, T0 - 5 * day),
             "no daily report told of the solar charger between Dec 3 and Dec 18. By the charger's own log (1 day) the "
             "battery was between 12.00 and 14.00 V in that time, 0.0 Ah went into it and 9.5 Ah out of LOAD");
  // Each date is on the clock of its own time. This clock goes ahead at 08:00 UTC on Mar 14, 2027, and the
  // reports come at 05:30 UTC: half an hour before midnight in winter, half an hour after it in summer.
  const auto changes = [](uint32_t at) { return at < 1805011200ul ? -360 : -300; };
  const uint32_t night = 1805002200ul;
  Copy spring;
  CHECK(take(&spring, note, night + 2 * day));
  CHECK_TEXT(gapText(spring, night, night + 2 * day, changes),
             "no daily report told of the solar charger between Mar 13 and Mar 16. By the charger's own log (2 days) the "
             "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it and 19.0 Ah out of LOAD");
  // The amp hours out of LOAD are told where the log has any.
  Note idle = note;
  idle.records[4] = dayWith(5000 - 24, 11.2, 12.8, 6.0, 0.0);
  idle.records[5] = dayWith(5000, 11.0, 12.5, 7.5, 0.0);
  Copy quiet;
  CHECK(take(&quiet, idle, T0));
  CHECK_TEXT(gapText(quiet, T0 - 2 * day, T0),
             "no daily report told of the solar charger between Dec 21 and Dec 23. By the charger's own log (2 days) the "
             "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it");
  idle.records[4] = dayWith(5000 - 24, 11.2, 12.8, 6.0, 0.1);
  CHECK(take(&quiet, idle, T0 + 1));
  CHECK_TEXT(gapText(quiet, T0 - 2 * day, T0),
             "no daily report told of the solar charger between Dec 21 and Dec 23. By the charger's own log (2 days) the "
             "battery was between 11.00 and 12.80 V in that time, 13.5 Ah went into it and 0.1 Ah out of LOAD");
  // Nor is there where a report is not one, or the log has no day of the time.
  CHECK_TEXT(gapText(copy, 0, T0), "");
  CHECK_TEXT(gapText(copy, T0, T0 - 3 * day), "");
  CHECK_TEXT(gapText(copy, T0, T0), "");
  CHECK_TEXT(gapText(copy, T0 - 20 * day, T0 - 6 * day), "");
  CHECK_TEXT(gapText(copy, T0, T0 + 3 * day), "");
  CHECK_TEXT(gapText(Copy(), T0 - 3 * day, T0), "");

  // The longest text has its room, and one that has not is cut short.
  Note most;
  most.hours = 9000;
  most.all = true;
  for (int i = 0; i < RECORDS; ++i) {
    most.records[i] = dayWith(9000 - 24u * (uint32_t)i, 10.0, 39.99, 400.0, 400.0);
  }
  Copy full;
  const uint32_t end = 1798700000ul;  // the 31st of December
  CHECK(take(&full, most, end));
  const std::string longest = gapText(full, end - 40 * day + 5 * day, end);
  CHECK_TEXT(longest, "no daily report told of the solar charger between Nov 26 and Dec 31. By the charger's own log (32 days) the "
                      "battery was between 10.00 and 39.99 V in that time, 12800.0 Ah went into it and 12800.0 Ah out of LOAD");
  CHECK(longest.size() < GAP_TEXT_MAX - 20);
  // In any room it is cut there, in its first part or in the amp hours out of LOAD after it, and
  // nothing is written past the room.
  for (size_t room = 1; room <= longest.size() + 2; ++room) {
    char small[GAP_TEXT_MAX + 64];
    memset(small, 'x', sizeof(small));
    CHECK(describeGap(full, end - 35 * day, end, utc, small, room));
    CHECK_TEXT(small, longest.substr(0, room - 1));
    const size_t used = std::min(room, longest.size() + 1);
    CHECK(std::all_of(small + used, small + sizeof(small), [](char c) { return c == 'x'; }));
  }
}

// ---------------------------------------------------------------------------------------------
// The first log that a real controller gave
// ---------------------------------------------------------------------------------------------

// The "log" of the note that the client at the Silas site sent on 2026-12-28 at 21:51:44 UTC, 15:51 at
// the site, as it came (client v2.7.1, a SunSaver MPPT that had run for 4886 hours): 31 records, and
// none at place 17, the one after the newest. That battery was flat until a new one came on December
// 17, and LOAD was off for a low battery from the evening of the 25th to the morning of the 27th.
static const uint32_t kSilasTime = 1798494704ul;
static const uint32_t kSilasHours = 4886;
static const uint32_t kSilasPlaces = 0xFFFDFFFFul;
static const char *const kSilasRecords[] = {
    "EX0AAAgACuEMQAAAAAAAAAAAFQoAAQAAAAD///////8", "EZUAAAgACc8K4QAAAAAAAAAAGPcAAAAAAAD///////8",
    "Ea4AAAgACQYKpAACAAAAAAAAG5MAAAAAAAD///////8", "EcWAAAgACIcLlgAIAAAAAAAAGy8AAAAAAAD///////8",
    "Ed0AAAgACMUKTAACAAAAAAAAGyoAAAAAAAD///////8", "EfWAAAgACBkI7gABAAAAAAAAGSwAAAAAAAD///////8",
    "Eg2AAAgAB5gIYAADAAAAAAAAGRkAAAAAAAD///////8", "EigAAAQAECUSkgAGAAAAAAAAGmsAAAAAAAD///////8",
    "EkAAAAAAEAERbAAHAAAAAAAAGwwAAAAAAAD///////8", "ElgAAAAAD9wQZQABAAAAAAAAGicAAAAAAAD///////8",
    "EnAAAAAAD6oP4AAAAAAAAAAAEy4AAAAAAAD///////8", "EogAAAAAD3gPsgAAAAAAAAAAEg8ACQAAAAD///////8",
    "EqAAAAAADy0PgAAAAAAAAAAAGTAABQAAAAD///////8", "ErgAAAAADvQPhAACAAAAAAAAGxMAAQAAAAD///////8",
    "EtAAAAAADrcPBwAAAAAAAAAAGr8ABQAAAAD///////8", "EugAAAgADrcOyQAAAAAAAAAAF/MAAAAAAAD///////8",
    "EwAAAAgADq0QiwCvAAAAAAAAGuIAAAAAAAD///////8", "EC4AAAgADqwOvAAAAAAAAAAAFMwABwAAAAD///////8",
    "EEYAAAgADpkOsAAAAAAAAAAAFN4AAQAAAAD///////8", "EF4AAAgADo0OowAAAAAAAAAAFg4AAQAAAAD///////8",
    "EHYAAAgADn4OlwAAAAAAAAAAFi0ACAAAAAD///////8", "EI4AAAgADnAOhgAAAAAAAAAAFx8ABAAAAAD///////8",
    "EKYAAAgADmQOeQAAAAAAAAAAGCoABAAAAAD///////8", "EL4AAAgADlcObwAAAAAAAAAAGcgABgAAAAD///////8",
    "ENUAAAgADkkOWwAAAAAAAAAAGIwABQAAAAD///////8", "EO4AAAgADjIOTAAAAAAAAAAAF3UAAwAAAAD///////8",
    "EQYAAAgADhoOQQAAAAAAAAAAGr8ABgAAAAD///////8", "ER4AAAgADf8OKQAAAAAAAAAAGg8AAQAAAAD///////8",
    "ETUAAAgADc8OAQAAAAAAAAAAFLAABgAAAAD///////8", "EU0AAAgADWYN1wAAAAAAAAAAEIIAAAAAAAD///////8",
    "EWUAAAgADD8NZwABAAAAAAAAGYMABQAAAAD///////8"};
static const size_t kSilasCount = sizeof(kSilasRecords) / sizeof(kSilasRecords[0]);

static std::string silasNote() {
  std::string json = "{\"h\":4886,\"ago\":0,\"all\":1,\"n\":4294836223,\"b\":[";
  for (size_t i = 0; i < kSilasCount; ++i) {
    json += std::string(i > 0 ? ",\"" : "\"") + kSilasRecords[i] + "\"";
  }
  return json + "]}";
}
// The record at a place of that log.
static Record silasRecord(int place) {
  Record r;
  memset(&r, 0, sizeof(r));
  size_t n = 0;
  for (int i = 0; i < place; ++i) {
    n += (kSilasPlaces >> i) & 1u;
  }
  CHECK(((kSilasPlaces >> place) & 1u) != 0 && recordOf(kSilasRecords[n], &r));
  return r;
}

static void testRealLog() {
  CHECK_NUM(kSilasCount, 31);
  CHECK_NUM(countOf(kSilasPlaces), 31);

  // The hours: a day apart from place 18, the oldest, round to place 16, the newest, which the
  // hourmeter is 22 hours ahead of. Read as this code first did, they were 256 times as many.
  uint32_t before = 0;
  for (int n = 0; n < 31; ++n) {
    const int place = (18 + n) % 32;
    const uint32_t hours = hoursOf(silasRecord(place));
    CHECK(isRecord(hours));
    CHECK(n == 0 ? hours == 4142 : hours >= before + 23 && hours <= before + 27);
    CHECK(textOf(silasRecord(place)) == kSilasRecords[place < 17 ? place : place - 1]);
    before = hours;
  }
  CHECK_NUM(before, 4864);
  CHECK_NUM(kSilasHours - before, 22);
  CHECK_NUM(((uint32_t)silasRecord(16).w[0] << 8) | (uint32_t)(silasRecord(16).w[1] >> 8), 4864ul * 256);

  // The alarms: bit 18 on the first day of the new battery, none on the seven days after it, on which
  // the battery held LOAD up, bit 19 on those with LOAD off for a low one, and bit 7 beside it on three
  // of them, whose fault is the only one that the log names.
  for (int place = 0; place < 32; ++place) {
    if (place == 17) {
      continue;
    }
    const uint32_t alarms = alarmsOf(silasRecord(place));
    const bool offset = place == 3 || place == 5 || place == 6;
    CHECK_NUM(alarms, place == 7 ? 0x040000ul
                                 : place >= 8 && place <= 14 ? 0ul : offset ? 0x080080ul : 0x080000ul);
    CHECK((alarms & SS_ALARM_CURRENT_OFFSET) != 0 ? offset : !offset);
    // Bits 18 and 19 name nothing and take nothing away; the two words of faults are empty.
    char names[charger::CONDITION_NAMES_MAX];
    charger::nameConditions(dayOf(silasRecord(place)).conditions, names, sizeof(names));
    CHECK_TEXT(names, offset ? "current reading off" : "");
  }

  // The server's copy: every day has its date, by the hourmeter.
  Copy copy;
  CHECK(take(&copy, silasNote(), kSilasTime));
  CHECK(copy.whole() && !copy.empty());
  CHECK_NUM(copy.no(), NO_LOG_NONE);
  const std::vector<Held> held = heldBy(copy);
  CHECK_NUM(held.size(), 31);
  for (size_t i = 0; i < held.size(); ++i) {
    CHECK_NUM(held[i].place, (16 + 32 - (int)i) % 32);
    CHECK_NUM(held[i].end, kSilasTime - (kSilasHours - held[i].hours) * 3600);
  }
  CHECK_NUM(held.front().hours, 4864);
  CHECK_NUM(held.front().end, 1798415504ul);  // December 27, 23:51 UTC: 17:51 at the site, at dusk
  CHECK_NUM(held.back().hours, 4142);
  CHECK_NUM(held.back().end, 1795816304ul);   // November 27, 21:51 UTC
  CHECK_TEXT(dateOf(held.front().end, -360), "Dec 27");
  CHECK_TEXT(dateOf(held.back().end, -360), "Nov 27");

  // Its page: the day on which the panel charged again, and the last one of the flat battery.
  JsonDocument doc;
  copy.writePage(doc.to<JsonObject>());
  CHECK_NUM(doc["read"] | 0u, kSilasTime);
  CHECK_NUM(doc["hours"] | 0u, kSilasHours);
  CHECK(doc["whole"] == true && doc["no"].isNull());
  CHECK_TEXT(jsonOf(doc["days"][0]),
             "{\"h\":4864,\"end\":1798415504,\"bMin\":11.47,\"bMax\":12.92,\"in\":17.5,\"out\":0,\"pMax\":21,"
             "\"ab\":0,\"eq\":0,\"fl\":0,\"place\":16,"
             "\"raw\":\"1300 0000 0800 0EAD 108B 00AF 0000 0000 0000 1AE2 0000 0000 0000 FFFF FFFF FFFF\"}");
  CHECK_TEXT(jsonOf(doc["days"][10]),
             "{\"h\":4621,\"end\":1797540704,\"bMin\":5.93,\"bMax\":6.54,\"in\":0.3,\"out\":0,\"pMax\":19.6,"
             "\"ab\":0,\"eq\":0,\"fl\":0,\"faults\":\"current reading off\",\"place\":6,"
             "\"raw\":\"120D 8000 0800 0798 0860 0003 0000 0000 0000 1919 0000 0000 0000 FFFF FFFF FFFF\"}");

  // What the days come to: all of them, and the three of which no daily report told, as the client
  // was off with LOAD. Its reports are at 08:00 UTC, 2:00 at the site.
  const Total all = copy.total(0, kSilasTime);
  CHECK_NUM(all.days, 31);
  CHECK(near(all.batteryMin, 0x0798 * SS_SCALE_VOLTAGE_12V / SS_SCALE_DIVISOR));  // 5.93 V, December 17
  CHECK(near(all.batteryMax, 0x1292 * SS_SCALE_VOLTAGE_12V / SS_SCALE_DIVISOR));  // 14.51 V, December 18
  CHECK(near(all.ampHoursIn, 20.8f) && all.ampHoursOut == 0.0f);
  const uint32_t report = 1798444800ul;  // December 28, 08:00 UTC
  CHECK_TEXT(gapText(copy, report - 3 * 86400, report, central),
             "no daily report told of the solar charger between Dec 25 and Dec 28. By the charger's own log (3 days) the "
             "battery was between 11.47 and 12.92 V in that time, 17.5 Ah went into it");

  // The client's reader on a controller with these records, whatever stands at the empty place: 563
  // requests in 36 polls, and the note that came.
  for (const uint16_t empty : {0x0000, 0xFFFF}) {
    Charger c;
    for (int place = 0; place < 32; ++place) {
      if (place != 17) {
        c.log[place] = silasRecord(place);
      } else {
        for (uint8_t w = 0; w < WORDS; ++w) {
          c.log[place].w[w] = empty;
        }
      }
    }
    c.hours = kSilasHours;
    Reader reader;
    uint32_t now = 60;
    CHECK_NUM(pass(&reader, &c, &now), 36);
    CHECK_NUM(c.asked.size(), 31 * 18 + 2 + 3);
    CHECK(reader.whole() && reader.wholeOwed());
    CHECK_NUM(reader.held(), kSilasPlaces);
    CHECK_NUM(reader.unsent(), kSilasPlaces);
    JsonDocument sent;
    reader.write(sent.to<JsonObject>(), reader.unsent(), now - 120);  // at the poll that ended the pass
    CHECK_TEXT(jsonOf(sent), silasNote());
  }
}

// ---------------------------------------------------------------------------------------------
// A controller that lets the oldest record go before its place is written again
// ---------------------------------------------------------------------------------------------

// The record that the controller at the Silas site wrote at dusk of December 28, into place 17, the one
// that was empty, as the client's note of the night after had it (08:00 UTC on the 29th).
static const char kSilasDec28[] = "ExgAAAAAD4gSJwCdAAAAAAAAGoAAAAAAAAD///////8";

// A note of some of the records that a reader holds, made `after` seconds after its last pass ended.
static std::string noteOf(const Reader &reader, uint32_t places, uint32_t now, uint32_t after = 0) {
  JsonDocument doc;
  reader.write(doc.to<JsonObject>(), places, now - 120 + after);  // pass() goes on two polls past the end
  return jsonOf(doc);
}
// The records of a server's copy, by their places.
static std::map<int, std::string> wordsBy(const Copy &copy) {
  std::map<int, std::string> records;
  for (const Held &h : heldBy(copy)) {
    records[h.place] = h.words;
  }
  return records;
}
static std::string wordsAt(const std::map<int, std::string> &records, int place) {
  return records.count(place) != 0 ? records.at(place) : "none";
}

// A controller with a full log whose newest record is at `newest`, and a client that has read and sent it.
struct Site {
  Charger c;
  Reader reader;
  uint32_t now = 0;

  explicit Site(uint8_t newest, uint8_t empties = 0, uint16_t emptyWord = 0) {
    fillLog(&c, 20340, (uint8_t)((newest + 1) % RECORDS));
    c.empties = empties;
    c.emptyWord = emptyWord;
    pass(&reader, &c, &now);
    reader.sent(ALL, T0);
    CHECK(!reader.wholeOwed() && reader.unsent() == 0 && reader.held() == ALL);
  }
  // The controller's next day: a record into the place after the newest.
  void day() {
    c.hours += 24;
    c.write(someDay(c.hours - 5));
  }
  void empty(uint8_t place) { memset(&c.log[place], 0, sizeof(Record)); }
  // Another controller in this one's place, with the log that it has. Nobody tells the client.
  void replaceBy(const Charger &other) {
    memcpy(c.log, other.log, sizeof(c.log));
    c.hours = other.hours;
    c.next = other.next;
    c.empties = other.empties;
    c.emptyWord = other.emptyWord;
    c.emptied = -1;
    c.gaveWay.clear();
  }
  // The client's next pass, three hours after the last.
  unsigned next() {
    now += 10800;
    c.asked.clear();
    return pass(&reader, &c, &now);
  }
  // Which request of the next pass is the first for a place, as things are.
  size_t requestFor(uint8_t place) const {
    Charger charger = c;
    Reader copy = reader;
    uint32_t at = now + 10800;
    charger.asked.clear();
    pass(&copy, &charger, &at);
    for (size_t i = 0; i < charger.asked.size(); ++i) {
      if (charger.asked[i].address == 0x8000 + place * 16) {
        return i;
      }
    }
    CHECK(false);
    return 0;
  }
  // The polls of the next pass up to the one with a request, the pass not yet over.
  void nextUpTo(size_t request) {
    now += 10800;
    c.asked.clear();
    while (c.asked.size() <= request) {
      CHECK(!reader.read(c, now));
      now += 60;
    }
  }
  // The rest of a pass.
  void toTheEnd() {
    for (int polls = 0; polls < 100 && !reader.read(c, now); ++polls) {
      now += 60;
    }
    now += 60;
  }
};

static void testOldestGivesWay() {
  // As it went at the Silas site in the two days after its first log (testRealLog()). At dusk of December
  // 28 the controller wrote the day's record into place 17, the empty one, and the client sent that
  // record with the daily report. At dusk of the 29th it wrote into place 18, over the oldest record,
  // and place 19 with the oldest but one read as empty from then on. The client took that for a log that
  // was cleared, and sent all of it again by itself, 31 records: "all":1,"n":4294443007. The figures of
  // the 29th's record are not at hand: its hours were 4912, the rest of it here is made up.
  for (const uint16_t empty : {0x0000, 0xFFFF}) {
    Charger c;
    for (int place = 0; place < 32; ++place) {
      if (place != 17) {
        c.log[place] = silasRecord(place);
      } else {
        for (uint8_t w = 0; w < WORDS; ++w) {
          c.log[place].w[w] = empty;
        }
      }
    }
    c.hours = kSilasHours;
    c.next = 17;
    c.empties = 2;
    c.emptyWord = empty;
    Reader reader;
    Copy server;
    uint32_t now = 60;
    pass(&reader, &c, &now);
    CHECK_TEXT(noteOf(reader, reader.held(), now), silasNote());
    reader.sent(reader.held(), kSilasTime);
    CHECK(take(&server, silasNote(), kSilasTime));
    CHECK(!reader.wholeOwed());

    Record dec28;
    CHECK(recordOf(kSilasDec28, &dec28));
    CHECK_NUM(hoursOf(dec28), 4888);
    c.hours = 4895;
    c.write(dec28);
    CHECK_NUM(c.emptied, -1);  // nothing gives way for a record at an odd place
    now += 10800;
    pass(&reader, &c, &now);
    CHECK_NUM(reader.held(), ALL);
    CHECK(!reader.wholeOwed());
    const uint32_t report29 = 1798531200ul;  // December 29, 08:00 UTC
    const std::string night29 = noteOf(reader, reader.unsent(), now, 2918);
    CHECK_TEXT(night29, "{\"h\":4895,\"ago\":2918,\"prev\":1798494704,\"n\":131072,\"b\":[\"" + std::string(kSilasDec28) + "\"]}");
    reader.sent(reader.unsent(), report29);
    CHECK(take(&server, night29, report29));
    CHECK(server.whole());
    CHECK_NUM(heldBy(server).size(), 32);

    c.hours = 4912;
    c.write(someDay(4912));
    CHECK_NUM(c.emptied, 19);
    now += 10800;
    pass(&reader, &c, &now);
    CHECK_NUM(reader.held(), 4294443007ul);  // the places of the note that came by itself
    CHECK(heldBy(reader) == heldByCharger(c));
    // Nothing goes out by itself now. The day's record alone is owed, to the next daily report.
    CHECK(!reader.wholeOwed());
    CHECK_NUM(reader.unsent(), 1ul << 18);
    const std::string night30 = noteOf(reader, reader.unsent(), now, 3600);
    CHECK_TEXT(night30, "{\"h\":4912,\"ago\":3600,\"prev\":1798531200,\"n\":262144,\"b\":[\"" + plainBase64(someDay(4912)) + "\"]}");
    reader.sent(reader.unsent(), report29 + 86400);
    // The server has the new day, and still that of November 28 from place 19, as the 32nd.
    CHECK(take(&server, night30, report29 + 86400));
    CHECK(server.whole());
    std::vector<Held> held = heldBy(server);
    CHECK_NUM(held.size(), 32);
    CHECK(held.front().place == 18 && held.front().hours == 4912);
    CHECK(held.back().place == 19 && held.back().hours == 4166);
    CHECK_TEXT(dateOf(held.back().end, -360), "Nov 28");
    // The passes of the day after find nothing more.
    for (int n = 0; n < 6; ++n) {
      now += 10800;
      pass(&reader, &c, &now);
      CHECK(!reader.wholeOwed() && reader.unsent() == 0 && reader.held() == 4294443007ul);
    }

    // The next dusk's record goes into place 19, and the server has what the controller has.
    c.hours = 4936;
    c.write(someDay(4936));
    CHECK_NUM(c.emptied, 19);  // as before: nothing new gave way
    now += 10800;
    pass(&reader, &c, &now);
    CHECK_NUM(reader.held(), ALL);
    CHECK(!reader.wholeOwed());
    CHECK_NUM(reader.unsent(), 1ul << 19);
    const std::string night31 = noteOf(reader, reader.unsent(), now);
    CHECK(night31.find("\"prev\":1798617600,\"n\":524288,") != std::string::npos);
    reader.sent(reader.unsent(), report29 + 2 * 86400);
    CHECK(take(&server, night31, report29 + 2 * 86400));
    CHECK(server.whole());
    CHECK(wordsBy(server).size() == 32 && heldBy(server).back().hours == 4190);
    for (const auto &record : wordsBy(server)) {
      CHECK_TEXT(record.second, wordsOf(c.log[record.first]));
    }
  }

  // Day after day, twice round the log: a controller that empties the place after every second one that
  // it writes, and one that does so after every one, which so keeps one place empty. Each day's record goes
  // with the daily report, and never all of the log. The server keeps the day that gave way until a record
  // comes for its place.
  for (const uint8_t empties : {2, 1}) {
    for (const uint16_t emptyWord : {0x0000, 0xFFFF}) {
      for (const uint8_t newest : {17, 16, 31, 30, 0}) {
        Site s(newest, empties, emptyWord);
        Copy server;
        CHECK(take(&server, noteOf(s.reader, ALL, s.now), T0));
        unsigned gaveWay = 0;
        for (uint32_t day = 1; day <= 70; ++day) {
          const uint8_t place = s.c.next;
          const bool empty = place % empties == 0;  // the place after it is emptied
          const int before = s.c.emptied;
          s.day();
          CHECK(isRecord(hoursOf(s.c.log[(place + 1) % RECORDS])) == !empty);
          gaveWay += s.c.emptied != before;
          s.next();
          CHECK_NUM(s.c.asked.size(), 32 * 2 + 3 * 16 + 3);
          CHECK(heldBy(s.reader) == heldByCharger(s.c));
          CHECK_NUM(countOf(s.reader.held()), empty ? 31 : 32);
          CHECK(!s.reader.wholeOwed());
          CHECK_NUM(s.reader.unsent(), 1ul << place);
          const std::string json = noteOf(s.reader, s.reader.unsent(), s.now);
          CHECK(json.find("\"all\"") == std::string::npos);
          CHECK(json.find("\"prev\":" + std::to_string(T0 + day - 1) + ",\"n\":" + std::to_string(1ul << place) + ",") != std::string::npos);
          s.reader.sent(s.reader.unsent(), T0 + day);
          CHECK(take(&server, json, T0 + day));
          CHECK(server.whole());
          const std::map<int, std::string> there = wordsBy(server);
          CHECK_NUM(there.size(), 32);
          for (int i = 0; i < RECORDS; ++i) {
            if (isRecord(hoursOf(s.c.log[i]))) {
              CHECK_TEXT(wordsAt(there, i), wordsOf(s.c.log[i]));
            } else {
              CHECK_NUM(i, s.c.emptied);
              // The day that gave way there: the oldest that was left when today's record was written.
              CHECK_TEXT(wordsAt(there, i), wordsOf(someDay(s.c.hours - 5 - 24 * 31)));
            }
          }
          // The other passes of the day find nothing.
          s.next();
          CHECK_NUM(s.c.asked.size(), 32 * 2 + 2 * 16 + 3);
          CHECK(!s.reader.wholeOwed() && s.reader.unsent() == 0);
          CHECK(heldBy(s.reader) == heldByCharger(s.c));
        }
        CHECK_NUM(gaveWay, empties == 1 ? 70 : 35);
      }
    }
  }

  // The oldest record goes while the day's record is not there yet, and one that was not sent yet goes:
  // nothing is owed for it, nor the record itself.
  {
    Site s(17);
    s.c.log[18].w[1] ^= 0x0100;
    s.next();
    CHECK_NUM(s.reader.unsent(), 1ul << 18);
    s.empty(18);
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 0);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 18));
    CHECK(s.reader.at(18) == nullptr);
  }

  // What is not that: all that is left goes out again, as all that there is.
  const auto owed = [](Site &s, uint32_t left) {
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), left);
    CHECK_NUM(s.reader.unsent(), left);
    JsonDocument doc;
    s.reader.write(doc.to<JsonObject>(), s.reader.unsent(), s.now);
    CHECK_NUM(doc["all"] | 0, 1);
    CHECK_NUM(doc["n"] | 0u, left);
    // Once.
    s.reader.sent(s.reader.unsent(), T0 + 1);
    s.next();
    CHECK(!s.reader.wholeOwed() && s.reader.unsent() == 0 && s.reader.held() == left);
  };
  {
    // The oldest two at once, with and without the day's record before them.
    for (const bool written : {false, true}) {
      Site s(17);
      if (written) {
        s.day();
      }
      s.empty(written ? 19 : 18);
      s.empty(written ? 20 : 19);
      s.next();
      owed(s, ALL & ~(3ul << (written ? 19 : 18)));
    }
    // One that is not the oldest: the newest, the one before it, the oldest but one, one of the middle.
    for (const uint8_t place : {17, 16, 19, 3}) {
      Site s(17);
      s.empty(place);
      s.next();
      owed(s, ALL & ~(1ul << place));
    }
    // The oldest, with the newest at the place before it, and a second one elsewhere.
    Site two(17, 2);
    two.day();
    two.empty(7);
    two.next();
    owed(two, ALL & ~(1ul << 19) & ~(1ul << 7));
  }
  {
    // A log that is not full: nothing stands at the place before its oldest record. And one of a single
    // record, and one of two.
    for (const uint8_t count : {10, 1, 2}) {
      for (uint8_t gone = 0; gone < count && gone < 2; ++gone) {
        Site s(17);
        memset(s.c.log, 0, sizeof(s.c.log));
        fillLog(&s.c, 20340, 0, count);
        s.next();
        s.reader.sent(ALL, T0);
        const uint32_t all = (1ul << count) - 1;
        CHECK(!s.reader.wholeOwed() && s.reader.held() == all);
        s.empty(gone);
        s.next();
        owed(s, all & ~(1ul << gone));
      }
    }
    // Nor does a record count that the reader once had from the place before: here the log of another
    // controller, which has run for fewer hours, follows a full one.
    Site other(17);
    memset(other.c.log, 0, sizeof(other.c.log));
    fillLog(&other.c, 5000, 0, 10);
    other.next();
    other.reader.sent(ALL, T0);
    CHECK(!other.reader.wholeOwed() && other.reader.held() == 1023);
    other.empty(0);
    other.next();
    owed(other, 1022);
    // The oldest, but the record before it is not the newest: there is a newer one elsewhere, at any place.
    for (uint8_t place = 0; place < RECORDS; ++place) {
      if (place != 17 && place != 18) {
        Site newer(17);
        newer.c.log[place] = someDay(20400);
        newer.next();
        newer.reader.sent(ALL, T0);
        newer.empty(18);
        newer.next();
        owed(newer, ALL & ~(1ul << 18));
      }
    }
    // After the newest, but it was not the oldest: there is an older one elsewhere, at any place, or it
    // was itself a later one.
    for (uint8_t place = 0; place < RECORDS; ++place) {
      if (place != 17) {
        Site older(17);
        older.c.log[place] = someDay(place == 18 ? 20000 : 19000);
        older.next();
        older.reader.sent(ALL, T0);
        older.empty(18);
        older.next();
        owed(older, ALL & ~(1ul << 18));
      }
    }
    // Two of the same hours: neither is older than the other.
    Site equal(17);
    equal.c.log[19] = someDay(hoursOf(equal.c.log[18]), 9);
    equal.next();
    equal.reader.sent(ALL, T0);
    equal.empty(18);
    equal.next();
    owed(equal, ALL & ~(1ul << 18));
  }
  {
    // A pass that does not come to every place says nothing in the controller's favour: one that the
    // controller ends before the log's last place, ...
    for (const bool gaveWay : {true, false}) {
      Site s(17, 2);
      s.day();
      if (!gaveWay) {
        s.c.log[19] = someDay(20340 - 24 * 30);  // as it was
      }
      s.c.refusedByFirst.insert(0x8000 + 25 * 16);
      s.c.refusedByOther.insert(0x8000 + 25 * 16);
      s.next();
      CHECK_NUM(s.c.asked.size(), 25 * 2 + 3 * 16 + 2 + 3);
      CHECK(s.reader.whole());
      if (gaveWay) {
        CHECK(s.reader.wholeOwed());
        CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 19));
      } else {
        CHECK(!s.reader.wholeOwed());
        CHECK_NUM(s.reader.unsent(), 1ul << 18);
      }
      // The pass after it, which comes to every place again, has its say.
      s.reader.sent(s.reader.unsent(), T0 + 1);
      s.c.refusedByFirst.clear();
      s.c.refusedByOther.clear();
      s.c.log[19] = someDay(20340 - 24 * 30);
      s.next();
      CHECK(!s.reader.wholeOwed() && s.reader.held() == ALL);
      s.reader.sent(s.reader.unsent(), T0 + 2);
      s.day();  // into place 19: nothing gives way
      s.day();  // into place 20, and place 21 is emptied
      s.next();
      CHECK(!s.reader.wholeOwed());
      CHECK_NUM(s.reader.unsent(), 3ul << 19);
      CHECK_NUM(s.reader.held(), ALL & ~(1ul << 21));
    }
    // ... and one that is given up because the controller is silent. The next one finds nothing more.
    Site silent(17, 2);
    silent.day();
    silent.c.silent.insert(0x8000 + 25 * 16);
    CHECK_NUM(silent.next(), 6 + Reader::SILENT_POLLS);  // 98 requests, then eight polls at that register
    CHECK(silent.reader.wholeOwed());
    CHECK_NUM(silent.reader.unsent(), ALL & ~(1ul << 19));
    silent.c.silent.clear();
    silent.reader.sent(silent.reader.unsent(), T0 + 1);
    silent.next();
    CHECK(!silent.reader.wholeOwed() && silent.reader.unsent() == 0);
    CHECK(heldBy(silent.reader) == heldByCharger(silent.c));
    // Not so a controller that gives the log by one function code and the hourmeter by the other: it
    // refuses two requests in every pass, and each pass comes to every place all the same.
    Site codes(17, 2);
    for (uint16_t i = 0; i < 512; ++i) {
      codes.c.refusedByFirst.insert((uint16_t)(0x8000 + i));
    }
    codes.c.refusedByOther.insert(0x0021);
    codes.c.refusedByOther.insert(0x0022);
    codes.day();
    codes.next();
    CHECK_NUM(codes.c.asked.size(), 32 * 2 + 3 * 16 + 3 + 2);
    CHECK(!codes.reader.wholeOwed());
    CHECK_NUM(codes.reader.unsent(), 1ul << 18);
    CHECK_NUM(codes.reader.held(), ALL & ~(1ul << 19));
  }
  {
    // The controller writes while the pass is at these two places. Before the first of them: as above.
    Site before(17, 2);
    before.c.hours += 24;
    before.c.writtenBefore[before.requestFor(18)] = someDay(before.c.hours - 5);
    before.next();
    CHECK(!before.reader.wholeOwed());
    CHECK_NUM(before.reader.unsent(), 1ul << 18);
    CHECK(heldBy(before.reader) == heldByCharger(before.c));
    // Between them, or between the two words by which the first is known: the pass has the oldest record of
    // all still at the first place. That goes as a cleared log, once, and the next pass has the new record.
    for (const size_t later : {(size_t)1, (size_t)2}) {
      Site s(17, 2);
      const Record oldest = s.c.log[18];
      s.c.hours += 24;
      s.c.writtenBefore[s.requestFor(18) + later] = someDay(s.c.hours - 5);
      s.next();
      CHECK(s.reader.wholeOwed());
      CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 19));
      CHECK(s.reader.at(18) != nullptr && same(*s.reader.at(18), oldest));
      s.reader.sent(s.reader.unsent(), T0 + 1);
      s.c.writtenBefore.clear();
      s.next();
      CHECK(!s.reader.wholeOwed());
      CHECK_NUM(s.reader.unsent(), 1ul << 18);
      CHECK(heldBy(s.reader) == heldByCharger(s.c));
    }
  }
  {
    // Nothing is settled before the pass is over. A daily report's note in between has what is new and
    // settles nothing, ...
    Site s(17);
    s.c.log[2].w[1] ^= 0x0100;
    s.empty(18);
    s.empty(19);
    s.nextUpTo(s.requestFor(20));
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(3ul << 18));
    CHECK_NUM(s.reader.unsent(), 1ul << 2);
    JsonDocument doc;
    s.reader.write(doc.to<JsonObject>(), s.reader.unsent(), s.now);
    CHECK(doc["all"].isNull() && doc["n"] == 4u);
    s.reader.sent(s.reader.unsent(), T0 + 1);
    CHECK(!s.reader.wholeOwed());
    s.toTheEnd();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), ALL & ~(3ul << 18));
    // ... but a note with all of the log, as the server asks for, tells of them: no second one follows it.
    Site asked(17);
    asked.empty(18);
    asked.empty(19);
    asked.nextUpTo(asked.requestFor(20));
    CHECK(!asked.reader.wholeOwed());
    asked.reader.write(doc.to<JsonObject>(), asked.reader.held(), asked.now);
    CHECK(doc["all"] == 1 && doc["n"] == (ALL & ~(3ul << 18)));
    asked.reader.sent(asked.reader.held(), T0 + 1);
    asked.toTheEnd();
    CHECK(!asked.reader.wholeOwed());
    CHECK_NUM(asked.reader.unsent(), 0);
    // One that is found after that note is another matter.
    Site late(17);
    late.empty(3);
    late.empty(25);
    late.nextUpTo(late.requestFor(20));
    late.reader.sent(late.reader.held(), T0 + 1);
    late.toTheEnd();
    CHECK(late.reader.wholeOwed());
    CHECK_NUM(late.reader.unsent(), ALL & ~(1ul << 3) & ~(1ul << 25));
    // And another charger from here on (Reader::reset()) owes what a start does.
    Site other(17);
    other.empty(18);
    other.empty(19);
    other.nextUpTo(other.requestFor(20));
    other.reader.reset();
    CHECK(other.reader.wholeOwed() && other.reader.held() == 0 && !other.reader.whole());
    other.toTheEnd();
    other.next();
    CHECK(other.reader.wholeOwed() && other.reader.held() == (ALL & ~(3ul << 18)) && other.reader.whole());
  }
}

// ---------------------------------------------------------------------------------------------
// Whether the log is still the one that the client knew
// ---------------------------------------------------------------------------------------------

// The records of a controller's log, by their places, as wordsBy() has those of a server's copy.
static std::map<int, std::string> wordsBy(const Charger &c) {
  std::map<int, std::string> records;
  for (int i = 0; i < RECORDS; ++i) {
    if (isRecord(hoursOf(c.log[i]))) {
      records[i] = wordsOf(c.log[i]);
    }
  }
  return records;
}
// Another controller, which has run for `newest` hours: `count` records, the oldest at place `first`.
static Charger otherController(uint32_t newest, uint8_t first, uint8_t count) {
  Charger other;
  fillLog(&other, newest, first, count);
  return other;
}

// What was taken anew has to be what a controller writes from one pass to the next: its newest days,
// one after the other, and at least one record as it was (Reader::anewUpTo()). Only then is a record
// that is gone taken for an oldest one that gave way. And the server keeps one that did only until a pass
// has something anew at another place.
static void testAnotherController() {
  uint32_t when = T0;
  // A note of these records goes out, and the server takes it.
  const auto tell = [&when](Site &s, Copy &server, uint32_t places) {
    const std::string json = noteOf(s.reader, places, s.now);
    s.reader.sent(places, ++when);
    CHECK(take(&server, json, when));
    return json;
  };
  const auto isAll = [](const std::string &json) { return json.find("\"all\":1") != std::string::npos; };
  // What goes out with a daily report (the sketch's sendChargerLogNews()): all of the log where that is
  // owed, else the records that are new. This one has something to send each time.
  const auto report = [&tell](Site &s, Copy &server) {
    CHECK(s.reader.wholeOwed() || s.reader.unsent() != 0);
    return tell(s, server, s.reader.wholeOwed() ? s.reader.held() : s.reader.unsent());
  };
  // All that is left is owed, as all that there is. Once.
  const auto owed = [&when](Site &s, uint32_t left) {
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), left);
    CHECK_NUM(s.reader.unsent(), left);
    s.reader.sent(s.reader.unsent(), ++when);
    s.next();
    CHECK(!s.reader.wholeOwed() && s.reader.unsent() == 0 && s.reader.held() == left);
  };

  // Somebody puts another controller in this one's place while the client runs on, and nobody tells the
  // client (Reader::reset() is for one that is told). The other one has run for more hours, and has 31
  // records: none at place 9, its newest at place 8. The next pass takes a record anew at every other
  // place and finds place 9 empty; and by its hours the record that the client held from there is an
  // oldest one, with the newest at the place before it. But no record is as it was: all of the log is
  // owed. Without that, a note that goes out while the pass is under way leaves the server with that
  // record among the other controller's, as what is left to send after it is not all that there is.
  for (const int inside : {0, 1, 2}) {  // no note inside the pass; a daily report's; one that the server asked for
    Site s(17);
    Copy server;
    tell(s, server, ALL);
    s.replaceBy(otherController(90000, 10, 31));
    if (inside == 0) {
      s.next();
    } else {
      s.nextUpTo(s.requestFor(2));
      CHECK(!s.reader.wholeOwed());
      CHECK_NUM(s.reader.unsent(), 3);
      CHECK(isAll(tell(s, server, inside == 1 ? s.reader.unsent() : s.reader.held())) == (inside == 2));
      s.toTheEnd();
    }
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 9));
    CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 9));
    CHECK(isAll(report(s, server)));
    CHECK(server.whole());
    CHECK(wordsBy(server) == wordsBy(s.c));
    CHECK_NUM(wordsBy(server).size(), 31);
    // Once: the passes after it find the log as they know it.
    s.next();
    CHECK(!s.reader.wholeOwed() && s.reader.unsent() == 0);
  }

  // The same after a record had given way, which the server has still: the other controller has none at
  // that place, nor at the one before it, where the first one's newest day stood.
  for (const bool inside : {false, true}) {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    s.day();  // into place 18, and place 19 is emptied
    s.next();
    CHECK(!s.reader.wholeOwed() && s.reader.held() == (ALL & ~(1ul << 19)));
    CHECK(!isAll(tell(s, server, s.reader.unsent())));
    CHECK_NUM(wordsBy(server).size(), 32);  // with the day that gave way
    s.replaceBy(otherController(90000, 20, 30));
    if (inside) {
      s.nextUpTo(s.requestFor(2));
      CHECK(!isAll(tell(s, server, s.reader.unsent())));
      s.toTheEnd();
    } else {
      s.next();
    }
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(3ul << 18));
    CHECK(isAll(report(s, server)));
    CHECK(wordsBy(server) == wordsBy(s.c));
    CHECK_NUM(wordsBy(server).size(), 30);
  }

  // And where the one place that the other controller has empty is the very one whose record had given
  // way: the pass finds no record gone. The record that the server has from there is no day of this log.
  for (const bool inside : {false, true}) {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    s.day();
    s.next();
    tell(s, server, s.reader.unsent());
    s.replaceBy(otherController(90000, 20, 31));  // none at place 19, the newest at 18
    if (inside) {
      s.nextUpTo(s.requestFor(2));
      CHECK(!isAll(tell(s, server, s.reader.unsent())));
      s.toTheEnd();
    } else {
      s.next();
    }
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 19));
    CHECK(isAll(report(s, server)));
    CHECK(wordsBy(server) == wordsBy(s.c));
    CHECK_NUM(wordsBy(server).size(), 31);
  }
  // Not so where the other one has a record at that place too. The server gets one for every place that it
  // has a record of, with the daily reports as ever, and nothing is owed before them.
  {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    s.day();
    s.next();
    tell(s, server, s.reader.unsent());
    s.replaceBy(otherController(90000, 20, 32));
    s.nextUpTo(s.requestFor(2));
    CHECK(!isAll(tell(s, server, s.reader.unsent())));
    s.toTheEnd();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL);
    CHECK_NUM(s.reader.unsent(), ALL & ~3ul);
    CHECK(!isAll(report(s, server)));
    CHECK(server.whole());
    CHECK(wordsBy(server) == wordsBy(s.c));
  }

  // The other controller comes while a pass is under way: the pass has the first places as they were, and
  // reads the rest from the other one. Its records there do not end at the place before the empty one:
  // there are some after it. The pass after that one has the rest of them, and owes nothing more.
  {
    Site s(17);
    Copy server;
    tell(s, server, ALL);
    s.nextUpTo(s.requestFor(12));
    s.replaceBy(otherController(90000, 21, 31));  // none at place 20, the newest at 19
    s.toTheEnd();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 20));
    CHECK(s.reader.at(0) != nullptr && !same(*s.reader.at(0), s.c.log[0]));    // still the first one's
    CHECK(s.reader.at(31) != nullptr && same(*s.reader.at(31), s.c.log[31]));
    CHECK(isAll(report(s, server)));
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 0xFFFFul);
    CHECK(!isAll(report(s, server)));
    CHECK(wordsBy(server) == wordsBy(s.c));
  }
  // Where its empty place is the last of the log, and the first controller's oldest record stood there, that
  // pass cannot tell it from the first one's log some days on: the records that it took anew end at the
  // place before. The pass after it can: it takes records anew that are no newest days. The server has that
  // one record of the first controller's for those three hours.
  {
    Site s(30);  // the oldest at place 31
    Copy server;
    tell(s, server, ALL);
    s.nextUpTo(s.requestFor(12));
    s.replaceBy(otherController(90000, 0, 31));  // none at place 31, the newest at 30
    s.toTheEnd();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 31));
    CHECK_NUM(s.reader.unsent(), 0x7FFF0000ul);
    CHECK(!isAll(report(s, server)));
    CHECK_NUM(wordsBy(server).size(), 32);
    s.next();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 31));
    CHECK(isAll(report(s, server)));
    CHECK(wordsBy(server) == wordsBy(s.c));
    CHECK_NUM(wordsBy(server).size(), 31);
  }

  // A pass that is given up on the way has a part of the other controller's log, and the pass after it
  // has the rest: neither took all of it anew by itself. So what is anew counts from the last pass that
  // came to every place. A pass that the controller ends before the last place is no such pass either.
  for (const int how : {0, 1, 2}) {  // given up for silence; so, and a daily report before the next pass; ended early
    Site s(17);
    Copy server;
    tell(s, server, ALL);
    s.replaceBy(otherController(90000, 0, 31));  // none at place 31, the newest at 30
    if (how == 2) {
      s.c.refusedByFirst.insert(0x8000 + 12 * 16);
      s.c.refusedByOther.insert(0x8000 + 12 * 16);
    } else {
      s.c.silent.insert(0x8000 + 12 * 16);
    }
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 0xFFFul);
    s.c.silent.clear();
    s.c.refusedByFirst.clear();
    s.c.refusedByOther.clear();
    if (how == 1) {
      CHECK(!isAll(report(s, server)));
    }
    s.next();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 31));
    CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 31));
    CHECK(isAll(report(s, server)));
    CHECK(wordsBy(server) == wordsBy(s.c));
    CHECK_NUM(wordsBy(server).size(), 31);
    s.next();
    CHECK(!s.reader.wholeOwed() && s.reader.unsent() == 0);
  }
  // This controller's own day gives way after such a pass as after any other: the day's record was taken
  // by the pass that was given up, and the place after it is found empty by the next.
  {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    s.day();  // into place 18, and place 19 is emptied
    s.c.silent.insert(0x8000 + 19 * 16);
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 18);
    CHECK_NUM(s.reader.held(), ALL);
    s.c.silent.clear();
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 18);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 19));
    CHECK(!isAll(report(s, server)));
    CHECK_NUM(wordsBy(server).size(), 32);
  }

  // This controller's own log, with a record anew at a place where no day was written since: it is not as
  // the client knew it, and nothing in it is taken for an oldest record that gave way, ...
  {
    Site s(17, 2);
    s.c.log[5].w[1] ^= 0x0100;
    s.day();
    s.next();
    owed(s, ALL & ~(1ul << 19));
  }
  // ... nor where it is the place before the two newest records, with the oldest gone.
  {
    Site s(17);
    s.c.log[15].w[1] ^= 0x0100;
    s.empty(18);
    s.next();
    owed(s, ALL & ~(1ul << 18));
  }
  // The two newest records are another matter. Every pass reads them whole, as each can have had its last
  // figures after the pass before: also the older of them by itself. They are no days at another place.
  for (const int place : {16, 17}) {
    Site s(17);
    s.c.log[place].w[9] ^= 0x0001;
    s.empty(18);
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << place);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 18));
  }
  // The day before the new one can have had its last figures since: those two are the newest days.
  {
    Site s(17, 2);
    s.c.log[17].w[9] ^= 0x0001;
    s.day();
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 3ul << 17);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 19));
  }

  // So are the days of a time without a pass, also across the end of the log: here into places 31 and 0,
  // and place 1 gives way.
  {
    Site s(30, 2);
    s.day();
    s.day();
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 0x80000001ul);
    CHECK_NUM(s.reader.held(), ALL & ~2ul);
  }

  // The days of a time in which no pass came to its end are days all the same, one after the other up to
  // the newest: here four of them, the first three taken by passes that were given up at the next place.
  {
    Site s(16, 2);
    for (int day = 0; day < 3; ++day) {
      s.day();  // into places 17, 18 (and place 19 is emptied) and 19
      s.c.silent.insert((uint16_t)(0x8000 + (18 + day) * 16));
      s.next();
      s.c.silent.clear();
      CHECK(!s.reader.wholeOwed());
      CHECK_NUM(s.reader.held(), ALL);
    }
    CHECK_NUM(s.reader.unsent(), 7ul << 17);
    s.day();  // into place 20, and place 21 is emptied
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 15ul << 17);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 21));
  }

  // The server keeps a record that gave way as long as the log is the one of which it was a day. A record
  // anew at another place ends that: all goes out again, without the one that gave way.
  {
    Site s(17, 2);
    s.day();
    s.next();
    s.reader.sent(s.reader.unsent(), ++when);
    s.c.log[5].w[1] ^= 0x0100;
    s.next();
    owed(s, ALL & ~(1ul << 19));
  }
  // Not once a note with all of the log has gone out since, as the server asks for: it has no such record then.
  {
    Site s(17, 2);
    s.day();
    s.next();
    s.reader.sent(s.reader.held(), ++when);
    s.c.log[5].w[1] ^= 0x0100;
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 5);
  }
  // Nor once the place has a record again, which goes to the server in its turn.
  {
    Site s(17, 2);
    s.day();
    s.next();
    s.reader.sent(s.reader.unsent(), ++when);
    s.day();  // into place 19
    s.c.log[5].w[1] ^= 0x0100;
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), (1ul << 5) | (1ul << 19));
    CHECK_NUM(s.reader.held(), ALL);
  }
  // Nor do later figures in one of the two newest records end it.
  for (const int place : {17, 18}) {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    s.day();
    s.next();
    CHECK(!isAll(report(s, server)));
    s.c.log[place].w[9] ^= 0x0001;
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << place);
    CHECK(!isAll(report(s, server)));
    CHECK_NUM(wordsBy(server).size(), 32);
  }
  // What that costs: the days of a time without a pass that go across the end of the log, the first of
  // them into the kept place, and a pass that is given up between the two. That pass has a day anew at
  // another place and none yet at the kept one: all of the log goes out, once. The pass after it finds
  // the days as a controller writes them.
  {
    Site s(29, 2);
    s.day();  // into place 30, and place 31 is emptied
    s.next();
    s.reader.sent(s.reader.unsent(), ++when);
    s.day();  // into place 31
    s.day();  // into place 0, and place 1 is emptied
    s.c.silent.insert(0x8000 + 1 * 16);
    s.next();
    s.c.silent.clear();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 31));
    s.reader.sent(s.reader.held(), ++when);
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 31);
    CHECK_NUM(s.reader.held(), ALL & ~2ul);
  }
  // And the passes of a day on which nothing is written leave it alone, as do the days after.
  {
    Site s(17, 2);
    Copy server;
    tell(s, server, ALL);
    for (int day = 0; day < 5; ++day) {
      s.day();
      for (int n = 0; n < 8; ++n) {
        s.next();
        CHECK(!s.reader.wholeOwed());
      }
      CHECK(!isAll(report(s, server)));
    }
    CHECK_NUM(wordsBy(server).size(), 32);
  }

  // Any other controller, at any moment: one that has run for more hours or for fewer, with a full log or
  // a part of one, of any of the three kinds; before a pass or at one of its polls; and with a daily
  // report's note or one of all the log, as the server asks for, at some poll of that pass or at none.
  // One pass in four is given up at some place, as the controller answers nothing there.
  // Where it comes between two passes, the server has its log, and nothing else, once that pass and the
  // next daily report are over. Where it comes inside a pass, or the pass is given up, that takes the
  // pass after it. One case is
  // left: the other has run for more hours, and comes when the pass has just read the place after its
  // newest record, which it has empty. The pass after it then takes the other's newest days anew, one
  // after the other up to that place, and finds the place empty: as a controller leaves its log that
  // let the oldest record go. The server keeps the first controller's record of that place until the
  // other one writes its next day, which goes there.
  gSeed = 20261230;
  unsigned long between = 0, within = 0, gaveUp = 0, atOnce = 0, later = 0, alls = 0, hadKept = 0;
  for (int trial = 0; trial < 6000; ++trial) {
    Site s((uint8_t)randomBelow(RECORDS), (uint8_t)randomBelow(3), randomBelow(2) != 0 ? 0xFFFF : 0x0000);
    Copy server;
    tell(s, server, ALL);
    for (uint32_t days = randomBelow(4); days > 0; --days) {
      s.day();
      s.next();
      CHECK(!isAll(report(s, server)));
    }
    hadKept += wordsBy(server).size() > countOf(s.reader.held());
    Charger other;
    const uint8_t count = randomBelow(4) == 0 ? (uint8_t)(1 + randomBelow(RECORDS)) : RECORDS;
    fillLog(&other, randomBelow(2) != 0 ? 90000 : 9000, (uint8_t)randomBelow(RECORDS), count);
    other.empties = (uint8_t)randomBelow(3);
    other.emptyWord = randomBelow(2) != 0 ? 0xFFFF : 0x0000;
    for (uint32_t days = randomBelow(3); days > 0; --days) {  // so that it has the empty place of its kind
      other.hours += 24;
      other.write(someDay(other.hours - 5, 3));
    }
    const bool inside = randomBelow(3) == 0;
    const uint32_t comesAt = inside ? 1 + randomBelow(5) : 0;
    const uint32_t noteAt = 1 + randomBelow(60);  // past the end of most passes: no note inside those
    const bool asks = randomBelow(3) == 0;
    // One pass in four is given up on the way: the controller answers nothing at one place.
    const bool givenUp = randomBelow(4) == 0;
    const uint16_t silentAt = (uint16_t)(0x8000 + 16 * randomBelow(RECORDS));
    // What the sketch sends when a pass is over, and with a daily report.
    const auto atTheEnd = [&] {
      if (s.reader.wholeOwed() && s.reader.whole()) {
        alls += isAll(tell(s, server, s.reader.held()));
      }
    };
    const auto daily = [&] {
      if (s.reader.wholeOwed() || s.reader.unsent() != 0) {
        report(s, server);
      }
    };
    s.now += 10800;
    s.c.asked.clear();
    if (givenUp) {
      s.c.silent.insert(silentAt);
    }
    bool ended = false, came = false;
    for (uint32_t poll = 0; poll < 100 && !ended; ++poll) {
      if (poll == comesAt) {
        s.replaceBy(other);
        came = true;
      }
      if (poll == noteAt) {
        if (asks) {
          tell(s, server, s.reader.held());
        } else {
          daily();
        }
      }
      ended = s.reader.read(s.c, s.now);
      s.now += 60;
    }
    CHECK(ended);
    CHECK(came || givenUp);
    CHECK(s.reader.whole());
    s.c.silent.clear();
    if (!came) {
      s.replaceBy(other);  // the pass was given up before it came
    }
    atTheEnd();
    const auto right = [&] {
      const std::map<int, std::string> there = wordsBy(server), has = wordsBy(s.c);
      if (there == has) {
        return true;
      }
      // But for a day of its own that gave way since it came.
      for (const auto &r : has) {
        if (wordsAt(there, r.first) != r.second) {
          return false;
        }
      }
      for (const auto &r : there) {
        if (has.count(r.first) == 0 &&
            (r.first != s.c.emptied || s.c.gaveWay.count(r.first) == 0 || r.second != wordsOf(s.c.gaveWay.at(r.first)))) {
          return false;
        }
      }
      return true;
    };
    if (givenUp) {
      // The pass after the one that was given up has the rest, and then the server has the other
      // controller's log: wherever the first pass ended, and whenever the other one came.
      ++gaveUp;
      s.next();
      atTheEnd();
      daily();
      CHECK(server.whole());
      CHECK(wordsBy(server) == wordsBy(s.c));
    } else if (!inside) {
      ++between;
      daily();
      CHECK(server.whole());
      CHECK(wordsBy(server) == wordsBy(s.c));
    } else {
      ++within;
      s.next();
      atTheEnd();
      daily();
      std::map<int, std::string> there = wordsBy(server);
      if (there == wordsBy(s.c)) {
        ++atOnce;
      } else {
        CHECK(other.hours > 20345 + 24 * 3 && comesAt > 0);
        CHECK(there.count(s.c.next) != 0 && wordsBy(s.c).count(s.c.next) == 0);
        there.erase(s.c.next);
        CHECK(there == wordsBy(s.c));
      }
    }
    // The days after it are the other controller's, and the server has them as it has any controller's.
    for (int day = 0; day < 2; ++day) {
      s.day();
      s.next();
      atTheEnd();
      daily();
      CHECK(server.whole());
      if (day == 0 && inside && !givenUp) {
        later += right();
      } else {
        CHECK(right());
      }
    }
  }
  printf("another controller: %lu between passes, %lu inside one (%lu right after the pass after it, %lu a day later), %lu with a pass given up, %lu whole notes, %lu with a kept record\n",
         between, within, atOnce, later, gaveUp, alls, hadKept);
  CHECK(between > 2500 && within > 1200 && gaveUp > 1200 && hadKept > 1000);
  CHECK(atOnce < within && within - atOnce < within / 50);
  CHECK(later == within);

  // A note with all of the log, inside a pass, tells of the records that the pass has found gone so far.
  // A record that it finds gone after that is not the only one of the pass: here the oldest, which by
  // itself would have given way.
  {
    Site s(17);
    s.empty(3);
    s.empty(18);
    s.nextUpTo(s.requestFor(10));
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 3));
    s.reader.sent(s.reader.held(), ++when);
    CHECK(!s.reader.wholeOwed());
    s.toTheEnd();
    CHECK(s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), ALL & ~(1ul << 3) & ~(1ul << 18));
    // The next pass is free of that: the day's record into place 18, and place 19 gives way.
    s.reader.sent(s.reader.held(), ++when);
    s.c.empties = 2;
    s.day();
    s.next();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 18);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 3) & ~(1ul << 19));
  }
  // Such a note before which the pass found nothing gone changes nothing about the one place.
  {
    Site s(17, 2);
    s.day();
    s.nextUpTo(s.requestFor(10));
    s.reader.sent(s.reader.held(), ++when);
    s.toTheEnd();
    CHECK(!s.reader.wholeOwed());
    CHECK_NUM(s.reader.unsent(), 1ul << 18);
    CHECK_NUM(s.reader.held(), ALL & ~(1ul << 19));
  }
}

// Each such time is told once: in the first email that goes out with it.
static void testGapsTold() {
  GapsTold told;
  const auto email = [&told](const std::vector<std::pair<uint32_t, uint32_t>> &with, bool goesOut) {
    told.begin();
    for (const auto &gap : with) {
      CHECK(!told.has(gap.first, gap.second));
      told.add(gap.first, gap.second);
      CHECK(!told.has(gap.first, gap.second));  // not before it went out
    }
    if (goesOut) {
      told.sent();
    }
  };
  email({}, true);
  CHECK(!told.has(100, 300));
  email({{100, 300}}, false);
  email({}, true);  // what the last one had does not count with this one
  CHECK(!told.has(100, 300));
  email({{100, 300}}, true);
  CHECK(told.has(100, 300));
  // A part of it is not told again either, all else is news.
  CHECK(told.has(100, 200) && told.has(200, 300) && told.has(150, 250));
  CHECK(!told.has(99, 300) && !told.has(100, 301) && !told.has(50, 100) && !told.has(300, 400) && !told.has(99, 301));
  email({}, true);
  email({}, false);
  CHECK(told.has(100, 300));
  // The next one, beside it: first in an email that did not go out. Then the one after that, in the place of the first.
  email({{300, 500}}, false);
  CHECK(told.has(100, 300) && !told.has(300, 500));
  email({{300, 500}}, true);
  CHECK(told.has(100, 300) && told.has(300, 500) && !told.has(100, 500));
  email({{500, 700}}, true);
  CHECK(!told.has(100, 300) && told.has(300, 500) && told.has(500, 700));
  // Two in one email, and the later one before the earlier one.
  email({{700, 900}, {900, 1100}}, true);
  CHECK(told.has(700, 900) && told.has(900, 1100) && !told.has(500, 700));
  told = GapsTold();
  email({{300, 500}}, true);
  email({{100, 300}}, true);
  CHECK(told.has(100, 300) && told.has(300, 500));

  // Sites for months, as the server goes about it (addChargerLogsToDailyEmail()): one report after the other, or
  // days between two, some of them late; the days of the log with the report after them, or later; and emails some
  // hours apart, as where their hour was set anew, that do not always go out. The two marks say the same as a list
  // of all that was ever told.
  const uint32_t hour = 3600, fresh = 48 * hour, end = 200 * 24 * hour;
  unsigned long lines = 0, laterFirst = 0, parts = 0;
  for (uint32_t site = 0; site < 400; ++site) {
    gSeed = 9000 + site;
    std::map<uint32_t, uint32_t> reports, logged;  // when each came, by the report's time and by the day's end
    uint32_t day = 5 * hour;
    for (uint32_t at = 100 * hour; at < end;) {
      reports[at] = at + (randomBelow(5) == 0 ? randomBelow(90 * hour) : 60);
      const uint32_t log = reports[at] + (randomBelow(2) == 0 ? (30 + randomBelow(20)) * hour : 0);
      for (; day <= at; day += 24 * hour) {
        logged[day] = log;
      }
      const uint32_t apart = randomBelow(3);
      at += (apart == 0 ? 24 : apart == 1 ? 34 + randomBelow(12) : 40 + randomBelow(100)) * hour;
    }
    GapsTold marks;
    std::vector<std::pair<uint32_t, uint32_t>> all;
    for (uint32_t now = 120 * hour; now < end; now += (1 + randomBelow(site % 2 == 0 ? 6 : 24)) * hour) {
      std::vector<std::pair<uint32_t, uint32_t>> email;
      marks.begin();
      uint32_t from = 0;
      for (const auto &report : reports) {
        const uint32_t until = report.first;
        if (report.second > now) {
          continue;
        }
        if (from != 0 && now - until <= fresh) {
          bool known = false;
          for (const auto &gap : all) {
            known = known || (gap.first <= from && until <= gap.second);
            parts += gap.first <= from && until <= gap.second && (gap.first != from || gap.second != until) ? 1 : 0;
          }
          CHECK(marks.has(from, until) == known);
          bool days = false;
          for (auto of = logged.upper_bound(from); of != logged.end() && of->first <= until; ++of) {
            days = days || of->second <= now;
          }
          if (!known && days && until - from > REPORTS_APART_SEC) {
            marks.add(from, until);
            email.push_back({from, until});
            laterFirst += !all.empty() && all.back().first >= until ? 1 : 0;
          }
        }
        from = until;
      }
      if (randomBelow(4) != 0) {
        marks.sent();
        all.insert(all.end(), email.begin(), email.end());
        lines += email.size();
      }
    }
  }
  CHECK(lines > 10000 && laterFirst > 50 && parts > 1000);
  if (lines <= 10000 || laterFirst <= 50 || parts <= 1000) {
    printf("  lines %lu, the later one first %lu, parts %lu\n", lines, laterFirst, parts);
  }
}

// ---------------------------------------------------------------------------------------------
// From the controller to the page
// ---------------------------------------------------------------------------------------------

// Months of a site: the controller counts and writes its days, each at its end or all through it; the
// client reads and sends, is started again now and then, and loses contact with the controller; its
// notes come late, or twice, or are lost; and the server is started again.
static void testMonths() {
  unsigned long wholes = 0, restarts = 0, late = 0, lost = 0, compared = 0, closed = 0, gone = 0;
  unsigned long again = 0, meanwhile = 0, gaveWay = 0;
  unsigned long hours = 0, wholeHours = 0, missed = 0;
  for (uint32_t site = 0; site < 60; ++site) {
    gSeed = 1000 + site;
    Charger c;
    const bool openRecord = site % 3 == 1;  // the day's record is there from its first hour on, ...
    const bool headMoves = site % 3 == 2;   // ... and in some its hourmeter goes on with it
    // Half of the controllers empty the place after the one that they write: after every second one, or
    // after every one (testOldestGivesWay()).
    c.empties = site % 4 == 2 ? 2 : site % 4 == 3 ? 1 : 0;
    c.emptyWord = site % 8 < 4 ? 0x0000 : 0xFFFF;
    const uint32_t hoursAtStart = 100 + randomBelow(60000);
    c.hours = hoursAtStart;
    // When the hourmeter came to some hours.
    const auto timeOf = [hoursAtStart](uint32_t hours) { return T0 + (hours - hoursAtStart - 1) * 3600; };
    std::map<uint32_t, std::vector<Record>> written;  // every record that ever was, by its hours
    uint32_t hoursAtDusk = 0;
    uint8_t openAt = 0;
    uint32_t clearedAt = 0;
    // Why a pass ends with all of the log owed once more: somebody cleared the log, which a pass that was
    // under way then finds in two parts, with the next one; or the controller wrote while the pass was under
    // way, which so has a part of the log from before and a part from after; or neither, which must not be.
    unsigned long forClears = 0, forWrites = 0, forNothing = 0;
    unsigned clearParts = 0;
    bool passUnderWay = false, writtenInto = false;
    uint32_t passGone = 0;  // the places whose records the pass under way has found gone

    Reader reader;
    Copy server;
    bool ask = false;
    uint32_t clientStart = 0;
    struct Sent {
      std::string json;
      uint32_t when, number;
      uint32_t due;  // the hour in which it reaches the server
    };
    std::vector<Sent> underWay;
    uint32_t notes = 0;  // each has its number
    // What the server has to say of its copy: whether it has had all notes from a whole one on up to
    // `newest`, the newest of those that it took.
    uint32_t newest = 0;
    bool all = false;
    std::map<uint32_t, bool> first;  // whether a note is the client's first after a start

    bool sentSinceStart = false;
    const auto send = [&](uint32_t places, uint32_t hour) {
      const uint32_t second = hour * 3600 + 3599;
      JsonDocument doc;
      reader.write(doc.to<JsonObject>(), places, second - clientStart * 3600);
      reader.sent(places, T0 + second);
      if ((doc["all"] | 0) == 1) {
        // The server has nothing but these once it has this note: no day that gave way before, and none
        // that the pass under way found gone.
        c.gaveWay.clear();
        passGone = 0;
      }
      ++notes;
      first[notes] = !sentSinceStart;
      sentSinceStart = true;
      const uint32_t roll = randomBelow(100);
      if (roll < 8) {
        ++lost;
        return;
      }
      const uint32_t delay = roll < 25 ? 1 + randomBelow(60) : 0;
      late += delay > 0;
      underWay.push_back({jsonOf(doc), T0 + second, notes, hour + delay});
      if (roll >= 90) {
        underWay.push_back({jsonOf(doc), T0 + second, notes, hour + delay + randomBelow(30)});
      }
    };
    // Whether a record is one that the controller had. Where it writes a day's record all through the day,
    // the client can have read some of its words before such a write and some after it: each of them is
    // one that the day had.
    const auto wasThere = [&](const Record &r) {
      const std::vector<Record> &versions = written[hoursOf(r)];
      for (uint8_t w = 0; w < WORDS; ++w) {
        if (std::none_of(versions.begin(), versions.end(), [&](const Record &v) { return v.w[w] == r.w[w]; })) {
          return false;
        }
      }
      return versions.size() <= 1 || openRecord;
    };

    for (uint32_t hour = 0; hour < 24 * 80; ++hour) {
      ++c.hours;
      if (hour % 24 == 17) {
        hoursAtDusk = c.hours;
        openAt = c.next;
        if (!openRecord && !headMoves) {
          c.write(someDay(c.hours, site));
          written[c.hours].push_back(someDay(c.hours, site));
        } else {
          c.next = (uint8_t)((c.next + 1) % RECORDS);
          c.emptyAfter(openAt);
        }
      }
      if ((openRecord || headMoves) && hour >= 17) {
        const Record r = someDay(openRecord ? hoursAtDusk : c.hours, site + hour * 7);
        c.log[openAt] = r;
        written[hoursOf(r)].push_back(r);
      }
      // Somebody clears the log.
      if (randomBelow(24 * 40) == 0) {
        memset(c.log, site % 2 == 0 ? 0x00 : 0xFF, sizeof(c.log));
        clearedAt = hour;
        clearParts = passUnderWay ? 2 : 1;
      }
      const bool wroteNow = hour % 24 == 17 || ((openRecord || headMoves) && hour >= 17);
      writtenInto = writtenInto || (passUnderWay && wroteNow);

      // The client. A request is lost now and then.
      if (randomBelow(24 * 25) == 0) {
        reader.reset();
        clientStart = hour;
        sentSinceStart = false;
        passUnderWay = writtenInto = false;
        passGone = 0;
        ++restarts;
      }
      bool ended = false;
      for (uint32_t poll = 0; poll < 60; ++poll) {
        if (randomBelow(8) == 0) {
          c.fate[c.asked.size() + randomBelow(16)] = SolarManager::EXTRA_READ_MISSED;
        }
        const size_t asked = c.asked.size();
        const uint32_t heldBefore = reader.held();
        const bool over = reader.read(c, (hour - clientStart) * 3600 + poll * 60);
        passGone |= heldBefore & ~reader.held();
        if (over) {
          ended = true;
          passGone = 0;  // it has said what it owes for them
          const bool again = reader.wholeOwed() && sentSinceStart;
          forClears += again && clearParts > 0;
          forWrites += again && clearParts == 0 && writtenInto;
          forNothing += again && clearParts == 0 && !writtenInto;
          if (clearParts == 1) {
            c.gaveWay.clear();  // the passes have seen all of the clearing: what it leaves is for them to tell
          }
          clearParts -= clearParts > 0;
          passUnderWay = writtenInto = false;
        } else if (c.asked.size() > asked) {
          passUnderWay = true;
        }
      }
      c.fate.clear();
      c.asked.clear();
      // As the sketch does it: the whole log where the server asks, once after a start and once it was
      // cleared, and what is new with the daily report.
      const bool report = hour % 24 == 6;
      if (ask && reader.passed()) {
        ask = false;
        send(reader.held(), hour);
      } else if (reader.wholeOwed()) {
        if ((ended || report) && reader.whole()) {
          send(reader.held(), hour);
        }
      } else if (report && reader.unsent() != 0) {
        send(reader.unsent(), hour);
      }

      // The server.
      if (randomBelow(24 * 30) == 0) {
        server = Copy();
        newest = 0;
        all = false;
      }
      for (size_t i = 0; i < underWay.size();) {
        if (underWay[i].due > hour) {
          ++i;
          continue;
        }
        const Sent note = underWay[i];
        underWay.erase(underWay.begin() + (long)i);
        CHECK(take(&server, note.json, note.when));
        const bool whole = note.json.find("\"all\":1") != std::string::npos;
        if (note.number > newest) {
          missed += all && !whole && note.number != newest + 1;
          all = whole || (all && note.number == newest + 1 && !first[note.number]);
          newest = note.number;
        }
        wholes += whole;
        CHECK(server.whole() == all);
        ask = ask || !server.whole();
      }
      ++hours;
      wholeHours += server.whole();

      // Each record at the client and at the server is one that the controller had, and the server has
      // the date right to an hour, as the hourmeter counts whole ones, and to the few polls that the
      // three reads of it can take where a request is lost between them.
      if (hour % 6 != 5) {
        continue;
      }
      std::map<int, std::string> client, there;
      std::map<int, Record> atClient;
      for (const auto &r : heldBy(reader)) {
        CHECK(recordOf(r.second.c_str(), &atClient[r.first]));
        CHECK(wasThere(atClient[r.first]));
        client[r.first] = wordsOf(atClient[r.first]);
      }
      for (const Held &h : heldBy(server)) {
        Record r;
        for (uint8_t w = 0; w < WORDS; ++w) {
          r.w[w] = (uint16_t)strtoul(h.words.substr(w * 5u, 4).c_str(), nullptr, 16);
        }
        CHECK(wasThere(r));
        CHECK(h.end >= timeOf(h.hours) && h.end < timeOf(h.hours) + 3600 + 480);
        there[h.place] = h.words;
      }
      // Twelve hours after its end a day has its last figures at the client, and a day that was cleared none.
      if (hour % 24 == 5 && hour > 48 && hour - clientStart > 12 && hour - clearedAt > 12 && reader.whole()) {
        for (int i = 0; i < RECORDS; ++i) {
          if (i == openAt) {
            continue;
          }
          if (isRecord(hoursOf(c.log[i]))) {
            CHECK_TEXT(client[i], wordsOf(c.log[i]));
            ++closed;
          } else {
            CHECK(client.count(i) == 0);
          }
        }
      }
      // Where the server says that it has the whole log, and the newest note has come, it has what the client
      // has, but for what is still to be sent, and nothing else. That is, whatever was lost before. But for
      // the oldest day that the controller let go since the last note with all of the log, until the record
      // that is written to its place comes; and a pass that is under way has not said yet what it owes for
      // the records that it found gone.
      if (server.whole() && newest == notes) {
        for (const auto &r : there) {
          CHECK(client.count(r.first) != 0 || reader.wholeOwed() || ((passGone >> r.first) & 1u) != 0 ||
                (c.gaveWay.count(r.first) != 0 && r.second == wordsOf(c.gaveWay.at(r.first))));
        }
        gone += clearedAt != 0 && !reader.wholeOwed() && client.size() < 5;
        for (const auto &r : client) {
          if (((reader.unsent() >> r.first) & 1u) == 0) {
            CHECK_TEXT(there[r.first], r.second);
            ++compared;
          }
        }
      }
    }
    // All of the log is owed again where somebody cleared it, and not for a controller's own doing.
    CHECK_NUM(forNothing, 0);
    CHECK(c.empties != 0 || (forWrites == 0 && c.letGo == 0));
    again += forClears;
    meanwhile += forWrites;
    gaveWay += c.letGo;
  }
  CHECK(again > 100 && meanwhile < 10 && gaveWay > 300);
  CHECK(wholes > 100 && restarts > 100 && late > 100 && lost > 100 && closed > 10000 && compared > 100000 && gone > 100);
  CHECK(missed > 100 && wholeHours > hours / 100 * 85);
}

int main() {
  testText();
  testHoursAndPlaces();
  testFirstPass();
  testLaterPasses();
  testEmptyPlaces();
  testClearedLog();
  testWrittenMeanwhile();
  testMisses();
  testRefusals();
  testRequestsNotMade();
  testHourmeterTurns();
  testWrite();
  testDay();
  testPage();
  testTake();
  testLateNotes();
  testNamingTheNoteBefore();
  testMissingNotes();
  testDates();
  testNoLog();
  testNotesThatAreNone();
  testAnswers();
  testTotal();
  testDateText();
  testDescribeGap();
  testRealLog();
  testOldestGivesWay();
  testAnotherController();
  testGapsTold();
  testMonths();
  printf("charger_log: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
