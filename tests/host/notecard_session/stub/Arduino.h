// The little of Arduino.h that the sketches' serviceNotecardSession() uses, for the
// notecard_session host suite: a Serial that keeps what is printed.
#ifndef NOTECARD_SESSION_TEST_ARDUINO_H
#define NOTECARD_SESSION_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#include <string>

struct HostSerial {
  std::string printed;
  void println(const char *text) {
    printed += text;
    printed += '\n';
  }
};

static HostSerial Serial;

#endif
