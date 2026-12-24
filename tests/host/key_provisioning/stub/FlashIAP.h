// The internal flash of the Opta as far as the provisioning sketch uses it. The
// flash itself is real memory at the real address (see flashMemory() in the
// test), so that the sketch can read its keys back as it does on the board.
#ifndef KEY_PROVISIONING_TEST_FLASHIAP_H
#define KEY_PROVISIONING_TEST_FLASHIAP_H

#include <stdint.h>

namespace mbed {

class FlashIAP {
public:
  int init();
  int deinit();
  int program(const void *buffer, uint32_t addr, uint32_t size);
};

}  // namespace mbed

#endif
