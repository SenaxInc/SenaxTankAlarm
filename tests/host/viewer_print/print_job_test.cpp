// Host tests for the viewer's daily print job: checkDailyPrint(), sendDailyPrintJob() and
// connectPrinter() in TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino.
//
//   - The page as the printer gets it.
//   - Once a day, from its hour on. One that failed is tried again after 15 minutes.
//   - A printer that is off, or that takes nothing more in the middle of the page, does not hold the
//     viewer until its watchdog restarts it. (Up to v2.3.1 the first did: the connect waits for
//     about 31 s, the watchdog for 30.)
//
// The code under test is the sketch's own text: ../tools/lift_from_sketch.py and
// ../ftp_transfer/lift_blocks.py copy it, by name, into the build folder. The clock, the watchdog,
// the ticker and the printer are the test's.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <chrono>
#include <string>
#include <vector>

#include "Arduino.h"  // the web_answer suite's stub

static int failures = 0, checks = 0;
#define CHECK(cond)                                                              \
  do {                                                                           \
    ++checks;                                                                    \
    if (!(cond)) {                                                               \
      ++failures;                                                                \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);  \
    }                                                                            \
  } while (0)

// --- Time, and what happens in it ---

static double now = 0.0;                 // Notehub's time
static uint64_t uptimeMs = 0;
static uint64_t lastKickMs = 0;
static std::vector<uint64_t> restarts;   // when the watchdog ran out
static bool watchdogRuns = false;
unsigned long millis() { return (unsigned long)uptimeMs; }

struct MbedWatchdogHelper {
  void kick() { lastKickMs = uptimeMs; }
};
static MbedWatchdogHelper mbedWatchdog;

namespace mbed {
typedef void (*Callback)();
static Callback callback(void (*function)()) { return function; }
struct Ticker {
  static Ticker *running;
  Callback function = nullptr;
  uint64_t everyMs = 0, nextMs = 0;
  void attach(Callback f, std::chrono::microseconds every) {
    function = f;
    everyMs = (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(every).count();
    nextMs = uptimeMs + everyMs;
    running = this;
  }
  void detach() {
    if (running == this) running = nullptr;
  }
};
Ticker *Ticker::running = nullptr;
}  // namespace mbed

// Time that passes: the ticker's interrupts come in it, and the watchdog's end.
static void pass(uint64_t ms) {
  for (uint64_t i = 0; i < ms; ++i) {
    ++uptimeMs;
    now += 0.001;
    mbed::Ticker *ticker = mbed::Ticker::running;
    if (ticker && uptimeMs >= ticker->nextMs) {
      ticker->nextMs += ticker->everyMs;
      ticker->function();
    }
    if (watchdogRuns && uptimeMs - lastKickMs >= 30000) {
      restarts.push_back(uptimeMs);
      watchdogRuns = false;
    }
  }
}
static void delay(unsigned long ms) { pass(ms); }

// --- Arduino's Print, and the serial port ---

struct IPAddress {
  uint8_t part[4];
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : part{a, b, c, d} {}
};

class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t *data, size_t length) = 0;
  size_t print(const char *text) { return write((const uint8_t *)text, strlen(text)); }
  size_t print(const __FlashStringHelper *text) { return print(reinterpret_cast<const char *>(text)); }
  size_t print(char c) { return write((uint8_t)c); }
  size_t print(int value) { return print(std::to_string(value).c_str()); }
  size_t print(const IPAddress &ip) {
    char text[20];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", ip.part[0], ip.part[1], ip.part[2], ip.part[3]);
    return print(text);
  }
  size_t println() { return print("\r\n"); }
  template <typename T>
  size_t println(T value) {
    const size_t sent = print(value);
    return sent + println();
  }
};

struct SerialPort : public Print {
  std::string printed;
  size_t write(uint8_t c) override {
    printed += (char)c;
    return 1;
  }
  size_t write(const uint8_t *data, size_t length) override {
    printed.append((const char *)data, length);
    return length;
  }
};
static SerialPort Serial;

// --- The printer ---

struct Printer {
  uint64_t connectMs = 20;    // what a connect takes
  bool there = true;          // and whether it ends in a connection
  size_t takes = SIZE_MAX;    // so many bytes, and then none
  bool closes = false;        // it closes the connection once it has the page
  std::vector<std::string> pages;
  std::vector<uint64_t> tries;
  size_t open = 0;            // connections that were not closed
  std::string address;
};
static Printer thePrinter;

struct EthernetClient {
  bool up = false;
  int connect(const IPAddress &ip, uint16_t port) {
    char text[32];
    snprintf(text, sizeof(text), "%u.%u.%u.%u:%u", ip.part[0], ip.part[1], ip.part[2], ip.part[3], port);
    thePrinter.address = text;
    thePrinter.tries.push_back(uptimeMs);
    pass(thePrinter.connectMs);
    up = thePrinter.there;
    if (up) {
      thePrinter.pages.push_back("");
      ++thePrinter.open;
    }
    return up ? 1 : 0;
  }
  bool connected() { return up && !thePrinter.closes; }
  void stop() {
    if (up) --thePrinter.open;
    up = false;
  }
  // The Opta's: it waits 1.5 s for room, and then answers what it could take.
  size_t write(const uint8_t *data, size_t length) {
    CHECK(up);
    std::string &page = thePrinter.pages.back();
    const size_t room = page.size() < thePrinter.takes ? thePrinter.takes - page.size() : 0;
    const size_t taken = length < room ? length : room;
    page.append((const char *)data, taken);
    pass(taken > 0 ? 2 : 1500);
    return taken;
  }
};

#include "TankAlarm_WebAnswer.h"
#include "TankAlarm_ViewerPrint.h"

// strlcpy() is not in every PC's C library.
static size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = strlen(src);
  if (size > 0) {
    const size_t copied = (length < size - 1) ? length : size - 1;
    memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

#define TANKALARM_WATCHDOG_AVAILABLE
#define ARDUINO_OPTA
#include <print_job_common.inc>
static double currentEpoch() { return now; }
static char gViewerUid[48] = "dev:viewer";
#include <print_job_blocks.inc>
static ViewerConfig gConfig;
#include <print_job_lifted.inc>

// --- The cases ---

static const uint64_t MINUTE = 60000, HOUR = 60 * MINUTE;
static const double DAY_START = 1781481600.0;  // 15 June 2026, 00:00 UTC

static void start(double at) {
  now = at;
  uptimeMs = 1000000;
  lastKickMs = uptimeMs;
  restarts.clear();
  watchdogRuns = true;
  Serial.printed.clear();
  thePrinter = Printer();
  gConfig = ViewerConfig();
  strlcpy(gConfig.viewerName, "Tank Alarm Viewer", sizeof(gConfig.viewerName));
  gConfig.printEnabled = true;
  const uint8_t ip[4] = {192, 168, 1, 40};
  memcpy(gConfig.printerIp, ip, 4);
  gConfig.printerPort = 9100;
  gConfig.printDailyHour = 8;
  gLastPrintDay = 0;
  gLastPrintAttemptDay = 0;
  gLastPrintAttemptMs = 0;
  gSensorRecordCount = 0;
  memset(gSensorRecords, 0, sizeof(gSensorRecords));
}

// loop(): the kick at its start, and the print's look
static void run(uint64_t ms) {
  const uint64_t until = uptimeMs + ms;
  while (uptimeMs < until && restarts.empty()) {
    mbedWatchdog.kick();
    checkDailyPrint();
    pass(500);
  }
}

static SensorRecord &addSensor(const char *site, const char *label) {
  SensorRecord &rec = gSensorRecords[gSensorRecordCount++];
  strlcpy(rec.site, site, sizeof(rec.site));
  strlcpy(rec.label, label, sizeof(rec.label));
  rec.lastUpdateEpoch = DAY_START + 7 * 3600 + 5 * 60;
  return rec;
}

static void testThePage() {
  start(DAY_START + 8 * 3600);
  SensorRecord &gas = addSensor("Cox", "Wellhead");
  strlcpy(gas.objectType, "gas", sizeof(gas.objectType));
  strlcpy(gas.sensorType, "currentLoop", sizeof(gas.sensorType));
  strlcpy(gas.measurementUnit, "psi", sizeof(gas.measurementUnit));
  strlcpy(gas.contents, "Natural gas", sizeof(gas.contents));
  gas.userNumber = 3;
  gas.currentValue = 31.8f;
  gas.change24h = -1.9f;
  gas.hasChange24h = true;
  SensorRecord &tank = addSensor("", "");
  strlcpy(tank.objectType, "tank", sizeof(tank.objectType));
  tank.currentValue = 50.5f;
  tank.alarmActive = true;
  strlcpy(tank.alarmType, "low", sizeof(tank.alarmType));
  run(1000);
  CHECK(thePrinter.address == "192.168.1.40:9100");
  CHECK(thePrinter.pages.size() == 1 && thePrinter.open == 0);
  const std::string expected =
      "================================\r\n"
      "   TANK ALARM DAILY REPORT\r\n"
      "   Tank Alarm Viewer\r\n"
      "   2026-06-15 08:00 UTC\r\n"
      "================================\r\n"
      "\r\n"
      "--------------------------------\r\n"
      "   Cox / Wellhead #3\r\n"
      "   Natural gas\r\n"
      "   Value:  31.8 psi\r\n"
      "   Change: -1.9 psi\r\n"
      "   Status: Normal\r\n"
      "   Upd:    2026-06-15 07:05 UTC\r\n"
      "--------------------------------\r\n"
      "   Unknown\r\n"
      "   Level:  4' 2.5\"\r\n"
      "   Status: low  *ALARM*\r\n"
      "   Upd:    2026-06-15 07:05 UTC\r\n"
      "--------------------------------\r\n"
      "\r\n"
      "================================\r\n"
      "   dev:viewer\r\n"
      "   Firmware v" FIRMWARE_VERSION "\r\n"
      "================================\r\n"
      "\f\r\n";
  const std::string page = thePrinter.pages.empty() ? "" : thePrinter.pages[0];
  CHECK(page == expected);
  if (page != expected) fprintf(stderr, "%s", page.c_str());

  // Without a summary yet
  start(DAY_START + 8 * 3600);
  run(1000);
  CHECK(thePrinter.pages.size() == 1 && thePrinter.pages[0].find("   No sensor data available.\r\n") != std::string::npos);
}

static void testOnceADay() {
  // From its hour on, once, and on the next day again
  start(DAY_START + 6 * 3600);
  run(2 * HOUR - 2000);
  CHECK(thePrinter.tries.empty());
  run(4000);
  CHECK(thePrinter.pages.size() == 1);
  run(15 * HOUR);
  CHECK(thePrinter.pages.size() == 1);
  run(12 * HOUR);
  CHECK(thePrinter.pages.size() == 2);
  CHECK(restarts.empty() && thePrinter.open == 0 && !mbed::Ticker::running);

  // Not without its settings, nor without the time
  for (int without = 0; without < 5; ++without) {
    start(DAY_START + 9 * 3600);
    if (without == 0) gConfig.printEnabled = false;
    if (without == 1) memset(gConfig.printerIp, 0, 4);
    if (without == 2) gConfig.printerPort = 0;
    if (without == 3) gConfig.printDailyHour = 24;
    if (without == 4) {
      now = 0.0;
      gConfig.printDailyHour = 0;
    }
    run(1 * HOUR);
    CHECK(thePrinter.tries.empty());
  }
}

// A printer in this network that is off: each connect waits for about 31 s. The viewer goes on,
// tries again every 15 minutes, and prints when the printer is back.
static void testPrinterOff() {
  start(DAY_START + 8 * 3600);
  addSensor("Cox", "Wellhead");
  thePrinter.there = false;
  thePrinter.connectMs = 30800;
  run(5 * HOUR);
  CHECK(restarts.empty());
  CHECK(thePrinter.tries.size() == 20);
  for (size_t i = 1; i < thePrinter.tries.size(); ++i) {
    const uint64_t pause = thePrinter.tries[i] - thePrinter.tries[i - 1];
    CHECK(pause >= 15 * MINUTE && pause < 16 * MINUTE);
  }
  CHECK(!mbed::Ticker::running);
  thePrinter.there = true;
  thePrinter.connectMs = 20;
  run(16 * MINUTE);
  CHECK(thePrinter.pages.size() == 1);
  run(8 * HOUR);
  CHECK(thePrinter.pages.size() == 1);

  // Off at midnight, with the report due then: the new day's first try does not wait for the 15
  // minutes after the old day's last.
  start(DAY_START + 23 * 3600 + 50 * 60);
  gConfig.printDailyHour = 0;
  thePrinter.there = false;
  run(9 * MINUTE);
  CHECK(thePrinter.tries.size() == 1);
  run(2 * MINUTE);
  CHECK(thePrinter.tries.size() == 2);

  // A connect that never comes back is ended by the watchdog all the same.
  start(DAY_START + 8 * 3600);
  const uint64_t from = uptimeMs;
  thePrinter.connectMs = 5 * MINUTE;
  run(1000);
  CHECK(restarts.size() == 1);
  CHECK(restarts.size() == 1 && restarts[0] - from == 60000);
}

// A printer that takes a part of the page and then nothing more, and one that closes the
// connection: not printed, and tried again.
static void testPrinterStops() {
  for (size_t takes = 0; takes < 6000; takes += 997) {
    start(DAY_START + 8 * 3600);
    for (int i = 0; i < 60; ++i) addSensor("Cox", "Wellhead");
    thePrinter.takes = takes;
    run(1000);
    CHECK(restarts.empty());
    CHECK(thePrinter.tries.size() == 1 && thePrinter.open == 0);
    CHECK(uptimeMs - thePrinter.tries[0] < 8000);
    CHECK(Serial.printed.find("did not take the whole page") != std::string::npos);
    thePrinter.takes = SIZE_MAX;
    run(16 * MINUTE);
    CHECK(thePrinter.pages.size() == 2);
    CHECK(thePrinter.pages.size() == 2 && thePrinter.pages[1].size() > 6000);
    run(1 * HOUR);
    CHECK(thePrinter.pages.size() == 2);
  }

  start(DAY_START + 8 * 3600);
  thePrinter.closes = true;
  run(1000);
  CHECK(thePrinter.open == 0);
  thePrinter.closes = false;
  run(16 * MINUTE);
  CHECK(thePrinter.pages.size() == 2);
}

int main() {
  testThePage();
  testOnceADay();
  testPrinterOff();
  testPrinterStops();
  printf("print job: %d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
