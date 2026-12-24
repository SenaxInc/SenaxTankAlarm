// The little of Arduino.h that the client's USER button and firmware update checks use, for the
// update_watch host suite: F(), a Serial that keeps what is printed, the button's pin (BTN_USER,
// read as the test holds it down or lets it go) and the time (hostMillis, which the test moves on).
#ifndef UPDATE_WATCH_TEST_ARDUINO_H
#define UPDATE_WATCH_TEST_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#include <string>

class __FlashStringHelper;
#define F(text) (reinterpret_cast<const __FlashStringHelper *>(text))

struct HostSerial {
  std::string printed;
  void print(const char *text) { printed += text; }
  void print(const __FlashStringHelper *text) { printed += reinterpret_cast<const char *>(text); }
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

// The time since the start, in milliseconds, with the Opta's 32 bits (its unsigned long), so that
// it starts over after 49.7 days as the client's does. The test moves it on.
static uint32_t hostMillis = 0;
static inline uint32_t millis() { return hostMillis; }

// The Opta's front-panel USER button: active LOW, with the pin's pullup.
#define BTN_USER 100
#define LOW 0
#define HIGH 1
#define INPUT_PULLUP 2
static bool hostButtonDown = false;  // the test holds the button down
static int hostButtonMode = -1;      // what pinMode() set the button's pin to
static inline void pinMode(int pin, int mode) {
  if (pin == BTN_USER) hostButtonMode = mode;
}
static inline int digitalRead(int pin) { return (pin == BTN_USER && hostButtonDown) ? LOW : HIGH; }

#endif
