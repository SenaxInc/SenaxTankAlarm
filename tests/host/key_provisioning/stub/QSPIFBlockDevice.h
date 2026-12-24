// The QSPI flash chip: only whether its calls work.
#ifndef KEY_PROVISIONING_TEST_QSPIF_H
#define KEY_PROVISIONING_TEST_QSPIF_H

#include <stdint.h>

enum { QSPI_SO0, QSPI_SO1, QSPI_SO2, QSPI_SO3, QSPI_SCK, QSPI_CS, QSPIF_POLARITY_MODE_1 };

class QSPIFBlockDevice {
public:
  QSPIFBlockDevice(int, int, int, int, int, int, int, int) {}
  int init();
  int erase(uint64_t addr, uint64_t size);
  uint64_t get_erase_size() const { return 4096; }
};

#endif
