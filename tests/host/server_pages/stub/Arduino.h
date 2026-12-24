// The little of Arduino.h that the code the server_pages host suite lifts out of the server
// sketch uses: F(), String and max().
#ifndef SERVER_PAGES_TEST_ARDUINO_H
#define SERVER_PAGES_TEST_ARDUINO_H

#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

class String {
 public:
  String() {}
  String(const char *text) : text_(text) {}
  String(const __FlashStringHelper *text) : text_(reinterpret_cast<const char *>(text)) {}
  String(double value, unsigned char decimals) {
    char out[64];
    snprintf(out, sizeof(out), "%.*f", decimals, value);
    text_ = out;
  }
  // For deserializeJson(), which reads a request's body
  typedef std::string::const_iterator const_iterator;
  const_iterator begin() const { return text_.begin(); }
  const_iterator end() const { return text_.end(); }
  const char *c_str() const { return text_.c_str(); }
  unsigned int length() const { return (unsigned int)text_.length(); }
  void reserve(unsigned int size) { text_.reserve(size); }
  void toLowerCase() {
    for (char &c : text_) c = (char)tolower((unsigned char)c);
  }
  long toInt() const { return atol(text_.c_str()); }
  double toDouble() const { return atof(text_.c_str()); }
  bool operator==(const char *other) const { return text_ == other; }
  String &operator+=(const String &other) { text_ += other.text_; return *this; }
  String &operator+=(char c) { text_ += c; return *this; }
  // For serializeJson(), which writes an answer
  size_t write(uint8_t c) { text_ += (char)c; return 1; }
  size_t write(const uint8_t *data, size_t length) {
    text_.append(reinterpret_cast<const char *>(data), length);
    return length;
  }

 private:
  std::string text_;
};

template <typename T>
static inline T max(T a, T b) { return (a < b) ? b : a; }
static inline int min(int a, int b) { return (a < b) ? a : b; }

#endif
