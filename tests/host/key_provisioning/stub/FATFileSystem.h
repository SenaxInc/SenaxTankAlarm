// The FAT file system of the update partition: a folder of the PC.
#ifndef KEY_PROVISIONING_TEST_FAT_H
#define KEY_PROVISIONING_TEST_FAT_H

#include "MBRBlockDevice.h"

namespace mbed {

class FATFileSystem {
public:
  explicit FATFileSystem(const char *) {}
  int mount(MBRBlockDevice *device);
  int unmount();
  int reformat(MBRBlockDevice *device);
};

}  // namespace mbed

#endif
