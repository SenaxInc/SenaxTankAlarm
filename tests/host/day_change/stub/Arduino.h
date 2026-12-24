// The little of Arduino.h that the code the day_change host suite lifts out of the server sketch
// uses: F(), a Serial that keeps what is printed, and millis().
#ifndef DAY_CHANGE_TEST_ARDUINO_H
#define DAY_CHANGE_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(int value) { printed += std::to_string(value); }
  void println() { printed += '\n'; }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
};

static HostSerial Serial;

// The time since the start, in milliseconds: it stands still unless the test moves it.
static unsigned long hostMillis = 0;
static inline unsigned long millis() { return hostMillis; }

#endif
