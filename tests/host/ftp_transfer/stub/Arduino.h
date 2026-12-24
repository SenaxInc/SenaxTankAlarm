// The little of Arduino.h that the code the ftp_transfer host suite lifts out of the server
// sketch uses: F(), a Serial that keeps what is printed, String, IPAddress, and the clock, which
// the test moves (ftp_transfer_test.cpp).
#ifndef FTP_TRANSFER_TEST_ARDUINO_H
#define FTP_TRANSFER_TEST_ARDUINO_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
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
  void flush() {}
};

static HostSerial Serial;

// As much of Arduino's String as the client config restore and the contacts' copy in memory use.
// The iterators and write() are for ArduinoJson, which then reads and writes it as any text.
class String {
 public:
  typedef std::string::const_iterator const_iterator;
  String() {}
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
  void reserve(size_t bytes) { text_.reserve(bytes); }
  String &operator+=(const char *more) {
    text_ += more;
    return *this;
  }
  String &operator+=(char more) {
    text_ += more;
    return *this;
  }
  size_t length() const { return text_.size(); }
  const char *c_str() const { return text_.c_str(); }

 private:
  std::string text_;
};

struct IPAddress {
  uint8_t part[4];
  IPAddress() : part{0, 0, 0, 0} {}
  IPAddress(int a, int b, int c, int d) : part{(uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d} {}
};

// The time in milliseconds, and a wait. Both are the test's: nothing sleeps.
unsigned long millis();
void delay(unsigned long ms);

#endif
