// The little of Arduino.h that TankAlarm_Platform.h, TankAlarm_StoredFile.h and the sketch lines
// lifted for solar_state_sketch_test.cpp use: F(), millis() on a clock the test moves, a delay()
// that moves that clock, and a Serial that keeps what is printed.
#ifndef SOLAR_STATE_TEST_ARDUINO_H
#define SOLAR_STATE_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += (text != nullptr) ? text : "(null)"; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(int value) { printed += std::to_string(value); }
  void print(unsigned int value) { printed += std::to_string(value); }
  void print(long value) { printed += std::to_string(value); }
  void print(unsigned long value) { printed += std::to_string(value); }
  void print(double value, int digits = 2) {
    char text[48];
    snprintf(text, sizeof(text), "%.*f", digits, value);
    printed += text;
  }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
  void println(double value, int digits) {
    print(value, digits);
    printed += '\n';
  }
};

static HostSerial Serial;

// Milliseconds since the client started. The board's counter is 32 bits wide and the PC's
// unsigned long is not, so the tests keep it far below the 49.7 days at which the board's wraps.
static unsigned long gHostMillis = 0;
static inline unsigned long millis() { return gHostMillis; }
// Only TankAlarm_StoredFile.h's mount helper waits, and no test here mounts anything.
static inline void delay(unsigned long ms) { gHostMillis += ms; }

#endif
