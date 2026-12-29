# TankAlarm Client Installation Guide

**From the bench to the field: firmware, every setting on the configuration page, mounting and checks**

*Checked against firmware v2.3.1, December 2026*

---

A Client is an Arduino Opta with a cellular Notecard. It reads up to 8 sensors at one site, watches their limits, and reports to the Server through Blues Notehub. Setting up your first system? Start with the [Quick Start Guide](QUICK_START_GUIDE.md), which covers Notehub, the Arduino tools and the Server.

> ⚠️ **In firmware up to v2.8.0** the relays do not switch, and float switches, Hall RPM sensors and a clear button are not read. 4-20mA sensors and the SunSaver MPPT over RS-485 work; for a SunSaver take v2.8.0: v2.5.0 to v2.7.0 can go without any answer from it, and every version up to v2.7.1 shows its voltages 3.3% too low. See [Known Limitations](../../README.md#-known-limitations). Up to v2.3.1, 0-10V sensors also read about 8% low, and the battery voltage over a resistor divider reads far too low.

**In this guide**

1. [What You Need](#1-what-you-need)
2. [Load the Firmware](#2-load-the-firmware)
3. [Connect It on the Bench](#3-connect-it-on-the-bench)
4. [Configure It From the Dashboard](#4-configure-it-from-the-dashboard)
5. [What the Client Does by Itself](#5-what-the-client-does-by-itself)
6. [Install It at the Site](#6-install-it-at-the-site)
7. [Troubleshooting](#7-troubleshooting)

---

## 1. What You Need

| Part | Choose |
|------|--------|
| **Arduino Opta** | **RS485** (AFX00001) or **WiFi** (AFX00002) if the Client reads a SunSaver charge controller. The **Lite** (AFX00003) has no RS-485 terminals |
| **Blues Wireless for Opta** | The version for your region. The Notecard, its SIM and its data plan (500 MB, 10 years) are included. Use both LTE antennas |
| **Arduino Opta Ext A0602** | For 4-20mA sensors, up to 6 per module |
| **Sensors** | 4-20mA pressure or ultrasonic, or 0-10V |
| **Supply** | 12-24V DC, with a 2A fuse |
| **Enclosure** | Weatherproof (IP65 or better) outdoors. The modules themselves are IP20 and rated for -20°C to +50°C |

The [Bill of Materials](../../TankAlarm-112025-BillOfMaterials.md) has part numbers, and the solar and SunSaver parts.

---

## 2. Load the Firmware

A Client for the field takes its later updates over the air. It is prepared for that **once, over USB**: follow the [Client MCUboot Provisioning Guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md). It sets up the flash memory, loads the bootloader and flashes the signed firmware.

If you build the firmware yourself:

- Copy `ClientConfig.h.example` to `ClientConfig.h` and enter your Notehub **Product UID**, the same one as on the Server. A Client without a Product UID cannot connect, so it cannot get one from the Server later.
- `ClientConfig.h` is listed in `.gitignore` and stays on your computer.
- The libraries are listed in the [Quick Start Guide](QUICK_START_GUIDE.md#step-2-install-the-tools), the build command in the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself).

---

## 3. Connect It on the Bench

Configure and test a Client on the bench before you drive to the site.

1. Clip the modules onto a DIN rail, plug them together, and connect both LTE antennas **before** you switch on.
2. Wire the supply to the Opta **and to the A0602's own supply terminals**. Wire the sensors: [Wiring Guide](WIRING_DIAGRAM.md).
3. Connect USB and open a serial monitor at 115200 baud. A good start looks like this (shortened):

   ```
   Tank Alarm Client 112025 v2.3.1 (Dec 20 2026)
     OTA: MCUboot ENABLED
   Mbed OS LittleFileSystem initialized (QSPI partition 4)
   Config active: site="Opta Tank Site" monitors=1 ...
   A0602: managed at 0xB (device index 0)
   Product UID: com.your-company.your-name:tankalarm
   Device UID: dev:864475044123456
   Client setup complete
   ```

4. In Notehub, wait until the device appears (the first connection can take several minutes) and move it into the fleet `tankalarm-clients`: **Devices**, select it, **Move**. The routes must be in place: [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md).

The Client sends a report right after its start. The Server then lists it in the **Client Console** under **New Sites (Unconfigured)**. A Server with firmware v2.3.1 or older lists it under **Active Sites** instead, as "Opta Tank Site" with the sensor "Primary Tank".

---

## 4. Configure It From the Dashboard

**Client Console → New Sites (Unconfigured) → Configure** opens the configuration page for the new Client. (Firmware v2.3.1 or older: **Active Sites**, "Opta Tank Site", **Manage Site**, **Edit Config**.) For a Client that already has a configuration, press **Edit Config** on the dashboard or on its site page. **Load from Cloud** opens the configuration that the Server holds for a Client. **Download JSON** saves it as a file, and **Import JSON** reads one. A file from another Client brings that Client's Device UID with it: enter the right one before you save.

**Save Configuration to Device** stores it on the Server and sends it. The Client picks it up within 10 minutes on grid power, or within two hours on solar, and confirms it. The **Transmission Log** then shows it as *applied*, and the configuration page says so when you load the Client. (Up to v2.3.1 look for "Config ACK received" on the **Serial Monitor** page.) If the Client has not answered, the Server tries again every hour, five times in all, and then gives up. **Request Client Sync** asks a Client with a weak signal to look for new notes.

### The Device

| Field | Meaning |
|-------|---------|
| Product UID | Filled in from the Server's settings |
| Device UID | The Notecard's `dev:...` |
| Site Name | Clients with the same site name are shown together on the dashboard |
| Device Label | The Client's own name |
| Client Fleet, Server Fleet | Kept for reference. Fleets are assigned in Notehub, not by the firmware |
| Sample Minutes | Minutes between readings, 1 to 1092. Default 30 |
| Daily Report Contacts | Who gets the daily email. This is the same list as on the **Contacts** page |
| Client Data Send Time | How long before the daily email the Client sends its daily report. Default two hours, so that slow Clients arrive in time. With **T-0:00** the report comes after the email, which then has the reading of the day before, every day |

### Power

| Field | Meaning |
|-------|---------|
| Power Source | **Grid AC**, **Solar (Passive Charger)**, **Solar + Non-Monitored MPPT**, or **Solar + Modbus MPPT (RS-485)** for a SunSaver MPPT that the Client reads |
| Battery | Chemistry. It sets the voltage limits. **None** for grid power without a battery |
| Battery Pack Voltage | 12V. 24V is experimental |
| Battery Capacity, Battery Model | From the label. The Server uses the capacity to judge the battery against the panel and the site's use. Leave it empty if you do not know it |
| Voltage Monitor | **RS485 (SunSaver Modbus)**, **Voltage Divider** or **None**. Do not use the divider with firmware up to v2.3.1: it reads far too low there, and the Client would go to sleep on a healthy battery |
| Solar Panel | Watts, Vmp, Imp, Voc, Isc and number of panels, from the label. The Server uses them to judge each day's yield |
| Solar-Only settings | For a site with a panel and no battery. They need the voltage divider, so they are of no use with firmware up to v2.3.1 |

### Each Sensor

Press **+ Add Sensor**. A Client takes up to 8.

| Field | Meaning |
|-------|---------|
| Monitor Type | **Tank Level** (inches), **Gas Pressure** (PSI) or **RPM Sensor** |
| Display Number | Optional. The number shown on the dashboard and in messages |
| Name, Contents | For example `North Tank`, `Diesel` |
| Sensor Type | **Current Loop(4-20mA)**, **Analog Input(0-10V)**, **Digital Input(Float Switch)** or **Hall Effect RPM**. The last two are not read up to v2.8.0 |
| Pin / Channel | **A0602 Ch1** to **Ch6** (terminals I1 to I6 on the A0602) for 4-20mA, **Opta I1** to **I8** for the others |
| 4-20mA Sensor Type | **Pressure**, mounted at the bottom of the tank, or **Ultrasonic**, mounted at the top |
| Sensor Range | The range from the sensor's label that 4-20mA stands for, for example 0 to 5 PSI. Units: PSI, bar, m, ft, in, cm. For a pressure sensor, m, ft, in and cm mean a height of water, as level probes are marked. Firmware up to v2.3.1 takes some units wrongly: [what to enter there](SENSOR_CALIBRATION_GUIDE.md#3-get-the-settings-right-first) |
| Sensor Mount Height (in) | **Pressure:** height of the sensor above the tank's bottom. **Ultrasonic:** distance from the sensor to the tank's bottom |
| Fluid Type | Sets the specific gravity, with which pressure becomes a level. **Custom** lets you enter it |
| Sensor Voltage Range | For 0-10V sensors, for example 1-5V |
| Sensor Loop Power | Must match the wiring: [three ways to power the loop](WIRING_DIAGRAM.md#3-4-20ma-sensors-on-the-a0602) |
| Sensor Min Supply Voltage | From the sensor's data sheet. The Client uses it to flag readings that may be cut off because the sensor gets too little voltage |
| Warmup Delay | Time from switching the loop on to the first reading. Default 3000 ms |
| Sample Settling Delay | Time between the readings that are averaged. Default 300 ms |
| Stuck Sensor Detection | Reports a sensor that gives exactly the same value 10 times in a row. **Switch it off for a float switch**, and wherever a steady value is normal |
| Calibration Learning | Lets the Server correct the level from your dipstick readings: [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md) |
| Report on Change | Sends a report whenever the reading has moved by this much, in the sensor's unit. 0 switches it off, which saves data and battery |

**+ Add Alarm** sets a **High Alarm** and a **Low Alarm** in the sensor's unit (default 100 and 20). Untick the one you do not need. **SMS Alerts** decides whether the alarm also goes out as a text message. Who gets it is set on the **Contacts** page.

**+ Add Relay Control** describes which relays of which Client an alarm switches. Read the [Relay Control Guide](RELAY_CONTROL_GUIDE.md) first: the relays do not switch up to v2.8.0.

**+ Add Input** describes a push button that clears all relay alarms. It is not read up to v2.8.0.

> ℹ️ **When you switch something off** (untick an alarm, remove the relay section, empty the Contents field), check the result. Firmware up to v2.3.1 keeps the old value, because the page leaves the field out and the Client only changes what it is sent. To get rid of an old alarm limit, set it to a value that can never be reached.

> ℹ️ **When you add a sensor to a Client that already runs**, give it both a high and a low alarm limit. Up to v2.3.1 a limit you leave out counts as 0 on a sensor that is added later.

---

## 5. What the Client Does by Itself

| | |
|---|---|
| **Reads the sensors** | Every *Sample Minutes*. The average of 5 readings counts for a 4-20mA sensor |
| **Raises an alarm** | After 3 readings in a row past the limit. It ends when the reading is back by 2 units (the hysteresis) for 3 readings. At most 10 alarms per hour per sensor, at least 5 minutes apart |
| **Reports a sensor fault** | Below 3.6mA or above 21mA, or after 5 failed readings. Faults are shown on the dashboard. They send no text or email |
| **Sends a report** | At its start, after a new configuration, on an alarm, on *Report on Change*, when you press **Update** on the dashboard, and once a day |
| **Keeps notes when offline** | They wait in the Notecard and on the Client's flash, and go out when the connection is back |
| **Tells of a power loss** | Its modem sends a last note when the 12V supply goes, on a small capacitor, and another when the supply is back. The Server makes an email of it once [Route #6](NOTEHUB_ROUTES_SETUP.md#step-8-create-route-6--powertoserverrelay-optional) is set up. From v2.4.0 on |
| **Frees a stuck modem** | After 3 hours without contact with Notehub (longer on a low battery) it asks the modem to connect, and after 24 hours it restarts the modem. From v2.4.0 on |
| **Looks for firmware** | Every 10 minutes on grid power, every hour on solar. See the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md) |
| **Restarts itself** | If the program hangs for 30 seconds (watchdog) |

### On a Battery

A solar Client that knows its battery voltage saves power as the battery goes down (values for a 12V battery, doubled for a 24V one):

| State | Below | Back at | What changes |
|-------|-------|---------|--------------|
| ECO | 12.0V | 12.4V | Samples half as often |
| LOW POWER | 11.8V | 12.3V | Samples a quarter as often. Relays stay as they are |
| HIBERNATE | 11.5V | 12.2V | No readings. Relays off. Takes no command, but still takes a new configuration. It wakes by itself when the battery recovers |

**With a SunSaver** these are the battery's voltages from v2.8.0 on. Up to v2.7.1 the Client reads every voltage of the charger 3.3% too low ([the voltage scale](../../TankAlarm-112025-Client-BluesOpta/README.md#the-voltage-scale)), so each state begins and ends 0.4V higher at the battery: HIBERNATE at 11.9V, which was two days before the charger switched LOAD off at the Silas site in December 2026.

A SunSaver with its factory settings switches its LOAD output off at 11.5V and on again at 12.6V. A Client that runs from LOAD goes off with it, so from v2.8.0 on it does not reach HIBERNATE: it reads its tanks until the charger switches it off, a quarter as often under 11.8V. Two texts tell of it before: that the battery is critical, under 11.8V, and that LOAD is about to go off, within 0.2V of that voltage ([the charger's alerts](../../TankAlarm-112025-Client-BluesOpta/README.md#solar-charger-monitoring-sunsaver-mppt)). When LOAD is back, the Client starts in the normal state. A Client that is wired to the battery itself goes on to HIBERNATE.

A change of state takes three battery readings in a row that ask for it, so a single reading that is off (a dip while the modem sends, a late reply of the charger) changes nothing. A SunSaver is read every minute, so a change takes 2 to 3 minutes, and 10 to 15 in HIBERNATE, where the Client wakes every 5 minutes. A voltage divider is read every 5 minutes, and every 10 in LOW POWER and HIBERNATE, so a change takes 10 to 15 minutes, or 20 to 30. On the way down, readings that do not agree take the Client to the mildest of the states they ask for. On the way back it goes one state at a time: from HIBERNATE to normal in about 20 minutes with a SunSaver, in about an hour with a divider. After a restart the Client begins in the normal state and needs the same three readings to leave it, on an empty battery too. Up to v2.6.0 the Client counts its own looks at a reading, so a single low reading is enough to put it into HIBERNATE, also at a start.

A Client in HIBERNATE looks for a new configuration as often as in the other states. So a setting that put it to sleep by mistake, such as a voltage divider that reads too low, can be put right from the Server. The Notecard connects only every 12 hours there, so the configuration can take that long and an hour more. The Server asks again every hour and logs *failed* after five tries; the Client takes the configuration all the same, and *applied* follows in the Transmission Log. It takes each copy that the Server sent in the meantime as well, one an hour on solar power, and answers each with a short connection of its own. What the configuration says about the sensors waits until the Client leaves HIBERNATE: an alarm that stands stays on the dashboard through the sleep. When the Client wakes, the alarm shows as cleared, as after every new configuration, and is raised again with the first readings if it still holds. Up to v2.6.0 a Client in HIBERNATE takes no configuration until its battery has recovered.

A configuration does not change the state by itself: the battery readings after it do. If it changes a setting by which the Client came into its state (the battery's voltage, the voltage divider with its pin and resistors, the SunSaver with its address and speed, the "Below" limit of the state that the Client is in), the Client judges its next nine readings as a Client in the normal state would. Three in a row at 11.5V or more then take it out of HIBERNATE without the wait for 12.2V, into the state that fits them, or into the lowest of those states if the three do not agree. The readings that are left of the nine can take it further up in the same way. From the first change to a worse state on, or once the Client is in the normal state, the usual limits count again. A battery that really is low stays where it is. After any other configuration, also one with a new "Back at" limit or a new "Below" limit of another state, the Client wakes at the "Back at" voltage as usual. A 24V battery that has sunk to 17V or less is still taken for one after a configuration, unless that configuration changes the battery's voltage or what the battery is read with.

A Client that can no longer read its battery goes back to the normal state, and tells the Server with the Notecard's next connection: its SunSaver has not answered five polls in a row, and there is no voltage divider. A SunSaver that the Client has just connected to anew, after a configuration with another address, speed or time-out for it, has the same five polls to answer first, and the Client keeps its state until then. Once the Client reads its battery again, it needs the three readings to leave the normal state, as after a restart.

From v2.4.0 on the firmware also makes the Notecard connect less often in these states: every 4 hours in ECO, every 12 hours below that. Up to v2.3.1 the Notecard connects every hour, but the Client reads new configurations only every 4 or 12 hours.

When a Client goes into HIBERNATE, the Server sends a text and an email: "North Site: battery too low (11.4V), no tank readings until it recovers." With firmware up to v2.4.0 on the Server they were lost as a rule: the ones about the critical battery, a minute earlier, held them back. The other changes of state, and the way out of HIBERNATE, bring no text.

### The USER Button

Pressing the **USER** button on the Opta makes the Notecard connect at once. On a solar Client in its normal state it then stays connected for 30 minutes. From v2.5.0 on the press also makes the Client look for a firmware update, at once and for the next 30 minutes ([more](FIRMWARE_UPDATE_GUIDE.md#step-3-wait)). New configurations it still reads at its usual times, so a change you send from the office can take up to an hour. A restart (the RESET button) makes it report at once.

The Client reads the button each time it wakes, and takes a press that it has seen twice in a row. So hold the button down for about a second on grid power and in the normal state, 10 seconds in ECO, a minute in LOW POWER, and up to 10 minutes in HIBERNATE. Another press within 30 seconds is ignored.

---

## 6. Install It at the Site

### Before You Leave

- [ ] The Client shows the right readings on the bench, compared with a loop meter
- [ ] An alarm arrives by text and email ([how to test it](QUICK_START_GUIDE.md#step-6-check-the-whole-path))
- [ ] Its configuration is saved as a file (**Download JSON**)
- [ ] It runs the signed firmware, and Notehub shows its version
- [ ] You have cellular coverage at the site (check with a phone on the same network)

### Mounting

- [ ] Enclosure closed and weatherproof, in the shade, cable glands tight
- [ ] Antennas outside a metal enclosure, upright, away from each other and from metal
- [ ] Supply fused with 2A close to the battery or power supply
- [ ] Sensor cable shielded for runs over 10 ft, the shield earthed at **one** end, away from mains cables
- [ ] Strain relief on every cable

Work near fuel tanks follows the rules for hazardous areas. Neither the Opta nor the A0602 is approved for use in one. Mount the enclosure outside it, and choose sensors and barriers that are approved for the tank.

### Check on Site

1. Switch on and wait for the Client's report on the dashboard (use a phone or call the office).
2. Compare the level with a dipstick. Enter the measurement on the **Calibration** page if they differ.
3. In Notehub, open the Client under **Devices** and look at **Signal Strength (Bars)**. With one bar or none, move the antennas before you leave. The dashboard is no help here: it shows a weak signal only, and only after the next daily report.
4. On a solar site, check the battery voltage and the panel's data on the dashboard after the first sunny hour.
5. Write down the tank, the sensor's serial number and range, the mount height and the device UID.

---

## 7. Troubleshooting

### Building and Uploading

| Message | Cause |
|---------|-------|
| `ArduinoJson.h`, `Notecard.h`, `ArduinoRS485.h`, `ArduinoModbus.h`, `OptaBlue.h` or `TankAlarm_Common.h`: *No such file or directory* | That library is missing: [list of libraries](QUICK_START_GUIDE.md#step-2-install-the-tools) |
| An `#error` about MCUboot | The build flag is missing: [build command](FIRMWARE_UPDATE_GUIDE.md#part-3-build-it-yourself) |
| The port is not there | A USB cable without data lines. On Linux your user must be in the group `dialout` |
| The upload does not start | Press RESET twice quickly. The Opta then waits for firmware |
| After the upload only a DFU device appears | The Client only accepts signed firmware now: [see here](FIRMWARE_UPDATE_GUIDE.md#after-a-usb-flash-the-client-only-shows-up-as-a-dfu-device) |

### On the Serial Port

| Line | Meaning |
|------|---------|
| `ERROR: QSPI partition 4 not found - board not provisioned for MCUboot layout.` | The Client runs but keeps no settings. Do the [provisioning](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md) |
| `WARNING: No Product UID configured!` | It cannot connect to Notehub. Build with your Product UID |
| `Notecard unavailable - entering offline mode` | The Notecard does not answer over I2C: check the side connector and the module's supply. The Client goes on measuring and tries again by itself |
| `A0602: managed bootstrap FAILED` | The A0602 was not found: side connector, its own supply |
| `WARNING: CL ch0 possible mA clipping` | The sensor gets too little voltage near the top of its range: use [loop power B or C](WIRING_DIAGRAM.md#3-4-20ma-sensors-on-the-a0602) |
| `Rate limit: ... suppressed` | The alarm repeated too soon and was not sent again |
| `Warning: Solar charger initialization failed` | No answer on RS-485: A and B, the MRC-1's supply switch, the slave ID. See [Battery Voltage](WIRING_DIAGRAM.md#5-battery-voltage) |

You can also read a Client's recent messages from the office: **Server Settings → Serial Monitor**, add the Client, **Request Logs**.

### On the Dashboard

| What you see | Look at |
|--------------|---------|
| The Client does not appear | Notehub first: is the device there, and does it send `telemetry.qo`? Then Route #1, and whether the Server is paused |
| The Client does not confirm a new configuration | Route #2, and the time it needs (up to two hours on solar, longer with a low battery) |
| `0` or a fault for a 4-20mA sensor | Loop open or not powered: polarity, the A0602's supply, the **Sensor Loop Power** setting |
| Level off by a constant amount | **Sensor Mount Height** |
| Level off by a percentage | **Sensor Range** or **Fluid Type**, then [calibrate](SENSOR_CALIBRATION_GUIDE.md) |
| Nothing for more than two days | Supply, antenna, coverage. The Server sends one text when a Client has been silent for 49 hours |

More: [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md).

---

## Related Documents

- [Wiring Guide](WIRING_DIAGRAM.md)
- [Client MCUboot Provisioning Guide](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md)
- [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md)
- [Relay Control Guide](RELAY_CONTROL_GUIDE.md)
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md)
- [Notecard request reference](https://dev.blues.io/api-reference/notecard-api/introduction/) (Blues)
