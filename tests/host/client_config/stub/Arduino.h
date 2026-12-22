// The little of Arduino.h that the client's config code and TankAlarm_Platform.h use, for the
// host test: F(), a Serial that keeps what is printed, min(), max() and constrain() as the
// Arduino core has them, and strlcpy(). The client_readings suite uses it too.
#ifndef CLIENT_CONFIG_TEST_ARDUINO_H
#define CLIENT_CONFIG_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

// Print prints a char as a character and every other integer as a number.
struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(char c) { printed += c; }
  void print(unsigned char value) { printed += std::to_string((unsigned)value); }
  void print(int value) { printed += std::to_string(value); }
  void print(unsigned int value) { printed += std::to_string(value); }
  void print(long value) { printed += std::to_string(value); }
  void print(unsigned long value) { printed += std::to_string(value); }
  void print(double value, int digits = 2) {
    char text[64];
    snprintf(text, sizeof(text), "%.*f", digits, value);
    printed += text;
  }
  void println() { printed += '\n'; }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
};

static HostSerial Serial;

// As ArduinoCore-API's Common.h has them.
template <class T, class L>
auto min(const T &a, const L &b) -> decltype((b < a) ? b : a) {
  return (b < a) ? b : a;
}
template <class T, class L>
auto max(const T &a, const L &b) -> decltype((b < a) ? b : a) {
  return (a < b) ? b : a;
}
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))

// strlcpy() is in newlib and in some C libraries of a PC, not in all: the test brings its own.
// (Where the C library has it as a macro, that one is put aside first.)
static inline size_t host_strlcpy(char *to, const char *from, size_t size) {
  const size_t length = strlen(from);
  if (size > 0) {
    const size_t copied = length < size - 1 ? length : size - 1;
    memcpy(to, from, copied);
    to[copied] = '\0';
  }
  return length;
}
#undef strlcpy
#define strlcpy host_strlcpy

#endif
