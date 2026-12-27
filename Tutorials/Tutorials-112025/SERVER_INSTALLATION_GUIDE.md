# TankAlarm Server Installation Guide

**The dashboard at your office: set-up, settings, text messages, email, backup and network safety**

*Checked against firmware v2.3.1, December 2026*

---

The Server is an Arduino Opta on your local network. It receives the readings and alarms of up to 20 Clients through Blues Notehub, shows them on web pages, sends texts and emails, and sends the Clients their settings. Setting up your first system? Start with the [Quick Start Guide](QUICK_START_GUIDE.md).

**In this guide**

1. [What You Need](#1-what-you-need)
2. [Set Up Notehub](#2-set-up-notehub)
3. [Load the Firmware](#3-load-the-firmware)
4. [Connect and Start](#4-connect-and-start)
5. [First Login](#5-first-login)
6. [Server Settings](#6-server-settings)
7. [Contacts, Texts and Email](#7-contacts-texts-and-email)
8. [Backup](#8-backup)
9. [Keep It Safe](#9-keep-it-safe)
10. [Troubleshooting](#10-troubleshooting)

---

## 1. What You Need

| Part | Notes |
|------|-------|
| **Arduino Opta** | Any model. The Server uses the Ethernet port |
| **Blues Wireless for Opta** | The Notecard, its SIM and its data plan are included |
| **12-24V DC supply** | The Opta cannot be powered over the Ethernet cable (no PoE). USB power is enough for loading firmware only |
| **Ethernet cable** | To a network with DHCP |
| **UPS** (recommended) | A Server without power sends no alarms |

---

## 2. Set Up Notehub

1. Create a project and note its **Product UID**.
2. Create the fleets `tankalarm-server`, `tankalarm-clients` and, for a Viewer, `tankalarm-viewer`.
3. Create the routes: [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md). They carry every message between the devices.

After the Server has connected for the first time, move it into `tankalarm-server` (**Devices**, select it, **Move**) and enter its device UID in Route #1.

---

## 3. Load the Firmware

**Ready-made:** each [release](https://github.com/SenaxInc/SenaxTankAlarm/releases) has a `TankAlarm-Server-v<version>.bin`, built for Senax's Notehub project. Flash it as described in the [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb).

**Built by you**, for your own Notehub project:

1. Install the board support and the libraries: [Quick Start Guide, step 2](QUICK_START_GUIDE.md#step-2-install-the-tools). The Server also needs [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA/releases).
2. Copy `ServerConfig.h.example` to `ServerConfig.h` and enter your Product UID as `DEFAULT_SERVER_PRODUCT_UID`. The file is listed in `.gitignore` and stays on your computer.
3. Open `TankAlarm-112025-Server-BluesOpta.ino`, choose the board **Opta** and its port, and upload.

The Product UID can also be entered or changed later under **Server Settings**. That takes a restart to have its full effect.

---

## 4. Connect and Start

1. Plug Blues Wireless for Opta onto the Opta and connect its antennas **before** you switch on.
2. Connect the Ethernet cable, then the 12-24V supply.
3. If USB is connected, open a serial monitor at 115200 baud:

   ```
   Tank Alarm Server 112025 v2.3.1 (Dec 20 2026)
   ...
   Initializing Ethernet... ok
   IP Address: 192.168.1.150
   ...
   Server setup complete
   ```

**Without USB**, find the address in your router's list of DHCP clients. Reserve it there for the Server, so that it stays the same. The settings page has no field for a fixed address.

If the router gives no address, the Server goes on asking for one. Without an address after about 5 minutes it restarts itself and tries again, six times at most, and then waits until the router answers. (It also prints that it falls back to `192.168.1.200`. That has no effect while it waits for the router.)

---

## 5. First Login

1. Open `http://<address>/` in a browser on the same network.
2. Enter a four-digit PIN. **The first PIN entered on a new Server becomes its PIN**, so do this before others can reach it. After 5 wrong tries the login is locked for 30 seconds.
3. A new Server starts **paused**: it takes in no data, so that you can finish the settings or restore a backup first. Press **Unpause** at the top of the page when you are ready.

Only one login is valid at a time. When you log in on a second computer, the first one is logged out.

**Forgot the PIN?** The pages have no way to reset it. It is in the `server_config.json` of your last FTP backup, as `configPin`.

---

## 6. Server Settings

| Section | What it does |
|---------|--------------|
| **Blues Notehub** | The **Product UID**. The field *GitHub Route Alias* is for the check for new releases on GitHub, which does not work yet: leave it empty |
| **Server Event SMS Recipients** | Who gets a text when the *Server* has a problem: power back after an outage, a Client that went silent, an update that failed. If the list is empty, these texts go to everyone who gets alarm texts. **Server down (power loss > 24h)** switches the text about the outage on and off |
| **Admin Email Recipients** | From v2.4.0 on. Who gets an email when a *Client* loses its 12V supply, and when it has it back. With nobody ticked, no email goes out. It needs [Route #6](NOTEHUB_ROUTES_SETUP.md#step-8-create-route-6--powertoserverrelay-optional) |
| **Send Test SMS / Send Test Email** | Sends one to the recipients, to check the routes |
| **Security** | Change the PIN |
| **FTP Backup & Restore** | See [Backup](#8-backup) |
| **Viewer Device** | Sends a summary to a Viewer every 6 hours, and sets the Viewer's address on its own network |
| **Update Policy** | **Alert for DFU update available**: a banner on the dashboard when a newer version for the Server waits in Notehub. The policies that install an update have no effect in the released firmware, because the Server is updated over USB: [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md). **Alert when connected clients report outdated firmware**: the banner also counts the Clients with an older firmware than the Server's. (Up to v2.3.1 that alert never comes.) |
| **Tools & System Info** | Version, supply voltage, Server time, the Notecard's state, **Pause Server**, and links to the **Serial Monitor** and the **Transmission Log** |

Press **Save Settings** at the end. The FTP section has its own **Save FTP Settings** button; both save the whole page. If one entry cannot be taken, the Server says which and why (`FTP password is too long (max 31 characters)`), and nothing is changed. Firmware up to v2.3.1 cut a text that was too long without a word: look there if a long password is refused by the FTP server.

---

## 7. Contacts, Texts and Email

People are set up on the **Contacts** page, not in the settings.

- **+ Add Contact**: name, phone number (`+15551234567`), email address, and which alarms go to that contact. With no alarm ticked, a contact gets them all.
- **Daily Report**: recipients, time and time zone of the daily email, and whether the Server's clock changes with **Daylight Saving Time**: by itself on the US dates, or not at all, as in Arizona and Hawaii. The times in texts and emails go by this clock. (Up to v2.5.0 it does not change by itself: tick **Observe DST** in spring and untick it in fall.)
- **Opt-out lists**: who has replied STOP. They get no texts, or no emails, until they reply START.

The layout of the daily email is set in the **Daily Report Editor**.

**The Server does not send texts and emails itself.** It hands them to Notehub, and a route passes them on:

| | Route | Carried by | Set-up |
|---|---|---|---|
| **Text** | #4 | Twilio | **SMS Setup Guide** on the settings page, and [the routes guide](NOTEHUB_ROUTES_SETUP.md#step-6-create-route-4--sms-alerts-optional) |
| **Email** | #5 | SendGrid, or a Google Workspace account | **Email Setup Guide** on the settings page, and [the routes guide](NOTEHUB_ROUTES_SETUP.md#step-7-create-route-5--email-reports--alerts-optional) |

**Replies to a text** (STOP, START, SNOOZE) come back through a small Twilio Function and Notehub: Step 3 of the **SMS Setup Guide**. If the Twilio number is a sender of a Messaging Service, set that service's inbound messages to **Defer to sender's webhook**, or Twilio keeps every reply.

**A Client that loses its power** says so itself: its modem has a small backup capacitor, and sends a last note. Two things make an email of it, from v2.4.0 on: the route #6 ([Step 8 of the routes guide](NOTEHUB_ROUTES_SETUP.md#step-8-create-route-6--powertoserverrelay-optional)), and a contact ticked under **Admin Email Recipients** in the settings. Texts do not go out for it.

**Limits that protect you from a flood of texts:** at most 2 per sensor and hour, at least 5 minutes apart. An alarm that goes on is repeated every 6 hours until it ends or you press **Snooze Reminders** on the dashboard. Sensor faults show on the dashboard and send neither a text nor an email.

---

## 8. Backup

Everything the Server knows is in its own flash memory. Set up a backup before you depend on it. You need an FTP or FTPS server on your network, for example on a NAS.

1. Enter host, port, user, password and path under **FTP Backup & Restore**, tick **Enable FTP**, and press **Save FTP Settings**.
2. For FTPS (encrypted), tick **Enable FTPS (Explicit TLS)**, press **Save FTP Settings**, then **Discover** to read the server's certificate fingerprint. Compare it with the one on your FTP server, and save again.
3. Press **Test Connection**, then **Backup Now**.

**Auto-backup on save** makes a backup after each save of **Server Settings**. Changed contacts, Client configurations and calibrations do not start one. **Daily backup** (firmware later than v2.6.0) takes them along once a day, at the **Daily Backup Time**: 02:00 until you set another, in the time zone of the **Contacts** page. Tick both. With firmware up to v2.6.0, press **Backup Now** after such a change. The pages do not answer while a backup runs, and alarms wait: some seconds with plain FTP, about 10 minutes with FTPS, so with FTPS choose the hour of the daily backup with that in mind. A paused Server makes no daily backup. With firmware up to v2.3.1, untick the box while you use **Test Connection**, because the test and the backup get in each other's way. From v2.4.0 on the backup starts 10 seconds after the last save.

What a backup holds and how to restore it: [Backup and Recovery Guide](BACKUP_RECOVERY_GUIDE.md).

---

## 9. Keep It Safe

The Server is made for a trusted local network.

- **Never make port 80 reachable from the internet.** Pages are sent unencrypted, and a four-digit PIN is a weak lock. Use a VPN for access from outside.
- Keep it on a network that only the people concerned can join, not on a guest network.
- Every request for data or a change needs the login. The empty page frames load without it.
- The backup holds the PIN in plain text (`configPin`) and the FTP password in a disguised form that can be undone. Treat the backup folder as confidential, and give the FTP account access to that folder only. Plain FTP sends all of it unencrypted: use FTPS where you can.
- Protect your Notehub account. Whoever controls it can read the data, send commands to the Clients and give them firmware.

---

## 10. Troubleshooting

| What you see | Look at |
|--------------|---------|
| No answer in the browser | The link lights, the address on the serial port or in the router, `http://` and not `https://`, the same network as your computer. After a USB flash, wait ten minutes. While a backup runs, no page answers |
| `FAILED - Could not configure Ethernet via DHCP!` | Cable, switch, DHCP server |
| `WARNING - No network cable connected!` | The Server goes on receiving and alarming through its Notecard. Only the pages are missing |
| The dashboard stays empty | Is the Server unpaused? Then Route #1 in Notehub, and the Server's device UID in it |
| A Client does not take its new settings | Route #2. See [A configuration does not arrive](TROUBLESHOOTING_GUIDE.md#9-a-configuration-does-not-arrive) |
| No texts or emails | **Transmission Log**: is the message listed? If so, look at routes #4 and #5 and their logs in Notehub. If not, look at the contact's settings and the alarm's **SMS Alerts** box |
| You are asked to log in again and again | Someone else logs in with the same PIN: only one login is valid at a time |
| `Notecard` shown as offline | The module's antennas and supply, its connector to the Opta |

More: [Troubleshooting Guide](TROUBLESHOOTING_GUIDE.md).

---

## Related Documents

- [Dashboard Guide](DASHBOARD_GUIDE.md): what each page shows
- [Fleet Setup Guide](FLEET_SETUP_GUIDE.md): several Clients and sites
- [Server folder README](../../TankAlarm-112025-Server-BluesOpta/README.md): web API, stored files, solar panel and battery checks
- [Historical Data Architecture](../../TankAlarm-112025-Server-BluesOpta/HISTORICAL_DATA_ARCHITECTURE.md)
