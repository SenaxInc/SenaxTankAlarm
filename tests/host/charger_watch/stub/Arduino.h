// The little of Arduino.h that TankAlarm_Solar.cpp and the client's charger functions use, for the
// charger_watch host suite: F(), a Serial that keeps what is printed, and the time, which is the
// test's (hostMillis): it passes in delay() and on the wire (sunsaver_wire.h), and as the test
// moves it on.
#ifndef CHARGER_WATCH_TEST_ARDUINO_H
#define CHARGER_WATCH_TEST_ARDUINO_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <type_traits>

#define F(text) (text)

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  template <typename T, typename = typename std::enable_if<std::is_arithmetic<T>::value>::type>
  void print(T number) { printed += std::to_string(number); }
  void print(double number, int digits) {
    char text[40];
    snprintf(text, sizeof(text), "%.*f", digits, number);
    printed += text;
  }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
  void println(double number, int digits) {
    print(number, digits);
    printed += '\n';
  }
};
static HostSerial Serial;

static uint32_t hostMillis = 0;
static inline unsigned long millis() { return hostMillis; }
// The microseconds go with them, and the test says where in its millisecond the time is.
static uint32_t hostMicrosIn = 0;
static inline unsigned long micros() { return (uint32_t)(hostMillis * 1000UL + hostMicrosIn); }
static inline void delay(unsigned long ms) { hostMillis += (uint32_t)ms; }

// newlib's strlcpy(), which not every PC's C library has.
static inline size_t hostStrlcpy(char *to, const char *from, size_t size) {
  const size_t length = strlen(from);
  if (size > 0) {
    const size_t copied = length < size - 1 ? length : size - 1;
    memcpy(to, from, copied);
    to[copied] = '\0';
  }
  return length;
}
#undef strlcpy
#define strlcpy hostStrlcpy

#endif
