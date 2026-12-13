// Stands in for the Opta's mbed.h in the sunsaver_port host tests: the watchdog, which counts how
// often it is fed and tells the test program each time (hostWatchdogFed()), and the names
// TankAlarm_Platform.h brings into the global namespace.
#ifndef SUNSAVER_PORT_TEST_MBED_H
#define SUNSAVER_PORT_TEST_MBED_H

#include <stdint.h>

void hostWatchdogFed();

namespace mbed {

class Watchdog {
 public:
  static Watchdog &get_instance() {
    static Watchdog instance;
    return instance;
  }
  bool start(uint32_t timeoutMs) {
    timeout = timeoutMs;
    running = true;
    return true;
  }
  void kick() {
    ++kicks;
    hostWatchdogFed();
  }
  uint32_t get_timeout() const { return timeout; }

  long kicks = 0;  // how often the watchdog was fed
  uint32_t timeout = 0;
  bool running = false;
};

class LittleFileSystem;
class BlockDevice;

}  // namespace mbed

#endif
