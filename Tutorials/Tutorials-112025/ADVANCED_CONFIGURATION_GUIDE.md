# Advanced Configuration Guide

**Settings that the pages do not show, values for your own build, and what to consider with many sensors**

For firmware v2.3.1 (December 2026).

Every field of the pages is explained elsewhere: the Client's in the [Client Installation Guide, section 4](CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard), the Server's in the [Server Installation Guide, section 6](SERVER_INSTALLATION_GUIDE.md#6-server-settings). Start there. This guide is for what is left.

> ⚠️ Make a backup first ([Backup Guide](BACKUP_RECOVERY_GUIDE.md)), and try a change on one Client before you make it on all. The Client does not check most of the values below.

---

## Contents

1. [Several sensors on one Client](#several-sensors-on-one-client)
2. [How often to measure, how much to send](#how-often-to-measure-how-much-to-send)
3. [Settings without a field](#settings-without-a-field)
4. [Values for your own build](#values-for-your-own-build)
5. [Programs of your own](#programs-of-your-own)
6. [What it cannot do](#what-it-cannot-do)

---

## Several Sensors on One Client

A Client takes up to **8 sensors**: up to six 4-20mA sensors on an A0602 expansion, and 0-10V sensors on the Opta's own inputs. Tanks and gas pressure can be mixed. If a site needs more, add a second Client with the **same Site Name**: the dashboard shows both together.

**A sensor is known by its number**, which stands in its heading on the configuration page (*Sensor #3*). The first sensor gets 1, and each new one the next number that this Client never had. History, calibration, unloads and the choices under **Contacts** belong to the Client's UID and this number, not to the name. So:

- You can remove any sensor. The others keep their numbers, and the number of the removed one is not given out again.
- Going back to an old file with **Import JSON** can bring the number of a removed sensor back. The page then asks before it sends the configuration: the sensor with this number takes over the history, contacts and calibration of the removed one. That is right if it is the same sensor.
- The **Display Number** is only a label. You can change it at any time.

> **Up to v2.5.0** the number is the sensor's place on the page. Add new sensors at the end there, and do not remove one from the middle: all sensors after it move up by one and take over the history and the calibration of their neighbour.

**One setup for many Clients:** set up the first one, press **Download JSON**, then open the page of the next Client, press **Import JSON**, correct **Device UID**, **Site Name** and the names, and save. There is no way to change several Clients at once.

---

## How Often to Measure, How Much to Send

Three fields decide this: **Sample Minutes**, **Report on Change** (per sensor) and the alarm limits.

- **Measuring costs no data.** Only reports do. A shorter interval costs a little power, mostly the 3 to 5 seconds per 4-20mA sensor in which its loop is on.
- **An alarm needs 3 readings in a row.** With 30 minutes between readings the message goes out 60 to 90 minutes after the limit was passed, with 5 minutes after 10 to 15.
- **Charts show what was sent**, not every reading: the daily report, alarms, and each *Report on Change*. For a finer chart set **Report on Change** to 1 or 2 inches.
- **Stuck Sensor Detection counts readings, too:** 10 equal ones in a row. With a short interval a tank at rest can look like a stuck sensor. Switch it off then.

| Site | Sample Minutes | Report on Change |
|------|----------------|------------------|
| Grid power, alarms matter | 5 | 1 to 2 in |
| Solar, tank changes slowly | 30 | 0 (off) |
| Solar, tank that a truck empties | 10 to 15 | 5 in |

What the reports cost: [Cost and data usage](NOTEHUB_ROUTES_SETUP.md#cost-and-data-usage).

---

## Settings Without a Field

Some settings exist in the firmware and have no field on a page. You send them with a few lines in the browser's console.

1. Log in to the dashboard in a browser on a computer, and open the console (F12, **Console**).
2. For a **Client**, paste this with its UID and your changes. It takes the configuration that the Server holds, changes it, and sends it back **as a whole**, because the Server stores exactly what it gets:

   ```js
   const uid = 'dev:864475044123456';
   const { config } = await (await fetch('/api/client?uid=' + encodeURIComponent(uid))).json();

   config.powerEcoEnterV = 12.2;             // a setting of the Client
   config.sensors[0].hysteresis = 1.0;       // a setting of its first sensor

   await (await fetch('/api/config', {
     method: 'POST', headers: { 'Content-Type': 'application/json' },
     body: JSON.stringify({ client: uid, config })
   })).text();
   ```

   `OK` means that it was saved and sent. Any other answer says what happened.

3. For the **Server**:

   ```js
   await (await fetch('/api/config', {
     method: 'POST', headers: { 'Content-Type': 'application/json' },
     body: JSON.stringify({ server: { smsOnClear: true, smsReminderHours: 12 } })
   })).text();
   ```

**When you save the configuration page later**, the Client keeps the settings in the tables below, except `hysteresis`, `daily` and `upload`: the page always sends those with their defaults. The Server's copy loses all of them. After replacing or resetting a Client you have to send them again. Keep your lines in a file.

### Client

| Key | Default | Meaning |
|-----|---------|---------|
| `powerEcoEnterV`, `powerLowEnterV`, `powerCriticalEnterV` | 12.0, 11.8, 11.5 | Battery voltage below which the Client saves power ([the three states](CLIENT_INSTALLATION_GUIDE.md#on-a-battery)). 0 means the default. With a SunSaver, limits of your own from up to v2.7.1 were set by voltages that are read 3.3% too low: the update keeps their numbers, which then act 0.4V lower at the battery, so send them again as they should be ([why](../../TankAlarm-112025-Client-BluesOpta/README.md#the-voltage-scale)) |
| `powerEcoExitV`, `powerLowExitV`, `powerCriticalExitV` | 12.4, 12.3, 12.2 | Voltage at which it goes back. Must be higher than the first |
| `solarCharger.pollIntervalSec` | 60 | Seconds between two questions to the SunSaver. 5 to 3600 |
| `solarCharger.batteryLowV`, `.batteryCriticalV`, `.batteryHighV` | 12.0, 11.8, 15.2 | Limits of the battery alarms with a SunSaver, each lower than the next. Up to v2.7.1: 11.8, 11.5, 14.8, for voltages that are read 3.3% too low. A Client that is updated takes the new defaults, and limits of your own have to be sent again ([why](../../TankAlarm-112025-Client-BluesOpta/README.md#the-voltage-scale)) |
| `solarCharger.alertOnLow` | `true` | Texts and emails for a critical battery, for a LOAD output that is about to go off or went off, and for a panel without sun |
| `solarCharger.alertOnFault` | `true` | Texts and emails for [the SunSaver's own faults](../../TankAlarm-112025-Client-BluesOpta/README.md#the-chargers-own-alarms-and-figures). No effect up to v2.4.0 |
| `solarCharger.alertOnCommFail` | `false` | Alarm when the SunSaver does not answer |
| `solarCharger.slaveId`, `.baudRate` | 1, 9600 | Address and speed of the SunSaver's Modbus connection |
| `vinMonitor.pollIntervalSec` | 300 | Seconds between two readings of the voltage divider |

> **24V batteries:** the page's *Battery Pack Voltage* doubles the defaults of the six power-saving limits, once the battery has read above 17V, but not the SunSaver's three alarm limits. On a 24V battery with a SunSaver set those yourself to twice the values. Otherwise the Client reports every hour that the battery voltage is too high. Firmware up to v2.3.1 doubles none of them: there, set all nine.

### Each Sensor

| Key | Default | Meaning |
|-----|---------|---------|
| `hysteresis` | 2.0 | How far the reading must come back before an alarm ends, in the sensor's unit. 2 is a lot for a sensor of 0 to 15 PSI |
| `daily` | `true` | Whether the sensor is in the daily report |
| `upload` | `true` | `false` stops the reports of its readings. Alarms still go out |
| `trackUnloads` and the other unload settings | off | [Unload Tracking Guide](UNLOAD_TRACKING_GUIDE.md#the-settings) |

### Server

| Key | Default | Meaning |
|-----|---------|---------|
| `smsOnHigh`, `smsOnLow` | `true` | Messages for high and low alarms. `smsOnHigh` also stands for float switches |
| `smsOnClear` | `false` | A message when an alarm is over |
| `smsReminderHours` | 6 | Hours between two reminders while an alarm lasts. 0: none |

They hold for all sensors and for email as well as texts.

### A Fixed Address for the Server

Reserve the address in your router if you can. If you cannot:

1. Make a backup to your FTP server ([Backup Guide](BACKUP_RECOVERY_GUIDE.md)).
2. In `server_config.json` in the backup folder set `"useStaticIp": true`, and `staticIp`, `gateway`, `subnet` and `dns` as lists of four numbers, for example `[192, 168, 1, 50]`.
3. Press **Restore Now**, then restart the Server: it takes its address only at a start.
4. Open its pages at the new address.

Check the four lists twice before the restart. The Server keeps this address also where it does not fit your network, and does not ask the router for another. Its pages can then be opened only from a computer that has an address of the same range.

---

## Values for Your Own Build

If you compile the firmware yourself, you can change some fixed values without touching the sketch. Put the line into `ClientConfig.h` or `ServerConfig.h`, next to the Product UID ([Config Files Guide](CONFIG_FILES_GUIDE.md)):

```cpp
#define DEFAULT_PRODUCT_UID "com.your-company.your-name:tankalarm"
#define UNLOAD_MIN_PEAK_HEIGHT 8.0f
```

| File | Name | Default | Meaning |
|------|------|---------|---------|
| `ClientConfig.h` | `ALARM_DEBOUNCE_COUNT` | 3 | Readings in a row for an alarm, and for its end |
| | `MIN_ALARM_INTERVAL_SECONDS` | 300 | Shortest time between two alarms of the same kind |
| | `MAX_ALARMS_PER_HOUR` | 10 | Per sensor |
| | `SENSOR_STUCK_THRESHOLD` | 10 | Equal readings that make a sensor "stuck" |
| | `UNLOAD_MIN_PEAK_HEIGHT` | 12.0f | Level at which unload tracking starts |
| | `UNLOAD_DEBOUNCE_COUNT` | 3 | Low readings in a row for an unload |
| `ServerConfig.h` | `MAX_SMS_ALERTS_PER_HOUR` | 2 | Texts per sensor |
| | `MIN_SMS_ALERT_INTERVAL_SECONDS` | 300 | Shortest time between two texts for a sensor, or about the same thing of a Client as a whole (its battery, its power state) |
| | `STALE_CLIENT_THRESHOLD_SECONDS` | 176400UL | Silence after which a Client is reported, 49 hours |
| | `SERVER_DOWN_THRESHOLD_SECONDS` | 86400UL | Length of a power cut that the Server reports afterwards, 24 hours |
| | `TANKALARM_WIFI_SESSION_MINUTES` | 240 | Minutes after which a Notecard that uses WiFi ends its connection to Notehub and opens a new one, which brings it back to WiFi after an outage. 15 at the least, or 0 to switch it off (the Notecard is then asked nothing and left as it is, with a length that it already has). A shorter time brings it back sooner, though never within the hour that the Notecard itself waits after a failed WiFi attempt, and costs more data while WiFi is away, about 4 KB for each new connection over cellular: [Server README](../../TankAlarm-112025-Server-BluesOpta/README.md#the-notecard-on-wifi). The Viewer takes the same line in its `ViewerConfig.h` |

These values are part of the program: the next firmware from a release brings the defaults back. Leave the numbers of sensors, Clients and log entries alone. Memory, file sizes and the notes between the devices are laid out for them.

---

## Programs of Your Own

Everything the pages show comes from the Server's API, and a program on the same network can use it. The addresses and an example with `curl` are in the [Server README](../../TankAlarm-112025-Server-BluesOpta/README.md#web-pages-and-api).

- The Server keeps **one** login. When your program logs in, the browser is logged out, and the other way round. For readings every few minutes it is better to add a route in Notehub that sends the Clients' notes to your own system as well.
- Ask at most every 10 seconds or so, one request after the other. The Server answers one at a time and does its other work in between.
- Do not make the Server reachable from the internet for this. It has no HTTPS.

---

## What It Cannot Do

These come up often. The firmware has none of them:

- Alarms on how **fast** a level changes, at certain **times of day**, or on **several sensors together**
- Intervals that change by themselves with the level. The interval only gets longer on a low battery
- **Flow meters** or temperature sensors
- Changing several Clients at once, or templates for them
- More than one A0602 expansion on a Client

---

## See Also

- [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md)
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md)
- [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md)
