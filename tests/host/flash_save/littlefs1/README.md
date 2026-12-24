# LittleFS version 1, for the flash_save host tests

These four source files are LittleFS version 1 (on-disk version 1.1, library version 1.7) as Mbed OS 6.17.0 ships it in `storage/filesystem/littlefs/littlefs/`. It is the code behind `mbed::LittleFileSystem`, the file system of the Opta's flash in the TankAlarm sketches. The files are unchanged, so that the tests in the folder above run the same code as the firmware.

They are used by the host tests only. The firmware does not build them: it links the copy in the Arduino core.

- Origin: https://github.com/ARMmbed/mbed-os, tag `mbed-os-6.17.0`
- License: BSD-3-Clause, see `LICENSE.md`. Copyright (c) 2017, Arm Limited.

| File | SHA-256 |
|---|---|
| `lfs.c` | `c203d128553f892c645ae61572c6af622e95254e1a256ea6d729db24352b2e1d` |
| `lfs.h` | `e1f66fc1710f7c2833420bc7db0935e3db8e0ebe1aa1bc32c118e418002064bc` |
| `lfs_util.c` | `f34eedaf2c3e6fb2984c25aa3f7216ccf08618e0a2f0905a0149031e5a62d35a` |
| `lfs_util.h` | `fbc0fb20ab6c628030af59a944a6f014d280d3d451b971ea3d9085fb59b0ed88` |

To update, replace the files with those of the Mbed OS version the Arduino core for the Opta is built from, and correct this table.
