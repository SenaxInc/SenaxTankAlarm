# TankAlarm 112025 Viewer - Blues Opta

A second screen for a place that cannot reach the Server's network: an Arduino Opta with its own Blues Notecard, which shows the readings of all Clients on a web page in its local network. It gets them from the Server through Notehub.

It is optional, and it controls nothing: no settings, no relays, no alarm limits. Only two things go back to the Server: the alarm contacts entered on the Viewer, and the request for fresh data.

*Checked against firmware v2.3.1, December 2026*

- [What you need](#what-you-need)
- [Set it up](#set-it-up)
- [The pages](#the-pages)
- [Its network address](#its-network-address)
- [A printed page every day](#a-printed-page-every-day)
- [Updates](#updates)
- [When something does not work](#when-something-does-not-work)
- [Development](#development)

## What You Need

- An Arduino Opta (any model) with Blues Wireless for Opta, and a 12-24V supply
- An Ethernet cable to the local network
- A Server that already works ([Server Installation Guide](../Tutorials/Tutorials-112025/SERVER_INSTALLATION_GUIDE.md))

## Set It Up

1. **Load the firmware over USB.** For Senax's own Notehub project use `TankAlarm-Viewer-v<version>.bin` from the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases), as described in the [Firmware Update Guide](../Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md#part-2-update-the-server-or-the-viewer-over-usb). For another project, build it with your Product UID in `ViewerConfig.h` ([Config Files Guide](../Tutorials/Tutorials-112025/CONFIG_FILES_GUIDE.md)): the Viewer has no page where it could be entered.
2. **In Notehub,** put the new device into the fleet `tankalarm-viewer`, and note its device UID.
3. **Set the routes up.** [Route 3](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md#step-5-create-route-3--servertoviewerrelay) brings the summary to this device UID; each Viewer needs one of its own. [Route 1](../Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md#3d-configure-event-filters) needs the fleet `tankalarm-viewer` and the files `viewer_contacts.qo` and `viewer_request.qo` in its filter.
4. **On the Server,** open **Server Settings**, tick **Enable Viewer Summary** under *Viewer Device* and save.
5. **Connect the Ethernet cable** and find the address: in the router's list of devices, or in the serial output at 115200 baud (`IP Address: ...`). Open `http://<address>/`.
6. Press **Request Update**. The readings should be there within a minute or two.

## The Pages

Pictures: [WEBSITE_PREVIEW.md](WEBSITE_PREVIEW.md).

**Dashboard** (`/`): alarms first, then the counts, then a card for each sensor with its level, the change over 24 hours and the supply voltage, as on the Server. *Summary Age* says how old all of it is.

- The Server sends a summary every 6 hours (at 0, 6, 12 and 18 h UTC). In between, press **Request Update**; the Server answers one request a minute at most.
- A summary shows within half a minute of its arrival. **Firmware up to v2.3.1 is one summary behind:** it looks for the new one at the very second the Server sends it, finds the one before, and shows that for the next 6 hours. Its readings are then 6 to 12 hours old. **Request Update** or a restart brings the newest.
- An alarm shows here with the next summary only. For alarms rely on the Server's texts and emails, not on this screen.

**Contacts** (`/contacts`): up to 12 people with a phone number (such as `+15551234567`) or an email address. The list goes to the Server, which adds them to the recipients of its alarm texts and emails. They stand on the Server's **Contacts** page with the mark VIEWER and can be changed there too. What is set there for one of them, such as a choice of alarms or no texts, stays when the list is changed here. (On a Server up to v2.3.1 every change made here undoes it: the contacts then get every alarm again, by text and by email.) With several Viewers all share one list.

After a restart the page has no contacts until the next summary, and none can be added or removed before it: press **Request Update** on the dashboard. When the Server cannot read its own contacts, the page shows the list and takes no change either, until a summary brings it anew. **Firmware up to v2.3.1 shows "No viewer contacts yet" then and takes a change all the same, which removes everybody else on this list from the Server.** On it, change the list only while you see it.

> ⚠️ **The Viewer's pages have no login.** Anyone in its network can read the levels and change this list, and so receive your alarm texts. Connect it only to a network whose users you trust, and never make it reachable from the internet.

## Its Network Address

The Viewer asks the router for an address (DHCP). Without one after five minutes it takes a fixed one: **192.168.1.15**, router 192.168.1.1, mask 255.255.255.0. It then asks the router again from time to time, at first after five minutes, later once an hour, and goes over to the router's address when it gets one. Firmware up to v2.3.1 never takes the fixed address: it only waits for the router.

To set another fixed address, use **Server Settings → Viewer Device** on the Server: the Viewer takes it over within a minute or two and keeps it. Firmware up to v2.3.1 uses it after its next restart: press RESET. Or set it in `ViewerConfig.h` for your own build.

If its address changes now and then, reserve one for it in the router.

## A Printed Page Every Day

The Viewer can send a plain page with all readings to a network printer once a day (raw printing, port 9100, which most office printers understand). This needs your own build with these lines in `ViewerConfig.h`:

```cpp
#define PRINT_ENABLED true
#define PRINTER_IP_1 192
#define PRINTER_IP_2 168
#define PRINTER_IP_3 1
#define PRINTER_IP_4 50
#define PRINT_DAILY_HOUR 13   // in UTC: 7 AM US Central in winter, 8 AM in summer
```

If the printer does not answer, or does not take the whole page, the Viewer tries again every 15 minutes until the end of the day (UTC). After a restart it prints the day's page again. Leave the printer on with firmware up to v2.3.1: one that is switched off can make that Viewer restart again and again.

## Updates

Over USB, as in step 1. The released firmware cannot install an update from Notehub. The dashboard has a line for a newer release on GitHub, but the check behind it does not work yet: look at the [releases page](https://github.com/SenaxInc/SenaxTankAlarm/releases) yourself.

## When Something Does Not Work

| What you see | Cause and cure |
|---|---|
| "No sensor data yet", also after **Request Update** | One of the routes, the fleet, or **Enable Viewer Summary** on the Server. In Notehub, look for `viewer_request.qo` from the Viewer, then `viewer_summary.qo` from the Server, and at the routes' logs. |
| "Request failed" or "Notecard unavailable" | The Notecard does not answer: power, antenna, seat of the carrier. [I2C Utility Guide](../Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md) |
| Old readings | See *Summary Age*, and the note on v2.3.1 above |
| The page cannot be reached | Another address than you think: read it in the router's list or in the serial output. If the router gives none it is 192.168.1.15, from five minutes after the start. |
| Nothing is printed | `PRINT_ENABLED` and the printer's address in the build; raw printing switched on in the printer. The serial output says what failed. |
| `Product UID` is empty in the serial output | The build has none: see step 1 |
| Its Notecard is on cellular although it has WiFi | Up to v2.8.0 it stayed there after a WiFi outage until the Viewer and its Blues expansion were switched off and on. Later versions bring it back by themselves after about four hours, as the Server does: [Server README](../TankAlarm-112025-Server-BluesOpta/README.md#the-notecard-on-wifi). The Viewer says what it found in one line of its serial output at each start. Another time than four hours: `TANKALARM_WIFI_SESSION_MINUTES` in `ViewerConfig.h` |

## Development

- `TankAlarm-112025-Viewer-BluesOpta.ino` holds the program and both web pages; `TankAlarm_ViewerPrint.h` the lines of the printed page, by the same rules as the dashboard.
- Requests: `GET /api/sensors`, `GET` and `POST /api/contacts`, `POST /api/request-update`, `GET /api/github/update`.
- See the pages without a board: `node .github/scripts/page_screenshots.js --serve`, then http://127.0.0.1:8081/.
- Tests: `tests/host/viewer_dashboard`, `tests/host/viewer_notes`, `tests/host/viewer_print`, its network address in `tests/host/ethernet_link`, and the length of its Notecard's connection in `tests/host/notecard_session` ([tests/host](../tests/host/README.md)).
- The notes it reads and writes: [Firmware Communication Guide](../Tutorials/Tutorials-112025/FIRMWARE_COMMUNICATION_GUIDE.md#between-the-server-and-a-viewer).
