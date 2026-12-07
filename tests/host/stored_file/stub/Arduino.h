// The little of Arduino.h that TankAlarm_Platform.h and TankAlarm_StoredFile.h use, for the host
// tests: F(), a Serial that keeps what is printed, and a delay() that only counts.
#ifndef STORED_FILE_TEST_ARDUINO_H
#define STORED_FILE_TEST_ARDUINO_H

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
  void print(int value) { printed += std::to_string(value); }
  void println(const char *text) {
    print(text);
    printed += '\n';
  }
  void println(const __FlashStringHelper *text) {
    print(text);
    printed += '\n';
  }
  void println(int value) {
    print(value);
    printed += '\n';
  }
};

static HostSerial Serial;

// Every wait the code under test asked for, in milliseconds. No time passes.
static std::vector<unsigned long> gDelays;
static inline void delay(unsigned long ms) { gDelays.push_back(ms); }

#endif
