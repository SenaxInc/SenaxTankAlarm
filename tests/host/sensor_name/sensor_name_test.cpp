// Host tests for TankAlarm-112025-Server-BluesOpta/TankAlarm_SensorName.h: how the server names a
// sensor in SMS and email text (site + label, "#N" only for a Display Number, never the internal
// sensorIndex), how it keeps a sensor's Display Number ("un") in step with the client, and the
// sketch text that uses both (alarm, reminder, snooze and unload texts, the daily email's "#N"
// and the dashboard's Latest line).
//
//   make -C tests/host/sensor_name test

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "TankAlarm_SensorName.h"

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

#define CHECK_STR(actual, expected)                                                    \
  do {                                                                                 \
    ++gChecks;                                                                         \
    if (strcmp((actual), (expected)) != 0) {                                           \
      ++gFailures;                                                                     \
      printf("FAIL %s:%d: got \"%s\", want \"%s\"\n", __FILE__, __LINE__, (actual),   \
             (expected));                                                              \
    }                                                                                  \
  } while (0)

// The sketch builds each tail with snprintf into char tail[160]. This wrapper does the same
// without the compiler's truncation analysis (the max-length cases truncate on purpose).
#ifdef __GNUC__
__attribute__((format(printf, 3, 4)))
#endif
static int tailf(char *out, size_t outLen, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int w = vsnprintf(out, outLen, fmt, ap);
  va_end(ap);
  return w;
}

// True when s is well-formed UTF-8 (lead bytes followed by the right number of continuation
// bytes; no stray continuation bytes; no truncated sequence at the end).
static bool validUtf8(const char *s) {
  const unsigned char *p = (const unsigned char *)s;
  while (*p != 0) {
    unsigned need;
    if (*p < 0x80) {
      need = 0;
    } else if ((*p & 0xE0) == 0xC0) {
      need = 1;
    } else if ((*p & 0xF0) == 0xE0) {
      need = 2;
    } else if ((*p & 0xF8) == 0xF0) {
      need = 3;
    } else {
      return false;
    }
    ++p;
    for (unsigned i = 0; i < need; ++i, ++p) {
      if ((*p & 0xC0) != 0x80) {
        return false;  // also catches the terminating NUL mid-sequence
      }
    }
  }
  return true;
}

static void testNoteDisplayNumber() {
  CHECK(noteDisplayNumber(true, 5, true, 0) == 5);      // set
  CHECK(noteDisplayNumber(true, 0, true, 5) == 0);      // explicit 0 clears
  CHECK(noteDisplayNumber(false, 0, true, 5) == 0);     // telemetry/daily without "un": cleared on the client
  CHECK(noteDisplayNumber(false, 0, false, 5) == 5);    // a note that need not carry "un" keeps it
  CHECK(noteDisplayNumber(true, 300, true, 5) == 5);    // out of range: not a Display Number
  CHECK(noteDisplayNumber(true, -1, true, 5) == 5);
  CHECK(noteDisplayNumber(true, 255, true, 5) == 255);  // range ends
  CHECK(noteDisplayNumber(true, 256, true, 5) == 5);
  CHECK(noteDisplayNumber(true, 1, false, 0) == 1);     // present "un" wins on any note
  CHECK(noteDisplayNumber(true, 7, true, 7) == 7);      // unchanged
  CHECK(noteDisplayNumber(false, 0, true, 0) == 0);
  CHECK(noteDisplayNumber(true, INT32_MIN, true, 9) == 9);
  CHECK(noteDisplayNumber(true, INT32_MAX, true, 9) == 9);

  // Which notes say what the number is
  CHECK(noteTellsDisplayNumber(true, 0, false) && noteTellsDisplayNumber(true, 255, false));
  CHECK(!noteTellsDisplayNumber(true, 256, true) && !noteTellsDisplayNumber(true, -1, true));
  CHECK(noteTellsDisplayNumber(false, 0, true) && !noteTellsDisplayNumber(false, 0, false));
}

// P326 (Copilot 4105954637): a note's k is a sensor number 1-255 or the note names no sensor.
// as<uint8_t>() turned 256 into 0 (a phantom sensor-0 record), and `a["k"] | 0` wrapped 257 and
// -255 to sensor 1 in the daily alarms[] reconcile.
static void testNoteSensorNumber() {
  CHECK(noteSensorNumber(true, 1) == 1);  // range ends
  CHECK(noteSensorNumber(true, 255) == 255);
  CHECK(noteSensorNumber(true, 7) == 7);
  CHECK(noteSensorNumber(true, 0) == 0);
  CHECK(noteSensorNumber(true, 256) == 0);
  CHECK(noteSensorNumber(true, 257) == 0);
  CHECK(noteSensorNumber(true, 511) == 0);
  CHECK(noteSensorNumber(true, 65537) == 0);
  CHECK(noteSensorNumber(true, -1) == 0);
  CHECK(noteSensorNumber(true, -255) == 0);
  CHECK(noteSensorNumber(true, INT32_MIN) == 0);
  CHECK(noteSensorNumber(true, INT32_MAX) == 0);
  CHECK(noteSensorNumber(false, 1) == 0);  // missing or not an integer (1.0, "1", true, null)
  CHECK(noteSensorNumber(false, 0) == 0);
}

static void testUtf8FitLen() {
  CHECK(utf8FitLen(nullptr, 10) == 0);
  CHECK(utf8FitLen("", 10) == 0);
  CHECK(utf8FitLen("abc", 10) == 3);
  CHECK(utf8FitLen("abc", 3) == 3);
  CHECK(utf8FitLen("abc", 2) == 2);
  CHECK(utf8FitLen("abc", 0) == 0);
  // "a" + e-acute (C3 A9) + "b": a cut after 2 bytes would split the e-acute.
  static const char kAcute[] = "a\xC3\xA9" "b";
  CHECK(utf8FitLen(kAcute, 1) == 1);
  CHECK(utf8FitLen(kAcute, 2) == 1);
  CHECK(utf8FitLen(kAcute, 3) == 3);
  CHECK(utf8FitLen(kAcute, 4) == 4);
  // Euro sign (E2 82 AC), 3 bytes, and a 4-byte emoji (F0 9F 9B A2).
  static const char kEuro[] = "\xE2\x82\xAC\xE2\x82\xAC";
  CHECK(utf8FitLen(kEuro, 2) == 0);
  CHECK(utf8FitLen(kEuro, 3) == 3);
  CHECK(utf8FitLen(kEuro, 5) == 3);
  CHECK(utf8FitLen(kEuro, 6) == 6);
  static const char kEmoji[] = "x\xF0\x9F\x9B\xA2y";
  CHECK(utf8FitLen(kEmoji, 1) == 1);
  CHECK(utf8FitLen(kEmoji, 4) == 1);
  CHECK(utf8FitLen(kEmoji, 5) == 5);
  CHECK(utf8FitLen(kEmoji, 100) == 6);
  // A string that fits whole is kept whole, even when it ends mid-character (utf8CompleteLen
  // handles that).
  CHECK(utf8FitLen("ab\xC3", 10) == 3);
}

static void testUtf8CompleteLen() {
  CHECK(utf8CompleteLen(nullptr, 3) == 0);
  CHECK(utf8CompleteLen("", 0) == 0);
  CHECK(utf8CompleteLen("abc", 3) == 3);
  CHECK(utf8CompleteLen("abc", 2) == 2);
  // Complete sequences are kept.
  CHECK(utf8CompleteLen("ab\xC3\xA9", 4) == 4);
  CHECK(utf8CompleteLen("\xE2\x82\xAC", 3) == 3);
  CHECK(utf8CompleteLen("x\xF0\x9F\x98\x80", 5) == 5);
  // An incomplete sequence at the end is dropped: a lone C3, E2 82 and F0 9F 98 (also as a
  // prefix of a longer string, since only s[0..n) is read).
  CHECK(utf8CompleteLen("ab\xC3", 3) == 2);
  CHECK(utf8CompleteLen("ab\xC3\xA9", 3) == 2);
  CHECK(utf8CompleteLen("\xC3", 1) == 0);
  CHECK(utf8CompleteLen("x\xE2", 2) == 1);
  CHECK(utf8CompleteLen("x\xE2\x82", 3) == 1);
  CHECK(utf8CompleteLen("\xE2\x82", 2) == 0);
  CHECK(utf8CompleteLen("x\xF0", 2) == 1);
  CHECK(utf8CompleteLen("x\xF0\x9F", 3) == 1);
  CHECK(utf8CompleteLen("x\xF0\x9F\x98", 4) == 1);
  CHECK(utf8CompleteLen("\xC3\xA9\xE2\x82", 4) == 2);  // only the last, incomplete one goes
  // Malformed bytes that are not an incomplete tail are left alone.
  CHECK(utf8CompleteLen("\x80\x80", 2) == 2);          // continuation bytes with no lead
  CHECK(utf8CompleteLen("a\x80", 2) == 2);             // a stray continuation after ASCII
  CHECK(utf8CompleteLen("\xC3\xA9\x80", 3) == 3);      // an extra continuation byte
  CHECK(utf8CompleteLen("a\x80\x80\x80\x80", 5) == 5); // more than 3 continuation bytes
  CHECK(utf8CompleteLen("a\xFF", 2) == 2);             // not a lead byte
}

// utf8CompleteCopy: the daily email's site and label (P326 review round 5).
static void checkCopy(const char *s, size_t outLen, const char *expected, int line) {
  char out[40];
  memset(out, 'Z', sizeof(out));
  const size_t n = utf8CompleteCopy(out, outLen, s);
  ++gChecks;
  if (strcmp(out, expected) != 0 || n != strlen(expected)) {
    ++gFailures;
    printf("FAIL line %d: utf8CompleteCopy(%u, \"%s\") = \"%s\" (%u), want \"%s\"\n", line,
           (unsigned)outLen, s ? s : "(null)", out, (unsigned)n, expected);
  }
  CHECK(out[outLen] == 'Z');  // nothing written past outLen
  CHECK(validUtf8(out));
}
#define COPY(s, outLen, expected) checkCopy(s, outLen, expected, __LINE__)

static void testUtf8CompleteCopy() {
  char out[4] = {'Z', 'Z', 'Z', 'Z'};
  CHECK(utf8CompleteCopy(out, 0, "abc") == 0 && out[0] == 'Z');  // outLen 0 writes nothing
  CHECK(utf8CompleteCopy(nullptr, 4, "abc") == 0);
  COPY(nullptr, 8, "");
  COPY("", 8, "");
  COPY("abc", 1, "");
  COPY("Wellhead", 24, "Wellhead");
  // Blanks are kept (the email routes trim), complete characters are kept.
  COPY(" Tank 1 ", 24, " Tank 1 ");
  COPY("Caf\xC3\xA9", 24, "Caf\xC3\xA9");
  COPY("Well \xF0\x9F\x98\x80", 24, "Well \xF0\x9F\x98\x80");
  // A stored value that ends mid-character loses the partial character: a lone C3, E2 82 and
  // F0 9F 98.
  COPY("Wellhead\xC3", 24, "Wellhead");
  COPY("Wellhead\xE2\x82", 24, "Wellhead");
  COPY("Wellhead\xF0\x9F\x98", 24, "Wellhead");
  COPY("Tank \xC3", 24, "Tank ");
  COPY("\xE2\x82", 24, "");
  // Too long for out: cut at a character boundary, never inside one.
  COPY("ab\xC3\xA9", 4, "ab");
  COPY("ab\xC3\xA9", 5, "ab\xC3\xA9");
  COPY("x\xF0\x9F\x98\x80y", 5, "x");
  // The record sizes the daily email copies into (site[32], label[24]): a 23-byte label that
  // ends in a lone lead byte, and a 31-byte site cut inside a 3-byte character.
  COPY("ABCDEFGHIJKLMNOPQRSTUV\xC3", 24, "ABCDEFGHIJKLMNOPQRSTUV");
  COPY("ABCDEFGHIJKLMNOPQRSTUVWXYZ012\xE2\x82", 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZ012");
  COPY("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123\xE2\x82\xAC", 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123");
}

static void checkName(const char *site, const char *label, uint8_t un, size_t outLen,
                      const char *expected, int line) {
  char out[80];
  memset(out, 'Z', sizeof(out));
  const size_t n = formatSensorName(out, outLen, site, label, un);
  ++gChecks;
  if (strcmp(out, expected) != 0 || n != strlen(expected)) {
    ++gFailures;
    printf("FAIL line %d: formatSensorName(\"%s\", \"%s\", %u, %u) = \"%s\" (%u), want \"%s\"\n", line,
           site ? site : "(null)", label ? label : "(null)", (unsigned)un, (unsigned)outLen, out,
           (unsigned)n, expected);
  }
  CHECK(n < outLen);
  CHECK(out[outLen - 1] == '\0' || strlen(out) < outLen);
  if (outLen < sizeof(out)) {
    CHECK(out[outLen] == 'Z');  // nothing written past outLen
  }
  CHECK(validUtf8(out));
}
#define NAME(site, label, un, outLen, expected) checkName(site, label, un, outLen, expected, __LINE__)

static void testFormatSensorName() {
  // The owner's examples.
  NAME("Silas Cox", "Wellhead", 0, 64, "Silas Cox Wellhead");
  NAME("Silas Cox", "Wellhead", 7, 64, "Silas Cox Wellhead #7");
  NAME("Silas Cox", "Wellhead", 255, 64, "Silas Cox Wellhead #255");
  NAME("Silas", "", 0, 64, "Silas");
  NAME("", "Cox Wellhead", 0, 64, "Cox Wellhead");
  NAME("", "Cox Wellhead", 4, 64, "Cox Wellhead #4");
  NAME("", "", 0, 64, "Sensor");
  NAME("", "", 3, 64, "Sensor #3");
  NAME(nullptr, nullptr, 0, 64, "Sensor");
  NAME(nullptr, "Wellhead", 0, 64, "Wellhead");
  NAME("Silas", nullptr, 2, 64, "Silas #2");
  // Trailing spaces trimmed; an all-space part is empty.
  NAME("Silas Cox  ", "Wellhead ", 0, 64, "Silas Cox Wellhead");
  NAME("   ", "Wellhead", 0, 64, "Wellhead");
  NAME("   ", "   ", 1, 64, "Sensor #1");
  // CR-8: leading spaces and tabs are trimmed too, and a tab counts as a space. (Only those two:
  // the email routes' trim() and $trim also strip other whitespace; see TRIMMING in the header.)
  NAME(" Silas Cox", "Wellhead", 0, 64, "Silas Cox Wellhead");
  NAME("Silas Cox", "  Wellhead", 7, 64, "Silas Cox Wellhead #7");
  NAME("  Silas Cox  ", "  Wellhead  ", 0, 64, "Silas Cox Wellhead");
  NAME("\tSilas Cox\t", "\t Wellhead \t", 3, 64, "Silas Cox Wellhead #3");
  NAME("Silas\tCox", "Well\thead", 0, 64, "Silas\tCox Well\thead");  // inner tabs are kept
  NAME("\t", " \t ", 0, 64, "Sensor");                              // blanks only: empty
  NAME(" \t", "Wellhead", 2, 64, "Wellhead #2");
  // Leading blanks do not use up the 23-byte cap: 3 blanks + a 23-byte site keeps all 23.
  NAME(" \t ABCDEFGHIJKLMNOPQRSTUVW", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTUVW");
  NAME("\tABCDEFGHIJKLMNOPQRSTUVWXYZ01234", "Pump", 9, 64, "ABCDEFGHIJKLMNOPQRSTUVW Pump #9");
  // The cap lands after a tab: trimmed like a space.
  NAME("ABCDEFGHIJKLMNOPQRSTUV\tWXYZ", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTUV");
  // Shortening to fit outLen works from the trimmed parts.
  NAME("  Silas Cox", "\tWellhead", 7, 21, "Silas Cox Wellhea #7");
  NAME(" Silas", "  Cox Wellhead", 7, 8, "Sila #7");
  // Each part capped at 23 bytes: a 31-byte site is cut to 23.
  NAME("ABCDEFGHIJKLMNOPQRSTUVWXYZ01234", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTUVW");
  NAME("ABCDEFGHIJKLMNOPQRSTUVWXYZ01234", "Pump", 9, 64, "ABCDEFGHIJKLMNOPQRSTUVW Pump #9");
  // The cap lands after a trailing space: trimmed.
  NAME("ABCDEFGHIJKLMNOPQRSTUV WXYZ", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTUV");
  // A 2-byte character straddling the 23-byte cap is left out whole: 22 ASCII + e-acute.
  NAME("ABCDEFGHIJKLMNOPQRSTUV\xC3\xA9", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTUV");
  NAME("", "ABCDEFGHIJKLMNOPQRSTUV\xC3\xA9X", 0, 64, "ABCDEFGHIJKLMNOPQRSTUV");
  NAME("ABCDEFGHIJKLMNOPQRSTU\xC3\xA9", "", 0, 64, "ABCDEFGHIJKLMNOPQRSTU\xC3\xA9");  // exactly 23
  // Shortening to fit outLen: the label first, then the site; the number stays whole.
  NAME("Silas Cox", "Wellhead", 7, 22, "Silas Cox Wellhead #7");  // exactly fits (21 bytes)
  NAME("Silas Cox", "Wellhead", 7, 21, "Silas Cox Wellhea #7");
  NAME("Silas Cox", "Wellhead", 7, 13, "Silas Cox #7");            // no room for " W": label dropped
  NAME("Silas Cox", "Wellhead", 7, 15, "Silas Cox W #7");
  NAME("Silas", "Cox Wellhead", 7, 8, "Sila #7");
  NAME("Silas", "Cox Wellhead", 7, 4, "#7");
  NAME("Silas", "Cox Wellhead", 7, 3, "");
  NAME("Silas", "Cox Wellhead", 7, 1, "");
  NAME("Silas", "Cox Wellhead", 0, 4, "Sil");
  NAME("Silas", "Cox Wellhead", 0, 11, "Silas Cox");     // "Silas Cox " trimmed
  NAME("Silas", "Cox Wellhead", 255, 6, "#255");
  NAME("Silas", "Cox Wellhead", 255, 5, "");
  NAME("", "", 3, 5, "S #3");                            // "Sensor" fallback shortened like a site
  NAME("", "", 3, 6, "Se #3");
  NAME("", "", 3, 7, "Sen #3");
  NAME("Silas Cox", "", 0, 7, "Silas");                  // "Silas " trimmed
  // A cut inside a 2-byte character drops the whole character.
  NAME("Caf\xC3\xA9", "Tank", 0, 5, "Caf");
  NAME("Caf\xC3\xA9", "Tank", 0, 6, "Caf\xC3\xA9");
  NAME("Site", "\xC3\xA9\xC3\xA9", 0, 8, "Site \xC3\xA9");
  NAME("Site", "\xC3\xA9\xC3\xA9", 0, 7, "Site");         // "Site " + half a character -> "Site"
  // A part stored cut mid-character (the client strlcpy's a 23-byte name by bytes) loses the
  // partial character, with and without a Display Number: a lone C3, E2 82 and F0 9F 98.
  NAME("Silas Cox", "ABCDEFGHIJKLMNOPQRSTUV\xC3", 0, 64, "Silas Cox ABCDEFGHIJKLMNOPQRSTUV");
  NAME("Silas Cox", "ABCDEFGHIJKLMNOPQRSTUV\xC3", 7, 64, "Silas Cox ABCDEFGHIJKLMNOPQRSTUV #7");
  NAME("Silas Cox", "Price ABCDEFGHIJKLMNO\xE2\x82", 0, 64, "Silas Cox Price ABCDEFGHIJKLMNO");
  NAME("Silas Cox", "Price ABCDEFGHIJKLMNO\xE2\x82", 12, 64, "Silas Cox Price ABCDEFGHIJKLMNO #12");
  NAME("Silas Cox", "Wellhead\xF0\x9F\x98", 0, 64, "Silas Cox Wellhead");
  NAME("Silas Cox", "Wellhead\xF0\x9F\x98", 255, 64, "Silas Cox Wellhead #255");
  // The same on the site, and a blank exposed by the drop is trimmed too.
  NAME("Caf\xC3", "Tank", 0, 64, "Caf Tank");
  NAME("Caf\xC3", "Tank", 3, 64, "Caf Tank #3");
  NAME("Silas Cox", "Tank \xE2\x82", 0, 64, "Silas Cox Tank");
  NAME("Silas Cox", "Tank \xF0\x9F\x98", 4, 64, "Silas Cox Tank #4");
  // A part that was only a partial character is blank.
  NAME("Silas Cox", "\xC3", 0, 64, "Silas Cox");
  NAME("Silas Cox", "\xE2\x82", 7, 64, "Silas Cox #7");
  NAME("\xF0\x9F\x98", "\xC3", 0, 64, "Sensor");
  NAME("\xF0\x9F\x98", "\xC3", 2, 64, "Sensor #2");
  // Shortening to fit still works from the completed part.
  NAME("Silas Cox", "Wellhead\xC3", 7, 21, "Silas Cox Wellhea #7");
  NAME("Silas Cox", "Wellhead\xC3", 7, 22, "Silas Cox Wellhead #7");

  // outLen 0 writes nothing; null out is safe.
  char guard[4] = {'Q', 'Q', 'Q', 'Q'};
  CHECK(formatSensorName(guard, 0, "Silas", "Cox", 7) == 0);
  CHECK(guard[0] == 'Q');
  CHECK(formatSensorName(nullptr, 10, "Silas", "Cox", 7) == 0);

  // Every size from 1 to 64 for a few inputs: bounded, NUL-terminated, valid UTF-8, and a
  // number is either whole or absent.
  static const char *const kSites[] = {"Silas Cox", "", "Caf\xC3\xA9 \xE2\x82\xAC Station Longname X", "   ",
                                        " \t Silas Cox \t"};
  static const char *const kLabels[] = {"Wellhead", "", "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9 Tank",
                                         "ABCDEFGHIJKLMNOPQRSTUV\xC3", "Tank \xE2\x82", "Wellhead\xF0\x9F\x98"};
  static const uint8_t kNums[] = {0, 7, 255};
  for (size_t si = 0; si < sizeof(kSites) / sizeof(kSites[0]); ++si) {
    for (size_t li = 0; li < sizeof(kLabels) / sizeof(kLabels[0]); ++li) {
      for (size_t ni = 0; ni < sizeof(kNums) / sizeof(kNums[0]); ++ni) {
        for (size_t outLen = 1; outLen <= 64; ++outLen) {
          char out[65];
          memset(out, 'Z', sizeof(out));
          const size_t n = formatSensorName(out, outLen, kSites[si], kLabels[li], kNums[ni]);
          CHECK(n < outLen && out[n] == '\0' && strlen(out) == n);
          CHECK(out[outLen] == 'Z');
          CHECK(validUtf8(out));
          CHECK(n == 0 || (out[n - 1] != ' ' && out[n - 1] != '\t'));
          CHECK(n == 0 || (out[0] != ' ' && out[0] != '\t'));  // CR-8: no leading blank
          if (kNums[ni] == 0) {
            CHECK(strchr(out, '#') == nullptr);
          } else if (n > 0) {
            char want[8];
            snprintf(want, sizeof(want), "#%u", (unsigned)kNums[ni]);
            const size_t wl = strlen(want);
            CHECK(n >= wl && strcmp(out + n - wl, want) == 0);
          }
        }
      }
    }
  }
}

static void testComposeSensorText() {
  char msg[160];
  char tail[160];

  // The owner's analog alarm example, with and without a Display Number.
  tailf(tail, sizeof(tail), " %s alarm %.1f %s", "high", 34.4f, "in");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead", 0, tail));
  CHECK_STR(msg, "Silas Cox Wellhead high alarm 34.4 in");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead", 7, tail));
  CHECK_STR(msg, "Silas Cox Wellhead #7 high alarm 34.4 in");
  // A site-only record (the field fleet before labels): no "sensor 1".
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "", 0, tail));
  CHECK_STR(msg, "Silas Cox high alarm 34.4 in");

  // Each call site's text (tails built with the sketch's format strings, pinned below).
  tailf(tail, sizeof(tail), " Relay safety timeout - relay forced OFF");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Pump Relay", 2, tail));
  CHECK_STR(msg, "Silas Cox Pump Relay #2 Relay safety timeout - relay forced OFF");
  tailf(tail, sizeof(tail), " Float Switch %s", "ACTIVATED");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "High Float", 0, tail));
  CHECK_STR(msg, "Silas Cox High Float Float Switch ACTIVATED");
  tailf(tail, sizeof(tail), " Float Switch clear (%s)", "OFF");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "High Float", 3, tail));
  CHECK_STR(msg, "Silas Cox High Float #3 Float Switch clear (OFF)");
  tailf(tail, sizeof(tail), " still in %s alarm (%.1f %s)", "high", 34.4f, "in");
  CHECK(composeSensorText(msg, sizeof(msg), "REMINDER: ", "Silas Cox", "Wellhead", 0, tail));
  CHECK_STR(msg, "REMINDER: Silas Cox Wellhead still in high alarm (34.4 in)");
  tailf(tail, sizeof(tail), " still in %s alarm (%s)", "triggered", "ON");
  CHECK(composeSensorText(msg, sizeof(msg), "REMINDER: ", "Silas Cox", "High Float", 3, tail));
  CHECK_STR(msg, "REMINDER: Silas Cox High Float #3 still in triggered alarm (ON)");
  tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "paused", "Jim",
        "high", 34.4f, "in", " Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  CHECK(composeSensorText(msg, sizeof(msg), "SNOOZED: ", "Silas Cox", "Wellhead", 0, tail));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead reminders paused by Jim. Still in high alarm (34.4 in). "
                 "Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%s).%s", "active again", "dashboard",
        "triggered", "ON", "");
  CHECK(composeSensorText(msg, sizeof(msg), "RESUMED: ", "Silas Cox", "High Float", 3, tail));
  CHECK_STR(msg, "RESUMED: Silas Cox High Float #3 reminders active again by dashboard. Still in triggered alarm (ON).");
  tailf(tail, sizeof(tail), " unloaded: %.1f %s delivered (peak %.1f, now %.1f)", 85.5f, "in", 90.0f, 4.5f);
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead", 0, tail));
  CHECK_STR(msg, "Silas Cox Wellhead unloaded: 85.5 in delivered (peak 90.0, now 4.5)");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead", 7, tail));
  CHECK_STR(msg, "Silas Cox Wellhead #7 unloaded: 85.5 in delivered (peak 90.0, now 4.5)");

  // A label the client stored cut mid-character (the 24-byte "Nord-Est Ouest Station" + e-acute
  // cut to 23 by strlcpy, leaving a lone C3) never reaches a text as a broken character, with or
  // without a Display Number.
  tailf(tail, sizeof(tail), " %s alarm %.1f %s", "high", 34.4f, "in");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Reservoir", "Nord-Est Ouest Station\xC3", 0, tail));
  CHECK_STR(msg, "Silas Reservoir Nord-Est Ouest Station high alarm 34.4 in");
  CHECK(validUtf8(msg));
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Reservoir", "Nord-Est Ouest Station\xC3", 7, tail));
  CHECK_STR(msg, "Silas Reservoir Nord-Est Ouest Station #7 high alarm 34.4 in");
  CHECK(validUtf8(msg));
  CHECK(composeSensorText(msg, sizeof(msg), "REMINDER: ", "Silas Cox", "Tank Price ABCDEFGHI\xE2\x82", 0, tail));
  CHECK_STR(msg, "REMINDER: Silas Cox Tank Price ABCDEFGHI high alarm 34.4 in");
  CHECK(composeSensorText(msg, sizeof(msg), "REMINDER: ", "Silas Cox", "Tank Price ABCDEFGHI\xE2\x82", 5, tail));
  CHECK_STR(msg, "REMINDER: Silas Cox Tank Price ABCDEFGHI #5 high alarm 34.4 in");
  tailf(tail, sizeof(tail), " unloaded: %.1f %s delivered (peak %.1f, now %.1f)", 85.5f, "in", 90.0f, 4.5f);
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead Smile\xF0\x9F\x98", 0, tail));
  CHECK_STR(msg, "Silas Cox Wellhead Smile unloaded: 85.5 in delivered (peak 90.0, now 4.5)");
  CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "Wellhead Smile\xF0\x9F\x98", 9, tail));
  CHECK_STR(msg, "Silas Cox Wellhead Smile #9 unloaded: 85.5 in delivered (peak 90.0, now 4.5)");
  CHECK(validUtf8(msg));

  // Max-length cases: 23-byte site, 23-byte label (both longer in the record), Display Number
  // 255, the longest alarm type/unit/who and a wide reading. strlen <= 159 and the reading is
  // kept.
  static const char kSite[] = "SSSSSSSSSSSSSSSSSSSSSSSxxxxxxxx";   // 31 bytes, capped at 23
  static const char kLabel[] = "LLLLLLLLLLLLLLLLLLLLLLL";          // 23 bytes (char label[24])
  static const char kType[] = "TTTTTTTTTTTTTTTTTTTTTTT";           // char alarmType[24]
  static const char kUnit[] = "gallons";                           // char measurementUnit[8]
  static const char kWho[] = "WWWWWWWWWWWWWWWWWWWWWWW";            // char who[24]
  const float kValue = -99999.9f;
  struct Case {
    const char *prefix;
    const char *reading;  // must survive in the text
  };
  char reading[48];
  tailf(reading, sizeof(reading), "%.1f %s", kValue, kUnit);
  for (int which = 0; which < 9; ++which) {
    Case c = {"", reading};
    switch (which) {
      case 0: tailf(tail, sizeof(tail), " Relay safety timeout - relay forced OFF"); c.reading = "forced OFF"; break;
      case 1: tailf(tail, sizeof(tail), " Float Switch %s", "NOT ACTIVATED"); c.reading = "NOT ACTIVATED"; break;
      case 2: tailf(tail, sizeof(tail), " Float Switch clear (%s)", "OFF"); c.reading = "(OFF)"; break;
      case 3: tailf(tail, sizeof(tail), " %s alarm %.1f %s", kType, kValue, kUnit); break;
      case 4:
        c.prefix = "REMINDER: ";
        tailf(tail, sizeof(tail), " still in %s alarm (%s)", kType, "OFF");
        c.reading = "(OFF)";
        break;
      case 5:
        c.prefix = "REMINDER: ";
        tailf(tail, sizeof(tail), " still in %s alarm (%.1f %s)", kType, kValue, kUnit);
        break;
      case 6:
        c.prefix = "SNOOZED: ";
        tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%s).%s", "paused", kWho, kType, "OFF",
              " Auto-resumes on recovery; reply UNSNOOZE to resume now.");
        c.reading = "alarm (OFF).";
        break;
      case 7:
        c.prefix = "SNOOZED: ";
        tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "paused", kWho, kType,
              kValue, kUnit, " Auto-resumes on recovery; reply UNSNOOZE to resume now.");
        break;
      default:
        tailf(tail, sizeof(tail), " unloaded: %.1f %s delivered (peak %.1f, now %.1f)", kValue, kUnit, kValue,
              kValue);
        break;
    }
    memset(msg, 'Z', sizeof(msg));
    composeSensorText(msg, sizeof(msg), c.prefix, kSite, kLabel, 255, tail);
    ++gChecks;
    if (!(strlen(msg) <= 159 && strstr(msg, c.reading) != nullptr && validUtf8(msg) &&
          strncmp(msg, c.prefix, strlen(c.prefix)) == 0)) {
      ++gFailures;
      printf("FAIL max-length case %d: \"%s\"\n", which, msg);
    }
    // The name keeps at least 16 bytes: 11 of the site and " #255".
    CHECK(strncmp(msg + strlen(c.prefix), "SSSSSSSSSSS", 11) == 0);
    CHECK(strstr(msg, " #255 ") != nullptr);
  }
  // With realistic values the whole max-name text fits in 160: 23+1+23+5 bytes of name.
  tailf(tail, sizeof(tail), " %s alarm %.1f %s", "high", 34.4f, "in");
  CHECK(composeSensorText(msg, sizeof(msg), "", kSite, kLabel, 255, tail));
  CHECK_STR(msg, "SSSSSSSSSSSSSSSSSSSSSSS LLLLLLLLLLLLLLLLLLLLLLL #255 high alarm 34.4 in");
  // So do the relay-timeout, float, reminder, unload and RESUMED texts.
  static const char kMaxName[] = "SSSSSSSSSSSSSSSSSSSSSSS LLLLLLLLLLLLLLLLLLLLLLL #255";  // 52 bytes
  for (int which = 0; which < 6; ++which) {
    const char *prefix = "";
    switch (which) {
      case 0: tailf(tail, sizeof(tail), " Relay safety timeout - relay forced OFF"); break;
      case 1: tailf(tail, sizeof(tail), " Float Switch %s", "NOT ACTIVATED"); break;
      case 2: tailf(tail, sizeof(tail), " Float Switch clear (%s)", "OFF"); break;
      case 3:
        prefix = "REMINDER: ";
        tailf(tail, sizeof(tail), " still in %s alarm (%.1f %s)", "high", 34.4f, "in");
        break;
      case 4:
        prefix = "RESUMED: ";
        tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "active again", "SMS reply",
              "high", 34.4f, "in", "");
        break;
      default:
        tailf(tail, sizeof(tail), " unloaded: %.1f %s delivered (peak %.1f, now %.1f)", 85.5f, "in", 90.0f, 4.5f);
        break;
    }
    CHECK(composeSensorText(msg, sizeof(msg), prefix, kSite, kLabel, 255, tail));
    CHECK(strncmp(msg + strlen(prefix), kMaxName, strlen(kMaxName)) == 0 &&
          strcmp(msg + strlen(prefix) + strlen(kMaxName), tail) == 0);
  }
  // A SNOOZED notice carries the auto-resume sentence: its tail is 112 bytes with who "Jim",
  // 118 with "SMS reply" or "dashboard" and 132 with a 23-byte contact name, which leaves 38,
  // 32 or 18 bytes for the name. The tail stays whole; the label is shortened first.
  static const char kAutoResume[] = " Auto-resumes on recovery; reply UNSNOOZE to resume now.";
  tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "paused", "Jim", "high", 34.4f,
        "in", kAutoResume);
  CHECK(strlen(tail) == 112);
  CHECK(composeSensorText(msg, sizeof(msg), "SNOOZED: ", kSite, kLabel, 255, tail));
  CHECK_STR(msg, "SNOOZED: SSSSSSSSSSSSSSSSSSSSSSS LLLLLLLLL #255 reminders paused by Jim. Still in high alarm "
                 "(34.4 in). Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "paused", "SMS reply", "high",
        34.4f, "in", kAutoResume);
  CHECK(strlen(tail) == 118);
  CHECK(composeSensorText(msg, sizeof(msg), "SNOOZED: ", kSite, kLabel, 255, tail));
  CHECK_STR(msg, "SNOOZED: SSSSSSSSSSSSSSSSSSSSSSS LLL #255 reminders paused by SMS reply. Still in high alarm "
                 "(34.4 in). Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  static const char kWho23[] = "Dashboard user name xyz";  // 23 bytes (char who[24])
  tailf(tail, sizeof(tail), " reminders %s by %s. Still in %s alarm (%.1f %s).%s", "paused", kWho23, "high", 34.4f,
        "in", kAutoResume);
  CHECK(strlen(tail) == 132);
  // Today's field name without a Display Number (18 bytes) still fits whole ...
  CHECK(composeSensorText(msg, sizeof(msg), "SNOOZED: ", "Silas Cox", "Wellhead", 0, tail));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead reminders paused by Dashboard user name xyz. Still in high alarm "
                 "(34.4 in). Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  // ... and with Display Number 7 (21 bytes) the label loses 3 bytes.
  CHECK(composeSensorText(msg, sizeof(msg), "SNOOZED: ", "Silas Cox", "Wellhead", 7, tail));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellh #7 reminders paused by Dashboard user name xyz. Still in high alarm "
                 "(34.4 in). Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  CHECK(strlen(msg) == 159);

  // A long prefix plus a tail longer than outLen: no overflow, NUL-terminated, returns false.
  char small[40];
  memset(small, 'Z', sizeof(small));
  static const char kLongPrefix[] = "PPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPPP";  // 56 bytes
  static const char kLongTail[] =
      " tail tail tail tail tail tail tail tail tail tail tail tail tail tail tail tail tail tail";
  CHECK(!composeSensorText(small, 20, kLongPrefix, "Silas", "Cox", 7, kLongTail));
  CHECK(strlen(small) == 19 && small[19] == '\0' && small[20] == 'Z');
  CHECK(!composeSensorText(small, 30, "REMINDER: ", "Silas", "Cox", 7, kLongTail));
  CHECK(strlen(small) <= 29 && small[30] == 'Z');
  CHECK(strncmp(small, "REMINDER: Silas Cox #7", 22) == 0);  // name keeps its 16 bytes
  CHECK(!composeSensorText(small, 12, "REMINDER: ", "Silas", "Cox", 0, kLongTail));
  CHECK_STR(small, "REMINDER: S");  // only 1 byte left after the prefix: the name gets it
  // With a Display Number that byte cannot hold " #7": no half number, and no name without it.
  CHECK(!composeSensorText(small, 12, "REMINDER: ", "Silas", "Cox", 7, kLongTail));
  CHECK_STR(small, "REMINDER:  ");
  // A tail longer than the whole buffer with no prefix.
  CHECK(!composeSensorText(msg, 40, "", "Silas Cox", "Wellhead", 7, kLongTail));
  CHECK(strlen(msg) == 39);
  CHECK(strncmp(msg, "Silas Cox Wel #7 tail", 21) == 0);  // 16 bytes of room: "Silas Cox Wel #7"
  // Null prefix and tail are empty; outLen 0 and 1.
  CHECK(composeSensorText(msg, sizeof(msg), nullptr, "Silas", "", 0, nullptr));
  CHECK_STR(msg, "Silas");
  small[0] = 'Q';
  CHECK(!composeSensorText(small, 0, "", "Silas", "", 0, " x"));
  CHECK(small[0] == 'Q');
  CHECK(!composeSensorText(small, 1, "", "Silas", "", 0, " x"));
  CHECK(small[0] == '\0');
  CHECK(!composeSensorText(nullptr, 10, "", "Silas", "", 0, " x"));
  // The tail is cut at a UTF-8 boundary.
  // (20 bytes of room: "Site" + 16 bytes of tail would end inside the 8th e-acute.)
  CHECK(!composeSensorText(small, 21, "", "Site", "", 0, " \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"));
  CHECK(validUtf8(small) && strlen(small) == 19);
  CHECK_STR(small, "Site \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
}

static bool endsWith(const char *s, const char *suffix) {
  const size_t n = strlen(s);
  const size_t k = strlen(suffix);
  return n >= k && strcmp(s + n - k, suffix) == 0;
}

// CR-8: broadcastSnoozeChange's SNOOZED/RESUMED text. The long hint when it fits; otherwise the
// short hint, which keeps "Reply UNSNOOZE" whole; when even that does not fit (P326), the text
// without the reading, which always fits.
static void testComposeSnoozeText() {
  char msg[160];
  CHECK(strcmp(SNOOZE_HINT, " Auto-resumes on recovery; reply UNSNOOZE to resume now.") == 0);
  CHECK(strcmp(SNOOZE_HINT_SHORT, " Reply UNSNOOZE to resume.") == 0);

  // Everyday texts are unchanged (the same strings testComposeSensorText pins).
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Silas Cox", "Wellhead", 0, "Jim", "high", "34.4 in"));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead reminders paused by Jim. Still in high alarm (34.4 in). "
                 "Auto-resumes on recovery; reply UNSNOOZE to resume now.");
  CHECK(composeSnoozeText(msg, sizeof(msg), false, "Silas Cox", "High Float", 3, "dashboard", "triggered", "ON"));
  CHECK_STR(msg, "RESUMED: Silas Cox High Float #3 reminders active again by dashboard. Still in triggered alarm (ON).");
  static const char kWho23[] = "Christopher Worthington";  // 23 bytes (char who[24])
  CHECK(strlen(kWho23) == 23);
  // A 23-byte contact name with a short alarm type still fits with the long hint.
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Silas Cox", "Wellhead", 0, kWho23, "high", "34.4 in"));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead reminders paused by Christopher Worthington. Still in high alarm "
                 "(34.4 in). Auto-resumes on recovery; reply UNSNOOZE to resume now.");

  // A 23-byte contact name with not_triggered (a float): the long text would cut the hint, so the
  // short hint is used and the whole text fits.
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Johnson Ranch North", "High Float", 0, kWho23,
                          "not_triggered", "OFF"));
  CHECK_STR(msg, "SNOOZED: Johnson Ranch North High Float reminders paused by Christopher Worthington. Still in "
                 "not_triggered alarm (OFF). Reply UNSNOOZE to resume.");
  // ... and with sensor-fault on an analog sensor, a 28-byte site (capped at 23) and Display Number 7.
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "North Dakota Pump Station 12", "Wellhead", 7, kWho23,
                          "sensor-fault", "0.0 in"));
  CHECK_STR(msg, "SNOOZED: North Dakota Pump Stati Wellhead #7 reminders paused by Christopher Worthington. Still "
                 "in sensor-fault alarm (0.0 in). Reply UNSNOOZE to resume.");
  // The longest fields: 23-byte who and alarm type, a 16-byte reading, a 31-byte site, a 23-byte
  // label and Display Number 255. The short text still fits whole; the name gets 20 bytes.
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "SSSSSSSSSSSSSSSSSSSSSSSxxxxxxxx", "LLLLLLLLLLLLLLLLLLLLLLL", 255,
                          "WWWWWWWWWWWWWWWWWWWWWWW", "TTTTTTTTTTTTTTTTTTTTTTT", "-12345.6 gallons"));
  CHECK_STR(msg, "SNOOZED: SSSSSSSSSSSSSSS #255 reminders paused by WWWWWWWWWWWWWWWWWWWWWWW. Still in "
                 "TTTTTTTTTTTTTTTTTTTTTTT alarm (-12345.6 gallons). Reply UNSNOOZE to resume.");
  CHECK(strlen(msg) == 159);

  // P326: the widest reading broadcastSnoozeChange can build is 47 bytes (char reading[48]:
  // "%.1f %s" of -FLT_MAX is 42 bytes, then a space and a 7-byte unit, cut at 47). With a 23-byte
  // who and alarm type even the short text (161 bytes of tail) does not fit, so the reading is
  // left out and the text still ends with the UNSNOOZE instruction.
  static const char kReading47[] = "-340282346638528859811704183484516925440.0 gall";
  CHECK(strlen(kReading47) == 47);
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "SSSSSSSSSSSSSSSSSSSSSSS", "LLLLLLLLLLLLLLLLLLLLLLL", 255,
                          "WWWWWWWWWWWWWWWWWWWWWWW", "TTTTTTTTTTTTTTTTTTTTTTT", kReading47));
  CHECK_STR(msg, "SNOOZED: SSSSSSSSSSSSSSSSSSSSSSS LLLLLLLLLL #255 reminders paused by "
                 "WWWWWWWWWWWWWWWWWWWWWWW. Still in TTTTTTTTTTTTTTTTTTTTTTT alarm. Reply UNSNOOZE to resume.");
  CHECK(strlen(msg) == 159);
  // ... the same with not_triggered and a 23-byte contact name (the case in the review comment).
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Johnson Ranch North Sta", "High Float Switch North", 255,
                          kWho23, "not_triggered", kReading47));
  CHECK_STR(msg, "SNOOZED: Johnson Ranch North Sta High Float Switch No #255 reminders paused by "
                 "Christopher Worthington. Still in not_triggered alarm. Reply UNSNOOZE to resume.");
  // A who or alarm type longer than any caller passes is capped at 23 bytes (at a UTF-8 boundary)
  // in that last form, so the instruction still fits; null who, type and reading read as empty.
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Silas Cox", "Wellhead", 7,
                          "WWWWWWWWWWWWWWWWWWWWWW\xC3\xA9WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW",
                          "TTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTT", kReading47));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead #7 reminders paused by WWWWWWWWWWWWWWWWWWWWWW. Still in "
                 "TTTTTTTTTTTTTTTTTTTTTTT alarm. Reply UNSNOOZE to resume.");
  // RESUMED has no hint, but its reading is left out the same way rather than cut mid-number.
  CHECK(composeSnoozeText(msg, sizeof(msg), false, "SSSSSSSSSSSSSSSSSSSSSSS", "LLLLLLLLLLLLLLLLLLLLLLL", 255,
                          "WWWWWWWWWWWWWWWWWWWWWWW", "TTTTTTTTTTTTTTTTTTTTTTT", kReading47));
  CHECK_STR(msg, "RESUMED: SSSSSSSSSSSSSSSSSSSSSSS LLLLLLLLLLLLLLLLLLLLLLL #255 reminders active again by "
                 "WWWWWWWWWWWWWWWWWWWWWWW. Still in TTTTTTTTTTTTTTTTTTTTTTT alarm.");
  CHECK(composeSnoozeText(msg, sizeof(msg), true, "Silas Cox", "Wellhead", 0, nullptr, nullptr, nullptr));
  CHECK_STR(msg, "SNOOZED: Silas Cox Wellhead reminders paused by . Still in  alarm (). "
                 "Auto-resumes on recovery; reply UNSNOOZE to resume now.");

  // Every who length 0-23 with each alarm type and reading: the SNOOZED text always fits, ends with
  // one of the two hints (the long one whenever it fits) and keeps "UNSNOOZE"; the reading is left
  // out only when the short text with it does not fit; RESUMED has no hint.
  static const char *const kTypes[] = {"high", "low", "triggered", "not_triggered", "sensor-fault",
                                       "sensor-stuck", "relay_timeout", "TTTTTTTTTTTTTTTTTTTTTTT"};
  static const char *const kReadings[] = {"ON", "OFF", "0.0 in", "34.4 in", "-12345.6 gallons", "-99999.9 gallons",
                                          "nan gallons", "-inf gallons",
                                          "-1000000015047466219876688855040.0 gallons",
                                          "340282346638528859811704183484516925440.0 gallo", kReading47};
  static const char *const kSitesS[] = {"Silas Cox", "Johnson Ranch North", "SSSSSSSSSSSSSSSSSSSSSSSxxxxxxxx", ""};
  char who[24];
  for (size_t w = 0; w <= 23; ++w) {
    memset(who, 'W', w);
    who[w] = '\0';
    for (size_t ti = 0; ti < sizeof(kTypes) / sizeof(kTypes[0]); ++ti) {
      for (size_t ri = 0; ri < sizeof(kReadings) / sizeof(kReadings[0]); ++ri) {
        for (size_t si = 0; si < sizeof(kSitesS) / sizeof(kSitesS[0]); ++si) {
          const bool fit = composeSnoozeText(msg, sizeof(msg), true, kSitesS[si], "LLLLLLLLLLLLLLLLLLLLLLL", 255, who,
                                             kTypes[ti], kReadings[ri]);
          ++gChecks;
          if (!(fit && strlen(msg) <= 159 && strncmp(msg, "SNOOZED: ", 9) == 0 &&
                strstr(msg, "UNSNOOZE") != nullptr &&
                (endsWith(msg, SNOOZE_HINT) || endsWith(msg, SNOOZE_HINT_SHORT)))) {
            ++gFailures;
            printf("FAIL snooze who=%u type=%s reading=%s: \"%s\"\n", (unsigned)w, kTypes[ti], kReadings[ri], msg);
          }
          // The short hint only when the long text does not fit.
          char longTail[200];
          tailf(longTail, sizeof(longTail), " reminders paused by %s. Still in %s alarm (%s).%s", who, kTypes[ti],
                kReadings[ri], SNOOZE_HINT);
          char probe[160];
          const bool longFits = composeSensorText(probe, sizeof(probe), "SNOOZED: ", kSitesS[si],
                                                  "LLLLLLLLLLLLLLLLLLLLLLL", 255, longTail);
          CHECK(longFits == endsWith(msg, SNOOZE_HINT));
          CHECK(!longFits || strcmp(probe, msg) == 0);
          // The reading is left out only when the short text with it does not fit.
          char shortTail[200];
          tailf(shortTail, sizeof(shortTail), " reminders paused by %s. Still in %s alarm (%s).%s", who, kTypes[ti],
                kReadings[ri], SNOOZE_HINT_SHORT);
          const bool shortFits = composeSensorText(probe, sizeof(probe), "SNOOZED: ", kSitesS[si],
                                                   "LLLLLLLLLLLLLLLLLLLLLLL", 255, shortTail);
          char withReading[64];
          snprintf(withReading, sizeof(withReading), "(%s).", kReadings[ri]);
          CHECK((longFits || shortFits) == (strstr(msg, withReading) != nullptr));
          CHECK(longFits || !shortFits || strcmp(probe, msg) == 0);
          // RESUMED: whole, with the reading when it fits, otherwise without it (never cut).
          CHECK(composeSnoozeText(msg, sizeof(msg), false, kSitesS[si], "LLLLLLLLLLLLLLLLLLLLLLL", 255, who,
                                  kTypes[ti], kReadings[ri]));
          CHECK(strlen(msg) <= 159);
          tailf(longTail, sizeof(longTail), " reminders active again by %s. Still in %s alarm (%s).", who, kTypes[ti],
                kReadings[ri]);
          const bool resumedFits = composeSensorText(probe, sizeof(probe), "RESUMED: ", kSitesS[si],
                                                     "LLLLLLLLLLLLLLLLLLLLLLL", 255, longTail);
          CHECK(strncmp(msg, "RESUMED: ", 9) == 0 && strstr(msg, "UNSNOOZE") == nullptr &&
                endsWith(msg, resumedFits ? ")." : " alarm."));
          CHECK(!resumedFits || strcmp(probe, msg) == 0);
        }
      }
    }
  }
}

// strstr from `from`, or nullptr when `from` was not found.
static const char *findAfter(const char *needle, const char *from) {
  return (from != nullptr) ? strstr(from, needle) : nullptr;
}

// Which of two notes counts, for each of a sensor's names
static void testNoteOrder() {
  const uint32_t AT = 1797393600;
  uint32_t toldAt = 0;
  CHECK(noteTellsNewest(AT, &toldAt) && toldAt == AT);          // the first one
  CHECK(!noteTellsNewest(AT - 1, &toldAt) && toldAt == AT);     // an older one
  CHECK(noteTellsNewest(AT, &toldAt) && toldAt == AT);          // of the same second
  CHECK(noteTellsNewest(0, &toldAt) && toldAt == AT);           // no time is known: it counts, the time stays
  CHECK(noteTellsNewest(AT + 1, &toldAt) && toldAt == AT + 1);  // a newer one
  toldAt = 0;
  CHECK(noteTellsNewest(0, &toldAt) && toldAt == 0);
  CHECK(noteTellsNewest(0xFFFFFFFFu, &toldAt) && toldAt == 0xFFFFFFFFu);
  CHECK(!noteTellsNewest(AT, &toldAt));
}

// The server's record of a number over several notes. The inbox is read file by file, so a note can
// come up behind one that Notehub passed on after it.
static void testDisplayNumberOrder() {
  const uint32_t AM2 = 1797393600;  // a daily report, 2 AM
  const uint32_t AM5 = AM2 + 3 * 3600;
  uint8_t number = 0;
  uint32_t toldAt = 0;
  // After an outage: telemetry of 5 AM first, then the report of 2 AM, made before the number was set
  CHECK(takeDisplayNumber(true, 7, true, AM5, &number, &toldAt) && number == 7 && toldAt == AM5);
  CHECK(!takeDisplayNumber(false, -1, true, AM2, &number, &toldAt) && number == 7 && toldAt == AM5);
  // ...or while it was another one, or by an alarm note
  CHECK(!takeDisplayNumber(true, 3, true, AM2, &number, &toldAt) && number == 7 && toldAt == AM5);
  CHECK(!takeDisplayNumber(true, 3, false, AM2 + 60, &number, &toldAt) && number == 7 && toldAt == AM5);
  // The other way round: the number was cleared, and an older note still has it
  CHECK(takeDisplayNumber(false, -1, true, AM5 + 60, &number, &toldAt) && number == 0 && toldAt == AM5 + 60);
  CHECK(!takeDisplayNumber(true, 7, true, AM5, &number, &toldAt) && number == 0 && toldAt == AM5 + 60);
  // A note that says nothing of the number moves nothing, however new it is: a short alarm note, and
  // one with a value that is no Display Number
  CHECK(!takeDisplayNumber(false, -1, false, AM5 + 600, &number, &toldAt) && number == 0 && toldAt == AM5 + 60);
  CHECK(!takeDisplayNumber(true, 300, true, AM5 + 600, &number, &toldAt) && number == 0 && toldAt == AM5 + 60);
  // Newer notes go on as before, and the same number again still makes the record newer
  CHECK(takeDisplayNumber(true, 9, true, AM5 + 120, &number, &toldAt) && number == 9 && toldAt == AM5 + 120);
  CHECK(!takeDisplayNumber(true, 9, true, AM5 + 180, &number, &toldAt) && number == 9 && toldAt == AM5 + 180);
  CHECK(!takeDisplayNumber(false, -1, true, AM5 + 150, &number, &toldAt) && number == 9 && toldAt == AM5 + 180);
  // Two notes of one second count in the order in which they are read
  CHECK(takeDisplayNumber(true, 10, true, AM5 + 180, &number, &toldAt) && number == 10 && toldAt == AM5 + 180);
  // Without a time (neither Notehub nor the server has one) a note counts as the newest, and leaves
  // the time that is known
  CHECK(takeDisplayNumber(true, 11, true, 0, &number, &toldAt) && number == 11 && toldAt == AM5 + 180);
  // A record that an older version saved has no such time: the first note counts
  number = 7;
  toldAt = 0;
  CHECK(takeDisplayNumber(false, -1, true, AM2, &number, &toldAt) && number == 0 && toldAt == AM2);
}

// True when needle occurs in [begin, end).
static bool foundBetween(const char *needle, const char *begin, const char *end) {
  const char *p = findAfter(needle, begin);
  return p != nullptr && end != nullptr && p < end;
}

static unsigned countOf(const char *text, const char *needle) {
  unsigned n = 0;
  for (const char *p = strstr(text, needle); p != nullptr; p = strstr(p + 1, needle)) {
    ++n;
  }
  return n;
}

static void testSketchText() {
  FILE *f = fopen(SERVER_SKETCH, "rb");
  CHECK(f != nullptr);
  if (!f) return;
  static char text[2 << 20];
  const size_t n = fread(text, 1, sizeof(text) - 1, f);
  fclose(f);
  text[n] = '\0';
  CHECK(n > 500000 && n < sizeof(text) - 1);
  CHECK(strstr(text, "#include \"TankAlarm_SensorName.h\"") != nullptr);

  // handleTelemetry and handleDaily's sensors[] loop use the helper: their notes always carry "un"
  // while a number is set. The note's own time, the handler's epoch, says which note counts.
  // The site and the label go in by the same rule (takeNoteNames(), run in tests/host/digital_display).
  static const char kTelemetryCall[] = "\n  takeNoteDisplayNumber(*rec, doc[\"un\"], true, epoch);\n"
                                       "  takeNoteNames(*rec, doc[\"s\"] | \"\", doc[\"n\"] | \"\", epoch);\n";
  static const char kDailyCall[] = "\n    takeNoteDisplayNumber(*rec, t[\"un\"], true, epoch);\n"
                                   "    takeNoteNames(*rec, siteName, t[\"n\"] | \"\", epoch);\n";
  CHECK(countOf(text, "static void takeNoteDisplayNumber(SensorRecord &rec, JsonVariantConst un, bool alwaysCarriesUn, double epoch) {\n"
                      "  if (takeDisplayNumber(!un.isUnbound(), un.is<int32_t>() ? un.as<int32_t>() : -1, alwaysCarriesUn,\n"
                      "                        (uint32_t)((epoch > 0.0) ? epoch : currentEpoch()), &rec.userNumber, &rec.userNumberEpoch)) {\n"
                      "    gSensorRegistryDirty = true;\n"
                      "  }\n"
                      "}\n") == 1);
  const char *telemetry = strstr(text, "static void handleTelemetry(JsonDocument &doc, double epoch) {");
  const char *alarm = strstr(text, "static void handleAlarm(JsonDocument &doc, double epoch) {");
  const char *alarmEnd = strstr(text, "static ClientMetadata *findClientMetadata(const char *clientUid) {");
  const char *daily = strstr(text, "static void handleDaily(JsonDocument &doc, double epoch) {");
  const char *unload = strstr(text, "static void handleUnload(JsonDocument &doc, double epoch) {");
  const char *unloadEnd = strstr(text, "static void logUnloadEvent(const UnloadLogEntry &entry) {");
  const char *buildUnload = strstr(text, "static void buildUnloadText(char *out, size_t outLen, const UnloadLogEntry &entry) {");
  const char *unloadSms = strstr(text, "static void sendUnloadSms(const UnloadLogEntry &entry) {");
  const char *unloadEmail = strstr(text, "static void sendUnloadEmail(const UnloadLogEntry &entry) {");
  const char *upsert = strstr(text, "static SensorRecord *upsertSensorRecord(const char *clientUid, uint8_t sensorIndex, bool *created) {");
  const char *snooze = strstr(text, "static void broadcastSnoozeChange(const SensorRecord &rec, bool snoozed, const char *who) {");
  const char *snoozeEnd = strstr(text, "static bool applyReminderSnooze(SensorRecord &rec, bool snooze, const char *who) {");
  const char *reminders = strstr(text, "static void checkAlarmReminders() {");
  CHECK(telemetry != nullptr && alarm != nullptr && alarmEnd != nullptr && daily != nullptr);
  CHECK(unload != nullptr && unloadEnd != nullptr && buildUnload != nullptr && unloadSms != nullptr);
  CHECK(unloadEmail != nullptr && upsert != nullptr && snooze != nullptr && snoozeEnd != nullptr);
  CHECK(reminders != nullptr);
  const char *remindersEnd = findAfter("\n}\n", reminders);
  const char *telemetryCall = findAfter(kTelemetryCall, telemetry);
  CHECK(telemetryCall != nullptr && alarm != nullptr && telemetryCall < alarm);
  const char *dailyCall = findAfter(kDailyCall, daily);
  CHECK(dailyCall != nullptr);
  const char *sensorsLoop = findAfter("  JsonArray sensors = doc[\"sensors\"];\n  for (JsonObject t : sensors) {", daily);
  CHECK(sensorsLoop != nullptr && dailyCall != nullptr && sensorsLoop < dailyCall);
  // Four handlers write the record's number, each by the helper: telemetry, daily, alarm and unload.
  // The unload's texts take the number that the note or the record has. Unload notes never carry
  // "un", so one without it keeps the number.
  CHECK(countOf(text, "takeNoteDisplayNumber(") == 5);  // with its definition
  // Two write its site and label, by the other one: telemetry and daily. Beside it there are only an
  // alarm and an unload that find a record without a name, a record that the report's list of alarms
  // makes (the stored configuration's label), and the registry's load.
  CHECK(countOf(text, "takeNoteNames(*rec") == 2);
  CHECK(countOf(text, "strlcpy(rec.site, site, sizeof(rec.site));") == 1);
  CHECK(countOf(text, "strlcpy(rec.label, label, sizeof(rec.label));") == 1);
  CHECK(countOf(text, "strlcpy(rec->site, ") == 3);
  CHECK(countOf(text, "strlcpy(rec->label, ") == 2);
  CHECK(foundBetween("    if (rec->site[0] == '\\0') {\n"
                     "      strlcpy(rec->site, siteName, sizeof(rec->site));\n"
                     "    }\n"
                     "    if (rec->label[0] == '\\0') {\n"
                     "      strlcpy(rec->label, noteLabel, sizeof(rec->label));\n"
                     "    }\n", unload, unloadEnd));
  CHECK(foundBetween("            strlcpy(rec->label, known.name, sizeof(rec->label));\n"
                     "            if (clientHasTakenConfig(clientUid)) rec->userNumber = known.userNumber;\n", daily, sensorsLoop));
  CHECK(countOf(text, " noteDisplayNumber(") == 1);
  CHECK(countOf(text, "userNumber = displayNumber;") == 1);  // the unload log entry's
  CHECK(foundBetween("  JsonVariantConst un = doc[\"un\"];\n"
                     "  const int32_t unValue = un.is<int32_t>() ? un.as<int32_t>() : -1;\n"
                     "  const uint8_t displayNumber = noteDisplayNumber(!un.isNull(), unValue,\n"
                     "                                                  false, rec != nullptr ? rec->userNumber : 0);\n",
                     unload, unloadEnd));
  // P326 (Copilot 4097040017): handleUnload's record update takes the number from the record
  // itself and marks the registry dirty after its writes (site, label, Display Number, level,
  // time), as handleTelemetry, handleAlarm and handleDaily do; an existing record's upsert does
  // not mark it, so without this the update was lost at the next reboot.
  {
    const char *unloadRec = findAfter("  // Update sensor record with current level (the record resolved above)\n"
                                      "  if (rec) {\n", unload);
    CHECK(unloadRec != nullptr && unloadEnd != nullptr && unloadRec < unloadEnd);
    const char *unloadRecTail = findAfter(
        "    takeNoteDisplayNumber(*rec, un, false, epoch);\n"
        "    rec->currentValue = emptyInches;\n", unloadRec);
    CHECK(unloadRecTail != nullptr && unloadRecTail < unloadEnd);
    const char *unloadDirty = findAfter("    gSensorRegistryDirty = true;\n  }\n}\n", unloadRecTail);
    CHECK(unloadDirty != nullptr && unloadDirty < unloadEnd);
    CHECK(!foundBetween("rec->userNumber = displayNumber;", unload, unloadEnd));
  }
  // R12: a whole alarm note, known by its two thresholds, clears the number when it has no "un"; the
  // short ones keep it.
  CHECK(foundBetween("\n  takeNoteDisplayNumber(*rec, doc[\"un\"], !doc[\"th\"].isNull() && !doc[\"tl\"].isNull(), epoch);\n",
                     alarm, alarmEnd));
  // The presence-only writes are gone everywhere (a null "un" read as 0, 300 cleared the number).
  CHECK(strstr(text, "    if (t.containsKey(\"un\")) {\n      rec->userNumber = t[\"un\"].as<uint8_t>();") == nullptr);
  CHECK(strstr(text, "containsKey(\"un\")") == nullptr);
  CHECK(strstr(text, "[\"un\"].as<uint8_t>()") == nullptr);

  // CR-7: handleAlarm's sensor path and handleUnload drop a note whose "k" is missing, not an
  // integer or not 1-255 (the telemetry guard), before any record, log, SMS or email work.
  // P326 (Copilot 4105954637): the range is checked by noteSensorNumber before any uint8_t
  // conversion; the old `as<int>() < 1` guard let 256 through as sensor 0.
  static const char kAlarmGuard[] =
      "  JsonVariantConst kv = doc[\"k\"];\n"
      "  const uint8_t sensorIndex = noteSensorNumber(kv.is<int32_t>(), kv.is<int32_t>() ? kv.as<int32_t>() : 0);\n"
      "  if (sensorIndex == 0) {\n"
      "    Serial.println(F(\"Alarm dropped: missing/invalid sensor index k (1-255)\"));\n"
      "    return;\n"
      "  }\n"
      "  SensorRecord *rec = upsertSensorRecord(clientUid, sensorIndex);\n";
  static const char kUnloadGuard[] =
      "  JsonVariantConst kv = doc[\"k\"];\n"
      "  const uint8_t sensorIndex = noteSensorNumber(kv.is<int32_t>(), kv.is<int32_t>() ? kv.as<int32_t>() : 0);\n"
      "  if (sensorIndex == 0) {\n"
      "    Serial.println(F(\"Unload dropped: missing/invalid sensor index k (1-255)\"));\n"
      "    return;\n"
      "  }\n";
  static const char kTelemetryGuard[] =
      "  JsonVariantConst kv = doc[\"k\"];\n"
      "  const uint8_t sensorIndex = noteSensorNumber(kv.is<int32_t>(), kv.is<int32_t>() ? kv.as<int32_t>() : 0);\n"
      "  if (sensorIndex == 0) {\n"
      "    Serial.println(F(\"Telemetry dropped: missing/invalid sensor index k (1-255)\"));\n"
      "    return;\n"
      "  }\n"
      "  SensorRecord *rec = upsertSensorRecord(clientUid, sensorIndex);\n";
  static const char kDailySensorGuard[] =
      "    JsonVariantConst kv = t[\"k\"];\n"
      "    const uint8_t sensorIndex = noteSensorNumber(kv.is<int32_t>(), kv.is<int32_t>() ? kv.as<int32_t>() : 0);\n"
      "    if (sensorIndex == 0) {\n"
      "      Serial.println(F(\"Daily sensor entry skipped: missing/invalid sensor index k (1-255)\"));\n"
      "      continue;\n"
      "    }\n"
      "    bool recCreated = false;\n"
      "    SensorRecord *rec = upsertSensorRecord(clientUid, sensorIndex, &recCreated);\n";
  const char *alarmGuard = findAfter(kAlarmGuard, alarm);
  const char *systemReturn = findAfter("  if (isSystemAlarm) {\n", alarm);
  CHECK(alarmGuard != nullptr && alarmEnd != nullptr && alarmGuard < alarmEnd);
  CHECK(systemReturn != nullptr && alarmGuard != nullptr && systemReturn < alarmGuard);  // system alarms carry no k
  const char *telemetryGuard = findAfter(kTelemetryGuard, telemetry);
  CHECK(telemetryGuard != nullptr && telemetryGuard < alarm);
  const char *dailySensorGuard = findAfter(kDailySensorGuard, daily);
  CHECK(dailySensorGuard != nullptr && sensorsLoop != nullptr && sensorsLoop < dailySensorGuard &&
        dailySensorGuard < unload);
  // Four note guards (telemetry, alarm, unload, daily sensors[]) and the two daily alarms[] reads
  // (missed-alarm reconcile, orphan clear); no k is narrowed to uint8_t before its range check.
  CHECK(countOf(text, "noteSensorNumber(kv.is<int32_t>(), kv.is<int32_t>() ? kv.as<int32_t>() : 0);") == 4);
  CHECK(countOf(text, "noteSensorNumber(ak.is<int32_t>(), ak.is<int32_t>() ? ak.as<int32_t>() : 0);") == 2);
  CHECK(countOf(text, "noteSensorNumber(") == 6);
  CHECK(strstr(text, "[\"k\"].as<uint8_t>()") == nullptr);
  CHECK(strstr(text, "[\"k\"].is<int>() || ") == nullptr);
  CHECK(!foundBetween("a[\"k\"] | 0", daily, unload));
  CHECK(foundBetween("      JsonVariantConst ak = a[\"k\"];\n"
                     "      const uint8_t sensorIdx = noteSensorNumber(ak.is<int32_t>(), ak.is<int32_t>() ? ak.as<int32_t>() : 0);\n"
                     "      if (sensorIdx == 0) continue;\n"
                     "      if ((findSensorByHash(clientUid, sensorIdx) != nullptr) != (i < listed)) continue;\n"
                     "      bool hiAlarm = a[\"hi\"] | false;\n", daily, sensorsLoop));
  CHECK(foundBetween("        JsonVariantConst ak = a[\"k\"];\n"
                     "        const uint8_t dailyIdx = noteSensorNumber(ak.is<int32_t>(), ak.is<int32_t>() ? ak.as<int32_t>() : 0);\n"
                     "        if (dailyIdx == 0) continue;",
                     daily, sensorsLoop));
  const char *unloadGuard = findAfter(kUnloadGuard, unload);
  CHECK(unloadGuard != nullptr && unloadEnd != nullptr && unloadGuard < unloadEnd);
  const char *unloadUidCheck = findAfter("  if (!isValidClientUid(clientUid)) {\n", unload);
  // P326 (Copilot, review overview): the record is resolved once with upsertSensorRecord (whose
  // linear scan recovers a record the hash table lost) after the guard and before the log entry is
  // built; a bare findSensorByHash there named the sensor without its stored label and number.
  const char *unloadLookup = findAfter("  SensorRecord *rec = upsertSensorRecord(clientUid, sensorIndex);\n"
                                       "  const char *tankLabel = noteLabel;\n", unload);
  const char *unloadEntry = findAfter("  UnloadLogEntry entry;\n", unload);
  const char *unloadLog = findAfter("  logUnloadEvent(entry);\n", unload);
  CHECK(unloadUidCheck != nullptr && unloadGuard != nullptr && unloadUidCheck < unloadGuard);
  CHECK(unloadGuard != nullptr && unloadLookup != nullptr && unloadEntry != nullptr && unloadLog != nullptr &&
        unloadGuard < unloadLookup && unloadLookup < unloadEntry && unloadEntry < unloadLog);
  CHECK(!foundBetween("findSensorByHash(", unload, unloadEnd));
  CHECK(foundBetween("upsertSensorRecord(", unload, unloadEnd));
  CHECK(!foundBetween("upsertSensorRecord(", unloadEntry, unloadEnd));  // one resolve, shared by the update
  CHECK(countOf(text, "upsertSensorRecord(clientUid, sensorIndex);") == 3);  // telemetry, alarm, unload
  CHECK(!foundBetween("known->", unload, unloadEnd) && !foundBetween("*known", unload, unloadEnd));
  // upsertSensorRecord keeps its linear-scan recovery (and hash rebuild) after a hash miss.
  const char *upsertEnd = findAfter("\n}\n", upsert);
  CHECK(foundBetween("  SensorRecord *existing = findSensorByHash(clientUid, sensorIndex);\n"
                     "  if (existing) {\n"
                     "    return existing;\n"
                     "  }\n", upsert, upsertEnd));
  CHECK(foundBetween("      rebuildSensorHashTable();\n"
                     "      return &gSensorRecords[i];\n", upsert, upsertEnd));
  CHECK(!foundBetween("doc[\"k\"]", unload, unloadGuard));  // no read before the guard

  // sendDailyEmail still sends sensorIndex (old pasted scripts print '#undefined' without it) and
  // userNumber only when set.
  const char *email = strstr(text, "static void sendDailyEmail() {");
  CHECK(email != nullptr);
  CHECK(findAfter("    obj[\"sensorIndex\"] = gSensorRecords[i].sensorIndex;\n"
                  "    if (gSensorRecords[i].userNumber > 0) {\n"
                  "      obj[\"userNumber\"] = gSensorRecords[i].userNumber;\n"
                  "    }\n", email) != nullptr);
  // R13: "sensorMa" only for a current-loop sensor (or an untyped record holding a reading), so
  // voltage, pulse and float lines print no " (0 mA)".
  CHECK(findAfter("    if (strcmp(gSensorRecords[i].sensorType, \"currentLoop\") == 0 ||\n"
                  "        (gSensorRecords[i].sensorType[0] == '\\0' && gSensorRecords[i].sensorMa > 0.0f)) {\n"
                  "      obj[\"sensorMa\"] = roundTo(gSensorRecords[i].sensorMa, 2);\n"
                  "    }\n", email) != nullptr);
  CHECK(countOf(text, "obj[\"sensorMa\"] = ") == 1);
  CHECK(strstr(text, "\n    obj[\"sensorMa\"] = roundTo(gSensorRecords[i].sensorMa, 2);\n") == nullptr);

  // Dashboard "Latest" line: the client-level "un" follows the same sensor as "n"/"k".
  CHECK(strstr(text, "      clientObj[\"k\"] = rec.sensorIndex;\n"
                     "      // \"un\" follows the same sensor as \"n\"/\"k\": drop an older sensor's number when this one has none.\n"
                     "      if (rec.userNumber > 0) {\n"
                     "        clientObj[\"un\"] = rec.userNumber;\n"
                     "      } else {\n"
                     "        clientObj.remove(\"un\");\n"
                     "      }\n") != nullptr);

  // --- SMS/email texts name the sensor with composeSensorText, never with sensorIndex. ---
  // Four builders: handleAlarm, buildUnloadText and checkAlarmReminders call composeSensorText;
  // broadcastSnoozeChange calls composeSnoozeText (TankAlarm_SensorName.h), which calls it.
  CHECK(countOf(text, "composeSensorText(") == 3);
  CHECK(countOf(text, "composeSnoozeText(") == 1);
  // handleAlarm: one tail per branch, one compose, the alarm id unchanged.
  CHECK(foundBetween("      snprintf(tail, sizeof(tail), \" Relay safety timeout - relay forced OFF\");\n", alarm, alarmEnd));
  CHECK(foundBetween("      snprintf(tail, sizeof(tail), \" Float Switch %s\", stateDesc);\n", alarm, alarmEnd));
  // The value in words is sensorValueText()'s (TankAlarm_DigitalDisplay.h, tests/host/digital_display).
  CHECK(foundBetween("    sensorValueText(rec->sensorType, rec->currentValue, rec->measurementUnit, value, sizeof(value));\n", alarm, alarmEnd));
  CHECK(foundBetween("      snprintf(tail, sizeof(tail), \" Float Switch clear (%s)\", value);\n", alarm, alarmEnd));
  CHECK(foundBetween("      snprintf(tail, sizeof(tail), \" %s alarm%s %s\", rec->alarmType, isfinite(rec->currentValue) ? \"\" : \",\", value);\n", alarm, alarmEnd));
  CHECK(foundBetween("    char tail[160];\n", alarm, alarmEnd));
  CHECK(foundBetween("    char message[160];\n"
                     "    composeSensorText(message, sizeof(message), \"\", rec->site, rec->label, rec->userNumber, tail);\n",
                     alarm, alarmEnd));
  CHECK(foundBetween("    snprintf(alarmId, sizeof(alarmId), \"%s_%d\", clientUid, (int)rec->sensorIndex);\n"
                     "    sendSmsAlert(message, alarmId);\n"
                     "    sendEmailAlert(\"TankAlarm Alert\", message, alarmId);", alarm, alarmEnd));
  // A record first created by an alarm gets its site from the note (fill only, never overwrite),
  // before the alarm text is composed; handleAlarm never writes the label.
  const char *alarmSiteFill = findAfter("  if (rec->site[0] == '\\0') {\n"
                                        "    strlcpy(rec->site, doc[\"s\"] | \"\", sizeof(rec->site));\n"
                                        "  }\n", alarm);
  const char *alarmCompose = findAfter("    composeSensorText(message, sizeof(message), \"\", rec->site", alarm);
  CHECK(alarmSiteFill != nullptr && alarmCompose != nullptr && alarmSiteFill < alarmCompose);
  CHECK(!foundBetween("strlcpy(rec->label", alarm, alarmEnd));
  CHECK(!foundBetween("\n  strlcpy(rec->site, doc[\"s\"] | \"\", sizeof(rec->site));\n", alarm, alarmEnd));
  // checkAlarmReminders.
  CHECK(foundBetween("    sensorValueText(rec.sensorType, rec.currentValue, rec.measurementUnit, value, sizeof(value));\n", reminders, remindersEnd));
  CHECK(foundBetween("    snprintf(tail, sizeof(tail), \" still in %s alarm (%s%s%s)\", type, value,\n"
                     "             hasReading ? \", read at \" : \"\", readAt);\n", reminders, remindersEnd));
  CHECK(foundBetween("    char message[160];\n"
                     "    composeSensorText(message, sizeof(message), \"REMINDER: \", rec.site, rec.label, rec.userNumber, tail);\n",
                     reminders, remindersEnd));
  CHECK(foundBetween("    snprintf(alarmId, sizeof(alarmId), \"%s_%d\", rec.clientUid, (int)rec.sensorIndex);\n"
                     "    sendSmsAlert(message, alarmId);\n"
                     "    sendEmailAlert(\"TankAlarm Reminder\", message, alarmId);", reminders, remindersEnd));
  // broadcastSnoozeChange (SMS reply path): the reading is the float's state, "value unit" or "no
  // reading yet", and composeSnoozeText (tested above) builds the text, falling back to the short
  // UNSNOOZE hint.
  CHECK(foundBetween("  char reading[48];\n"
                     "  sensorValueText(rec.sensorType, rec.currentValue, rec.measurementUnit, reading, sizeof(reading));\n",
                     snooze, snoozeEnd));
  CHECK(foundBetween("  char message[160];\n"
                     "  composeSnoozeText(message, sizeof(message), snoozed, rec.site, rec.label, rec.userNumber, who,\n"
                     "                    rec.alarmType, reading);\n",
                     snooze, snoozeEnd));
  CHECK(!foundBetween("char tail[", snooze, snoozeEnd));
  CHECK(strstr(text, "reply UNSNOOZE to resume now.") == nullptr);  // the hints live in the header
  CHECK(foundBetween("  snprintf(alarmId, sizeof(alarmId), \"%s_%d\", rec.clientUid, (int)rec.sensorIndex);\n", snooze, snoozeEnd));
  CHECK(countOf(text, "char tail[160];") == 3);
  CHECK(strstr(text, "char tail[2") == nullptr && strstr(text, "char tail[3") == nullptr);
  // Unload: one builder shared by the SMS and the email; alarm ids unchanged.
  CHECK(foundBetween("  snprintf(tail, sizeof(tail), \" unloaded: %.1f %s delivered (peak %.1f, now %.1f)\",\n"
                     "           delivered, u, entry.peakInches, entry.emptyInches);\n"
                     "  composeSensorText(out, outLen, \"\", entry.siteName, entry.tankLabel, entry.userNumber, tail);\n",
                     buildUnload, unloadSms));
  CHECK(foundBetween("  char message[160];\n  buildUnloadText(message, sizeof(message), entry);\n", unloadSms, unloadEmail));
  CHECK(foundBetween("  char message[160];\n  buildUnloadText(message, sizeof(message), entry);\n", unloadEmail, upsert));
  CHECK(countOf(text, "buildUnloadText(message, sizeof(message), entry);") == 2);
  CHECK(foundBetween("  snprintf(alarmId, sizeof(alarmId), \"%s_%d\", entry.clientUid, (int)entry.sensorIndex);\n"
                     "  sendSmsAlert(message, alarmId);\n", unloadSms, unloadEmail));
  CHECK(foundBetween("  snprintf(alarmId, sizeof(alarmId), \"%s_%d\", entry.clientUid, (int)entry.sensorIndex);\n"
                     "  sendEmailAlert(\"TankAlarm Unload Report\", message, alarmId);\n", unloadEmail, upsert));
  // handleUnload names the sensor from the record and never uses a "Tank" placeholder (CR-7): an
  // unknown label stays empty in the text, the unload log / api "n" and the record.
  CHECK(strstr(text, "  uint8_t sensorIndex;         // Internal sensor index\n"
                     "  uint8_t userNumber;          // Display Number (0 = none); names the sensor as \" #N\" in texts\n") != nullptr);
  CHECK(foundBetween("  const char *noteLabel = doc[\"n\"] | \"\";", unload, unloadEnd));
  CHECK(strstr(text, "doc[\"n\"] | \"Tank\"") == nullptr);
  // P326 (Copilot 4157714734, 4105954696): handleTelemetry and handleDaily no longer write a "Tank"
  // placeholder into an empty label either. They and handleUnload copy only a non-empty "n", so an
  // empty one never clears a stored label.
  CHECK(countOf(text, "strlcpy(rec->label, \"Tank\"") == 0);
  CHECK(countOf(text, "} else if (rec->label[0] == '\\0') {") == 0);
  CHECK(foundBetween("  strlcpy(rec.site, site, sizeof(rec.site));\n"
                     "  if (label[0] != '\\0') {\n"
                     "    strlcpy(rec.label, label, sizeof(rec.label));\n"
                     "  }\n",
                     findAfter("static void takeNoteNames(SensorRecord &rec, const char *site, const char *label, double epoch) {\n",
                               text), telemetry));
  // The contacts manager names a sensor with no label "Sensor", as the dashboard does: in
  // alarmName(), for the filter and the contacts' cards, and in the contact form's list.
  CHECK(countOf(text, "${a.label||'Sensor'}") == 1);
  CHECK(countOf(text, "${escapeHtml(alarm.label||'Sensor')}") == 1);
  CHECK(strstr(text, "${escapeHtml(alarm.label)}") == nullptr && strstr(text, "${alarm.label}") == nullptr);
  CHECK(foundBetween("  SensorRecord *rec = upsertSensorRecord(clientUid, sensorIndex);\n"
                     "  const char *tankLabel = noteLabel;\n"
                     "  if (tankLabel[0] == '\\0' && rec != nullptr) {\n"
                     "    tankLabel = rec->label;\n"
                     "  }\n"
                     "  JsonVariantConst un = doc[\"un\"];\n", unload, unloadEnd));
  CHECK(!foundBetween("\"Tank\";", unload, unloadEnd) && !foundBetween("\"Tank\",", unload, unloadEnd) &&
        !foundBetween("\"Tank\")", unload, unloadEnd));
  CHECK(foundBetween("  strlcpy(entry.tankLabel, tankLabel, sizeof(entry.tankLabel));\n", unload, unloadEnd));
  CHECK(foundBetween("  entry.userNumber = displayNumber;\n", unload, unloadEnd));
  CHECK(!foundBetween("strlcpy(rec->label, tankLabel", unload, unloadEnd));
  // With no label the unload text names the sensor by site (and Display Number) alone.
  {
    char msg[160];
    char tail[160];
    tailf(tail, sizeof(tail), " unloaded: %.1f %s delivered (peak %.1f, now %.1f)", 85.5f, "in", 90.0f, 4.5f);
    CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "", 0, tail));
    CHECK_STR(msg, "Silas Cox unloaded: 85.5 in delivered (peak 90.0, now 4.5)");
    CHECK(composeSensorText(msg, sizeof(msg), "", "Silas Cox", "", 4, tail));
    CHECK_STR(msg, "Silas Cox #4 unloaded: 85.5 in delivered (peak 90.0, now 4.5)");
  }
  // /api/unloads keeps "n" and "k" and adds "un" only for a Display Number.
  CHECK(strstr(text, "    obj[\"n\"] = entry.tankLabel;              // Tank label\n"
                     "    obj[\"k\"] = entry.sensorIndex;             // Sensor index\n"
                     "    if (entry.userNumber > 0) {\n"
                     "      obj[\"un\"] = entry.userNumber;          // Display Number (left out when blank)\n"
                     "    }\n") != nullptr);

  // P326 (review round 5): the daily email's sensors[] entries carry site and label copied
  // without a partial UTF-8 character at the end, since the email routes build the name from them.
  {
    const char *dailyEmail = strstr(text, "static void sendDailyEmail() {");
    CHECK(dailyEmail != nullptr);
    const char *dailyLoop = findAfter("  for (uint8_t i = 0; i < gSensorRecordCount; ++i) {\n"
                                      "    JsonObject obj = sensors.add<JsonObject>();\n"
                                      "    obj[\"client\"] = gSensorRecords[i].clientUid;\n", dailyEmail);
    CHECK(dailyLoop != nullptr);
    const char *dailyLoopEnd = findAfter("    obj[\"sensorIndex\"] = gSensorRecords[i].sensorIndex;\n", dailyLoop);
    CHECK(dailyLoopEnd != nullptr);
    CHECK(foundBetween("    char dailySite[sizeof(gSensorRecords[i].site)];\n"
                       "    char dailyLabel[sizeof(gSensorRecords[i].label)];\n"
                       "    utf8CompleteCopy(dailySite, sizeof(dailySite), gSensorRecords[i].site);\n"
                       "    utf8CompleteCopy(dailyLabel, sizeof(dailyLabel), gSensorRecords[i].label);\n"
                       "    obj[\"site\"] = dailySite;", dailyLoop, dailyLoopEnd));
    CHECK(foundBetween("    obj[\"label\"] = dailyLabel;\n", dailyLoop, dailyLoopEnd));
    CHECK(strstr(text, "obj[\"site\"] = gSensorRecords[i].site;") == nullptr);
    CHECK(strstr(text, "obj[\"label\"] = gSensorRecords[i].label;") == nullptr);
  }

  // Negative pins: the old "sensor <k>" / "#<k>" naming is gone from every text.
  CHECK(strstr(text, "? \" #\" : \" sensor \"") == nullptr);
  CHECK(strstr(text, "\"%s #%d unloaded") == nullptr);
  CHECK(strstr(text, "rec->userNumber > 0 ? rec->userNumber : rec->sensorIndex") == nullptr);
  CHECK(strstr(text, "rec.userNumber > 0 ? rec.userNumber : rec.sensorIndex") == nullptr);
  CHECK(strstr(text, "char shortSite[24];") == nullptr);
}

// What the server goes by when an alarm note has no "un": a note with both thresholds is a whole one,
// which would have it. In the client's sketch publishAlarmNote() is the one place that writes them,
// each time, and writes "un" whenever a number is set.
static void testClientText() {
  FILE *f = fopen(CLIENT_SKETCH, "rb");
  CHECK(f != nullptr);
  if (!f) return;
  static char text[2 << 20];
  const size_t n = fread(text, 1, sizeof(text) - 1, f);
  fclose(f);
  text[n] = '\0';
  CHECK(n > 300000 && n < sizeof(text) - 1);
  const char *begin = findAfter("\nstatic void publishAlarmNote(uint8_t idx, const char *alarmType, float inches) {\n", text);
  const char *end = begin != nullptr ? strstr(begin, "\n}\n") : nullptr;
  CHECK(begin != nullptr && end != nullptr);
  CHECK(foundBetween("\n  if (cfg.userNumber > 0) doc[\"un\"] = cfg.userNumber;\n", begin, end));
  CHECK(foundBetween("\n  doc[\"th\"] = roundTo(cfg.highAlarmThreshold, 1);\n"
                     "  doc[\"tl\"] = roundTo(cfg.lowAlarmThreshold, 1);\n", begin, end));
  CHECK(countOf(text, "[\"th\"]") == 1 && countOf(text, "[\"tl\"]") == 1);
}

int main() {
  testNoteDisplayNumber();
  testNoteOrder();
  testDisplayNumberOrder();
  testClientText();
  testNoteSensorNumber();
  testUtf8FitLen();
  testUtf8CompleteLen();
  testUtf8CompleteCopy();
  testFormatSensorName();
  testComposeSensorText();
  testComposeSnoozeText();
  testSketchText();
  if (gFailures) {
    printf("sensor_name: %lu of %lu checks FAILED\n", gFailures, gChecks);
    return 1;
  }
  printf("sensor_name: all %lu checks passed\n", gChecks);
  return 0;
}
