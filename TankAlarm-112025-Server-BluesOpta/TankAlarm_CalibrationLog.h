// TankAlarm_CalibrationLog.h - one line per entry in the server's calibration log.
//
// Includes only <stddef.h>, <stdint.h> and <stdio.h>: no Arduino, mbed or ArduinoJson
// dependencies, so tests/host/calibration_log compiles this exact file with a PC compiler.
//
// saveCalibrationEntry() appends each calibration reading to the log as one line,
//   clientUid \t sensorIndex \t timestamp \t sensorReading \t verifiedLevel \t temperatureF \t notes \n
// and each of its readers (the fit in recalculateCalibration(), GET /api/calibration and the
// reset in DELETE /api/calibration) reads the log a line at a time, on the Opta with fgets()
// into 256 bytes, and takes a line's fields from its tabs. Two things broke that:
//   - The notes went in as they came. A line break in them (the page's notes box is a textarea)
//     ended the entry there, and the rest of the notes became a line of its own: one that a
//     reset of the sensor kept in the log, and that, with tabs in it, the readers took for an
//     entry of whatever sensor its text named (the fit then used it in that sensor's calibration).
//   - The entry was formatted into 256 bytes, and a longer one was cut with its newline: the next
//     entry then joined its line.
// calibrationLogFormatEntry() puts the notes in as one line of text, cut to what the longest
// form of every other field leaves, so that an entry and its newline always fit in its line.

#ifndef TANKALARM_CALIBRATION_LOG_H
#define TANKALARM_CALIBRATION_LOG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// An entry's room in bytes, its newline and the terminating NUL included: the writer's buffer,
// and the size of the buffer each reader reads a line into.
#define CALIBRATION_LOG_LINE_MAX 256

// The entry's format (unchanged).
#define CALIBRATION_LOG_FORMAT "%s\t%d\t%.0f\t%.2f\t%.2f\t%.1f\t%s\n"

// The longest that the fields other than the notes print, for what handleCalibrationPost()
// accepts:
//   clientUid      47  isValidClientUid() allows at most 47 characters
//   sensorIndex     3  1 to 255
//   timestamp      10  %.0f of at most CALIBRATION_TIMESTAMP_MAX
//   sensorReading   5  0.00, or 4.00 to 20.00
//   verifiedLevel  42  %.2f of a finite float of 0 or more: 39 digits, the point and 2 decimals
//   temperatureF   42  %.1f of a float: a sign, 39 digits, the point and 1 decimal
//   6 tabs and the newline: 7
#define CALIBRATION_LOG_FIXED_MAX 156

// The most bytes of notes that an entry keeps: what the longest other fields leave of the line's
// 255 bytes. The calibration page's notes box has the same maxlength, and as maxlength counts
// characters (a character past ASCII takes 2 to 4 bytes), its form also sends no notes of more
// bytes than this.
#define CALIBRATION_NOTES_MAX (CALIBRATION_LOG_LINE_MAX - 1 - CALIBRATION_LOG_FIXED_MAX)

// The latest entry time that handleCalibrationPost() accepts: GET /api/calibration hands an
// entry's time on as a 32-bit epoch second, and this one prints in 10 digits.
#define CALIBRATION_TIMESTAMP_MAX 4294967295.0

// Copies notes into out (outSize bytes) as one line of text for the log, and returns its length:
//   - each control character (every byte below 0x20, tab, carriage return and line feed among
//     them, and 0x7F) becomes a space;
//   - spaces and control characters at either end are dropped;
//   - the text is cut to at most CALIBRATION_NOTES_MAX bytes (and outSize - 1), never inside a
//     UTF-8 character.
// nullptr is no notes. out is terminated whenever outSize is at least 1.
static inline size_t calibrationNotesOneLine(const char *notes, char *out, size_t outSize) {
  if (out == nullptr || outSize == 0) {
    return 0;
  }
  size_t limit = outSize - 1;
  if (limit > CALIBRATION_NOTES_MAX) {
    limit = CALIBRATION_NOTES_MAX;
  }
  size_t len = 0;
  const unsigned char *p = reinterpret_cast<const unsigned char *>(notes);
  if (p != nullptr) {
    while (*p != '\0' && (*p <= 0x20 || *p == 0x7F)) {  // spaces and control characters first
      ++p;
    }
    while (*p != '\0' && len < limit) {
      const unsigned char c = *p++;
      out[len++] = (c < 0x20 || c == 0x7F) ? ' ' : static_cast<char>(c);
    }
    // Cut inside a UTF-8 character (the next byte continues it): the bytes of it that were
    // copied go too (at most 3 continuation bytes, then the byte that starts it).
    if ((*p & 0xC0) == 0x80) {
      size_t continuation = 0;
      while (len > 0 && continuation < 3 &&
             (static_cast<unsigned char>(out[len - 1]) & 0xC0) == 0x80) {
        --len;
        ++continuation;
      }
      if (len > 0 && static_cast<unsigned char>(out[len - 1]) >= 0xC0) {
        --len;
      }
    }
    while (len > 0 && out[len - 1] == ' ') {
      --len;
    }
  }
  out[len] = '\0';
  return len;
}

// Formats one entry for the log into out (outSize bytes; the writer passes
// CALIBRATION_LOG_LINE_MAX), with the notes as calibrationNotesOneLine() makes them, and returns
// its length. For what handleCalibrationPost() accepts the entry always fits whole (see
// CALIBRATION_LOG_FIXED_MAX). One that did not would be cut, before a whole UTF-8 character
// (the notes come last, so they give way first), and still end in its newline, so that the next
// entry does not join its line.
static inline size_t calibrationLogFormatEntry(char *out, size_t outSize, const char *clientUid,
                                               uint8_t sensorIndex, double timestamp,
                                               float sensorReading, float verifiedLevelInches,
                                               float temperatureF, const char *notes) {
  if (out == nullptr || outSize == 0) {
    return 0;
  }
  char oneLine[CALIBRATION_NOTES_MAX + 1];
  calibrationNotesOneLine(notes, oneLine, sizeof(oneLine));
  const int n = snprintf(out, outSize, CALIBRATION_LOG_FORMAT, clientUid ? clientUid : "",
                         static_cast<int>(sensorIndex), timestamp,
                         static_cast<double>(sensorReading),
                         static_cast<double>(verifiedLevelInches),
                         static_cast<double>(temperatureF), oneLine);
  if (n < 0) {
    out[0] = '\0';
    return 0;
  }
  if (static_cast<size_t>(n) < outSize) {
    return static_cast<size_t>(n);
  }
  if (outSize < 2) {
    out[0] = '\0';
    return 0;
  }
  // The newline takes the last byte that fits, or the first byte of the character that byte is
  // in (at most 3 continuation bytes back).
  size_t end = outSize - 2;
  for (size_t back = 0;
       end > 0 && back < 3 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80; ++back) {
    --end;
  }
  out[end] = '\n';
  out[end + 1] = '\0';
  return end + 1;
}

#endif  // TANKALARM_CALIBRATION_LOG_H
