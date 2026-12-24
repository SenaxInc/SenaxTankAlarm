// The little of Arduino.h that the client's watchdog start and safeSleep() use, for the
// notecard_kick host suite: F() and a Serial that keeps what is printed. The time is the test's
// (hostMillis), which it moves on as time passes in the client.
#ifndef NOTECARD_KICK_TEST_ARDUINO_H
#define NOTECARD_KICK_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(int number) { printed += std::to_string(number); }
  void print(unsigned long number) { printed += std::to_string(number); }
  void println(const char *text) {
    print(text);
    printed += '\n';
  }
  void println(const __FlashStringHelper *text) {
    print(text);
    printed += '\n';
  }
};

static HostSerial Serial;

// The time since the start, in milliseconds. The test moves it on.
static unsigned long hostMillis = 0;
static inline unsigned long millis() { return hostMillis; }

#endif
