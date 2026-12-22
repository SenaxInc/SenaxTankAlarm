// The little of Arduino.h that TankAlarm_DFU.h uses: F(), a Serial that keeps what is printed, and
// the clock, which the test moves.
#ifndef OTA_STAGING_TEST_ARDUINO_H
#define OTA_STAGING_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))
#define HEX 16

struct SerialPort {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(long value) { printed += std::to_string(value); }
  void print(int value) { printed += std::to_string(value); }
  void print(unsigned int value) { printed += std::to_string(value); }
  void print(unsigned int value, int base) {
    char text[16];
    snprintf(text, sizeof(text), base == HEX ? "%X" : "%u", value);
    printed += text;
  }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
  void println(unsigned int value, int base) {
    print(value, base);
    printed += '\n';
  }
  void flush() {}
};
extern SerialPort Serial;

unsigned long millis();
void delay(unsigned long ms);

// The restart of the board: the test stands in for it.
void NVIC_SystemReset();

// strlcpy() is not in every PC's C library.
inline size_t hostStrlcpy(char *dst, const char *src, size_t size) {
  const size_t length = strlen(src);
  if (size > 0) {
    const size_t copied = (length < size - 1) ? length : size - 1;
    memcpy(dst, src, copied);
    dst[copied] = '\0';
  }
  return length;
}
#define strlcpy hostStrlcpy

#endif
