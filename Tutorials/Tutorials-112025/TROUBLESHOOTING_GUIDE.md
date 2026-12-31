# Troubleshooting Guide

**Find the part that fails, then repair only that part**

*Checked against firmware v2.3.1, December 2026*

- [1. Follow the reading](#1-follow-the-reading)
- [2. Is it a fault at all?](#2-is-it-a-fault-at-all)
- [3. A Client does not report](#3-a-client-does-not-report)
- [4. Notecard and cellular connection](#4-notecard-and-cellular-connection)
- [5. Power and restarts](#5-power-and-restarts)
- [6. Readings are wrong](#6-readings-are-wrong)
- [7. An alarm, a text or an email is missing](#7-an-alarm-a-text-or-an-email-is-missing)
- [8. Too many alarms](#8-too-many-alarms)
- [9. A configuration does not arrive](#9-a-configuration-does-not-arrive)
- [10. The Server's pages do not open](#10-the-servers-pages-do-not-open)
- [11. Messages on the serial port](#11-messages-on-the-serial-port)
- [12. Asking for help](#12-asking-for-help)

Relays, firmware updates, routes, calibration, backups and unload reports have their own lists: [Relays](RELAY_CONTROL_GUIDE.md#troubleshooting), [Updates](FIRMWARE_UPDATE_GUIDE.md#troubleshooting), [Routes](NOTEHUB_ROUTES_SETUP.md#troubleshooting), [Calibration](SENSOR_CALIBRATION_GUIDE.md#8-troubleshooting), [Backups](BACKUP_RECOVERY_GUIDE.md#9-troubleshooting), [Unloads](UNLOAD_TRACKING_GUIDE.md#when-it-does-not-work).

---

## 1. Follow the Reading

Every reading and every alarm travels this chain:

```text
Sensor ─► Client ─► its Notecard ─► Notehub ─► Route #1 ─► the Server's Notecard ─► Server ─► web pages
                                                                                      │
                                       phone, mailbox ◄─ Route #4 / #5 ◄─ Notehub ◄───┘
```

Look from the start of the chain. The first place where it is missing is the one to repair.

| Question | Where to look | If not |
|---|---|---|
| Does the Client measure? | Its serial port, or from the office: **Server Settings → Serial Monitor**, add the Client, **Request Logs** | [Section 6](#6-readings-are-wrong), [Section 5](#5-power-and-restarts) |
| Does Notehub get it? | [notehub.io](https://notehub.io), **Events**: `telemetry.qo`, `daily.qo` or `alarm.qo` from the Client | [Section 4](#4-notecard-and-cellular-connection) |
| Does the route pass it on? | Open the event: its route log must show an answer from 200 to 299 | [Routes guide](NOTEHUB_ROUTES_SETUP.md#troubleshooting) |
| Does the Server read it? | The **Unpause** button must not be in the menu. **Serial Monitor** shows the Server's own log | [Section 10](#10-the-servers-pages-do-not-open), or its Notecard: [Section 4](#4-notecard-and-cellular-connection) |
| Does it send the text or email? | **Server Settings → Transmission Log** | [Section 7](#7-an-alarm-a-text-or-an-email-is-missing) |
| Does the message leave Notehub? | **Events**: `sms.qo` or `email.qo` from the Server, and its route log | [Routes guide](NOTEHUB_ROUTES_SETUP.md#troubleshooting) |

A USB cable and the Serial Monitor of the Arduino IDE (**115200 baud**) show what a device does right now. Only one program can use the port at a time.

---

## 2. Is It a Fault at All?

The system is quiet by design, to save battery and data. These are normal:

| What you see | Why |
|---|---|
| A reading is hours old | A Client sends its readings once a day, at an alarm, and when a value has moved by *Report on Change*, which is off unless you set it. Press **Update** on the card for a fresh one |
| **Update** takes long | A Client looks for requests every 10 minutes on grid power. On solar it can take up to two hours, and longer with a low battery |
| An alarm starts late | It needs three readings in a row past the limit. With 30 minutes between two readings that is an hour or more |
| An alarm goes on although the level is back | It ends when the reading is 2 units inside the limit for three readings |
| No second text | One alarm sends one text, and a reminder every 6 hours |
| Everything is empty after the first start | A new Server starts paused. Press **Unpause** |

---

## 3. A Client Does Not Report

After 49 hours without a word the Server marks a Client as stale and sends one text, and one more when the Client reports again. (Up to v2.6.0 the first text came again an hour after every restart of the Server, for as long as the Client stayed silent.) From v2.5.0 on the daily email tells sooner: its subject names each site whose last reading is a day old or more, after **NO NEW READING**.

1. **Notehub, Devices:** when was the Client there last?
   - *Never:* it does not know its project, or has no coverage. If its serial output says `WARNING: No Product UID configured!`, the firmware was built without one: [Config Files Guide](CONFIG_FILES_GUIDE.md).
   - *Some time ago:* power, antenna or coverage. Go on with 2.
   - *Just now:* the fault is behind it. Look at Route #1 and at the Server.
2. **Was the battery going down?** Look at the last `VIN` on its card and at its panel badge on the site page. At 11.5V the Client stops measuring (from v2.5.0 on the Server sends a text about it, "battery too low, no tank readings until it recovers", with the voltage), and at that voltage a SunSaver with its factory settings switches its LOAD output off, and with it a Client that runs from LOAD. Up to v2.7.1 a Client reads its SunSaver's voltages 3.3% too low: it stops measuring at 11.9V at the battery, and every voltage that it gave of the charger is that much under the battery's. From v2.5.0 on a text tells of that before it happens where the Client gets it out in time, and the charger's badge on the site page then says **near LOAD cut-off**. No text does not rule it out: the battery can fall through the last 0.2V (0.1V with a lithium battery) between two polls, the power can go before the note has left, and a Client that never read a current on LOAD says nothing of LOAD. The Client comes back by itself when the battery recovers. From v2.5.0 on **Charger Log** on the site page then shows what the battery and the panel did meanwhile, by the SunSaver's own log, and the next daily email has a line about it.
3. **Did its supply go?** From v2.4.0 on the Client's modem says so. In Notehub, look for an event `_health.qo` of the Client with `{usb-disabled}` in its text. With [Route #6](NOTEHUB_ROUTES_SETUP.md#step-8-create-route-6--powertoserverrelay-optional) the Server sends an email, and the **Transmission Log** has an entry `power`.
4. **At the site:** measure the 12-24V at the Client's terminals, look at both antennas and their plugs, and press **RESET**. A Client reports right after its start.

---

## 4. Notecard and Cellular Connection

First find out which of the two it is.

**The Opta does not reach its Notecard.** The serial port says `Notecard unavailable - entering offline mode`. The Notecard sits in the Blues Wireless for Opta module and speaks with the Opta through the side connector.

- The module needs its own 12-24V.
- Switch the supply off, push the modules together until they latch, and switch it on again.
- Test it with the [I2C Utility](I2C_UTILITY_GUIDE.md).

The Client goes on measuring meanwhile. It keeps its messages and sends them later.

**The Notecard does not reach the network.** Notehub shows no contact, and the I2C Utility's `d` command shows `bars` 0 in the answer of `card.wireless`.

- Both cellular antennas must be connected, and outside of a metal enclosure.
- Try the Client in another place, or a better antenna. The Notecard shows 0 to 4 bars. With one bar or none, messages arrive late.
- From v2.4.0 on the firmware also does something about it itself: after 3 hours without contact (longer on a low battery) the Client asks the Notecard to connect, and after 24 hours it restarts it. When it is over, the **Transmission Log** has an entry `out_of_contact` with the hours and, in braces, the Notecard's own words for the reason.
- The SIM and its data are built into the Notecard. There is no card to insert and no carrier setting (APN) to enter.
- Blues keeps [its own checklist](https://dev.blues.io/support/troubleshooting-notecard/).

**The Server's Notecard is on cellular although it has WiFi.** A Notecard that was given a WiFi network uses it first, and cellular when WiFi fails. Up to v2.8.0 it then stayed on cellular after the WiFi was back, until the Server and its Blues expansion were switched off and on: the Server keeps one connection to Notehub open, and the Notecard tries WiFi again only when it connects anew. A Server's network was away for three minutes one night, and its Notecard was still on cellular in the morning.

- Later versions give that connection a length of four hours on a Notecard that uses WiFi. It then ends by itself, and the next one tries WiFi first: the Notecard is back on WiFi about four hours after it fell back. If WiFi is still away then, it tries again four hours later.
- The Server says what it found once per start, on the serial port and on its **Serial Monitor** page: [the lines](#11-messages-on-the-serial-port). It asks the Notecard at each start and every five minutes after, until the connection has its length.
- To have it back on WiFi at once, switch the supply of the Server and the expansion off and on.
- More, also what it costs and how to take the length off again: [Server README](../../TankAlarm-112025-Server-BluesOpta/README.md#the-notecard-on-wifi). The Viewer does the same.

---

## 5. Power and Restarts

**Nothing lights up.** Measure at the Opta's **+** and **-** terminals: 12-24V, and not less than 10.2V. Check the fuse and the polarity. Take the expansion modules off and try the Opta alone.

**It works on USB but not at the site.** USB feeds the Opta only. The A0602 and the Blues module each need 12-24V at their own terminals: see [Power](WIRING_DIAGRAM.md#2-power).

**It restarts again and again.** The first line of every start is `Tank Alarm Client 112025 v...` or `Tank Alarm Server 112025 v...`.

- The supply gives way when the Notecard sends. Measure while it does. Long thin wires are a common cause.
- After `FATAL: Prolonged I2C failure on all buses. Forcing reset.` it starts again within 30 seconds: neither the Notecard nor the A0602 has answered for a while. Check their supply and the side connectors.
- A Server without a network restarts itself up to six times, five minutes apart, and then stops doing so.

**The settings are gone after a restart** (Client): `ERROR: QSPI partition 4 not found` on the serial port. The Client was never prepared: [provisioning](CLIENT_MCUBOOT_PROVISIONING_GUIDE.md).

---

## 6. Readings Are Wrong

For a 4-20mA sensor look at its card first: at the **mA**, or at the word beside **FAULT**. That tells the sensor from the settings.

| On the card | Meaning |
|---|---|
| **FAULT** `under_range` | Below 3.6mA the loop is open: a wire, the polarity, or the loop has no power |
| **FAULT** `over_range` | Above 21mA: a short circuit, or a pressure over the sensor's range |
| **FAULT** `read_fail`, `config_nack`, `pwm_nack` | The A0602 does not answer, or not in full: its supply, then the side connector |
| **FAULT** `bad_range` | The **Sensor Range** ends at or below its start, or range and mount height give no level |
| **FAULT** `stuck` | The level stands still: see **"Sensor stuck"** below |
| 4.0 mA | Empty tank or no pressure (for an ultrasonic sensor: the shortest distance, so a full tank) |
| Between 4 and 20 mA | The sensor works. If the level is wrong, it is the settings |
| Stuck near a value below 20 mA while the tank fills | Too little voltage for the sensor: use [loop power B or C](WIRING_DIAGRAM.md#3-4-20ma-sensors-on-the-a0602) |

A Client up to v2.3.1 with several of these sensors names the reason of the one that it read last: `ok`, or another sensor's fault. It has no word for `bad_range` and `stuck` and says `ok` for them.

**No reading from any sensor of the A0602:** its supply, then the side connector. On the serial port: `A0602: managed bootstrap FAILED`. The yellow lights of the module do not show whether a sensor is connected: with loop power A or B the Client switches a channel's light on while it measures it.

**The mA is right, the level is not:**

- Off by a constant amount: **Sensor Mount Height**.
- Off by a percentage: **Sensor Range**, its unit, or **Fluid Type**.
- An ultrasonic sensor whose range is in meters or feet: up to v2.3.1 the Server takes the range as inches and shows a nearly full tank all the time. The Client's alarms are right.
- Then [calibrate](SENSOR_CALIBRATION_GUIDE.md).

**It jumps around:** loose terminals, a pump or its cable beside the sensor cable, liquid splashing. Use a shielded cable, grounded at one end.

**"Sensor stuck":** ten readings in a row that differ by less than 0.05. A tank that nobody uses does that too. Switch **Stuck Sensor Detection** off for it. Up to v2.3.1, switch it off for every float switch: it holds the alarm back.

**A solar Client shows no battery voltage, from its first minute on a new version:** on the dashboard its RS-485 state reads **NEVER OK err=to ... reg=0x9**. Firmware v2.5.0 to v2.7.0 sends each request to the SunSaver the moment the answer before it has come, and a SunSaver behind its MRC-1 may not hear that one: the Client then gets the first value of every poll and no other, and a poll counts only with all four. Tank readings and tank alarms go on; the battery's voltage, the power saving on a low battery and the battery, charger and panel alarms do not. Update the Client to v2.7.1, which lets the line rest before each request. If the state reads **NEVER OK** with `reg=0x8`, no request is answered at all: see the wiring, the MRC-1's supply switch and the slave ID in [Battery Voltage](WIRING_DIAGRAM.md#5-battery-voltage).

**Float switches and pulse sensors** on the Opta's own inputs are not read up to v2.8.0: see [Known limitations](../../README.md#-known-limitations). **0-10V sensors** on them read about 8% low up to v2.3.1.

---

## 7. An Alarm, a Text or an Email Is Missing

1. **Is the alarm on the dashboard?**
   - *No:* the reading must be past the limit three times in a row. Look at the limits in **Edit Config**, and check that the Client took this configuration ([Section 9](#9-a-configuration-does-not-arrive)).
   - *Yes:* go on.
2. **Is the message in the Transmission Log?**
   - *No:* the Server did not want to send one:
     - The **SMS Alerts** box of the alarm is not ticked. It counts for emails too.
     - Nobody is set up for this alarm on the **Contacts** page, or the number is not complete (`+15551234567`).
     - The person has replied STOP. The Contacts page lists them under the opt-outs.
     - The reminders for this alarm are snoozed.
     - The limit is reached: two texts per sensor and hour, five minutes apart.
     - It was a sensor fault. Faults show on the dashboard only.
     - Firmware up to v2.3.1: the Server read the alarm before its Notecard had the time, as can happen after a long power failure. Such an alarm got no message and no reminder.
   - *Yes:* it left the Server. Go on.
3. **Notehub, Events:** open the `sms.qo` or `email.qo` and read its route log. Route #4 brings texts to Twilio, route #5 emails to SendGrid or your Google script. The Twilio console shows whether the text was delivered.

**Test it without an alarm:** **Send Test SMS** and **Send Test Email** on the Server Settings page.

**A reply does nothing** (STOP, START, SNOOZE): a reply comes back through Twilio and Notehub, as Step 3 of the **SMS Setup Guide** (`/sms-setup`) sets it up.
1. **Twilio, messaging log:** did the reply come in? If not, it never reached Twilio: look at the number that it was sent to.
2. **Notehub, Events:** is there an `sms_inbound.qi` of the Server at that time?
   - *No:* Twilio kept the reply. Look whether the number is a sender of a **Messaging Service**: such a service comes before the number's own setting, and with its inbound messages on **Receive the message** it calls no webhook at all. Set it to **Defer to sender's webhook**. Otherwise the number's **A message comes in** does not name the Function, or the Function could not pass the reply on: check its four constants, and look in Twilio's error log for an error that stopped it.
   - *Yes:* the Server had it. It answers SNOOZE and UNSNOOZE only for a number on the **Contacts** page, and it pauses only the reminders of an alarm that texts this number. With no such alarm it says so.

**The daily email is missing:** its time and recipients are on the **Contacts** page. The Server must have been running and online at that time. **Firmware up to v2.3.1 sends none at all when the Server started before its Notecard had the time**, as at its first start and after a long power failure: restart the Server once it is online, or save another time on the Contacts page.

**The daily email comes an hour early or late, or its times are an hour off:** look at **Time Zone** and **Daylight Saving Time** under *Daily Report* on the **Contacts** page. Up to v2.5.0 the Server's clock does not change by itself: tick **Observe DST** in spring and untick it in fall.

**The daily email shows the same reading as the day before:** it has the last reading that came, and there has been none since. From v2.5.0 on the email says so: each reading with the time at which it was taken, one of a day or more marked **NO NEW READING**, and its site named in the subject. (Up to v2.4.0 nothing tells it from a new one: look at the time on the sensor's card.)
   - Nothing comes from the Client any more: go on with [Section 3](#3-a-client-does-not-report).
   - It comes every day, for a Client that reports: its **Client Data Send Time** is T-0:00, so its report reaches the Server after the email has gone. Set it to an hour or two.
   - The subject says it and the lines of the email do not: the script that lays out the email is an older one. Take the one from the **Email Setup Guide** (`/email-setup`), and deploy it as a new version of the same deployment.

---

## 8. Too Many Alarms

- **A level that swings around the limit:** the alarm ends 2 units inside the limit. A bigger distance (`hysteresis`) can be set [from the browser](ADVANCED_CONFIGURATION_GUIDE.md#settings-without-a-field), or move the limit.
- **Unsteady readings:** repair the wiring first ([Section 6](#6-readings-are-wrong)).
- **Reminders every 6 hours:** **Snooze Reminders** on the card, or answer the text with SNOOZE.
- **The text that a Client is stale, more than once:** up to v2.6.0 it came again an hour after every restart of the Server, for as long as the Client stayed silent. From v2.7.0 on the Server sends it once for each silence, so there is nothing to snooze: a SNOOZE that answers it is told so.
- **Texts about something nobody can change now:** untick **SMS Alerts** for that alarm. The dashboard still shows it.

---

## 9. A Configuration Does Not Arrive

**Has the Client taken it?** Open **Transmission Log**, type *Config*: *outbox* means sent, *applied* means that the Client has confirmed it. The configuration page says the same when you load the Client. Up to v2.3.1 only the Server's log tells you: **Serial Monitor**, "Config ACK received".

| What you see | What it means |
|---|---|
| Sent less than two hours ago | Normal on solar. On grid power, wait 10 minutes |
| Sent long ago, not confirmed | Route #2 in Notehub: open the `command.qo` of the Server and read its route log. If it was passed on, the Client has not been online since |
| The Client's last report says CRITICAL_HIBERNATE, or a critical battery | In its lowest power state (below 11.5V) the Client's Notecard connects only every 12 hours, so a configuration can take that long and an hour more. The Server logs *failed* after five hours; the Client takes the configuration all the same, and *applied* follows. Up to v2.6.0 a Client takes no configuration there until the battery is back at 12.2V. If the battery is good and only a voltage divider reads too low, see [Wiring](WIRING_DIAGRAM.md#over-a-resistor-divider): with the corrected configuration the Client wakes after three readings of 11.5V or more, which takes 20 to 30 minutes with a divider |
| **Retry Send to Notecard** is offered | The Server's own Notecard did not take it. Press it, and look at **Notecard Status** in the settings |
| *Failed* in the Transmission Log | The Server has tried five times, once an hour, and has given up. Repair the connection, then save the configuration again |
| Confirmed, but the Client behaves as before | Up to v2.3.1 the Client keeps a value that you *remove*: a limit you untick, a relay you delete. Set it to a harmless value instead, for example a high limit above the tank's top |

A configuration can hold 8 sensors and about 4,000 characters.

---

## 10. The Server's Pages Do Not Open

1. Type `http://` in front of the address. `https://` does not work.
2. Be in the same network. A phone on mobile data cannot reach it.
3. Find the address. In the router's list, or on the serial port:

   ```text
   Initializing Ethernet... ok
   ...
   Local IP Address: 192.168.1.42
   ```

   With DHCP the address can change after a power cut. Reserve it in the router, or set [a fixed one](ADVANCED_CONFIGURATION_GUIDE.md#a-fixed-address-for-the-server). If the router gives none, the Server cannot be reached until it does.
4. Look at the lights at the Ethernet socket. None: cable, or the port at the switch. The Opta gets no power through this cable (no PoE).
5. Wait. After a USB flash the network can need ten minutes. During an FTP backup no page answers.

**While the pages are away the Server still works:** it takes readings and sends texts and emails through its Notecard.

**The login page comes back again and again:** only one login is valid at a time. Somebody else signed in, or the Server restarted. After five wrong PINs it locks for 30 seconds.

**Forgot the PIN?** See [First Login](SERVER_INSTALLATION_GUIDE.md#5-first-login).

**One page stays empty or looks odd:** [If a page does not work](DASHBOARD_GUIDE.md#if-a-page-does-not-work).

---

## 11. Messages on the Serial Port

The Client's most common messages are in the [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md#on-the-serial-port). Some more:

| Client | Meaning and cure |
|---|---|
| `I2C: sustained dual failure` | Neither the Notecard nor the A0602 answers. Supply or side connectors |
| `I2C: all current-loop sensors failing` | Only the A0602 does not answer. Its supply |
| `Sensor failure detected for monitor ...` | Five readings in a row failed. See [Section 6](#6-readings-are-wrong) |
| `Stuck sensor detected for monitor ...` | See **"Sensor stuck"** there |
| `WARNING: hub.set failed: ...` | The Notecard refused its settings. The text behind it says why |
| `Notehub not reached for 3 h: asking for a sync ...` | The Notecard answers, but has no contact with Notehub: [Section 4](#4-notecard-and-cellular-connection) |
| `Notehub not reached for 24 h: restarting the Notecard` | The same, for a day |
| `WARNING: the Notecard's power-loss alert was not set (card.voltage)` | The Notecard was busy. The Client sets it again at its next start |
| `Saved configuration could not be read: running on defaults, which are not saved` | The flash did not answer. The saved configuration is still there: press RESET. If the message comes back, send the configuration again from the Server |
| `Failed to write config` | The flash did not take the new configuration. The Client works with it until the next restart. If it happens again, the flash is failing |
| `Config ACK failed — keeping config.qi for retry` | The Notecard was busy. The Client confirms the configuration later |
| `Solar: requests right after an answer go unheard; the line now rests ... ms before each request` | From v2.7.1 on. Requests that followed an answer of the SunSaver brought nothing back (one, before the Client has read the charger after its start; three in a row after that), and the Client now waits longer before each request (200, 800 or 1000 ms where it is built with 50). Nothing to do at 200. At 800 and 1000 it reads less of the charger beside the battery's values: look at the RS-485 wiring and the MRC-1. The rest is back at 50 after the Client's next start |

| Server | Meaning and cure |
|---|---|
| ` FAILED - Could not configure Ethernet via DHCP!` | No answer from the router: cable, switch, router |
| ` WARNING - No network cable connected!` | As it says. Texts and emails still go out |
| `WARNING: Network link lost!` | The cable or the switch. The Server looks for the network again by itself |
| `WARNING: Product UID not configured!` | Enter it under **Server Settings**, **Blues Notehub** |
| `Notecard uses WiFi: its sessions now end after 240 minutes, so it goes back to WiFi after an outage` | Not a fault. The Server has given the Notecard's connection its length. Without `now`: the Notecard had it already. See [Section 4](#4-notecard-and-cellular-connection) |
| `Notecard has no WiFi network set up by name and is not on WiFi now: its sessions are left as they are (asked again every 5 minutes)` | Not a fault on a Server that uses cellular alone. On one that should be on WiFi, the Notecard names no network, and was on cellular or still connecting when the Server asked. If it is on cellular, switch the supply of the Server and the expansion off and on. Once it is on WiFi, the line above follows within five minutes. If it does not, although Notehub shows the Notecard on WiFi, give it the length by hand: [Server README](../../TankAlarm-112025-Server-BluesOpta/README.md#the-notecard-on-wifi) |
| `Notecard gave no answer about its WiFi: asked again in 5 minutes` | The Notecard was busy. The Server asks again by itself |
| `Notecard uses WiFi but refused a session length of 240 minutes: asked again in 5 minutes` | The Notecard answered the setting with an error and stays as it was: after a WiFi outage it has to be switched off and on. The Server asks again every five minutes |
| `ERROR: Cannot dispatch config - Product UID not set in Server Settings` | The same |
| `Filesystem mount failed, flash left as it is` | The flash did not answer. The Server runs without its settings until the next start. Press RESET |
| `Saved server configuration could not be read: running on defaults, which are not saved` | The settings are still there: press RESET. **Do not save any settings before that,** as this would replace them |
| `WARNING: Sensor capacity full` | More than 64 sensors: the oldest record made room for a new one |
| `WARNING: Client metadata full`, `WARNING: Config cache full` | More than 20 Clients: see [Limits of one Server](FLEET_SETUP_GUIDE.md#2-limits-of-one-server) |
| `GitHub check failed: ...` | Harmless. The check for new releases on GitHub does not work yet. Look at the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases) |
| `NWS: ...` | Harmless. The weather service for the temperature compensation of calibrations did not answer |

Unreadable characters: the Serial Monitor is not set to 115200 baud. No output at all: another port, or a USB cable without data lines.

---

## 12. Asking for Help

Open an [issue on GitHub](https://github.com/SenaxInc/SenaxTankAlarm/issues) with:

- the firmware version (first line on the serial port, or **Server Settings → System Status**)
- what you expected and what happened, with times and time zone
- the serial output from the start of the device to the fault
- for a missing message: what each step of [Section 1](#1-follow-the-reading) showed
- what was changed before it began

> ⚠️ Issues are public. Remove your PIN, tokens, passwords, phone numbers and email addresses from logs and pictures.

For the Notecard and Notehub there is the [Blues forum](https://discuss.blues.com/).
