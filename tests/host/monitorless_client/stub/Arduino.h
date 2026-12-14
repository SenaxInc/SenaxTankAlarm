// The little of Arduino.h that the code the monitorless_client host suite lifts out of the
// server sketch uses: F(), HEX, a Serial that keeps what is printed, and millis(); with
// isalnum() and strcasecmp(), which the Arduino core brings with it.
#ifndef MONITORLESS_CLIENT_TEST_ARDUINO_H
#define MONITORLESS_CLIENT_TEST_ARDUINO_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

#define HEX 16

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(char c) { printed += c; }
  void print(int value) { printed += std::to_string(value); }
  void print(unsigned int value) { printed += std::to_string(value); }
  void print(long value) { printed += std::to_string(value); }
  void print(unsigned long value) { printed += std::to_string(value); }
  void print(unsigned char value, int base) {
    char text[8];
    snprintf(text, sizeof(text), base == HEX ? "%X" : "%u", (unsigned)value);
    printed += text;
  }
  void write(uint8_t c) { printed += (char)c; }
  void println() { printed += '\n'; }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
};

static HostSerial Serial;

// The time, in milliseconds: it stands still unless the test moves it.
static unsigned long hostMillis = 0;
static inline unsigned long millis() { return hostMillis; }

#endif
