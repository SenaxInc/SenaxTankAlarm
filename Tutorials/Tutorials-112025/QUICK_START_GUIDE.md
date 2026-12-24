# TankAlarm Quick Start Guide

**One Server, one Client, one sensor: from the box to the first reading on the dashboard**

*Checked against firmware v2.3.1, December 2026*

---

This guide takes the shortest way through. Each step links to the guide that explains it in full. Allow about two hours for the first system. Most of it is setting up Notehub and installing the Arduino tools, and you do that only once.

> ⚠️ Firmware up to v2.5.0 does not switch the relays and does not read float switches. Start with a 4-20mA sensor. See [Known Limitations](../../README.md#-known-limitations).

## What You Need

| For | Hardware |
|-----|----------|
| **Server** | Arduino Opta (any model), Blues Wireless for Opta, 12-24V supply, Ethernet cable to a network with DHCP |
| **Client** | Arduino Opta (RS485 or WiFi model if it will read a SunSaver charge controller), Blues Wireless for Opta, Arduino Opta Ext A0602, a 4-20mA sensor, 12-24V supply |
| **Both** | USB-C data cable, computer with the Arduino IDE 2 |

The cellular Notecard is built into Blues Wireless for Opta, with its SIM and data plan. The full list is in the [Bill of Materials](../../TankAlarm-112025-BillOfMaterials.md).

You also need a free account at [notehub.io](https://notehub.io).

---

## Step 1: Set Up Notehub

1. Create a **project** and copy its **Product UID**, for example `com.your-company.your-name:tankalarm`.
2. Create two fleets: `tankalarm-server` and `tankalarm-clients`. (Add `tankalarm-viewer` if you will use a Viewer.)
3. Set up the **routes**. Nothing reaches the Server without them, and Notehub creates none by itself. Follow the [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md). You need at least Route #1 (Client to Server) and Route #2 (Server to Client).

A device joins your project the first time it connects. You then put it into its fleet yourself: **Devices**, select the device, **Move**, choose the fleet. The firmware cannot do this.

---

## Step 2: Install the Tools

1. Install the [Arduino IDE](https://www.arduino.cc/en/software) and, in its Boards Manager, **Arduino Mbed OS Opta Boards**.
2. Install these libraries in the Library Manager:
   - ArduinoJson (version 7)
   - Blues Wireless Notecard
   - Ethernet
   - ArduinoRS485
   - ArduinoModbus
   - Arduino_Opta_Blueprint
3. Install these two from their ZIP files (**Sketch → Include Library → Add .ZIP Library**):
   - `TankAlarm-112025-Common.zip` from this repository
   - [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA/releases), needed by the Server only

The files on the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases) are built for Senax's own Notehub project. If that is yours, you can flash them instead of building: see the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb).

---

## Step 3: Bring Up the Server

1. In `TankAlarm-112025-Server-BluesOpta/`, copy `ServerConfig.h.example` to `ServerConfig.h` and enter your Product UID:

   ```cpp
   #define DEFAULT_SERVER_PRODUCT_UID "com.your-company.your-name:tankalarm"
   ```

2. Open the Server sketch, choose the board **Opta** and its port, and upload.
3. Connect Blues Wireless for Opta with its antennas, the 12-24V supply and the Ethernet cable.
4. Open the Serial Monitor at **115200** baud and look for:

   ```
   Tank Alarm Server 112025 v2.3.1 (Dec 20 2026)
   ...
   Initializing Ethernet... ok
   ...
   Local IP Address: 192.168.1.150
   ```

5. Open that address in a browser, for example `http://192.168.1.150/`.
6. The login page asks for a four-digit PIN. **The first PIN you enter becomes the PIN.** Choose one you do not use elsewhere.
7. A new Server starts **paused**, and takes in no data while it is. Press **Unpause** at the top of the page.
8. In Notehub, move the new device into the fleet `tankalarm-server`.
9. Copy the Server's device UID (`dev:...`) from Notehub and check that Route #1 uses it.

More: [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md).

---

## Step 4: Bring Up the Client

### Wire the Sensor

This is the default wiring, where the A0602 powers the sensor:

```
A0602 I1 +  ──►  sensor +
A0602 I1 -  ◄──  sensor -
```

Connect the 12-24V supply to the Opta **and** to the A0602's own supply terminals. A sensor that needs more than 9V at 20mA, such as the Dwyer 626, should get its power from the supply instead: see the [Wiring Guide](WIRING_DIAGRAM.md#3-4-20ma-sensors-on-the-a0602).

### Load the Firmware

1. In `TankAlarm-112025-Client-BluesOpta/`, copy `ClientConfig.h.example` to `ClientConfig.h` and enter **the same Product UID as on the Server**:

   ```cpp
   #define DEFAULT_PRODUCT_UID "com.your-company.your-name:tankalarm"
   ```

   Do not skip this. Without a Product UID the Client never connects to your project, so the Server cannot send it one either.

2. Build and upload.

   - **For good:** prepare the Opta for updates over the air and flash the signed build. That is the [Client MCUboot Provisioning Guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md), once per Client and over USB.
   - **Only to try it out on the bench:** the sketch stops the build with an error unless it is told that this is on purpose. Pass the flag `TANKALARM_ALLOW_NON_MCUBOOT_BUILD`:

     ```
     arduino-cli compile --upload --fqbn arduino:mbed_opta:opta --port COM4 \
       --build-property "build.extra_flags=-DTANKALARM_ALLOW_NON_MCUBOOT_BUILD" \
       TankAlarm-112025-Client-BluesOpta
     ```

     A Client built this way can only be updated over USB. Do not install it in the field.

3. In the Serial Monitor (115200 baud) look for:

   ```
   Tank Alarm Client 112025 v2.3.1 (Dec 20 2026)
   ...
   Client setup complete
   ```

4. In Notehub, wait for the new device and move it into the fleet `tankalarm-clients`. The first connection to the cellular network can take several minutes.

---

## Step 5: Configure the Client From the Dashboard

A new Client sends a first report right after it starts, so it shows up a few minutes after Notehub has it.

1. Open **Client Console**. The Client is listed under **New Sites (Unconfigured)**. Press **Configure**.
   A Server with firmware v2.3.1 or older lists it under **Active Sites** instead, as "Opta Tank Site": press **Manage Site**, then **Edit Config**.
2. Fill in the page:

   | Field | For a first test |
   |-------|------------------|
   | Site Name, Device Label | Names you will recognise on the dashboard |
   | Sample Minutes | 30 is the default. Use 5 while you test |
   | Power Source | Grid AC, or the kind of solar system you have |

3. Press **+ Add Sensor**:

   | Field | For a pressure sensor at the bottom of a tank |
   |-------|------------------|
   | Monitor Type | Tank Level |
   | Name, Contents | For example `North Tank`, `Diesel` |
   | Sensor Type | Current Loop(4-20mA) |
   | Pin / Channel | A0602 Ch1 (terminals I1) |
   | 4-20mA Sensor Type | Pressure (bottom-mounted) |
   | Sensor Range | From the sensor's label, for example 0 to 5 PSI |
   | Sensor Mount Height (in) | Height of the sensor above the tank's bottom |
   | Fluid Type | The liquid in the tank. It sets the specific gravity |
   | Sensor Loop Power | Must match the wiring. The default is DAC 11V from the channel terminals |

4. Press **+ Add Alarm** and set the high and low levels in inches. For an alarm by text message, leave **SMS Alerts** ticked.
5. Press **Save Configuration to Device**. **Download JSON** keeps a copy on your computer.

A Client on grid power looks for a new configuration every 10 minutes. On solar it can take up to two hours. When it has taken the configuration, it sends its readings at once: look at the time on its card on the dashboard.

---

## Step 6: Check the Whole Path

1. **Reading.** On the dashboard, the sensor's card shows the level, the raw milliamps and the time of the reading. Compare the milliamps with a meter in the loop.

   A Client does **not** send every sample. It reports when it starts, when it has taken a new configuration, when an alarm starts or ends, when you press **Update** on its card, and once a day. If you want a report whenever the level moves, set **Report on Change** in the sensor's settings.

2. **Alarm.** Set the high alarm below the present level and save the configuration. After three samples in a row above the limit, the Client sends the alarm: 10 to 15 minutes with 5-minute samples. Set the limit back afterwards.
3. **Text and email.** Add yourself on the **Contacts** page, then use **Send Test SMS** and **Send Test Email** in **Server Settings**. Both need their own Notehub route: Route #4 and Route #5 in the [routes guide](NOTEHUB_ROUTES_SETUP.md#step-6-create-route-4--sms-alerts-optional).
4. **Daily email.** Set its time and time zone on the **Contacts** page.

Set **Sample Minutes** back to the value you want when you are done.

---

## If Something Does Not Work

| What you see | Look at |
|--------------|---------|
| The Server prints no address | Cable and link lights. After a USB flash the Ethernet link sometimes needs one restart, which the Server does by itself after about 5 minutes |
| The Client is in Notehub but not on the dashboard | Is the Server unpaused? Then the events in Notehub: `telemetry.qo` from the Client must be followed by `telemetry.qi` on the Server. If it is not, look at Route #1 |
| The Client does not take the configuration | Route #2, and the time: up to 10 minutes on grid power, up to two hours on solar |
| Reading of 0, or a sensor fault | Below 3.6mA the loop is open: sensor polarity, supply on the A0602, the **Sensor Loop Power** setting |
| No text or email | The routes #4 and #5, and the contact's settings on the **Contacts** page |

More: [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md).

---

## Where to Go Next

- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md): mounting and commissioning in the field
- [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md): make the level agree with the dipstick
- [Dashboard Guide](DASHBOARD_GUIDE.md): what each page does
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md): more Clients and sites (one Server holds up to 20 Clients)
- [Backup and Recovery Guide](BACKUP_RECOVERY_GUIDE.md): set up the FTP backup before you depend on the system
