// The partition table: only which partitions were made, and whether that works.
#ifndef KEY_PROVISIONING_TEST_MBR_H
#define KEY_PROVISIONING_TEST_MBR_H

#include <stdint.h>

#include "QSPIFBlockDevice.h"

namespace mbed {

class MBRBlockDevice {
public:
  MBRBlockDevice(QSPIFBlockDevice *, int part) : part_(part) {}
  static int partition(QSPIFBlockDevice *, int part, uint8_t type, uint64_t start, uint64_t stop);
  int part() const { return part_; }

private:
  int part_;
};

}  // namespace mbed

#endif
