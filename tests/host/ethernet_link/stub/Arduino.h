// The little of Arduino.h that the server's Ethernet start and link watch use, for the
// ethernet_link host suite: F(), a Serial that keeps what is printed, IPAddress, and the time.
// The time is the test's: hostMillis is what millis() answers (it starts at 0 with each start of
// the server and wraps like the Opta's), and passTime(), which the test defines, moves it on.
#ifndef ETHERNET_LINK_TEST_ARDUINO_H
#define ETHERNET_LINK_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#include <string>

typedef uint8_t byte;

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

#define HEX 16

class IPAddress {
 public:
  IPAddress() : octets{0, 0, 0, 0} {}
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : octets{a, b, c, d} {}
  bool operator==(const IPAddress &other) const {
    return octets[0] == other.octets[0] && octets[1] == other.octets[1] &&
           octets[2] == other.octets[2] && octets[3] == other.octets[3];
  }
  std::string text() const {
    return std::to_string(octets[0]) + "." + std::to_string(octets[1]) + "." +
           std::to_string(octets[2]) + "." + std::to_string(octets[3]);
  }

 private:
  uint8_t octets[4];
};

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
  void print(int number) { printed += std::to_string(number); }
  void print(unsigned int number) { printed += std::to_string(number); }
  void print(unsigned long number) { printed += std::to_string(number); }
  void print(unsigned char number) { printed += std::to_string(static_cast<unsigned>(number)); }
  void print(unsigned char number, int base) {
    static const char digits[] = "0123456789ABCDEF";
    if (base != HEX) {
      print(number);
      return;
    }
    if (number >= 16) printed += digits[number >> 4];
    printed += digits[number & 15];
  }
  void print(const IPAddress &address) { printed += address.text(); }
  template <typename T>
  void println(const T &value) {
    print(value);
    printed += '\n';
  }
  void println() { printed += '\n'; }
  void flush() { ++flushes; }
  int flushes = 0;
};

static HostSerial Serial;

// The time since the server's start, in milliseconds, as the Opta counts it: in 32 bits, which
// is what its "unsigned long" has. (The test gives the lifted code that 32-bit "long" as well.)
static uint32_t hostMillis = 0;
static inline uint32_t millis() { return hostMillis; }

// Time passes: the test's clock, its network and its watchdog move on (ethernet_link_test.cpp).
static void passTime(unsigned long ms);
static inline void delay(unsigned long ms) { passTime(ms); }

#endif
