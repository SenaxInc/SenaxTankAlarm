# TankAlarm v2.8.0 - Industrial Tank Monitoring System

**Release Date:** December 29, 2026  
**Version:** 2.8.0 ([release notes](release-notes/v2.8.0.md))  
**Platform:** Arduino Opta + Blues Wireless Notecard

A production-ready industrial monitoring system for remote tank level monitoring, alarm management, and fleet coordination using cellular IoT connectivity.

---

## 🎯 Overview

TankAlarm is a complete industrial monitoring solution designed for reliable, remote tank level monitoring with SMS/email alerts. Built on the Arduino Opta industrial controller platform with Blues Wireless cellular connectivity, it provides enterprise-grade reliability without requiring WiFi or wired network infrastructure at remote sites.

### System Architecture

The system consists of three components:

- **Client** - Remote monitoring device (deployed at tank sites)
- **Server** - Central data aggregation and alerting hub (office/headquarters)
- **Viewer** - Display for a second office (optional): shows the readings and can edit the list of alarm contacts, nothing else

```
       ┌─────────────┐                  ┌─────────────┐
       │   CLIENT    │                  │   SERVER    │
       │  (Remote)   │                  │ (HQ/Office) │
       │ • Monitors  │                  │ • Dashboard │
       │ • Sensors   │                  │ • Alerts    │
       └──────▲──────┘                  └──────▲──────┘
              │                                │
              │ Cellular                       │ Cellular
              ▼                                ▼
       ┌──────────────────────────────────────────────┐
       │            BLUES NOTEHUB (Cloud)             │
       │     (Data Exchange & Device Management)      │
       └──────────────────────┬───────────────────────┘
                              │
                              │ Cellular/WiFi
                              ▼
                       ┌─────────────┐
                       │   VIEWER    │
                       │  (Display)  │
                       └──────┬──────┘
                              │
                         Ethernet LAN
                        (User Display)
```

---

## ✨ Key Features

### Client (Remote Monitoring)
- **Multi-Sensor Support** - Monitor up to 8 objects per device
  - 4-20mA current loop (pressure sensors, level transmitters) on the A0602 expansion
  - Analog voltage (0-10V) on the Opta's own inputs
  - Digital on/off (float switches), see [Known Limitations](#-known-limitations)
  - Pulse counting (Hall RPM sensors), see [Known Limitations](#-known-limitations)
- **Object Types** - Tanks, gas pressure, engine RPM
- **Intelligent Alarming** - High/low thresholds with hysteresis; an alarm needs three readings in a row
- **Rate Limiting** - Prevents alert flooding during transient conditions
- **Relay Control** - Relay modes momentary, until_clear and manual_reset, also for relays on another client, see [Known Limitations](#-known-limitations)
- **Remote Configuration** - Update the settings via the server's web pages
- **Persistent Storage** - LittleFS on the Opta's QSPI flash (no SD card required)
- **Watchdog Protection** - Automatic recovery from system hangs
- **Low Power Design** - Power states for battery/solar sites: as the battery drops, the client samples less often and its Notecard checks in less often
- **Modem Watch** - Tells the server when the Notecard loses its supply, reports a weak cellular signal, and asks for a connection, then restarts the Notecard, when it has stayed out of contact
- **Solar Watch** - Reads a SunSaver MPPT charger over RS-485 and reports the battery, the panel and a panel that stops giving power; from v2.5.0 on also the charger's own faults, the log that it keeps of its last 30 days or so, and a warning before it switches the site off at a low battery
- **Over-the-Air Updates** - Firmware images through Notehub, checked for damage and rolled back when they do not start (MCUboot)

### Server (Central Hub)
- **Web Dashboard** - Latest readings, alarms and 24-hour change of all sensors; an **Update** button asks a client for a fresh reading
- **SMS & Email Alerts** - Notifications for alarm conditions, per contact and per alarm, with reminders that can be snoozed
- **Daily Reports** - Scheduled email summaries
- **Power-Loss Emails** - An email to the admin contacts when a client loses its supply and when it is back (needs one more Notehub route)
- **History** - Level trends, alarm frequency and supply voltage, with CSV export; months archived to FTP
- **Calibration** - Learns a sensor's slope and offset from manual readings
- **Remote Client Management** - Configure any client from the web pages
- **Web API** - The JSON addresses that the pages use (`/api/...`), after signing in
- **FTP/FTPS Backup/Restore** - Settings, contacts and client configurations; from v2.7.0 on once a day by itself
- **Client Console** - Client list, location request and removal of clients
- **Serial Monitor** - Log messages of the server and of clients, on request
- **PIN Authentication** - Constant-time comparison, back-off and lockout
- **Configuration Import/Export** - A client's configuration as a JSON file
- **Transmission Log** - The last 50 alerts, commands and configurations sent
- **Contextual Tooltips** - Inline help for complex configuration options

### Viewer (Display)
- **Dashboard** - The server's readings, refreshed every 6 hours or on **Request Update**
- **Contacts** - Add and remove alarm contacts on the server. The viewer has no sign-in: anyone on its network can do this
- **Stale Data Warnings** - Visual indicators for outdated readings
- **Daily Print** - Optional plain-text report to a network printer

---

## 🚧 Known Limitations

As of firmware v2.8.0:

- **Relays R1-R4 do not switch.** The client drives them by the wrong pin numbers: a relay command lights a status LED and leaves the relay open. Do not rely on relay control for a shutoff. The fix is in preparation ([pull request 322](https://github.com/SenaxInc/SenaxTankAlarm/pull/322)).
- **Float switches, Hall RPM sensors and a clear button on the Opta's inputs I1-I8 are not read**, for the same reason. 4-20mA sensors on the A0602 and the SunSaver MPPT over RS-485 are read correctly.
- **0-10V sensors on I1-I8 and a battery over a resistor divider are read by the Opta's data sheet figures, which were not yet compared on one of our boards.** Since v2.4.0 the firmware takes the inputs' full scale as 10.877V and counts their own 8.9 kΩ to minus. Compare the first reading with a meter.
- **The server and the viewer are updated over USB only.** The server's settings page says so, and can tell that a newer version waits in Notehub.
- **HTTP only.** Neither the server nor the viewer speaks HTTPS: keep them on a trusted local network.

Firmware up to v2.3.1 has three more, which v2.4.0 cures: 0-10V sensors on I1-I8 read about 8% too low; a battery over the Voltage Divider setting reads far too low, so leave that setting off there; and sensor ranges in meters, feet, inches or centimeters are taken wrongly ([the figures](Tutorials/Tutorials-112025/SENSOR_CALIBRATION_GUIDE.md#3-get-the-settings-right-first)).

Firmware v2.5.0 to v2.7.0 has one more: a client can go without any answer from its SunSaver, and then has no battery voltage, no power saving on a low battery and no battery or charger alarms. v2.7.1 lets the RS-485 line rest before each request for that. It had not run against a SunSaver when it was released, and has read the one at the site where this showed since December 28, 2026 ([release notes](release-notes/v2.7.1.md)).

Firmware up to v2.7.1 has two more with a SunSaver MPPT: every voltage of the charger is shown 3.3% too low, so the battery limits act 0.4V higher at the battery than their numbers say; and a server gives the days of a real charger's own log no dates and can name a fault that was none. v2.8.0 cures both. It had not run on an Opta when it was released ([release notes](release-notes/v2.8.0.md)).

---

## 🔧 Hardware Requirements

### Client Hardware
- **Arduino Opta** - Industrial controller (STM32H747XI dual-core). Any model will do for sensors; reading a SunSaver MPPT charger needs a model with RS-485: Opta RS485 (AFX00001) or Opta WiFi (AFX00002), not the Opta Lite (AFX00003)
- **Blues Wireless for Opta** - Cellular Notecard carrier board
- **Arduino Opta Ext A0602** (optional) - 4-20mA analog expansion for sensors
- **Sensors** - With 4-20mA, 0-10V, digital, or pulse outputs (see [Known Limitations](#-known-limitations))
- **Power Supply** - 12-24V DC (solar + battery recommended for remote sites)

### Server Hardware
- **Arduino Opta Lite** - Industrial controller
- **Blues Wireless for Opta** - Cellular Notecard carrier board
- **Ethernet Connection** - RJ45 to local network
- **Power Supply** - 12-24V DC

### Viewer Hardware (Optional)
- **Arduino Opta Lite** - Industrial controller
- **Blues Wireless for Opta** - Cellular Notecard carrier board
- **Ethernet Connection** - RJ45 to local network
- **Power Supply** - 12-24V DC

---

## 📋 Sensor Compatibility

### Tested Sensors

| Type | Model | Interface | Application |
|------|-------|-----------|-------------|
| Pressure Transmitter | Dwyer 626-06-CB-P1-E5-S1 | 4-20mA | Tank level (0-5 PSI) |
| Float Switch | Dayton 3BY75 | Digital | High/low level detection |
| Hall Effect Sensor | Generic | Pulse | Engine RPM monitoring |

### Sensor Interface Types

- **4-20mA Current Loop** - Pressure transmitters, level sensors, on the A0602's channels
- **Analog Voltage** - 0-10V, on the Opta's own inputs I1-I8
- **Digital (Float Switches)** - Binary on/off on I1-I8. These are 0-24V inputs: by Arduino's datasheet they need more than about 6 V to read high, so a 3.3V or 5V signal does not switch them
- **Pulse Counting** - Hall RPM sensors on I1-I8

See [Known Limitations](#-known-limitations) for the digital and pulse inputs.

---

## 🚀 Quick Start

### 1. Hardware Setup

**Client (Remote Site):**
1. Install Blues Wireless for Opta carrier on Arduino Opta
2. Activate Notecard at [blues.io](https://blues.io)
3. Connect sensors to appropriate inputs
4. Connect 12-24V DC power (solar recommended)

**Server (Office/HQ):**
1. Install Blues Wireless for Opta carrier on Arduino Opta
2. Activate Notecard at [blues.io](https://blues.io)
3. Connect Ethernet cable to local network
4. Connect 12-24V DC power supply

### 2. Software Installation

**Prerequisites:**
- Arduino IDE 2.x or later
- Arduino Mbed OS Opta Boards core (via Boards Manager)

**Required Libraries** (Library Manager, unless noted):
- ArduinoJson v7.x
- Blues Wireless Notecard
- Ethernet
- Arduino_Opta_Blueprint (client: the A0602 expansion)
- ArduinoRS485 and ArduinoModbus (client: the SunSaver MPPT)
- [FTPSclientOPTA](https://github.com/dorkmo/FTPSclientOPTA) (server: backups over FTPS)
- LittleFS comes with the Mbed core

**Ready-made binaries:** each [release](https://github.com/SenaxInc/SenaxTankAlarm/releases) has the compiled firmware of the client, the server and the viewer. The [Firmware Update Guide](Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md) tells how to load it.

**Installation:**
1. Clone this repository
2. Install TankAlarm-112025-Common library:
   ```powershell
   # Windows PowerShell (as Admin)
   New-Item -ItemType Junction -Path "$env:USERPROFILE\Documents\Arduino\libraries\TankAlarm-112025-Common" -Target "C:\path\to\SenaxTankAlarm\TankAlarm-112025-Common"
   ```
3. Open the appropriate sketch in Arduino IDE:
   - Client: `TankAlarm-112025-Client-BluesOpta/TankAlarm-112025-Client-BluesOpta.ino`
   - Server: `TankAlarm-112025-Server-BluesOpta/TankAlarm-112025-Server-BluesOpta.ino`
   - Viewer: `TankAlarm-112025-Viewer-BluesOpta/TankAlarm-112025-Viewer-BluesOpta.ino`
4. Enter the product UID of your Blues Notehub project: copy the sketch's `ClientConfig.h.example`, `ServerConfig.h.example` or `ViewerConfig.h.example` to the same name without `.example` and fill it in. The server's can also be entered on its settings page
5. Compile and upload. The client needs the build flag `-DTANKALARM_DFU_MCUBOOT` and an Opta that was provisioned once over USB: see the [Client MCUboot Provisioning Guide](Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md)

### 3. Blues Notehub Configuration

1. Create account at [notehub.io](https://notehub.io)
2. Create a new product for your TankAlarm system
3. Create three fleets:
   - `tankalarm-server` - For server device(s)
   - `tankalarm-clients` - For all client devices
   - `tankalarm-viewer` - For viewer device(s)
4. Claim all Notecards into the product
5. Assign each Notecard to its fleet in Notehub (a device does not join a fleet by itself)
6. Create the routes that carry the notes between the devices: [Notehub Routes Setup](Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md)

**Detailed Instructions:**
- Client Setup: [TankAlarm-112025-Client-BluesOpta/README.md](TankAlarm-112025-Client-BluesOpta/README.md)
- Server Setup: [TankAlarm-112025-Server-BluesOpta/README.md](TankAlarm-112025-Server-BluesOpta/README.md)
- Fleet Configuration: [TankAlarm-112025-Server-BluesOpta/FLEET_SETUP.md](TankAlarm-112025-Server-BluesOpta/FLEET_SETUP.md)

### 4. Access Web Dashboard

1. Power on the server and wait for network connection
2. Check serial monitor (115200 baud) for IP address
3. Navigate to: `http://<server-ip>/`
4. Sign in with a four-digit PIN. On a new server the first PIN that is entered becomes the PIN, so do this right after the installation
5. A new server starts **paused**: press **Unpause** in the page header once its settings are done
6. Configure server settings and the SMS/email recipients (Contacts page)
7. Configure clients remotely from the Client Console

---

## 📊 Technical Specifications

### Client Specifications
- **Program Size:** about 410 KB of the Opta's flash
- **Monitors per Device:** Up to 8
- **Sample Interval:** Configurable (default: 30 minutes)
- **Reports:** one daily report, alarms, readings on request; optionally each time a level has moved by a set amount
- **Watchdog Timeout:** 30 seconds
- **Cellular Connectivity:** Blues Wireless Notecard
- **Data Persistence:** LittleFS on the 16 MB QSPI flash
- **Power Requirements:** 12-24V DC

### Server Specifications
- **Program Size:** about 1.2 MB of the Opta's flash
- **Max Clients:** 20 (`MAX_CLIENT_CONFIG_SNAPSHOTS`, `MAX_CLIENT_METADATA`)
- **Max Sensors:** 64 total across all clients (`MAX_SENSOR_RECORDS`); 20 of them with a history
- **Web Server:** HTTP (port 80), one signed-in browser at a time
- **Network:** Ethernet (10/100 Mbps), DHCP or a static address
- **Data Persistence:** LittleFS on the 16 MB QSPI flash
- **Power Requirements:** 12-24V DC

### Viewer Specifications
- **Program Size:** about 330 KB of the Opta's flash
- **Web Server:** HTTP (port 80), no sign-in
- **Network:** Ethernet (10/100 Mbps), DHCP with a static fallback
- **Power Requirements:** 12-24V DC

---

## 📡 Communication Architecture

### Routing (Blues Notehub)

The devices never talk to each other directly. Each one adds notes to its own outbound files (`.qo`), and routes in Notehub put them into the inbound files (`.qi`) of the device they are for:

1. **Client → Server:** Telemetry, alarms and reports go to the server's device
2. **Server → Client:** The server puts every command into `command.qo` with the client's device UID and the kind of command; one route delivers them all
3. **Server → Viewer:** A summary of the readings, every 6 hours and on request
4. **Server → SMS and email:** `sms.qo` through a Twilio route, `email.qo` through an HTTP route

No device UID of another device is built into the firmware: the routes hold the server's and the viewer's, and the server learns a client's from its first note. The fleets limit which devices a route listens to. See [Notehub Routes Setup](Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md).

### Data Flow

```
CLIENT                      BLUES NOTEHUB              SERVER
  │                               │                       │
  ├─── telemetry.qo ──────────────┤                       │
  │         (level data)          │                       │
  │                               ├─── telemetry.qi ─────▶│
  │                               │                       │
  ├─── alarm.qo ──────────────────┤                       │
  │      (alarm event)            │                       │
  │                               ├─── alarm.qi ─────────▶│
  │                               │                       │
  │                               │                       ├─ SMS/Email
  │                               │                       │  Alerts
  │                               │                       │
  │                               │◀─── command.qo ───────┤
  │                               │   (new config)        │
  │◀──── config.qi ───────────────┤                       │
  │     (config received)         │                       │
  ├─── config_ack.qo ─────────────┤                       │
  │                               ├─── config_ack.qi ────▶│
```

---

## 🛡️ Security Features

### Authentication
- **PIN-based Access Control** - Protect configuration endpoints
- **Constant-Time PIN Comparison** - Prevents timing attack analysis
- **Authentication Rate Limiting** - Exponential backoff with lockout after 5 failures
- **PIN Required** - Four digits, set at the first sign-in and changed under Server Settings. It cannot be switched off
- **One Session** - Signing in from another browser ends the earlier session
- **Viewer** - Has no sign-in. Its Contacts page adds and removes alarm contacts on the server

### Input Validation
- All POST endpoints validate JSON structure
- Buffer overflow protection on string inputs
- Range checking on numeric values
- Client UID length validation with diagnostic logging
- Hash table bounds checking to prevent out-of-bounds access
- HTTP 4xx/5xx status codes for error conditions

### Network Security
- **HTTP Only** - Deploy on trusted local networks
- **No Internet Exposure** - Server should not be internet-facing
- **Ethernet Isolation** - Physical network segmentation recommended

**Note:** HTTPS/TLS not currently supported. For internet-facing deployments, use VPN or reverse proxy with TLS termination.

---

## 📖 Documentation

### Installation & Setup
- **Tutorials Index:** [Tutorials/Tutorials-112025/README.md](Tutorials/Tutorials-112025/README.md)
- **Client:** [TankAlarm-112025-Client-BluesOpta/README.md](TankAlarm-112025-Client-BluesOpta/README.md)
- **Server:** [TankAlarm-112025-Server-BluesOpta/README.md](TankAlarm-112025-Server-BluesOpta/README.md)
- **Viewer:** [TankAlarm-112025-Viewer-BluesOpta/README.md](TankAlarm-112025-Viewer-BluesOpta/README.md)
- **Fleet Setup:** [TankAlarm-112025-Server-BluesOpta/FLEET_SETUP.md](TankAlarm-112025-Server-BluesOpta/FLEET_SETUP.md)
- **Notehub Routes:** [Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md](Tutorials/Tutorials-112025/NOTEHUB_ROUTES_SETUP.md)

### Firmware Updates & Provisioning
- **Firmware Update Guide (OTA):** [Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md](Tutorials/Tutorials-112025/FIRMWARE_UPDATE_GUIDE.md)
- **Client MCUboot Provisioning:** [Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md](Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md)
- **MCUboot Bootloader Options:** [CODE REVIEW/MCUBOOT_BOOTLOADER_OPTIONS.md](CODE%20REVIEW/MCUBOOT_BOOTLOADER_OPTIONS.md)
- **Server/Viewer Update Strategy:** [CODE REVIEW/MCUBOOT_SERVER_VIEWER_SUGGESTIONS_06112026.md](CODE%20REVIEW/MCUBOOT_SERVER_VIEWER_SUGGESTIONS_06112026.md)

> **Update model:** The **Client** (field-deployed) supports rollback-protected
> over-the-air (OTA) updates via MCUboot. The **Server** and **Viewer** are updated locally
> over USB. See the Server/Viewer strategy note above for the rationale. The update images are
> signed with Arduino's public default keys: that guards against damage, not against a forged
> image ([mcuboot_keys/README.md](mcuboot_keys/README.md)).

### Advanced Features
- **Relay Control:** [TankAlarm-112025-Client-BluesOpta/RELAY_CONTROL.md](TankAlarm-112025-Client-BluesOpta/RELAY_CONTROL.md)
- **Unload Tracking:** [TankAlarm-112025-Client-BluesOpta/UNLOAD_TRACKING.md](TankAlarm-112025-Client-BluesOpta/UNLOAD_TRACKING.md)
- **Messages between the devices, with all fields:** [Tutorials/Tutorials-112025/FIRMWARE_COMMUNICATION_GUIDE.md](Tutorials/Tutorials-112025/FIRMWARE_COMMUNICATION_GUIDE.md)
- **Moving from an older version:** [TankAlarm-112025-Client-BluesOpta/MIGRATION_GUIDE.md](TankAlarm-112025-Client-BluesOpta/MIGRATION_GUIDE.md)

### Tools
- **OptaView** (SunSaver MPPT register viewer, runs on an Opta): [OptaView/README.md](OptaView/README.md)
- **I2C Utility** (Notecard and bus checks over USB): [Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md](Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md)
- **Host Tests** (firmware functions tested on a PC): [tests/host/README.md](tests/host/README.md)
- **CI Workflows:** [.github/workflows/README.md](.github/workflows/README.md)

### Security & Architecture
- **Security Fixes (Feb 2026):** [CODE REVIEW/SECURITY_FIXES_02062026.md](CODE%20REVIEW/SECURITY_FIXES_02062026.md)
- **Communication Architecture:** [CODE REVIEW/COMMUNICATION_ARCHITECTURE_VERDICT_02192026.md](CODE%20REVIEW/COMMUNICATION_ARCHITECTURE_VERDICT_02192026.md)
- **Data Usage Analysis:** [CODE REVIEW/DATA_USAGE_ANALYSIS_02192026.md](CODE%20REVIEW/DATA_USAGE_ANALYSIS_02192026.md)
- **Common Header Audit:** [CODE REVIEW/COMMON_HEADER_AUDIT_02192026.md](CODE%20REVIEW/COMMON_HEADER_AUDIT_02192026.md)

### Code Reviews & Release History
- **Release Notes since v2.0.0:** [release-notes/](release-notes)
- **Open Items:** [CODE REVIEW/TODO.md](CODE%20REVIEW/TODO.md)
- **v1.8.4 Release Notes:** [CODE REVIEW/V1.8.4_RELEASE_NOTES.md](CODE%20REVIEW/V1.8.4_RELEASE_NOTES.md)
- **v1.1.8 Release Notes:** [CODE REVIEW/V1.1.8_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.8_RELEASE_NOTES.md)
- **v1.1.7 Release Notes:** [CODE REVIEW/V1.1.7_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.7_RELEASE_NOTES.md)
- **v1.1.6 Release Notes:** [CODE REVIEW/V1.1.6_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.6_RELEASE_NOTES.md)
- **v1.1.5 Release Notes:** [CODE REVIEW/V1.1.5_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.5_RELEASE_NOTES.md)
- **v1.1.4 Release Notes:** [CODE REVIEW/V1.1.4_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.4_RELEASE_NOTES.md)
- **v1.1.1 Release Notes:** [CODE REVIEW/V1.1.1_RELEASE_NOTES.md](CODE%20REVIEW/V1.1.1_RELEASE_NOTES.md)
- **v1.0 Release Summary:** [CODE REVIEW/V1.0_RELEASE_SUMMARY.md](CODE%20REVIEW/V1.0_RELEASE_SUMMARY.md)
- **v1.0.1 Release Notes:** [CODE REVIEW/V1.0.1_RELEASE_NOTES.md](CODE%20REVIEW/V1.0.1_RELEASE_NOTES.md)
- **Advanced Features (Feb 2026):** [CODE REVIEW/ADVANCED_FEATURES_IMPLEMENTATION_02052026.md](CODE%20REVIEW/ADVANCED_FEATURES_IMPLEMENTATION_02052026.md)
- **Historical Data Architecture:** [TankAlarm-112025-Server-BluesOpta/HISTORICAL_DATA_ARCHITECTURE.md](TankAlarm-112025-Server-BluesOpta/HISTORICAL_DATA_ARCHITECTURE.md)
- **Console Restrictions:** [TankAlarm-112025-Server-BluesOpta/CONSOLE_RESTRICTIONS.md](TankAlarm-112025-Server-BluesOpta/CONSOLE_RESTRICTIONS.md)

---

## 🧪 Testing & Deployment

### Pre-Deployment Testing Checklist

- [ ] **Hardware Validation**
  - [ ] All sensors reading correctly
  - [ ] Relay control: not usable up to v2.8.0 (see Known Limitations)
  - [ ] Cellular connectivity stable
  - [ ] Ethernet connectivity stable
  
- [ ] **Software Validation**
  - [ ] Firmware version confirmed (first line of the serial output, Server Settings page)
  - [ ] Server unpaused
  - [ ] All clients reporting to server
  - [ ] Alarms triggering correctly
  - [ ] SMS/email alerts delivering
  - [ ] Web dashboard accessible
  
- [ ] **Network Testing**
  - [ ] Blues Notehub routing configured
  - [ ] Fleet assignments verified
  - [ ] Server IP address documented
  - [ ] Firewall rules configured (if applicable)
  
- [ ] **Burn-In Testing**
  - [ ] 48-hour continuous operation test
  - [ ] Watchdog recovery test
  - [ ] Power cycle recovery test
  - [ ] Network failover test

### Deployment Checklist

1. Flash all devices with the latest release
2. Configure Blues Notehub fleet assignments
3. Set server IP address and network configuration
4. Configure SMS/email recipients
5. Test alarm notifications
6. Verify web dashboard access
7. Document device serial numbers and locations
8. Set up FTP backups (Server Settings, "Auto-backup on save" and "Daily backup")

---

## 🔮 Roadmap

What is open is tracked in [CODE REVIEW/TODO.md](CODE%20REVIEW/TODO.md) and in the [open issues](https://github.com/SenaxInc/SenaxTankAlarm/issues). The largest open item is the Opta's own inputs and relays (see [Known Limitations](#-known-limitations)).

---

## 📜 License

See [LICENSE](LICENSE) file for details.

---

## 🤝 Support

For technical support, bug reports, or feature requests, please open an issue on GitHub.

### Common Resources
- **Blues Wireless Documentation:** [dev.blues.io](https://dev.blues.io)
- **Arduino Opta Documentation:** [docs.arduino.cc](https://docs.arduino.cc/hardware/opta)
- **Bill of Materials:** [TankAlarm-112025-BillOfMaterials.md](TankAlarm-112025-BillOfMaterials.md)

---

## 🏗️ Repository Structure

```
SenaxTankAlarm/
├── TankAlarm-112025-Client-BluesOpta/    # Remote monitoring client
├── TankAlarm-112025-Server-BluesOpta/    # Central server & dashboard
├── TankAlarm-112025-Viewer-BluesOpta/    # Viewer
├── TankAlarm-112025-Common/              # Shared library (TankAlarm-112025-Common.zip: the same, for the IDE)
├── TankAlarm-112025-KeyProvisioning/     # One-time preparation of a client for over-the-air updates
├── TankAlarm-112025-I2C_Utility/         # Notecard and I2C bus checks over USB
├── TankAlarm-112025-Sensor_Utility/      # A0602 and current-loop bench sketches
├── TankAlarm-112025-A0602_Diagnostic/    # A0602 diagnostic sketch
├── TankAlarm-112025-FTPS_Server_Test/    # FTPS test sketch and a small FTPS server for the PC
├── OptaView/                             # Register viewer for the SunSaver MPPT
├── firmware/                             # Built binaries (112025/) and RS-485 bench sketches
├── mcuboot_keys/                         # Arduino's default keys for the client's update images
├── tests/host/                           # Tests that run on a PC and in CI
├── .github/workflows/                    # CI, releases, screenshots
├── release-notes/                        # One file per release since v2.0.0
├── Tutorials/                            # Getting started guides
├── CODE REVIEW/                          # Code reviews & documentation
├── RecycleBin/                           # Archived versions
├── TankAlarm-112025-BillOfMaterials.md   # Hardware BOM
└── README.md                             # This file
```

---

## 📋 Changelog

Since v2.0.0 each release has its own file in [release-notes/](release-notes). The larger ones:

| Version | Date | What it brought |
|---------|------|-----------------|
| [2.8.0](release-notes/v2.8.0.md) | December 29, 2026 | A SunSaver's voltages as they are at the battery (they read 3.3% too low), with the battery limits gone through and one text for a critical battery; the charger's own log with dates |
| [2.7.1](release-notes/v2.7.1.md) | December 28, 2026 | A client reads its SunSaver again: v2.5.0 to v2.7.0 could go without any answer from the charger |
| [2.7.0](release-notes/v2.7.0.md) | December 27, 2026 | A backup of the server once a day; a client's power state goes by battery readings, and a sleeping client takes its configuration; one "Client stale" text for each silence |
| [2.6.0](release-notes/v2.6.0.md) | December 25, 2026 | The server's clock changes by itself in spring and fall; texts and emails name the sensor; a sensor keeps its number for good; float switches read ON and OFF; no more wrong "Not Found" |
| [2.5.0](release-notes/v2.5.0.md) | December 24, 2026 | The daily email marks old readings; the solar charger's warnings and its own log; the weather forecast in the solar panel's alarm; an update at the press of a button |
| [2.4.0](release-notes/v2.4.0.md) | December 22, 2026 | Power-loss emails, weak signal and a watch on a silent modem; the full review's fixes to readings, alarms, FTP restore, pages, viewer and updates |
| [2.3.1](release-notes/v2.3.1.md) | December 20, 2026 | FTP backups that survive a cut transfer, no restart loop without a network, true units and day change on the pages |
| [2.3.0](release-notes/v2.3.0.md) | December 17, 2026 | Solar panel and battery watch, stored files that survive a bad read |
| [2.2.16](release-notes/v2.2.16.md) | September 24, 2026 | Accurate daily history, alarms need consecutive readings, no duplicate emails |
| [2.2.15](release-notes/v2.2.15.md) | September 15, 2026 | Server pages: dead controls, lossless configuration round trips, calibration identity |
| [2.2.13](release-notes/v2.2.13.md) | August 18, 2026 | Alarm reminders can be snoozed |
| [2.2.12](release-notes/v2.2.12.md) | July 21, 2026 | Viewer: DHCP first with a static fallback, network settings sent by the server |
| [2.2.11](release-notes/v2.2.11.md) | July 20, 2026 | Server pages repaired (Client Console, History, Contacts), separate recipients for server events |
| [2.2.0](release-notes/v2.2.0.md) | July 6, 2026 | New viewer dashboard with contacts, one SMS note per recipient, alarms buffered while offline |
| [2.1.0](release-notes/v2.1.0.md) | July 2, 2026 | 4-20mA sensors powered from the A0602's DAC output |
| [2.0.0](release-notes/v2.0.0.md) | June 22, 2026 | Dashboard data integrity: no stale or made-up values |

### v1.9.3 (June 11, 2026)
- **Fixed Client OTA blocker (ODFU regression):** The Client boot sequence was again configuring the Notecard for STM32 Outboard DFU (`card.dfu {"name":"stm32"}`) — the same setting v1.8.6 removed because the Blues Wireless for Opta carrier cannot drive ODFU. This caused every Notehub firmware update to fail with `{odfu-fail}: stmConnectToBootloader: timeout` even though the image downloaded into the Notecard completely. The Client now sends `card.dfu {"name":"-"}` at boot to **actively clear** the outboard host type (more robust than simply omitting the call, since the Notecard persists the prior setting). Notehub-delivered firmware now stays in Notecard storage for the host to pull via `dfu.get` and apply through MCUboot.
- **Clears ODFU before startup sync:** The Client now enables the `user` DFU channel and clears the persisted outboard host type before the first boot-time `hub.sync`, preventing the first sync after a USB update from re-entering the failing ODFU path.

### v1.9.2 (June 11, 2026)
- **First OTA-test release for the MCUboot Client.** Build sequence advanced to 192 so the field Client (running 1.9.1 / build 191) can perform a genuine MCUboot A/B swap to a higher version. This is the target image used to validate the staging → swap → confirm → rollback path on the bench before fleet rollout.
- No functional code changes vs 1.9.1; version/build-sequence bump only.

### v1.9.1 (June 11, 2026)
- **Client MCUboot OTA:** The Client now updates over-the-air through the Arduino MCUboot bootloader, providing atomic A/B image swap and automatic rollback on a failed boot. Builds are compiled with `-DTANKALARM_DFU_MCUBOOT` and published as a signed/encrypted `.slot.bin`.
- **QSPI storage redesign:** The Client mounts its LittleFS configuration store on QSPI **partition 4** and never reformats the whole device, reserving **partition 2** for MCUboot OTA staging. `KeyProvisioning` now creates the full MBR partition table (p1 WiFi / p2 OTA / p3 KVStore / p4 user) before formatting the OTA partition.
- **Client-only update model:** The Server (HQ) and Viewer (separate office) are updated locally over USB with their raw `.bin` and are intentionally **not** built with MCUboot, keeping them identical and avoiding QSPI partitioning. See [CODE REVIEW/MCUBOOT_SERVER_VIEWER_SUGGESTIONS_06112026.md](CODE%20REVIEW/MCUBOOT_SERVER_VIEWER_SUGGESTIONS_06112026.md).
- **New provisioning tutorial:** [Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md](Tutorials/Tutorials-112025/CLIENT_MCUBOOT_PROVISIONING_GUIDE.md) documents the one-time USB provisioning flow.

### v1.8.6 (June 9, 2026)
- **Reverted Client to IAP firmware updates:** Undid the v1.8.5 "Coordinated ODFU" change on the Client. The Blues Wireless for Opta carrier communicates with the Opta over the AUX/I2C expansion bus and does **not** route the STM32H747 `BOOT0`/`NRST`/`USART1` lines required for Notecard Outboard DFU (ODFU). The v1.8.5 outboard `card.dfu` path therefore failed in the field with `{odfu-fail}: stmConnectToBootloader: timeout`. The Client now uses host-driven IAP (`dfu.get` + `FlashIAP`) again — the mechanism that successfully delivered OTA host updates from v1.3.0 through v1.8.4.
- **Removed stuck outboard DFU enable:** Dropped the boot-time `card.dfu {"name":"stm32","off":true}` initialization and the RS-485 quiescing handshake that depended on unrouted hardware.
- **Documentation:** Corrected DFU notes to reflect that ODFU is not supported on this carrier without a hardware change (Notecarrier CX/F or hand-wired `ALT_DFU` lines); IAP remains the supported OTA path.

### v1.8.4 (June 8, 2026)
- **Solar Charger Hardening:** Fully resolved all R-1 to R-5 and SR-1 to SR-5 implementation review findings to fix no-charge alert false-trips under float charging conditions, prevent stale alert leaks on link drops, enforce strict battery voltage range and charge current plausibility clamps, cache functional codes efficiently, and standardize software-tracked daily limits.
- **Release Refresh:** Firmware versioning, package metadata, and release assets are synchronized to the current 1.8.4 source tree.
- **Binary Assets:** Client, server, and viewer `.bin` files are rebuilt and published under the 1.8.4 release naming.

### v1.8.3 (June 8, 2026)
- **Genuine Hardware MAC Retrieval:** Fixed a critical bug in standard Mbed OS parameterless `Ethernet.begin()` where raw ethernet interface registration defaulted to temporary/empty MAC values. The Server now retrieves the exact factory block register MAC address (`A8:61:0A` block) via `Ethernet.MACAddress(gMacAddress)` before boots, ensuring local router IP reservations (such as `192.168.7.117`) are correctly matched and active.
- **Fail-Safe IP State Machine Fallback:** Added auto-healing IP negotiation. If DHCP fails or a static IP subnet is misconfigured (e.g., mismatching local gateway range), the initialization dynamically pivots to try the companion network mode rather than failing the network setup completely.
- **Improved Serial Interface Recovery:** Hardened board interaction so host diagnostics and debug ports cleanly re-initialize COM configuration after DFU restarts.

### v1.8.2 (June 8, 2026)
- **CI/Release Pipeline Modernization:** Migrated GitHub Actions workflow dependencies to Node 24-compatible versions to stay ahead of the Node 20 runner deprecation timeline.
- **Arduino CLI Install Hardening:** Replaced action-based Arduino CLI setup in CI/release workflows with deterministic direct binary install (`arduino-cli 1.4.1`) to reduce external runtime coupling and improve reliability.
- **Operational Note:** Firmware application behavior is unchanged; this release focuses on build/release infrastructure resilience.

### v1.8.1 (June 8, 2026)
- **Viewer Daily Print Reports:** Added optional daily plain-text printing from Viewer Opta to LAN printers over JetDirect/Raw TCP (`9100`).
- **Print Scheduling & Retry:** New daily UTC-hour scheduler with retry throttling, day-boundary reset, and config validation for safer unattended operation.
- **Print Delivery Hardening:** Viewer now checks post-flush socket health and retries on transfer failure instead of marking the day as complete.
- **Configuration Additions:** Added `PRINT_ENABLED`, `PRINTER_IP_1..4`, `PRINTER_PORT`, and `PRINT_DAILY_HOUR` options in `ViewerConfig.h` defaults/examples.

### v1.8.0 (June 7, 2026)
- **Per-Monitor Report Threshold:** Change-based telemetry is now configured per sensor in the sensor's own unit (inches, PSI, RPM, GPM) via the new `reportThreshold` field, replacing the single global `levelChangeThreshold`. `0` disables change-based telemetry for that sensor. (`CONFIG_SCHEMA_VERSION` → 3)
- **Universal Units in Alarm Logs:** Client alarm serial log now labels readings with the monitor's own unit instead of a hardcoded `in` suffix.
- **Alarm Hysteresis Fix:** High and low alarm clear bands are now decoupled, so a latched alarm can no longer get stuck when thresholds are close relative to the hysteresis band.
- **Sensor-Fault Hardening:** Total current-loop acquisition failure, invalid sensor ranges, and unknown interfaces now escalate a `sensor-fault` (return NAN) instead of reporting a plausible-but-fake `0`.
- **Wireless Command Safety:** Relay/serial/location/sync command inboxes now peek-validate-execute-delete (and gate future schema versions) instead of deleting before processing.
- **Server Identity/Schema Validation:** System-alarm, daily, and sensor paths validate the client UID and reject future-schema notes; sensor index is range-checked.
- **Config Dispatch & Offline Replay:** Larger config snapshot capacity (4096B) and offline note replay buffer (2304B) so large multi-sensor configs and daily reports survive caching and outages.
- **History Pruning:** Hot-tier prune now compacts survivors and skips pre-time-sync snapshots, preventing wrong-entry drops after a clock correction.
- **Daily Reconciliation:** Daily reports always include the alarm array (schema 2+), so the server can clear orphaned alarms when a clear note was lost.
- **Note:** `NOTEFILE_SCHEMA_VERSION` remains `2` — the telemetry/alarm/daily note wire format is unchanged.

### v1.1.8 (March 16, 2026)
- **Data Integrity:** Save all dirty data (registry, metadata, hot tier, history settings) before DFU/reboot — previously only saved config
- **Dedup Daily Summaries:** Persist last rollup date and remove duplicates on reboot to prevent double-counted daily entries
- **FTP Backup Expansion:** Added `tank_registry.json`, `client_metadata.json`, and `history_settings.json` to nightly FTP backup list
- **Crash Recovery:** Added `hot_tier.json` and `archived_clients.json` to orphaned `.tmp` file recovery
- **Warm Tier Fallback:** FTP monthly archives now aggregate warm tier daily summaries when hot tier has no data for the target month
- **SMS Rate-Limit Persistence:** `lastSmsAlertEpoch` and `smsAlertsInLastHour` now survive reboots via tank registry
- **FTP Sync Hour:** `ftpSyncHour` setting now actually controls when nightly FTP archive runs (was previously ignored)
- **History Slots Warning:** Rate-limited warning logged when all 20 tank history slots are exhausted
- **Default Fix:** `hotTierRetentionDays` default corrected from 730 to 90 to match actual ring buffer capacity
- **Stale Sensor Pruning:** 3-layer auto-pruning system — config-based periodic, per-sensor orphan (72h), dead client removal (7d)
- **FTP Archive Before Removal:** Clients active >30 days archived to FTP with date-stamped naming before deletion
- **Archived Clients API:** New `/api/history/archived` endpoint and Historical Data page section for browsing archived client data

### v1.1.7 (March 15, 2026)
- **Naming Refactor:** Complete elimination of tank-centric numbering from data model — `tankNumber` → `sensorIndex` with new optional `userNumber` display field
- **API Consistency:** All JSON API keys, C++ locals, JS properties, and URL parameters updated from `"tank"` to `"sensorIndex"`/`"sensor"`
- **Backward Compatibility Removal:** ~50 dual-key JSON parsing fallbacks removed across all three firmware files
- **Bug Fix:** Client `saveConfigToFlash()` now serializes `monitorType` (was silently dropped)
- **Bug Fix:** Client `serializeConfig()` fixed to emit `sensorIndex` correctly
- **Documentation:** 8 docs updated to reflect new naming conventions
- **URL Param Rename:** `/api/history?tank=` → `?sensor=`, `/api/history/yoy?tank=` → `?sensor=`

### v1.1.1 (February 20, 2026)
- **Viewer Fleet:** Viewer devices now join dedicated `tankalarm-viewer` fleet for fleet-scoped DFU and routing
- **Relay Forwarding:** New `relay_forward.qo`/`.qi` protocol for client-to-client relay commands via server
- **Serial ACKs:** Client emits `serial_ack.qo` processing/complete status during serial log requests
- **Config ACK Enhancements:** Config version hash (`cv`) tracked through dispatch → ACK cycle
- **ArduinoJson v7:** Full migration to auto-sizing `JsonDocument` in Server and Viewer (removed all capacity constants)
- **Notecard Hardening:** NULL-safe `card.uuid` handling across all three sketches
- **Watchdog Fix:** Corrected macro name to `TANKALARM_WATCHDOG_AVAILABLE` across all components
- **Memory Safety:** Use `JDelete` for unsent request cleanup; fix relay body allocation leak
- **Dead Code Removal:** ~300 lines of unused helpers removed from Common headers
- **Documentation:** 14 tutorial guides updated for three-fleet architecture

### v1.1.0 (February 19, 2026)
- **Security:** Constant-time PIN comparison to prevent timing attacks
- **Security:** Authentication rate limiting with exponential backoff and lockout
- **Security:** Hash table bounds checking to prevent out-of-bounds memory access
- **Security:** Client UID length validation with diagnostic logging
- **Security:** Buffer boundary fix for FTP response parsing
- **Server Console:** Configuration import/export (JSON backup & templating)
- **Server Console:** Unsaved changes warning with browser prompt
- **Server Console:** Configuration comparison with visual diff before deploy
- **Server Console:** Audit log tracking last 50 configuration changes
- **Server Console:** Contextual tooltips for complex configuration fields
- **Architecture:** Communication architecture review and documentation
- **Architecture:** Data usage analysis for standard vs. proxy patterns
- **Architecture:** Common header audit identifying constants to centralize
- **UI:** Centralized CSS with browser caching for faster page loads
- **Stability:** JavaScript null-safety hardening across dashboard pages
- **Stability:** UTF-8 BOM and struct compilation fixes

### v1.0.1 (January 13, 2026)
- Centralized CSS into single cached stylesheet
- UI header standardization (Action Bar layout)
- JavaScript null-safety hardening
- Compilation fixes (UTF-8 BOM, struct definitions)

### v1.0.0 (December 2025)
- Initial production release
- Client, Server, and Viewer firmware
- Blues Wireless fleet-based routing
- Web dashboard with SMS/email alerts
- LittleFS persistent storage
- Remote client configuration

---

**Built with ❤️ for industrial IoT applications**

*Last Updated: December 21, 2026*
