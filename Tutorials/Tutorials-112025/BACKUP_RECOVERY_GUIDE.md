# Backup and Recovery Guide

**What to save, how to get it back, and how to replace a broken device**

For firmware v2.3.1 (December 2026).

---

## Contents

1. [Where the data is](#1-where-the-data-is)
2. [Set up the FTP backup](#2-set-up-the-ftp-backup)
3. [What the backup holds](#3-what-the-backup-holds)
4. [What to write down besides](#4-what-to-write-down-besides)
5. [Restore on the same Server](#5-restore-on-the-same-server)
6. [Replace the Server](#6-replace-the-server)
7. [Replace a Client](#7-replace-a-client)
8. [Test the backup](#8-test-the-backup)
9. [Troubleshooting](#9-troubleshooting)

---

## 1. Where the Data Is

| Place | What it holds | If the device is lost |
|-------|---------------|-----------------------|
| **Client** (its flash) | Its own configuration, alarms that could not be sent yet | The Server has a copy of the configuration |
| **Server** (its flash) | Settings, PIN, contacts, every Client's configuration, calibrations, history | Gone, unless there is an FTP backup |
| **Notehub** | Devices, fleets, routes, and the notes of the past weeks (how many depends on the plan) | Not affected |
| **FTP server** | The backup, monthly history files, the records of removed Clients | Back it up like any other computer |

A new firmware leaves the flash data as it is, on the Server and on the Client, whether it comes over USB or over the air. Backups are for broken hardware, for a wrong change, and for a damaged flash.

---

## 2. Set Up the FTP Backup

You need an FTP or FTPS server that the Server can reach on the local network, for example on a NAS, and a user with the right to write, rename and delete in one folder.

Under **Server Settings → FTP Backup & Restore**:

1. Enter **Host**, **Port** (21), **User**, **Password** and **Path**. Tick **Enable FTP**, and for an encrypted connection **Enable FTPS (Explicit TLS)**.
2. Press **Save FTP Settings**. For FTPS press **Discover** then, compare the fingerprint with the one of your FTP server, and save again.
3. Press **Test Connection**. It sends a small file, reads it back and lists each step.
4. Press **Backup Now**.

> ⚠️ **Prefer FTPS.** The backup holds the admin PIN in readable form, the phone numbers and email addresses of all contacts, and the FTP password only lightly disguised. With plain FTP all of it crosses the network unencrypted. Give the folder to nobody who may not know the PIN.

### When a backup runs

| Trigger | |
|---------|---|
| **Backup Now** | At once |
| **Auto-backup on save** | Shortly after each save of **Server Settings** and each change of the PIN |

There is no daily backup, and a changed contact, Client configuration or calibration does **not** start one. **Press Backup Now after you have changed any of these.**

While a backup runs the web pages do not answer: some seconds with FTP, about 10 minutes with FTPS. Alarms that arrive in that time are handled right afterwards.

With firmware up to v2.3.1, untick **Auto-backup on save** while you use **Test Connection**: the backup that the test's own save starts makes the test fail with "Failed to fetch". From v2.4.0 on that backup starts 10 seconds after the last save, and the test gets its answer.

---

## 3. What the Backup Holds

The files go to a folder of their own per Server, named after its device UID with `_` for `:`

```
<Path>/dev_864475000000000/
├── server_config.json         Settings, PIN, FTP login
├── contacts_config.json       Contacts and who gets what
├── email_format.json          Daily email: subject and company line
├── client_config_cache.txt    All Client configurations in one file
├── clients_manifest.txt       List of the Clients
├── clients/                   The same configurations, one file each (dev_<UID>.json)
├── calibration_log.txt        Calibration readings
├── calibration_data.txt       The lines worked out from them
├── sensor_registry.json       Last state of every sensor
├── client_metadata.json       What the Server knows about each Client
├── panel_estimates.ndjson     Solar panel estimates
└── history_settings.json      How long history is kept
```

Each backup replaces the one before. For older states, let the FTP server (or the NAS) keep versions or snapshots of the folder.

**Not in the backup:** the readings behind the charts, the daily summaries of the last four months, the day records of the solar panels, and the list of archived Clients. Finished months are stored apart, as one summary per sensor, under `<Path>/history/`, and the records of a removed Client under `archived_clients/` in the folder above (firmware up to v2.3.1: in a second folder, which has the UID with its `:`). See [History](../../TankAlarm-112025-Server-BluesOpta/HISTORICAL_DATA_ARCHITECTURE.md).

A file of more than 24 KB is left out, and only the serial log says so. That can happen to `client_config_cache.txt` with many Clients (each of them is then still in `clients/`), and to `calibration_log.txt` after several hundred readings.

---

## 4. What to Write Down Besides

These cannot be restored from the backup. Keep them on paper or in a password manager:

- [ ] The **Product UID** of the Notehub project, and the login of its owner
- [ ] The **device UID** of the Server and of each Client, with the site and the box it is in
- [ ] The **routes** in Notehub: names, URLs, filters ([Notehub Routes](NOTEHUB_ROUTES_SETUP.md)), and the Twilio and email accounts behind them
- [ ] The admin **PIN**
- [ ] Host, user, password and path of the **FTP server**
- [ ] The Server's **network settings**, if its address is reserved in the router
- [ ] The **wiring** of each Client: sensor, range, terminal, loop power, a photo of the open box
- [ ] For each calibrated tank, the readings with their dates ([worksheet](SENSOR_CALIBRATION_GUIDE.md#9-worksheet))

For each Client you can also save its configuration as a file: open its configuration page and press **Download JSON**.

---

## 5. Restore on the Same Server

Use this after a wrong change or a damaged flash.

1. Log in. If the settings are gone, the Server asks for a new PIN: enter the old one again.
2. If necessary enter the FTP settings again (section 2) and press **Save FTP Settings**. **Untick Auto-backup on save first**, so that the empty state does not overwrite the backup.
3. Press **Restore Now** and read the message. It names files that did not come.
4. With firmware up to v2.3.1, **restart the Server right away** (take the power off for a moment). It reads the contacts, the state of the sensors, the list of Clients and the history settings again only at a start, and without a restart it writes its old ones over the restored files. From v2.4.0 on the Server takes them up at once. It keeps what is newer than the backup: the readings since, and the people who have opted out since. Only [a fixed address for the Server](ADVANCED_CONFIGURATION_GUIDE.md#a-fixed-address-for-the-server) waits for the next start.
5. Check **Server Settings**, **Contacts** and one Client's configuration. If the dashboard shows the pause sign, press **Unpause**.

**Restore on boot** does this at every start. Leave it off in normal use: with it on, every power cut takes the settings back to the last backup.

---

## 6. Replace the Server

### A. The Notecard is good: move it to the new Opta

The Server keeps its device UID, so Notehub needs no change.

1. Load the Server firmware on the new Opta over USB: [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb).
2. Move the Notecard carrier with its SIM and antennas, and connect power and network.
3. Open the dashboard, set the PIN, enter the Product UID and the FTP settings, and restore as in section 5.

### B. The Notecard is new as well

The Server gets a new device UID. Then there are two more steps:

1. In Notehub: put the new device into the fleet `tankalarm-server`, and enter its UID in the URL of the **ClientToServerRelay** route ([Step 3](NOTEHUB_ROUTES_SETUP.md#step-3-create-route-1--clienttoserverrelay)), and in that of **PowerToServerRelay** if you have it. Until then every Client sends to the old Server. Check the filters of the other routes for the old UID too.
2. On the FTP server: the new Server looks for its backup in a folder with its **own** UID. Copy the content of `dev_<old UID>` into `dev_<new UID>` (press **Backup Now** once, and the folder is there), then **Restore Now**.

### Afterwards

- [ ] All Clients are listed. Press **Update** on one card and wait for the answer
- [ ] **Send Test SMS** and **Send Test Email** arrive
- [ ] The Server is not paused
- [ ] The router has the address reservation for the new MAC address
- [ ] The charts start empty. That is normal: the readings behind them are not in the backup

While the Server is away the Clients go on measuring and sending, but **nobody gets an alarm text or email**: those come from the Server. Notehub holds the notes for the Server's device UID. With the same Notecard they arrive when it is back, with a new one they do not.

---

## 7. Replace a Client

First load the Client firmware with your Product UID on the new Opta, as in the [Client Installation Guide, section 2](CLIENT_INSTALLATION_GUIDE.md#2-load-the-firmware). A Client without the Product UID never appears.

### A. Same Notecard, new Opta

The UID stays, and so do the Server's records and calibrations.

1. Move the Notecard, wire the sensors to the same terminals, and power up.
2. On the dashboard open the Client's configuration (**Edit Config**), check that all the old settings are there, and press **Save Configuration to Device**.
3. Wait for the line that the Client has confirmed it (10 minutes on grid power, up to 2 hours on solar).

### B. New Notecard

The Server sees a new Client.

1. Open the configuration of the **old** Client and press **Download JSON**.
2. Put the new device into the fleet `tankalarm-clients`, and wait until it appears on the Server.
3. Open the configuration of the **new** Client and press **Import JSON**. **Check the Device UID field**: the file brings the old Client's UID along, and the field must hold the new one. Then press **Save Configuration to Device**.
4. [Calibrate](SENSOR_CALIBRATION_GUIDE.md) its sensors again. The old readings belong to the old UID, and the page cannot take them over.
5. In **Contacts**, tick the alarms of the new Client for the people who had only some alarms.
6. Remove the old Client on its site page (**Client Console → Manage**). With FTP set up its records are archived first.

---

## 8. Test the Backup

A backup that was never restored is a hope. Twice a year:

- [ ] Press **Backup Now** and read the message: no failed file
- [ ] Look at the folder: today's date on the files, none with 0 bytes
- [ ] Open `server_config.json` and one file in `clients/` in an editor: they must end with `}`
- [ ] Copy the folder to a second place outside the building
- [ ] Compare the list in section 4 with reality

### Rehearse a Restore on a Spare Opta

> ⚠️ **Take the Notecard off the spare Opta first, with the power off.** A restored Server has your contacts and the configurations of your Clients. With a Notecard in your Notehub project it is a second Server: it sends daily reports, alarm reminders and "silent Client" texts to the same people, and it can send old configurations to the Clients. **Pause** does not stop all of that.

1. Load the Server firmware on the spare, connect it to your network, open its dashboard, and set a PIN.
2. Copy the content of the real Server's backup folder (`dev_<UID>`) into a folder named `server` beside it. That is where a Server without a Notecard looks.
3. Enter the FTP settings with **Auto-backup on save** unticked. Press **Restore Now**, and restart.
4. Compare **Server Settings**, **Contacts** and some Clients' configurations with the real Server.
5. Delete the folder `server`. Leave the Notecard off until the spare has to replace the real Server (section 6).

---

## 9. Troubleshooting

| Problem | What to check |
|---------|---------------|
| "N files uploaded, M failed" | The message names the files. On an FTP server under **Windows** the files in `clients/` fail with firmware up to v2.3.1, because their names contain a `:` (from v2.4.0 on the firmware writes a `_`). The same settings are in `client_config_cache.txt`, so a restore still works as long as that file is in the folder |
| "No files restored" | The folder for this Server's UID is empty or missing (section 6B), or the **Path** differs from the one used for the backup |
| "FTP disabled" | Tick **Enable FTP** and save |
| Test Connection: "Failed to fetch" | Firmware up to v2.3.1: **Auto-backup on save** is on (section 2). From v2.4.0 on: a backup was running at that moment, so try again when it has ended |
| Backup takes about 10 minutes | Normal with FTPS: the Server waits 65 seconds between two files |
| Files named `.part` or `.prev` | Left by an interrupted upload. The next backup deals with them |
| Settings are back to old values after a power cut | **Restore on boot** is on |
| PIN forgotten | It stands in `server_config.json` of the backup, as `configPin` |

---

## See Also

- [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md)
- [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md)
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md)
- [Server README: FTP Backup and Restore](../../TankAlarm-112025-Server-BluesOpta/README.md#ftp-backup-and-restore)
