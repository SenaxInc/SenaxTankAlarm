# TankAlarm Firmware Update Guide

**How each device gets new firmware: the Client over the air through Blues Notehub, the Server and the Viewer over USB**

---

## At a Glance

| Device | How it is updated | File to use from the release |
|--------|-------------------|------------------------------|
| **Client** (provisioned for updates over the air) | Over the air, through Notehub | `TankAlarm-Client-secure-v<version>.slot.bin` |
| **Server** | USB cable at the device | `TankAlarm-Server-v<version>.bin` |
| **Viewer** | USB cable at the device | `TankAlarm-Viewer-v<version>.bin` |

Every release is on the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases) with these files and its release notes.

A Client must be prepared **once over USB** before it can take updates over the air: see the [Client MCUboot Provisioning Guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md).

> ⚠️ **The Server and the Viewer cannot install an update from Notehub or from GitHub.** Their released firmware is built without the MCUboot part. Update these two over USB. The Server can tell you that a newer version waits for it in Notehub: **Server Settings → Update Policy → Alert for DFU update available**. (Up to v2.3.1 the settings page still offers **Install Update** and policies such as "Update from DFU automatically". They install nothing, and an update that was waiting in the device's Notecard is discarded.)

> ⚠️ **Never apply a Server or Viewer file to a device in Notehub, and never apply a Client file to the Server.** Pick the device by hand each time.

---

## Part 1: Update a Client Over the Air

### What You Need

- The Client's `.slot.bin` file from the release. **Keep the file name as it is**: the file itself carries no version for Notehub, so the Client reads the version and the word "Client" from the name.
- Access to the Notehub project the Client reports to
- A Client that is provisioned, powered and in contact with Notehub

### Step 1: Upload the File to Notehub

1. Open your project on [notehub.io](https://notehub.io).
2. Go to **Settings > Firmware**, choose **Host firmware**, and click **Upload firmware**.
3. Pick the `.slot.bin` file and click **Next**.
4. Enter the version as plain numbers, for example `2.3.1`, and save.

Notehub takes host firmware of up to 1.5 MB. The Client's file is about 0.5 MB.

### Step 2: Apply It to the Device

1. Go to **Devices** and open the **Host Firmware** tab.
2. Select the Client.
3. Click **Update**, choose the version, and click **Apply**.

Notehub then shows the update as pending until the device's Notecard has checked in.

**With more than one Client,** apply a new version to one of them first, let it run for a day, and then apply it to the others.

### Step 3: Wait

Nothing has to be pressed at the Client. This is what happens:

1. At its next check-in the Notecard hears of the update and downloads the file into its own storage.
2. The Client asks its Notecard for a finished download at regular times (table below).
3. It checks the file, writes it to the update area of its flash, and restarts.
4. The bootloader puts the new firmware in place. The old one is kept.
5. The Client reports the result to the Server, and sends its readings at once.

| Client | Asks its Notecard for an update |
|--------|-------------------------------|
| Grid power | Every 10 minutes |
| Solar, power state NORMAL or ECO | Every hour, the first time an hour after a start |
| Power state LOW_POWER or CRITICAL_HIBERNATE | Once a day, the first time 2 minutes after a start |
| After a press of its USER button (firmware from v2.5.0 on) | At once, then every minute for 30 minutes, in every power state |

On solar power the Notecard also has to check in with Notehub before it can hear of the update. Up to and including v2.3.1 it does so every hour. From v2.4.0 on the Notecard's own check-ins follow the power state: every hour in NORMAL, every 4 hours in ECO, and every 12 hours in LOW_POWER and CRITICAL_HIBERNATE.

So a Client on grid power usually has the new firmware within half an hour. For a solar Client with a good battery, allow two to three hours.

**To shorten the wait on site:** press the Client's USER button. On a low battery it has to be [held down for longer](CLIENT_INSTALLATION_GUIDE.md#the-user-button). The Notecard then checks in at once and stays connected for 30 minutes (on a solar Client only in the power state NORMAL), so the download starts sooner.

**Firmware from v2.5.0 on** also looks for the update itself during those 30 minutes. It starts on an update that is already in the Notecard at once, and on one that is still on its way within about a minute of the finished download (about 5 minutes in CRITICAL_HIBERNATE, where the Client wakes only that often). Writing it to the flash takes 15 to 20 minutes more, and then the Client restarts.

- If the download takes longer than the 30 minutes, press the button again. The Client otherwise goes on at the times in the table, counted from its last look: in LOW_POWER and CRITICAL_HIBERNATE that is a day later.
- The Client tries an update once for each press. If that fails ([OTA stage-failed](#the-server-shows-ota-stage-failed)), apply the update again in Notehub and press the button again.

**Up to v2.4.0** the button does not bring the Client's own look forward: the update is installed at the next time in the table.

### Step 4: Check the Result

**On the Server's dashboard:**

- The Transmission Log has an entry of the type "ota": `applied`, `reverted` or `stage-failed`.
- A failed update puts a red "OTA" badge beside the Client, and the Server texts the people under **Server Event SMS Recipients**.
- The site page (**Site Config** on the dashboard, or **Manage Site** in the Client Console) shows the version each Client runs.

**In Notehub:** the device's host firmware history shows the download, and "staged for MCUboot" once the Client has taken it over.

**On the Client's USB serial port** (115200 baud), the first line after the restart names the version:

```
Tank Alarm Client 112025 v2.3.1 (Dec 20 2026)
  OTA: MCUboot ENABLED
```

### Let the Server Watch for It

On the Client's site page, **Expect Update** records the version you expect the Client to reach (leave the box blank for the Server's own version). The badge then shows the update as pending, and the Server reports it as stalled if the Client has not reached that version after 26 hours. This only records the expectation: the update itself still has to be applied in Notehub.

### What the Client Refuses

The Client never installs a file only because Notehub offers it. It stops the update when:

| Reason | What you see |
|--------|--------------|
| The version is the same as or older than the running one | `not newer than running firmware` in Notehub |
| The version was tried before and did not start | `blacklisted (previous rollback)` in Notehub |
| The file is for another device type (Server, Viewer) | `firmware source ... does not match device role: Client` on serial |
| The file is not a signed MCUboot image (for example the plain `.bin`) | `Invalid MCUboot magic` on serial |
| The file arrived damaged | `CRC32 link integrity mismatch` on serial |
| Its copy in the Client's flash is damaged | `/fs/update.bin does not hold what was downloaded` on serial |
| The Client was never provisioned | `Failed to mount MBR2 FAT filesystem. Run Provisioning Sketch.` on serial |

In all of these cases the Client goes on with the firmware it has.

### When New Firmware Does Not Start

If the new firmware does not get as far as its first start-up lines, the bootloader puts the old one back at the next restart. The Client then logs `ROLLBACK DETECTED!`, tells Notehub and the Server, and refuses that version from then on.

This covers firmware that **does not start**. The new firmware confirms itself in the first lines of its start-up, before it has read a sensor or reached its Notecard. Firmware that starts and then behaves badly is not taken back by itself: send a corrected, newer version.

### Going Back to an Older Version

The Client only takes a version **higher** than the one it runs, so an older release cannot be re-applied from Notehub. There are two ways back:

- Build the older code with a new, higher version number and apply that over the air.
- Flash the older version over USB, as a **signed** build ([Step 3 of the provisioning guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md#step-3-flash-the-first-signed-application)).

---

## Part 2: Update the Server or the Viewer Over USB

The steps are the same for both devices. Use the file made for the device in front of you.

### What You Need

- A computer with [Arduino CLI](https://arduino.github.io/arduino-cli/) or the Arduino IDE, with the **Arduino Mbed OS Opta** core installed
- A USB-C cable
- The device's `.bin` file from the release

> ℹ️ **Using your own Notehub project?** The files on the releases page are built for Senax's Notehub project (the Product UID is part of the build). For another project, build the firmware yourself with your Product UID in `ServerConfig.h`, `ViewerConfig.h` or `ClientConfig.h`: see [Build It Yourself](#part-3-build-it-yourself).

### Before You Start (Server)

Save a copy of the settings: on **Server Settings**, use **Backup Now** if you have an FTP server set up. Settings, contacts, client configurations and history stay on the device during an update. The backup is for the case that something goes wrong.

### Step 1: Flash the File

Connect the cable and find the port:

```
arduino-cli board list
```

Then upload the file, with your own port and version:

```
arduino-cli upload --fqbn arduino:mbed_opta:opta --port COM3 --input-file TankAlarm-Server-v2.3.1.bin --verbose
```

This takes about half a minute. If the upload does not start, press the RESET button twice quickly: the device then waits for new firmware.

### Step 2: Check the Start

Open the serial port at 115200 baud. The Server starts with:

```
Tank Alarm Server 112025 v2.3.1 (Dec 20 2026)
```

and prints its address (`Local IP Address:`) once the network is up. After a USB flash the Ethernet link sometimes does not come up on the first start. The Server then restarts itself after about 5 minutes and tries again, so give it ten minutes before you look for another cause.

The dashboard's **Server Settings** page shows the running version under **Tools & System Info**.

---

## Part 3: Build It Yourself

This is for developers. The [Arduino Compilation Guide](../../CODE%20REVIEW/ARDUINO_COMPILATION_GUIDE.md) covers the set-up, and the [CI workflow](../../.github/workflows/arduino-ci-112025.yml) shows the exact commands used for each release.

1. Set the version in `TankAlarm-112025-Common/src/TankAlarm_Common.h`. `FIRMWARE_VERSION` decides whether a Client takes the update as newer. Raise `FIRMWARE_BUILD_SEQ` by one as well: the Client uses it to notice its first start on new firmware. The other places that carry the version are listed in [VERSION_LOCATIONS.md](../../CODE%20REVIEW/VERSION_LOCATIONS.md).

   ```cpp
   #define FIRMWARE_VERSION "2.3.1"
   #define FIRMWARE_BUILD_SEQ 305
   ```

2. Build the Client for over-the-air updates as a signed image. The flag `TANKALARM_DFU_MCUBOOT` must be a build flag. Written into `ClientConfig.h` it comes too late, and the build stops with an error:

   ```
   arduino-cli compile --fqbn arduino:mbed_opta:opta:security=sien \
     --build-property "build.extra_flags=-DTANKALARM_DFU_MCUBOOT" \
     --build-property "build.version=2.3.1+0" \
     --library TankAlarm-112025-Common \
     --output-dir build/client \
     TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino
   ```

   The signed file is `build/client/TankAlarm-112025-Client-BluesOpta.ino.bin`. Give it a name of the form `TankAlarm-Client-secure-v2.3.1.slot.bin`, and upload it to Notehub.

3. Build the Server and the Viewer as plain images. The Server also needs the [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA) library.

4. Try new firmware on a device on the bench before you send it to the field.

**About the signature.** The keys are Arduino's public default keys. They let the bootloader detect a damaged file and go back to the old firmware. They do **not** prove who made the file: see [mcuboot_keys/README.md](../../mcuboot_keys/README.md). Whoever can apply firmware in your Notehub project decides what your Clients run, so protect that account.

---

## Which Device First?

When a release changes more than one device, update the **Server first**, then the Clients, then the Viewer. The Server understands what older Clients send. An older Server may not know what a newer Client sends. The release notes say so when a release asks for another order.

---

## Troubleshooting

### Notehub Shows the Update as Pending for a Long Time

- Look at the device's last contact in Notehub. A Client that has not checked in cannot hear of the update.
- On a solar Client, look at its power state. In LOW_POWER and CRITICAL_HIBERNATE the Client looks for an update only once a day.
- On site, press the USER button.

### The Download Is Finished but the Client Has Not Changed

- Wait for the Client's next look at its Notecard: up to 10 minutes on grid power, up to an hour on solar power, up to a day with a low battery. On site, a press of the USER button makes firmware from v2.5.0 on look at once.
- Check that the version in Notehub is higher than the one the Client runs.
- Look at the text beside the update in Notehub: a refused update names the reason.

### The Server Shows "OTA stage-failed"

The Client could not store the file and still runs its old firmware. Apply the update again. If it fails again, connect to the Client's serial port during the attempt. If it asks for the provisioning sketch, the update area of its flash is missing: repeat [Step 2 of the provisioning guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md#step-2-load-keys-and-build-the-partitions).

### The Server Shows "OTA reverted"

The new firmware did not start and the old one is back. The Client will not take that version again. Send a corrected build under a new, higher version number.

A Client with firmware up to v2.3.1 shows the same when only its copy of the file was damaged, or when its power failed in the last seconds before the restart. From v2.4.0 on the Client reads the copy back first: the Server then shows `stage-failed`, and the same version can be applied again. After a power cut before the restart the Client goes on with its old firmware and takes the same version again too.

### After a USB Flash the Client Only Shows Up as a DFU Device

The Client has its keys loaded and refuses unsigned firmware. Flash a signed build: see [Step 3 of the provisioning guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md#step-3-flash-the-first-signed-application). The plain `TankAlarm-Client-v<version>.bin` from the release does not start on such a Client.

### After a USB Flash the Server Is Not Reachable

- Give it ten minutes (see [Step 2](#step-2-check-the-start) above).
- Look for its address on the serial port. With DHCP the address can have changed.

---

## Related Documents

- [Client MCUboot Provisioning Guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md): the one-time preparation of a Client
- [Notehub Routes Setup](NOTEHUB_ROUTES_SETUP.md): how the devices' messages travel
- [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md)
- [Blues: host firmware updates](https://dev.blues.io/notehub/host-firmware-updates/iap-firmware-update/)

---

*Checked against firmware v2.3.1, December 2026*
