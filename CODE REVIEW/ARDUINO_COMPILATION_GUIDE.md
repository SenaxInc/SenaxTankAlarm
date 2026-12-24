# Arduino Compilation Guide

How to compile the TankAlarm sketches, and what the usual compile errors mean.

- **To install finished firmware** you do not need this: see the [Firmware Update Guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md).
- **To build firmware for a device** also read [Part 3 of that guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself): it covers the version number, the signed build and the Product UID.

---

## What You Need

| | Client | Server | Viewer |
|---|---|---|---|
| Board package **Arduino Mbed OS Opta Boards** (`arduino:mbed_opta`) | yes | yes | yes |
| `TankAlarm-112025-Common`, from this repository | yes | yes | yes |
| ArduinoJson 7 | yes | yes | yes |
| Blues Wireless Notecard | yes | yes | yes |
| ArduinoRS485 and ArduinoModbus | yes | yes | yes |
| Arduino_Opta_Blueprint | yes | | |
| [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA) | | yes | |

Ethernet, LittleFS, FAT, MCUboot and Wire come with the board package. The "Ethernet" of the Library Manager is for other boards.

The Server and the Viewer need the two Modbus libraries only because the Common library holds the Client's solar charger code.

---

## With the Arduino CLI

This works for all three sketches, and it is the only way for the Client: the Client needs a build flag, `-DTANKALARM_DFU_MCUBOOT`, for which the IDE has no field. The commands are in the [workflows README](../.github/workflows/README.md#compile-on-your-own-computer). They are the ones that GitHub runs for every pull request.

## With the Arduino IDE

For the Server, the Viewer and the test sketches:

1. **Tools → Board → Boards Manager:** install *Arduino Mbed OS Opta Boards*, then choose **Arduino Opta**.
2. **Sketch → Include Library → Manage Libraries:** install the libraries of the table.
3. **Sketch → Include Library → Add .ZIP Library:** add `TankAlarm-112025-Common.zip` from the root of this repository. For the Server also add the `.zip` from the [FTPSclientOPTA releases](https://github.com/dorkmo/FTPSclientOPTA/releases). After a change in `TankAlarm-112025-Common/`, add the new `.zip` again: the IDE compiles its own copy.
4. **Tools → Flash split:** *2MB M7*. **Tools → Target core:** *Main Core*. **Tools → Security setting:** *None*.

A board that was prepared as a Client for updates over the air starts signed programs only. To run a test sketch on such a board, choose **Security setting:** *Signature + Encryption*.

---

## Config Headers

`ClientConfig.h`, `ServerConfig.h` and `ViewerConfig.h` are not in the repository. Without them a sketch compiles, but has no Product UID. Copy the `.example` file beside the sketch, and see the [Config Files Guide](../Tutorials/Tutorials-112025/CONFIG_FILES_GUIDE.md).

---

## Usual Errors

| Message | What to do |
|---|---|
| `TankAlarm_Common.h: No such file or directory` | Give `--library TankAlarm-112025-Common`, or add the `.zip` in the IDE |
| `FtpsClient.h: No such file or directory` | The Server needs the FTPSclientOPTA library |
| `OptaBlue.h: No such file or directory` | Install *Arduino_Opta_Blueprint* |
| `ArduinoModbus.h: No such file or directory` | Install *ArduinoModbus* and *ArduinoRS485*, also for the Server and the Viewer |
| `Notecard.h: No such file or directory` | Install *Blues Wireless Notecard* |
| `#error "TANKALARM_DFU_MCUBOOT is required for the Client build …` | Compile the Client with the build flag. In `ClientConfig.h` it comes too late. For a test over USB only, `-DTANKALARM_ALLOW_NON_MCUBOOT_BUILD` skips the check |
| `'JsonDocument' was not declared` or `does not name a type` | ArduinoJson 6 is installed. The code needs version 7 |
| `redefinition of 'void setup()'` | A second `.ino` file lies in the sketch's folder. The compiler joins all of them |
| It compiles, but the board does not start it | A Client with keys starts signed builds only: [After a USB flash the Client only shows up as a DFU device](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md#after-a-usb-flash-the-client-only-shows-up-as-a-dfu-device) |

---

## Size

The board package allows a program of 1,966,080 bytes. Version 2.3.1 uses 1,166,528 for the Server, 413,096 for the Client (544,445 signed) and 337,248 for the Viewer.

The pages of the Server and the Viewer are texts inside the sketches. After a change to one, run the page check: `python3 TankAlarm-112025-Server-BluesOpta/check_web_pages.py`.

---

## When GitHub Finds an Error That You Do Not

GitHub installs the newest board package and the newest libraries at every run. Compare the versions in its log with yours, and update yours.
