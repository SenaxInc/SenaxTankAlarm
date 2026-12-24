// Host tests for TankAlarm-112025-Server-BluesOpta/NwsHttp.h (requests to the National Weather
// Service: the dates it writes, the request's text, and the reader of its answers).
//
//   make -C tests/host/nws_http test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # ArduinoJson v7.4.3
//
// The reader is driven by a byte source that serves made-up answers in steps of any size and can
// fail or close at any offset.

#include "NwsHttp.h"

#include <stdarg.h>
#include <stdlib.h>

#include <string>

// ============================================================================
// Minimal test framework
// ============================================================================
static long gChecks = 0;
static long gFailures = 0;

static std::string fmtStr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static std::string fmtStr(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  va_list again;
  va_copy(again, ap);
  const int n = vsnprintf(nullptr, 0, fmt, ap);
  va_end(ap);
  std::string out(n > 0 ? (size_t)n : 0, '\0');
  if (n > 0) vsnprintf(&out[0], (size_t)n + 1, fmt, again);
  va_end(again);
  return out;
}

static void reportFailure(const char *file, int line, const char *expr, const std::string &detail) {
  ++gFailures;
  if (gFailures <= 200) {
    fprintf(stderr, "%s:%d: CHECK failed: %s%s%s\n", file, line, expr, detail.empty() ? "" : "  -- ",
            detail.c_str());
  }
}

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++gChecks;                                                                 \
    if (!(cond)) reportFailure(__FILE__, __LINE__, #cond, std::string());      \
  } while (0)

#define CHECK_MSG(cond, ...)                                                   \
  do {                                                                         \
    ++gChecks;                                                                 \
    if (!(cond)) reportFailure(__FILE__, __LINE__, #cond, fmtStr(__VA_ARGS__)); \
  } while (0)

// ============================================================================
// Byte source
// ============================================================================
struct Source {
  std::string data;
  size_t pos = 0;
  size_t step = 256;       // bytes per call (at most)
  long failAt = -1;        // return -1 once this offset is reached
  long closeAt = -1;       // return 0 once this offset is reached
  long calls = 0;
};

static int sourceRead(void *ctx, uint8_t *buf, size_t len) {
  Source *s = static_cast<Source *>(ctx);
  s->calls++;
  if (s->failAt >= 0 && s->pos >= (size_t)s->failAt) return -1;
  if (s->closeAt >= 0 && s->pos >= (size_t)s->closeAt) return 0;
  if (s->pos >= s->data.size()) return 0;
  size_t n = s->data.size() - s->pos;
  if (n > len) n = len;
  if (n > s->step) n = s->step;
  if (s->failAt >= 0 && s->pos + n > (size_t)s->failAt) n = (size_t)s->failAt - s->pos;
  if (s->closeAt >= 0 && s->pos + n > (size_t)s->closeAt) n = (size_t)s->closeAt - s->pos;
  if (n == 0) return s->failAt >= 0 ? -1 : 0;
  memcpy(buf, s->data.data() + s->pos, n);
  s->pos += n;
  return (int)n;
}

static std::string chunk(const std::string &body, size_t size, bool extensions) {
  std::string out;
  for (size_t i = 0; i < body.size(); i += size) {
    const std::string part = body.substr(i, size);
    out += fmtStr("%zx%s\r\n", part.size(), extensions ? ";name=value" : "");
    out += part;
    out += "\r\n";
  }
  out += "0\r\nX-Trailer: 1\r\n\r\n";
  return out;
}

static std::string readAllBody(NwsHttpReader &r) {
  std::string out;
  for (;;) {
    const int c = r.read();
    if (c < 0) break;
    out.push_back((char)c);
  }
  return out;
}

// ============================================================================
// Dates
// ============================================================================
static void testIso8601() {
  double e = 0.0;
  CHECK(nwsParseIso8601("2026-11-13T18:52:00+00:00", &e) && e == 1794595920.0);
  CHECK(nwsParseIso8601("2026-11-13T18:52:00Z", &e) && e == 1794595920.0);
  CHECK(nwsParseIso8601("2026-11-13T18:52:00.250Z", &e) && e == 1794595920.0);
  CHECK(nwsParseIso8601("2026-11-13T13:52:00-05:00", &e) && e == 1794595920.0);
  CHECK(nwsParseIso8601("2026-11-14T00:22:00+0530", &e) && e == 1794595920.0);
  CHECK(nwsParseIso8601("2024-02-29T00:00:00Z", &e) && e == 1709164800.0);
  CHECK(nwsParseIso8601("2016-12-31T23:59:60Z", &e) && e == 1483228799.0);  // leap second stays in its minute

  const char *bad[] = {"",
                       "2026-11-13",
                       "2026-11-13T18:52:00",          // no zone
                       "2026-11-13 18:52:00Z",
                       "2026-02-30T00:00:00Z",         // no such day
                       "2025-02-29T00:00:00Z",
                       "2026-13-01T00:00:00Z",
                       "2026-11-13T24:00:00Z",
                       "2026-11-13T18:60:00Z",
                       "2026-11-13T18:52:00+24:00",
                       "2026-11-13T18:52:00+00:00x",
                       "2026-11-13T18:52:00.Z",
                       "1999-12-31T23:59:59Z",
                       "2100-01-01T00:00:00Z",
                       "2026-1x-13T18:52:00Z"};
  for (const char *s : bad) CHECK_MSG(!nwsParseIso8601(s, &e), "accepted %s", s);
  CHECK(!nwsParseIso8601(nullptr, &e));

  // Every day of the years it takes, there and back, each a day after the one before
  int32_t before = nwsDaysFromCivil(1999, 12, 31);
  CHECK(before == 10956);
  for (int y = 2000; y <= 2099; ++y) {
    for (int m = 1; m <= 12; ++m) {
      const int days = m == 2 ? (y % 4 == 0 ? 29 : 28) : (m == 4 || m == 6 || m == 9 || m == 11 ? 30 : 31);
      for (int d = 1; d <= days; ++d) {
        const int32_t dn = nwsDaysFromCivil(y, m, d);
        int cy, cm, cd;
        nwsCivilFromDays(dn, &cy, &cm, &cd);
        CHECK_MSG(dn == before + 1 && cy == y && cm == m && cd == d, "%04d-%02d-%02d", y, m, d);
        before = dn;
      }
    }
  }
}

// ============================================================================
// Request
// ============================================================================
static void testRequest() {
  char req[512];
  const size_t n = nwsBuildGet(req, sizeof(req), "/points/1.5,-2.25", "a-client/1.0");
  CHECK(n == strlen(req));
  CHECK(strcmp(req,
               "GET /points/1.5,-2.25 HTTP/1.1\r\nHost: api.weather.gov\r\nUser-Agent: a-client/1.0\r\n"
               "Accept: application/geo+json\r\nAccept-Encoding: identity\r\nConnection: close\r\n\r\n") == 0);
  CHECK(nwsBuildGet(req, n + 1, "/points/1.5,-2.25", "a-client/1.0") == n);
  CHECK(nwsBuildGet(req, n, "/points/1.5,-2.25", "a-client/1.0") == 0);  // no room for its end
  CHECK(nwsBuildGet(req, sizeof(req), "/x", "") == 0);
  CHECK(nwsBuildGet(req, sizeof(req), "/x", nullptr) == 0);
  CHECK(nwsBuildGet(req, sizeof(req), "x", "ua") == 0);
  CHECK(nwsBuildGet(req, sizeof(req), nullptr, "ua") == 0);
  CHECK(nwsBuildGet(nullptr, sizeof(req), "/x", "ua") == 0);
}

// ============================================================================
// HTTP reader
// ============================================================================
static void testHttpFraming() {
  const std::string body = "{\"hello\":\"world\",\"n\":[1,2,3]}";
  const size_t steps[] = {1, 2, 3, 7, 64, 256};

  for (size_t step : steps) {
    // Content-Length (extra bytes after the body are not served)
    {
      Source s;
      s.step = step;
      s.data = "HTTP/1.1 200 OK\r\nContent-Type: application/geo+json\r\ncontent-length: " +
               std::to_string(body.size()) + "\r\n\r\n" + body + "GARBAGE";
      NwsHttpReader r;
      r.begin(sourceRead, &s, 1024);
      CHECK(r.readHead());
      CHECK(r.status == 200 && r.hasLength && !r.chunked && r.length == body.size());
      CHECK_MSG(readAllBody(r) == body, "step %zu", step);
      CHECK(r.bodyDone && !r.bodyError);
    }
    // Chunked, with extensions and trailers, odd chunk sizes
    for (size_t csize : {1u, 5u, 16u, 1000u}) {
      Source s;
      s.step = step;
      s.data = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\n" +
               chunk(body, csize, csize == 5);
      NwsHttpReader r;
      r.begin(sourceRead, &s, 1024);
      CHECK(r.readHead());
      CHECK(r.chunked && !r.hasLength);  // chunked wins over Content-Length
      CHECK_MSG(readAllBody(r) == body, "step %zu chunk %zu", step, csize);
      CHECK(r.bodyDone && !r.bodyError);
    }
    // Close-delimited
    {
      Source s;
      s.step = step;
      s.data = "HTTP/1.0 200 OK\r\nServer: x\r\n\r\n" + body;
      NwsHttpReader r;
      r.begin(sourceRead, &s, 1024);
      CHECK(r.readHead() && !r.hasLength && !r.chunked);
      CHECK(readAllBody(r) == body);
      CHECK(r.bodyDone && !r.bodyError);
    }
  }

  // Bare LF line endings, 100 Continue, long header lines, no reason phrase
  {
    Source s;
    s.data = "HTTP/1.1 100 Continue\n\nHTTP/1.1 404\nX-Long: " + std::string(1000, 'a') + "\nContent-Length: 2\n\nhi";
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK(r.readHead() && r.status == 404 && r.length == 2);
    CHECK(readAllBody(r) == "hi");
  }
  // Content-Length: 0
  {
    Source s;
    s.data = "HTTP/1.1 301 Moved Permanently\r\nLocation: https://api.weather.gov/x\r\nContent-Length: 0\r\n\r\n";
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK(r.readHead() && r.status == 301);
    CHECK(r.read() == -1 && r.bodyDone && !r.bodyError);
  }
  // Bad heads
  const char *badHeads[] = {"", "HTTP/1.1 200 OK\r\n", "HTTP/2 200\r\n\r\n", "HTTP/1.1 2x0 OK\r\n\r\n",
                            "SSH-2.0-OpenSSH\r\n\r\n", "HTTP/1.1 2000 OK\r\n\r\n"};
  for (const char *h : badHeads) {
    Source s;
    s.data = h;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK_MSG(!r.readHead(), "accepted head %s", h);
  }
  // Encodings the reader cannot decode end the body with an error
  const char *encoded[] = {"Content-Encoding: gzip\r\n", "Transfer-Encoding: gzip, chunked\r\n"};
  for (const char *h : encoded) {
    Source s;
    s.data = std::string("HTTP/1.1 200 OK\r\n") + h + "Content-Length: 4\r\n\r\nabcd";
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK(r.readHead());
    CHECK(r.read() == -1 && r.bodyError);
  }
  {
    Source s;
    s.data = "HTTP/1.1 200 OK\r\nContent-Encoding: identity\r\nContent-Length: 2\r\n\r\nok";
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK(r.readHead() && readAllBody(r) == "ok" && !r.bodyError);
  }
  // Content-Length overflow
  {
    Source s;
    s.data = "HTTP/1.1 200 OK\r\nContent-Length: 99999999999\r\n\r\nx";
    NwsHttpReader r;
    r.begin(sourceRead, &s, 1024);
    CHECK(r.readHead());
    CHECK(r.read() == -1 && r.bodyError);
  }
}

static void testHttpFailures() {
  const std::string body(300, 'b');
  const std::string lengthResp = "HTTP/1.1 200 OK\r\nContent-Length: 300\r\n\r\n" + body;
  const std::string chunkedResp = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk(body, 64, false);
  const size_t headLen = lengthResp.size() - body.size();
  const size_t cHeadLen = chunkedResp.find("\r\n\r\n") + 4;

  // A body cut short (peer close or error) is an error, never a complete body
  for (long cut = (long)headLen; cut < (long)lengthResp.size(); cut += 17) {
    for (int mode = 0; mode < 2; ++mode) {
      Source s;
      s.data = lengthResp;
      s.step = 9;
      if (mode == 0) s.closeAt = cut; else s.failAt = cut;
      NwsHttpReader r;
      r.begin(sourceRead, &s, 4096);
      CHECK(r.readHead());
      const std::string got = readAllBody(r);
      CHECK_MSG(r.bodyError && got.size() < body.size(), "cut %ld mode %d", cut, mode);
    }
  }
  // (the last-chunk line "0\r\n" ends 16 bytes before the end; trailers after it are never read)
  for (long cut = (long)cHeadLen; cut < (long)chunkedResp.size() - 16; cut += 3) {
    Source s;
    s.data = chunkedResp;
    s.closeAt = cut;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 4096);
    CHECK(r.readHead());
    readAllBody(r);
    CHECK_MSG(r.bodyError && !r.bodyDone, "chunked cut %ld", cut);
  }
  // A close-delimited body ends cleanly on close, but not on an error
  {
    Source s;
    s.data = "HTTP/1.1 200 OK\r\n\r\n" + body;
    s.failAt = (long)s.data.size() - 10;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 4096);
    CHECK(r.readHead());
    readAllBody(r);
    CHECK(r.bodyError);
  }
  // Head cut anywhere
  for (long cut = 0; cut < (long)headLen; ++cut) {
    Source s;
    s.data = lengthResp;
    s.closeAt = cut;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 4096);
    CHECK_MSG(!r.readHead(), "head cut %ld", cut);
  }
  // Body over the limit
  {
    Source s;
    s.data = chunkedResp;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 100);
    CHECK(r.readHead());
    CHECK(readAllBody(r).size() == 100 && r.bodyError);
  }
  // A body of exactly the limit is a whole one in each framing, read to its end; one byte more is not, and
  // of that one no more than the limit is given out. (step: the bytes that the source gives at a time.)
  for (const size_t step : {(size_t)1, (size_t)7, (size_t)256}) {
    for (const size_t size : {(size_t)1, (size_t)64, (size_t)100, (size_t)300}) {
      const std::string exact(size, 'e');
      const std::string responses[] = {
          "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n" + exact,
          "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk(exact, 64, false),
          "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk(exact, 1000, true),
          "HTTP/1.1 200 OK\r\n\r\n" + exact,
      };
      for (const std::string &response : responses) {
        for (const long over : {0L, 1L, -1L}) {
          Source s;
          s.data = response;
          s.step = step;
          NwsHttpReader r;
          r.begin(sourceRead, &s, (uint32_t)((long)size - over));  // the limit: the body's size, one less, one more
          CHECK(r.readHead());
          const std::string got = readAllBody(r);
          if (over == 1) {
            CHECK_MSG(got.size() == size - 1 && r.bodyError && !r.finishBody(), "size %zu step %zu", size, step);
          } else {
            CHECK_MSG(got == exact && r.bodyDone && !r.bodyError && r.finishBody(), "size %zu step %zu over %ld",
                      size, step, over);
          }
        }
      }
    }
  }
  // A limit of nothing: an empty body is whole, and any byte is too much.
  for (const char *empty : {"HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n",
                            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                            "HTTP/1.1 204 No Content\r\n\r\n"}) {
    Source s;
    s.data = empty;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 0);
    CHECK(r.readHead());
    CHECK_MSG(readAllBody(r).empty() && r.finishBody(), "%s", empty);
  }
  for (const char *one : {"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nx",
                          "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nx\r\n0\r\n\r\n",
                          "HTTP/1.1 200 OK\r\n\r\nx"}) {
    Source s;
    s.data = one;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 0);
    CHECK(r.readHead());
    CHECK_MSG(readAllBody(r).empty() && r.bodyError && !r.finishBody(), "%s", one);
  }
  // Malformed chunk framing
  const char *badChunks[] = {"zz\r\nab\r\n0\r\n\r\n", "2\r\nabX\r\n0\r\n\r\n", "\r\n", "FFFFFFFFF\r\n"};
  for (const char *c : badChunks) {
    Source s;
    s.data = std::string("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n") + c;
    NwsHttpReader r;
    r.begin(sourceRead, &s, 4096);
    CHECK(r.readHead());
    readAllBody(r);
    CHECK_MSG(r.bodyError, "chunk %s", c);
  }
  // A source that misbehaves (claims more bytes than asked) is an error
  {
    struct Liar {
      static int read(void *, uint8_t *, size_t len) { return (int)len + 1; }
    };
    NwsHttpReader r;
    r.begin(Liar::read, nullptr, 4096);
    CHECK(!r.readHead() && r.ioError);
  }
}

static DeserializationError parseFramed(const std::string &resp, long closeAt, long failAt, uint32_t bodyMax = 4096) {
  Source s;
  s.data = resp;
  s.step = 3;
  s.closeAt = closeAt;
  s.failAt = failAt;
  NwsHttpReader r;
  r.begin(sourceRead, &s, bodyMax);
  if (!r.readHead()) return DeserializationError::InvalidInput;
  JsonDocument filter, doc;
  filter["features"][0]["properties"]["stationIdentifier"] = true;
  return nwsParseBody(r, filter, doc);
}

// A JSON value can close before its body does; the framing must still complete
static void testBodyFraming() {
  const std::string json = "{\"features\":[{\"properties\":{\"stationIdentifier\":\"KDCA\"}}]}";
  const std::string len = std::to_string(json.size());
  const std::string chunkedHead = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";

  // Complete bodies, also with whitespace after the JSON value
  CHECK(parseFramed("HTTP/1.1 200 OK\r\nContent-Length: " + len + "\r\n\r\n" + json, -1, -1) == DeserializationError::Ok);
  CHECK(parseFramed("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(json.size() + 1) + "\r\n\r\n" + json + "\n", -1, -1) ==
        DeserializationError::Ok);
  CHECK(parseFramed(chunkedHead + chunk(json + "\n", 7, false), -1, -1) == DeserializationError::Ok);
  CHECK(parseFramed("HTTP/1.1 200 OK\r\n\r\n" + json, -1, -1) == DeserializationError::Ok);

  // Content-Length promises more than arrives
  const std::string longer = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(json.size() + 10) + "\r\n\r\n" + json;
  CHECK(parseFramed(longer, -1, -1) == DeserializationError::IncompleteInput);
  // Chunked body without its last chunk, cut at every point after the JSON value
  const std::string full = chunkedHead + chunk(json, json.size(), false);
  const std::string noLast = chunkedHead + fmtStr("%zx\r\n", json.size()) + json + "\r\n";
  CHECK(parseFramed(noLast, -1, -1) == DeserializationError::IncompleteInput);
  const size_t jsonEnd = full.find(json) + json.size();
  const size_t lastChunkEnd = full.find("0\r\n", jsonEnd) + 3;
  for (size_t cut = jsonEnd; cut < lastChunkEnd; ++cut) {
    CHECK_MSG(parseFramed(full, (long)cut, -1) == DeserializationError::IncompleteInput, "cut %zu", cut);
    CHECK_MSG(parseFramed(full, -1, (long)cut) == DeserializationError::IncompleteInput, "fail %zu", cut);
  }
  CHECK(parseFramed(full, (long)lastChunkEnd, -1) == DeserializationError::Ok);  // trailers are not needed
  // An answer of exactly the limit is taken, in each framing, and one that is a byte longer is not: neither
  // where the byte is of the JSON value, nor where it is white space after it.
  for (const std::string &text : {json, json + "\n", json + "  \r\n"}) {
    const uint32_t size = (uint32_t)text.size();
    const std::string framed[] = {
        "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n" + text,
        chunkedHead + chunk(text, 7, false),
        chunkedHead + chunk(text, text.size(), true),
        "HTTP/1.1 200 OK\r\n\r\n" + text,
    };
    for (const std::string &response : framed) {
      CHECK(parseFramed(response, -1, -1, size) == DeserializationError::Ok);
      CHECK(parseFramed(response, -1, -1, size + 1) == DeserializationError::Ok);
      CHECK(parseFramed(response, -1, -1, size - 1) != DeserializationError::Ok);
    }
  }
  // A close-delimited body ended by an error rather than a close
  const std::string closeDelim = "HTTP/1.1 200 OK\r\n\r\n" + json + "   ";
  CHECK(parseFramed(closeDelim, -1, (long)closeDelim.size() - 1) == DeserializationError::IncompleteInput);
}

int main() {
  testIso8601();
  testRequest();
  testHttpFraming();
  testHttpFailures();
  testBodyFraming();

  printf("nws_http: %ld checks, %ld failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
