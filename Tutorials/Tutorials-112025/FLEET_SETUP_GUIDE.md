# TankAlarm Fleet Setup Guide

From one Client to many: fleets in Notehub, names, copying configurations, firmware updates, and the limits of one Server.

**Applies to:** firmware v2.3.1. If nothing is running yet, start with the [Quick Start Guide](QUICK_START_GUIDE.md): it takes you to one Server and one Client that work.

---

## 1. How the Devices Reach Each Other

A Notecard can only talk to Notehub, never to another Notecard. Every note between two devices therefore goes through a **route** in Notehub:

```
Client  --telemetry.qo-->  Notehub  --Route 1-->  telemetry.qi  -->  Server
Server  --command.qo---->  Notehub  --Route 2-->  config.qi     -->  the Client named in the note
Server  --viewer_summary.qo-->  Notehub  --Route 3-->  Viewer
```

A **fleet** is a group of devices in Notehub. The routes use fleets to tell which device a note came from, and firmware updates use them to choose devices.

You need three fleets and up to six routes, set up once. The [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md) goes through them.

| Fleet | Devices |
|-------|---------|
| `tankalarm-server` | The Server |
| `tankalarm-clients` | All Clients |
| `tankalarm-viewer` | All Viewers |

> ⚠️ **Fleets are assigned in Notehub only.** The fleet names in the Server's settings and in a Client's configuration are for your reference. They put no device into a fleet. A Client that is in no fleet, or in the wrong one, sends its notes to Notehub and the Server never sees them.

Put a device into its fleet under **Devices**: select it, press **Move**, choose the fleet, press **Move** again. So that new Clients arrive in the right one by themselves, make `tankalarm-clients` the default fleet: project **Settings**, edit the ProductUID, **Default Fleet**. Then only the Server and the Viewers have to be moved by hand.

---

## 2. Limits of One Server

| What | Limit | Beyond it |
|------|-------|-----------|
| Clients | 20 | The configuration of the 21st takes the place of an older Client's on the Server |
| Sensors in the fleet | 64 | A 65th takes the place of the one that has not reported for the longest time |
| Sensors with history | 20 | A 21st sensor has readings and alarms, but no trend |
| Sensors per Client | 8 | |
| Configuration of one Client | 4,095 bytes | The page says so and does not send it |
| Recipients of one alarm | 10 by text, 10 by email | |
| Client logs at the same time | 5 Clients | |

Plan for a second Server before you reach 20 Clients: see [Several Servers](#7-several-servers).

---

## 3. Names and Numbers

Agree on them before the first Client goes out. They appear in every text message.

| Field | Length | Suggestion |
|-------|--------|------------|
| Site Name | 31 characters | The place: `North Lease`. Clients with exactly the same site name are shown together, so spell it the same each time |
| Device Label | 23 characters | The box: `North 1` |
| Sensor Name | 23 characters | What it measures: `Crude Tank` |
| Display Number | 1 to 255 | Unique in the whole fleet. Messages then read "North Lease #12", which nobody confuses |

Keep a list of your own with the device UID, site, sensors with their ranges and mount heights, installation date and contact. The device UID (`dev:...`) is printed on the serial port and shown in Notehub.

---

## 4. Adding a Client

1. **Load the firmware.** Every Client needs the signed firmware and the storage layout for it, once, over USB: [Client Installation Guide, section 2](CLIENT_INSTALLATION_GUIDE.md#2-load-the-firmware). The Product UID must be the Server's.
2. **Switch it on** and wait until it appears in Notehub. Check that it is in the client fleet.
3. **Configure it** from the Server. See the [Client Installation Guide, section 4](CLIENT_INSTALLATION_GUIDE.md#4-configure-it-from-the-dashboard) for every field.
4. **Wait for its answer.** The line under the page's buttons says when the Client has taken the configuration: within 10 minutes on grid power, within an hour on solar.
5. **Test one alarm** on the bench, up to the text message.
6. **Install it**, then compare the first reading with a dipstick.

### Copying a Configuration

Two sites that are alike do not have to be typed twice:

1. Open the finished Client's configuration and press **Download JSON**. The file is always called `client_config.json`: rename it at once.
2. Open the new Client's configuration and press **Import JSON**.
3. **Enter the new Client's Device UID.** The file brings the old one with it, and saving would overwrite the first Client's configuration.
4. Change the site name, device label, display numbers and mount heights. Press **Save to Device**.

There is no way to change a setting for all Clients at once. Each one is changed on its own page.

### A Sensible Order

- **One to three Clients first**, close enough to drive to. Leave them for at least a week with the daily report on. Check that each of them reports every day, that the levels are right, and how the battery does on a solar site.
- **Then in groups of about five.** Do not install the next group while a Client of the last one still has an open question.
- **Before each trip**, check on the bench that the Client has its configuration, reports, and raises an alarm. A mistake found at the desk takes minutes, on site a day.

---

## 5. Keeping an Eye on Many Clients

- **Dashboard**: the figure "Stale" counts sensors without a reading for more than 49 hours. A yellow dot is a Client that is not heard, a red one a Client with an alarm.
- **Text message**: the Server sends one text when a Client has been silent for 49 hours, and one more when it reports again.
- **Daily report**: a sensor that is missing or whose level has not moved for days deserves a look.
- **Client Console**: a Client not heard for a week is marked STALE. Remove it with **Approve Deletion** if it is really gone.
- **Notehub**: the device's last session and its events tell whether the Client is silent or the Server does not get its notes. See [Troubleshooting](TROUBLESHOOTING_GUIDE.md).

### Data and Events

The [routes guide](NOTEHUB_ROUTES_SETUP.md#cost-and-data-usage) has the figures per Client. A Client does not send every sample. What makes the figure grow is **Report on Change** set to a small amount, a sensor near its alarm limit that goes in and out of alarm, and frequent presses of **Update**. The number of events your Notehub plan includes, and the use so far, are in Notehub under your account's billing page.

---

## 6. Firmware Updates for the Fleet

Clients are updated over the air, the Server and the Viewers over USB. The [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md) has the steps.

- Update **the Server first**. It understands older Clients. The other way round, a new Client can send what an old Server does not know.
- Update **one Client**, near you. Wait two days, over a daily report and a night.
- Then the rest, a few at a time. Choose the devices in Notehub, and leave the difficult sites for last.
- On the site page, **Expect Update** makes the Server watch for the new version and tell you if a Client has not reported it after 26 hours.
- Clients on a low battery take updates late, on purpose: they look only once a day.

---

## 7. Several Servers

Each Server has its own Clients. It knows nothing of the others. Reasons for a second one are more than 20 Clients, or regions with different staff.

In one Notehub project:

1. Make one client fleet and one server fleet per region, for example `tankalarm-clients-east` and `tankalarm-server-east`.
2. Copy Route 1 once per region: the filter is that region's client fleet, the URL holds that region's Server.
3. Route 2 works for all: it reads the receiver from each note. Its filter must include every server fleet.
4. Copy Route 3 once per Viewer. The filter is the fleet of the Server whose data the Viewer shows.
5. Give each Server its own folder on the FTP server (**FTP Path**), or the monthly archives overwrite each other.

Or give each region a Notehub project of its own, with its own Product UID. That keeps everything apart, and each project's routes are the standard ones.

**A second Server for safety** does not take over by itself. If a copy of Route 1 delivered the notes to two Servers, both would send every text and email. Keep a spare Opta with its Notecard instead, and restore the backup on it when you need it: [Backup and Recovery Guide](BACKUP_RECOVERY_GUIDE.md).

---

## 8. Passing Notes on to Other Systems

A route can copy the Clients' notes to a database, a cloud service or your own web address: **Routes**, **Create Route**, choose the type, and set the filter to the client fleet and the note files you want (`telemetry.qo`, `daily.qo`, `alarm.qo`). The Server is not involved and does not notice. The fields are short to save data. The [Firmware Communication Guide](FIRMWARE_COMMUNICATION_GUIDE.md) lists the note files, and the server README describes [the notes](../../TankAlarm-112025-Server-BluesOpta/README.md#notes-to-and-from-the-clients).

---

## 9. If a Client Does Not Show Up

| Check | Where |
|-------|-------|
| Is the device in Notehub at all? | **Devices**. If not: its Product UID, antenna, coverage |
| Is it in the client fleet? | **Devices**, column fleet |
| Does Route 1 fire for its events? | Open one of its `telemetry.qo` events: the route's log must show an answer 200 |
| Does the note arrive at the Server's device? | Events of the Server: `telemetry.qi` |
| Is the Server paused? | Every page then shows **Unpause** in its menu |

If several Clients fall silent at once, look for what they share: the cell tower or carrier, the route's token (it expires), the Notehub plan's event allowance, the Server itself.

---

## Related Documents

- [Notehub Routes Setup Guide](NOTEHUB_ROUTES_SETUP.md)
- [Client Installation Guide](CLIENT_INSTALLATION_GUIDE.md)
- [Server Installation Guide](SERVER_INSTALLATION_GUIDE.md)
- [Dashboard Guide](DASHBOARD_GUIDE.md)
- [Firmware Update Guide](FIRMWARE_UPDATE_GUIDE.md)
- Blues: [Fleet administration](https://dev.blues.io/guides-and-tutorials/fleet-admin-guide/)
