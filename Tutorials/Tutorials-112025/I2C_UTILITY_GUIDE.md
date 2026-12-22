# I2C Utility Guide

**Check and repair the connection between an Opta and its Notecard, over USB**

The I2C Utility is a small sketch that you load in place of the normal firmware. It works the same on a Client, a Server and a Viewer. Use it when the normal firmware reports that the Notecard does not answer, or before a new device goes to the field.

*Checked against the sketch in this repository, December 2026*

- [Before you start](#before-you-start)
- [Step 1: Load it](#step-1-load-it)
- [Step 2: Look at the bus](#step-2-look-at-the-bus)
- [Step 3: Test the Notecard](#step-3-test-the-notecard)
- [Step 4: Repair](#step-4-repair)
- [Step 5: Back to the normal firmware](#step-5-back-to-the-normal-firmware)
- [What the findings mean](#what-the-findings-mean)
- [All commands](#all-commands)

---

## Before You Start

- **While the utility runs, nothing is monitored:** no alarms, no reports, no web pages.
- Stored settings are safe. The utility does not touch the Opta's flash files.
- You need a USB-C data cable, the Arduino IDE with the Opta board package and the libraries from the [Quick Start Guide](QUICK_START_GUIDE.md#step-2-install-the-tools), and this repository. Keep the Opta on its own 12-24V supply: USB alone may be too weak for the Notecard's radio.
- Have the normal firmware ready before you start (Step 5).

---

## Step 1: Load It

1. Open `TankAlarm-112025-I2C_Utility/TankAlarm-112025-I2C_Utility.ino` in the Arduino IDE.
2. Choose the board **Opta** and its port.
3. **Only for a Client that takes updates over the air:** choose **Tools → Security setting → Signature + Encryption**. Its bootloader refuses every program that is not signed, and the board then shows up as a DFU device only.
4. Upload, and open the Serial Monitor at **115200 baud**, line ending **Newline**.

The sketch looks at the bus by itself and prints its commands. Send one letter at a time.

---

## Step 2: Look at the Bus

Send `s`. A healthy device answers:

```text
I2C bus scan:
  0x17 Notecard - OK
```

- `0x17 Notecard - NOT FOUND` means that nothing answers at the Notecard's usual address.
- A line such as `0x0A - UNEXPECTED device` is the A0602 expansion of a Client. That is as it should be. Its address can differ.

---

## Step 3: Test the Notecard

1. Send `a`. The utility tries address 0x17 first, then every other address that answers, and prints `Attached. Notecard version: ...`.
2. Send `d`. It asks for `hub.get`, `card.version` and `card.wireless` and prints the answers.

`Diagnostics complete: PASS` means that the Opta and the Notecard understand each other. It says nothing about the cellular connection. For that, read the answers themselves:

| Answer | Look at |
|---|---|
| `hub.get` | `product` is your Product UID, `device` the device UID that the Server and the routes need |
| `card.wireless` | `bars` in `net`: 0 or missing means no signal. Check both antennas. |

---

## Step 4: Repair

From harmless to drastic. After each one send `a`, then `d`.

| Send | What it does | When |
|---|---|---|
| `y` | Asks the Notecard to talk to Notehub now (`hub.sync`) | The Notecard works, but Notehub shows nothing new |
| `u` | Writes the Product UID into the Notecard (`hub.set`). Enter it in the sketch first: `PRODUCT_UID`, near the top. | `product` is empty or wrong. The normal firmware also sets it at each start. |
| `r` | Sets the Notecard's address back to 0x17 (`card.io`) | `a` found it at another address. The normal firmware looks at 0x17 only. |
| `c` | Deletes all notes that wait in the Notecard to be sent, the Server's texts and emails among them | Old notes from a bench test would otherwise go out as real readings and alarms |
| `x` | Restores the Notecard's factory settings (`card.restore`). Asks you to type `RESTORE`. | Last resort |

> ⚠️ `x` deletes every note that was not sent yet and the Notecard's settings, among them the Product UID (the normal firmware writes it again at its start). A changed I2C address and Wi-Fi settings survive it: use `r` for the address.

The fleet cannot be set from the device. Assign it in Notehub ([Fleet Setup Guide](FLEET_SETUP_GUIDE.md)).

---

## Step 5: Back to the Normal Firmware

- **Client that takes updates over the air:** load the signed client firmware as in [Step 3 of the provisioning guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md#step-3-flash-the-first-signed-application).
- **Server or Viewer:** [Firmware Update Guide, Part 2](FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb).

Then check in its serial output that it starts without a Notecard error, and that its reading or its web page is there again.

---

## What the Findings Mean

**Nothing at 0x17, and `a` finds nothing either.** The Notecard has no power or no contact. Switch the supply off, take the Notecard out and seat it again, check the plug between Opta and carrier, and scan again.

**The Notecard answers, then not.** `{io}` errors or "null response" now and then point to a poor contact or a weak supply. Measure the 12-24V while the Notecard sends. Try the Notecard in a device that works, to tell the Notecard from the carrier.

**PASS here, but nothing in Notehub.** The bus is fine. Check the Product UID (`hub.get`), the signal (`card.wireless`), then the [routes](NOTEHUB_ROUTES_SETUP.md#troubleshooting).

**The bus hangs only with the A0602 plugged in.** The Notecard and the expansion share one bus. Test without the expansion, then with it.

---

## All Commands

| Command | Action |
|---------|--------|
| `h` or `?` | Show the menu |
| `s` | Scan the I2C bus |
| `p` | Show whether a Notecard is attached, and at which address |
| `a` | Find the Notecard and attach to it |
| `n` | Attach at an address that you type in (hexadecimal, such as `17`) |
| `d` | Run the diagnostics |
| `y` | `hub.sync` |
| `u` | `hub.set` with the values in the sketch |
| `r` | Set the Notecard's I2C address back to 0x17 |
| `c` | Delete the waiting outbound notes |
| `x` | Restore the factory settings |

---

## Related Guides

- [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md)
- [Firmware Communication Guide](FIRMWARE_COMMUNICATION_GUIDE.md): every note that the devices send
- [Notehub Routes Setup](NOTEHUB_ROUTES_SETUP.md)
