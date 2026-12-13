// The little of Arduino.h that the lifted code of the config_start host suite uses: F(), a Serial
// that keeps what is printed, a delay() that keeps how long each wait was, and a millis() that the
// test sets.
#ifndef CONFIG_START_TEST_ARDUINO_H
#define CONFIG_START_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>
#include <vector>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void println(const char *text) {
    print(text);
    printed += '\n';
  }
  void println(const __FlashStringHelper *text) {
    print(text);
    printed += '\n';
  }
  void print(unsigned long value) { printed += std::to_string(value); }
  void println(unsigned long value) {
    print(value);
    printed += '\n';
  }
};

static HostSerial Serial;

// The waits that were asked for, in milliseconds. None of them takes any time here.
static std::vector<unsigned long> hostDelays;
static inline void delay(unsigned long ms) { hostDelays.push_back(ms); }

// The time, in milliseconds: it stands still unless the test moves it.
static unsigned long hostMillis = 0;
static inline unsigned long millis() { return hostMillis; }

#endif
