// The little of Arduino.h that the server's handling of a client's power notes uses, for the
// client_power host suite: F(), strlcpy() and a Serial that keeps what is printed.
#ifndef CLIENT_POWER_TEST_ARDUINO_H
#define CLIENT_POWER_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <string>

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
};

static HostSerial Serial;

// As newlib's, which the Opta has and an older glibc has not: under another name, so that a libc
// that declares it is not in the way.
static size_t hostStrlcpy(char *to, const char *from, size_t size) {
  const size_t length = strlen(from);
  if (size > 0) {
    const size_t copied = length < size ? length : size - 1;
    memcpy(to, from, copied);
    to[copied] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

#endif
