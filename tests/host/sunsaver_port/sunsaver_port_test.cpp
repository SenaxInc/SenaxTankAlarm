// Host tests for the RS-485 side of the TankAlarm client's solar charger code:
// TankAlarm-112025-Common/src/TankAlarm_Solar.cpp, built here as the Opta builds it.
//
// That file is included whole, further down, so the tests reach what is local to it. They come in
// two parts.
//
// The port: the time limit on a request (SolarRS485, SolarRequestLimit), the wait for a quiet
// line before a request of charger programming (waitForQuietLine(), solarLineBusy()), the line
// rest after a request without a reply, how a request that failed is told apart as refused,
// unanswered or not sent (solarErrorIsRefusal(), ChargerCheckBus, ChargerProgramPort), where
// the port of a programming run feeds the watchdog and calls the run's hook, and what is kept of
// the last request on the link for a run that is about to begin (noteSolarRequest()).
//
// The manager, through its public calls, as the client's loop() makes them: when a poll is due
// and what one costs on a line that does not answer, a charger check, and charger programming's
// turn (SolarManager::serviceChargerProgramming()): whole runs onto a simulated SunSaver MPPT,
// each of their requests lost in turn, a line that still owes a reply when a run is due, replies
// that come late, a look at the charger on a link started for it and on the manager's own, a
// link that does not start, and a long walk of passes in which the manager's answer is held
// against the supervisor's rules.
//
// Under the code run the libraries the firmware is built with, unchanged and built for the Opta:
// ArduinoModbus (its libmodbus, ModbusClient and ModbusRTUClient), ArduinoRS485 (RS485Class) and
// ArduinoCore-API (Stream), at the versions the Makefile names. What is faked lies below them:
// the UART (a line that brings bytes at the times a test says, with a controller at its other
// end that answers the frames sent), the USART's BUSY flag, the pins, the watchdog, and the
// clock, which only the code and the line move. So a request takes here what it takes on the
// Opta, a wait of minutes costs no time, and the wraps of millis() and micros() can be put
// anywhere. The controller of the second part is the simulated SunSaver of the OptaView suite
// (../optaview/sim_sunsaver.h). One thing stands in for a part of a library: the Modbus client's
// start, which a test can make fail (TestedModbusClient).
//
// One thing differs from the Opta: unsigned long has 64 bits on a PC. Where the code under test
// counts time in unsigned long (the line's rest, the poll's interval), a test keeps away from the
// wrap of millis(); where it counts in uint32_t (the port's time limit, the wait for a quiet
// line, the supervisor), the tests cross the wraps.
//
// Not tested here: the client sketch's own part of all this (its journal file, its relays and
// samples around a run, how it hands the passes out), which lives in the .ino and is not built
// on a PC.
//
// Built with -DTANKALARM_SUNSAVER_PROGRAMMING=1 and with =0, the default of the firmware: without
// programming there is no port of a run, the poll's and the charger check's requests are tested
// alone, and the manager is held to starting no link and talking to no controller for a request
// or a look.

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__unix__) || defined(__APPLE__)
#include <signal.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

// The simulated SunSaver MPPT of the OptaView suite: a controller that answers frames, byte for
// byte. Taken in before the Arduino headers, which it does not need.
#include "sim_sunsaver.h"

#include <Arduino.h>
#include <ArduinoRS485.h>
#include <ArduinoModbus.h>

#ifndef TANKALARM_SUNSAVER_PROGRAMMING
#error "build with -DTANKALARM_SUNSAVER_PROGRAMMING=1 or =0 (see the Makefile)"
#endif

// ============================================================================
// Minimal test framework
// ============================================================================
static long gChecks = 0;
static long gFailures = 0;
static std::string gWalkCounts;  // what the walk of the manager's passes met, for the last line
static std::string gCase;  // what is being tried, for the message of a check that fails

static void reportFailure(int line, const char *what, const std::string &detail) {
  ++gFailures;
  if (gFailures <= 100) {
    fprintf(stderr, "sunsaver_port_test.cpp:%d: CHECK failed: %s%s%s  [%s]\n", line, what, detail.empty() ? "" : "  -- ",
            detail.c_str(), gCase.c_str());
  }
}

static std::string fmtStr(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static std::string fmtStr(const char *fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  return std::string(buf);
}

#define CHECK(cond)                                                \
  do {                                                             \
    ++gChecks;                                                     \
    if (!(cond)) reportFailure(__LINE__, #cond, std::string());    \
  } while (0)

#define CHECK_EQ(actual, expected)                                                                     \
  do {                                                                                                 \
    ++gChecks;                                                                                         \
    const long long checkActual = (long long)(actual);                                                 \
    const long long checkExpected = (long long)(expected);                                             \
    if (checkActual != checkExpected)                                                                  \
      reportFailure(__LINE__, #actual " == " #expected, fmtStr("got %lld, expected %lld", checkActual, checkExpected)); \
  } while (0)

// For times, which are never negative here.
#define CHECK_LE(value, limit)                                                                         \
  do {                                                                                                 \
    ++gChecks;                                                                                         \
    const unsigned long long checkValue = (unsigned long long)(value);                                 \
    const unsigned long long checkLimit = (unsigned long long)(limit);                                 \
    if (checkValue > checkLimit)                                                                       \
      reportFailure(__LINE__, #value " <= " #limit, fmtStr("got %llu, above %llu", checkValue, checkLimit)); \
  } while (0)

#define CHECK_GE(value, floor)                                                                         \
  do {                                                                                                 \
    ++gChecks;                                                                                         \
    const unsigned long long checkValue = (unsigned long long)(value);                                 \
    const unsigned long long checkFloor = (unsigned long long)(floor);                                 \
    if (checkValue < checkFloor)                                                                       \
      reportFailure(__LINE__, #value " >= " #floor, fmtStr("got %llu, below %llu", checkValue, checkFloor)); \
  } while (0)

// A test that waits for something that never happens must not hold CI until the runner's own
// limit, which is hours. A wait that looks at the clock or at the line ends on the simulated
// clock (endIfItHangs()). This is for everything else: after ten minutes of real time the program
// says so and fails.
#if defined(__unix__) || defined(__APPLE__)
static void testTimeIsUp(int) {
  static const char text[] = "\nsunsaver_port: the tests did not finish within ten minutes.\n"
                             "One of them probably waits for something that never happens.\n";
  if (write(2, text, sizeof(text) - 1) < 0) {
    // Nothing to be done about that here.
  }
  _exit(124);
}
static void startTestTimeLimit() {
  signal(SIGALRM, testTimeIsUp);
  alarm(600);
}
#else
static void startTestTimeLimit() {}
#endif

// ============================================================================
// The clock
// ============================================================================
// In microseconds. The line, delay() and delayMicroseconds() move it, and each look at millis()
// takes 20 us, so that a loop that waits on millis() alone ends. millis() and micros() wrap at 32
// bits, as on the Opta.
static uint64_t gNowUs = 1000000;

// When the request under way began, or 0 for none. A request that has run for ten minutes of the
// simulated clock will not end: the code under test hangs there, and the program ends with a
// message instead.
static uint64_t gRequestFromUs = 0;
static void endIfItHangs() {
  if (gRequestFromUs != 0 && gNowUs - gRequestFromUs > 600000000ull) {
    fprintf(stderr, "sunsaver_port: a request has run for 600 s of simulated time and has not returned  [%s]\n",
            gCase.c_str());
    exit(3);
  }
}

// The RS-485 driver's enable pin: when it last went up and down. The time between its going up
// and the first byte is the port's pre-delay, the time between the last byte and its going down
// the post-delay.
static uint64_t gDriverOnUs = 0;
static uint64_t gDriverOffUs = 0;

extern "C" {
unsigned long millis(void) {
  gNowUs += 20;
  endIfItHangs();
  return (unsigned long)(uint32_t)(gNowUs / 1000u);
}
unsigned long micros(void) { return (unsigned long)(uint32_t)gNowUs; }
void delay(unsigned long ms) { gNowUs += (uint64_t)ms * 1000u; }
void delayMicroseconds(unsigned int us) { gNowUs += us; }
void pinMode(pin_size_t, PinMode) {}
void digitalWrite(pin_size_t pin, PinStatus status) {
  if (pin == PB_14) {
    (status == HIGH ? gDriverOnUs : gDriverOffUs) = gNowUs;
  }
}
void yield(void) {}
}

// ============================================================================
// The serial port under the RS-485 port
// ============================================================================
// Bytes come in at the times the controller gives them, and a byte sent takes a character of 11
// bits (8N2). As the Opta core's UART does (RingBufferN<256> rx_buffer in cores/arduino/Serial.h),
// the port holds at most 256 bytes that have come and not been read, and drops a byte that comes
// while it holds that many.
struct Arrival {
  uint64_t atUs;  // when the byte is whole
  uint8_t value;
};

class FakeLine : public arduino::UART {
 public:
  void begin(unsigned long b) override { begin(b, SERIAL_8N1, false); }
  void begin(unsigned long b, uint16_t c) override { begin(b, c, false); }
  void begin(unsigned long b, uint16_t c, bool noRxPullup) override {
    baud = b;
    config = c;
    noPullup = noRxPullup;
    open = true;
    ++opens;
  }
  void end() override {
    open = false;
    ++closes;
  }
  // Each look answers for the time it was made at; the clock moves on after it.
  int available() override {
    const int n = (int)arrived();
    tick(n > 0);
    return n;
  }
  int peek() override {
    const int b = arrived() ? buf.front() : -1;
    tick(b >= 0);
    return b;
  }
  int read() override {
    int b = -1;
    if (arrived()) {
      b = buf.front();
      buf.pop_front();
    }
    tick(b >= 0);
    return b;
  }
  void flush() override {
    if (tx.empty()) {
      return;
    }
    std::vector<uint8_t> frame;
    frame.swap(tx);
    ++frames;
    starts.push_back(txStartUs);
    ends.push_back(gNowUs);
    sent.push_back(frame);
    if (!open) {
      ++sentWhileClosed;
    }
    if (controller) {
      // A copy is called: the controller may put another in its own place.
      const std::function<void(const std::vector<uint8_t> &, uint64_t)> answer = controller;
      answer(frame, gNowUs);
    }
  }
  size_t write(uint8_t b) override {
    if (tx.empty()) {
      txStartUs = gNowUs;  // the first byte of a frame starts to go out
    }
    tx.push_back(b);
    gNowUs += charUs();
    return 1;
  }
  using Print::write;
  operator bool() override { return true; }

  uint64_t charUs() const { return 11000000ull / baud; }
  // The Opta's USART takes a start bit 10 of its 16 samples into it (RM0399, start bit detection),
  // rounded up here.
  uint64_t detectUs() const { return (10000000ull + 16ull * baud - 1) / (16ull * baud); }
  // A byte is coming in: the USART has taken its start bit, and the byte is not whole yet (its
  // BUSY flag).
  bool receiving() {
    arrived();
    return next < rx.size() && rx[next].atUs - charUs() + detectUs() <= gNowUs;
  }
  // The byte `value` is whole at `atUs`.
  void arrive(uint64_t atUs, uint8_t value) {
    lastByteUs = std::max(lastByteUs, atUs);
    const Arrival a = {atUs, value};
    auto at = std::upper_bound(rx.begin() + (long)next, rx.end(), a,
                               [](const Arrival &x, const Arrival &y) { return x.atUs < y.atUs; });
    rx.insert(at, a);
  }
  // The bytes that have come by now and not been read, once those that came while the port was
  // full are dropped.
  size_t arrived() {
    while (next < rx.size() && rx[next].atUs <= gNowUs) {
      if (buf.size() < kRxCapacity) {
        buf.push_back(rx[next].value);
      } else {
        ++dropped;
      }
      ++next;
    }
    return buf.size();
  }
  // Drops every byte that has not come yet: whoever sends them stops.
  void stop() {
    while (rx.size() > next && rx.back().atUs > gNowUs) {
      rx.pop_back();
    }
  }
  // An empty line, and an empty log of what was sent.
  void clear() {
    rx.clear();
    next = 0;
    buf.clear();
    tx.clear();
    starts.clear();
    ends.clear();
    sent.clear();
    frames = 0;
    sentWhileClosed = 0;
  }

  static const size_t kRxCapacity = 256;
  unsigned long baud = 9600;
  uint16_t config = 0;
  bool noPullup = false;
  bool open = false;
  long opens = 0;   // how often the port was started,
  long closes = 0;  // and stopped
  std::vector<Arrival> rx;  // what comes, in order; from `next` on it has yet to come
  size_t next = 0;
  std::deque<uint8_t> buf;  // what has come and not been read
  uint64_t lastByteUs = 0;  // when the last byte put on the line is whole
  long dropped = 0;
  std::vector<uint8_t> tx;
  long frames = 0;                          // frames sent since clear()
  long sentWhileClosed = 0;                 // of them, those sent while the port was not open
  uint64_t txStartUs = 0;
  std::vector<uint64_t> starts;             // when each frame sent began to go out,
  std::vector<uint64_t> ends;               // when its last byte was out,
  std::vector<std::vector<uint8_t> > sent;  // and its bytes
  // The far end of the line: called with each frame sent and the time its last byte was out.
  std::function<void(const std::vector<uint8_t> &, uint64_t)> controller;

 private:
  // A look at the port takes 2 us when it finds a byte. One that finds none moves the clock on
  // towards the next byte, 250 us at most: to the moment the USART would take its start bit, and
  // from there to the moment it is whole, so that a look at the BUSY flag after it finds the byte
  // coming in.
  void tick(bool found) {
    endIfItHangs();
    if (found) {
      gNowUs += 2;
      return;
    }
    uint64_t step = 250;
    if (next < rx.size() && rx[next].atUs > gNowUs) {
      const uint64_t takenUs = rx[next].atUs - charUs() + detectUs();
      const uint64_t toUs = takenUs > gNowUs ? takenUs - gNowUs : rx[next].atUs - gNowUs;
      if (toUs < step) {
        step = toUs;
      }
    }
    gNowUs += step;
  }
};

static FakeLine gLine;
arduino::UART &Serial2 = gLine;

// The Opta's USART3 as far as solarLineBusy() reads it: the BUSY flag of its status register is
// set while a byte is coming in. The other flags read 0.
HostUsart gHostUsart3;
uint32_t hostUsart3Isr() { return gLine.receiving() ? USART_ISR_BUSY : 0UL; }

// The USB serial port: what the client logs is kept, the latest 4 KB of it.
class LogPort : public arduino::Print {
 public:
  size_t write(uint8_t b) override {
    if (text.size() >= 4096) {
      text.erase(0, 2048);
    }
    text += (char)b;
    return 1;
  }
  using Print::write;
  std::string text;
};
static LogPort gLog;
arduino::Print &Serial = gLog;

// ============================================================================
// The Modbus client, with a start that a test can make fail
// ============================================================================
// TankAlarm_Solar.cpp talks to ArduinoModbus through the library's object ModbusRTUClient. With
// the release built here that object's begin() does not fail on the Opta: starting the port
// cannot, and the library does not look whether its own allocation did. The client has a path for
// a link that does not start all the same (SolarManager::begin(), and a look at the charger on a
// link started for it), and a later release may fail there. To reach that path, the code under
// test gets this object under the library's name: the library's own class, with a begin() that
// a test can make fail the way the library reports a failure, with 0 and nothing started.
class TestedModbusClient : public ModbusRTUClientClass {
 public:
  int begin(RS485Class &rs485, unsigned long baudrate, uint16_t config = SERIAL_8N1) {
    ++startsTried;
    if (startFails) {
      end();  // as ModbusClient::begin() ends what was started before it starts anything
      return 0;
    }
    return ModbusRTUClientClass::begin(rs485, baudrate, config);
  }
  bool startFails = false;
  long startsTried = 0;
};
static TestedModbusClient gModbus;
#define ModbusRTUClient gModbus

// ============================================================================
// The code under test
// ============================================================================
// TankAlarm_Common.h, which TankAlarm_Solar.cpp includes, also brings in the client's helpers for
// the Notecard, I2C, firmware updates and diagnostics. They need the Opta's core and libraries,
// and TankAlarm_Solar.cpp uses none of them: their include guards are set here, so that they are
// left out. TankAlarm_Platform.h, with the watchdog macros, and TankAlarm_Utils.h are taken as
// they are, on the stand-ins of the stub folder (mbed.h counts how often the watchdog is fed).
#define TANKALARM_I2C_H
#define TANKALARM_NOTECARD_H
#define TANKALARM_DFU_H
#define TANKALARM_DIAGNOSTICS_H
#include "TankAlarm_Solar.cpp"

namespace ss = sunsaver;

// ============================================================================
// Frames, and the controller at the far end of the line
// ============================================================================
static uint16_t crc16(const std::vector<uint8_t> &f) {
  uint16_t crc = 0xFFFF;
  for (uint8_t b : f) {
    crc ^= b;
    for (int k = 0; k < 8; ++k) {
      crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
    }
  }
  return crc;
}

static std::vector<uint8_t> withCrc(std::vector<uint8_t> f) {
  const uint16_t c = crc16(f);
  f.push_back((uint8_t)(c & 0xFF));
  f.push_back((uint8_t)(c >> 8));
  return f;
}

// What the controller holds in every register here: 13.00 V as the client reads a voltage
// (n * 96.667 / 32768), so that a poll finds a battery it believes.
static const uint16_t kWord = 0x1137;

// The controller's answer to `req`, as slave `slave`: the registers a read asks for, or the echo
// that acknowledges a write.
static std::vector<uint8_t> answerTo(const std::vector<uint8_t> &req, uint8_t slave) {
  const uint8_t fc = req[1];
  if (fc == 3 || fc == 4) {
    const int n = (req[4] << 8) | req[5];
    std::vector<uint8_t> f = {slave, fc, (uint8_t)(2 * n)};
    for (int i = 0; i < n; ++i) {
      f.push_back((uint8_t)(kWord >> 8));
      f.push_back((uint8_t)(kWord & 0xFF));
    }
    return withCrc(f);
  }
  std::vector<uint8_t> f(req.begin(), req.begin() + 6);
  f[0] = slave;
  return withCrc(f);
}

// A Modbus exception with `code`, in answer to `req`.
static std::vector<uint8_t> exceptionTo(const std::vector<uint8_t> &req, uint8_t code) {
  return withCrc({req[0], (uint8_t)(req[1] | 0x80), code});
}

// A reply that names 251 bytes of data, the most libmodbus takes: 256 bytes with its CRC.
static std::vector<uint8_t> longReply(uint8_t slave) {
  std::vector<uint8_t> f = {slave, 3, 251};
  for (int i = 0; i < 251; ++i) {
    f.push_back((uint8_t)(0x30 + i % 7));
  }
  return withCrc(f);
}

// Puts `frame` on the line at the speed of the line, its first byte whole at `firstUs`.
static void putOnLine(const std::vector<uint8_t> &frame, uint64_t firstUs) {
  for (size_t i = 0; i < frame.size(); ++i) {
    gLine.arrive(firstUs + i * gLine.charUs(), frame[i]);
  }
}

// Puts `frame` on the line with its bytes spread evenly, the first whole at `firstUs` and the
// last at `lastUs`.
static void spreadOnLine(const std::vector<uint8_t> &frame, uint64_t firstUs, uint64_t lastUs) {
  for (size_t i = 0; i < frame.size(); ++i) {
    gLine.arrive(firstUs + (lastUs - firstUs) * i / (frame.size() - 1), frame[i]);
  }
}

// How the controller answers a request.
enum Answer {
  GOOD,            // after 50 ms, at the speed of the line
  NONE,            // not at all
  LATE,            // its first byte 2 ms before the timeout is up, then at the speed of the line
  TRICKLE,         // 256 bytes, one every 499 ms
  TRICKLE_SLOW,    // its first 3 bytes every 499 ms, then one every 999 ms
  OTHER_IN_TIME,   // another slave's reply, whole just before the port's limit is up
  OTHER_TOO_LATE,  // the same, whole just after it
  NOISE,           // bytes without end at the speed of the line, from 10 ms on
  REFUSED,         // a Modbus exception (code 2), after 50 ms
  LATE_SPREAD,     // its first byte 2 ms before the timeout is up, its last 35 ms after
  LATE_TOO_SLOW,   // the same, its last byte just after the port's limit is up
  BAD_CRC,         // after 50 ms, one bit of it flipped
  OTHER_FUNCTION,  // after 50 ms, a whole reply that answers another function
  ANSWERS
};
static const char *const kAnswerNames[ANSWERS] = {"good",           "none",          "late",           "trickle",
                                                  "slow trickle",   "other in time", "other too late", "noise",
                                                  "refused",        "late, spread",  "late, too slow", "bad CRC",
                                                  "other function"};

// The RS-485 post-delay the client sets for `baud` (modbusPostDelayUs()), worked out here once
// more: a character and 50 us, from 150 us to 1500 us.
static uint64_t postDelayUs(uint32_t baud) {
  const uint64_t us = 11000000ull / baud + 50u;
  return us < 150 ? 150 : (us > 1500 ? 1500 : us);
}

// Puts the controller's answer to `req` on the line. The request's last byte went out at `endUs`.
static void schedule(Answer how, uint16_t timeoutMs, const std::vector<uint8_t> &req, uint64_t endUs) {
  const uint64_t ch = gLine.charUs();
  // The port's limit started just before the request went out.
  const uint64_t limitEndUs = endUs - req.size() * ch + (uint64_t)ss::modbusReplyLimitMs(timeoutMs) * 1000u;
  const uint64_t lateUs = endUs + timeoutMs * 1000ull - 2000;
  switch (how) {
    case GOOD:
      putOnLine(answerTo(req, req[0]), endUs + 50000);
      break;
    case NONE:
      break;
    case LATE:
      putOnLine(answerTo(req, req[0]), lateUs);
      break;
    case TRICKLE: {
      const std::vector<uint8_t> f = longReply(req[0]);
      for (size_t i = 0; i < f.size(); ++i) {
        gLine.arrive(endUs + 100000 + i * 499000ull, f[i]);
      }
      break;
    }
    case TRICKLE_SLOW: {
      const std::vector<uint8_t> f = longReply(req[0]);
      uint64_t at = endUs + 100000;
      for (size_t i = 0; i < f.size(); ++i) {
        gLine.arrive(at, f[i]);
        at += i < 3 ? 499000ull : 999000ull;
      }
      break;
    }
    case OTHER_IN_TIME:
      spreadOnLine(answerTo(req, (uint8_t)(req[0] + 1)), lateUs, limitEndUs - 5000);
      break;
    case OTHER_TOO_LATE:
      spreadOnLine(answerTo(req, (uint8_t)(req[0] + 1)), lateUs, limitEndUs + 5000);
      break;
    case NOISE:
      for (uint64_t i = 0; i < 40000000ull / ch; ++i) {
        gLine.arrive(endUs + 10000 + i * ch, (uint8_t)(0x30 + i % 11));
      }
      break;
    case REFUSED:
      putOnLine(exceptionTo(req, 2), endUs + 50000);
      break;
    case LATE_SPREAD:
      // The header says a reply that begins within the timeout has more than 30 ms for the rest
      // of itself at 9600 baud, once the request has gone out (with the post-delay).
      spreadOnLine(answerTo(req, req[0]), lateUs, endUs + postDelayUs(gLine.baud) + timeoutMs * 1000ull + 35000);
      break;
    case LATE_TOO_SLOW:
      spreadOnLine(answerTo(req, req[0]), lateUs, limitEndUs + 5000);
      break;
    case BAD_CRC: {
      std::vector<uint8_t> f = answerTo(req, req[0]);
      f[f.size() / 2] ^= 0x10;
      putOnLine(f, endUs + 50000);
      break;
    }
    case OTHER_FUNCTION: {
      // A read answered as the other read function, a write as the coil and the coil as a write.
      std::vector<uint8_t> other(req.begin(), req.begin() + 6);
      other[1] = (uint8_t)(req[1] == 3 ? 4 : req[1] == 4 ? 3 : req[1] == 6 ? 5 : 6);
      putOnLine(answerTo(other, req[0]), endUs + 50000);
      break;
    }
    default:
      break;
  }
}

// The controller answers the next request so, and no request after it.
static void answerNext(Answer how, uint16_t timeoutMs) {
  gLine.controller = [how, timeoutMs](const std::vector<uint8_t> &req, uint64_t endUs) {
    gLine.controller = nullptr;  // later requests get no answer unless the test says so
    schedule(how, timeoutMs, req, endUs);
  };
}

// The controller answers every request well, after 20 ms, whatever address the request names.
static void answerAllWell() {
  gLine.controller = [](const std::vector<uint8_t> &req, uint64_t endUs) { putOnLine(answerTo(req, req[0]), endUs + 20000); };
}

// The controller has the address `id`: it answers the requests sent to it well, after 20 ms, and
// leaves every other request without an answer.
static void answerAsController(uint8_t id) {
  gLine.controller = [id](const std::vector<uint8_t> &req, uint64_t endUs) {
    if (req[0] == id) putOnLine(answerTo(req, req[0]), endUs + 20000);
  };
}

static bool goesThrough(Answer how) { return how == GOOD || how == LATE || how == LATE_SPREAD; }

// How often the watchdog has been fed (the stand-in for mbed.h counts).
static long watchdogFeeds() { return mbed::Watchdog::get_instance().kicks; }

// How long the watchdog goes unfed: the stand-in tells each feeding. watchUnfed() starts the
// watch, and longestUnfedUs() is the longest stretch without a feeding since, the one that
// runs now counted too.
static uint64_t gFedAtUs = 0;
static uint64_t gLongestUnfedUs = 0;
void hostWatchdogFed() {
  gLongestUnfedUs = std::max(gLongestUnfedUs, gNowUs - gFedAtUs);
  gFedAtUs = gNowUs;
}
static void watchUnfed() {
  gFedAtUs = gNowUs;
  gLongestUnfedUs = 0;
}
static uint64_t longestUnfedUs() { return std::max(gLongestUnfedUs, gNowUs - gFedAtUs); }

// ============================================================================
// The link
// ============================================================================
static SolarManager gManager;

// Starts the RS-485 link with `timeoutMs` at `baud`, on a line that has long been quiet, and
// leaves the line empty and without a controller. Through SolarManager::begin(), as the client
// starts it, with a controller that answers its probe and its first poll. A config holds the baud
// rate in 16 bits, so it can name no more than 57600 baud, though the client's list and the
// port's code go on to 115200: that link is started here as startModbusLink() starts one, step by
// step.
static void startLink(uint16_t timeoutMs, uint32_t baud) {
  gRequestFromUs = 0;
  gNowUs += 10000000;  // whatever came before is long over
  gLine.clear();
  gLog.text.clear();
  if (baud <= 0xFFFFu) {
    SolarConfig config = gManager.getConfig();
    config.enabled = true;
    config.modbusSlaveId = 1;
    config.modbusBaudRate = (uint16_t)baud;
    config.modbusTimeoutMs = timeoutMs;
    answerAllWell();
    CHECK(gManager.begin(config));
    CHECK(gManager.isInitialized());
  } else {
    gManager.end();
    CHECK(ModbusRTUClient.begin(sSolarRS485, baud, SERIAL_8N2) == 1);
    ModbusRTUClient.setTimeout(timeoutMs);
    sSolarTimeoutMs = timeoutMs;
    sSolarRS485.setDelays(0, (int)postDelayUs(baud));
    sSolarPollMisses = 0;
  }
  gLine.controller = nullptr;
  gNowUs += 10000000;
  gLine.clear();
}

// The requests the client sends: the poll's reads, the charger check's, and those of a programming
// run through its port.
enum Kind { READ3, READ4, READ3x5, CHECK3, CHECK4, WRITE6, COIL5, RUN_READ, KINDS };
static const char *const kKindNames[KINDS] = {"read 3", "read 4",  "read 3 x5", "check 3",
                                              "check 4", "write 6", "coil 5",    "run read"};
#if TANKALARM_SUNSAVER_PROGRAMMING
static const Kind kKinds[] = {READ3, READ4, READ3x5, CHECK3, CHECK4, WRITE6, COIL5, RUN_READ};
static const Kind kRunKinds[] = {WRITE6, COIL5, RUN_READ};
static void noHook() {}
#else
static const Kind kKinds[] = {READ3, READ4, READ3x5, CHECK3, CHECK4};
#endif

// One request of `kind` to slave 1, and how it ended. A read of the poll says only whether it
// went through; what it failed with is read from the error it left, as the charger check reads
// it (failedRequestStatus()).
static ss::IoStatus request(Kind kind, uint16_t timeoutMs, uint32_t baud) {
  uint16_t words[5] = {0};
  switch (kind) {
    case READ3:
      return readHoldingRegisters(1, 0x0008, 1, words) ? ss::SSIO_OK : failedRequestStatus();
    case READ4:
      return readInputRegisters(1, 0x0008, 1, words) ? ss::SSIO_OK : failedRequestStatus();
    case READ3x5:
      return readHoldingRegisters(1, 0x0021, 5, words) ? ss::SSIO_OK : failedRequestStatus();
    case CHECK3:
      return ChargerCheckBus(1, 3).readRegister(0xE000, words);
    case CHECK4:
      return ChargerCheckBus(1, 4).readRegister(0xE000, words);
    default:
      break;
  }
#if TANKALARM_SUNSAVER_PROGRAMMING
  ChargerProgramPort port(1, ss::FunctionChoice(4), timeoutMs, baud, noHook);
  switch (kind) {
    case WRITE6:
      return port.writeRegister(0xE000, 1420);
    case COIL5:
      return port.writeCoil(ss::COIL_RESTART);
    case RUN_READ:
      return port.readRegister(0xE000, words);
    default:
      break;
  }
#else
  (void)timeoutMs;
  (void)baud;
#endif
  fprintf(stderr, "test bug: no request of kind %d in this build\n", (int)kind);
  exit(2);
}

// ============================================================================
// The link's start
// ============================================================================

// The frames the poll and the charger check send: the function, the register and the count asked
// for, to the controller they are for. A controller with another address leaves a request
// without an answer, and a read without one leaves the value it was to fill alone.
static void testFramesOfAPollAndACheck() {
  gCase = "frames of a poll and a check";
  startLink(1000, 9600);
  answerAsController(1);
  uint16_t raw = 0;
  CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE01A, &raw), ss::SSIO_OK);
  CHECK_EQ(raw, kWord);
  raw = 0;
  CHECK_EQ(ChargerCheckBus(1, 4).readRegister(0x0012, &raw), ss::SSIO_OK);
  CHECK_EQ(raw, kWord);
  uint16_t words[5] = {0, 0, 0, 0, 0};
  CHECK(readHoldingRegisters(1, 0x0008, 5, words));
  for (uint16_t word : words) {
    CHECK_EQ(word, kWord);
  }
  uint16_t two[3] = {0, 0, 0x5A5A};
  CHECK(readInputRegisters(1, 0x002B, 2, two));
  CHECK_EQ(two[0], kWord);
  CHECK_EQ(two[1], kWord);
  CHECK_EQ(two[2], 0x5A5A);  // and no more than it asked for
  raw = 0x5A5A;
  CHECK_EQ(ChargerCheckBus(7, 4).readRegister(0x0012, &raw), ss::SSIO_NO_REPLY);  // the controller here has address 1
  CHECK_EQ(raw, 0x5A5A);
  gLine.controller = nullptr;
  CHECK_EQ(gLine.frames, 5);
  if (gLine.frames == 5) {
    CHECK(gLine.sent[0] == withCrc({1, 3, 0xE0, 0x1A, 0x00, 0x01}));
    CHECK(gLine.sent[1] == withCrc({1, 4, 0x00, 0x12, 0x00, 0x01}));
    CHECK(gLine.sent[2] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x05}));
    CHECK(gLine.sent[3] == withCrc({1, 4, 0x00, 0x2B, 0x00, 0x02}));
    CHECK(gLine.sent[4] == withCrc({7, 4, 0x00, 0x12, 0x00, 0x01}));
  }
}

// How the client starts the link (SolarManager::startModbusLink()): the port at the config's baud
// rate with 8N2, a Modbus timeout of 500 ms at least, no delay before a frame and a character
// and 50 us after it. The wait for a quiet line counts on the first of the two delays: with none
// before a frame, the frame starts when the wait ends.
static void testLinkStart() {
  for (uint32_t baud : {9600u, 19200u, 38400u, 57600u}) {
    for (uint16_t asked : {(uint16_t)200, (uint16_t)500, (uint16_t)1000, (uint16_t)4000}) {
      gCase = fmtStr("link start: %u baud, timeout %u", (unsigned)baud, (unsigned)asked);
      const long opens = gLine.opens;
      startLink(asked, baud);
      CHECK(gLine.open);
      CHECK_EQ(gLine.opens, opens + 1);
      CHECK_EQ(gLine.baud, baud);
      CHECK_EQ(gLine.config, SERIAL_8N2);
      CHECK(gLine.noPullup);  // as ArduinoRS485 starts the Opta's RS-485 port
      const uint16_t timeoutMs = asked < 500 ? (uint16_t)500 : asked;
      CHECK_EQ(gManager.getConfig().modbusTimeoutMs, timeoutMs);
      CHECK_EQ(sSolarTimeoutMs, timeoutMs);
      // The startup probe found the function, and the first poll went through.
      CHECK(gManager.getData().lastPollOk);
      CHECK(gManager.isCommunicationOk());

      // A request without a reply ends once the timeout is up.
      answerNext(NONE, timeoutMs);
      const uint64_t t0 = gNowUs;
      CHECK_EQ(request(READ3, timeoutMs, baud), ss::SSIO_NO_REPLY);
      CHECK_EQ(gLine.frames, 1);
      if (gLine.frames != 1) {
        continue;
      }
      CHECK_GE(gNowUs - t0, (uint64_t)timeoutMs * 1000u);
      CHECK_LE(gNowUs - t0, (uint64_t)timeoutMs * 1000u + 8u * gLine.charUs() + postDelayUs(baud) + 2000u);
      // The driver goes on as the frame's first byte starts, and off the post-delay after its last.
      CHECK_EQ(gLine.starts[0] - gDriverOnUs, 0);
      CHECK_EQ(gDriverOffUs - gLine.ends[0], postDelayUs(baud));
    }
  }

  // A link that is restarted, as a config update restarts it: ArduinoRS485 puts its own delay
  // before a frame back when it finds none set, and the client takes it out again.
  gCase = "link restart";
  startLink(1000, 9600);
  startLink(1000, 9600);
  answerNext(GOOD, 1000);
  CHECK_EQ(request(READ3, 1000, 9600), ss::SSIO_OK);
  CHECK_EQ(gLine.frames, 1);
  if (gLine.frames == 1) {
    CHECK_EQ(gLine.starts[0] - gDriverOnUs, 0);
    CHECK_EQ(gDriverOffUs - gLine.ends[0], postDelayUs(9600));
  }
}

// ============================================================================
// The time limit on a request
// ============================================================================
static uint64_t gLongestRequestUs = 0;

// Every request the client sends goes out under a time limit on the port that ArduinoModbus reads
// (SolarRS485, SolarRequestLimit): whatever comes back, and however slowly, the request ends
// within sunsaver::modbusRequestLimitMs(), which a programming run counts on for its own limit
// and the client for its watchdog. A reply that comes late but in time still goes through. What a
// request that failed is taken for: refused when the controller answered with an exception,
// unanswered otherwise, and only an unanswered one starts the line rest.
static void testRequestsEndInTime() {
  static const uint16_t kTimeouts[] = {500, 1000, 1500, 1800, 2000, 3000, 4000};
  static const uint32_t kBauds[] = {9600, 57600, 115200};
  for (uint32_t baud : kBauds) {
    for (uint16_t timeoutMs : kTimeouts) {
      const uint64_t limitUs = (uint64_t)ss::modbusRequestLimitMs(timeoutMs) * 1000u;
      for (Kind kind : kKinds) {
        for (int a = 0; a < ANSWERS; ++a) {
          const Answer how = (Answer)a;
          gCase = fmtStr("%u baud, timeout %u, %s, %s", (unsigned)baud, (unsigned)timeoutMs, kKindNames[kind],
                         kAnswerNames[how]);
          startLink(timeoutMs, baud);
          answerNext(how, timeoutMs);
          const uint64_t t0 = gNowUs;
          gRequestFromUs = t0;
          const ss::IoStatus status = request(kind, timeoutMs, baud);
          gRequestFromUs = 0;
          const uint64_t endUs = gNowUs;
          gLongestRequestUs = std::max(gLongestRequestUs, endUs - t0);
          CHECK_EQ(gLine.frames, 1);
          CHECK_EQ(status, goesThrough(how) ? ss::SSIO_OK : how == REFUSED ? ss::SSIO_REFUSED : ss::SSIO_NO_REPLY);
          CHECK_LE(endUs - t0, limitUs);
          CHECK(gManager.lineResting() == (status == ss::SSIO_NO_REPLY));
          // The port reads again as it should once the request is over.
          gLine.stop();
          gLine.arrive(gNowUs, 0xAA);
          CHECK(sSolarRS485.available() >= 1);
          CHECK(sSolarRS485.peek() >= 0);

          // The next request, on the same link: a reply that comes late but in time goes through,
          // after what the one before left on the line. A read waits for the end of the line rest
          // first (waitForLineRest()); a run rests between its requests instead
          // (ChargerProgramPort::rest()), so its write and its restart command go out at once here.
          answerNext(LATE, timeoutMs);
          const uint64_t t1 = gNowUs;
          gRequestFromUs = t1;
          const ss::IoStatus next = request(kind, timeoutMs, baud);
          gRequestFromUs = 0;
          CHECK_EQ(next, ss::SSIO_OK);
          CHECK_LE(gNowUs - t1, limitUs + (uint64_t)timeoutMs * 1000u);
          CHECK_EQ(gLine.frames, 2);
          if (gLine.frames == 2 && status == ss::SSIO_NO_REPLY && kind != WRITE6 && kind != COIL5) {
            // The rest counts in whole milliseconds of millis().
            CHECK_GE(gLine.starts[1] + 1100u, endUs + (uint64_t)timeoutMs * 1000u);
          }
        }
      }
    }
  }
}

// The limit is up once its milliseconds have passed by millis(), not one later, and it runs
// across the wrap of millis(), which comes every 49.7 days on the Opta. Without a limit the port
// reads as RS485Class does.
static void testLimitEnds() {
  startLink(1000, 9600);
  gCase = "the limit's end";
  const uint64_t fromMs = gNowUs / 1000u + 5000u;
  gNowUs = fromMs * 1000u + 500u;
  gLine.arrive(gNowUs, 0x22);
  sSolarRS485.limit(1000);  // millis() reads fromMs here
  gNowUs = (fromMs + 999u) * 1000u + 100u;
  CHECK_EQ(sSolarRS485.available(), 1);
  CHECK_EQ(sSolarRS485.peek(), 0x22);
  gNowUs = (fromMs + 1000u) * 1000u + 100u;
  CHECK_EQ(sSolarRS485.available(), 0);
  CHECK_EQ(sSolarRS485.peek(), -1);
  CHECK_EQ(sSolarRS485.read(), -1);
  sSolarRS485.unlimit();
  CHECK_EQ(sSolarRS485.available(), 1);
  CHECK_EQ(sSolarRS485.read(), 0x22);

  // A limit of 0 ms is up at once, and the scope of a request's limit ends it.
  gCase = "the limit's scope";
  gLine.arrive(gNowUs, 0x33);
  sSolarRS485.limit(0);
  CHECK_EQ(sSolarRS485.available(), 0);
  sSolarRS485.unlimit();
  {
    const SolarRequestLimit limit;  // the limit of a request with the link's timeout of 1 s
    CHECK_EQ(sSolarRS485.available(), 1);
    gNowUs += (uint64_t)ss::modbusReplyLimitMs(1000) * 1000u - 2000u;
    CHECK_EQ(sSolarRS485.available(), 1);
    gNowUs += 3000u;
    CHECK_EQ(sSolarRS485.available(), 0);
  }
  CHECK_EQ(sSolarRS485.available(), 1);
  CHECK_EQ(sSolarRS485.read(), 0x33);

  gCase = "the limit across the wrap of millis()";
  gLine.clear();
  gNowUs = ((gNowUs / 4294967296000ull) + 1u) * 4294967296000ull - 300000u;  // 300 ms before millis() wraps
  gLine.arrive(gNowUs, 0x11);
  sSolarRS485.limit(1000);
  CHECK_EQ(sSolarRS485.available(), 1);
  gNowUs += 100000;  // before the wrap
  CHECK_EQ(sSolarRS485.available(), 1);
  CHECK_EQ(sSolarRS485.peek(), 0x11);
  gNowUs += 899000;  // after it, 1 ms before the limit is up
  CHECK_EQ(sSolarRS485.available(), 1);
  gNowUs += 2000;
  CHECK_EQ(sSolarRS485.available(), 0);
  CHECK_EQ(sSolarRS485.peek(), -1);
  CHECK_EQ(sSolarRS485.read(), -1);
  sSolarRS485.unlimit();
  CHECK_EQ(sSolarRS485.read(), 0x11);
  gNowUs += 3600000000ull;  // the tests after this one stay clear of the wrap
}

// ============================================================================
// A refusal, or no usable reply
// ============================================================================

// A request the controller answers with a Modbus exception of code 1 to 8 was refused: the
// controller is there and has answered, and the line is free. Anything else that is no answer to
// the request counts as none, and the line rests a Modbus timeout after it, since a late reply may
// follow: no reply at all, an exception of another code (10 and 11 come from a gateway whose
// device did not answer), and an exception frame that does not fit the request. The client goes
// by the words ArduinoModbus has for the error (ModbusRTUClient.lastError()), so this also pins
// the words of the library version the suite is built with.
static void testRefusalOrMiss() {
  static const int kCodes[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0x40, 0xFF};
  for (Kind kind : kKinds) {
    for (int code : kCodes) {
      gCase = fmtStr("%s, exception %d", kKindNames[kind], code);
      startLink(1000, 9600);
      gLine.controller = [code](const std::vector<uint8_t> &req, uint64_t endUs) {
        gLine.controller = nullptr;
        putOnLine(exceptionTo(req, (uint8_t)code), endUs + 50000);
      };
      const uint64_t t0 = gNowUs;
      gRequestFromUs = t0;
      const ss::IoStatus status = request(kind, 1000, 9600);
      gRequestFromUs = 0;
      const bool refusal = code >= 1 && code <= 8;
      CHECK_EQ(status, refusal ? ss::SSIO_REFUSED : ss::SSIO_NO_REPLY);
      CHECK(gManager.lineResting() == !refusal);
      CHECK_EQ(gLine.frames, 1);
      // An exception is a whole reply: the request ends with it, long before the timeout.
      CHECK_LE(gNowUs - t0, 200000u);
    }

    // An exception frame for another function than the one asked, and one that is a byte longer
    // than an exception is: no answer to this request.
    for (int shape = 0; shape < 2; ++shape) {
      gCase = fmtStr("%s, %s", kKindNames[kind], shape == 0 ? "exception for another function" : "exception too long");
      startLink(1000, 9600);
      gLine.controller = [shape](const std::vector<uint8_t> &req, uint64_t endUs) {
        gLine.controller = nullptr;
        if (shape == 0) {
          putOnLine(withCrc({req[0], (uint8_t)((req[1] ^ 0x08) | 0x80), 2}), endUs + 50000);
        } else {
          putOnLine(withCrc({req[0], (uint8_t)(req[1] | 0x80), 2, 0}), endUs + 50000);
        }
      };
      gRequestFromUs = gNowUs;
      const ss::IoStatus status = request(kind, 1000, 9600);
      gRequestFromUs = 0;
      CHECK_EQ(status, ss::SSIO_NO_REPLY);
      CHECK(gManager.lineResting());
      CHECK_EQ(gLine.frames, 1);
    }
  }

  // The list of words, one by one: every exception the controller itself can answer with, and
  // nothing else.
  gCase = "the words of a refusal";
  static const char *const kRefusals[] = {"Illegal function", "Illegal data address", "Illegal data value",
                                          "Slave device or server failure", "Acknowledge",
                                          "Slave device or server is busy", "Negative acknowledge",
                                          "Memory parity error"};
  for (const char *text : kRefusals) {
    CHECK(solarErrorIsRefusal(text));
  }
  static const char *const kMisses[] = {"Gateway path unavailable", "Target device failed to respond", "Invalid CRC",
                                        "Invalid data", "Invalid exception code", "Too many data",
                                        "Response not from requested slave", "Connection timed out", "unknown", "",
                                        "Illegal", "Illegal function "};
  for (const char *text : kMisses) {
    CHECK(!solarErrorIsRefusal(text));
  }
}

// The poll's diagnostics (the last error, its tag, the register it failed at and the time it took)
// describe the polls: a request of the charger check or of a programming run puts them back as
// it found them. The line rest that such a request starts is not put back.
static void testPollDiagnosticsKept() {
  gCase = "poll diagnostics";
  startLink(1000, 9600);
  // A read of the poll that the controller refuses, with exception 2.
  answerNext(REFUSED, 1000);
  CHECK_EQ(request(READ3, 1000, 9600), ss::SSIO_REFUSED);
  CHECK(strcmp(gManager.getLastModbusError(), "Illegal data address") == 0);
  CHECK(strcmp(gManager.getLastModbusErrorTag(), "ida") == 0);
  CHECK_EQ(gManager.getLastModbusFailAddress(), 0x0008);
  const uint16_t tookMs = gManager.getLastModbusResponseMs();
  CHECK(tookMs >= 50 && tookMs <= 80);
  CHECK(!gManager.lineResting());

#if TANKALARM_SUNSAVER_PROGRAMMING
  static const Kind kOthers[] = {CHECK3, CHECK4, WRITE6, COIL5, RUN_READ};
#else
  static const Kind kOthers[] = {CHECK3, CHECK4};
#endif
  for (Kind kind : kOthers) {
    for (Answer how : {GOOD, NONE, BAD_CRC}) {
      gCase = fmtStr("poll diagnostics after %s, %s", kKindNames[kind], kAnswerNames[how]);
      gNowUs += 5000000;  // past any line rest
      answerNext(how, 1000);
      CHECK_EQ(request(kind, 1000, 9600), how == GOOD ? ss::SSIO_OK : ss::SSIO_NO_REPLY);
      CHECK(strcmp(gManager.getLastModbusError(), "Illegal data address") == 0);
      CHECK(strcmp(gManager.getLastModbusErrorTag(), "ida") == 0);
      CHECK_EQ(gManager.getLastModbusFailAddress(), 0x0008);
      CHECK_EQ(gManager.getLastModbusResponseMs(), tookMs);
      CHECK(gManager.lineResting() == (how != GOOD));
    }
  }
}

// The poll and the charger check send as they did before charger programming came: onto a line
// that carries bytes too. Only a programming run waits for a quiet line.
static void testPollDoesNotWaitForQuiet() {
  for (Kind kind : {READ3, CHECK4}) {
    gCase = fmtStr("%s on a noisy line", kKindNames[kind]);
    startLink(1000, 9600);
    const uint64_t callUs = gNowUs;
    for (uint64_t i = 0; i < 3000000ull / gLine.charUs(); ++i) {
      gLine.arrive(callUs - 5000 + i * gLine.charUs(), 0x55);
    }
    gRequestFromUs = callUs;
    CHECK_EQ(request(kind, 1000, 9600), ss::SSIO_NO_REPLY);
    gRequestFromUs = 0;
    CHECK_EQ(gLine.frames, 1);
    if (gLine.frames == 1) {
      CHECK_LE(gLine.starts[0], callUs + 1000u);  // no wait: what the port held is dropped, and it goes
    }
  }
}

#if TANKALARM_SUNSAVER_PROGRAMMING
// ============================================================================
// The wait for a quiet line before a request of a programming run
// ============================================================================
static uint64_t gLongestQuietWaitUs = 0;
static const uint32_t kQuietBauds[] = {9600, 57600, 115200};
static const uint16_t kQuietTimeouts[] = {500, 1000, 4000};
static const uint64_t kQuietWaitUs = (uint64_t)ss::MODBUS_QUIET_WAIT_MS * 1000u;

// The silence Modbus RTU wants before a frame: 3.5 characters of 11 bits, rounded up, and at
// least 1750 us.
static void testFrameGap() {
  gCase = "frame gap";
  CHECK_EQ(modbusFrameGapUs(9600), 4011);
  CHECK_EQ(modbusFrameGapUs(19200), 2006);
  CHECK_EQ(modbusFrameGapUs(38400), 1750);
  CHECK_EQ(modbusFrameGapUs(57600), 1750);
  CHECK_EQ(modbusFrameGapUs(115200), 1750);
  CHECK_EQ(modbusFrameGapUs(0), 4011);  // no baud rate named: the default's
  for (uint32_t baud = 1200; baud <= 115200; baud += 600) {
    const uint64_t gapUs = (38500000ull + baud - 1) / baud;
    CHECK_EQ(modbusFrameGapUs(baud), gapUs < 1750 ? 1750 : gapUs);
  }
}

// The frames a run's port sends: a read with the function it was given, a write with function 6,
// and the restart command with function 5 and the value that switches a coil on.
static void testFramesOfARun() {
  gCase = "frames of a run";
  startLink(1000, 9600);
  answerAsController(1);
  ChargerProgramPort port(1, ss::FunctionChoice(3), 1000, 9600, noHook);
  uint16_t raw = 0;
  CHECK_EQ(port.readRegister(0xE01A, &raw), ss::SSIO_OK);
  CHECK_EQ(raw, kWord);
  CHECK_EQ(port.writeRegister(0xE000, 0x1234), ss::SSIO_OK);
  CHECK_EQ(port.writeCoil(ss::COIL_RESTART), ss::SSIO_OK);
  ChargerProgramPort other(7, ss::FunctionChoice(4), 1000, 9600, noHook);
  raw = 0x5A5A;
  CHECK_EQ(other.readRegister(0x0012, &raw), ss::SSIO_NO_REPLY);  // the controller here has address 1
  CHECK_EQ(raw, 0x5A5A);                                          // and a miss leaves the value alone
  gLine.controller = nullptr;
  CHECK_EQ(gLine.frames, 4);
  if (gLine.frames == 4) {
    CHECK(gLine.sent[0] == withCrc({1, 3, 0xE0, 0x1A, 0x00, 0x01}));
    CHECK(gLine.sent[1] == withCrc({1, 6, 0xE0, 0x00, 0x12, 0x34}));
    CHECK(gLine.sent[2] == withCrc({1, 5, 0x00, 0xFF, 0xFF, 0x00}));
    CHECK(gLine.sent[3] == withCrc({7, 4, 0x00, 0x12, 0x00, 0x01}));
  }
  CHECK_EQ(port.controller(), 1);
  CHECK_EQ(other.controller(), 7);
  CHECK_EQ(port.timeoutMs(), 1000);
  CHECK_EQ(port.readFunction(), 3);
  CHECK_EQ(port.requestLimitMs(), ss::modbusRequestLimitMs(1000));
}

// A run that goes well sends its requests with no rest between them. ArduinoModbus keeps no
// silence between two frames, so each request waits until the line has been quiet for the frame
// gap after the last byte of the reply before it, and no longer: after a request of the poll,
// after a refusal, and on a line quiet since long before, which it watches for one gap all the
// same.
static void testGapAfterAReply() {
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    gCase = fmtStr("gap after a reply: %u baud", (unsigned)baud);
    startLink(1000, baud);
    // The poll's last request, then a run's: a read, a write and its read-back, the restart
    // command, a refused write, and a read after it.
    static const Kind kSequence[] = {READ3, RUN_READ, WRITE6, RUN_READ, COIL5, WRITE6, RUN_READ};
    static const Answer kAnswers[] = {GOOD, GOOD, GOOD, GOOD, GOOD, REFUSED, GOOD};
    uint64_t lastByteUs = 0;
    for (size_t i = 0; i < sizeof(kSequence) / sizeof(kSequence[0]); ++i) {
      answerNext(kAnswers[i], 1000);
      const ss::IoStatus status = request(kSequence[i], 1000, baud);
      CHECK_EQ(status, kAnswers[i] == GOOD ? ss::SSIO_OK : ss::SSIO_REFUSED);
      CHECK_EQ(gLine.starts.size(), i + 1);
      if (gLine.starts.size() != i + 1) {
        break;
      }
      if (i > 0) {
        CHECK_GE(gLine.starts[i], lastByteUs + gapUs);
        CHECK_LE(gLine.starts[i], lastByteUs + gapUs + 1000u);
      }
      lastByteUs = gLine.lastByteUs;
    }
    // A line quiet since long before: the request watches it for a gap first, and no more.
    for (Kind kind : kRunKinds) {
      gCase = fmtStr("gap on a quiet line: %u baud, %s", (unsigned)baud, kKindNames[kind]);
      startLink(1000, baud);
      const uint64_t callUs = gNowUs;
      answerNext(GOOD, 1000);
      CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
      CHECK_EQ(gLine.starts.size(), 1);
      if (gLine.starts.size() == 1) {
        CHECK_GE(gLine.starts[0], callUs + gapUs);
        CHECK_LE(gLine.starts[0], callUs + gapUs + 1000u);
        gLongestQuietWaitUs = std::max(gLongestQuietWaitUs, gLine.starts[0] - callUs);
      }
    }
  }
}

// A request of a run got no reply, and the run rested a timeout (ChargerProgramPort::rest()). A
// reply that comes later still, at the speed of the line, has its first byte show `offsetUs`
// before the next request is asked for (0: just then), or after it: within the first character a
// byte that was on its way, later a reply that starts within the gap the request watches. That
// request goes out only once the line has been quiet for the frame gap after the reply's last
// byte, no later than it needs to, goes through, and ends within the request limit.
static void testLateReplyIsWaitedOut() {
  static const int kLateBytes[] = {7, 15};  // a reply to a read of one register, and of five
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    const int32_t kOffsetsUs[] = {-30000, -12000, -9000, -6000, -3000, -1000, -200, 0,
                                  1,      80,     500,   (int32_t)gapUs / 2, (int32_t)gapUs - 150};
    for (uint16_t timeoutMs : kQuietTimeouts) {
      const uint64_t limitUs = (uint64_t)ss::modbusRequestLimitMs(timeoutMs) * 1000u;
      for (Kind kind : kRunKinds) {
        for (int lateBytes : kLateBytes) {
          for (int32_t offsetUs : kOffsetsUs) {
            gCase = fmtStr("late reply: %u baud, timeout %u, %s, %d bytes from %ld us", (unsigned)baud,
                           (unsigned)timeoutMs, kKindNames[kind], lateBytes, (long)offsetUs);
            startLink(timeoutMs, baud);
            answerNext(NONE, timeoutMs);
            gRequestFromUs = gNowUs;
            CHECK_EQ(request(kind, timeoutMs, baud), ss::SSIO_NO_REPLY);
            {
              ChargerProgramPort port(1, ss::FunctionChoice(4), timeoutMs, baud, noHook);
              port.rest(timeoutMs, true);
            }
            const uint64_t callUs = gNowUs;
            const uint64_t ch = gLine.charUs();
            const uint64_t firstUs = (uint64_t)((int64_t)callUs + offsetUs);
            for (int i = 0; i < lateBytes; ++i) {
              gLine.arrive(firstUs + (uint64_t)i * ch, (uint8_t)(0x41 + i));
            }
            const uint64_t lastUs = firstUs + (uint64_t)(lateBytes - 1) * ch;
            answerNext(GOOD, timeoutMs);
            gRequestFromUs = callUs;
            CHECK_EQ(request(kind, timeoutMs, baud), ss::SSIO_OK);
            gRequestFromUs = 0;
            CHECK_EQ(gLine.starts.size(), 2);
            if (gLine.starts.size() == 2) {
              CHECK_GE(gLine.starts[1], lastUs + gapUs);
              // Bytes already in the port when the request is asked for show then: the port
              // cannot tell how long they have waited, so the gap counts from then.
              CHECK_LE(gLine.starts[1], std::max(callUs, lastUs) + gapUs + 2000u);
              gLongestQuietWaitUs = std::max(gLongestQuietWaitUs, gLine.starts[1] - callUs);
            }
            CHECK_LE(gNowUs - callUs, limitUs);
          }
        }
      }
    }
  }
}

// A byte on its way when a request is asked for shows only once it is whole. On a line quiet
// since long before (the request before ended 10 s earlier), and on a link that has sent nothing
// yet, a late reply whose first byte shows `afterUs` after the call is waited out: the request
// goes out a gap after its last byte, and no later than it needs to.
static void testByteOnItsWay() {
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    for (Kind kind : kRunKinds) {
      for (int fresh = 0; fresh < 2; ++fresh) {
        const uint64_t kAfterUs[] = {1, 40, gapUs / 3, gapUs - 150};
        for (uint64_t afterUs : kAfterUs) {
          gCase = fmtStr("on its way: %u baud, %s, %s, first byte %llu us after the call", (unsigned)baud,
                         kKindNames[kind], fresh ? "new link" : "quiet for 10 s", (unsigned long long)afterUs);
          startLink(1000, baud);
          if (!fresh) {
            answerNext(GOOD, 1000);
            CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
            gNowUs += 10000000;
          }
          const uint64_t callUs = gNowUs;
          const uint64_t ch = gLine.charUs();
          for (int i = 0; i < 7; ++i) {
            gLine.arrive(callUs + afterUs + (uint64_t)i * ch, (uint8_t)(0x30 + i));
          }
          const uint64_t lastUs = callUs + afterUs + 6u * ch;
          answerNext(GOOD, 1000);
          gRequestFromUs = callUs;
          CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
          gRequestFromUs = 0;
          const size_t n = fresh ? 1 : 2;
          CHECK_EQ(gLine.starts.size(), n);
          if (gLine.starts.size() == n) {
            CHECK_GE(gLine.starts[n - 1], lastUs + gapUs);
            CHECK_LE(gLine.starts[n - 1], lastUs + gapUs + 2000u);
            gLongestQuietWaitUs = std::max(gLongestQuietWaitUs, gLine.starts[n - 1] - callUs);
          }
        }
      }
    }
  }
}

// A byte shows in the port only once it is whole, a character after it began, so one that begins
// in the last character of the gap the wait watches would show only after the gap, and the
// request would go out into it. The wait reads the USART's BUSY flag too (solarLineBusy()), which
// is set from the byte's start bit on. On a line quiet for 10 s, a late reply of 7 bytes whose
// first byte begins `beginUs` after the call, in that last character (from its first microsecond
// to 60 us before the USART would take its start bit at the gap's end, since the code looks every
// 50 us), is waited out: the request goes out a gap after its last byte, and no later than it
// needs to.
static void testByteInTheLastCharacter() {
  long cases = 0;
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    for (Kind kind : kRunKinds) {
      startLink(1000, baud);
      const uint64_t ch = gLine.charUs();
      const uint64_t detectUs = gLine.detectUs();
      const uint64_t kBeginUs[] = {gapUs - ch + 1, gapUs - ch / 2, gapUs - detectUs - 60};
      for (uint64_t beginUs : kBeginUs) {
        gCase = fmtStr("last character: %u baud, %s, first byte begins %llu us after the call", (unsigned)baud,
                       kKindNames[kind], (unsigned long long)beginUs);
        startLink(1000, baud);
        answerNext(GOOD, 1000);
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        gNowUs += 10000000;
        const uint64_t callUs = gNowUs;
        for (int i = 0; i < 7; ++i) {
          gLine.arrive(callUs + beginUs + (uint64_t)(i + 1) * ch, (uint8_t)(0x30 + i));
        }
        const uint64_t lastUs = callUs + beginUs + 7u * ch;  // when the last byte is whole
        answerNext(GOOD, 1000);
        gRequestFromUs = callUs;
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        gRequestFromUs = 0;
        CHECK_EQ(gLine.starts.size(), 2);
        if (gLine.starts.size() == 2) {
          CHECK_GE(gLine.starts[1], lastUs + gapUs);
          CHECK_LE(gLine.starts[1], lastUs + gapUs + 2000u);
          gLongestQuietWaitUs = std::max(gLongestQuietWaitUs, gLine.starts[1] - callUs);
        }
        ++cases;
      }
    }
  }
  gCase = "last character";
  CHECK_EQ(cases, 27);
}

// Across the wrap of micros(), every 71.6 minutes on the Opta. First the request before ends just
// before it, and the next follows at once: the gap counts across the wrap. Then a run rests after
// a miss up to just before the wrap, and a late reply's bytes and the wait for a quiet line
// straddle it.
static void testQuietAcrossTheWrapOfMicros() {
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    for (Kind kind : kRunKinds) {
      startLink(1000, baud);
      answerNext(GOOD, 1000);
      const uint64_t a0 = gNowUs;
      CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
      const uint64_t tookUs = gNowUs - a0;  // how long one that is answered at once takes here
      static const uint64_t kBeforeUs[] = {300, 1000, 3000};
      for (uint64_t beforeUs : kBeforeUs) {
        gCase = fmtStr("wrap of micros(): %u baud, %s, request ends %llu us before it", (unsigned)baud,
                       kKindNames[kind], (unsigned long long)beforeUs);
        startLink(1000, baud);
        const uint64_t wrapUs = ((gNowUs >> 32) + 1) << 32;
        gNowUs = wrapUs - beforeUs - tookUs;
        answerNext(GOOD, 1000);
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        const uint64_t endUs = gNowUs;
        const uint64_t lastByteUs = gLine.lastByteUs;
        CHECK(endUs < wrapUs && endUs + beforeUs + 200 >= wrapUs);
        answerNext(GOOD, 1000);
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        CHECK_EQ(gLine.starts.size(), 2);
        if (gLine.starts.size() == 2) {
          CHECK_GE(gLine.starts[1], lastByteUs + gapUs);
          CHECK_LE(gLine.starts[1], endUs + gapUs + 1000u);
        }
      }
      for (int32_t offsetUs : {-6000, -2000, 0}) {
        gCase = fmtStr("wrap of micros(): %u baud, %s, late reply from %ld us", (unsigned)baud, kKindNames[kind],
                       (long)offsetUs);
        startLink(1000, baud);
        answerNext(NONE, 1000);
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_NO_REPLY);
        {
          ChargerProgramPort port(1, ss::FunctionChoice(4), 1000, baud, noHook);
          port.rest(1000, true);
        }
        const uint64_t wrapUs = ((gNowUs >> 32) + 1) << 32;
        gNowUs = wrapUs - 2000;  // a longer rest: the line stays quiet
        const uint64_t callUs = gNowUs;
        const uint64_t ch = gLine.charUs();
        const uint64_t firstUs = (uint64_t)((int64_t)callUs + offsetUs);
        for (int i = 0; i < 7; ++i) {
          gLine.arrive(firstUs + (uint64_t)i * ch, (uint8_t)(0x61 + i));
        }
        const uint64_t lastUs = firstUs + 6u * ch;
        answerNext(GOOD, 1000);
        gRequestFromUs = callUs;
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        gRequestFromUs = 0;
        CHECK_EQ(gLine.starts.size(), 2);
        if (gLine.starts.size() == 2) {
          CHECK_GE(gLine.starts[1], lastUs + gapUs);
          CHECK_LE(gLine.starts[1], std::max(callUs, lastUs) + gapUs + 2000u);
        }
        CHECK_LE(gNowUs - callUs, (uint64_t)ss::modbusRequestLimitMs(1000) * 1000u);
      }
    }
  }
}

// A line that never goes quiet: bytes at the speed of the line from before the request is asked
// for (another master, or a line that picks up garbage). The request does not go out into them:
// once the wait is up, sunsaver::MODBUS_QUIET_WAIT_MS after it was asked for, it comes back
// SSIO_NOT_SENT. Nothing went out on the line, and no line rest starts, since no reply can come.
static void testNoisyLineGetsNoRequest() {
  for (uint32_t baud : kQuietBauds) {
    for (uint16_t timeoutMs : kQuietTimeouts) {
      const uint64_t limitUs = (uint64_t)ss::modbusRequestLimitMs(timeoutMs) * 1000u;
      for (Kind kind : kRunKinds) {
        for (int spacing = 1; spacing <= 3; ++spacing) {
          // Bytes back to back, and with a gap of one and two characters between them: never the
          // 3.5 characters of a frame gap.
          gCase = fmtStr("noisy line: %u baud, timeout %u, %s, a byte every %d characters", (unsigned)baud,
                         (unsigned)timeoutMs, kKindNames[kind], spacing);
          startLink(timeoutMs, baud);
          answerNext(GOOD, timeoutMs);
          CHECK_EQ(request(kind, timeoutMs, baud), ss::SSIO_OK);
          const uint64_t callUs = gNowUs;
          const uint64_t ch = gLine.charUs();
          for (uint64_t i = 0; i < 3000000ull / (ch * (uint64_t)spacing); ++i) {
            gLine.arrive(callUs - 5000 + i * ch * (uint64_t)spacing, 0x55);
          }
          answerNext(GOOD, timeoutMs);
          gRequestFromUs = callUs;
          const ss::IoStatus status = request(kind, timeoutMs, baud);
          gRequestFromUs = 0;
          CHECK_EQ(status, ss::SSIO_NOT_SENT);
          CHECK_EQ(gLine.starts.size(), 1);  // nothing went out after the first request
          CHECK(gLine.tx.empty());
          CHECK_GE(gNowUs, callUs + kQuietWaitUs);
          CHECK_LE(gNowUs, callUs + kQuietWaitUs + 1000u);
          CHECK_LE(gNowUs - callUs, limitUs);
          CHECK(!gManager.lineResting());
          gLine.controller = nullptr;
        }
      }
    }
  }
}

// Noise that stops: its last byte shows `lastAfterUs` after the request is asked for. The request
// goes out a gap after that byte when that is within the wait, and not at all when it is not; a
// gap that ends within 300 us of the wait's end may go either way.
static void testNoiseThatStops() {
  for (uint32_t baud : kQuietBauds) {
    const uint64_t gapUs = modbusFrameGapUs(baud);
    const uint64_t ch = 11000000ull / baud;
    std::vector<uint64_t> lastAfter;
    for (uint64_t us = 0; us <= kQuietWaitUs + 2000; us += 1000) {
      lastAfter.push_back(us);
    }
    for (int64_t d : {-700, -350, 350, 700}) {
      lastAfter.push_back((uint64_t)((int64_t)(kQuietWaitUs - gapUs) + d));
    }
    for (Kind kind : kRunKinds) {
      for (uint64_t lastAfterUs : lastAfter) {
        gCase = fmtStr("noise that stops: %u baud, %s, last byte %llu us after the call", (unsigned)baud,
                       kKindNames[kind], (unsigned long long)lastAfterUs);
        startLink(1000, baud);
        answerNext(GOOD, 1000);
        CHECK_EQ(request(kind, 1000, baud), ss::SSIO_OK);
        const uint64_t callUs = gNowUs;
        const uint64_t lastUs = callUs + lastAfterUs;
        // Bytes back to back from 20 ms before the call up to the last one.
        const uint64_t count = (lastUs - (callUs - 20000)) / ch;
        for (uint64_t i = 0; i <= count; ++i) {
          gLine.arrive(lastUs - i * ch, 0x66);
        }
        answerNext(GOOD, 1000);
        gRequestFromUs = callUs;
        const ss::IoStatus status = request(kind, 1000, baud);
        gRequestFromUs = 0;
        const uint64_t quietAtUs = lastUs + gapUs;
        if (quietAtUs + 300 <= callUs + kQuietWaitUs) {
          CHECK_EQ(status, ss::SSIO_OK);
          CHECK_EQ(gLine.starts.size(), 2);
          if (gLine.starts.size() == 2) {
            CHECK_GE(gLine.starts[1], quietAtUs);
            // What the port held at the call shows then, and reading it takes a moment here:
            // up to 256 bytes at 4 us each.
            CHECK_LE(gLine.starts[1], std::max(quietAtUs, callUs + 4 * 256 + gapUs) + 1000u);
          }
        } else if (quietAtUs >= callUs + kQuietWaitUs + 300) {
          CHECK_EQ(status, ss::SSIO_NOT_SENT);
          CHECK_EQ(gLine.starts.size(), 1);
          CHECK_GE(gNowUs, callUs + kQuietWaitUs);
          CHECK_LE(gNowUs, callUs + kQuietWaitUs + 1000u);
        } else {
          CHECK(status == ss::SSIO_OK || status == ss::SSIO_NOT_SENT);
          CHECK_EQ(gLine.starts.size(), status == ss::SSIO_OK ? 2 : 1);
        }
        gLine.controller = nullptr;
      }
    }
  }
}

// ============================================================================
// A read that looks for its function
// ============================================================================
static uint64_t gLongestReadUs = 0;

// A refusal (an exception, code 2) whose parts come as late as libmodbus lets them: its first two
// bytes as the response timeout ends, its code within the byte timeout after them, and its CRC
// within the next byte timeout, its last byte 3 ms before the port's limit is up.
static void slowRefusal(const std::vector<uint8_t> &req, uint64_t endUs, uint16_t timeoutMs) {
  const uint64_t ch = gLine.charUs();
  const uint64_t limitEndUs = endUs - req.size() * ch + (uint64_t)ss::modbusReplyLimitMs(timeoutMs) * 1000u;
  const std::vector<uint8_t> f = exceptionTo(req, 2);
  const uint64_t a = endUs + timeoutMs * 1000ull - 2000;
  const uint64_t b = std::min<uint64_t>(a + 450000ull, limitEndUs - 10000);
  const uint64_t d = limitEndUs - 3000;
  gLine.arrive(a, f[0]);
  gLine.arrive(a + ch, f[1]);
  gLine.arrive(b, f[2]);
  gLine.arrive(b + (d - b) / 2, f[3]);
  gLine.arrive(d, f[4]);
}

// While a port does not know which read function its controller answers, a read that is refused
// with the first is asked again with the other. Function 3 is refused here as late as libmodbus
// and the port's limit let a refusal come, and function 4 is then answered in each way a request
// can be. The read ends within the port's requestLimitMs(), which a run counts for it: two
// requests while the function is not known, one once it is. Its second request waits for a quiet
// line like any other, and is not sent onto a line that is not.
static void testReadFindsItsFunction() {
  static const uint16_t kTimeouts[] = {500, 1000, 1500, 1800, 2000, 3000, 4000};
  for (uint32_t baud : kQuietBauds) {
    for (uint16_t timeoutMs : kTimeouts) {
      for (int a = 0; a < ANSWERS; ++a) {
        const Answer second = (Answer)a;
        gCase = fmtStr("function: %u baud, timeout %u, refused late, then %s", (unsigned)baud, (unsigned)timeoutMs,
                       kAnswerNames[second]);
        startLink(timeoutMs, baud);
        int stage = 0;
        gLine.controller = [timeoutMs, second, &stage](const std::vector<uint8_t> &req, uint64_t endUs) {
          if (stage++ == 0) {
            slowRefusal(req, endUs, timeoutMs);
          } else {
            schedule(second, timeoutMs, req, endUs);
          }
        };
        ChargerProgramPort port(1, ss::FunctionChoice(0, 3), timeoutMs, baud, noHook);
        CHECK_EQ(port.readFunction(), 0);
        CHECK_EQ(port.requestLimitMs(), 2 * ss::modbusRequestLimitMs(timeoutMs));
        const uint64_t budgetUs = (uint64_t)port.requestLimitMs() * 1000u;
        uint16_t raw = 0;
        const uint64_t t0 = gNowUs;
        gRequestFromUs = t0;
        const ss::IoStatus status = port.readRegister(0x0008, &raw);
        gRequestFromUs = 0;
        const uint64_t took = gNowUs - t0;
        gLongestReadUs = std::max(gLongestReadUs, took);
        gLine.controller = nullptr;
        CHECK_EQ(gLine.frames, 2);  // the refusal counted as an answer: function 4 was asked
        if (gLine.frames == 2) {
          CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
          CHECK(gLine.sent[1] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
        }
        CHECK_LE(took, budgetUs);
        if (goesThrough(second)) {
          CHECK_EQ(status, ss::SSIO_OK);
          CHECK_EQ(raw, kWord);
          CHECK_EQ(port.readFunction(), 4);
          // Once the function is known, one request.
          CHECK_EQ(port.requestLimitMs(), ss::modbusRequestLimitMs(timeoutMs));
        } else {
          // Refused with both, the register is refused; unanswered with the second, unanswered.
          CHECK_EQ(status, second == REFUSED ? ss::SSIO_REFUSED : ss::SSIO_NO_REPLY);
          CHECK_EQ(port.readFunction(), 0);
          CHECK_EQ(port.requestLimitMs(), 2 * ss::modbusRequestLimitMs(timeoutMs));
        }
        CHECK(gManager.lineResting() == (status == ss::SSIO_NO_REPLY));
      }
    }
  }

  // Function 3 is refused, and then the line carries noise before function 4 is asked. That
  // request is not sent, and the read comes back so.
  for (uint32_t baud : kQuietBauds) {
    gCase = fmtStr("function, then noise: %u baud", (unsigned)baud);
    startLink(1000, baud);
    gLine.controller = [](const std::vector<uint8_t> &req, uint64_t endUs) {
      gLine.controller = nullptr;
      const uint64_t ch = gLine.charUs();
      const std::vector<uint8_t> f = exceptionTo(req, 2);
      putOnLine(f, endUs + 50000);
      const uint64_t noiseFromUs = endUs + 50000 + f.size() * ch + 500;
      for (uint64_t i = 0; i < 2000000ull / ch; ++i) {
        gLine.arrive(noiseFromUs + i * ch, 0x77);
      }
    };
    ChargerProgramPort port(1, ss::FunctionChoice(0, 3), 1000, baud, noHook);
    uint16_t raw = 0;
    const uint64_t t0 = gNowUs;
    gRequestFromUs = t0;
    const ss::IoStatus status = port.readRegister(0x0008, &raw);
    gRequestFromUs = 0;
    CHECK_EQ(status, ss::SSIO_NOT_SENT);
    CHECK_EQ(gLine.frames, 1);
    CHECK_EQ(port.readFunction(), 0);  // nothing has answered: the function is still to be found
    CHECK_LE(gNowUs - t0, (uint64_t)port.requestLimitMs() * 1000u);
    CHECK(!gManager.lineResting());
  }

  // A port that asks function 4 first, and one that knows its function: a refusal is the
  // register's answer then, and nothing is asked twice.
  gCase = "function 4 first";
  startLink(1000, 9600);
  gLine.controller = [](const std::vector<uint8_t> &req, uint64_t endUs) {
    putOnLine(req[1] == 4 ? exceptionTo(req, 1) : answerTo(req, req[0]), endUs + 20000);
  };
  {
    ChargerProgramPort port(1, ss::FunctionChoice(0, 4), 1000, 9600, noHook);
    uint16_t raw = 0;
    CHECK_EQ(port.readRegister(0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(port.readFunction(), 3);
    CHECK_EQ(gLine.frames, 2);
    if (gLine.frames == 2) {
      CHECK_EQ(gLine.sent[0][1], 4);
      CHECK_EQ(gLine.sent[1][1], 3);
    }
  }
  gCase = "function known";
  {
    ChargerProgramPort port(1, ss::FunctionChoice(4), 1000, 9600, noHook);
    uint16_t raw = 0;
    CHECK_EQ(port.readRegister(0x0008, &raw), ss::SSIO_REFUSED);
    CHECK_EQ(port.readFunction(), 4);
    CHECK_EQ(gLine.frames, 3);
  }
  gLine.controller = nullptr;
}

// ============================================================================
// The watchdog and the run's hook
// ============================================================================

// A hook that notes when the port called it, and how often the watchdog had been fed by then.
static std::vector<uint64_t> gHookAtUs;
static std::vector<long> gFeedsAtHook;
static void notingHook() {
  gHookAtUs.push_back(gNowUs);
  gFeedsAtHook.push_back(watchdogFeeds());
}

// Where the port of a run feeds the watchdog and calls the run's hook. How long a run can hold
// the client counts on it (sunsaver::runHoldLimitMs()): as each request begins, before anything
// goes out, so that the request ends within the port's limit of a feeding; and while the port
// rests, every 100 ms at least, and as the rest ends. A rest after a miss lasts a Modbus timeout
// at least.
static void testFeedsAndHook() {
  const uint32_t baud = 9600;
  for (uint16_t timeoutMs : {(uint16_t)1000, (uint16_t)4000}) {
    for (Kind kind : kRunKinds) {
      for (Answer how : {GOOD, NONE, LATE, REFUSED}) {
        gCase = fmtStr("feeds: timeout %u, %s, %s", (unsigned)timeoutMs, kKindNames[kind], kAnswerNames[how]);
        startLink(timeoutMs, baud);
        answerNext(how, timeoutMs);
        gHookAtUs.clear();
        gFeedsAtHook.clear();
        const long feeds = watchdogFeeds();
        const uint64_t t0 = gNowUs;
        ChargerProgramPort port(1, ss::FunctionChoice(4), timeoutMs, baud, notingHook);
        uint16_t raw = 0;
        if (kind == WRITE6) {
          port.writeRegister(0xE000, 1420);
        } else if (kind == COIL5) {
          port.writeCoil(ss::COIL_RESTART);
        } else {
          port.readRegister(0xE000, &raw);
        }
        CHECK_EQ(gHookAtUs.size(), 1);  // once for the request
        if (gHookAtUs.size() != 1) {
          continue;
        }
        CHECK_LE(gHookAtUs[0] - t0, 1000u);      // as it begins: the wait for a quiet line comes after
        CHECK_EQ(gFeedsAtHook[0], feeds + 1);    // and the watchdog is fed there, before the hook
        CHECK_EQ(watchdogFeeds(), feeds + (kind == RUN_READ ? 2 : 1));  // a read's bus feeds it once more
        CHECK(gLine.starts.size() == 1 && gLine.starts[0] > gHookAtUs[0]);  // before anything goes out
        CHECK_LE(gNowUs - gHookAtUs[0], (uint64_t)port.requestLimitMs() * 1000u);
      }
    }
    for (uint16_t ms : {(uint16_t)0, (uint16_t)20, (uint16_t)100, (uint16_t)250, (uint16_t)1500, (uint16_t)4000,
                        (uint16_t)10000}) {
      for (int afterMiss = 0; afterMiss < 2; ++afterMiss) {
        gCase = fmtStr("feeds: timeout %u, a rest of %u ms%s", (unsigned)timeoutMs, (unsigned)ms,
                       afterMiss ? " after a miss" : "");
        startLink(timeoutMs, baud);
        ChargerProgramPort port(1, ss::FunctionChoice(4), timeoutMs, baud, notingHook);
        gHookAtUs.clear();
        gFeedsAtHook.clear();
        const long feeds = watchdogFeeds();
        const uint64_t t0 = gNowUs;
        port.rest(ms, afterMiss == 1);
        const uint64_t waitUs = (uint64_t)(afterMiss == 1 && ms < timeoutMs ? timeoutMs : ms) * 1000u;
        CHECK_GE(gNowUs - t0 + 1000u, waitUs);  // millis() counts whole milliseconds
        CHECK_LE(gNowUs - t0, waitUs + 1000u);
        CHECK(!gHookAtUs.empty());
        if (gHookAtUs.empty()) {
          continue;
        }
        CHECK_LE(gHookAtUs.front() - t0, 1000u);    // as the rest begins,
        CHECK_LE(gNowUs - gHookAtUs.back(), 1000u);  // as it ends,
        for (size_t i = 1; i < gHookAtUs.size(); ++i) {
          CHECK_LE(gHookAtUs[i] - gHookAtUs[i - 1], 100100u);  // and every 100 ms in between
        }
        CHECK_GE(gHookAtUs.size(), (size_t)(waitUs / 100000u) + 1);
        CHECK_EQ(watchdogFeeds() - feeds, (long)gHookAtUs.size());  // the watchdog each time
        for (size_t i = 0; i < gFeedsAtHook.size(); ++i) {
          CHECK_EQ(gFeedsAtHook[i], feeds + (long)i + 1);
        }
        CHECK(gLine.starts.empty());  // a rest sends nothing
      }
    }
  }

  // A port without a hook feeds the watchdog all the same, and the clock a run reads is the
  // client's millis().
  gCase = "feeds: no hook";
  startLink(1000, baud);
  ChargerProgramPort port(1, ss::FunctionChoice(4), 1000, baud, nullptr);
  const long feeds = watchdogFeeds();
  answerNext(GOOD, 1000);
  CHECK_EQ(port.writeRegister(0xE000, 1420), ss::SSIO_OK);
  CHECK_EQ(watchdogFeeds(), feeds + 1);
  port.rest(250, false);
  CHECK_GE(watchdogFeeds(), feeds + 4);
  const uint32_t before = (uint32_t)(gNowUs / 1000u);
  const uint32_t now = port.millisNow();
  CHECK(now == before || now == before + 1);
}

// What the manager keeps of the last request on the link, for a run that is about to begin
// (noteSolarRequest()): whether the controller answered it, with a reply or with a refusal, and
// when it ended. Every request is noted, the poll's reads, the charger check's and a run's own,
// however it ended, and whatever was kept before it. What is left of SETTLE_MS since it ended is
// what a run's port gives the run's first step (ChargerProgramPort::settleMs()): it runs down
// with the client's clock, across the wrap of millis() too, and once it is over it stays over. A
// request that the line left no gap for was not sent: it is no request here, and changes
// nothing.
static void testWhatTheLineOwes() {
  static const Answer kHow[] = {GOOD, NONE, LATE, REFUSED, BAD_CRC, OTHER_FUNCTION, OTHER_IN_TIME};
  for (Kind kind : kKinds) {
    for (Answer how : kHow) {
      for (int owedBefore = 0; owedBefore < 2; ++owedBefore) {
        gCase = fmtStr("what the line owes: %s, %s, a reply %s before", kKindNames[kind], kAnswerNames[how],
                       owedBefore ? "owed" : "not owed");
        startLink(1000, 9600);
        sSolarReplyOwed = owedBefore == 1;
        sSolarRequestSeen = false;
        answerNext(how, 1000);
        gRequestFromUs = gNowUs;
        const ss::IoStatus status = request(kind, 1000, 9600);
        gRequestFromUs = 0;
        if (how == GOOD || how == NONE || how == REFUSED) {
          CHECK_EQ(status, how == GOOD ? ss::SSIO_OK : how == NONE ? ss::SSIO_NO_REPLY : ss::SSIO_REFUSED);
        }
        CHECK(status != ss::SSIO_NOT_SENT);
        CHECK_EQ(sSolarReplyOwed, status != ss::SSIO_OK && status != ss::SSIO_REFUSED);
        // It ended just now.
        CHECK(sSolarRequestSeen);
        const uint16_t left = solarSettleLeftMs();
        CHECK_LE(left, ss::SETTLE_MS);
        CHECK_GE(left + 1u, ss::SETTLE_MS);
      }
    }
  }

  // The time that is left runs down with the clock, and stays over once it is over: also when
  // millis() comes round to the moment of that request again.
  gCase = "what the line owes: the time that is left";
  startLink(1000, 9600);
  answerNext(GOOD, 1000);
  CHECK_EQ(request(CHECK3, 1000, 9600), ss::SSIO_OK);
  {
    const uint64_t endedUs = gNowUs;
    ChargerProgramPort port(1, ss::FunctionChoice(4), 1000, 9600, noHook);
    for (uint32_t afterMs : {0u, 1u, 120u, 499u}) {
      gNowUs = endedUs + (uint64_t)afterMs * 1000u;
      const uint16_t left = port.settleMs();
      CHECK_LE(left, ss::SETTLE_MS - afterMs);
      CHECK_GE(left + 1u, ss::SETTLE_MS - afterMs);
    }
    CHECK(sSolarRequestSeen);
    gNowUs = endedUs + (uint64_t)ss::SETTLE_MS * 1000u + 1000u;
    CHECK_EQ(port.settleMs(), 0);
    CHECK(!sSolarRequestSeen);
    gNowUs = endedUs + 0x100000000ull * 1000u + 100000u;
    CHECK_EQ(port.settleMs(), 0);
  }

  // A request that ends 0.1 s before millis() wraps, and a run that asks 0.15 s after the wrap.
  gCase = "what the line owes: across the wrap of millis()";
  startLink(1000, 9600);
  {
    const uint64_t turnUs = 0x100000000ull * 1000u;
    gNowUs += turnUs - gNowUs % turnUs - 180000u;
    answerNext(GOOD, 1000);
    CHECK_EQ(request(CHECK3, 1000, 9600), ss::SSIO_OK);
    const uint64_t endedUs = gNowUs;
    CHECK(endedUs % turnUs > turnUs - 180000u);  // before the wrap
    gNowUs = endedUs + 250000u;
    CHECK(gNowUs % turnUs < 250000u);            // after it
    ChargerProgramPort port(1, ss::FunctionChoice(4), 1000, 9600, noHook);
    const uint16_t left = port.settleMs();
    CHECK_LE(left, ss::SETTLE_MS - 250u);
    CHECK_GE(left + 1u, ss::SETTLE_MS - 250u);
    gNowUs += 10000000;  // long over, for the tests after this one
    CHECK_EQ(port.settleMs(), 0);
  }

  // Not sent: the line carries bytes without a frame gap from before the request is asked for.
  for (Kind kind : kRunKinds) {
    for (int owedBefore = 0; owedBefore < 2; ++owedBefore) {
      gCase = fmtStr("what the line owes: %s that is not sent, a reply %s before", kKindNames[kind],
                     owedBefore ? "owed" : "not owed");
      startLink(1000, 9600);
      sSolarReplyOwed = owedBefore == 1;
      sSolarRequestSeen = false;
      const uint64_t callUs = gNowUs;
      const uint64_t ch = gLine.charUs();
      for (uint64_t i = 0; i < 3000000ull / ch; ++i) {
        gLine.arrive(callUs - 5000 + i * ch, 0x55);
      }
      gRequestFromUs = callUs;
      const ss::IoStatus status = request(kind, 1000, 9600);
      gRequestFromUs = 0;
      CHECK_EQ(status, ss::SSIO_NOT_SENT);
      CHECK_EQ(sSolarReplyOwed, owedBefore == 1);
      CHECK(!sSolarRequestSeen);
      CHECK_EQ(solarSettleLeftMs(), 0);
    }
  }
  sSolarReplyOwed = false;
}
#endif  // TANKALARM_SUNSAVER_PROGRAMMING

// ============================================================================
// The manager, as the client's loop() calls it
// ============================================================================
// From here on the tests go through SolarManager's public calls, with the simulated SunSaver MPPT
// of the OptaView suite (../optaview/sim_sunsaver.h) at the far end of the line.

// The simulated controller on the fake line. Every frame the port sends goes to it, and what it
// answers comes back on the line as the controller would send it: the first byte its response
// delay after the request, the rest at the speed of the line. The simulator keeps a clock of its
// own, in milliseconds, which is moved along with the test's before each request: how long the
// controller stays silent after a restart goes by it. The line runs at 9600 baud with it.
class FarEnd {
 public:
  explicit FarEnd(uint8_t address = 1) {
    sim.slaveId = address;
    sim.configure(9600, optaview::MB_8N2);
    zeroUs_ = gNowUs - sim.elapsedMs() * 1000u;
    gLine.controller = [this](const std::vector<uint8_t> &req, uint64_t endUs) { take(req, endUs); };
  }
  ~FarEnd() { gLine.controller = nullptr; }
  FarEnd(const FarEnd &) = delete;
  FarEnd &operator=(const FarEnd &) = delete;

  // An empty line and an empty log, here and at the port: the next frame sent is frame 0.
  void forget() {
    gLine.clear();
    replyEndsUs.clear();
    requests = 0;
    behindUs_ = 0;
  }

  SimSunSaver sim;
  long requests = 0;                  // frames sent since forget()
  long loseRequest = -1;              // the frame with this number, from 0, does not reach the controller
  long deadFrom = -1;                 // nor does any frame from this number on
  // The controller carries the frame with the number lateRequest out as any other, and its
  // answer comes lateMs later than it would. The answers to the frames after it come in the
  // order of their frames: none before the one before it, and each a response delay behind it,
  // which is longer than the gap the port's wait for a quiet line watches. -1 for none.
  long lateRequest = -1;
  uint32_t lateMs = 0;
  std::vector<uint64_t> replyEndsUs;  // when the last byte of the answer to each frame was whole; 0 for none

 private:
  void take(const std::vector<uint8_t> &req, uint64_t endUs) {
    const long number = requests++;
    // The simulator counts a request from its first byte.
    const uint64_t startUs = endUs - req.size() * gLine.charUs();
    const uint64_t atMs = (startUs - zeroUs_) / 1000u;
    if (atMs > sim.elapsedMs()) {
      sim.advance((uint32_t)(atMs - sim.elapsedMs()));
    }
    std::vector<uint8_t> reply;
    if (number != loseRequest && (deadFrom < 0 || number < deadFrom)) {
      sim.send(req.data(), req.size());
      // What it answers, read off its own bus as its clock runs on.
      while (sim.incomingCount() > 0) {
        const int b = sim.read();
        if (b >= 0) {
          reply.push_back((uint8_t)b);
        } else {
          sim.advance(1);
        }
      }
    }
    uint64_t lastUs = 0;
    if (!reply.empty()) {
      const uint64_t delayUs = (uint64_t)sim.responseDelayMs * 1000u + gLine.charUs();
      uint64_t firstUs = endUs + delayUs;
      if (lateRequest >= 0) {
        if (number == lateRequest) {
          firstUs += (uint64_t)lateMs * 1000u;
        }
        firstUs = std::max(firstUs, behindUs_);
        behindUs_ = firstUs + (reply.size() - 1) * gLine.charUs() + delayUs;
      }
      putOnLine(reply, firstUs);
      lastUs = firstUs + (reply.size() - 1) * gLine.charUs();
    }
    replyEndsUs.push_back(lastUs);
  }

  uint64_t zeroUs_ = 0;
  uint64_t behindUs_ = 0;  // with lateRequest: the earliest the first byte of the next answer comes
};

// The client's flash, as far as the manager uses it: the writer it is given for the journal of
// charger programming.
static sunsaver::Journal gFlashJournal;
static long gFlashWrites = 0;
static bool gFlashTakes = true;
static bool keepJournal(const sunsaver::Journal &journal) {
  ++gFlashWrites;
  if (!gFlashTakes) {
    return false;
  }
  gFlashJournal = journal;
  return true;
}

// The client's clock: set, and running with the test's.
static double epochNow() { return 1764000000.0 + (double)(gNowUs / 1000000u); }

// Before a test of the manager: what the tests before it left is over. The link is down, the
// line is empty and has rested, the flash is empty and takes what it is given, and a link
// starts. The manager counts time in unsigned long, which has 64 bits here, so the test begins
// where millis() is two weeks or more from its wrap.
static void quietStart() {
  gManager.end();
  gModbus.end();
  gModbus.startFails = false;
  gRequestFromUs = 0;
  gNowUs += 10000000;
  const uint64_t inTurnMs = (gNowUs / 1000u) & 0xFFFFFFFFull;
  if (inTurnMs > 0xB0000000ull) {
    gNowUs += (0x100000000ull - inTurnMs + 1000u) * 1000u;
  }
  gLine.controller = nullptr;
  gLine.clear();
  gLog.text.clear();
  gFlashJournal = ss::emptyJournal();
  gFlashWrites = 0;
  gFlashTakes = true;
}

// The charger of a client's config: the controller `address` at 9600 baud, a Modbus timeout of a
// second, a poll a minute.
static SolarConfig managerConfig(bool enabled, uint8_t address = 1) {
  SolarConfig config;
  memset(&config, 0, sizeof(config));
  config.enabled = enabled;
  config.modbusSlaveId = address;
  config.modbusBaudRate = 9600;
  config.modbusTimeoutMs = 1000;
  config.pollIntervalSec = 60;
  config.batteryLowVoltage = 11.8f;
  config.batteryCriticalVoltage = 11.5f;
  config.batteryHighVoltage = 14.8f;
  return config;
}

// Moves the clock on to the moment millis() reads `whenMs`; not back, when that is past.
static void waitUntil(unsigned long whenMs) {
  const uint32_t ahead = (uint32_t)whenMs - (uint32_t)(gNowUs / 1000u);
  if (ahead < 0x80000000u) {
    gNowUs += (uint64_t)ahead * 1000u;
  }
}

// The four requests of a poll, from the frame `from` on: the live registers, one a request, to
// the controller `address` with `function`.
static void checkPollFrames(size_t from, uint8_t address, uint8_t function) {
  static const uint8_t kLive[4] = {0x08, 0x09, 0x0B, 0x0C};
  CHECK_GE(gLine.sent.size(), from + 4);
  if (gLine.sent.size() < from + 4) {
    return;
  }
  for (size_t i = 0; i < 4; ++i) {
    CHECK(gLine.sent[from + i] == withCrc({address, function, 0x00, kLive[i], 0x00, 0x01}));
  }
}

// When a poll is due: once its interval has passed since the last one, at once when one is asked
// for (forcePollSoon()), and not while the line rests after a request without a reply, though it
// stays due then. A poll asks for the four live registers one by one, with the function the
// start found. A controller that does not answer costs a poll SOLAR_POLL_MAX_MISSES requests and
// no more, each after the line has rested, and the poll after that one request.
static void testWhenAPollIsDue() {
  gCase = "when a poll is due";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;

    // The charger is off in the config: nothing is started, and nothing is asked.
    const long startsTried = gModbus.startsTried;
    CHECK(manager.begin(managerConfig(false)));
    CHECK(!manager.isInitialized());
    CHECK(!manager.isEnabled());
    CHECK(!gLine.open);
    manager.forcePollSoon();
    CHECK(!manager.poll(millis()));
    CHECK_EQ(gLine.frames, 0);
    CHECK_EQ(gModbus.startsTried, startsTried);

    // On: the start asks for the battery voltage to find the function the controller answers,
    // and reads the live registers once.
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.isEnabled());
    CHECK(gLine.open);
    CHECK_EQ(gLine.baud, 9600);
    CHECK_EQ(gLine.config, SERIAL_8N2);
    CHECK(manager.getData().lastPollOk);
    CHECK(manager.isCommunicationOk());
    // 13.68 V at the controller, which this firmware reads 3.3 % low from one that reports x100.
    CHECK(fabs(manager.getData().batteryVoltage - 13.68 * 96.667 / 100.0) < 0.01);
    CHECK_EQ(gLine.frames, 5);
    if (gLine.frames == 5) {
      CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
      checkPollFrames(1, 1, 3);
    }

    // The first poll after a start is due at once, and the next one an interval after it. The
    // watchdog is fed before each register a poll asks for.
    far.forget();
    const unsigned long first = millis();
    const long fedBefore = watchdogFeeds();
    CHECK(manager.poll(first));
    CHECK_EQ(gLine.frames, 4);
    checkPollFrames(0, 1, 3);
    CHECK_GE(watchdogFeeds() - fedBefore, 4);
    // The interval runs from the time the caller gave to the time it gives, whatever the clock
    // reads by then: the client hands in the time at which its pass began.
    far.forget();
    waitUntil(first + 60500);
    CHECK(!manager.poll(first + 59999));
    CHECK_EQ(gLine.frames, 0);
    CHECK(manager.poll(first + 60000));
    CHECK_EQ(gLine.frames, 4);

    // One that is asked for is due whatever the time, once.
    far.forget();
    const unsigned long second = first + 60000;
    waitUntil(second + 1000);
    CHECK(!manager.poll(second + 1000));
    manager.forcePollSoon();
    CHECK(manager.poll(second + 1000));
    CHECK_EQ(gLine.frames, 4);
    waitUntil(second + 2000);
    CHECK(!manager.poll(second + 2000));
    CHECK_EQ(gLine.frames, 4);

    // While the line rests after a request without a reply, a poll that is due waits, and it
    // runs once the rest is over.
    far.forget();
    far.loseRequest = 0;
    uint16_t raw = 0;
    CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE000, &raw), ss::SSIO_NO_REPLY);
    far.loseRequest = -1;
    const uint64_t missedUs = gNowUs;
    CHECK(manager.lineResting());
    manager.forcePollSoon();
    CHECK(!manager.poll(millis()));
    gNowUs = missedUs + 990000;
    CHECK(manager.lineResting());
    CHECK(!manager.poll(millis()));
    CHECK_EQ(gLine.frames, 1);
    gNowUs = missedUs + 1001000;
    CHECK(!manager.lineResting());
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 5);
    CHECK(manager.getData().lastPollOk);

    // A controller that does not answer. The poll asks for the battery voltage, once more with
    // the other function, and a third time, each after the line has rested for a Modbus timeout
    // since the miss before, and then gives up: about five seconds, with the watchdog fed.
    far.forget();
    far.sim.powered = false;
    gNowUs += 5000000;
    manager.forcePollSoon();
    const long feeds = watchdogFeeds();
    const uint32_t failures = manager.getModbusErrorCount();
    const uint32_t timeouts = manager.getModbusErrTimeout();
    const uint64_t t0 = gNowUs;
    watchUnfed();
    CHECK(manager.poll(millis()));
    // Fed all through it, while the poll waits for the line's rest too: the watchdog goes
    // unfed for one request's timeout at a time, and no longer.
    CHECK_LE(longestUnfedUs(), 1100000u);
    CHECK(!manager.getData().lastPollOk);
    CHECK_EQ(manager.getData().consecutiveErrors, 1);
    // Two reads of the battery voltage failed, the first try and the second: each counts once,
    // as a timeout.
    CHECK_EQ(manager.getModbusErrorCount(), failures + 2);
    CHECK_EQ(manager.getModbusErrTimeout(), timeouts + 2);
    CHECK_EQ(gLine.frames, SOLAR_POLL_MAX_MISSES);
    if (gLine.frames == 3) {
      CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[1] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[2] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
      for (size_t i = 1; i < 3; ++i) {
        // The timeout of the request before, and then the rest.
        CHECK_GE(gLine.starts[i] - gLine.ends[i - 1], 2000000u);
        CHECK_LE(gLine.starts[i] - gLine.ends[i - 1], 2130000u);
      }
    }
    CHECK_LE(gNowUs - t0, 5200000u);
    CHECK(watchdogFeeds() >= feeds + 3);
    CHECK(manager.lineResting());
    // A poll that got no answer leaves the next one to its interval, as one that got its answer
    // does: the line has rested, and nothing is asked.
    far.forget();
    gNowUs += 2000000;
    CHECK(!manager.lineResting());
    CHECK(!manager.poll(millis()));
    CHECK_EQ(gLine.frames, 0);
    // The poll after it finds that failure on record, and asks once.
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 1);
    CHECK(gLine.frames == 1 && gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
    CHECK_EQ(manager.getData().consecutiveErrors, 2);
    CHECK_EQ(manager.getModbusErrorCount(), failures + 3);
    // The controller is back: the poll reads all four again.
    far.forget();
    far.sim.powered = true;
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 4);
    checkPollFrames(0, 1, 3);
    CHECK(manager.getData().lastPollOk);
    CHECK_EQ(manager.getData().consecutiveErrors, 0);

    manager.end();
    CHECK(!gLine.open);
    CHECK(!manager.isInitialized());
    CHECK(!manager.poll(millis() + 120000));
    CHECK(!manager.startChargerCheck());  // nor a charger check, though the last poll answered
  }

  // A controller that answers function 4 alone: the start finds that out, and the polls ask
  // with it.
  gCase = "when a poll is due: a controller that answers function 4";
  quietStart();
  {
    FarEnd far;
    far.sim.readHolding = false;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.getData().lastPollOk);
    CHECK_EQ(gLine.frames, 6);
    if (gLine.frames == 6) {
      CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));  // refused
      CHECK(gLine.sent[1] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
      checkPollFrames(2, 1, 4);
    }
    far.forget();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 4);
    checkPollFrames(0, 1, 4);

    // It stops answering. The poll that finds it gone asks with function 4, with 3 and with 4
    // again, and the poll after that failure once, with 4.
    far.forget();
    far.sim.powered = false;
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 3);
    if (gLine.frames == 3) {
      CHECK(gLine.sent[0] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[1] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[2] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
    }
    far.forget();
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 1);
    CHECK(gLine.frames == 1 && gLine.sent[0] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
    CHECK_EQ(manager.getData().consecutiveErrors, 2);

    // The link is started again, as a config update starts it, and still nothing answers. The
    // start counts its misses as one poll does: it asks with function 3, with 4 and with 3
    // again, and no more. Its failure is the new link's first, and the function the link before
    // found is forgotten.
    far.forget();
    gNowUs += 2000000;
    manager.end();
    CHECK(manager.begin(managerConfig(true)));  // the link started; the controller said nothing
    CHECK(manager.isInitialized());
    CHECK(!manager.getData().lastPollOk);
    CHECK(!manager.isCommunicationOk());
    CHECK_EQ(manager.getData().consecutiveErrors, 1);
    CHECK_EQ(gLine.frames, 3);
    if (gLine.frames == 3) {
      CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[1] == withCrc({1, 4, 0x00, 0x08, 0x00, 0x01}));
      CHECK(gLine.sent[2] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
    }
    CHECK(!manager.startChargerCheck());
    // So another controller, one that answers function 3 alone, is found by the next poll, which
    // would ask a function it knew once and no other.
    far.forget();
    far.sim.powered = true;
    far.sim.readHolding = true;
    far.sim.readInput = false;
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK_EQ(gLine.frames, 4);
    checkPollFrames(0, 1, 3);
    // The poll kept the function it found: a charger check, which reads with it, may start.
    CHECK(manager.startChargerCheck());
    manager.cancelChargerCheck();

    // The same with a controller that answers function 4 alone, after one more start on the dead
    // line. The poll asks for the first register with function 3, which the controller refuses,
    // and with 4, and keeps 4: for the registers after it, for the check and for the next poll.
    far.forget();
    far.sim.powered = false;
    gNowUs += 2000000;
    manager.end();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(!manager.getData().lastPollOk);
    CHECK_EQ(gLine.frames, 3);
    CHECK(!manager.startChargerCheck());
    far.forget();
    far.sim.powered = true;
    far.sim.readHolding = false;
    far.sim.readInput = true;
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK_EQ(gLine.frames, 5);
    if (gLine.frames == 5) {
      CHECK(gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));  // refused
      checkPollFrames(1, 1, 4);
    }
    CHECK(manager.startChargerCheck());
    manager.cancelChargerCheck();
    far.forget();
    gNowUs += 1000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 4);
    checkPollFrames(0, 1, 4);

    // A start with the charger off in its config: no poll after it.
    CHECK(manager.begin(managerConfig(false)));
    CHECK(!manager.isInitialized());
    far.forget();
    manager.forcePollSoon();
    CHECK(!manager.poll(millis() + 120000));
    CHECK_EQ(gLine.frames, 0);
    manager.end();
  }

  // A controller that stops answering the function the start found and answers the other one:
  // the poll asks the first register once more with that one, keeps it, and the next poll asks
  // with it from the first. And back again.
  gCase = "when a poll is due: the controller turns to the other function";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true)));
    for (int turn = 0; turn < 2; ++turn) {
      const uint8_t now = turn == 0 ? 4 : 3;
      const uint8_t was = turn == 0 ? 3 : 4;
      far.sim.readHolding = now == 3;
      far.sim.readInput = now == 4;
      far.forget();
      gNowUs += 1000000;
      manager.forcePollSoon();
      CHECK(manager.poll(millis()));
      CHECK(manager.getData().lastPollOk);
      CHECK(!manager.lineResting());  // a refusal is an answer
      CHECK_EQ(gLine.frames, 5);
      if (gLine.frames == 5) {
        CHECK(gLine.sent[0] == withCrc({1, was, 0x00, 0x08, 0x00, 0x01}));  // refused
        CHECK(gLine.sent[1] == withCrc({1, now, 0x00, 0x08, 0x00, 0x01}));
        CHECK(gLine.sent[2] == withCrc({1, now, 0x00, 0x09, 0x00, 0x01}));
        CHECK(gLine.sent[3] == withCrc({1, now, 0x00, 0x0B, 0x00, 0x01}));
        CHECK(gLine.sent[4] == withCrc({1, now, 0x00, 0x0C, 0x00, 0x01}));
      }
      far.forget();
      gNowUs += 1000000;
      manager.forcePollSoon();
      CHECK(manager.poll(millis()));
      CHECK_EQ(gLine.frames, 4);
      checkPollFrames(0, 1, now);
    }
    manager.end();
  }

  // A controller that refuses both functions. Each refusal is an answer, so the line does not
  // rest and no miss is counted: the poll asks for the battery voltage with both, and again
  // after a pause of SOLAR_RETRY_DELAY_MS, SOLAR_REALTIME_MAX_ATTEMPTS times in all. The poll
  // after that failure asks once, with the function it knows.
  gCase = "when a poll is due: a controller that refuses";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true)));
    far.sim.readHolding = false;
    far.sim.readInput = false;
    far.forget();
    gNowUs += 1000000;
    manager.forcePollSoon();
    const uint32_t refused = manager.getModbusErrIllegalFunc();
    CHECK(manager.poll(millis()));
    CHECK(!manager.getData().lastPollOk);
    CHECK(!manager.lineResting());
    CHECK_EQ(manager.getModbusErrIllegalFunc(), refused + SOLAR_REALTIME_MAX_ATTEMPTS);
    CHECK_EQ(gLine.frames, 2 * SOLAR_REALTIME_MAX_ATTEMPTS);
    if (gLine.frames == 2 * SOLAR_REALTIME_MAX_ATTEMPTS && far.replyEndsUs.size() == gLine.sent.size()) {
      for (size_t i = 0; i < gLine.sent.size(); ++i) {
        CHECK(gLine.sent[i] == withCrc({1, (uint8_t)(i % 2 == 0 ? 3 : 4), 0x00, 0x08, 0x00, 0x01}));
        if (i >= 2 && i % 2 == 0) {
          // A new try: the pause since the refusal before it.
          CHECK_GE(gLine.starts[i], far.replyEndsUs[i - 1] + SOLAR_RETRY_DELAY_MS * 1000ull);
        }
      }
    }
    far.forget();
    gNowUs += 1000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 1);
    CHECK(gLine.frames == 1 && gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
    manager.end();
  }

  // A controller that answers the start's first request and nothing after it. The function that
  // request found is kept though the first read failed: the next poll asks once, with it.
  gCase = "when a poll is due: a controller that answers the start's first request only";
  quietStart();
  {
    FarEnd far;
    far.deadFrom = 1;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true)));
    CHECK(!manager.getData().lastPollOk);
    CHECK_EQ(gLine.frames, 4);
    far.forget();
    far.deadFrom = 0;
    gNowUs += 2000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 1);
    CHECK(gLine.frames == 1 && gLine.sent[0] == withCrc({1, 3, 0x00, 0x08, 0x00, 0x01}));
    manager.end();
  }
}

// A charger check through the manager: it starts only after a poll that answered, and not while
// one that was asked for has yet to run, reads one
// register a request with the poll's function, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP a step and
// the steps SOLAR_CHARGER_CHECK_STEP_GAP_MS apart, and holds what the controller holds when it
// is done. A request without a reply ends its step, and the next step waits for the end of the
// line's rest and asks for that register once more.
static void testACheckThroughTheManager() {
  // The controller the config names, with the function the poll found: one at address 1 that
  // answers function 3, and one at address 9 that answers function 4 alone.
  for (int other = 0; other < 2; ++other) {
    const uint8_t address = other ? 9 : 1;
    const uint8_t function = other ? 4 : 3;
    for (int lost = -1; lost <= 9; lost += 5) {  // none lost, the first request, and the sixth
      gCase = fmtStr("a charger check through the manager: controller %d, function %d, request %d lost", (int)address,
                     (int)function, lost);
      quietStart();
      FarEnd far(address);
      far.sim.readHolding = function == 3;
      SolarManager manager;
      CHECK(!manager.startChargerCheck());  // no link yet
      CHECK(manager.begin(managerConfig(true, address)));
      CHECK(manager.startChargerCheck());
      CHECK(manager.chargerCheckActive());
      CHECK(!manager.chargerCheckCompleted());
      far.forget();
      far.loseRequest = lost;
      bool ended = false;
      bool rested = false;
      for (int step = 0; step < 100 && !ended; ++step) {
        const long before = gLine.frames;
        const uint64_t startedUs = gNowUs;
        ended = manager.serviceChargerCheck(millis());
        const uint64_t endedUs = gNowUs;
        CHECK_LE(gLine.frames - before, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
        if (ended) {
          break;
        }
        const long sent = gLine.frames;
        CHECK(!manager.serviceChargerCheck(millis()));  // within the gap: nothing
        if (manager.lineResting()) {
          // The step ended on the lost request. The gap passes, and the line still rests.
          rested = true;
          CHECK_EQ(gLine.frames, lost + 1);
          gNowUs += SOLAR_CHARGER_CHECK_STEP_GAP_MS * 1000ull;
          CHECK(manager.lineResting());
          CHECK(!manager.serviceChargerCheck(millis()));
          gNowUs += 1000000;
        } else {
          // A whole step: as many requests as a step may make. The gap after it runs from its
          // end, not from the time of the pass that made it.
          CHECK_EQ(gLine.frames - before, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
          gNowUs = startedUs + SOLAR_CHARGER_CHECK_STEP_GAP_MS * 1000ull + 1000u;
          CHECK(!manager.serviceChargerCheck(millis()));
          gNowUs = endedUs + SOLAR_CHARGER_CHECK_STEP_GAP_MS * 1000ull;
        }
        CHECK_EQ(gLine.frames, sent);
      }
      CHECK(ended);
      CHECK_EQ(rested, lost >= 0);
      CHECK(manager.chargerCheckDone());
      CHECK(!manager.chargerCheckFailed());
      CHECK(manager.chargerCheckCompleted());
      CHECK(manager.chargerSettingsRead());
      // Every register once, in the list's order, and the lost one a second time.
      CHECK_EQ(gLine.frames, ss::ITEM_COUNT + (lost >= 0 ? 1 : 0));
      size_t frame = 0;
      for (uint8_t i = 0; i < ss::ITEM_COUNT && frame < gLine.sent.size(); ++i) {
        const uint16_t addr = ss::item(i).addr;
        const std::vector<uint8_t> want =
            withCrc({address, function, (uint8_t)(addr >> 8), (uint8_t)(addr & 0xFF), 0x00, 0x01});
        CHECK(gLine.sent[frame] == want);
        ++frame;
        if ((long)frame == lost + 1) {
          CHECK(frame < gLine.sent.size() && gLine.sent[frame] == want);
          ++frame;
        }
        // What the check holds is what the controller holds, and a register this controller does
        // not have is one it refused.
        const std::map<uint16_t, uint16_t>::const_iterator held = far.sim.regs.find(addr);
        if (held != far.sim.regs.end()) {
          CHECK_EQ(manager.chargerSnapshot().status[i], ss::SSIO_OK);
          CHECK_EQ(manager.chargerSnapshot().raw[i], held->second);
        } else {
          CHECK_EQ(manager.chargerSnapshot().status[i], ss::SSIO_REFUSED);
        }
      }
      // The next check's first step goes at once, whatever gap the last step of the check before
      // it left.
      far.forget();
      far.loseRequest = -1;
      CHECK(manager.startChargerCheck());
      CHECK(!manager.serviceChargerCheck(millis()));
      CHECK_EQ(gLine.frames, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
      // A check that is called off asks nothing more.
      manager.cancelChargerCheck();
      CHECK(!manager.chargerCheckActive());
      far.forget();
      gNowUs += SOLAR_CHARGER_CHECK_STEP_GAP_MS * 1000ull;
      CHECK(!manager.serviceChargerCheck(millis()));
      CHECK_EQ(gLine.frames, 0);
      // A restart of the link drops the check and what the last one found, the voltage the
      // charger holds a full battery at among it: another charger may be there now.
      CHECK(manager.startChargerCheck());
      manager.setFloatReference(13.5f);
      CHECK(manager.begin(managerConfig(true, address)));
      CHECK(!manager.chargerCheckActive());
      CHECK(!manager.chargerCheckCompleted());
      CHECK(!manager.chargerSettingsRead());
      CHECK(manager.getFloatReference() == 0.0f);
      // None starts while a poll that was asked for has yet to run: what the poll before it
      // found may hold no more. A check that is under way goes on, and reads at its next step.
      CHECK(manager.startChargerCheck());
      manager.forcePollSoon();
      CHECK(manager.chargerCheckActive());
      far.forget();
      CHECK(!manager.serviceChargerCheck(millis()));
      CHECK_EQ(gLine.frames, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
      manager.cancelChargerCheck();
      CHECK(manager.getData().lastPollOk);
      CHECK(!manager.startChargerCheck());
      CHECK(!manager.chargerCheckActive());
      // The poll has run, and answered: one starts.
      CHECK(manager.poll(millis()));
      CHECK(manager.getData().lastPollOk);
      CHECK(manager.startChargerCheck());
      manager.cancelChargerCheck();
      // And none starts after a poll that got no answer, nor before that poll.
      far.sim.powered = false;
      manager.forcePollSoon();
      CHECK(!manager.startChargerCheck());
      CHECK(manager.poll(millis()));
      CHECK(!manager.getData().lastPollOk);
      CHECK(!manager.startChargerCheck());
      CHECK(!manager.chargerCheckActive());
      manager.end();
    }
  }

  // A controller that stops answering part way through. Each step then ends on its first
  // request, and the request after sunsaver::SnapshotReader::MISSES_PER_PASS without a reply
  // fails the check: it is over, and counts as no check that completed.
  gCase = "a charger check through the manager: the controller stops answering";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.startChargerCheck());
    far.forget();
    CHECK(!manager.serviceChargerCheck(millis()));
    CHECK_EQ(gLine.frames, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
    far.sim.powered = false;
    bool ended = false;
    long misses = 0;
    for (int step = 0; step < 20 && !ended; ++step) {
      gNowUs += 1300000;  // the gap, and the line's rest after the miss before
      const long before = gLine.frames;
      ended = manager.serviceChargerCheck(millis());
      CHECK_EQ(gLine.frames - before, 1);  // a request without a reply ends its step
      ++misses;
    }
    CHECK(ended);
    CHECK_EQ(misses, ss::SnapshotReader::MISSES_PER_PASS + 1);
    CHECK(manager.chargerCheckFailed());
    CHECK(!manager.chargerCheckDone());
    CHECK(!manager.chargerCheckActive());
    CHECK(!manager.chargerCheckCompleted());
    CHECK(!manager.chargerSettingsRead());
    manager.end();
  }
}

// ============================================================================
// Charger programming through the manager
// ============================================================================

// One pass of the client's loop() as far as charger programming goes: the manager's call, with
// the client's clock. `allowed` says that the pass is programming's: no poll talked in it, and
// nothing else keeps the client off the line.
static bool programmingPass(SolarManager &manager, bool allowed = true) {
  gRequestFromUs = gNowUs;
  const bool turn = manager.serviceChargerProgramming(epochNow(), allowed);
  gRequestFromUs = 0;
  return turn;
}

// The journal of a client that restarted during a run of request 41, after that run's first
// write: it owes the controller `controller`, which the run read with `readFunction`, a look.
static ss::Journal dutyJournal(uint8_t controller, uint8_t readFunction = 4) {
  ss::Journal journal = ss::emptyJournal();
  journal.requestId = 41;
  journal.answeredId = 41;
  journal.phase = ss::JOURNAL_WRITING;
  journal.controller = controller;
  journal.readFunction = readFunction;
  return journal;
}

// The charger turned off in the config while its link is up, by setConfig() alone. The client
// ends the link first, and the manager does not count on that: it polls no more, starts no
// charger check, drops the one under way at its next step, and asks for no pass for charger
// programming, which has a look to make here.
static void testTheChargerOffWhileItsLinkIsUp() {
  gCase = "the charger off in the config while its link is up";
  quietStart();
  FarEnd far;
  SolarManager manager;
  manager.beginChargerProgramming(dutyJournal(5, 4), keepJournal);
  CHECK(manager.begin(managerConfig(true)));
  CHECK(manager.startChargerCheck());
  far.forget();
  CHECK(!manager.serviceChargerCheck(millis()));
  CHECK_EQ(gLine.frames, SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
  // While the poll runs, a build with programming asks for a pass for that look: it is owed to
  // another controller than the poll reads.
  CHECK_EQ(manager.chargerProgrammingWantsLine(epochNow()), TANKALARM_SUNSAVER_PROGRAMMING != 0);

  manager.setConfig(managerConfig(false));
  CHECK(manager.isInitialized());
  far.forget();
  gNowUs += 120000000;
  // The config alone holds a check back here: the last read found the controller, and no poll
  // was asked for since.
  CHECK(!manager.startChargerCheck());
  manager.forcePollSoon();
  CHECK(!manager.poll(millis()));
  CHECK(!manager.startChargerCheck());
  CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
  CHECK(!manager.serviceChargerCheck(millis()));
  CHECK(!manager.chargerCheckActive());
  CHECK_EQ(gLine.frames, 0);

  // On again: the poll that was asked for has yet to run (the call with the charger off was no
  // poll), so no check starts before it. It runs, and the check does not come back by itself.
  manager.setConfig(managerConfig(true));
  CHECK(!manager.startChargerCheck());
  CHECK(manager.poll(millis()));
  CHECK_EQ(gLine.frames, 4);
  CHECK(!manager.serviceChargerCheck(millis()));
  CHECK_EQ(gLine.frames, 4);
  CHECK(manager.startChargerCheck());  // asked for, it starts: the poll found the controller
  manager.end();
}

#if TANKALARM_SUNSAVER_PROGRAMMING
// What holds for the frames of a run or a look, whatever the line did to it. Nothing went out
// while the port was closed, or to another controller than `address`. A read asks for one
// register, with `function` (with 3 or 4 when that is 0: a look that finds its function); a
// write is function 6 to an EEPROM register; the restart command switches coil 0x00FF on. A
// request starts no sooner than the frame gap after the last byte of the reply before it. A
// request without a reply is followed by its Modbus timeout and then by a rest as long. The
// first answer after such a request may be the late reply to it, with the reply to its own
// request still to come: the line is left alone for SETTLE_MS after it, as millis() counts
// (not within a read that looks for its function, whose second request follows the refusal of
// its first at once). And after a restart command the line is left alone for RESTART_WAIT_MS.
static void checkFramesOfATurn(const FarEnd &far, uint8_t address, uint8_t function, uint16_t timeoutMs) {
  CHECK_EQ(gLine.sentWhileClosed, 0);
  CHECK_EQ(far.replyEndsUs.size(), gLine.sent.size());
  if (far.replyEndsUs.size() != gLine.sent.size()) {
    return;
  }
  const uint64_t gapUs = modbusFrameGapUs(9600);
  for (size_t i = 0; i < gLine.sent.size(); ++i) {
    const std::vector<uint8_t> &f = gLine.sent[i];
    CHECK_EQ(f.size(), 8);
    if (f.size() != 8) {
      continue;
    }
    CHECK_EQ(f[0], address);
    const uint16_t addr = (uint16_t)((f[2] << 8) | f[3]);
    const uint16_t value = (uint16_t)((f[4] << 8) | f[5]);
    if (f[1] == 5) {
      CHECK_EQ(addr, ss::COIL_RESTART);
      CHECK_EQ(value, 0xFF00);
    } else if (f[1] == 6) {
      CHECK_GE(addr, 0xE000);
    } else {
      CHECK(function != 0 ? f[1] == function : (f[1] == 3 || f[1] == 4));
      CHECK_EQ(value, 1);
    }
    if (i + 1 == gLine.sent.size()) {
      break;
    }
    const uint64_t nextUs = gLine.starts[i + 1];
    if (far.replyEndsUs[i] != 0) {
      CHECK_GE(nextUs, far.replyEndsUs[i] + gapUs);
    } else {
      CHECK_GE(nextUs, gLine.ends[i] + 2000ull * timeoutMs);
    }
    const std::vector<uint8_t> &next = gLine.sent[i + 1];
    const bool otherFunctionNext = function == 0 && (f[1] == 3 || f[1] == 4) && next.size() == 8 &&
                                   (next[1] == 3 || next[1] == 4) && next[1] != f[1] && next[2] == f[2] &&
                                   next[3] == f[3];
    if (i > 0 && far.replyEndsUs[i] != 0 && far.replyEndsUs[i - 1] == 0 && !otherFunctionNext) {
      CHECK_GE(nextUs + 2000u, far.replyEndsUs[i] + (uint64_t)ss::SETTLE_MS * 1000u);
    }
    if (f[1] == 5) {
      CHECK_GE(nextUs, gLine.ends[i] + (uint64_t)ss::RESTART_WAIT_MS * 1000u);
    }
  }
}

// Through a run the hook is called as each request begins, and the request goes out within the
// wait for a quiet line of that call. Nothing else comes between the two, the line's rest after
// a request without a reply neither: the run's port has waited that out by then, with the hook
// called all through it.
static void checkHookBeforeEachFrame() {
  CHECK(!gHookAtUs.empty());
  if (gHookAtUs.empty()) {
    return;
  }
  size_t hook = 0;
  for (size_t i = 0; i < gLine.starts.size(); ++i) {
    while (hook + 1 < gHookAtUs.size() && gHookAtUs[hook + 1] <= gLine.starts[i]) {
      ++hook;
    }
    CHECK(gHookAtUs[hook] <= gLine.starts[i]);
    if (gHookAtUs[hook] <= gLine.starts[i]) {
      CHECK_LE(gLine.starts[i] - gHookAtUs[hook], ((uint64_t)ss::MODBUS_QUIET_WAIT_MS + 1u) * 1000u);
    }
  }
}

// The controller holds, register by register, what the run's result says it was given.
static void checkControllerHolds(FarEnd &far, const ss::ProgramResult &result) {
  CHECK_EQ(result.planned, ss::PLAN_ENTRIES);
  for (uint8_t i = 0; i < result.planned && i < ss::PLAN_ENTRIES; ++i) {
    const ss::PlanEntry &entry = result.entries[i];
    CHECK(entry.status == ss::ENTRY_WRITTEN || entry.status == ss::ENTRY_UNCHANGED);
    CHECK_EQ(far.sim.regs[ss::item(entry.item).addr], entry.target);
  }
}

// A whole programming run through the manager, onto a simulated SunSaver, with the function the
// poll found. The request is in flash before it is taken on and waits for a pass of its own. The
// run goes on the poll's link: it restarts the controller once before it writes anything, to
// show that the command works there, writes, restarts it again and reads everything back. The
// controller then holds the profile, the journal in flash says that nothing is owed and that a
// result waits, the charger check that was under way is dropped and the poll asked to run. All
// of it in about eleven seconds, with the watchdog fed and the run's hook called through every
// request and rest. The same settings asked for again are read and found, and nothing is written.
// And a request that does not say that current may flow from the LOAD terminals is refused on a
// controller whose load draws some. Once on a controller at address 1 that answers function 3,
// and once on one at address 9 that answers function 4 alone.
static void testARunThroughTheManager() {
  for (uint8_t function = 3; function <= 4; ++function) {
    const uint8_t address = function == 3 ? 1 : 9;
    gCase = fmtStr("a run through the manager, controller %d, read with function %d", (int)address, (int)function);
    quietStart();
    FarEnd far(address);
    far.sim.readHolding = function == 3;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    manager.setChargerRunHook(notingHook);
    CHECK(manager.begin(managerConfig(true, address)));
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    const ss::Supervisor &programming = manager.chargerProgramming();

    // Nothing is asked for: no turn, and the poll is not asked to run again.
    far.forget();
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);
    CHECK(!manager.poll(millis()));

    // A request. It is in flash when the call returns, and the same one sent again is ignored.
    const ss::Profile profile = ss::lifepo4Profile();
    CHECK_EQ(ss::validateProfile(profile), 0);
    CHECK(manager.requestChargerProgram(101, profile, 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(programming.requestWaiting());
    CHECK_EQ(gFlashWrites, 1);
    CHECK_EQ(gFlashJournal.waitingId, 101u);
    CHECK(!manager.requestChargerProgram(101, profile, 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK_EQ(gFlashWrites, 1);
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    // It does not run in a pass that is not programming's, nor while the line rests after a
    // request without a reply.
    CHECK(manager.startChargerCheck());
    CHECK(!programmingPass(manager, false));
    far.loseRequest = 0;
    uint16_t raw = 0;
    CHECK_EQ(ChargerCheckBus(address, function).readRegister(0xE000, &raw), ss::SSIO_NO_REPLY);
    far.loseRequest = -1;
    CHECK(manager.lineResting());
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 1);
    CHECK(programming.requestWaiting());
    CHECK(manager.chargerCheckActive());
    gNowUs += 2000000;
    CHECK(!manager.lineResting());
    // Nor once the rest is over: the last request on the link went without an answer, and its
    // reply may still come, into a request of the run. Programming asks for no pass and uses
    // none. The charger check asks on and is answered: the line owes nothing as far as the
    // client can tell, and the run may start.
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 1);
    CHECK(programming.requestWaiting());
    CHECK(!manager.serviceChargerCheck(millis()));
    CHECK_EQ(gLine.frames, 1 + SOLAR_CHARGER_CHECK_REGISTERS_PER_STEP);
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    const uint64_t checkedUs = gNowUs;  // the check's last request has just ended

    // The run.
    far.forget();
    const long opens = gLine.opens;
    const long closes = gLine.closes;
    const long feeds = watchdogFeeds();
    gHookAtUs.clear();
    gFeedsAtHook.clear();
    const uint64_t t0 = gNowUs;
    CHECK(programmingPass(manager));
    const uint64_t tookUs = gNowUs - t0;
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 101u);
    const ss::ProgramResult result = programming.report();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(result.refusals, 0u);
    CHECK(!programming.dutyOwed());
    CHECK(!programming.requestWaiting());
    // On the poll's link, which is up as before.
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gLine.closes, closes);
    CHECK(gLine.open);
    // What went out.
    checkFramesOfATurn(far, address, function, 1000);
    checkHookBeforeEachFrame();
    // Its first request went out SETTLE_MS after the check's last one ended, as millis() counts,
    // and no later than that takes: what that request may have left owed had come in by then.
    CHECK(!gLine.starts.empty());
    if (!gLine.starts.empty()) {
      CHECK_GE(gLine.starts[0] + 2000u, checkedUs + (uint64_t)ss::SETTLE_MS * 1000u);
      CHECK_LE(gLine.starts[0], checkedUs + (uint64_t)ss::SETTLE_MS * 1000u + 10000u);
    }
    long writes = 0;
    long restarts = 0;
    for (const std::vector<uint8_t> &f : gLine.sent) {
      writes += f[1] == 6 ? 1 : 0;
      restarts += f[1] == 5 ? 1 : 0;
    }
    CHECK_EQ(restarts, 2);
    CHECK_EQ(far.sim.resets, 2u);
    CHECK(writes > 0);
    CHECK_EQ(writes, ss::countEntries(result, ss::ENTRY_WRITTEN));
    // What the controller holds now: what the result says, and what the profile asks for, in
    // the simulator's own encoding.
    checkControllerHolds(far, result);
    CHECK_EQ(far.sim.regs[0xE000], far.sim.setVolts(14.20));  // EV_reg, absorption
    CHECK_EQ(far.sim.regs[0xE001], far.sim.setVolts(13.50));  // EV_float
    CHECK_EQ(far.sim.regs[0xE002], 900);                      // Et_float, seconds
    CHECK_EQ(far.sim.regs[0xE01B], far.sim.setVolts(14.45));  // EV_hvd
    CHECK_EQ(far.sim.regs[0xE01C], far.sim.setVolts(13.60));  // EV_hvr
    CHECK_EQ(far.sim.regs[0xE022], far.sim.setVolts(13.10));  // EV_lvd
    CHECK_EQ(far.sim.regs[0xE023], far.sim.setVolts(13.25));  // EV_lvr
    // A run on a line that answers takes about eleven seconds (10.99 s here): half a second of it
    // is the pause at its start, the charger check's request having just ended, and half a second
    // follows the first answer after each of its two restarts.
    CHECK_GE(tookUs, 10000000u);
    CHECK_LE(tookUs, 12000000u);
    // The port fed the watchdog and called the run's hook as each request began and through
    // every rest: no stretch of the run without them is longer than a request may take.
    CHECK_GE(gHookAtUs.size(), gLine.sent.size());
    CHECK_GE(watchdogFeeds() - feeds, gHookAtUs.size());
    const uint64_t requestUs = (uint64_t)ss::modbusRequestLimitMs(1000) * 1000u;
    uint64_t fedUs = t0;
    for (uint64_t atUs : gHookAtUs) {
      CHECK_LE(atUs - fedUs, requestUs);
      fedUs = atUs;
    }
    CHECK_LE(gNowUs - fedUs, requestUs);
    // The journal went to flash four times: with the request, at the run's two commit points,
    // and with its result.
    CHECK_EQ(gFlashWrites, 4);
    CHECK_EQ(gFlashJournal.phase, ss::JOURNAL_IDLE);
    CHECK(gFlashJournal.reportDue);
    CHECK_EQ(gFlashJournal.reportId, 101u);
    CHECK_EQ(gFlashJournal.answeredId, 101u);
    CHECK_EQ(gFlashJournal.waitingId, 0u);
    CHECK_EQ(gFlashJournal.controller, address);
    CHECK_EQ(gFlashJournal.readFunction, function);
    // A turn that talked: the check that was under way read the controller as it was, and is
    // dropped, and the poll reads it as it is now, though its interval has not passed.
    CHECK(!manager.chargerCheckActive());
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK(!manager.poll(millis()));
    // The result goes out, and nothing is left to do.
    const uint32_t sentAt = programming.sendEpoch((uint32_t)epochNow());
    CHECK(manager.chargerProgramReportSending(sentAt));
    manager.chargerProgramReportTaken(sentAt);
    CHECK(!programming.reportDue());
    far.forget();
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);

    // The same settings asked for again.
    gNowUs += 5000000;
    CHECK(manager.requestChargerProgram(102, profile, 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(programmingPass(manager));
    CHECK_EQ(programming.reportRequestId(), 102u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_UNCHANGED);
    CHECK(!programming.report().wroteAny);
    CHECK_EQ(far.sim.resets, 2u);
    checkFramesOfATurn(far, address, function, 1000);
    for (const std::vector<uint8_t> &f : gLine.sent) {
      CHECK_EQ(f[1], function);
    }
    const uint32_t sentAgainAt = programming.sendEpoch((uint32_t)epochNow());
    CHECK(manager.chargerProgramReportSending(sentAgainAt));
    manager.chargerProgramReportTaken(sentAgainAt);

    // A request that does not say that current may flow from the LOAD terminals. The simulated
    // controller's load draws 0.14 A, which is more than a run takes for noise: the run reads,
    // refuses for that reason, and neither writes nor restarts anything.
    gNowUs += 5000000;
    CHECK(manager.poll(millis()));  // the one the turn before asked for: a request waits for it
    far.forget();
    CHECK(manager.requestChargerProgram(103, profile, 0, 0, false, epochNow(), (uint32_t)epochNow()));
    CHECK(programmingPass(manager));
    CHECK_EQ(programming.reportRequestId(), 103u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(programming.report().refusals, ss::REFUSE_LOAD_CURRENT);
    CHECK(!programming.report().wroteAny);
    CHECK_EQ(far.sim.resets, 2u);
    checkFramesOfATurn(far, address, function, 1000);
    CHECK(gLine.frames > 0);
    for (const std::vector<uint8_t> &f : gLine.sent) {
      CHECK_EQ(f[1], function);
    }
    manager.end();
  }
}

// The same run with one of its requests lost, each of them in turn.
//
// One of the run's first reads, before its first restart command: the run ends there, as no
// link, with nothing written and no restart command sent. It does not ask that register again:
// a reply to the lost request that came late would answer the second request, and the reply to
// that one the register after it (sunsaver::Programmer). The request is answered with that
// result, and asked for once more, after the poll that the turn asked for, it is carried out.
//
// A request after that, a write, a restart command or a read: it is followed by its timeout and
// a rest, the run asks again, rests for SETTLE_MS after the first answer that follows
// (checkFramesOfATurn()), and ends as it does on a line that loses nothing: programmed, the
// controller restarted twice and holding what the result says, within the run's time limit. Two
// of the run's requests get no answer on any line, the first after each restart command, which
// finds the controller restarting: losing one of those changes nothing.
static void testARunWithALostRequest() {
  long requests = 0;
  long firstReads = 0;         // of the run that loses nothing: the requests before its first restart command,
  std::vector<bool> answered;  // and which of its requests the controller answered
  for (long lost = -1; lost < requests; ++lost) {
    gCase = fmtStr("a run with request %ld lost", lost);
    quietStart();
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    manager.setChargerRunHook(notingHook);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    far.forget();
    far.loseRequest = lost;
    gHookAtUs.clear();
    gFeedsAtHook.clear();
    const uint64_t t0 = gNowUs;
    CHECK(programmingPass(manager));
    CHECK_LE(gNowUs - t0, (uint64_t)ss::RUN_LIMIT_MS * 1000u);
    const ss::ProgramResult result = programming.report();
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK(!result.followUp);
    CHECK(!programming.dutyOwed());
    CHECK(!programming.requestWaiting());
    checkFramesOfATurn(far, 1, 3, 1000);
    checkHookBeforeEachFrame();
    if (lost >= 0 && lost < firstReads) {
      CHECK_EQ(far.requests, lost + 1);  // it ended at the read that got no reply
      CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
      CHECK(!result.wroteAny);
      CHECK_EQ(far.sim.resets, 0u);
      for (const std::vector<uint8_t> &f : gLine.sent) {
        CHECK_EQ(f[1], 3);  // reads, and nothing else
      }
      CHECK(manager.lineResting());
      // Asked for once more. The poll comes first, when the line has rested.
      far.loseRequest = -1;
      CHECK(manager.requestChargerProgram(102, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
      gNowUs += 2000000;
      CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
      CHECK(manager.poll(millis()));
      CHECK(manager.getData().lastPollOk);
      CHECK(manager.chargerProgrammingWantsLine(epochNow()));
      far.forget();
      CHECK(programmingPass(manager));
      const ss::ProgramResult again = programming.report();
      CHECK_EQ(programming.reportRequestId(), 102u);
      CHECK_EQ(again.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(far.requests, requests);
      CHECK_EQ(far.sim.resets, 2u);
      checkFramesOfATurn(far, 1, 3, 1000);
      checkControllerHolds(far, again);
      manager.end();
      continue;
    }
    if (lost < 0) {
      requests = far.requests;  // what a run sends when nothing is lost
      CHECK_GE(requests, 100);
      long unanswered = 0;
      for (uint64_t endUs : far.replyEndsUs) {
        answered.push_back(endUs != 0);
        unanswered += endUs == 0 ? 1 : 0;
      }
      CHECK_EQ(unanswered, 2);
      while (firstReads < requests && gLine.sent[(size_t)firstReads][1] != 5) {
        ++firstReads;
      }
      CHECK_EQ(firstReads, ss::ITEM_COUNT);
    } else if (answered[(size_t)lost]) {
      CHECK(far.requests > requests);  // the lost one was asked again
    } else {
      CHECK_EQ(far.requests, requests);
    }
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(far.sim.resets, 2u);
    checkControllerHolds(far, result);
    manager.end();
  }
}

// While the poll runs, a request waits for a line that owes no reply as far as the client can
// tell. A request of the charger check that went without an answer may still be answered once
// the line's rest is over, and a run takes the first reply that comes for its own: programming
// asks for no pass, and takes no turn in one it is given, however long ago that request was,
// until a request on the link is answered again: by a reply or by a refusal to the charger
// check, or by a poll.
static void testNoTurnWhileAReplyIsOwed() {
  static const char *const kHow[] = {"the charger check is answered", "the charger check is refused",
                                     "the next poll is answered"};
  for (int how = 0; how < 3; ++how) {
    gCase = fmtStr("no turn while a reply is owed: %s", kHow[how]);
    quietStart();
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    gNowUs += 2000000;
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    far.forget();
    far.loseRequest = 0;
    uint16_t raw = 0;
    CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE000, &raw), ss::SSIO_NO_REPLY);
    far.loseRequest = -1;
    CHECK(manager.lineResting());
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    // The rest over, a minute later, an hour later: time alone settles nothing.
    for (uint32_t laterS : {2u, 60u, 3000u}) {
      gNowUs += (uint64_t)laterS * 1000000u;
      CHECK(!manager.lineResting());
      CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
      CHECK(!programmingPass(manager));
      CHECK_EQ(gLine.frames, 1);
      CHECK(programming.requestWaiting());
      CHECK(!programming.reportDue());
    }
    if (how == 0) {
      CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE000, &raw), ss::SSIO_OK);
    } else if (how == 1) {
      // A register the controller does not have: its refusal is an answer, and nothing more is
      // to come after it.
      CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0x7000, &raw), ss::SSIO_REFUSED);
    } else {
      CHECK(manager.poll(millis()));  // long due
      CHECK(manager.getData().lastPollOk);
    }
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    far.forget();
    CHECK(programmingPass(manager));
    CHECK(gLine.frames > 0);
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_PROGRAMMED);
    checkFramesOfATurn(far, 1, 3, 1000);
    manager.end();
  }
}

// A run's first request goes out no sooner than SETTLE_MS after the last request on the link
// ended, whoever made it: here the poll's last, which was answered. The run's first step asks its
// port how much of that time is left, and the port rests for it, with the watchdog fed and the
// run's hook called as in any rest. What the line may have owed after that request (the reply to
// it, when the answer it got was a late reply to the request before) has come in by then, and
// the port drops it before it sends. A run that begins later than that sends at once.
static void testARunBeginsOnALineThatHasSettled() {
  static const uint32_t kSinceMs[] = {0, 1, 300, 499, 500, 501, 5000};
  for (uint32_t sinceMs : kSinceMs) {
    gCase = fmtStr("a run begins on a line that has settled: %u ms after the poll", (unsigned)sinceMs);
    quietStart();
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    manager.setChargerRunHook(notingHook);
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    gNowUs += 5000000;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    const uint64_t polledUs = gNowUs;  // the poll's last request has just ended
    gNowUs += (uint64_t)sinceMs * 1000u;
    far.forget();
    gHookAtUs.clear();
    gFeedsAtHook.clear();
    const uint64_t t0 = gNowUs;
    CHECK(programmingPass(manager));
    CHECK_EQ(manager.chargerProgramming().report().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!gLine.starts.empty());
    CHECK(!gHookAtUs.empty());
    if (!gLine.starts.empty() && !gHookAtUs.empty()) {
      const uint64_t firstUs = gLine.starts[0];
      const uint64_t settledUs = polledUs + (uint64_t)ss::SETTLE_MS * 1000u;
      if (sinceMs < ss::SETTLE_MS) {
        CHECK_GE(firstUs + 2000u, settledUs);   // as millis() counts,
        CHECK_LE(firstUs, settledUs + 10000u);  // and no later than that takes
      } else {
        CHECK_LE(firstUs, t0 + 10000u);  // at once: the wait for a quiet line, and nothing before it
      }
      // The watchdog and the hook, from the start of the pass and through that rest.
      CHECK_LE(gHookAtUs[0] - t0, 1000u);
      for (size_t i = 1; i < gHookAtUs.size() && gHookAtUs[i] <= firstUs; ++i) {
        CHECK_LE(gHookAtUs[i] - gHookAtUs[i - 1], 100100u);
      }
    }
    checkFramesOfATurn(far, 1, 3, 1000);
    checkHookBeforeEachFrame();
    manager.end();
  }
}

// Every register of the plan was read as the controller held it before the run: none as another
// register's word.
static void checkReadAsItWas(const ss::ProgramResult &result, const std::map<uint16_t, uint16_t> &before) {
  CHECK_EQ(result.planned, ss::PLAN_ENTRIES);
  for (uint8_t i = 0; i < result.planned && i < ss::PLAN_ENTRIES; ++i) {
    const std::map<uint16_t, uint16_t>::const_iterator held = before.find(ss::item(result.entries[i].item).addr);
    CHECK(held != before.end());
    if (held != before.end()) {
      CHECK_EQ(result.entries[i].before, held->second);
    }
  }
}

// Replies that come late, through the port and ArduinoModbus as the Opta runs them. A Modbus
// reply does not name the register it answers: one that comes after its request was given up is
// taken by the request that waits then, when it is a reply of its kind, and the reply to that
// request is left for the one after it (FarEnd::lateRequest). At three places:
//
// Before a run. A request of the charger check goes unanswered, and its reply comes into the
// check's next request, which takes it. That request was answered, so the run may start, and
// its own reply is still on its way. The run's first request waits until SETTLE_MS have passed,
// the port drops what came in, and every register of the run is read as itself.
//
// At one of a run's first reads, on a controller with a load fault whose load state reads as no
// fault at all where a fault word is expected. The run ends at that read, as no link, and
// nothing is written. (Asked once more, the load state took its own late reply, and the load
// fault the reply to that second request: the run read no fault on this controller, and every
// register after it as the one before it.) Asked for again later, the run reads the fault as it
// is and refuses for it.
//
// In a run's last reading, after it has written and restarted the controller. The run asks the
// register again, and the late reply it takes is that register's own. It rests for SETTLE_MS
// before the next register, which is then read as itself: the run ends as programmed, with
// every register found as it was written.
static void testRepliesThatComeLate() {
  gCase = "replies that come late: before a run";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    gNowUs += 5000000;
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    const std::map<uint16_t, uint16_t> before = far.sim.regs;
    far.forget();
    far.lateRequest = 0;
    far.lateMs = 2300;
    uint16_t raw = 0;
    const uint64_t askedUs = gNowUs;
    CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE01B, &raw), ss::SSIO_NO_REPLY);  // EV_hvd
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    // The line's rest is over two seconds after that request went out, and its reply comes 0.3 s
    // after that: into the check's next request, for another register.
    gNowUs = askedUs + 2100000u;
    CHECK(!manager.lineResting());
    CHECK_EQ(ChargerCheckBus(1, 3).readRegister(0xE01C, &raw), ss::SSIO_OK);  // EV_hvr
    const uint64_t answeredUs = gNowUs;
    // The line is as this test means it to be: the check was given EV_hvd's word, and the reply
    // to its second request is still on its way.
    CHECK(far.sim.regs[0xE01B] != far.sim.regs[0xE01C]);
    CHECK_EQ(raw, far.sim.regs[0xE01B]);
    CHECK_EQ(far.replyEndsUs.size(), 2);
    CHECK(far.replyEndsUs.size() == 2 && far.replyEndsUs[1] > answeredUs);
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    CHECK(gLine.starts.size() > 2);
    if (gLine.starts.size() > 2 && far.replyEndsUs.size() > 2) {
      CHECK_GE(gLine.starts[2] + 2000u, answeredUs + (uint64_t)ss::SETTLE_MS * 1000u);
      CHECK(gLine.starts[2] > far.replyEndsUs[1]);  // it had come in by then
    }
    const ss::ProgramResult result = programming.report();
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(far.sim.resets, 2u);
    checkControllerHolds(far, result);
    checkReadAsItWas(result, before);
    manager.end();
  }

  gCase = "replies that come late: one of a run's first reads";
  quietStart();
  {
    FarEnd far;
    far.sim.regs[ss::item(ss::I_LOAD_FAULT).addr] = 0x0001;  // a fault: no run writes to this controller
    far.sim.regs[ss::item(ss::I_LOAD_STATE).addr] = 0;       // and what reads as none in its place
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    gNowUs += 5000000;
    far.forget();
    far.lateRequest = ss::I_LOAD_STATE;  // a run's first reads go in the order of the items
    far.lateMs = 2300;
    CHECK(programmingPass(manager));
    far.lateRequest = -1;
    CHECK_EQ(far.requests, (long)ss::I_LOAD_STATE + 1);
    CHECK_EQ(programming.reportRequestId(), 101u);
    const ss::ProgramResult result = programming.report();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK(!programming.dutyOwed());
    CHECK_EQ(far.sim.resets, 0u);
    for (const std::vector<uint8_t> &f : gLine.sent) {
      CHECK_EQ(f[1], 3);  // reads, and nothing else
    }
    // The reply comes while nothing waits for it, and the poll that the turn asked for drops it
    // before it sends. Asked for again, the run reads the fault and refuses.
    gNowUs += 5000000;
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK(manager.requestChargerProgram(102, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    far.forget();
    CHECK(programmingPass(manager));
    CHECK_EQ(programming.reportRequestId(), 102u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(programming.report().refusals, ss::REFUSE_FAULT);
    CHECK_EQ(programming.report().loadFault, 0x0001);
    CHECK_EQ(far.sim.resets, 0u);
    for (const std::vector<uint8_t> &f : gLine.sent) {
      CHECK_EQ(f[1], 3);
    }
    manager.end();
  }

  // The last reading: its fourth register. In a run that loses nothing the second restart
  // command is followed by a look that finds the controller restarting, one that finds it back,
  // its load fault, and then the registers of the plan.
  long requests = 0;
  long late = -1;
  for (int pass = 0; pass < 2; ++pass) {
    gCase = fmtStr("replies that come late: a run's last reading%s", pass == 0 ? ", the run without one" : "");
    quietStart();
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    gNowUs += 5000000;
    far.forget();
    if (pass == 1) {
      far.lateRequest = late;
      far.lateMs = 2300;
    }
    CHECK(programmingPass(manager));
    const ss::ProgramResult result = programming.report();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(far.sim.resets, 2u);
    checkControllerHolds(far, result);
    if (pass == 0) {
      requests = far.requests;
      long restarts = 0;
      for (size_t i = 0; i < gLine.sent.size() && late < 0; ++i) {
        if (gLine.sent[i][1] == 5 && ++restarts == 2) {
          late = (long)i + 7;
        }
      }
      CHECK(late > 0 && late + 2 < requests);
      if (!(late > 0 && late + 2 < requests)) {
        manager.end();
        return;
      }
      CHECK(gLine.sent[(size_t)late][1] == 3 && gLine.sent[(size_t)late][2] == 0xE0);  // a register of the plan
    } else {
      // That register was asked once more, and no other. The second request took the late reply,
      // and the run rested before it asked the next: the reply to the second had come in by then.
      CHECK_EQ(far.requests, requests + 1);
      const size_t at = (size_t)late;
      CHECK(gLine.sent.size() > at + 2 && far.replyEndsUs.size() > at + 2);
      if (gLine.sent.size() > at + 2 && far.replyEndsUs.size() > at + 2) {
        CHECK(gLine.sent[at + 1] == gLine.sent[at]);
        CHECK(far.replyEndsUs[at] > gLine.ends[at + 1]);   // it came into the second request,
        CHECK(far.replyEndsUs[at] < gLine.starts[at + 2]);
        CHECK(far.replyEndsUs[at + 1] > far.replyEndsUs[at]);  // whose own reply came behind it,
        CHECK(far.replyEndsUs[at + 1] < gLine.starts[at + 2]);  // before the next register was asked
        CHECK_GE(gLine.starts[at + 2] + 2000u, far.replyEndsUs[at] + (uint64_t)ss::SETTLE_MS * 1000u);
      }
    }
    manager.end();
  }
}

// A look at the charger that a run cut short left owed, on a client whose config has the charger
// off. No poll runs, so the manager starts the link for the look, on the settings the config
// holds, and stops it after. The look goes to the controller the journal names, which is not the
// one the config names here, and asks first with the function that run read it with; a
// controller that refuses that function is asked with the other at once. A controller that waits
// for its restart gets the restart command. The look's result goes out for the run's request.
static void testALookOnALinkOfItsOwn() {
  for (int waits = 0; waits < 2; ++waits) {
    for (int otherFunction = 0; otherFunction < 2; ++otherFunction) {
      gCase = fmtStr("a look on a link of its own: controller %s, answers function %d",
                     waits ? "waits for its restart" : "does not wait", otherFunction ? 3 : 4);
      quietStart();
      FarEnd far(5);
      if (waits) {
        far.sim.regs[0x0012] |= 1u << 5;  // array_fault: an EEPROM setting was edited
        far.sim.regs[0x001B] |= 1u << 6;  // load_fault: the same
      }
      far.sim.readInput = otherFunction == 0;
      SolarManager manager;
      manager.setConfig(managerConfig(false, 1));
      manager.setChargerRunHook(notingHook);
      manager.beginChargerProgramming(dutyJournal(5, 4), keepJournal);
      const ss::Supervisor &programming = manager.chargerProgramming();
      CHECK(programming.dutyOwed());
      // No poll runs, so there is no pass of a poll to ask for.
      CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
      const long opens = gLine.opens;
      const long closes = gLine.closes;
      const long tried = gModbus.startsTried;
      // Not in a pass that is not programming's: no link is started for it either.
      CHECK(!programmingPass(manager, false));
      CHECK_EQ(gModbus.startsTried, tried);
      CHECK_EQ(gLine.frames, 0);

      CHECK(programmingPass(manager));
      CHECK_EQ(gModbus.startsTried, tried + 1);
      CHECK_EQ(gLine.opens, opens + 1);
      CHECK_EQ(gLine.closes, closes + 1);
      CHECK(!gLine.open);
      CHECK_EQ(gLine.baud, 9600);
      CHECK_EQ(gLine.config, SERIAL_8N2);
      CHECK(!manager.isInitialized());
      checkFramesOfATurn(far, 5, otherFunction ? 0 : 4, 1000);
      CHECK_GE(gLine.sent.size(), 3);
      if (gLine.sent.size() >= 3) {
        CHECK(gLine.sent[0] == withCrc({5, 4, 0x00, 0x12, 0x00, 0x01}));  // array_fault, as the run read it
        if (otherFunction) {
          CHECK(gLine.sent[1] == withCrc({5, 3, 0x00, 0x12, 0x00, 0x01}));
          for (size_t i = 2; i < gLine.sent.size(); ++i) {
            CHECK(gLine.sent[i][1] != 4);  // found: 3 from here on
          }
        }
      }
      CHECK_EQ(far.sim.resets, waits ? 1u : 0u);
      CHECK(!programming.dutyOwed());
      CHECK(programming.reportDue());
      CHECK_EQ(programming.reportRequestId(), 41u);
      CHECK_EQ(programming.report().outcome, ss::OUTCOME_INTERRUPTED);
      CHECK(!programming.report().followUp);
      CHECK_EQ(programming.report().notes & (ss::NOTE_NO_LINK | ss::NOTE_NOT_ANSWERED), 0);
      CHECK_EQ((programming.report().notes & ss::NOTE_WAS_PENDING) != 0, waits == 1);
      CHECK_EQ(gFlashWrites, 1);
      CHECK_EQ(gFlashJournal.phase, ss::JOURNAL_IDLE);
      CHECK(gFlashJournal.reportDue);
      CHECK(!gHookAtUs.empty());
      // Nothing more is owed: the next pass has no turn, and starts no link.
      gHookAtUs.clear();
      far.forget();
      CHECK(!programmingPass(manager));
      CHECK_EQ(gModbus.startsTried, tried + 1);
      CHECK_EQ(gLine.frames, 0);
      CHECK(!manager.poll(millis()));
    }
  }

  // A look whose journal names no function, owed to the controller the config names, with no
  // poll running: it asks with function 3 first. The function a poll found counts only while
  // that poll answers, and the one a link that is down by now found, 4 here, does not.
  gCase = "a look on a link of its own: the function of a link that is down";
  quietStart();
  {
    FarEnd far(1);
    far.sim.readHolding = false;
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true, 1)));
    CHECK(manager.getData().lastPollOk);
    manager.end();
    manager.setConfig(managerConfig(false, 1));
    far.sim.readHolding = true;  // another controller is there now, which answers both functions
    manager.beginChargerProgramming(dutyJournal(1, 0), keepJournal);
    far.forget();
    CHECK(programmingPass(manager));
    CHECK(gLine.frames > 0);
    CHECK(!gLine.sent.empty() && gLine.sent[0] == withCrc({1, 3, 0x00, 0x12, 0x00, 0x01}));
    CHECK(!manager.chargerProgramming().dutyOwed());
  }
}

// The same look when the link does not start. Its turn is taken all the same, on a port that
// reaches no controller: nothing is started or stopped, nothing goes on the line, the run's hook
// is not called, and no time passes but what flash takes. The result says that the client could
// not ask the controller (NOTE_NO_LINK), the look stays owed, and the manager tells its caller of
// the turn. The next try comes on the look's timetable, DUTY_RETRY_MS after this one, and not in
// the next pass; then the link starts, and the look settles what is owed.
static void testALookOnALinkThatDoesNotStart() {
  gCase = "a look on a link that does not start";
  quietStart();
  {
    FarEnd far(5);
    far.sim.regs[0x0012] |= 1u << 5;
    far.sim.regs[0x001B] |= 1u << 6;
    SolarManager manager;
    manager.setConfig(managerConfig(false, 1));
    manager.setChargerRunHook(notingHook);
    manager.beginChargerProgramming(dutyJournal(5, 4), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    gModbus.startFails = true;
    gHookAtUs.clear();
    const long opens = gLine.opens;
    const long closes = gLine.closes;
    const long tried = gModbus.startsTried;
    const uint64_t t0 = gNowUs;
    CHECK(programmingPass(manager));
    CHECK_EQ(gModbus.startsTried, tried + 1);
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gLine.closes, closes);
    CHECK(!gLine.open);
    CHECK_EQ(gLine.frames, 0);
    CHECK(gHookAtUs.empty());
    CHECK_LE(gNowUs - t0, 1000u);
    CHECK(!manager.lineResting());
    CHECK_EQ(far.sim.resets, 0u);
    CHECK(programming.dutyOwed());
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 41u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(programming.report().followUp);
    CHECK_EQ(programming.report().notes & ss::NOTE_NO_LINK, ss::NOTE_NO_LINK);
    CHECK_EQ(programming.report().notes & ss::NOTE_NOT_ANSWERED, 0);
    CHECK_EQ(gFlashWrites, 1);
    CHECK_EQ(gFlashJournal.phase, ss::JOURNAL_WRITING);  // flash holds the duty still, and the result
    CHECK(gFlashJournal.reportDue);
    // No try in the next pass, nor in any before the look's next turn.
    CHECK(!programmingPass(manager));
    gNowUs = t0 + ((uint64_t)ss::DUTY_RETRY_MS - 100u) * 1000u;
    CHECK(!programmingPass(manager));
    CHECK_EQ(gModbus.startsTried, tried + 1);
    CHECK_EQ(gFlashWrites, 1);
    // Then the link starts: the controller is asked, restarted, and nothing more is owed.
    gModbus.startFails = false;
    gNowUs = t0 + ((uint64_t)ss::DUTY_RETRY_MS + 100u) * 1000u;
    CHECK(programmingPass(manager));
    CHECK_EQ(gModbus.startsTried, tried + 2);
    CHECK_EQ(gLine.opens, opens + 1);
    CHECK_EQ(gLine.closes, closes + 1);
    CHECK(!gLine.open);
    CHECK(gLine.frames > 0);
    checkFramesOfATurn(far, 5, 4, 1000);
    CHECK_EQ(far.sim.resets, 1u);
    CHECK(!programming.dutyOwed());
    CHECK_EQ(programming.report().notes & ss::NOTE_NO_LINK, 0);
    CHECK(!programming.report().followUp);
    CHECK_EQ(gFlashJournal.phase, ss::JOURNAL_IDLE);
  }

  // The charger is on in the config, and its link did not start when the client started, so no
  // poll runs: the look has its turn all the same, on a link started for it, or on none.
  for (int fails = 0; fails < 2; ++fails) {
    gCase = fmtStr("a look after a start whose link did not start; now it %s", fails ? "does not either" : "does");
    quietStart();
    FarEnd far(1);
    SolarManager manager;
    gModbus.startFails = true;
    CHECK(!manager.begin(managerConfig(true, 1)));
    CHECK(!manager.isInitialized());
    CHECK(!gLine.open);
    CHECK_EQ(gLine.frames, 0);
    CHECK(!manager.poll(millis()));
    manager.beginChargerProgramming(dutyJournal(1, 4), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    gModbus.startFails = fails == 1;
    const long opens = gLine.opens;
    const long closes = gLine.closes;
    const long tried = gModbus.startsTried;
    CHECK(programmingPass(manager));
    CHECK_EQ(gModbus.startsTried, tried + 1);
    CHECK_EQ(gLine.opens, opens + (fails ? 0 : 1));
    CHECK_EQ(gLine.closes, closes + (fails ? 0 : 1));
    CHECK(!gLine.open);
    CHECK_EQ(gLine.frames > 0, fails == 0);
    CHECK_EQ(programming.dutyOwed(), fails == 1);
    CHECK(programming.reportDue());
    CHECK_EQ((programming.report().notes & ss::NOTE_NO_LINK) != 0, fails == 1);
    CHECK(!manager.isInitialized());
    CHECK(!manager.poll(millis()));  // still no poll: the link was the look's
  }

  // A turn on a link that did not start has talked to no controller, so it asks for no poll:
  // when the charger is turned on after it, the next poll is the one that is due, an interval
  // after the last.
  gCase = "a look on a link that does not start asks for no poll";
  quietStart();
  {
    FarEnd far(1);
    SolarManager manager;
    CHECK(manager.begin(managerConfig(true, 1)));
    const unsigned long polled = millis();
    CHECK(manager.poll(polled));
    // The charger goes off in the config, and a look is owed to another controller.
    manager.end();
    manager.setConfig(managerConfig(false, 1));
    manager.beginChargerProgramming(dutyJournal(5, 4), keepJournal);
    gModbus.startFails = true;
    CHECK(programmingPass(manager));
    CHECK_EQ(manager.chargerProgramming().report().notes & ss::NOTE_NO_LINK, ss::NOTE_NO_LINK);
    // On again, and the link starts.
    gModbus.startFails = false;
    CHECK(manager.begin(managerConfig(true, 1)));
    far.forget();
    CHECK(!manager.poll(millis()));
    CHECK_EQ(gLine.frames, 0);
    waitUntil(polled + 60000);
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 4);
    manager.end();
  }
}

// A look that is owed while the charger is off in the config and the manager's link is up all the
// same: the charger went off by setConfig() alone, without end(). No poll runs, so the look has
// its turn without one. It talks on the link that is up, and leaves it up: the manager counts it
// as up, and when the config turns the charger on again, by setConfig() alone too, the poll
// talks on it. No link is started for the look, and none is stopped. (Stopped after the look,
// the link was closed under a manager that counted it as up: the poll after it sent nothing.)
static void testALookOnTheManagersLink() {
  for (int waits = 0; waits < 2; ++waits) {
    gCase = fmtStr("a look on the manager's link: controller %s", waits ? "waits for its restart" : "does not wait");
    quietStart();
    FarEnd far(5);
    if (waits) {
      far.sim.regs[0x0012] |= 1u << 5;  // array_fault: an EEPROM setting was edited
      far.sim.regs[0x001B] |= 1u << 6;  // load_fault: the same
    }
    SolarManager manager;
    manager.setChargerRunHook(notingHook);
    manager.beginChargerProgramming(dutyJournal(5, 4), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true, 5)));
    CHECK(manager.isInitialized());
    manager.setConfig(managerConfig(false, 5));
    CHECK(manager.isInitialized());
    CHECK(programming.dutyOwed());
    gNowUs += 5000000;
    far.forget();
    const long opens = gLine.opens;
    const long closes = gLine.closes;
    const long tried = gModbus.startsTried;
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));  // no poll runs: there is no pass to ask for
    CHECK(!programmingPass(manager, false));
    CHECK_EQ(gLine.frames, 0);

    CHECK(programmingPass(manager));
    CHECK_EQ(gModbus.startsTried, tried);  // no link was started for it,
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gLine.closes, closes);        // and none stopped
    CHECK(gLine.open);
    CHECK(manager.isInitialized());
    CHECK(gLine.frames > 0);
    checkFramesOfATurn(far, 5, 4, 1000);
    checkHookBeforeEachFrame();
    CHECK_EQ(far.sim.resets, waits ? 1u : 0u);
    CHECK(!programming.dutyOwed());
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 41u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_INTERRUPTED);

    // The charger on again, by setConfig() alone: the poll talks on that link.
    gNowUs += 5000000;
    manager.setConfig(managerConfig(true, 5));
    far.forget();
    CHECK(manager.poll(millis()));
    CHECK_EQ(gLine.frames, 4);
    CHECK_EQ(gLine.sentWhileClosed, 0);
    CHECK(manager.getData().lastPollOk);
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gLine.closes, closes);
    manager.end();
    CHECK_EQ(gLine.closes, closes + 1);
    CHECK(!gLine.open);
  }
}

// While the poll runs. A request, and a look owed to the controller the config names, wait for a
// poll that answered, and start no link of their own: the client is not asked for a pass, and one
// it gets goes unused. A look owed to another controller does not wait: the poll says nothing
// about that controller, so it goes on the poll's link at once, to the controller it is owed to.
static void testWaitingForAPollThatAnswers() {
  // A request, and a look owed to the config's controller.
  for (int look = 0; look < 2; ++look) {
    gCase = fmtStr("waiting for a poll that answers: %s", look ? "a look" : "a request");
    quietStart();
    FarEnd far(1);
    far.sim.powered = false;
    SolarManager manager;
    manager.beginChargerProgramming(look ? dutyJournal(1, 3) : ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true, 1)));
    CHECK(manager.isEnabled());
    CHECK(!manager.getData().lastPollOk);
    if (!look) {
      CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    }
    gNowUs += 5000000;  // the line has rested
    CHECK(!manager.lineResting());
    far.forget();
    const long tried = gModbus.startsTried;
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);
    CHECK_EQ(gModbus.startsTried, tried);
    CHECK(look ? programming.dutyOwed() : programming.requestWaiting());
    CHECK(!programming.reportDue());
    // The controller is back, and a poll says so.
    far.sim.powered = true;
    manager.forcePollSoon();
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    far.forget();
    const long opens = gLine.opens;
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    CHECK(gLine.frames > 0);
    CHECK_EQ(gLine.opens, opens);  // on the poll's link
    CHECK_EQ(gModbus.startsTried, tried);
    CHECK(gLine.open);
    checkFramesOfATurn(far, 1, 3, 1000);
    CHECK(programming.reportDue());
    CHECK_EQ(programming.report().outcome, look ? ss::OUTCOME_INTERRUPTED : ss::OUTCOME_PROGRAMMED);
    CHECK(!programming.dutyOwed());
    manager.end();
  }

  // A look owed to controller 2, while the config names controller 1, which does not answer.
  gCase = "a look owed to another controller than the config names";
  quietStart();
  {
    FarEnd far(2);
    far.sim.regs[0x0012] |= 1u << 5;
    far.sim.regs[0x001B] |= 1u << 6;
    SolarManager manager;
    manager.beginChargerProgramming(dutyJournal(2, 4), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true, 1)));
    CHECK(!manager.getData().lastPollOk);
    // The line rests after the start's last request: the look waits for that, and for no poll.
    CHECK(manager.lineResting());
    far.forget();
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);
    gNowUs += 5000000;
    const long opens = gLine.opens;
    const long tried = gModbus.startsTried;
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gModbus.startsTried, tried);
    CHECK(gLine.open);
    CHECK(gLine.frames > 0);
    checkFramesOfATurn(far, 2, 4, 1000);
    CHECK_EQ(far.sim.resets, 1u);
    CHECK(!programming.dutyOwed());
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 41u);
    manager.end();
  }
}

// After a turn that talked to the controller, the poll that the turn asked for reads the
// controller before anything goes by what a poll found: it may hold other settings now, or answer
// no more. Until that poll has run no charger check starts, though the client asks for one in the
// pass of the turn, and programming has no turn for the controller the config names, though a
// config may bring a request in that pass. A check started on the answer of the poll before the
// turn would be under way when the poll after it finds no controller, and go on to its requests
// without a reply; a look would spend a try on that controller.
static void testThePollAfterATurn() {
  for (int gone = 0; gone < 2; ++gone) {
    gCase = fmtStr("the poll after a turn: a run, and the controller is %s after it", gone ? "gone" : "there");
    quietStart();
    FarEnd far(1);
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true, 1)));
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    const ss::Profile profile = ss::lifepo4Profile();
    CHECK(manager.requestChargerProgram(101, profile, 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(manager.startChargerCheck());
    CHECK(programmingPass(manager));
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!manager.chargerCheckActive());
    CHECK(manager.getData().lastPollOk);  // what the poll before the run found
    // What the client does in the pass of the turn: it asks for a check, and a config may bring
    // the next request. Neither goes ahead, in that pass or in one after it.
    CHECK(!manager.startChargerCheck());
    CHECK(!manager.chargerCheckActive());
    CHECK(manager.requestChargerProgram(102, profile, 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(programming.requestWaiting());
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    far.forget();
    for (int pass = 0; pass < 3; ++pass) {
      gNowUs += 200000;
      CHECK(!manager.lineResting());
      CHECK(!manager.startChargerCheck());
      CHECK(!programmingPass(manager));
      CHECK(!manager.serviceChargerCheck(millis()));
    }
    CHECK_EQ(gLine.frames, 0);
    CHECK(programming.requestWaiting());

    // The poll, though its interval has not passed.
    far.sim.powered = gone == 0;
    CHECK(manager.poll(millis()));
    CHECK_EQ(manager.getData().lastPollOk, gone == 0);
    CHECK_EQ(gLine.frames, gone ? SOLAR_POLL_MAX_MISSES : 4);
    if (gone) {
      // No controller: nothing starts, and once the line has rested nothing is asked of it, pass
      // after pass, until a poll finds it again.
      CHECK(manager.lineResting());
      CHECK(!manager.startChargerCheck());
      CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
      far.forget();
      for (int pass = 0; pass < 20; ++pass) {
        gNowUs += 1500000;
        CHECK(!manager.lineResting());
        CHECK(!manager.poll(millis()));  // the poll that was asked for has run: the next comes by its interval
        CHECK(!manager.startChargerCheck());
        CHECK(!manager.chargerCheckActive());
        CHECK(!programmingPass(manager));
        CHECK(!manager.serviceChargerCheck(millis()));
      }
      CHECK_EQ(gLine.frames, 0);
      CHECK(programming.requestWaiting());
      far.sim.powered = true;
      gNowUs += 60000000;
      CHECK(manager.poll(millis()));
      CHECK(manager.getData().lastPollOk);
    }
    // The poll found the controller: a check starts, and the request runs.
    CHECK(manager.startChargerCheck());
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    far.forget();
    CHECK(programmingPass(manager));
    CHECK(gLine.frames > 0);
    CHECK_EQ(programming.reportRequestId(), 102u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_UNCHANGED);
    // That turn talked too: the check is dropped, and the next one waits for the poll again.
    CHECK(!manager.chargerCheckActive());
    CHECK(!manager.startChargerCheck());
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK(manager.startChargerCheck());
    manager.end();
  }

  // A look owed to the config's controller, which stops answering just before the look's turn.
  // The look gets no answer and stays owed, and a request that comes in the pass of that turn
  // makes it due again at once. It waits for the poll all the same, whatever order the caller's
  // passes have: the poll finds no controller, and the look spends no second try on it.
  gCase = "the poll after a turn: a look that got no answer";
  quietStart();
  {
    FarEnd far(1);
    SolarManager manager;
    manager.beginChargerProgramming(dutyJournal(1, 3), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.begin(managerConfig(true, 1)));
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    far.sim.powered = false;
    far.forget();
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    const long asked = gLine.frames;
    CHECK(asked > 0);
    CHECK(programming.dutyOwed());
    CHECK(manager.getData().lastPollOk);  // what the poll before the look found
    CHECK(!programming.wantsLine(epochNow(), (uint32_t)millis()));  // its next try is ten minutes off,
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(programming.wantsLine(epochNow(), (uint32_t)millis()));   // and a request brings it on
    gNowUs += 5000000;
    CHECK(!manager.lineResting());
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, asked);
    // The poll finds no controller, and the look waits for one that does.
    CHECK(manager.poll(millis()));
    CHECK(!manager.getData().lastPollOk);
    far.forget();
    for (int pass = 0; pass < 20; ++pass) {
      gNowUs += 1500000;
      CHECK(!manager.lineResting());
      CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
      CHECK(!programmingPass(manager));
    }
    CHECK_EQ(gLine.frames, 0);
    CHECK(programming.dutyOwed());
    CHECK(programming.requestWaiting());
    // The controller is back, and a poll says so: the look is made. The request has the turn
    // after it, once the poll that the look asked for has run.
    far.sim.powered = true;
    gNowUs += 60000000;
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    far.forget();
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    CHECK(gLine.frames > 0);
    CHECK(!programming.dutyOwed());
    CHECK(programming.requestWaiting());
    far.forget();
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    CHECK(manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(programmingPass(manager));
    CHECK(!programming.requestWaiting());
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_PROGRAMMED);
    manager.end();
  }
}

// Every pass of a long walk through what a client meets: the charger switched on and off in the
// config and its link starting or not, the config naming one controller or another (only one of
// them is on the line), the controller answering or not, polls, requests, restarts of the client
// during a run, a flash that sometimes takes nothing, a clock that is sometimes not set, links
// that do not start, and time passing in seconds, minutes and days, across the wrap of millis().
// In every pass the manager's answer is the supervisor's: a turn exactly where programming wants
// the line (Supervisor::wantsLine()) and may talk in that pass (mayTalkTo()). A link is started
// only for a turn while no poll runs, and stopped after it; nothing goes out on a link that did
// not start, nor in a pass without a turn; and a check that is under way is dropped by a turn
// that talked and by nothing else here. A turn that talked asks for a poll, and until that poll
// has run the answer of the poll before it lets nothing start: no turn for the controller the
// config names, and no charger check, which starts exactly where the last poll answered and none
// is asked for. The charger check has its steps too, in the passes that neither the poll nor
// programming talked in, and while the last request on the link, whoever made it, went without
// an answer, there is no turn for what waits for a poll. And the first request of a turn goes
// out no sooner than SETTLE_MS after the last request before it ended.
static uint32_t gWalkSeed = 1;
static uint32_t walkNumber() {
  gWalkSeed = gWalkSeed * 1664525u + 1013904223u;
  return gWalkSeed >> 8;
}
static bool walkChance(uint32_t percent) { return walkNumber() % 100 < percent; }

static void testEveryPassOfAWalk() {
  long noLinkTurns = 0, ownLinkTurns = 0, pollLinkTurns = 0, quietPasses = 0, looks = 0, asked = 0;
  long checksStarted = 0, checksHeldByPoll = 0, turnsHeldByPoll = 0, turnsHeldByReply = 0, checkSteps = 0;
  long turnsAfterSettling = 0;
  for (uint32_t seed = 1; seed <= 4; ++seed) {
    gWalkSeed = seed;
    quietStart();
    FarEnd far(1);
    SolarManager manager;
    manager.setConfig(managerConfig(false, 1));
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    uint32_t requestId = 100;
    uint8_t address = 1;
    bool pollAsked = false;  // a turn talked to the controller, and no poll has run since
    bool replyOwed = false;  // the last frame on the line got no answer,
    uint64_t lastRequestUs = 0;  // and when the request it was ended, at the earliest (0: none yet)
    // After whatever may have sent, with the frames since the last forget() in the line's log.
    const auto noteRequests = [&]() {
      if (gLine.sent.empty() || far.replyEndsUs.size() != gLine.sent.size()) {
        return;
      }
      const uint64_t replyUs = far.replyEndsUs.back();
      replyOwed = replyUs == 0;
      lastRequestUs = replyUs != 0 ? replyUs : gLine.ends.back() + 1000000u;  // its Modbus timeout
    };
    for (int step = 0; step < 2500; ++step) {
      gCase = fmtStr("every pass of a walk: seed %u, step %d", (unsigned)seed, step);
      // Time passes: mostly a pass's sleep, now and then ten minutes, a day, or nothing.
      const uint32_t r = walkNumber() % 100;
      gNowUs += (uint64_t)(r < 10 ? 0 : r < 80 ? 100 + walkNumber() % 5000 : r < 97 ? 600000 + walkNumber() % 1000 : 86400000u) * 1000u;
      // What the pass finds.
      if (walkChance(5)) {
        far.sim.powered = !far.sim.powered;
      }
      if (walkChance(4)) {
        // A config update: the charger on or off, or another controller named. As the client
        // applies it: the link is stopped, and started again when the charger is on.
        const bool on = walkChance(50) ? !manager.getConfig().enabled : manager.getConfig().enabled;
        address = walkChance(50) ? (uint8_t)(1 + walkNumber() % 2) : address;
        manager.end();
        if (on) {
          gModbus.startFails = walkChance(20);
          CHECK_EQ(manager.begin(managerConfig(true, address)), !gModbus.startFails);
        } else {
          manager.setConfig(managerConfig(false, address));
        }
      }
      gModbus.startFails = walkChance(50);
      gFlashTakes = walkChance(90);
      const bool clockSet = walkChance(95);
      const double epoch = clockSet ? epochNow() : 0.0;
      // Where a poll is asked for and has yet to run, the walk lingers: the poll comes less often
      // there, and a request and a charger check more often, so that both meet that state. So it
      // does where the last request on the line went without an answer after a poll that stands.
      const bool lingering = (pollAsked || (replyOwed && manager.getData().lastPollOk)) && manager.isEnabled();
      if (walkChance(1)) {
        // The client restarted during a run: it starts with a look owed, to a controller the
        // journal names or does not.
        const uint8_t owedTo = (uint8_t)(walkNumber() % 3);
        const uint8_t readWith = (uint8_t)(3 + walkNumber() % 2);
        manager.beginChargerProgramming(dutyJournal(owedTo, readWith), keepJournal);
        ++looks;
      } else if (walkChance(lingering ? 25 : 3) && clockSet) {
        if (manager.requestChargerProgram(++requestId, ss::lifepo4Profile(), 0, 0, true, epoch, (uint32_t)epoch)) {
          ++asked;
        }
      }
      // The poll's part of the pass. A pass in which it talked is not programming's.
      const bool polled = manager.isEnabled() && walkChance(lingering ? 35 : 80) && manager.poll(millis());
      if (polled) {
        pollAsked = false;
      }
      const bool allowed = !polled && walkChance(90);
      if (walkChance(lingering ? 60 : 10) && !manager.chargerCheckActive()) {
        const bool starts = manager.isEnabled() && manager.getData().lastPollOk && !pollAsked;
        CHECK_EQ(manager.startChargerCheck(), starts);
        CHECK_EQ(manager.chargerCheckActive(), starts);
        checksStarted += starts ? 1 : 0;
        checksHeldByPoll += manager.isEnabled() && manager.getData().lastPollOk && pollAsked ? 1 : 0;
      }

      // The pass, from a whole millisecond on, so that what is foretold here and what the manager
      // reads off the clock are the same moment.
      gNowUs += (1000u - gNowUs % 1000u) % 1000u;
      const uint32_t nowMs = (uint32_t)(gNowUs / 1000u);
      ss::Line line;
      line.free = allowed && !manager.lineResting();
      line.polling = manager.isEnabled();
      noteRequests();  // the start of a link, and the poll
      line.pollAnswered = line.polling && manager.getData().lastPollOk && !pollAsked && !replyOwed;
      line.configured = manager.getConfig().modbusSlaveId;
      const uint8_t target = programming.controllerToUse(line.configured);
      const bool turnDue = programming.wantsLine(epoch, nowMs) && programming.mayTalkTo(target, line);
      // A turn that only the poll which was asked for holds back.
      if (!turnDue && pollAsked && line.free && line.polling && manager.getData().lastPollOk &&
          programming.wantsLine(epoch, nowMs)) {
        ++turnsHeldByPoll;
      }
      // And one that only a reply that is owed holds back.
      if (!turnDue && !pollAsked && replyOwed && line.free && line.polling && manager.getData().lastPollOk &&
          programming.wantsLine(epoch, nowMs)) {
        ++turnsHeldByReply;
      }
      const bool linkFails = gModbus.startFails;
      const bool checking = manager.chargerCheckActive();
      const long tried = gModbus.startsTried;
      const long opens = gLine.opens;
      const long closes = gLine.closes;
      far.forget();
      gRequestFromUs = gNowUs;
      const bool turn = manager.serviceChargerProgramming(epoch, allowed);
      gRequestFromUs = 0;

      CHECK_EQ(turn, turnDue);
      CHECK_EQ(gLine.sentWhileClosed, 0);
      CHECK_EQ(gLine.open, line.polling);  // a link started for a turn is stopped after it
      for (const std::vector<uint8_t> &f : gLine.sent) {
        CHECK_EQ(f[0], target);
      }
      // The first request of a turn: SETTLE_MS after the last request before it ended, as
      // millis() counts.
      if (!gLine.starts.empty() && lastRequestUs != 0) {
        CHECK_GE(gLine.starts[0] + 2000u, lastRequestUs + (uint64_t)ss::SETTLE_MS * 1000u);
        turnsAfterSettling += gLine.starts[0] < lastRequestUs + (uint64_t)ss::SETTLE_MS * 1000u + 10000u ? 1 : 0;
      }
      noteRequests();
      if (turn && !line.polling && linkFails) {
        ++noLinkTurns;
        CHECK_EQ(gModbus.startsTried, tried + 1);
        CHECK_EQ(gLine.opens, opens);
        CHECK_EQ(gLine.closes, closes);
        CHECK_EQ(gLine.frames, 0);
      } else if (turn && !line.polling) {
        ++ownLinkTurns;
        pollAsked = true;
        CHECK_EQ(gModbus.startsTried, tried + 1);
        CHECK_EQ(gLine.opens, opens + 1);
        CHECK_EQ(gLine.closes, closes + 1);
        CHECK(gLine.frames > 0);
      } else if (turn) {
        ++pollLinkTurns;
        pollAsked = true;
        CHECK_EQ(gModbus.startsTried, tried);
        CHECK_EQ(gLine.opens, opens);
        CHECK_EQ(gLine.closes, closes);
        CHECK(gLine.frames > 0);
        CHECK(!manager.chargerCheckActive());
      } else {
        ++quietPasses;
        CHECK_EQ(gModbus.startsTried, tried);
        CHECK_EQ(gLine.opens, opens);
        CHECK_EQ(gLine.closes, closes);
        CHECK_EQ(gLine.frames, 0);
        CHECK_EQ(manager.chargerCheckActive(), checking);
      }
      // The result goes out, most of the time.
      if (programming.reportDue() && walkChance(60)) {
        const uint32_t own = programming.reportEpoch();
        const uint32_t sentAt = programming.sendEpoch(own != 0 ? own : (uint32_t)(clockSet ? epoch : 1.0));
        manager.chargerProgramReportSending(sentAt);
        manager.chargerProgramReportTaken(sentAt);
      }
      // The charger check's part of the pass: a step, where neither the poll nor programming
      // talked in it. Now and then the line loses the step's first request, which ends the step.
      // Where that leaves a reply owed after a poll that stands, the walk lingers: the check's
      // next step comes less often there, as the poll does, and a request more often.
      const bool heldByReply = replyOwed && !pollAsked && manager.isEnabled() && manager.getData().lastPollOk;
      if (!polled && !turn && manager.chargerCheckActive() && walkChance(heldByReply ? 25 : 70)) {
        far.forget();
        far.loseRequest = walkChance(15) ? 0 : -1;
        manager.serviceChargerCheck(millis());
        far.loseRequest = -1;
        checkSteps += gLine.frames > 0 ? 1 : 0;
        noteRequests();
      }
    }
    manager.end();
  }
  // The walk met each kind of pass often enough to say something about it.
  CHECK_GE(noLinkTurns, 20);
  CHECK_GE(ownLinkTurns, 20);
  CHECK_GE(pollLinkTurns, 20);
  CHECK_GE(quietPasses, 5000);
  CHECK_GE(looks, 50);
  CHECK_GE(asked, 100);
  CHECK_GE(checksStarted, 20);
  CHECK_GE(checksHeldByPoll, 20);
  CHECK_GE(turnsHeldByPoll, 10);
  CHECK_GE(checkSteps, 50);
  CHECK_GE(turnsHeldByReply, 10);
  CHECK_GE(turnsAfterSettling, 10);
  gWalkCounts = fmtStr("%ld turns on a link that did not start, %ld on a link of their own, %ld on the poll's link, %ld "
                       "passes without one; %ld checks started, %ld checks and %ld turns held back by a poll that "
                       "was asked for; %ld steps of a check, %ld turns held back by a reply that was owed, %ld that "
                       "began as the line had settled",
                       noLinkTurns, ownLinkTurns, pollLinkTurns, quietPasses, checksStarted, checksHeldByPoll,
                       turnsHeldByPoll, checkSteps, turnsHeldByReply, turnsAfterSettling);
}

#else  // !TANKALARM_SUNSAVER_PROGRAMMING

// Built without programming, the manager talks to no controller for it and starts no link. A
// request is refused at once as one this firmware was not built for. A look that an earlier
// build left owed stays in the journal, for a build that can settle it, with its controller and
// its read function. And a journal that flash did not take is written again, JOURNAL_RETRY_MS
// after the last try, until flash takes it: it holds the results that have yet to go out.
static void testWithoutProgramming() {
  gCase = "built without programming: a request";
  quietStart();
  {
    FarEnd far;
    SolarManager manager;
    manager.beginChargerProgramming(ss::emptyJournal(), keepJournal);
    CHECK(manager.begin(managerConfig(true)));
    CHECK(manager.poll(millis()));
    CHECK(manager.getData().lastPollOk);
    far.forget();
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK(manager.requestChargerProgram(101, ss::lifepo4Profile(), 0, 0, true, epochNow(), (uint32_t)epochNow()));
    CHECK(!programming.requestWaiting());
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 101u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(programming.report().refusals, ss::REFUSE_NOT_BUILT);
    CHECK_EQ(gFlashJournal.answeredId, 101u);
    CHECK(gFlashJournal.reportDue);
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    CHECK(manager.startChargerCheck());
    CHECK(!programmingPass(manager));
    CHECK_EQ(gLine.frames, 0);
    CHECK(manager.chargerCheckActive());  // nothing talked: the check goes on,
    CHECK(!manager.poll(millis()));       // and no poll is asked for
    manager.end();
  }

  for (int fails = 0; fails < 2; ++fails) {
    gCase = fmtStr("built without programming: a look owed, a link that %s", fails ? "would not start" : "would start");
    quietStart();
    FarEnd far(5);
    far.sim.regs[0x0012] |= 1u << 5;
    SolarManager manager;
    manager.setConfig(managerConfig(false, 1));
    // A request waited when the client restarted, and flash does not take the journal that
    // answers it.
    ss::Journal journal = dutyJournal(5, 4);
    journal.waitingId = 42;
    gFlashTakes = false;
    manager.beginChargerProgramming(journal, keepJournal);
    const ss::Supervisor &programming = manager.chargerProgramming();
    CHECK_EQ(gFlashWrites, 1);
    CHECK(programming.journalUnsaved());
    gModbus.startFails = fails == 1;
    const long tried = gModbus.startsTried;
    const long opens = gLine.opens;
    long writes = gFlashWrites;
    for (int second = 1; second <= 1300; ++second) {
      gNowUs += 1000000;
      gFlashTakes = second > 650;
      CHECK(!programmingPass(manager));
      // Ten minutes after the start's try, which flash does not take, and ten minutes after
      // that one, which it does.
      const bool again = second == 600 || second == 1200;
      CHECK_EQ(gFlashWrites, writes + (again ? 1 : 0));
      writes = gFlashWrites;
      CHECK_EQ(programming.journalUnsaved(), second < 1200);
    }
    CHECK_EQ(gFlashWrites, 3);
    CHECK_EQ(gModbus.startsTried, tried);
    CHECK_EQ(gLine.opens, opens);
    CHECK_EQ(gLine.frames, 0);
    CHECK_EQ(far.sim.resets, 0u);
    CHECK(!manager.chargerProgrammingWantsLine(epochNow()));
    // The look is still owed, as the journal had it; the request that waited is answered.
    CHECK(programming.dutyOwed());
    CHECK_EQ(programming.journal().requestId, 41u);
    CHECK_EQ(programming.journal().phase, ss::JOURNAL_WRITING);
    CHECK_EQ(programming.journal().controller, 5);
    CHECK_EQ(programming.journal().readFunction, 4);
    CHECK_EQ(programming.journal().waitingId, 0u);
    CHECK_EQ(programming.journal().answeredId, 42u);
    CHECK(programming.reportDue());
    CHECK_EQ(programming.reportRequestId(), 42u);
    CHECK_EQ(programming.report().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(gFlashJournal.phase, ss::JOURNAL_WRITING);  // and flash holds it so
    CHECK_EQ(gFlashJournal.controller, 5);
  }
}
#endif  // TANKALARM_SUNSAVER_PROGRAMMING

// ============================================================================
int main() {
  startTestTimeLimit();
  testLinkStart();
  testFramesOfAPollAndACheck();
  testRequestsEndInTime();
  testLimitEnds();
  testRefusalOrMiss();
  testPollDiagnosticsKept();
  testPollDoesNotWaitForQuiet();
  testWhenAPollIsDue();
  testACheckThroughTheManager();
  testTheChargerOffWhileItsLinkIsUp();
#if TANKALARM_SUNSAVER_PROGRAMMING
  testFrameGap();
  testFramesOfARun();
  testGapAfterAReply();
  testLateReplyIsWaitedOut();
  testByteOnItsWay();
  testByteInTheLastCharacter();
  testQuietAcrossTheWrapOfMicros();
  testNoisyLineGetsNoRequest();
  testNoiseThatStops();
  testReadFindsItsFunction();
  testFeedsAndHook();
  testWhatTheLineOwes();
  testARunThroughTheManager();
  testARunWithALostRequest();
  testNoTurnWhileAReplyIsOwed();
  testARunBeginsOnALineThatHasSettled();
  testRepliesThatComeLate();
  testALookOnALinkOfItsOwn();
  testALookOnALinkThatDoesNotStart();
  testALookOnTheManagersLink();
  testWaitingForAPollThatAnswers();
  testThePollAfterATurn();
  testEveryPassOfAWalk();
#else
  testWithoutProgramming();
#endif

  if (gFailures != 0) {
    fprintf(stderr, "sunsaver_port: %ld of %ld checks FAILED\n", gFailures, gChecks);
    return 1;
  }
  if (!gWalkCounts.empty()) {
    printf("sunsaver_port: the walk: %s\n", gWalkCounts.c_str());
  }
  printf("sunsaver_port: all %ld checks passed (programming %s; longest request %.3f s)\n", gChecks,
         TANKALARM_SUNSAVER_PROGRAMMING ? "built in" : "not built", (double)gLongestRequestUs / 1e6);
  return 0;
}
