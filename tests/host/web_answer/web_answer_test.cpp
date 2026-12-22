// Host tests for TankAlarm_WebAnswer.h and for the functions of the server and the viewer sketch
// that send with it: the pages, the stylesheet and the pieces of a CSV file. See ../README.md.
//
// The browser is a stand-in for the core's EthernetClient that behaves as the Opta's does: a write
// waits up to 1.5 s for room and comes back with what was taken, perhaps nothing. The clock moves by
// as much, so the tests see how long an answer would hold loop(), which the watchdog allows 30 s.

#include <Arduino.h>

#include <string>
#include <vector>

#include <ArduinoJson.h>

#include <TankAlarm_WebAnswer.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                          \
  do {                                                       \
    ++checks;                                                \
    if (!(cond)) {                                           \
      ++failures;                                            \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                        \
  } while (0)

static unsigned long clockMs = 1000;
unsigned long millis() { return clockMs; }

static const unsigned long WRITE_WAIT_MS = 1500;  // SOCKET_TIMEOUT in the core's MbedClient.cpp
static const size_t BLOCK = 512;                  // what goes out in one write
static const size_t NEVER = (size_t)-1;

struct EthernetClient {
  std::string got;             // what the browser received
  std::vector<size_t> writes;  // what each write took
  size_t silentAfter = NEVER;  // it takes no more once it has this many bytes
  int comesBackAfter = -1;     // ... until so many writes took nothing (-1: it never comes back)
  size_t atMost = NEVER;       // it takes at most so much of a write
  unsigned long eachMs = 0;    // how long a write that is taken waits for room
  unsigned long emptyMs = WRITE_WAIT_MS;  // how long one that takes nothing waits (0: closed)
  int empty = 0;

  size_t write(const uint8_t *data, size_t length) {
    size_t part = length < atMost ? length : atMost;
    if (silentAfter != NEVER) {
      const size_t room = got.size() < silentAfter ? silentAfter - got.size() : 0;
      if (part > room) part = room;
    }
    if (part == 0) {
      clockMs += emptyMs;
      if (++empty == comesBackAfter) silentAfter = NEVER;
    } else {
      clockMs += eachMs;
    }
    got.append(reinterpret_cast<const char *>(data), part);
    writes.push_back(part);
    return part;
  }

  // The head of an answer: it always finds room in the empty send buffer of a new connection.
  void print(const char *text) { head += text; }
  void print(const __FlashStringHelper *text) { print(reinterpret_cast<const char *>(text)); }
  void println(const char *text) { head += std::string(text) + "\r\n"; }
  void println(const __FlashStringHelper *text) { println(reinterpret_cast<const char *>(text)); }
  void println(size_t number) { head += std::to_string(number) + "\r\n"; }
  void println() { head += "\r\n"; }
  std::string head;

  // The length that the head promises
  size_t promised() const {
    const size_t at = head.find("Content-Length: ");
    return at == std::string::npos ? NEVER : (size_t)atol(head.c_str() + at + 16);
  }
};

typedef TankAlarmWebAnswer<EthernetClient> Answer;

static const char STYLE_CSS[] = "body{margin:0}.spinner{width:40px}";

#include <web_answer_server.inc>
#include <web_answer_viewer.inc>

// The same figures at every run
static uint32_t seed = 1;
static size_t upTo(size_t most) {
  seed = seed * 1664525u + 1013904223u;
  return (seed >> 8) % (most + 1);
}

static std::string someText(size_t length) {
  std::string text(length, ' ');
  for (char &c : text) c = (char)('a' + upTo(25));
  return text;
}

// What was handed over arrives as it was, in whole blocks and a rest, however it is cut.
static void everythingArrives() {
  for (size_t length = 0; length <= 3 * BLOCK + 2; ++length) {
    const std::string text = someText(length);
    EthernetClient browser;
    Answer answer(browser);
    size_t at = 0;
    while (at < length) {
      const size_t part = 1 + upTo(upTo(9) == 0 ? 1200 : 40);
      const size_t now = part < length - at ? part : length - at;
      if (now == 1) {
        answer.write((uint8_t)text[at]);
      } else {
        answer.text(text.data() + at, now);
      }
      at += now;
    }
    CHECK(answer.end());
    CHECK(browser.got == text);
    CHECK(browser.writes.size() == (length + BLOCK - 1) / BLOCK);
    for (size_t i = 0; i + 1 < browser.writes.size(); ++i) CHECK(browser.writes[i] == BLOCK);
  }
}

// A JSON document's text, which comes character by character.
static void aDocumentArrives() {
  for (size_t length = 0; length <= 2 * BLOCK + 40; ++length) {
    JsonDocument doc;
    doc["name"] = "North \"A\"\n";
    doc["level"] = 47.5f;
    doc["at"] = (uint32_t)1782043200;
    doc["note"] = someText(length);
    std::string text;
    serializeJson(doc, text);

    EthernetClient browser;
    Answer answer(browser);
    CHECK(serializeJson(doc, answer) == text.size());
    CHECK(answer.end());
    CHECK(browser.got == text);
    CHECK(browser.writes.size() == (text.size() + BLOCK - 1) / BLOCK);
  }
}

// A browser that goes silent holds loop() for four writes, whatever is still to be sent.
static void aSilentBrowserIsGivenUp() {
  const std::string text = someText(120000);
  for (size_t taken : {size_t(0), size_t(1), size_t(511), size_t(512), size_t(513), size_t(1072), size_t(50000)}) {
    EthernetClient browser;
    browser.silentAfter = taken;
    const unsigned long before = clockMs;
    Answer answer(browser);
    answer.text(text.data(), text.size());
    CHECK(!answer.end());
    CHECK(browser.got == text.substr(0, taken));
    CHECK(browser.empty == TANKALARM_WEB_ANSWER_TRIES);
    CHECK(clockMs - before == TANKALARM_WEB_ANSWER_TRIES * WRITE_WAIT_MS);
    // Nothing is offered to it any more.
    const size_t writes = browser.writes.size();
    answer.text("more");
    CHECK(!answer.end());
    CHECK(browser.writes.size() == writes);
  }
}

// One that has closed the connection costs no time at all.
static void aClosedConnectionIsGivenUp() {
  EthernetClient browser;
  browser.silentAfter = 1000;
  browser.emptyMs = 0;
  const std::string text = someText(40000);
  const unsigned long before = clockMs;
  Answer answer(browser);
  answer.text(text.data(), text.size());
  CHECK(!answer.end());
  CHECK(clockMs == before);
  CHECK(browser.empty == TANKALARM_WEB_ANSWER_TRIES);
}

// One that takes nothing for a while, because a packet was lost, still gets everything, once.
static void aBrowserThatComesBackGetsAll() {
  const std::string text = someText(5000);
  for (size_t silentAfter = 0; silentAfter < text.size(); silentAfter += 97) {
    for (int empty = 1; empty < TANKALARM_WEB_ANSWER_TRIES; ++empty) {
      EthernetClient browser;
      browser.silentAfter = silentAfter;
      browser.comesBackAfter = empty;
      Answer answer(browser);
      answer.text(text.data(), text.size());
      CHECK(answer.end());
      CHECK(browser.got == text);
    }
  }
  // A write that is taken in part goes on with the rest.
  for (size_t atMost : {size_t(1), size_t(7), size_t(300), size_t(511)}) {
    EthernetClient browser;
    browser.atMost = atMost;
    Answer answer(browser);
    answer.text(text.data(), text.size());
    CHECK(answer.end());
    CHECK(browser.got == text);
  }
}

// One that takes a little at a time cannot hold loop() until the watchdog bites either.
static void aSlowBrowserHasItsLimit() {
  const std::string text = someText(120000);
  EthernetClient browser;
  browser.eachMs = 1400;
  const unsigned long before = clockMs;
  Answer answer(browser);
  answer.text(text.data(), text.size());
  CHECK(!answer.end());
  CHECK(clockMs - before >= TANKALARM_WEB_ANSWER_MAX_MS);
  CHECK(clockMs - before <= TANKALARM_WEB_ANSWER_MAX_MS + WRITE_WAIT_MS);
  CHECK(browser.got == text.substr(0, browser.got.size()));

  // An answer that is done just before the limit is whole.
  EthernetClient quicker;
  quicker.eachMs = 1400;
  Answer shorter(quicker);
  shorter.text(text.data(), 14 * BLOCK);
  CHECK(shorter.end());
  CHECK(quicker.got.size() == 14 * BLOCK);
}

// --- The server's pages ---

static const std::string kHead = "<!DOCTYPE html><html><head><title>t</title></head>";
static const std::string kSpinner = "<div id=\"loading-overlay\"><div class=\"spinner\"></div></div>";

static std::string served(const std::string &page, bool overlay = false) {
  EthernetClient browser;
  serveFile(browser, page.c_str(), overlay);
  CHECK(browser.head.compare(0, 17, "HTTP/1.1 200 OK\r\n") == 0);
  CHECK(browser.head.find("Content-Type: text/html\r\n") != std::string::npos);
  CHECK(browser.head.compare(browser.head.size() - 4, 4, "\r\n\r\n") == 0);
  CHECK(browser.promised() == browser.got.size());
  return browser.got;
}

// The page with a spinner: its markup right behind the body tag, and `rest` from where the script
// that takes the spinner away stands. The script itself is checked for what it has to name.
static void checkSpinner(const std::string &got, const std::string &front, const std::string &middle,
                         const std::string &rest) {
  const std::string begin = front + kSpinner + middle + "<script>";
  CHECK(got.compare(0, begin.size(), begin) == 0);
  const std::string end = "</script>" + rest;
  CHECK(got.size() > begin.size() + end.size());
  if (got.size() <= begin.size() + end.size()) return;
  CHECK(got.compare(got.size() - end.size(), end.size(), end) == 0);
  const std::string script = got.substr(begin.size(), got.size() - end.size() - begin.size());
  CHECK(script.find("loading-overlay") != std::string::npos);
  CHECK(script.find("</script>") == std::string::npos);
}

static void aPageGetsItsSpinner() {
  checkSpinner(served(kHead + "<body><main>Hello</main></body></html>"), kHead + "<body>", "<main>Hello</main>",
               "</body></html>");
  // The body tag may say more, and a script in the page may write "</body>": the last one counts.
  checkSpinner(served(kHead + "<body data-theme=\"light\"><script>w('</body>')</script></body></html>"),
               kHead + "<body data-theme=\"light\">", "<script>w('</body>')</script>", "</body></html>");
  checkSpinner(served(kHead + "<body></body></html>"), kHead + "<body>", "", "</body></html>");
  // Without an end of the body the script stands at the end.
  checkSpinner(served(kHead + "<body>Hello"), kHead + "<body>", "Hello", "");
}

static void aPageGoesOutAsItIs() {
  // One with a spinner of its own, one without a body, and an empty one
  for (const std::string &page : {kHead + "<body>" + kSpinner + "Hello</body></html>", std::string("Hello"),
                                  kHead + "<body", std::string()}) {
    CHECK(served(page) == page);
    CHECK(served(page, true) == page);
  }
  // A long one, unless the caller asks for the spinner
  const std::string begin = kHead + "<body>", end = "</body></html>";
  const std::string fits = someText(PAGE_OVERLAY_MAX_BYTES - begin.size() - end.size());
  checkSpinner(served(begin + fits + end), begin, fits, end);
  CHECK(served(begin + fits + "x" + end) == begin + fits + "x" + end);
  checkSpinner(served(begin + fits + "x" + end, true), begin, fits + "x", end);
}

static void aPageStopsWithItsBrowser() {
  const std::string page = kHead + "<body>" + someText(60000) + "</body></html>";
  const std::string whole = served(page, true);
  EthernetClient browser;
  browser.silentAfter = 1072;
  const unsigned long before = clockMs;
  serveFile(browser, page.c_str(), true);
  CHECK(browser.got == whole.substr(0, 1072));
  CHECK(clockMs - before == TANKALARM_WEB_ANSWER_TRIES * WRITE_WAIT_MS);
}

static void theStylesheetArrives() {
  EthernetClient browser;
  serveCss(browser);
  CHECK(browser.got == STYLE_CSS);
  CHECK(browser.promised() == browser.got.size());
  CHECK(browser.head.find("Content-Type: text/css\r\n") != std::string::npos);
}

// --- The server's CSV file, whose length the head does not tell ---

// The text of an answer that came in chunks. `whole` when the last chunk came too.
static std::string unchunked(const std::string &sent, bool &whole) {
  std::string text;
  size_t at = 0;
  whole = false;
  while (at < sent.size()) {
    char *end = nullptr;
    const size_t length = strtoul(sent.c_str() + at, &end, 16);
    const size_t from = (size_t)(end - sent.c_str());
    if (sent.compare(from, 2, "\r\n") != 0) return "no length";
    if (length == 0) {
      whole = sent.substr(from) == "\r\n\r\n";
      return text;
    }
    if (from + 2 + length + 2 > sent.size()) return "cut off";
    text += sent.substr(from + 2, length);
    if (sent.compare(from + 2 + length, 2, "\r\n") != 0) return "no end";
    at = from + 2 + length + 2;
  }
  return text;
}

static void theCsvFileArrives() {
  EthernetClient browser;
  std::string text;
  {
    Answer answer(browser);
    for (size_t length : {size_t(1), size_t(15), size_t(16), size_t(39), size_t(255), size_t(256), size_t(640)}) {
      const std::string line = someText(length - 1) + "\n";
      sendChunk(answer, line.c_str(), line.size());
      text += line;
    }
    sendChunk(answer, "", 0);  // would end the answer
    sendChunk(answer, nullptr, 5);
    endChunkedResponse(answer);
  }
  bool whole = false;
  CHECK(unchunked(browser.got, whole) == text);
  CHECK(whole);

  // Sixty long lines hold loop() no longer than one when the browser is gone.
  EthernetClient silent;
  silent.silentAfter = 700;
  const unsigned long before = clockMs;
  {
    Answer answer(silent);
    const std::string line = someText(600) + "\n";
    for (int i = 0; i < 60; ++i) sendChunk(answer, line.c_str(), line.size());
    endChunkedResponse(answer);
  }
  CHECK(clockMs - before == TANKALARM_WEB_ANSWER_TRIES * WRITE_WAIT_MS);
}

// --- The viewer's pages ---

static void theViewersPageArrives() {
  const std::string page = kHead + "<body>" + someText(12000) + "</body></html>";
  EthernetClient browser;
  sendHtmlPage(browser, page.c_str());
  CHECK(browser.got == page);
  CHECK(browser.promised() == page.size());

  EthernetClient silent;
  silent.silentAfter = 1072;
  const unsigned long before = clockMs;
  sendHtmlPage(silent, page.c_str());
  CHECK(clockMs - before == TANKALARM_WEB_ANSWER_TRIES * WRITE_WAIT_MS);
}

int main() {
  everythingArrives();
  aDocumentArrives();
  aSilentBrowserIsGivenUp();
  aClosedConnectionIsGivenUp();
  aBrowserThatComesBackGetsAll();
  aSlowBrowserHasItsLimit();
  aPageGetsItsSpinner();
  aPageGoesOutAsItIs();
  aPageStopsWithItsBrowser();
  theStylesheetArrives();
  theCsvFileArrives();
  theViewersPageArrives();

  if (failures != 0) {
    printf("web_answer: %d of %d checks FAILED\n", failures, checks);
    return 1;
  }
  printf("web_answer: all %d checks passed\n", checks);
  return 0;
}
