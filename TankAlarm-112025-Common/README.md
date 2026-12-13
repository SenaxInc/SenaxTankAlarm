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

### TankAlarm_StoredFile.h
Keeps a failed read from costing the file (Mbed OS only). A file that is there and was not
read whole is never written over:
- `TankAlarmStored` - What a load found: none, read, unread (there, and not read this time) or damaged
- `tankalarm_posix_fopen_stored()` - Opens a stored file for a loader after a look at it with `stat()`: on LittleFS v1 the first look into a folder after a failed read can answer "not there" for a file that is there. A file that the look found is opened alone: its `.tmp` is never read in its place
- `tankalarm_posix_read_saved()` - Reads a whole file, or its lone `.tmp`, and tells "nothing saved" from "there and not read"
- `tankalarm_stored_may_save()` - Whether a save may write the file now; moves a damaged file aside as `<name>.bad`, and an unread one that the clients fill again as `<name>.unread`; once such a move failed, nothing is saved to the file until a restart
- `tankalarm_posix_set_aside()` - The move itself
- `tankalarm_mount_or_format()` - Mounts a file system, and formats only a device that holds none (a mount that fails for another reason leaves the device as it is)

Host tests: `tests/host/stored_file`.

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
- `BatteryData` - Voltage from the active source, source identifier (`mode` = "mppt" | "vin-divider"), the day's lowest and highest voltage (`voltageMin`, `voltageMax`), validity flag
- `BatteryConfig` - Thresholds, poll interval, alert enable
- `initBatteryConfig()` - Initialize config with defaults for battery type
- `getBatteryStateDescription()` - User-friendly battery state description

**Features:**
- The lowest and highest voltage sampled from readings made since the last daily report (until the first of them, the last reading before it stands in), included in the daily report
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
- `Watch`, `Sample` - The client's side, fed every poll that succeeded: the day's figures from one daily report to the next (the minutes that polls covered, the minutes of them with sun, the panel's highest voltage and the best charging power), and the time without steady sun, which counts only time that polls covered. A poll stands for the time since the poll before it, up to 15 minutes (`STEP_CAP_MS`), or up to three and a half times the time from one poll to the next where that is longer (`setPollInterval()`, which the client calls at each poll with how far apart its polls come now: what its settings give, or the average of the last three times from one try at a poll to the next where that is more, an hour at the most; so the time of two polls that failed between two that succeeded is always within it, up to three and a half hours). A poll that comes later than that stands for no time, as the first one after a start does: what the panel did meanwhile is not known. Nor does the first poll after the client said that its polls stopped or started over (`pollsStopped()`: solar monitoring is switched off, the solar reader is started again for new line settings or after a firmware update that failed, or the polls are set to another interval), however soon it comes: two polls with sun on either side of such a stop are not steady sun, and the time between them is not time without it. Nor does the first poll that counts after the tries at a poll failed, or were passed over, for more than half of the 49.7 days after which `millis()` starts over (`WRAP_GUARD_MS`): the client tells the watch of every try that failed (`tried()`, which `addPoll()` also calls for a poll that it passes over), and the watch lets the last poll go before the clock can make the next one look minutes after it. Without that, a client in CRITICAL_HIBERNATE, which sends no daily report to end the day, would carry the run of sun of its last poll before 49.7 days of failed polls on, and one poll with sun after them would be steady sun. A day begins at the daily report that ends the day before (`finishDay()`, which is given the report's time): the first poll after that report stands in the new day only for the time since it, and the time from a day's last poll to the report that ends it is in neither day, as no poll of that day read it. The time without steady sun counts all of it. The reading that the solar reader takes as it starts is given to the watch like a poll, with the time it was taken: before the client's next poll of the charger, or before the day ends where the client's daily report comes first. It is the first after the start or the stop, and the first poll that is due after it stands for the time since. In all else it is a poll too: without sun it raises the alarm or the repeat whose time has come, and tells one that is owed. It is left out where the client's copy of the day in flash is still to be read then, where the polls were set to another interval before it was given (the reading was taken before that stop), and where the charger is no longer polled by then (solar monitoring switched off, or the reader's RS-485 library not started again). A start of the reader before it is given takes a reading in its place. Sun at a poll that stands for no time still counts as a second of sun, and any sun is told as a minute at the least (`sunMinutesOf()`). So the day's figures tell of no sun only when no poll showed any, two cases aside: a poll with sun before the day has covered any time is not counted (a day never holds more sun than time), and a day that polls covered for under half a minute is reported with no minutes at all. The alarm's text is about the time from two hours into the time without steady sun on (`DARK_SETTLE_SEC`: sun in the first two hours is taken for the day's last light), or since the alarm before it was told, and says "no sun" only when no poll of that time showed any. After 26 hours without steady sun (`DARK_ALERT_SEC`) it asks for a solar alarm, `panel_dark`, again every 24 hours while it lasts, and for `panel_ok` once polls have shown sun for 10 minutes in a row, counted from the first of them: a poll after a gap starts the count over, so one reading with sun is never steady sun, and so does the day's end (`finishDay()`), so that steady sun is always 10 minutes of sun within one day, which the server's rule for a panel that drops out relies on. The event it asks for is owed (`owed()`) until the client has made its note (`said()`). A repeat that falls due while an alarm or a repeat is still owed joins it: what is owed stays the event it is, with the hours of now, the higher of the two voltages and the sun of both (all the time since the last alarm that was told), so that a first alarm that was never told is not made a repeat, which the client may leave out. The client makes the note of `owedNow()`: an alarm or a repeat that is told late (the client had no memory for its note when it fell due) tells of all the time until its telling. It has the hours that the time without steady sun has reached by then, so that the server's count of them, which a daily report may have brought up to date in between, does not go back, and the highest voltage and the sun in bursts of all those hours: with the figures of the event alone its text would say "no sun" of hours in which the panel showed some. `said()` then starts those figures over, so the repeat after it tells of the time since the telling, and still falls due 24 hours after the event. An alarm or a repeat that is still owed is not told while the sun is on, which is while the last poll that counted showed sun: `owedNow()` gives no event then, for the reason that the watch raises none during a run of sun. The run may turn steady, and then the sun's return takes the alarm's place; told in the run, the alarm would count the run's sun so far as sun in bursts. When the run breaks off, the next poll without sun tells the alarm, with the run as a burst. Until a poll shows no sun the alarm waits, however long that takes where the polls stop or fail meanwhile: `pollsStopped()`, the day's end and a poll that is passed over leave what the last poll showed (a restart does not keep it, and the alarm is then told at the first poll that counts unless that one shows sun). Nor is an alarm or a repeat told at a try that gave the watch nothing (`tried()`: a poll that failed, or one that `addPoll()` passed over, which read neither the panel's voltage nor the charge current): nothing is known of the panel then, after a restart nothing yet, and the next poll that counts tells it unless it shows sun. The highest voltage of an alarm's time is that of the polls that read the panel's voltage (`Change::voltsRead`): where none did, each reading the charge current alone, the alarm has none, its note leaves `avMax` out and the flash copy keeps none for it (`dV`, `evV`), as 0 V would read as an input with nothing behind it. The sun's return is told as it was, at any poll: with its hours, and with what the poll that brought it back read (`Change::back`), which the flash copy keeps with it. (The flash copy keeps what is owed until the client writes it again after the telling: a restart before that write, or after it failed and before a later one succeeded, tells the alarm a second time, from what the copy has and what the polls since the restart add to it until it is told. The copy is the one made at the event, or a later one, as the client also writes its copy every 6 hours and when a daily report ends the panel's day: so a second telling can give fewer hours than the first. It can also give more than the copy has: a higher voltage, when a poll since the restart showed one (the first poll too, at which the alarm is told unless it shows sun), and more time and sun where the alarm waits, for a poll without sun or for memory.) A poll may lack the panel's voltage or the charge current: the solar reader keeps the value of an earlier poll for one that comes out of its range, and the client gives the watch "not a number" in its place. The poll then counts with the reading it has, and the one that is missing is never the day's highest, never sun, and gives no power. A poll without the battery's voltage, or with neither reading, is passed over like one that failed. So a poll with no panel voltage and under 0.2 A going into the battery counts as no sun, which is wrong for a full battery in the sun whose panel voltage could not be read
- `Day`, `empty()` for a day - The day's figures as the watch holds them (`today()`), and whether a day holds nothing: no time that polls covered, and no reading of a poll that stood for none. The client goes by it while its charger is not polled (solar monitoring switched off, or its RS-485 library not started): a day that is not empty ends with the next daily report, unsent where monitoring is switched off, and after that nothing is ended or written while no poll is made. Four things aside: a flash copy that could not be read at the start is tried at each report, and when it reads, its day is ended there, unsent; a copy that never reads is given up after five tries, at the fourth report at the latest, and written over; a copy whose last write failed is written again at each report until a write succeeds; and where solar monitoring is switched on and its library did not start, the copy is written at each try at a firmware update, before the restart (not while it is still to be read). A copy that reads only after a daily report of the same run, at a poll too, has its day ended where it reads: the report could not carry that day, and ended it all the same (only that run knows of the report: after a restart that comes before that run has written over the copy, the copy's day is the one under way again)
- `writeDay()`, `writeAlert()`, `readingsToTell()` - The day in the daily report (`solar.panel`), the alarm note (without its highest panel voltage, `avMax`, where no poll of the alarm's time read the panel's voltage), and the battery's and panel's voltage and the charge current that the note gives: those of the poll at which it is made, and for `panel_ok` those of the poll that brought the sun back, however late its note is made (a return that the flash copy of an older version owed, which kept none, gives the battery's voltage of the poll at which its note is made, and neither of the other two)
- `writeState()`, `readState()`, `readStateText()` - The day so far, the time without steady sun and the event that is still owed (the sun's return with what its poll read), in the client's flash, so that a restart has them as they were last written (the client sketch writes them 6 hours after the last write, at once for an event, at the day's end, before a restart into new firmware (at each try at an update), when it gives up a copy that could not be read or reads one, with a day in it, only after a daily report, and when steady sun ends a time without it of two hours or more, `endedLongDark()`, that the copy still holds, which is each morning as a rule: five or six writes a day as a rule, five in clear weather; the 6-hourly writes, the day's end and the sun's return come to ten at the very most in a calendar day with one daily report, in weather made for it). `readStateText()` reads the copy from its text and tells a copy that there was no memory to read from one that is damaged: the first may be a good copy, so the client reads it again later and writes nothing over it until then, or until it gives the copy up after five tries
- `ClientPanel`, `Strip` - The server's side: a mark of each of a client's last 14 days (`STRIP_DAYS`), and what the client last said of its alarm. `addDay()` takes the day a daily report carries and says when the panel begins or stops dropping out: on 2 of the last 3 days that were judged, of those that ended in the 60 hours up to the newest (`lastDays()`, `DROP_WINDOW_SEC`: a day of which polls covered under 20 hours is passed over, and is not one of the three, but it does not let an older day in, so with one such day both of the others must be short, and the alert can come a day later than the last three days that were judged would give it; a panel of which no two days that were judged end within 60 hours of each other is not said to drop out at all) it showed sun for less than 60% of what is usual for it, which is the median of the days kept that ended in the two weeks up to the newest (`USUAL_WINDOW_SEC`: the strip keeps a number of days, not a span of time, so after a client was away it still holds days of another season). There is a usual figure only with five such days that were judged and had half an hour of sun or more (`DROP_MIN_DAYS`, `DARK_DAY_SUN_MIN`) and a median of two hours or more (`DROP_MIN_USUAL_MIN`); until then nothing is compared, so a panel that drops out from the first days the server hears of it has its short days become the usual ones, and nothing is said of it. Three good days before the short ones are enough when the short days still have half an hour of sun: days with less do not count toward the five, so after fewer than five good days nothing is said of such a panel either, and only the daily email's line and the badge tell of it. A day's minutes of sun are taken per 24 hours that polls covered (`sunPerDay()`), also where the badge and the daily email give them. A short day with under 10 minutes of sun in it (`noSteadySun()`) does not count toward the 2: the sun cannot have been steady in it, and such days are the client's alarm's to report, which comes once the time without steady sun reaches 26 hours (a single such day between two with sun can stay under that, and then only the daily email's line and the badge tell of it). What a new day's report says of the alarm is taken when its time is later than what the panel holds, so of a report and an alarm note of one minute the note stands. A dropping out that was said stays said through any silence of the client, against the figure it was said against. Its beginning is an alert the server owes (`owed`, `OWED_DROP`) until `told()`, so that an email the Notecard does not take is tried again; its end takes that back. The end of the day that began it is kept while it lasts (`dropAt`): the server makes that email's message id of it, so that the id is the same at every try, also after a restart, and the email bridge sends the email once where a try reached the Notecard and its answer was lost. That email tells of the last 3 days only while 2 of them are short (`describeDropAlert()`: it may go out days later, after good days or days that were not judged), and else of the earlier days that began it. A day whose report arrives late is looked at as a new one is, so that with it held the last 3 days can begin or end the dropping out; a day that arrives a second time changes nothing (looked at again right after it ended a dropping out, it could begin one at once, against the usual figure of the days held then). Neither struct has a constructor, so the server's table of clients is still cleared and moved as plain memory
- `noteTime()` - The time a note stands for: the client's own, unless that is no time or is more than 10 minutes (`CLOCK_AHEAD_SEC`) ahead of the time the note reached Notehub, or of the server's clock for a note without one. Then it is the note's time at Notehub, and no time when the note has none there: its day or alarm note is then not kept
- `ReportsTaken`, `reportHash()` - The daily reports whose panel days the server took into its table, known by an FNV-1a hash of their bodies as ArduinoJson writes them: the last 32 (`REPORTS_TAKEN_MAX`), in RAM. Notehub's route from the clients to the server can bring a report twice, in two notes with a time each (a call that it repeats after a timeout, or one sent again by hand from the route's log), and a report without a time of its own that the server takes would have its day kept once at each note's time. A report among these brings no day, and nor does one whose day waits for the file of panel days: the day holds its report's hash until it is taken in its turn (`Arrival`'s `report`, `Arrivals::holdsReport()`). One whose day was not taken (no place for its client in a full table, say, also in its turn after it waited, or its day gave way among more than wait) is not among them, and is handled again when it comes again. A report that comes again after 32 others were taken, or after the server started again, is a day of its own once more, and two days' reports of a client without a clock that are the same in every figure are taken for one report
- `writeClientLine()`, `readClientLine()`, `readClientLines()` - The server's file of them, `/panel_days.ndjson`, one line per client of `CLIENT_LINE_MAX` characters at the most, read a line at a time, with the alert that is still owed in it, so that a restart does not lose it, and the day that began the dropping out (`dropAt`), so that the email keeps its id. A line that is damaged, cut short or too long is passed over, and the others still load. `readClientLines()` also says whether it read the file whole (`whole`): not after a read error, and not when a line could not be read for lack of memory, which is not counted as a damaged one. The server writes the file only once it has read it whole, or has given it up, and it moves a file that it gave up, or of which no line is a client's panel, aside first (to `.unread` or `.bad`, by `tankalarm_stored_may_save()`) rather than write over it
- `Arrival`, `arrivalOf()`, `takeArrival()`, `Arrivals` - What a note brings of a client's panel when it arrives at the server (the day of a daily report with what the report says of the alarm, or what an alarm note says), and the up to 40 of them (`ARRIVALS_MAX`) that wait while the server's file could not be read yet. A client that the server removes meanwhile waits there in its turn as well (`ARRIVAL_GONE`): what arrived of it before goes with its panel then, and what arrives after begins a panel anew. `lastOf()` tells whether a removal of a client waits already. A day holds the hash of the daily report that brought it (`report`, which `arrivalOf()` leaves 0 for the server to fill), and `holdsReport()` finds a report sent again while its day waits; a day that gives way takes its hash with it. What an arrival does depends on what the panel holds when it is taken, and on the order of the arrivals, so they are taken only once the file is read or given up, in the order they arrived: the table and the file then hold the same panels as at a server that read the file at its start (their lines may stand in another order). One more than 40 has the oldest day or alarm note give way, and a removal only when nothing but removals waits; `dropped()` tells the server so, which then has no panel of a full table give way to a day that ends within two days of what it had heard by then (a day that waited, or one that arrives in the two days after), as reports of that table's panels may be among what is missing
- `empty()`, `lastHeard()`, `statusAt()`, `fresh()`, `givesWayTo()` - Whether a panel holds anything, when the server last heard of it, the time its status stands for (the client's last word of its alarm while that is on, otherwise the end of the newest day: an alarm note that came after that day does not make the day recent), whether that is recent enough for the daily email, and whether, in a table that is full (the server keeps the panels of 20 clients), it gives way to a client that the table does not hold. Only the panel heard of longest ago can (of several heard of at the same time the one with the lowest id, so that the order of the table does not decide it), only to a daily report that carries the newcomer's panel day, and only when the server had not heard of it for more than two days before the end of that day. Otherwise nothing of the newcomer's panel is kept and the panels in the table keep their days: were the one heard of longest ago to give way whatever its age, one client too many would have every panel lose its days within a day. An alarm note never has a panel give way (the server gives 0 as its time, at which none does): the server takes the alarm notes ahead of the daily reports that wait, so after a day without a link an alarm note would be held against a table that those reports had not yet brought up to date, and a panel that reports would give way. The rule cannot tell a silence of every panel at once from panels that went quiet: after more than two days in which the server heard of none of them, all count as quiet, and the first report of a client beyond the table takes a place
- `writeStatus()` - What the site page makes each client's panel badge of, with the end of the newest day (`day`) beside the time the server last heard of the panel (`at`): once that day ended more than two days ago, the page shows what it says as old, and the alarm without its figures
- `describeAlert()`, `describeAttention()`, `describeDropAlert()` - The words of the text message (without the panel's voltage for a note that has none, and for an alarm whose note has no highest voltage, `readAlert()`'s `Alert::voltsRead`, with neither a voltage nor what one would tell of the panel's input: it says that only the charge current was read), of the daily email's solar panel lines and of the email alert. A text message about a time with sun in bursts says "no steady sun" in its shortened forms too (for a buffer that the full text does not fit), and the daily email's line says "no steady sun" of every alarm of the client: the server keeps the alarm's hours, not whether the panel showed sun in bursts meanwhile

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
