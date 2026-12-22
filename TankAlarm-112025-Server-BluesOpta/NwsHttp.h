// NwsHttp.h - what a request to the National Weather Service (api.weather.gov) needs apart from
// the connection: the request's text, a reader for the answer, and the service's dates (server)
//
// The reader decodes Content-Length, chunked and close-delimited bodies from any byte source and
// hands them to ArduinoJson as they come in, so an answer of 130 KB needs no room of its own.
// This header has no Arduino or mbed dependency: tests/host/nws_http drives it with answers
// made up for each case.

#ifndef TANKALARM_NWS_HTTP_H
#define TANKALARM_NWS_HTTP_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <ArduinoJson.h>

#define NWS_HOST "api.weather.gov"
#define NWS_PORT 443

#ifndef NWS_HTTP_BUF
#define NWS_HTTP_BUF 256               // bytes read from the socket at a time
#endif
#ifndef NWS_HTTP_LINE_MAX
#define NWS_HTTP_LINE_MAX 192          // longer header lines are cut (only status, length and encodings are read)
#endif
#ifndef NWS_HTTP_BODY_MAX
#define NWS_HTTP_BODY_MAX 524288UL     // a body longer than this is abandoned (a forecast is about 130 KB)
#endif

// ============================================================================
// Dates (UTC, no mktime/TZ dependence)
// ============================================================================

static inline int32_t nwsDaysFromCivil(int y, int m, int d) {
  // Howard Hinnant's days_from_civil
  y -= (m <= 2) ? 1 : 0;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = y - era * 400;
  const int mp = (m > 2) ? m - 3 : m + 9;
  const int doy = (153 * mp + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (int32_t)(era * 146097 + doe - 719468);
}

static inline void nwsCivilFromDays(int32_t dn, int *y, int *m, int *d) {
  const int32_t z = dn + 719468;
  const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int32_t doe = z - era * 146097;
  const int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int32_t mp = (5 * doy + 2) / 153;
  const int32_t dd = doy - (153 * mp + 2) / 5 + 1;
  const int32_t mm = (mp < 10) ? mp + 3 : mp - 9;
  *y = (int)(yoe + era * 400 + (mm <= 2 ? 1 : 0));
  *m = (int)mm;
  *d = (int)dd;
}

static inline bool nwsDigits(const char *s, int n, int *out) {
  int v = 0;
  for (int i = 0; i < n; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (s[i] - '0');
  }
  *out = v;
  return true;
}

// "2026-11-13T18:52:00+00:00", "...Z", "...T18:52:00.25Z" or "...-05:00" -> UTC epoch seconds.
// Rejects anything else, including impossible dates (Feb 30) and years outside 2000-2099.
static inline bool nwsParseIso8601(const char *s, double *epoch) {
  if (!s || !epoch) return false;
  int y, mo, d, h, mi, se;
  if (!nwsDigits(s, 4, &y) || s[4] != '-' || !nwsDigits(s + 5, 2, &mo) || s[7] != '-' ||
      !nwsDigits(s + 8, 2, &d) || (s[10] != 'T' && s[10] != 't') || !nwsDigits(s + 11, 2, &h) ||
      s[13] != ':' || !nwsDigits(s + 14, 2, &mi) || s[16] != ':' || !nwsDigits(s + 17, 2, &se)) {
    return false;
  }
  if (y < 2000 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return false;
  const char *p = s + 19;
  if (*p == '.') {
    ++p;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') ++p;
  }
  long offset = 0;
  if (*p == 'Z' || *p == 'z') {
    ++p;
  } else if (*p == '+' || *p == '-') {
    const long sign = (*p == '-') ? -1 : 1;
    int oh, om;
    ++p;
    if (!nwsDigits(p, 2, &oh)) return false;
    p += 2;
    if (*p == ':') ++p;
    if (!nwsDigits(p, 2, &om)) return false;
    p += 2;
    if (oh > 23 || om > 59) return false;
    offset = sign * (oh * 3600L + om * 60L);
  } else {
    return false;
  }
  if (*p != '\0') return false;
  const int32_t dn = nwsDaysFromCivil(y, mo, d);
  int cy, cm, cd;
  nwsCivilFromDays(dn, &cy, &cm, &cd);
  if (cy != y || cm != mo || cd != d) return false;
  if (se == 60) se = 59;  // a leap second stays in its minute
  *epoch = (double)dn * 86400.0 + h * 3600.0 + mi * 60.0 + se - (double)offset;
  return true;
}

// ============================================================================
// Request
// ============================================================================

// Returns the request length, or 0 when it does not fit. NWS refuses requests
// without a User-Agent (403). identity: the reader cannot decompress.
static inline size_t nwsBuildGet(char *out, size_t cap, const char *path, const char *userAgent) {
  if (!out || !path || path[0] != '/' || !userAgent || userAgent[0] == '\0') return 0;
  const int n = snprintf(out, cap,
                         "GET %s HTTP/1.1\r\nHost: " NWS_HOST "\r\nUser-Agent: %s\r\n"
                         "Accept: application/geo+json\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n",
                         path, userAgent);
  return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

// ============================================================================
// HTTP/1.1 response reader
// ============================================================================

// The byte source: returns bytes read (> 0), 0 when the peer closed, < 0 on an error or timeout
typedef int (*NwsReadFn)(void *ctx, uint8_t *buf, size_t len);

enum NwsChunkState : uint8_t { NWS_CHUNK_SIZE = 0, NWS_CHUNK_DATA, NWS_CHUNK_CRLF, NWS_CHUNK_DONE };

static inline bool nwsStartsWithNoCase(const char *s, const char *prefix) {
  for (; *prefix; ++s, ++prefix) {
    char a = *s, b = *prefix;
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

static inline bool nwsContainsNoCase(const char *s, const char *word) {
  const size_t n = strlen(word);
  for (; *s; ++s) {
    if (nwsStartsWithNoCase(s, word)) return true;
  }
  return n == 0;
}

// Reads the status line and headers, then serves the body to ArduinoJson
// (read()/readBytes() is its custom-reader contract). The body ends at its
// Content-Length, at the last chunk, or when the peer closes; bodyError is set
// for a framing error, a body cut short, an encoding it cannot decode, or more
// than bodyMax bytes, and the body then ends early so the JSON parse fails.
// A body of exactly bodyMax bytes is a whole one: only a byte of it beyond
// that is too much, so its end is still read where the limit is reached.
struct NwsHttpReader {
  NwsReadFn fn;
  void *ctx;
  uint8_t buf[NWS_HTTP_BUF];
  uint16_t pos, len;
  bool eof, ioError;
  int status;
  bool chunked, hasLength, bodyError, bodyDone;
  uint8_t chunkState;
  uint32_t length, chunkLeft, bodyRead, bodyMax;

  NwsHttpReader() { begin(nullptr, nullptr, 0); }

  void begin(NwsReadFn f, void *c, uint32_t maxBody) {
    fn = f;
    ctx = c;
    pos = len = 0;
    eof = ioError = false;
    status = 0;
    chunked = hasLength = bodyError = bodyDone = false;
    chunkState = NWS_CHUNK_SIZE;
    length = chunkLeft = bodyRead = 0;
    bodyMax = maxBody;
  }

  int rawByte() {
    if (pos >= len) {
      if (eof || ioError || !fn) return -1;
      const int got = fn(ctx, buf, sizeof(buf));
      if (got == 0) { eof = true; return -1; }
      if (got < 0 || got > (int)sizeof(buf)) { ioError = true; return -1; }
      pos = 0;
      len = (uint16_t)got;
    }
    return buf[pos++];
  }

  // One line without its CR/LF. A line longer than cap-1 is cut, and the rest
  // is skipped. False when the input ends before the '\n'.
  bool readLine(char *line, size_t cap) {
    size_t n = 0;
    for (;;) {
      const int c = rawByte();
      if (c < 0) {
        if (cap > 0) line[n < cap ? n : cap - 1] = '\0';
        return false;
      }
      if (c == '\n') break;
      if (c == '\r') continue;
      if (n + 1 < cap) line[n++] = (char)c;
    }
    if (cap > 0) line[n] = '\0';
    return true;
  }

  // Status line and headers; skips 1xx interim responses. False on a malformed or cut-off head.
  bool readHead() {
    char line[NWS_HTTP_LINE_MAX];
    for (;;) {
      if (!readLine(line, sizeof(line))) return false;
      int code = 0;
      if (strncmp(line, "HTTP/1.", 7) != 0 || (line[7] != '0' && line[7] != '1') || line[8] != ' ' ||
          !nwsDigits(line + 9, 3, &code) || (line[12] != ' ' && line[12] != '\0')) {
        return false;
      }
      status = code;
      chunked = hasLength = false;
      length = 0;
      bool badEncoding = false;
      for (;;) {
        if (!readLine(line, sizeof(line))) return false;
        if (line[0] == '\0') break;
        if (nwsStartsWithNoCase(line, "content-length:")) {
          const char *v = line + 15;
          while (*v == ' ' || *v == '\t') ++v;
          uint32_t value = 0;
          bool any = false;
          for (; *v >= '0' && *v <= '9'; ++v) {
            const uint32_t digit = (uint32_t)(*v - '0');
            if (value > (UINT32_MAX - digit) / 10u) { badEncoding = true; break; }
            value = value * 10u + digit;
            any = true;
          }
          if (!any) badEncoding = true;
          length = value;
          hasLength = true;
        } else if (nwsStartsWithNoCase(line, "transfer-encoding:")) {
          const char *v = line + 18;
          chunked = nwsContainsNoCase(v, "chunked");
          if (nwsContainsNoCase(v, "gzip") || nwsContainsNoCase(v, "deflate") || nwsContainsNoCase(v, "compress")) {
            badEncoding = true;
          }
        } else if (nwsStartsWithNoCase(line, "content-encoding:")) {
          const char *v = line + 17;
          while (*v == ' ' || *v == '\t') ++v;
          if (*v != '\0' && !nwsStartsWithNoCase(v, "identity")) badEncoding = true;
        }
      }
      if (status >= 100 && status < 200) continue;
      if (chunked) hasLength = false;  // RFC 7230 3.3.3: chunked wins over Content-Length
      bodyError = badEncoding;
      bodyDone = badEncoding || (hasLength && length == 0);
      return true;
    }
  }

  bool readChunkSize() {
    char line[40];
    if (!readLine(line, sizeof(line))) return false;
    uint32_t size = 0;
    bool any = false;
    for (const char *p = line; *p && *p != ';' && *p != ' ' && *p != '\t'; ++p) {
      int v;
      if (*p >= '0' && *p <= '9') v = *p - '0';
      else if (*p >= 'a' && *p <= 'f') v = *p - 'a' + 10;
      else if (*p >= 'A' && *p <= 'F') v = *p - 'A' + 10;
      else return false;
      if (size > 0x00FFFFFFu) return false;
      size = (size << 4) | (uint32_t)v;
      any = true;
    }
    if (!any) return false;
    chunkLeft = size;
    return true;
  }

  int read() {
    if (bodyDone || bodyError) return -1;
    if (chunked) {
      for (;;) {
        if (chunkState == NWS_CHUNK_SIZE) {
          if (!readChunkSize()) { bodyError = true; return -1; }
          if (chunkLeft == 0) {
            chunkState = NWS_CHUNK_DONE;  // trailers are not read: the socket is closed next
            bodyDone = true;
            return -1;
          }
          chunkState = NWS_CHUNK_DATA;
        }
        if (chunkState == NWS_CHUNK_DATA) {
          if (chunkLeft == 0) {
            chunkState = NWS_CHUNK_CRLF;
            continue;
          }
          if (bodyRead >= bodyMax) { bodyError = true; return -1; }  // a chunk with more
          const int c = rawByte();
          if (c < 0) { bodyError = true; return -1; }
          chunkLeft--;
          bodyRead++;
          return c;
        }
        if (chunkState == NWS_CHUNK_CRLF) {
          char line[8];
          if (!readLine(line, sizeof(line)) || line[0] != '\0') { bodyError = true; return -1; }
          chunkState = NWS_CHUNK_SIZE;
          continue;
        }
        bodyDone = true;
        return -1;
      }
    }
    if (hasLength) {
      if (bodyRead >= length) { bodyDone = true; return -1; }
      if (bodyRead >= bodyMax) { bodyError = true; return -1; }  // a length of more
      const int c = rawByte();
      if (c < 0) { bodyError = true; return -1; }
      bodyRead++;
      return c;
    }
    const int c = rawByte();  // close-delimited
    if (c < 0) {
      if (ioError) bodyError = true;
      else bodyDone = true;
      return -1;
    }
    if (bodyRead >= bodyMax) { bodyError = true; return -1; }  // the peer sends more
    bodyRead++;
    return c;
  }

  size_t readBytes(char *dst, size_t n) {
    size_t i = 0;
    for (; i < n; ++i) {
      const int c = read();
      if (c < 0) break;
      dst[i] = (char)c;
    }
    return i;
  }

  // Reads what is left of the body and reports whether it ended where its framing
  // says: Content-Length reached, the last chunk read, or the peer closing.
  bool finishBody() {
    while (read() >= 0) {
    }
    return bodyDone && !bodyError;
  }
};

// Parses the body through filter. Ok only when the JSON value is complete and the
// body then ends as its framing says: a JSON value can close before a cut-off
// Content-Length body or a chunked body without its last chunk does.
static inline DeserializationError nwsParseBody(NwsHttpReader &r, JsonDocument &filter, JsonDocument &doc) {
  DeserializationError err = deserializeJson(doc, r, DeserializationOption::Filter(filter));
  if (err == DeserializationError::Ok && !r.finishBody()) err = DeserializationError::IncompleteInput;
  return err;
}

#endif  // TANKALARM_NWS_HTTP_H
