# TankAlarm-112025-Common

Shared library for TankAlarm 112025 Server, Client, and Viewer components.

## Overview

This library provides common constants, utility functions, platform abstractions, and Notecard helpers that are shared across all TankAlarm 112025 components.

## Installation

### Option 1: Symlink (Recommended for Development)

Create a symlink in your Arduino libraries folder:

**Windows (PowerShell as Admin):**
```powershell
New-Item -ItemType Junction -Path "$env:USERPROFILE\Documents\Arduino\libraries\TankAlarm-112025-Common" -Target "C:\path\to\SenaxTankAlarm\TankAlarm-112025-Common"
```

**Linux/macOS:**
```bash
ln -s /path/to/SenaxTankAlarm/TankAlarm-112025-Common ~/Arduino/libraries/TankAlarm-112025-Common
```

### Option 2: Copy

Copy the entire `TankAlarm-112025-Common` folder to your Arduino libraries folder:
- Windows: `%USERPROFILE%\Documents\Arduino\libraries\`
- Linux: `~/Arduino/libraries/`
- macOS: `~/Documents/Arduino/libraries/`

## Usage

Include the main header in your sketch:

```cpp
#include <TankAlarm_Common.h>
```

Or include specific headers:

```cpp
#include <TankAlarm_Platform.h>   // Platform detection and abstractions
#include <TankAlarm_Utils.h>      // Utility functions
#include <TankAlarm_Notecard.h>   // Notecard helper functions
```

## Components

### TankAlarm_Common.h
Main header that includes all other headers. Also defines:
- `FIRMWARE_VERSION` - Version string
- `FIRMWARE_BUILD_DATE` - Build date
- `NOTECARD_I2C_ADDRESS` - Default 0x17
- `NOTECARD_I2C_FREQUENCY` - Default 400kHz
- `MAX_TANK_RECORDS` - Default 64
- `WATCHDOG_TIMEOUT_SECONDS` - Default 30
- Notefile names (TELEMETRY_FILE, ALARM_FILE, etc.)

### TankAlarm_Platform.h
Platform detection and abstractions:
- PROGMEM compatibility for non-AVR platforms
- Filesystem availability detection
- Watchdog macros (`TANKALARM_WATCHDOG_KICK`, `TANKALARM_WATCHDOG_START`)
- POSIX file I/O helpers (Mbed OS only)
- `MbedWatchdogHelper` class

### TankAlarm_Utils.h
Utility functions:
- `strlcpy()` - Safe string copy (for platforms without it)
- `tankalarm_roundTo()` - Round float to decimal places
- `tankalarm_computeNextAlignedEpoch()` - Schedule aligned tasks

### TankAlarm_Notecard.h
Notecard helper functions:
- `tankalarm_ensureTimeSync()` - Sync time from Notecard
- `tankalarm_currentEpoch()` - Get current epoch from last sync

### TankAlarm_Solar.h
SunSaver MPPT solar charger monitoring via Modbus RTU over RS-485:
- `SolarConfig` - Configuration structure (slave ID, baud rate, thresholds)
- `SolarData` - Data structure with all readings and status
- `SolarManager` - Main class for polling and health assessment
- Modbus register definitions for SunSaver MPPT
- Battery voltage thresholds for 12V AGM systems
- Fault and alarm bitfield parsing
- Charge state descriptions (Night, Bulk, Absorption, Float, etc.)

**Hardware Required:**
- Arduino Opta with RS485 (WiFi/RS485 model or RS485 shield)
- Morningstar MRC-1 (MeterBus to EIA-485 Adapter) — **power switch must be ON** (LED is solid
  green either way; switch OFF = RS-485 side inert)
- SunSaver MPPT solar charge controller

### TankAlarm_Battery.h
Battery voltage monitoring sourced from the SunSaver MPPT (Modbus RS-485) or an external analog Vin voltage divider — auto-selected by the client's `getEffectiveBatteryVoltage()` with strict MPPT > Vin-divider priority. The Notecard `card.voltage` API is **not** used on the Blues "Wireless for Opta" carrier (the Notecard V+ is the regulated ~5V DC-DC rail, not the battery).

- `BatteryType` - Enum (LEAD_ACID_12V, LIFEPO4_12V, LIPO, CUSTOM)
- `BatteryAlertType` - Alert levels (NONE, LOW, CRITICAL, HIGH, DECLINING, USB_LOST, RECOVERED)
- `BatteryData` - Voltage from the active source, source identifier (`mode` = "mppt" | "vin-divider"), running min/max stats, validity flag
- `BatteryConfig` - Thresholds, poll interval, alert enable
- `initBatteryConfig()` - Initialize config with defaults for battery type
- `getBatteryStateDescription()` - User-friendly battery state description

**Features:**
- Running min/max voltage since the last daily report, included in the daily report
- Low / critical / high / recovery alerts (suppressed when MPPT is the active source so the
  alert path does not duplicate `solarCharger.alertOnLowBattery`)
- Daily-report battery section tagged with the active source (`battery.src`)

**Not currently implemented in firmware:**
- Trend analysis (daily/weekly/monthly voltage changes — the Notecard-provided trend window
  was removed with Fix 11; struct fields remain reserved but always read 0)
- State-of-charge estimation
- USB power fallback detection

**Hardware Required (at least one of):**
- SunSaver MPPT solar charge controller wired through a Morningstar MRC-1 (MeterBus to EIA-485 Adapter) for the RS-485 source
- External voltage divider (R1 high-side, R2 low-side) on an Opta analog input for the Vin divider source

With neither source enabled, battery voltage is unknown and battery alerts / daily-report battery section are skipped.

### TankAlarm_PanelDay.h
The watch on the solar panel itself: whether it still gives power, poll by poll, day by day and over two weeks. It needs ArduinoJson, so the client and the server include it themselves, and it has no Arduino dependency, so `tests/host/panel_day` runs it on a PC.
- `sunOn()` - The sun test for one poll of the SunSaver MPPT: the panel is at least 1 V above the battery, or at least 0.2 A is going into the battery. Both voltages are read on the same scale, so the test does not depend on it. A reading that the poll did not take (not a number) shows no sun, and the other one decides
- `Watch`, `Sample` - The client's side, fed every poll that succeeded: the day's figures from one daily report to the next (the minutes that polls covered, the minutes of them with sun, the panel's highest voltage and the best charging power), and the time without steady sun, which counts only time that polls covered. After 26 hours of it (`DARK_ALERT_SEC`) it asks for a solar alarm, `panel_dark`, again every 24 hours while it lasts, and for `panel_ok` once polls have shown sun for 10 minutes in a row, counted from the first of them: a poll after a gap starts the count over, so one reading with sun is never steady sun. The event it asks for is owed (`owed()`) until the client has made its note (`said()`). A poll may lack the panel's voltage or the charge current: the solar reader keeps the value of an earlier poll for one that comes out of its range, and the client gives the watch "not a number" in its place. The poll then counts with the reading it has, and the one that is missing is never the day's highest, never sun, and gives no power. A poll without the battery's voltage, or with neither reading, is passed over like one that failed. So a poll with no panel voltage and under 0.2 A going into the battery counts as no sun, which is wrong for a full battery in the sun whose panel voltage could not be read
- `writeDay()`, `writeAlert()` - The day in the daily report (`solar.panel`), and the alarm note
- `writeState()`, `readState()`, `readStateText()` - The day so far, the time without sun and the event that is still owed, in the client's flash, so that a restart has them as they were last written (the client sketch writes them every 6 hours, and at once for an event). `readStateText()` reads the copy from its text and tells a copy that there was no memory to read from one that is damaged: the first may be a good copy, so the client reads it again later and writes nothing over it until then
- `ClientPanel`, `Strip` - The server's side: a mark of each of a client's last 14 days (`STRIP_DAYS`), and what the client last said of its alarm. `addDay()` takes the day a daily report carries and says when the panel begins or stops dropping out: on 2 of the last 3 days it showed sun for less than 60% of what is usual for it, which is the median of the days kept that ended in the two weeks up to the newest (`USUAL_WINDOW_SEC`: the strip keeps a number of days, not a span of time, so after a client was away it still holds days of another season). A dropping out that was said stays said through any silence of the client, against the figure it was said against. Its beginning is an alert the server owes (`owed`, `OWED_DROP`) until `told()`, so that an email the Notecard does not take is tried again; its end takes that back. A day that arrives a second time changes nothing. Neither struct has a constructor, so the server's table of clients is still cleared and moved as plain memory
- `noteTime()` - The time a note stands for: the client's own, unless that is no time or is ahead of the time the note reached Notehub
- `writeClientLine()`, `readClientLine()`, `readClientLines()` - The server's file of them, `/panel_days.ndjson`, one line per client of `CLIENT_LINE_MAX` characters at the most, read a line at a time, with the alert that is still owed in it, so that a restart does not lose it. A line that is damaged, cut short or too long is passed over, and the others still load. `readClientLines()` also says whether it read the file whole (`whole`): not after a read error, and not when a line could not be read for lack of memory, which is not counted as a damaged one. The server writes the file only once it has read it whole, or has given it up
- `Arrival`, `arrivalOf()`, `takeArrival()`, `Arrivals` - What a note brings of a client's panel when it arrives at the server (the day of a daily report with what the report says of the alarm, or what an alarm note says), and the up to 40 of them (`ARRIVALS_MAX`) that wait while the server's file could not be read yet. What an arrival does depends on what the panel holds when it is taken, and on the order of the arrivals, so they are taken only once the file is read or given up, in the order they arrived: the table and the file then end as at a server that read the file at its start. One more than 40 has the oldest give way
- `empty()`, `lastHeard()`, `fresh()` - Whether a panel holds anything, when the server last heard of it (the server's table of panels, when full, gives up the one heard of longest ago), and whether that is recent enough for the daily email
- `writeStatus()` - What the site page makes each client's panel badge of
- `describeAlert()`, `describeAttention()`, `describeDropAlert()` - The words of the text message (without the panel's voltage for a note that has none), of the daily email's solar panel lines and of the email alert

**Not seen by it:** a panel that has lost part of its power but still fills the battery by mid-morning looks like a healthy one, because a full battery, not the panel, then sets the current.

## Example

```cpp
#include <TankAlarm_Common.h>
#include <Wire.h>
#include <Notecard.h>

Notecard notecard;
double gLastSyncedEpoch = 0.0;
unsigned long gLastSyncMillis = 0;

#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
MbedWatchdogHelper mbedWatchdog;
#endif

void setup() {
  Serial.begin(115200);
  
  Wire.begin();
  Wire.setClock(NOTECARD_I2C_FREQUENCY);
  
  notecard.begin(NOTECARD_I2C_ADDRESS);
  
  // Sync time
  tankalarm_ensureTimeSync(notecard, gLastSyncedEpoch, gLastSyncMillis, true);
  
  // Start watchdog
  #ifdef TANKALARM_WATCHDOG_AVAILABLE
    TANKALARM_WATCHDOG_START(mbedWatchdog, WATCHDOG_TIMEOUT_SECONDS * 1000);
  #endif
}

void loop() {
  // Periodic time sync
  tankalarm_ensureTimeSync(notecard, gLastSyncedEpoch, gLastSyncMillis);
  
  // Get current time
  double now = tankalarm_currentEpoch(gLastSyncedEpoch, gLastSyncMillis);
  
  // Kick watchdog
  #ifdef TANKALARM_WATCHDOG_AVAILABLE
    TANKALARM_WATCHDOG_KICK(mbedWatchdog);
  #endif
  
  delay(1000);
}
```

## Dependencies

- [Blues Wireless Notecard](https://github.com/blues/note-arduino) - Notecard Arduino library
- [ArduinoRS485](https://github.com/arduino-libraries/ArduinoRS485) - RS-485 hardware interface (for solar monitoring)
- [ArduinoModbus](https://github.com/arduino-libraries/ArduinoModbus) - Modbus protocol (for solar monitoring)

## License

Copyright (c) 2025-2026 Senax Inc. All rights reserved.
