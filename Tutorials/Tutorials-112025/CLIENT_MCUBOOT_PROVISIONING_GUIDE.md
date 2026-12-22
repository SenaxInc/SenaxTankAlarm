# TankAlarm Client MCUboot Provisioning Guide

**One-Time USB Setup to Enable Over-The-Air Updates on Field Clients**

---

## Introduction

The TankAlarm 112025 Client uses the Arduino Opta's **MCUboot** bootloader for over-the-air (OTA) firmware updates that check the new image and go back to the old one if it does not start. Before a Client can receive OTA updates in the field, it must be prepared **once over USB**. This guide walks you through that one-time provisioning process: installing the MCUboot bootloader, loading the signing/encryption keys, partitioning the QSPI flash, and flashing the first signed application.

Because Clients are the only remotely located devices in the system, getting this provisioning right is what makes truck-free firmware updates possible for the rest of the device's service life.

### What You'll Do

- Install the MCUboot-capable bootloader on the Opta's M7 core
- Load the default signing + encryption keys and build the QSPI partition layout
- Flash the first **signed** Client application
- Validate the device with a bench-test matrix before field deployment

### Required Materials

**Hardware:**
- [Arduino Opta](https://docs.arduino.cc/hardware/opta) with Blues Wireless for Opta (the RS485 or WiFi model if the Client also reads a SunSaver charge controller: the Lite has no RS-485 port)
- USB-C cable for programming
- A workstation running the Arduino IDE and this repository

**Software:**
- Arduino IDE 2.0+ with the **Arduino Mbed OS Opta** core installed (`arduino:mbed_opta`)
- [Arduino CLI](https://arduino.github.io/arduino-cli/latest/installation/) for Step 3 (the commands below expect `arduino-cli.exe` in the repository's root folder. If it is on your path instead, write `arduino-cli` in place of `& ".\arduino-cli.exe"`)
- This repository checked out locally (provides the sketches)

### Suggested Reading

Before starting, familiarize yourself with these companion documents:

- [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md) — How OTA delivery works through Notehub
- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md) — Full Client hardware setup
- [MCUboot Bootloader Options](../../CODE%20REVIEW/MCUBOOT_BOOTLOADER_OPTIONS.md) — Bootloader decision background
- [MCUboot QSPI Storage Conflict](../../CODE%20REVIEW/MCUBOOT_QSPI_STORAGE_CONFLICT_06102026.md) — Why the partition layout matters

---

## How It Works

### The Provisioning Flow

```mermaid
flowchart LR
    A[Step 1: Bootloader Update] --> B[Step 2: Keys & Partitions]
    B --> C[Step 3: Signed App Flash]
    C --> D[Bench Test ✓]
    D --> E[Field Ready]
```

Provisioning is a **one-time, per-device** procedure performed over USB. Once complete, the device only ever receives new firmware as signed OTA packages.

### The QSPI Partition Layout

The Opta's 16 MB QSPI external flash is divided into an MBR (Master Boot Record) partition table. MCUboot and the TankAlarm updater both depend on this layout:

| Partition | Purpose | Size |
|-----------|---------|------|
| 1 | WiFi firmware/certs (unused by TankAlarm) | 1 MB |
| **2** | **MCUboot OTA staging** (`update.bin` + `scratch.bin`) | 5 MB |
| 3 | Provisioning KVStore (unused by TankAlarm) | 1 MB |
| **4** | **Application config store** (LittleFS) | 7 MB |

> 🛑 **Critical architecture rule:** The Client firmware stores its configuration on **Partition 4 only**. It must **never** mount or reformat the entire raw QSPI device (`get_default_instance()`) — doing so destroys the MBR and the Partition 2 OTA staging area, which blocks OTA updates until the device is provisioned again on site. The Client firmware keeps to this boundary by itself.

### Security Posture

The keys loaded during provisioning are the **public Arduino default keys**. They provide MCUboot's mechanical benefits — image-integrity checks, atomic A/B swap, and automatic rollback — but **not** firmware authenticity. This is an accepted, documented trade-off for this product; do not treat these signatures as a security control.

---

## Step 1: Install the MCUboot Bootloader

A factory Opta ships with the legacy `Arduino loader` bootloader, which cannot perform OTA swaps. You must replace it with the `MCUboot Arduino` bootloader.

1. Open the Arduino IDE.
2. Select **File ▸ Examples ▸ STM32H747_System ▸ STM32H747_manageBootloader**.
3. Choose **Tools ▸ Board → Arduino Opta** and select the device's serial port. Confirm you are targeting the **M7 core** (the sketch refuses to run on M4).
4. Upload the sketch.
5. Open the Serial Monitor at **115200 baud**.
6. When prompted, **press `Y`** to confirm.

   > ℹ️ **Expected "downgrade" wording:** On a fresh device the current bootloader version reads as uninitialized (`255`), so the tool frames the operation as a *"downgrade to v25"*. This is normal — the bundled image is the correct `MCUboot Arduino` loader. Press `Y`.

7. Wait for the write to finish:
   ```text
   Bootloader update complete. It's now safe to reboot or disconnect your board.
   ```

   > ⚠️ **Do not disconnect power or USB during this write.** This is the only step with brick risk if interrupted.

8. **Verify:** Upload **File ▸ Examples ▸ STM32H747_System ▸ STM32H747_getBootloaderInfo**, open the Serial Monitor at 115200, and confirm:
   - Identifier reads **`MCUboot Arduino`** (not `Arduino loader`)
   - Version is **`25`** (or greater than `24`)

---

## Step 2: Load Keys and Build the Partitions

This step loads the signing/encryption keys and creates the full QSPI partition layout, including the Partition 2 OTA staging files.

1. Open the provisioning sketch: [TankAlarm-112025-KeyProvisioning.ino](../../TankAlarm-112025-KeyProvisioning/TankAlarm-112025-KeyProvisioning.ino).
2. Select the board (`arduino:mbed_opta:opta`) and the device's serial port, then upload.
3. Open the Serial Monitor at **115200 baud** (opening it asserts DTR and boots the sketch).
4. When prompted, **press `Y`**:
   ```text
   Do you want to proceed and load the default keys? Y/[n]
   ```
5. Watch for a clean run with **no errors**:
   ```text
   Creating MBR partition table (p1 WiFi, p2 OTA, p3 KVStore, p4 user)...
   MBR partition table created.
   FAT Partition MBR2 reformatted successfully.
   Allocating scratch file ... (Flashed 100%)
   Allocating update file (1.92 MB) ... (Flashed 100%)
   MCUboot QSPI Data ready.

   Encryption key: written, and read back right.
   Signing key: written, and read back right.
   ================ PROVISIONING SUMMARY ================
     QSPI OTA partition (p2) ready:  yes
     update.bin (0x1E0000) allocated: yes
     scratch.bin (0x20000) allocated: yes
     MCUboot keys in place:          yes
     RESULT: System provisioned for MCUboot OTA.
   ======================================================
   System provisioned. It's now safe to reboot or disconnect your board.
   ```

   > ⚠️ **The last line decides.** `NOT provisioned: see the summary above.` means that this board cannot take updates over the air yet. When the partition failed, no key was written: press RESET and run the sketch again. (The sketch up to v2.3.1 ends with "System provisioned" whatever happened, and says that the keys were programmed without looking: there, check every line of the summary.)

   On a board that was prepared before, the sketch finds the partition and the keys in place, says so, and changes nothing.

After this step the device requires **signed** application images — the bootloader will refuse to boot a plain/unsigned sketch.

---

## Step 3: Flash the First Signed Application

The Client application must now be compiled in **Signature + Encryption** mode and flashed over DFU.

### 3a. Set the Product UID

Create a `ClientConfig.h` file in [TankAlarm-112025-Client-BluesOpta/](../../TankAlarm-112025-Client-BluesOpta/) (copy from `ClientConfig.h.example`) and set your fleet's Product UID:

```cpp
#define DEFAULT_PRODUCT_UID "com.your-company.your-product:your-project"
```

> ℹ️ `ClientConfig.h` is listed in `.gitignore`, so your credentials are never committed.

### 3b. Compile a Signed Image

From a terminal in the repository root, compile with the `security=sien` FQBN. This signs and encrypts the image with the default keys and pads it to the MCUboot slot size:

```powershell
& ".\arduino-cli.exe" compile `
  --fqbn "arduino:mbed_opta:opta:security=sien" `
  --library ".\TankAlarm-112025-Common" `
  --build-property "build.extra_flags=-DTANKALARM_DFU_MCUBOOT" `
  --build-property "build.version=2.3.1+0" `
  --output-dir "build\secure-client" `
  ".\TankAlarm-112025-Client-BluesOpta\TankAlarm-112025-Client-BluesOpta.ino"
```

> ℹ️ The explicit `build.version` overrides the core's default of `1.2.3+4`. Put the version from `FIRMWARE_VERSION` in front of the plus sign. The release builds write `+0` after it.

### 3c. Flash Over DFU

1. Put the board into DFU mode by **double-tapping the RESET button**.
2. Find the DFU port — it re-enumerates with device ID `2341:0364`:
   ```powershell
   & ".\arduino-cli.exe" board list
   ```
3. Flash the signed binary to the application slot at `0x08040000` (DFU alternate interface 0):
   ```powershell
   & "dfu-util.exe" --device 2341:0364 -a 0 --dfuse-address=0x08040000:leave `
     -D "build\secure-client\TankAlarm-112025-Client-BluesOpta.ino.bin"
   ```
   *(`dfu-util.exe` ships with the core under `…\packages\arduino\tools\dfu-util\`.)*
4. **Press RESET once.** The bootloader verifies the signature and boots the app.
5. **Verify:** Open the Serial Monitor at **115200 baud**. A healthy boot reports:
   ```text
   Mbed OS LittleFileSystem initialized (QSPI partition 4)
   ```
   This confirms the config store mounted on Partition 4 without disturbing the OTA partition.

---

## Step 4: Bench-Test Before Field Deployment

Validate staging, swap, and rollback on the bench before shipping the unit:

1. **Staging verification** — Upload a Client `.slot.bin` with a **higher** version than the running one to Notehub and apply it to the bench device ([how](FIRMWARE_UPDATE_GUIDE.md#part-1-update-a-client-over-the-air)). The device should download it, read its copy back (`MCUboot DFU: Firmware written, padded, and read back right.`) and print `MCUboot DFU: Written pending_ota.json for trial boot.`
2. **A/B swap & rollback** — Let it auto-restart; the bootloader should mount and confirm the new image without watchdog timeouts.
3. **Corrupted image rejection** — Change one byte in the middle of a `.slot.bin`, upload it under a higher version of its own and apply it. Notehub works out its checksum from the file as you uploaded it, so the Client takes the file and restarts. The bootloader must refuse it and start the old firmware again, which then logs `ROLLBACK DETECTED!`.
4. **Role-mismatch rejection** — Stage a Server `.slot.bin` to the Client; it must abort with:
   ```text
   MCUboot DFU: ERROR - firmware source does not match device role: Client
   ```
5. **Rollback** — Stage an image that crashes **before** the first line of `setup()` (for example in a global constructor). At the next reset the bootloader puts the old image back, and the restored firmware logs `ROLLBACK DETECTED!` and refuses that version from then on. An image that crashes later is **not** taken back: the Client confirms new firmware in the first lines of `setup()`, so that a missing Notecard or a fault in the flash store cannot undo an update.

---

## Troubleshooting

### QSPI staging upload fails (`ERASE_PAGE` / `LIBUSB_ERROR_PIPE`)

- **Symptom:** `dfuse_download: libusb_control_transfer returned -9` or `Error during special command "ERASE_PAGE"` during a secure (`security=sien`) upload to the QSPI region.
- **Cause:** The QSPI MBR partition table is missing or destroyed — usually because an older, un-partitioned firmware reformatted the whole device (e.g. running raw whole-device LittleFS apps that lacked partition mapping bounds). Secure uploads to the QSPI staging region cannot resolve block locations without it.
- **Resolution:**
  1. Double-tap RESET to enter DFU mode.
  2. Flash the **signed** `KeyProvisioning` build (`keyprov-signed\TankAlarm-112025-KeyProvisioning.ino.bin`) directly to internal flash (alt interface 0) at address **`0x08020000`** instead of address `0x08040000`.
     - *Crucial Node:* Since keys are already loaded, the secure bootloader will reject raw *unsigned* images at `0x08040000` and immediately fall back to DFU mode.
  3. Once flashed, **power-cycle the device completely by disconnecting both physical external 12V battery rails and USB cables** to perform a cold power-on reset.
  4. The secure bootloader will parse the signed vector, boot the tool, and register virtual COM port maps.
  5. Connect to the board over serial with **DTR (Data Terminal Ready) and RTS (Request to Send) lines turned OFF** (setting `DtrEnable = $false`). Default serial managers like Arduino IDE or script monitors toggle DTR on connection, which instructs the bootloader to immediately abort and re-enter DFU mode.
  6. Transmit uppercase **`Y`** followed by `\r\n` to complete secure key loading and Partition 2 FAT structuring.
  7. Resume from **Step 3** — secure uploads now resolve correctly.

### Board only re-appears in DFU mode (`2341:0364`) after flashing

- **Cause:** An **unsigned** image was flashed after keys were loaded; the secure bootloader refuses to boot it. It can also occur if a signed image was uploaded but was never padded/confirmed in its trailer sectors, leading the bootloader to assume it lacks validation flags.
- **Resolution:** Re-flash using the `security=sien` signed image (Step 3). After keys are loaded, **every** application flash must be signed. If writing directly to base addresses (bypassing QSPI OTA swaps), ensure the image is signed with the `--confirm` tag and padded to the full flash partition slot boundary (`0x1E0000`) so boot trailers are properly parsed at offset bounds.

### Console prints "QSPI partition 4 not found"

- **Cause:** The board booted a Client app but was never provisioned with the MBR layout (Step 2 not completed).
- **Resolution:** Run Step 2 (KeyProvisioning). The Client intentionally runs without persistence rather than reformatting the whole device, to protect the OTA partition.

---

## Conclusion

Provisioning prepares a Client for firmware updates without a site visit. By installing the MCUboot bootloader, loading keys, building the QSPI partition layout, and flashing a signed application, you give the device atomic A/B swap and automatic rollback protection in the field.

**Key Takeaways:**
- Provisioning is a one-time, per-device USB procedure
- The bootloader update is the only brick-risk step — never interrupt it
- After keys are loaded, every application flash must be **signed** (`security=sien`)
- The Client config store lives on **Partition 4**; the OTA staging area is **Partition 2** — never reformat the whole QSPI device
- Always run the bench-test matrix before field deployment

Happy provisioning! 🚀

---

*Checked against firmware v2.3.1, December 2026*  
*Compatible with: TankAlarm-112025-Client (Arduino Opta + Blues Notecard)*
