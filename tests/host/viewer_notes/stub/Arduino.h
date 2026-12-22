// The little of Arduino.h that the code the viewer_notes host suite lifts out of the viewer's and
// the server's sketch uses: F(), a Serial that keeps what is printed, String, and the clock, which
// the test moves.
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

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))
#define strlen_P strlen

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
  void println() { printed += '\n'; }
  template <typename T>
  void println(T value) {
    print(value);
    printed += '\n';
  }
};

static HostPrint Serial;

// As much of Arduino's String as the contacts use. The iterators and write() are for ArduinoJson,
// which then reads and writes it as any text.
class String {
 public:
  typedef std::string::const_iterator const_iterator;
  String() {}
  String(const char *text) : text_(text) {}
  String(const __FlashStringHelper *text) : text_(reinterpret_cast<const char *>(text)) {}
  const_iterator begin() const { return text_.begin(); }
  const_iterator end() const { return text_.end(); }
  size_t write(uint8_t c) {
    text_ += (char)c;
    return 1;
  }
  size_t write(const uint8_t *data, size_t length) {
    text_.append((const char *)data, length);
    return length;
  }
  String &operator+=(const char *more) {
    text_ += more;
    return *this;
  }
  String &operator+=(char more) {
    text_ += more;
    return *this;
  }
  bool operator!=(const String &other) const { return text_ != other.text_; }
  size_t length() const { return text_.size(); }
  const char *c_str() const { return text_.c_str(); }

 private:
  std::string text_;
};

unsigned long millis();

#endif
