// The little of Arduino.h that the client's Notecard intervals and service window use, for the
// notecard_sync host suite: F() and a Serial that keeps what is printed.
#ifndef NOTECARD_SYNC_TEST_ARDUINO_H
#define NOTECARD_SYNC_TEST_ARDUINO_H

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
  void print(unsigned int number) { printed += std::to_string(number); }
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

#endif
