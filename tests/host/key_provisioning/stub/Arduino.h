// The little of Arduino.h that the provisioning sketch uses. What it prints is
// collected in Serial.text; what a person types is taken from Serial.typed.
#ifndef KEY_PROVISIONING_TEST_ARDUINO_H
#define KEY_PROVISIONING_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>

class String {
public:
  String(const char *text) : text_(text) {}
  String(int number) : text_(std::to_string(number)) {}
  String(const uint8_t *text, size_t length)
      : text_(reinterpret_cast<const char *>(text), length) {}
  bool equals(const char *other) const { return text_ == other; }
  const std::string &text() const { return text_; }

private:
  std::string text_;
};

inline String operator+(const char *left, const String &right) {
  return String((left + right.text()).c_str());
}
inline String operator+(const String &left, const char *right) {
  return String((left.text() + right).c_str());
}

struct SerialPort {
  std::string text;
  std::string typed;

  void begin(unsigned long) {}
  explicit operator bool() const { return true; }
  int available() { return static_cast<int>(typed.size()); }
  int read() {
    char first = typed.at(0);
    typed.erase(0, 1);
    return first;
  }
  void print(const char *part) { text += part; }
  void print(long number) { text += std::to_string(number); }
  void println() { text += "\n"; }
  void println(const char *line) { text += line; text += "\n"; }
  void println(const String &line) { text += line.text(); text += "\n"; }
  void println(long number) { print(number); text += "\n"; }
};
extern SerialPort Serial;

void delay(unsigned long ms);

#endif
