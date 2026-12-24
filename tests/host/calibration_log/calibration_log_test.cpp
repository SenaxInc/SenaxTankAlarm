// Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_CalibrationLog.h.
//
//   make -C tests/host/calibration_log test ARDUINOJSON_DIR=/path/to/ArduinoJson/src
//
// The server keeps calibration readings in a log, one entry per line, and reads it back a line
// at a time. The tests cover the notes as the header makes them one line, the entries it
// formats (every field at its longest, and a sweep), the log written and read back the way the
// sketch writes and reads it (with the writer from before for comparison), a request's notes as
// handleCalibrationPost() takes them from its JSON, a request's time through the handler's own
// lines (built in from the sketch by the Makefile), and the sketch lines the header relies on.
// The sketch whose lines are read can be overridden: calibration_log_test [server.ino]; the
// handler's time lines are always those of the sketch the test was built with.

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include <unistd.h>

#include <ArduinoJson.h>

#include "TankAlarm_CalibrationLog.h"

#ifndef SERVER_SKETCH
#define SERVER_SKETCH "../../../TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino"
#endif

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

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

// The writer's format before this header, copied from saveCalibrationEntry() as it was. The
// header keeps it, so that logs written before are read as they were.
static const char kFormatBefore[] = "%s\t%d\t%.0f\t%.2f\t%.2f\t%.1f\t%s\n";

// A fixed-seed generator, so that every run sweeps the same values.
static uint32_t gRandom = 0x2545F491u;
static uint32_t nextRandom() {
  gRandom ^= gRandom << 13;
  gRandom ^= gRandom >> 17;
  gRandom ^= gRandom << 5;
  return gRandom;
}

static size_t countOf(const std::string &s, char c) {
  size_t n = 0;
  for (char x : s) {
    if (x == c) ++n;
  }
  return n;
}

static bool hasControlCharacter(const std::string &s) {
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F) return true;
  }
  return false;
}

// True when s is well-formed UTF-8 (shortest forms, no surrogates, at most U+10FFFF).
static bool validUtf8(const std::string &s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t len;
    uint32_t cp;
    if (c < 0x80) {
      ++i;
      continue;
    } else if (c >= 0xC2 && c <= 0xDF) {
      len = 2;
      cp = c & 0x1F;
    } else if (c >= 0xE0 && c <= 0xEF) {
      len = 3;
      cp = c & 0x0F;
    } else if (c >= 0xF0 && c <= 0xF4) {
      len = 4;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + len > s.size()) return false;
    for (size_t k = 1; k < len; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    if ((len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    i += len;
  }
  return true;
}

static void appendUtf8(std::string &s, uint32_t cp) {
  if (cp < 0x80) {
    s += static_cast<char>(cp);
  } else if (cp < 0x800) {
    s += static_cast<char>(0xC0 | (cp >> 6));
    s += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    s += static_cast<char>(0xE0 | (cp >> 12));
    s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    s += static_cast<char>(0xF0 | (cp >> 18));
    s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// ---------------------------------------------------------------------------------------------
// calibrationNotesOneLine()
// ---------------------------------------------------------------------------------------------

// The notes as the header makes them, in an out buffer of outSize bytes; checks the length it
// returns, the terminator, and that nothing past outSize was written.
static std::string oneLine(const char *notes, size_t outSize = CALIBRATION_NOTES_MAX + 1) {
  std::vector<char> out(outSize + 16, '#');
  const size_t n = calibrationNotesOneLine(notes, out.data(), outSize);
  CHECK(n < outSize);
  if (n >= outSize) return std::string();
  CHECK(out[n] == '\0');
  CHECK(strlen(out.data()) == n);
  bool untouched = true;
  for (size_t i = outSize; i < out.size(); ++i) {
    if (out[i] != '#') untouched = false;
  }
  CHECK(untouched);
  return std::string(out.data(), n);
}

static std::string oneLine(const std::string &notes, size_t outSize = CALIBRATION_NOTES_MAX + 1) {
  return oneLine(notes.c_str(), outSize);
}

static void testNotesOneLine() {
  CHECK(CALIBRATION_NOTES_MAX == 99);

  // Nothing, and notes that need nothing done.
  CHECK(oneLine(nullptr) == "");
  CHECK(oneLine("") == "");
  CHECK(oneLine("Measured with stick gauge at front of tank") ==
        "Measured with stick gauge at front of tank");
  std::string printable;
  for (int c = 0x20; c < 0x7F; ++c) printable += static_cast<char>(c);
  CHECK(oneLine(printable) == printable.substr(1));  // all of printable ASCII but its leading space
  CHECK(oneLine("21\xC2\xB0" "C, \xE2\x82\xAC" "5, \xF0\x9F\x98\x80") ==
        "21\xC2\xB0" "C, \xE2\x82\xAC" "5, \xF0\x9F\x98\x80");  // UTF-8 is kept as it is

  // Line breaks and tabs: Enter in the page's notes box, a pasted table, a direct request.
  CHECK(oneLine("stick gauge\nfront of tank") == "stick gauge front of tank");
  CHECK(oneLine("a\r\nb") == "a  b");
  CHECK(oneLine("a\rb") == "a b");
  CHECK(oneLine("a\tb") == "a b");
  CHECK(oneLine("a\n\n\tb") == "a   b");
  // Every other control character, and DEL.
  for (int c = 1; c < 0x20; ++c) {
    const char in[] = {'a', static_cast<char>(c), 'b', '\0'};
    CHECK(oneLine(in) == "a b");
  }
  CHECK(oneLine("a\x7F" "b") == "a b");
  // The report's case: notes that break the line and then spell out an entry of another sensor.
  CHECK(oneLine("ok\ndev:864475040000002\t2\t1765090000\t4.00\t999.00\t70.0\tforged") ==
        "ok dev:864475040000002 2 1765090000 4.00 999.00 70.0 forged");

  // Spaces and control characters at either end are dropped.
  CHECK(oneLine(" \t\r\n x y \n\t ") == "x y");
  CHECK(oneLine("\n\n\n") == "");
  CHECK(oneLine("   ") == "");
  CHECK(oneLine("\x01\x7F\x1F") == "");

  // At most CALIBRATION_NOTES_MAX bytes...
  const std::string a99(99, 'a');
  CHECK(oneLine(a99) == a99);
  CHECK(oneLine(std::string(100, 'a')) == a99);
  CHECK(oneLine(std::string(1000, 'a')) == a99);
  // ...whatever room out has beyond that...
  CHECK(oneLine(std::string(1000, 'a'), 512) == a99);
  // ...and at most outSize - 1.
  CHECK(oneLine(std::string(1000, 'a'), 10) == std::string(9, 'a'));
  CHECK(oneLine("abc", 2) == "a");
  CHECK(oneLine("abc", 1) == "");
  // Spaces and control characters at the start do not count: they are dropped first.
  CHECK(oneLine(std::string(50, ' ') + a99) == a99);
  CHECK(oneLine(std::string(50, '\n') + std::string(100, 'a')) == a99);
  // A cut that ends in spaces drops them.
  CHECK(oneLine(std::string(98, 'a') + " bcd") == std::string(98, 'a'));
  CHECK(oneLine(std::string(97, 'a') + "\n\nbcd") == std::string(97, 'a'));
  CHECK(oneLine(std::string(96, 'a') + " \r\n" + "bcd") == std::string(96, 'a'));

  // A cut never splits a UTF-8 character: characters of 2, 3 and 4 bytes, at each place
  // around the 99th byte.
  static const char *const kCharacters[] = {"\xC2\xB0", "\xE2\x82\xAC", "\xF0\x9F\x98\x80"};
  for (size_t ci = 0; ci < COUNT_OF(kCharacters); ++ci) {
    const std::string ch = kCharacters[ci];
    for (size_t k = 90; k <= 100; ++k) {
      const std::string in = std::string(k, 'a') + ch + "zzzz";
      const std::string got = oneLine(in);
      if (k + ch.size() <= 99) {
        CHECK(got == in.substr(0, 99));  // the character fits whole; the cut is in the z's
      } else {
        CHECK(got == std::string(k < 99 ? k : 99, 'a'));  // the character is left out whole
      }
      CHECK(validUtf8(got));
    }
  }
  // A character that ends at the 99th byte stays, whatever follows it.
  for (size_t ci = 0; ci < COUNT_OF(kCharacters); ++ci) {
    for (size_t cj = 0; cj < COUNT_OF(kCharacters); ++cj) {
      const std::string first = kCharacters[ci];
      const std::string head = std::string(99 - first.size(), 'a') + first;
      CHECK(oneLine(head + kCharacters[cj]) == head);
      CHECK(oneLine(head + kCharacters[cj] + "zz") == head);
      CHECK(oneLine(head + " " + kCharacters[cj]) == head);
    }
  }
  // Bytes that are not UTF-8 pass, and a cut before one is not taken for a cut in a character
  // when nothing that starts one was copied.
  CHECK(oneLine(a99 + "\x80\x80") == a99);
  CHECK(oneLine("\x80\xBF\xFF") == "\x80\xBF\xFF");

  // out of no size is not written; nullptr out is refused.
  char untouched[4] = {'#', '#', '#', '#'};
  CHECK(calibrationNotesOneLine("abc", untouched, 0) == 0);
  CHECK(untouched[0] == '#');
  CHECK(calibrationNotesOneLine("abc", nullptr, 10) == 0);

  // A sweep: notes of any bytes (well-formed UTF-8 or not) and any length.
  for (int iter = 0; iter < 20000; ++iter) {
    std::string in;
    const size_t len = nextRandom() % 400;
    if (iter % 2 == 0) {
      for (size_t i = 0; i < len; ++i) in += static_cast<char>(1 + nextRandom() % 255);
    } else {
      // Well-formed UTF-8 with control characters, spaces and characters of every length.
      while (in.size() < len) {
        const uint32_t pick = nextRandom() % 8;
        uint32_t cp;
        if (pick == 0) cp = 1 + nextRandom() % 0x1F;            // control characters
        else if (pick == 1) cp = ' ';
        else if (pick == 2) cp = 0x7F;
        else if (pick <= 4) cp = 0x21 + nextRandom() % 0x5E;     // printable ASCII
        else if (pick == 5) cp = 0x80 + nextRandom() % 0x780;    // 2 bytes
        else if (pick == 6) cp = 0x800 + nextRandom() % 0xD000;  // 3 bytes, below the surrogates
        else cp = 0x10000 + nextRandom() % 0x100000;             // 4 bytes
        appendUtf8(in, cp);
      }
    }
    const std::string got = oneLine(in);
    CHECK(got.size() <= CALIBRATION_NOTES_MAX);
    CHECK(!hasControlCharacter(got));
    CHECK(got.empty() || (got.front() != ' ' && got.back() != ' '));
    if (validUtf8(in)) CHECK(validUtf8(got));
    // got is the start of the notes, control characters as spaces, leading ones dropped...
    std::string cleaned;
    size_t start = 0;
    while (start < in.size() &&
           (static_cast<unsigned char>(in[start]) <= 0x20 || in[start] == 0x7F)) {
      ++start;
    }
    for (size_t i = start; i < in.size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(in[i]);
      cleaned += (c < 0x20 || c == 0x7F) ? ' ' : static_cast<char>(c);
    }
    CHECK(cleaned.compare(0, got.size(), got) == 0);
    // ...and all of it that fits: past got, up to the limit, only trailing spaces and the bytes
    // of a character that the limit cut (at most 4, and only when the notes went on).
    const size_t room = cleaned.size() < CALIBRATION_NOTES_MAX ? cleaned.size()
                                                               : CALIBRATION_NOTES_MAX;
    size_t dropped = 0;
    for (size_t i = got.size(); i < room; ++i) {
      if (cleaned[i] != ' ') ++dropped;
    }
    CHECK(dropped <= 4);
    if (cleaned.size() <= CALIBRATION_NOTES_MAX) CHECK(dropped == 0);
    if (validUtf8(in)) {
      size_t end = room;  // back to where a character starts (or the end of the notes)
      while (end < cleaned.size() && end > 0 &&
             (static_cast<unsigned char>(cleaned[end]) & 0xC0) == 0x80) {
        --end;
      }
      while (end > 0 && cleaned[end - 1] == ' ') --end;
      CHECK(got == cleaned.substr(0, end));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// calibrationLogFormatEntry()
// ---------------------------------------------------------------------------------------------

struct Entry {
  std::string uid;
  uint8_t sensor;
  double timestamp;
  float reading;
  float level;
  float temperature;
  std::string notes;
  bool hasNotes;  // false: notes is nullptr
};

static Entry makeEntry(const std::string &uid, uint8_t sensor, double ts, float reading,
                       float level, float temperature, const char *notes) {
  Entry e;
  e.uid = uid;
  e.sensor = sensor;
  e.timestamp = ts;
  e.reading = reading;
  e.level = level;
  e.temperature = temperature;
  e.notes = notes ? notes : "";
  e.hasNotes = notes != nullptr;
  return e;
}

static const char *notesOf(const Entry &e) { return e.hasNotes ? e.notes.c_str() : nullptr; }

// The entry as saveCalibrationEntry() formats it now, with the checks every entry must pass.
static std::string formatEntry(const Entry &e, size_t outSize = CALIBRATION_LOG_LINE_MAX) {
  std::vector<char> out(outSize + 16, '#');
  const size_t n = calibrationLogFormatEntry(out.data(), outSize, e.uid.c_str(), e.sensor,
                                             e.timestamp, e.reading, e.level, e.temperature,
                                             notesOf(e));
  CHECK(outSize == 0 || n < outSize);
  if (outSize == 0 || n >= outSize) return std::string();
  CHECK(strlen(out.data()) == n);
  bool untouched = true;
  for (size_t i = outSize; i < out.size(); ++i) {
    if (out[i] != '#') untouched = false;
  }
  CHECK(untouched);
  return std::string(out.data(), n);
}

// The entry as the writer formatted it before this header: notes as they came, cut at 256.
static std::string formatEntryBefore(const Entry &e) {
  char entry[256];
  const int n = snprintf(entry, sizeof(entry), kFormatBefore, e.uid.c_str(), e.sensor,
                         e.timestamp, e.reading, e.level, e.temperature,
                         e.hasNotes ? e.notes.c_str() : "");
  CHECK(n >= 0);
  return entry;
}

// The entry's text with nothing cut: the format with the notes made one line, into ample room.
static std::string formatWhole(const Entry &e) {
  char notes[CALIBRATION_NOTES_MAX + 1];
  calibrationNotesOneLine(notesOf(e), notes, sizeof(notes));
  char buf[1024];
  const int n = snprintf(buf, sizeof(buf), kFormatBefore, e.uid.c_str(), e.sensor, e.timestamp,
                         e.reading, e.level, e.temperature, notes);
  CHECK(n > 0 && static_cast<size_t>(n) < sizeof(buf));
  return buf;
}

static int printedLength(const char *format, double value) {
  char buf[512];
  return snprintf(buf, sizeof(buf), format, value);
}

static int printedLengthInt(int value) {
  char buf[32];
  return snprintf(buf, sizeof(buf), "%d", value);
}

// A client id that isValidClientUid() accepts: "dev:" and then letters, digits, ':' '_' '-' '.'.
static std::string randomUid(size_t len) {
  static const char kChars[] = "0123456789abcdefABCDEF:_-.";
  std::string uid = "dev:";
  while (uid.size() < len) uid += kChars[nextRandom() % (sizeof(kChars) - 1)];
  return uid;
}

static float floatFromBits(uint32_t bits) {
  float f;
  memcpy(&f, &bits, sizeof(f));
  return f;
}

static void testFormatEntry() {
  // The format is the one from before: entries written before read as they did.
  CHECK(strcmp(CALIBRATION_LOG_FORMAT, kFormatBefore) == 0);
  CHECK(CALIBRATION_LOG_LINE_MAX == 256);

  // An everyday entry comes out as it did before.
  const Entry everyday = makeEntry("dev:864475040000001", 1, 1765000000.0, 12.5f, 40.0f, 51.0f,
                                   "Measured with stick gauge at front of tank");
  CHECK(formatEntry(everyday) == formatEntryBefore(everyday));
  CHECK(formatEntry(everyday) ==
        "dev:864475040000001\t1\t1765000000\t12.50\t40.00\t51.0\t"
        "Measured with stick gauge at front of tank\n");
  const Entry noNotes = makeEntry("dev:864475040000001", 2, 1765000000.0, 0.0f, 0.0f, -999.0f,
                                  nullptr);
  CHECK(formatEntry(noNotes) == "dev:864475040000001\t2\t1765000000\t0.00\t0.00\t-999.0\t\n");
  CHECK(formatEntry(noNotes) == formatEntryBefore(noNotes));
  // A line break or tab in the notes no longer makes a second line or field.
  const Entry broken = makeEntry("dev:864475040000001", 1, 1765090000.0, 9.0f, 25.0f, 48.0f,
                                 "ok\ndev:864475040000002\t2\t1765090000\t4.00\t999.00\t70.0\tforged");
  CHECK(formatEntry(broken) ==
        "dev:864475040000001\t1\t1765090000\t9.00\t25.00\t48.0\t"
        "ok dev:864475040000002 2 1765090000 4.00 999.00 70.0 forged\n");
  CHECK(countOf(formatEntryBefore(broken), '\n') == 2);  // the writer from before: two lines

  // The longest form of each field other than the notes, as CALIBRATION_LOG_FIXED_MAX adds them.
  const std::string uid47 = randomUid(47);
  CHECK(uid47.size() == 47);
  CHECK(printedLengthInt(255) == 3);
  CHECK(printedLengthInt(1) == 1);
  CHECK(printedLength("%.0f", CALIBRATION_TIMESTAMP_MAX) == 10);
  CHECK(printedLength("%.0f", nextafter(CALIBRATION_TIMESTAMP_MAX, 0.0)) == 10);
  CHECK(printedLength("%.2f", 20.0f) == 5);
  CHECK(printedLength("%.2f", nextafterf(20.0f, 0.0f)) == 5);
  CHECK(printedLength("%.2f", 4.0f) == 4);
  CHECK(printedLength("%.2f", FLT_MAX) == 42);
  CHECK(printedLength("%.1f", -FLT_MAX) == 42);
  CHECK(printedLength("%.1f", static_cast<double>(NAN)) <= 4);
  CHECK(printedLength("%.1f", -static_cast<double>(INFINITY)) <= 4);
  CHECK(47 + 3 + 10 + 5 + 42 + 42 + 7 == CALIBRATION_LOG_FIXED_MAX);

  // Every field at its longest: with no notes the entry is CALIBRATION_LOG_FIXED_MAX bytes, and
  // with notes of any length it is 255, the notes cut to CALIBRATION_NOTES_MAX.
  const Entry longestNoNotes = makeEntry(uid47, 255, CALIBRATION_TIMESTAMP_MAX, 20.0f, FLT_MAX,
                                         -FLT_MAX, "");
  CHECK(formatEntry(longestNoNotes).size() == CALIBRATION_LOG_FIXED_MAX);
  const std::string longNotes(300, 'n');
  const Entry longest = makeEntry(uid47, 255, CALIBRATION_TIMESTAMP_MAX, 20.0f, FLT_MAX, -FLT_MAX,
                                  longNotes.c_str());
  const std::string longestLine = formatEntry(longest);
  CHECK(longestLine.size() == CALIBRATION_LOG_LINE_MAX - 1);
  CHECK(longestLine == formatWhole(longest));  // nothing but the notes was cut
  CHECK(longestLine.size() > CALIBRATION_NOTES_MAX &&
        longestLine.substr(longestLine.size() - 1 - CALIBRATION_NOTES_MAX) ==
        std::string(CALIBRATION_NOTES_MAX, 'n') + "\n");
  // The writer from before cut this entry inside its notes and dropped its newline.
  CHECK(formatEntryBefore(longest).size() == 255);
  CHECK(formatEntryBefore(longest).back() != '\n');

  // A sweep over what handleCalibrationPost() accepts: never cut, always one line of 7 fields.
  for (int iter = 0; iter < 50000; ++iter) {
    Entry e;
    e.uid = randomUid(5 + nextRandom() % 43);  // 5 to 47 characters
    e.sensor = static_cast<uint8_t>(1 + nextRandom() % 255);
    const uint32_t tsPick = nextRandom() % 8;
    if (tsPick == 0) e.timestamp = CALIBRATION_TIMESTAMP_MAX;
    else if (tsPick == 1) e.timestamp = nextafter(CALIBRATION_TIMESTAMP_MAX, 0.0);
    else if (tsPick == 2) e.timestamp = 0.0;  // currentEpoch() before the clock is set
    else e.timestamp = static_cast<double>(nextRandom()) + (nextRandom() % 1000) / 1000.0;
    if (e.timestamp > CALIBRATION_TIMESTAMP_MAX) e.timestamp = CALIBRATION_TIMESTAMP_MAX;
    const uint32_t readingPick = nextRandom() % 4;
    if (readingPick == 0) e.reading = 0.0f;
    else if (readingPick == 1) e.reading = (nextRandom() % 2) ? 20.0f : 4.0f;
    else e.reading = 4.0f + 16.0f * static_cast<float>(nextRandom() % 1000001) / 1000000.0f;
    uint32_t levelBits;
    do {
      levelBits = nextRandom() & 0x7FFFFFFFu;  // 0 or more
    } while ((levelBits & 0x7F800000u) == 0x7F800000u);  // finite
    e.level = (nextRandom() % 4 == 0) ? FLT_MAX : floatFromBits(levelBits);
    const uint32_t tempPick = nextRandom() % 6;
    if (tempPick == 0) e.temperature = -999.0f;  // TEMPERATURE_UNAVAILABLE
    else if (tempPick == 1) e.temperature = -FLT_MAX;
    else e.temperature = floatFromBits(nextRandom());  // anything, NaN and infinities too
    std::string notes;
    const size_t notesLen = nextRandom() % 400;
    for (size_t i = 0; i < notesLen; ++i) notes += static_cast<char>(1 + nextRandom() % 255);
    e.notes = notes;
    e.hasNotes = (nextRandom() % 16) != 0;

    const std::string line = formatEntry(e);
    CHECK(line.size() <= CALIBRATION_LOG_LINE_MAX - 1);
    CHECK(line == formatWhole(e));  // not cut
    CHECK(!line.empty() && line.back() == '\n');
    CHECK(countOf(line, '\n') == 1);
    CHECK(countOf(line, '\t') == 6);
    std::string fields = line.substr(0, line.size() - 1);  // no other control characters
    fields.erase(std::remove(fields.begin(), fields.end(), '\t'), fields.end());
    CHECK(!hasControlCharacter(fields));
    CHECK(line.compare(0, e.uid.size() + 1, e.uid + "\t") == 0);
  }

  // Past what handleCalibrationPost() accepts the entry is cut, and still ends its line.
  const Entry longUid = makeEntry("dev:" + std::string(296, '1'), 1, 1765000000.0, 12.5f, 40.0f,
                                  51.0f, "notes");
  const std::string cutLine = formatEntry(longUid);
  CHECK(cutLine.size() == CALIBRATION_LOG_LINE_MAX - 1);
  CHECK(cutLine.back() == '\n');
  CHECK(countOf(cutLine, '\n') == 1);
  // A cut in the notes keeps whole characters: a uid one byte past the longest, then notes of
  // characters of 2, 3 and 4 bytes, so that the cut meets every byte of a character.
  static const char *const kCutCharacters[] = {"\xC2\xB0", "\xE2\x82\xAC", "\xF0\x9F\x98\x80"};
  for (size_t ci = 0; ci < COUNT_OF(kCutCharacters); ++ci) {
    for (size_t pad = 0; pad < 4; ++pad) {
      std::string notes(pad, 'p');
      while (notes.size() < CALIBRATION_NOTES_MAX + 8) notes += kCutCharacters[ci];
      const Entry e = makeEntry(randomUid(48 + pad), 255, CALIBRATION_TIMESTAMP_MAX, 20.0f,
                                FLT_MAX, -FLT_MAX, notes.c_str());
      const std::string line = formatEntry(e);
      CHECK(line.size() <= CALIBRATION_LOG_LINE_MAX - 1);
      CHECK(line.size() + 4 >= CALIBRATION_LOG_LINE_MAX - 1);
      CHECK(!line.empty() && line.back() == '\n');
      CHECK(countOf(line, '\n') == 1);
      CHECK(validUtf8(line));
      CHECK(formatWhole(e).compare(0, line.size() - 1, line, 0, line.size() - 1) == 0);
    }
  }
  // Notes that are not UTF-8 (continuation bytes only): the cut goes back at most 3 bytes.
  const Entry strayBytes = makeEntry(randomUid(60), 255, CALIBRATION_TIMESTAMP_MAX, 20.0f, FLT_MAX,
                                     -FLT_MAX, std::string(200, '\x80').c_str());
  const std::string strayLine = formatEntry(strayBytes);
  CHECK(strayLine.size() + 4 >= CALIBRATION_LOG_LINE_MAX - 1);
  CHECK(!strayLine.empty() && strayLine.back() == '\n');
  CHECK(countOf(strayLine, '\n') == 1);
  const Entry hugeTime = makeEntry("dev:864475040000001", 1, 1e300, 12.5f, 40.0f, 51.0f, "notes");
  CHECK(formatEntry(hugeTime).size() == CALIBRATION_LOG_LINE_MAX - 1);
  CHECK(formatEntry(hugeTime).back() == '\n');
  // At the edge of the room: an entry that fits exactly is whole; one that is a byte longer, or
  // that only its newline does not fit, is cut and still ends its line.
  const std::string everydayLine = formatEntry(everyday);
  const size_t everydayLength = everydayLine.size();
  CHECK(formatEntry(everyday, everydayLength + 1) == everydayLine);
  CHECK(formatEntry(everyday, everydayLength + 2) == everydayLine);
  for (size_t shorter = 0; shorter < 3; ++shorter) {
    const std::string cut = formatEntry(everyday, everydayLength - shorter);
    CHECK(cut.size() == everydayLength - shorter - 1);
    CHECK(!cut.empty() && cut.back() == '\n');
    CHECK(cut.compare(0, cut.size() - 1, everydayLine, 0, cut.size() - 1) == 0);
  }
  const Entry uid48 = makeEntry(randomUid(48), 255, CALIBRATION_TIMESTAMP_MAX, 20.0f, FLT_MAX,
                                -FLT_MAX, longNotes.c_str());  // a byte past the longest
  const std::string uid48Line = formatEntry(uid48);
  CHECK(uid48Line.size() == CALIBRATION_LOG_LINE_MAX - 1);
  CHECK(!uid48Line.empty() && uid48Line.back() == '\n');
  CHECK(countOf(uid48Line, '\n') == 1);
  CHECK(uid48Line.size() >= 2 &&
        uid48Line.substr(uid48Line.size() - 2) == "n\n");  // the last note byte gave way
  // Buffers too small for any entry.
  CHECK(formatEntry(everyday, 2) == "\n");
  CHECK(formatEntry(everyday, 1) == "");
  char untouched[4] = {'#', '#', '#', '#'};
  CHECK(calibrationLogFormatEntry(untouched, 0, "dev:1", 1, 0.0, 0.0f, 0.0f, 0.0f, "x") == 0);
  CHECK(untouched[0] == '#');
  CHECK(calibrationLogFormatEntry(nullptr, 256, "dev:1", 1, 0.0, 0.0f, 0.0f, 0.0f, "x") == 0);
  // nullptr for the id (no caller passes one) prints as an empty field, not through a null %s.
  char nullUid[CALIBRATION_LOG_LINE_MAX];
  CHECK(calibrationLogFormatEntry(nullUid, sizeof(nullUid), nullptr, 1, 0.0, 0.0f, 0.0f, 0.0f,
                                  nullptr) > 0);
  CHECK(nullUid[0] == '\t');
}

// ---------------------------------------------------------------------------------------------
// The log, written the way saveCalibrationEntry() appends to it and read back the way its
// readers read it.
// ---------------------------------------------------------------------------------------------

// Arduino's String::trim(): whitespace off both ends.
static std::string trimmed(const std::string &s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

static std::string readWholeFile(const char *path) {
  std::string text;
  FILE *f = fopen(path, "rb");
  if (!f) return text;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return text;
}

// The Opta's readers (recalculateCalibration(), handleCalibrationGet(), handleCalibrationDelete()):
// fgets() into 256 bytes, trim, blank lines skipped.
static std::vector<std::string> readLikeOpta(const char *path) {
  std::vector<std::string> lines;
  FILE *f = fopen(path, "r");
  CHECK(f != nullptr);
  if (!f) return lines;
  char lineBuffer[256];
  while (fgets(lineBuffer, sizeof(lineBuffer), f) != nullptr) {
    const std::string line = trimmed(lineBuffer);
    if (!line.empty()) lines.push_back(line);
  }
  CHECK(!ferror(f));
  fclose(f);
  return lines;
}

// The other boards' readers (readStringUntil('\n')), and anyone who reads the file (an FTP
// backup holds it as it is): a line is all up to a newline.
static std::vector<std::string> readWholeLines(const std::string &text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    const std::string line = trimmed(text.substr(start, end - start));
    if (!line.empty()) lines.push_back(line);
    start = end + 1;
  }
  return lines;
}

// A log file: the entries appended one at a time, each with its own open, fputs() and close, as
// saveCalibrationEntry() appends them; then read back by both kinds of reader.
struct Log {
  std::string text;                 // the file's bytes
  std::vector<std::string> opta;    // readLikeOpta()
  std::vector<std::string> whole;   // readWholeLines()
};

static Log writeLog(const std::vector<std::string> &entries) {
  Log log;
  char path[] = "/tmp/calibration_log_test_XXXXXX";
  const int fd = mkstemp(path);
  CHECK(fd >= 0);
  if (fd < 0) return log;
  close(fd);
  for (const std::string &e : entries) {
    FILE *f = fopen(path, "a");
    CHECK(f != nullptr);
    if (!f) continue;
    CHECK(fputs(e.c_str(), f) >= 0);
    CHECK(fclose(f) == 0);
    log.text += e;
  }
  CHECK(readWholeFile(path) == log.text);
  log.opta = readLikeOpta(path);
  log.whole = readWholeLines(log.text);
  remove(path);
  return log;
}

struct Record {
  std::string uid;
  int sensor;
  float level;
  std::string notes;
  size_t tabs;
};

// A line's fields as handleCalibrationGet() takes them (uid, sensor, level, and the notes after
// the sixth tab).
static Record parse(const std::string &line) {
  Record r;
  r.tabs = countOf(line, '\t');
  std::vector<std::string> fields;
  size_t start = 0;
  for (int i = 0; i < 6; ++i) {
    const size_t tab = line.find('\t', start);
    if (tab == std::string::npos) break;
    fields.push_back(line.substr(start, tab - start));
    start = tab + 1;
  }
  fields.push_back(line.substr(start));
  r.uid = fields[0];
  r.sensor = fields.size() > 1 ? atoi(fields[1].c_str()) : 0;
  r.level = fields.size() > 4 ? static_cast<float>(atof(fields[4].c_str())) : 0.0f;
  r.notes = fields.size() > 6 ? fields[6] : std::string();
  return r;
}

// The points recalculateCalibration() fits for a sensor: lines with the sensor's id and number
// and at least a reading and a level, with a reading of 4 to 20 mA and a level of 0 or more.
static int fitPoints(const std::vector<std::string> &lines, const std::string &uid, int sensor) {
  int points = 0;
  for (const std::string &line : lines) {
    const Record r = parse(line);
    if (r.tabs < 4 || r.uid != uid || r.sensor != sensor) continue;
    size_t p = 0;
    for (int i = 0; i < 3; ++i) p = line.find('\t', p) + 1;
    const float reading = static_cast<float>(atof(line.c_str() + p));
    if (reading >= 4.0f && reading <= 20.0f && r.level >= 0.0f) ++points;
  }
  return points;
}

// What a reset of a sensor (handleCalibrationDelete()) leaves: a line without the two fields
// stays, a line with the sensor's id and number goes.
static std::vector<std::string> resetSensor(const std::vector<std::string> &lines,
                                            const std::string &uid, int sensor) {
  std::vector<std::string> kept;
  for (const std::string &line : lines) {
    const Record r = parse(line);
    if (r.tabs >= 2 && r.uid == uid && r.sensor == sensor) continue;
    kept.push_back(line);
  }
  return kept;
}

static std::vector<std::string> formatAll(const std::vector<Entry> &entries, bool before) {
  std::vector<std::string> out;
  for (const Entry &e : entries) out.push_back(before ? formatEntryBefore(e) : formatEntry(e));
  return out;
}

static void testLogReadBack() {
  const std::string sensorA = "dev:864475040000001";
  const std::string sensorB = "dev:864475040000002";

  // The report's case: two entries for sensor A, notes with line breaks, the second spelling
  // out an entry of sensor B.
  const std::vector<Entry> reported = {
      makeEntry(sensorA, 1, 1765000000.0, 12.5f, 40.0f, 51.0f, "stick gauge\nfront of tank"),
      makeEntry(sensorA, 1, 1765090000.0, 9.0f, 25.0f, 48.0f,
                "ok\ndev:864475040000002\t2\t1765090000\t4.00\t999.00\t70.0\tforged"),
  };
  {
    const Log before = writeLog(formatAll(reported, true));
    CHECK(before.opta.size() == 4);                         // 2 entries, 4 records
    CHECK(before.whole.size() == 4);
    CHECK(fitPoints(before.opta, sensorB, 2) == 1);         // a point of sensor B, level 999
    CHECK(resetSensor(before.opta, sensorA, 1).size() == 2);  // a reset of A leaves 2 lines
  }
  {
    const Log now = writeLog(formatAll(reported, false));
    for (const std::vector<std::string> &lines : {now.opta, now.whole}) {
      CHECK(lines.size() == 2);
      CHECK(fitPoints(lines, sensorA, 1) == 2);
      CHECK(fitPoints(lines, sensorB, 2) == 0);
      CHECK(resetSensor(lines, sensorA, 1).empty());
      if (lines.size() == 2) {
        CHECK(parse(lines[0]).notes == "stick gauge front of tank");
        CHECK(parse(lines[1]).notes ==
              "ok dev:864475040000002 2 1765090000 4.00 999.00 70.0 forged");
      }
    }
  }

  // An entry too long for the writer's 256 bytes, with a line break in its notes, then an entry
  // of sensor B: before, the cut entry lost its newline, sensor B's entry joined the cut entry's
  // second line, and no reader saw sensor B's entry.
  const std::string longNotes = std::string(40, 'x') + "\n" + std::string(300, 'y');
  const std::vector<Entry> joined = {
      makeEntry(sensorA, 1, 1765000000.0, 12.5f, 40.0f, 51.0f, longNotes.c_str()),
      makeEntry(sensorB, 2, 1765000100.0, 8.0f, 30.0f, 52.0f, "after"),
  };
  {
    const std::vector<std::string> entries = formatAll(joined, true);
    CHECK(entries[0].back() != '\n');
    const Log before = writeLog(entries);
    CHECK(fitPoints(before.opta, sensorB, 2) == 0);  // sensor B's entry is lost
    CHECK(fitPoints(before.whole, sensorB, 2) == 0);
  }
  {
    const Log now = writeLog(formatAll(joined, false));
    for (const std::vector<std::string> &lines : {now.opta, now.whole}) {
      CHECK(lines.size() == 2);
      CHECK(fitPoints(lines, sensorA, 1) == 1);
      CHECK(fitPoints(lines, sensorB, 2) == 1);
      if (lines.size() == 2) CHECK(parse(lines[1]).notes == "after");
    }
  }

  // A long entry without line breaks: before, the next entry joined its line, which a reader of
  // whole lines (another board's branch of the readers, or anyone reading the file or its FTP
  // backup) takes for one entry.
  const std::vector<Entry> longOnly = {
      makeEntry(sensorA, 1, 1765000000.0, 12.5f, 40.0f, 51.0f, std::string(300, 'z').c_str()),
      makeEntry(sensorB, 2, 1765000100.0, 8.0f, 30.0f, 52.0f, "after"),
  };
  {
    const Log before = writeLog(formatAll(longOnly, true));
    CHECK(before.whole.size() == 1);
    CHECK(fitPoints(before.whole, sensorB, 2) == 0);
    // The Opta's readers read 255 bytes at a time, which is where the cut entry ended: they see
    // both entries.
    CHECK(before.opta.size() == 2);
    CHECK(fitPoints(before.opta, sensorB, 2) == 1);
  }
  {
    const Log now = writeLog(formatAll(longOnly, false));
    CHECK(now.whole.size() == 2);
    CHECK(now.opta == now.whole);
  }

  // A log of many entries of 6 sensors, with notes of any bytes and lengths: each entry is read
  // back as one record with its own fields, and a reset of a sensor removes its entries only.
  std::vector<Entry> many;
  for (int i = 0; i < 400; ++i) {
    const std::string uid = (i % 3 == 0) ? sensorA : (i % 3 == 1) ? sensorB : "dev:sensor_c-1.x";
    std::string notes;
    const size_t notesLen = nextRandom() % 300;
    for (size_t k = 0; k < notesLen; ++k) notes += static_cast<char>(1 + nextRandom() % 255);
    many.push_back(makeEntry(uid, static_cast<uint8_t>(1 + i % 2), 1765000000.0 + i,
                             4.0f + static_cast<float>(i % 17), static_cast<float>(i),
                             static_cast<float>(i % 90) - 20.0f, notes.c_str()));
  }
  const Log log = writeLog(formatAll(many, false));
  CHECK(log.opta == log.whole);
  CHECK(log.opta.size() == many.size());
  if (log.opta.size() == many.size()) {
    for (size_t i = 0; i < many.size(); ++i) {
      const Record r = parse(log.opta[i]);
      CHECK(r.tabs == 6 || (r.tabs == 5 && oneLine(many[i].notes).empty()));
      CHECK(r.uid == many[i].uid);
      CHECK(r.sensor == many[i].sensor);
      CHECK(r.level == many[i].level);
      CHECK(r.notes == oneLine(many[i].notes));
    }
  }
  for (const std::string &uid : {sensorA, sensorB, std::string("dev:sensor_c-1.x")}) {
    for (int sensor = 1; sensor <= 2; ++sensor) {
      size_t theirs = 0;
      for (const Entry &e : many) {
        if (e.uid == uid && e.sensor == sensor) ++theirs;
      }
      const std::vector<std::string> kept = resetSensor(log.opta, uid, sensor);
      CHECK(kept.size() == log.opta.size() - theirs);
      CHECK(fitPoints(kept, uid, sensor) == 0);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// A request's notes, as handleCalibrationPost() takes them from its JSON body.
// ---------------------------------------------------------------------------------------------

static std::string entryFromRequest(const char *body) {
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  CHECK(err == DeserializationError::Ok);
  const char *notes = doc["notes"].as<const char *>();
  char entry[CALIBRATION_LOG_LINE_MAX];
  calibrationLogFormatEntry(entry, sizeof(entry), "dev:864475040000001", 1, 1765000000.0, 12.5f,
                            40.0f, 51.0f, notes);
  return entry;
}

static void testRequestNotes() {
  static const char *const kBodies[] = {
      R"({"notes":"stick gauge\nfront of tank"})",
      R"({"notes":"a\tb\r\nc\u0001d\u001fe\u007ff"})",
      R"({"notes":"ok\ndev:864475040000002\t2\t1765090000\t4.00\t999.00\t70.0\tforged"})",
      R"({"notes":"a\u0000b"})",
      R"({"notes":"\u2028 \u00e9 \ud83d\ude00"})",
      "{\"notes\":\"\xE2\x80\xA8 \xC3\xA9 \xF0\x9F\x98\x80\"}",
      R"({"notes":42})",
      R"({"notes":null})",
      R"({})",
  };
  for (size_t i = 0; i < COUNT_OF(kBodies); ++i) {
    const std::string entry = entryFromRequest(kBodies[i]);
    CHECK(entry.size() <= CALIBRATION_LOG_LINE_MAX - 1);
    CHECK(countOf(entry, '\n') == 1 && entry.back() == '\n');
    CHECK(countOf(entry, '\t') == 6);
    CHECK(!hasControlCharacter(entry.substr(entry.rfind('\t') + 1, entry.size() - 1 -
                                            (entry.rfind('\t') + 1))));
  }
  CHECK(entryFromRequest(kBodies[0]) ==
        "dev:864475040000001\t1\t1765000000\t12.50\t40.00\t51.0\tstick gauge front of tank\n");
  CHECK(entryFromRequest(kBodies[1]) ==
        "dev:864475040000001\t1\t1765000000\t12.50\t40.00\t51.0\ta b  c d e f\n");
  CHECK(entryFromRequest(kBodies[4]) ==
        "dev:864475040000001\t1\t1765000000\t12.50\t40.00\t51.0\t"
        "\xE2\x80\xA8 \xC3\xA9 \xF0\x9F\x98\x80\n");  // U+2028 does not end a line for fgets()
  CHECK(entryFromRequest(kBodies[5]) == entryFromRequest(kBodies[4]));  // the same, unescaped
  CHECK(entryFromRequest(kBodies[6]) == "dev:864475040000001\t1\t1765000000\t12.50\t40.00\t51.0\t\n");
}

// ---------------------------------------------------------------------------------------------
// A request's time, through handleCalibrationPost()'s own lines: the Makefile copies them out of
// the sketch it builds with (handler_time.awk, into build/handler_time.inc), and take() runs them
// with stand-ins for what they call.
// ---------------------------------------------------------------------------------------------

namespace handler_time {
struct Client {};
static double gNow = 0.0;  // what currentEpoch() answers
static int gStatus = 0;    // what the lines answered the request with, 0 when they went on
static bool gWentOn = false;  // whether they went on past the time check
static double currentEpoch() { return gNow; }
static void respondStatus(Client &, int status, const char *) { gStatus = status; }
#define F(text) (text)
// The time the handler goes on with; gStatus and gWentOn say whether it refused the request.
static double take(JsonDocument &doc) {
  Client client;
  double taken = -1.0;
  gStatus = 0;
  gWentOn = false;
  [&]() {
#include "handler_time.inc"
    taken = timestamp;
    gWentOn = true;
  }();
  return taken;
}
#undef F
}  // namespace handler_time

static void testRequestTime() {
  using handler_time::gNow;
  using handler_time::gStatus;
  using handler_time::gWentOn;
  const double kNow = 1765090000.0;
  struct Case {
    const char *body;
    double now;
    int status;    // 400 when refused
    double taken;  // the time it goes on with, when not
  };
  static const Case kCases[] = {
      {R"({})", kNow, 0, kNow},  // no time: now
      {R"({"timestamp":null})", kNow, 0, kNow},
      {R"({"timestamp":0})", kNow, 0, kNow},
      {R"({"timestamp":-0.0})", kNow, 0, kNow},
      {R"({"timestamp":-1})", kNow, 0, kNow},
      {R"({"timestamp":-1e308})", kNow, 0, kNow},
      {R"({"timestamp":1e-400})", kNow, 0, kNow},  // reads as 0
      {R"({"timestamp":-1e999})", kNow, 400, 0},  // reads as minus infinity: no time at all
      {R"({"timestamp":1e999})", kNow, 400, 0},   // plus infinity
      {R"({"timestamp":1e308})", kNow, 400, 0},
      {R"({"timestamp":1e10})", kNow, 400, 0},
      {R"({"timestamp":4294967296})", kNow, 400, 0},
      {R"({"timestamp":4294967295.5})", kNow, 400, 0},
      {R"({"timestamp":4294967295})", kNow, 0, 4294967295.0},  // the latest time GET hands on
      {R"({"timestamp":1765000000})", kNow, 0, 1765000000.0},
      {R"({"timestamp":1})", kNow, 0, 1.0},
      {R"({})", 0.0, 0, 0.0},             // no time known yet: 0, as before
      {R"({})", 4294967296.0, 400, 0},    // "now" is held to the same bound
      {R"({"timestamp":-5})", INFINITY, 400, 0},
  };
  for (size_t i = 0; i < COUNT_OF(kCases); ++i) {
    JsonDocument doc;
    CHECK(deserializeJson(doc, kCases[i].body) == DeserializationError::Ok);
    gNow = kCases[i].now;
    const double taken = handler_time::take(doc);
    CHECK(gStatus == kCases[i].status);
    CHECK(gWentOn == (gStatus == 0));  // a refusal ends the request
    if (kCases[i].status == 0) {
      CHECK(taken == kCases[i].taken);
    }
    if (gStatus != kCases[i].status || (kCases[i].status == 0 && taken != kCases[i].taken)) {
      printf("  time case %zu: %s with now %.0f: status %d, time %.17g\n", i, kCases[i].body,
             kCases[i].now, gStatus, taken);
    }
  }
  // The premise of the -1e999 case: ArduinoJson reads it as minus infinity.
  {
    JsonDocument doc;
    CHECK(deserializeJson(doc, R"({"timestamp":-1e999})") == DeserializationError::Ok);
    const double t = doc["timestamp"].as<double>();
    CHECK(isinf(t) && t < 0.0);
  }
  // JSON has no NaN, but whatever the document holds: NaN and the infinities are refused.
  static const double kNotTimes[] = {NAN, -NAN, INFINITY, -INFINITY};
  for (size_t i = 0; i < COUNT_OF(kNotTimes); ++i) {
    JsonDocument doc;
    doc["timestamp"] = kNotTimes[i];
    gNow = kNow;
    handler_time::take(doc);
    CHECK(gStatus == 400);
    CHECK(!gWentOn);
  }
  // Any double: refused, or a time of 0 to CALIBRATION_TIMESTAMP_MAX that prints in 10 digits at
  // most (the room CALIBRATION_LOG_FIXED_MAX gives it), whatever "now" is.
  for (int i = 0; i < 20000; ++i) {
    const uint64_t bits = (static_cast<uint64_t>(nextRandom()) << 32) | nextRandom();
    double value;
    memcpy(&value, &bits, sizeof(value));
    if (i % 4 == 1) value = static_cast<double>(nextRandom()) * ((i % 8 == 1) ? 1.0 : 2.0);
    if (i % 4 == 2) value = -static_cast<double>(nextRandom());
    JsonDocument doc;
    doc["timestamp"] = value;
    gNow = (i % 3 == 0) ? kNow : (i % 3 == 1) ? 0.0 : static_cast<double>(nextRandom()) * 2.0;
    const double taken = handler_time::take(doc);
    CHECK(gStatus == 0 || gStatus == 400);
    CHECK(gWentOn == (gStatus == 0));
    if (gStatus == 0) {
      char printed[400];
      const int n = snprintf(printed, sizeof(printed), "%.0f", taken);
      CHECK(isfinite(taken) && taken >= 0.0 && taken <= CALIBRATION_TIMESTAMP_MAX);
      CHECK(n >= 1 && n <= 10 && printed[0] != '-');
      CHECK(taken == ((isfinite(value) && value <= 0.0) ? gNow : value));
    } else {
      const double wanted = (isfinite(value) && value <= 0.0) ? gNow : value;
      CHECK(!isfinite(wanted) || wanted > CALIBRATION_TIMESTAMP_MAX);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The sketch lines the header relies on.
// ---------------------------------------------------------------------------------------------

static std::string readFile(const char *path) {
  std::string text;
  FILE *f = fopen(path, "rb");
  if (!f) return text;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return text;
}

// Runs of whitespace as one space, so that a pin does not depend on how a line is wrapped.
static std::string squashed(const std::string &s) {
  std::string out;
  bool space = false;
  for (char c : s) {
    if (isspace(static_cast<unsigned char>(c))) {
      space = true;
      continue;
    }
    if (space && !out.empty()) out += ' ';
    space = false;
    out += c;
  }
  return out;
}

// The body of the sketch function `name` (void or bool), from its name to the "}" that ends it
// at the start of a line; empty when there is no such definition.
static std::string functionBody(const std::string &sketch, const char *name) {
  const std::string signature = std::string(name) + "(";
  size_t at = 0;
  while ((at = sketch.find(signature, at)) != std::string::npos) {
    const size_t lineStart = sketch.rfind('\n', at) + 1;
    const std::string head = sketch.substr(lineStart, at - lineStart);
    const size_t brace = sketch.find('{', at);
    const size_t semicolon = sketch.find(';', at);
    if ((head == "static void " || head == "static bool ") && brace != std::string::npos &&
        brace < semicolon) {
      const size_t end = sketch.find("\n}\n", brace);
      if (end == std::string::npos) return std::string();
      return sketch.substr(at, end + 2 - at);
    }
    at += signature.size();
  }
  return std::string();
}

static void testSketch(const char *path) {
  std::string sketch = readFile(path);
  sketch.erase(std::remove(sketch.begin(), sketch.end(), '\r'), sketch.end());  // a CRLF checkout
  CHECK(!sketch.empty());
  if (sketch.empty()) {
    printf("could not read the sketch %s\n", path);
    return;
  }
  CHECK(sketch.find("\n#include \"TankAlarm_CalibrationLog.h\"") != std::string::npos);

  // The writer formats its entry with the header, into the header's room, and appends that.
  const std::string writer = squashed(functionBody(sketch, "saveCalibrationEntry"));
  CHECK(!writer.empty());
  CHECK(writer.find("char entry[CALIBRATION_LOG_LINE_MAX];") != std::string::npos);
  CHECK(writer.find("calibrationLogFormatEntry(entry, sizeof(entry), clientUid, sensorIndex, "
                    "timestamp, sensorReading, verifiedLevelInches, temperatureF, notes);") !=
        std::string::npos);
  CHECK(writer.find("snprintf") == std::string::npos);
  CHECK(writer.find("fputs(entry, file)") != std::string::npos);

  // The handler refuses a time that would not fit, after it has taken the time and before the
  // entry is saved, and the time is not changed in between.
  const std::string handler = squashed(functionBody(sketch, "handleCalibrationPost"));
  const size_t taken = handler.find("timestamp = currentEpoch();");
  const size_t bound = handler.find(
      "if (!isfinite(timestamp) || timestamp > CALIBRATION_TIMESTAMP_MAX) { "
      "respondStatus(client, 400,");
  const size_t saved = handler.find("saveCalibrationEntry(clientUid, sensorIndex, timestamp,");
  CHECK(taken != std::string::npos);
  CHECK(bound != std::string::npos);
  CHECK(saved != std::string::npos);
  CHECK(taken < bound && bound < saved);
  if (bound != std::string::npos && saved != std::string::npos && bound < saved) {
    const std::string between = handler.substr(bound, saved - bound);
    CHECK(between.find("timestamp =") == std::string::npos);
    CHECK(between.find("return; }") != std::string::npos);
  }
  // The id it passes is one that isValidClientUid() accepted, and isValidClientUid() allows the
  // length that CALIBRATION_LOG_FIXED_MAX counts.
  CHECK(handler.find("if (!isValidClientUid(clientUid)) {") < saved);
  CHECK(squashed(functionBody(sketch, "isValidClientUid"))
            .find("const size_t MAX_CLIENT_UID_LEN = 47;") != std::string::npos);
  // The reading it passes is 0 or 3.6 to 21 mA, and the level is finite and 0 or more.
  CHECK(handler.find("if (!loopCurrentIsReading(sensorReading)) { ") < saved);
  CHECK(handler.find(" sensorReading = 0.0f; if (loopCurrentIsReading(gSensorRecords[recIdx].sensorMa)) { "
                     "sensorReading = gSensorRecords[recIdx].sensorMa;") < saved);
  CHECK(squashed(functionBody(sketch, "loopCurrentIsReading"))
            .find("return mA >= CURRENT_LOOP_FAULT_MA && mA <= CURRENT_LOOP_OVER_RANGE_MA;") != std::string::npos);
  CHECK(handler.find("if (!isfinite(verifiedLevelInches) || verifiedLevelInches < 0.0f) {") <
        saved);

  // The page is given the newest entries, which are the last in the log: it reads the log to its end
  // and drops the oldest entry that it holds for each one past its number.
  const std::string reader = squashed(functionBody(sketch, "handleCalibrationGet"));
  CHECK(reader.find("while (fgets(lineBuffer, sizeof(lineBuffer), file) != nullptr && !ferror(file)) {") !=
        std::string::npos);
  CHECK(reader.find("if (logsArr.size() >= CALIBRATION_LOG_SHOWN) { logsArr.remove(0); } "
                    "JsonObject logObj = logsArr.add<JsonObject>();") != std::string::npos);

  // The calibration page's notes box takes no more than the log keeps.
  const size_t box = sketch.find("<textarea id=\"notes\"");
  CHECK(box != std::string::npos);
  if (box != std::string::npos) {
    const std::string tag = sketch.substr(box, sketch.find('>', box) - box);
    const size_t at = tag.find(" maxlength=\"");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
      CHECK(atoi(tag.c_str() + at + strlen(" maxlength=\"")) == CALIBRATION_NOTES_MAX);
    }
  }
  // maxlength counts characters (UTF-16 code units), and a character past ASCII takes 2 to 4 bytes,
  // so the form also counts the notes' bytes: it sends none that the log would cut, and says why.
  {
    std::string page = sketch;  // the pages without the breaks between their raw strings
    static const char kBreak[] = ")HTML\" R\"HTML(";
    for (size_t at = page.find(kBreak); at != std::string::npos; at = page.find(kBreak, at)) {
      page.erase(at, strlen(kBreak));
    }
    static const char kTaken[] = "const notes = document.getElementById('notes').value.trim();";
    static const char kLimit[] = "if(new TextEncoder().encode(notes).length > ";
    static const char kPayload[] = "verifiedLevelInches:totalValue,notes:notes};";
    static const char kSent[] = "fetch('/api/calibration',{method:'POST',";
    const size_t taken = page.find(kTaken);
    CHECK(taken != std::string::npos);
    CHECK(page.find(kTaken, taken + 1) == std::string::npos);
    const size_t from = taken == std::string::npos ? 0 : taken;
    const size_t limit = page.find(kLimit, from);
    const size_t payload = page.find(kPayload, from);
    const size_t sent = page.find(kSent, from);
    CHECK(limit != std::string::npos);
    CHECK(payload != std::string::npos);
    CHECK(sent != std::string::npos);
    CHECK(taken < limit && limit < payload && payload < sent);
    if (limit != std::string::npos) {
      CHECK(atoi(page.c_str() + limit + strlen(kLimit)) == CALIBRATION_NOTES_MAX);
      const size_t close = page.find('}', limit);
      CHECK(close != std::string::npos);
      if (close != std::string::npos) {
        const std::string refusal = page.substr(limit, close + 1 - limit);
        CHECK(refusal.find("){showToast('") != std::string::npos);
        CHECK(refusal.size() > strlen(",true);return;}") &&
              refusal.compare(refusal.size() - strlen(",true);return;}"),
                              strlen(",true);return;}"), ",true);return;}") == 0);
      }
    }
  }

  // Each reader of the log reads a line into a buffer of at least the writer's room.
  static const char *const kReaders[] = {"recalculateCalibration", "handleCalibrationGet",
                                         "handleCalibrationDelete"};
  for (size_t i = 0; i < COUNT_OF(kReaders); ++i) {
    const std::string body = functionBody(sketch, kReaders[i]);
    CHECK(!body.empty());
    CHECK(body.find("calibration_log.txt") != std::string::npos);
    size_t buffers = 0;
    for (size_t at = body.find("char lineBuffer["); at != std::string::npos;
         at = body.find("char lineBuffer[", at + 1)) {
      ++buffers;
      CHECK(atoi(body.c_str() + at + strlen("char lineBuffer[")) >= CALIBRATION_LOG_LINE_MAX);
    }
    CHECK(buffers >= 1);
    CHECK(body.find("fgets(lineBuffer, sizeof(lineBuffer), file)") != std::string::npos);
  }
}

int main(int argc, char **argv) {
  const char *sketch = argc > 1 ? argv[1] : SERVER_SKETCH;
  testNotesOneLine();
  testFormatEntry();
  testLogReadBack();
  testRequestNotes();
  testRequestTime();
  testSketch(sketch);
  printf("calibration_log: %lu checks, %lu failed\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
