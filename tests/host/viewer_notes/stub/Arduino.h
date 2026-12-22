// The little of Arduino.h that the code the viewer_notes host suite lifts out of the viewer's and
// the server's sketch uses: String and F(), which are the board's own (ARDUINO_STRING_H, see the
// Makefile), a Serial that keeps what is printed, and the clock, which the test moves.
#ifndef VIEWER_NOTES_TEST_ARDUINO_H
#define VIEWER_NOTES_TEST_ARDUINO_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <string>

#include ARDUINO_STRING_H

struct HostPrint {
  std::string printed;
  void print(const char *text) { printed += text ? text : "(null)"; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(char c) { printed += c; }
  void print(int value) { printed += std::to_string(value); }
  void print(unsigned int value) { printed += std::to_string(value); }
  void print(long value) { printed += std::to_string(value); }
  void print(unsigned long value) { printed += std::to_string(value); }
  void print(unsigned char value) { printed += std::to_string((unsigned)value); }
  void print(double value, int digits) {
    char text[400];
    snprintf(text, sizeof(text), "%.*f", digits, value);
    printed += text;
  }
  void println() { printed += '\n'; }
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

static HostPrint Serial;

unsigned long millis();

#endif
