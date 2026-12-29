# TankAlarm Dashboard Guide

What each web page of the TankAlarm Server shows, and what its buttons do.

**Applies to:** firmware v2.3.1. Pictures of every page: [Website Preview](../../TankAlarm-112025-Server-BluesOpta/WEBSITE_PREVIEW.md).

| Page | Opened from | What it is for |
|---|---|---|
| [Dashboard](#dashboard) | menu | Current value and alarm of every sensor |
| [Client Console](#client-console) | menu | New clients, one client's details, sites |
| [Site page](#site-page) | "Manage" beside a site | The clients of one site, their firmware, removing one |
| [Client Configuration](#client-configuration) | "Edit Config" | Sensors, alarms, power and report time of a client |
| [Calibration](#calibration) | Client Console | Teaching the server a sensor's true scale |
| [History](#history) | menu | Trends, alarm counts, supply voltage |
| [Contacts](#contacts) | menu | Who gets texts, emails and the daily report |
| [Daily Report Editor](#daily-report-editor) | Contacts, Server Settings | Subject and company line of the daily email |
| [Server Settings](#server-settings) | menu | Notehub, PIN, FTP backup, viewer, state of the server |
| [Serial Monitor](#serial-monitor) | Server Settings | Log lines of the server and of clients |
| [Transmission Log](#transmission-log) | Server Settings | What the server handed to its Notecard |

---

## Signing In

Open `http://<server address>/` in a browser on the same network. The address is on the serial console at the start ("Local IP Address: ...") and in your router's list of devices. The pages use plain HTTP. Keep the server inside your own network or a VPN, and never forward its port to the internet.

- The PIN has exactly four digits. On a server without a PIN, the first login sets it. Change it under **Server Settings → Change Admin PIN**.
- After five wrong PINs the login is locked for 30 seconds.
- **One login at a time.** A login from another browser, or a restart of the server, ends the one before it: that browser goes back to the login page.
- **Logout** ends the session everywhere.

### The "Unpause" Button

A paused server takes no data from its Notecard. The menu then shows **Unpause** on every page. A new server starts paused so that you can set it up or restore a backup first. **Server Settings → Pause Server** pauses it on purpose.

---

## Dashboard

The four figures at the top count the clients, the sensors, the sensors in alarm, and the sensors without a reading for more than 49 hours ("Stale").

Below them stands one section per site. Its dots are the clients of the site: green for online, red for an alarm, yellow for stale or no data. Click a dot for the client's UID, last update, supply voltage and charger link, and for **Edit Config**, **Site Config** and **Remove Client**. (Up to v2.3.1 these details close at the next refresh of the page.)

### A Sensor's Card

| Part | Meaning |
|---|---|
| Type, name, `#` | What is measured, the name from the configuration, and the number you gave the sensor |
| Large value | The last reading: a tank's level in feet and inches (up to v2.3.1 in inches alone for a client's first tank), anything else in its unit, such as psi or rpm. A float switch shows ON or OFF. **FAULT** in red means that the sensor itself fails |
| mA | The raw current of a 4-20 mA sensor |
| Trend line | Up to 90 stored readings (tanks, gas and flow) |
| `+9.3 in/24h` | The change over the 24 hours before the reading. It is left out where there is no reading that old |
| `ALARM: high` | The alarm that is active, on a card with a red edge |
| `Updated 22m ago` | Age of the reading. **Stale** appears after 49 hours |
| `VIN: 12.98V` | Supply voltage of the client, if it measures one and the figure is under 48 hours old |
| `Weak signal (-112 dBm)` | From v2.4.0 on. The client's last daily report came with 1 of 4 bars. A signal that is better is not shown. What to do: [Troubleshooting](TROUBLESHOOTING_GUIDE.md#4-notecard-and-cellular-connection) |

A reading is as old as it says. A client sends its readings once a day with its report, when an alarm starts or ends, when a value has moved by the "Report on Change" amount of its configuration, and when you ask. It does not send every sample it takes.

### Buttons on a Card

- **Update** asks the client for a fresh reading. The card then says "Update requested" with the longest wait. A client on grid power looks for requests every 10 minutes, a solar client every hour. If no answer came in that time, the button reads **Retry Update**.
- **Snooze Reminders** (only during an alarm) stops the repeated messages about this alarm. The alarm stays on the page, and the snooze ends with it. Everybody who gets the alarm is told who snoozed it. Texting SNOOZE does the same.
- **Clear Relay** tells the client to switch off the relays that this sensor's alarm switched on. See [Relay Control](RELAY_CONTROL_GUIDE.md) for what relays can do in this version.

The page refreshes itself every 60 seconds, and every 10 seconds while an update is on its way. That refresh reads what the server already has. Only **Update** reaches the field. When the server does not answer, the cards stay as they are, and the line above them says since when. (Up to v2.3.1 only a short message at the edge of the page says so.)

### The Banner About Firmware

A yellow banner at the top says when a newer version for the server waits in Notehub, and how many clients run an older firmware than the server. You switch the two messages on or off under **Server Settings → Update Policy**. How to update: [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md).

---

## Client Console

- **Client Configuration Tool** opens an empty configuration page.
- **Open Calibration** opens the [Calibration](#calibration) page.
- **Select Client** lists every client. The chosen one shows its site, its latest reading and UID, and **Edit Configuration**.
  - A client marked **STALE** has not been heard for a week. **Approve Deletion** removes it. The server never removes a client that has readings by itself.
  - **Refresh Selected Site** reads the server's own data again. To ask the client for a reading, use **Update** on the dashboard.
  - **Request GPS Location** asks the client's Notecard for its position, which the server uses for weather data.
- **New Sites (Unconfigured)** lists clients that still have the factory configuration. **Configure** opens their configuration page.
  Firmware up to v2.3.1 does not recognise a client that comes straight from the factory: it stands under **Active Sites** as "Opta Tank Site" with the sensor "Primary Tank". Press **Manage Site**, then **Edit Config** there.
- **Active Sites** shows one card per client with the reading that came last. A client with several sensors shows them all on the dashboard and on its site page.

---

## Site Page

**Manage** beside a site opens it. For each client you see the firmware version, the UID, the supply voltage and every sensor with its last reading. Solar clients also have badges for the panel and, from v2.5.0 on, for the charger; press one for its details. What they mean is in the server README under [Solar panel and battery checks](../../TankAlarm-112025-Server-BluesOpta/README.md#solar-panel-and-battery-checks) and [The solar charger](../../TankAlarm-112025-Server-BluesOpta/README.md#the-solar-charger).

- **+ Add Client** opens the configuration page for a client of this site. You need its UID.
- **Edit Config** opens the client's configuration.
- **Expect Update** tells the server which firmware version the client should report soon. Leave the field empty for the server's own version. Until the client reports it, the page shows "OTA pending", and after 26 hours "stalled". It installs nothing: updates are started in Notehub, see the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md).
- **Charger Log** (from v2.5.0 on) stands with a client whose solar charger is heard of. It opens the log that a SunSaver MPPT keeps by itself of its last 30 days or so: for each day the battery's lowest and highest voltage, the amp hours into the battery and out of LOAD, the panel's highest voltage and more, also of days when the client was off. New days come with the daily reports. **Read charger log** asks the client for all of it, and the answer comes with its next check for messages: see the [server README](../../TankAlarm-112025-Server-BluesOpta/README.md#the-chargers-own-log). With server firmware up to v2.7.1 the days of a real charger have no dates (each stands as "Hour" with a large number) and can name a fault that was none; from v2.8.0 on they are read as the first log of a real charger showed them.
- **Remove Client** takes the client off these pages and deletes its configuration from the server, after a question. With FTP on, the server first writes the records of a client that was heard for 30 days or more to the FTP server. When that fails, the message says so and the Serial Monitor page says why (firmware up to v2.3.1 does not tell it). The removal cannot be undone. A client that still runs comes back with its next report. Two things stay: its curves on the History page, until they are 90 days old, and its lines on the [Calibration](#calibration) page, where its sensors are then listed without a site. The lines count again as soon as a client with this UID is set up: **Reset** them if it will have other sensors.

**Client UID Quick Reference** lists the UIDs. Click one to copy it.

---

## Client Configuration

Every field is explained in the [Client Installation Guide, section 4](CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard). In short:

1. Open the page with **Edit Config** or **Configure**, so that the Device UID is filled in and the stored configuration is loaded. **Load from Cloud** loads it again.
2. Change what you need. A client has at most eight sensors. The number in the heading, such as *Sensor #3*, stays with a sensor for good, also when another one is removed. (Up to v2.5.0 it is the place on the page: see [Several Sensors on One Client](ADVANCED_CONFIGURATION_GUIDE.md#several-sensors-on-one-client).)
3. Press **Save to Device**. The server stores the configuration and sends it through Notehub. The client takes it at its next check for messages, within 10 minutes on grid power and within an hour on solar.
4. The line under the buttons says when the client has confirmed it. **Retry Send to Notecard** sends it again if it did not leave the server. The server itself tries again every hour, five times at most.

**Download JSON** and **Import JSON** save and load a configuration as a file, for example to copy it to a second client. Check the Device UID after an import: the file holds the UID of the first client.

---

## Calibration

A measured level and the sensor's current at the same moment make one point. From two points on, the server works out the sensor's real scale and sends it to the client. How to take good points is in the [Sensor Calibration Guide](SENSOR_CALIBRATION_GUIDE.md).

- **Add Calibration Reading** pairs the level you enter with the current that the client reported **last**. The time you enter is only noted. So first press **Update** on the sensor's card, wait for the fresh reading, and then enter the level you measured. The line below **Select Sensor** shows that current and its age. (Up to v2.3.1 it is not shown, and the page keeps the current it had when it was opened: open the page again first.)
- **Calibration Status** shows each calibrated sensor: number of points, fit (R², best near 100 %), slope, how far that is from the one of the sensor's range, and warnings behind the ⚠️ sign, such as too few points or a narrow range. **Drift Analysis** at the end of the page explains the difference.
- **Calibration Log** lists the newest 50 points. A point taken without a valid current is kept but not used.
- **Reset** deletes all points of a sensor. Single points cannot be deleted.

---

## History

| Section | Content |
|---|---|
| Fleet Summary | Number of sensors with history, alarms today and this week, and where data is kept |
| Level Trends | A line per sensor for the chosen range, with **Export CSV** |
| Alarm Frequency | High and low alarms per site |
| Sites & Sensors | Last value, change over 24 hours and a small trend per sensor |
| VIN Voltage History | Supply voltage of the clients |
| Archived Clients | Clients that were written to the FTP server before their removal (only if there are any) |

Things to know:

- The charts show the last 90 stored readings of each sensor, for at most 20 sensors. A longer range in the list, such as a year, does not bring more. Older data is on the server's flash as daily figures and in the FTP archive as monthly ones: see [What the server stores](../../TankAlarm-112025-Server-BluesOpta/HISTORICAL_DATA_ARCHITECTURE.md).
- The browser needs the internet for the charts: it loads the drawing library from `cdn.jsdelivr.net`. In firmware up to v2.3.1 the whole page stays empty without it.
- In firmware up to v2.3.1 the site and sensor lists go back to "All" each time the page loads data.

---

## Contacts

- **+ Add Contact** takes a name, a phone number with country code (`+15555550123`), an email address or both, and the alarms this person gets. To choose from are the sensors whose configuration has an alarm or unload tracking. (Up to v2.3.1 only sensors that have already had an alarm.)
- **With no alarm ticked, the person gets every alarm.** The list then shows **All alarms** beside the name. (Up to v2.3.1 it shows nothing, and the last alarm goes without a question when you press its ×: from then on the person gets every alarm.)
- The boxes **SMS** and **Email Alerts** in the list switch texts and emails for that person.
- **SMS Opt-Out List** and **Email Opt-Out List** show who has texted STOP or unsubscribed. The server sends them nothing. **Remove** takes somebody off the list, but the carrier may still block a number until its owner texts START.
- **Daily Report** sets the time, the time zone and the recipients of the daily email, and with them the server's clock: the times in texts and emails go by it, too. **Daylight Saving Time** says whether that clock changes. *Changes by itself (US dates)* puts it an hour ahead on the second Sunday in March and back on the first Sunday in November. A time zone from US Eastern to US Alaska starts with that: choose *Off* for a place that does not change its clocks, such as Arizona. (Up to v2.5.0 there is the box **Observe DST** instead, to be ticked in spring and unticked in fall. After an update from such a version the clock of a server in one of these zones changes by itself, whether the box was ticked or not.)

A person gets a welcome text when SMS is switched on for them. People can text SNOOZE, UNSNOOZE, STOP, START and HELP. SNOOZE and UNSNOOZE are for the reminders of an alarm: the text that a client is stale comes once and is not repeated. How texts and emails leave the server is set up once: see the [Server Installation Guide, section 7](SERVER_INSTALLATION_GUIDE.md#7-contacts-texts-and-email).

---

## Daily Report Editor

The email itself is laid out by the script or service that receives the server's note. With the script from the Email Setup Guide, these fields take effect: **Email Subject** (`{date}` is replaced), **Company/Organization Name** and **Include Server Name**. The other options are stored and passed on, for a layout of your own.

The email has the last reading of each sensor, also of a client that has gone quiet since. From v2.5.0 on it says when each was read. A reading of a day or more is marked **NO NEW READING**, with how long there has been none, and the subject names its site, as in "Daily Sensor Summary - 2026-12-24 - NO NEW READING: Silas". The subject says so by itself; for the readings in the email, take the script from the Email Setup Guide (`/email-setup`) once more. What to do then: [Troubleshooting](TROUBLESHOOTING_GUIDE.md#7-an-alarm-a-text-or-an-email-is-missing).

Press **Save Format** to keep a change. **Preview Email** shows an example. **Reset to Defaults** only fills the form: save it to keep it. When the page says that the saved format was not loaded, reload it: it does not save over a format that it could not read. (Up to v2.3.1 it does.)

---

## Server Settings

The [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md#6-server-settings) explains every setting, and [section 8](SERVER_INSTALLATION_GUIDE.md#8-backup) the FTP backup. Under **Tools & System Info**:

- **System Status**: firmware version and build date, the Notecard's supply voltage, the server's time.
- **Notecard Status**: whether the Notecard answers, its Product UID and its device UID.
- **Firmware Update (DFU)**: whether Notehub has an update for the server. The released firmware cannot install it from here; load it over USB as in the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb).
- **Quick Access**: **Pause Server**, **Open Serial Monitor**, **Transmission Log**.

---

## Serial Monitor

The upper box shows the server's own messages and refreshes every 5 seconds. **Clear Display** empties the box, not the server's memory: after it, only new messages appear. The server keeps 60 messages, and none over a restart. (Up to v2.3.1 the page shows the first 50 of them, so on a full log the 10 newest are missing, and a cleared box fills again at the next refresh.)

For a client's messages, choose the client and press **Add Client Panel**, then **Request Logs**. The client sends its last 20 messages at its next check for requests: within 10 minutes on grid power, within an hour on solar. The panel looks for them every 30 seconds. (Up to v2.3.1 only when you press **Refresh**.) The server keeps the messages of five clients. A sixth takes the place of the one that was used longest ago. (Up to v2.3.1 the messages of a sixth are not kept until the server restarts.)

---

## Transmission Log

The last 50 things that the server handed to its Notecard or took in: texts, emails, configurations, relay commands, viewer summaries, opt-outs. From v2.4.0 on also what a client's modem says of its supply (`power`), and how long it was without contact with Notehub (`out_of_contact`). Filter by type, status or text, and save the list with **Export CSV**.

**Outbox** means that the Notecard took the message, not that it arrived. Whether Notehub passed it on is in Notehub's own event list. A configuration gets a second entry when the client has answered: *applied*, or *failed* with the reason. (Up to v2.3.1 it does not.) **Cancel** stops the server from sending a configuration again and takes it out of the Notecard if it is still there. The list starts empty after a restart.

---

## Web Addresses for Scripts

The pages use a JSON interface that a script can use too, after a login. It is described in the server README under [Web pages and API](../../TankAlarm-112025-Server-BluesOpta/README.md#web-pages-and-api).

---

## If a Page Does Not Work

| What you see | What to do |
|---|---|
| Back at the login page | Somebody else signed in, or the server restarted. Sign in again |
| "Failed to load: Request timed out (server busy)", or "Not refreshed since ..." | The server is busy, for example with an FTP backup, which can take minutes. The page tries again by itself |
| No data on any card, **Unpause** in the menu | The server is paused. Press **Unpause** |
| One card does not change after **Update** | Look at the client's power and signal, and in Notehub at the client's last session. See [Troubleshooting](TROUBLESHOOTING_GUIDE.md) |
| History page without charts, up to v2.3.1 without any data | The browser cannot reach `cdn.jsdelivr.net` (see [History](#history)) |
| "Not Found" on a page that is there, up to v2.5.0 | Reload the page. The server answered a connection on which the browser had not asked for anything yet |
| Old layout after a firmware update | Reload the page with Ctrl+F5 |
