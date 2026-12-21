# TankAlarm 112025 Client - Blues Opta

Multi-purpose monitoring client using Arduino Opta with Blues Wireless Notecard cellular connectivity.

## Overview

The TankAlarm 112025 Client monitors tanks, engines, pumps, and other equipment using various sensor types and reports data to a central server via Blues Wireless Notecard. Key features include:

- **Cellular connectivity** via Blues Wireless Notecard
- **Multi-monitor support** - Monitor up to 8 sensors per device
- **Flexible object types** - Tanks, engines, pumps, gas systems, flow meters
- **Multiple sensor interfaces** - Digital, analog voltage, 4-20mA, pulse/RPM
- **Configurable alarms** - High and low thresholds per monitor
- **Remote configuration** - Update settings from server web interface
- **Persistent storage** - LittleFS internal flash (no SD card needed)
- **Fleet-based communication** - Simplified device-to-device routing
- **Watchdog protection** - Auto-recovery from hangs (30 seconds; once it runs, the Notecard library kicks it before and right after each request, so a request that the Notecard answers late does not restart the client)

## Architecture

### Object Types (What You're Monitoring)
The system separates **what** is being monitored from **how** it's measured:

| Object Type | Description | Typical Sensors |
|-------------|-------------|-----------------|
| `tank` | Liquid storage tank | 4-20mA level sensor, float switch |
| `engine` | Engine or motor | Hall effect RPM sensor |
| `pump` | Pump operation | Digital status, flow meter |
| `gas` | Gas pressure system | 4-20mA pressure transducer |
| `flow` | Flow measurement | Pulse-based flow meter |
| `custom` | User-defined | Any sensor type |

### Sensor Interfaces (How You're Measuring)
| Interface | Description | Output Type |
|-----------|-------------|-------------|
| `digital` | Binary on/off | Float state (0/1) |
| `analog` | Voltage output | Raw voltage (V) |
| `currentLoop` | 4-20mA | Raw milliamps (mA) |
| `pulse` | Pulse counting | RPM or flow rate |

## Hardware

- **Arduino Opta Lite** - Industrial controller with built-in connectivity
- **Blues Wireless for Opta** - Cellular Notecard carrier
- **Arduino Opta Ext A0602** - Analog expansion module for sensors
- Analog sensors compatible with 0-10V or 4-20mA inputs

## Quick Start

### 1. Hardware Setup
1. Install Blues Wireless for Opta carrier on Arduino Opta
2. Activate Notecard with Blues Wireless (see [blues.io](https://blues.io))
3. Connect Arduino Opta Ext A0602 for analog inputs
4. Connect sensors to appropriate inputs

### 2. Software Setup
1. Install Arduino IDE 2.x or later
2. Install Arduino Mbed OS Opta Boards core via Boards Manager
3. Install required libraries:
   - **ArduinoJson** (version 7.x or later)
   - **Blues Wireless Notecard** (latest)
   - LittleFS (built into Mbed core)
4. Open `TankAlarm-092025-Client-BluesOpta.ino` in Arduino IDE
5. Update `PRODUCT_UID` to match your Blues Notehub project
6. Compile and upload to Arduino Opta

**For detailed step-by-step instructions, see [INSTALLATION.md](INSTALLATION.md)**

**For Notecard I2C diagnostics/recovery, see [../Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md](../Tutorials/Tutorials-112025/I2C_UTILITY_GUIDE.md)**

### 3. Blues Notehub Setup
1. Create account at [notehub.io](https://notehub.io)
2. Create a product for your tank alarm system
3. Create fleet named `tankalarm-clients`
4. Assign client Notecards to the client fleet
5. Claim your Notecard into the product

### 4. Configuration
The client creates a default configuration on first boot. You can update configuration:

**Via Server Web Interface (Recommended):**
1. Deploy the TankAlarm 112025 Server
2. Access server dashboard at `http://<server-ip>/`
3. Select client from dropdown
4. Update settings (site name, monitors, thresholds, etc.)
5. Click "Send Config to Client"

**Default Configuration:**
- Sample interval: 1800 seconds (30 minutes)
- Single monitor: "Tank A" (tank, analog)
- High alarm: 110 inches
- Low alarm: 18 inches
- Server fleet: "tankalarm-server"

## Configuration Fields

### Basic Settings
- **Site Name**: Descriptive location (e.g., "North Tank Farm")
- **Device Label**: Short identifier (e.g., "Tank-01")
- **Server Fleet**: Fleet name for routing data (default: "tankalarm-server")

### Sampling Settings
- **Sample Interval**: Seconds between sensor readings (default: 1800)
- **Level Change Threshold**: Change amount to trigger telemetry (0 to disable)

### Monitor Configuration (per monitor)
- **Monitor ID**: Single letter identifier (A-H)
- **Monitor Name**: Descriptive name
- **Object Type**: What is being monitored (tank, engine, pump, gas, flow, custom)
- **Sensor Interface**: How measurement is taken (digital, analog, currentLoop, pulse)
- **High Alarm**: Threshold for high alarm
- **Low Alarm**: Threshold for low alarm
- **Measurement Unit**: Display unit ("inches", "rpm", "psi", "gpm", etc.)
- **Analog Pin**: Arduino Opta analog input (A0-A7, I1-I8)

### 4-20mA Current Loop Sensor Configuration

For 4-20mA current loop sensors, two mounting options are supported. The implementation uses the sensor's **native measurement range** (sensorRangeMin/Max/Unit) for accurate pressure-to-height conversions.

#### Pressure Sensor (Bottom-Mounted)
Used for sensors like the Dwyer 626-06-CB-P1-E5-S1 (0-5 PSI) mounted near the bottom of the tank.

- **Current Loop Type**: "pressure"
- **How it works**: Measures the pressure of the liquid column above the sensor
  - 4mA = `sensorRangeMin` (e.g., 0 PSI = no liquid above sensor)
  - 20mA = `sensorRangeMax` (e.g., 5 PSI = max liquid height)
- **Sensor Range**: The native measurement range from the sensor datasheet
  - `sensorRangeMin`: Minimum pressure at 4mA (typically 0)
  - `sensorRangeMax`: Maximum pressure at 20mA (e.g., 5 for 0-5 PSI)
  - `sensorRangeUnit`: Pressure unit - "PSI", "bar", "kPa", "mbar", or "inH2O"
- **Sensor Mount Height**: Height of sensor above tank bottom (usually 0-2 inches)

**Known Limitation - Blind Spot:** Pressure sensors cannot detect liquid levels below their mount height. When the tank is empty (0 PSI), the reported level will be the sensor mount height (e.g., 2"), not 0". Mount the sensor as close to the tank bottom as possible to minimize this blind spot.

**Pressure-to-Height Conversion:**
The system automatically converts pressure to inches using these factors:
- 1 PSI = 27.68 inches of water
- 1 bar = 401.5 inches of water
- 1 kPa = 4.015 inches of water
- 1 mbar = 0.4015 inches of water
- 1 inH2O = 1 inch of water

**Example Configuration** (0-5 PSI sensor on 120" tank):
- Sensor mounted 2 inches above tank bottom
- Max sensor range = 5 PSI = ~138 inches of water column
- Configuration:
  - `currentLoopType`: "pressure"
  - `sensorRangeMin`: 0
  - `sensorRangeMax`: 5
  - `sensorRangeUnit`: "PSI"
  - `sensorMountHeight`: 2.0

**How It Works:**
1. 4mA → 0 PSI → 0 inches of liquid above sensor
2. Total height = 0 + 2" mount height = 2" (minimum reported value due to blind spot)
3. When tank fills: 12mA → 2.5 PSI → 69.2" + 2" = 71.2" total

#### Ultrasonic Sensor (Top-Mounted)
Used for sensors like the Siemens Sitrans LU240 mounted on top of the tank looking down.

- **Current Loop Type**: "ultrasonic"
- **How it works**: Measures the distance from the sensor to the liquid surface
  - 4mA = `sensorRangeMin` (minimum distance, typically a blind spot)
  - 20mA = `sensorRangeMax` (maximum measurable distance)
- **Sensor Range**: The native measurement range from the sensor datasheet
  - `sensorRangeMin`: Minimum distance at 4mA (e.g., 0.5m for blind spot)
  - `sensorRangeMax`: Maximum distance at 20mA (e.g., 10m)
  - `sensorRangeUnit`: Distance unit - "m", "cm", "ft", or "in"
- **Sensor Mount Height**: Distance from sensor to tank bottom when tank is empty (in inches)

**Distance Unit Conversion:**
The system automatically converts distance to inches using:
- 1 m = 39.3701 inches
- 1 cm = 0.393701 inches
- 1 ft = 12 inches

**Example Configuration** (ultrasonic sensor with 0.5-10m range on 10-foot tank):
- Sensor mounted 124 inches above tank bottom (tank is 120" + 4" clearance)
- Configuration:
  - `currentLoopType`: "ultrasonic"
  - `sensorRangeMin`: 0.5 (blind spot in meters)
  - `sensorRangeMax`: 10.0 (max range in meters)
  - `sensorRangeUnit`: "m"
  - `sensorMountHeight`: 124.0

**How It Works:**
1. 4mA → 0.5m (19.7") → liquid level = 124" - 19.7" = 104.3" (nearly full)
2. 20mA → 10m (393.7") → liquid level = 124" - 393.7" = clamped to 0" (empty/beyond range)

**Calibration Tips for 4-20mA Sensors:**
1. Record the actual mA output at known liquid levels (empty, half-full, full)
2. Verify sensor mount height is accurate using a tape measure
3. Enter the correct sensor native range (as specified in sensor datasheet)
4. For pressure sensors: account for specific gravity if not measuring water (multiply PSI by 1.0/SG)
5. Check for temperature effects on readings (cold liquids are denser)

### Float Switch Configuration (Digital Sensors)
Float switches can be configured as either normally-open (NO) or normally-closed (NC):

- **Digital Switch Mode**: "NO" (normally-open) or "NC" (normally-closed)
  - **NO (Normally-Open)**: Switch is open by default, closes when fluid reaches the switch position
  - **NC (Normally-Closed)**: Switch is closed by default, opens when fluid reaches the switch position
- **Digital Trigger**: When to trigger the alarm
  - "activated": Alarm when switch is activated (fluid present)
  - "not_activated": Alarm when switch is not activated (fluid absent)

**Wiring Note**: For both NO and NC float switches, connect the switch between the digital input pin and GND. The Arduino uses an internal pull-up resistor, and the software interprets the signal based on your configured switch mode. The wiring is the same for both modes - only the software interpretation changes.

### Analog Voltage Sensor Configuration

For analog voltage sensors (like the Dwyer 626 series with voltage output), the system supports the same native range configuration as 4-20mA sensors. This allows you to specify both the voltage range and pressure range for accurate pressure-to-height conversion.

**Supported Voltage Output Configurations:**
- 0-10V (default)
- 0-5V
- 1-5V  
- 0.5-4.5V
- 2-10V
- Any configurable range

**Configuration Parameters:**
- `analogVoltageMin`: Minimum voltage output (e.g., 0.0 for 0-10V, 1.0 for 1-5V)
- `analogVoltageMax`: Maximum voltage output (e.g., 10.0 for 0-10V, 5.0 for 1-5V)
- `sensorRangeMin` / `sensorRangeMax`: Pressure range in native units
- `sensorRangeUnit`: Pressure unit - "PSI", "bar", "kPa", "mbar", or "inH2O"
- `sensorMountHeight`: Height of sensor above tank bottom (inches)

**Example Configuration** (Dwyer 626 with 1-5V output, 0-5 PSI range):
- Configuration:
  - `sensorType`: "analog"
  - `analogVoltageMin`: 1.0
  - `analogVoltageMax`: 5.0
  - `sensorRangeMin`: 0
  - `sensorRangeMax`: 5
  - `sensorRangeUnit`: "PSI"
  - `sensorMountHeight`: 2.0

### Hall Effect RPM Sensor Configuration

Hall effect sensors can be used to measure RPM (rotations per minute) for applications such as pump monitoring, motor speed tracking, or flow measurement. The system supports multiple types of hall effect sensors and detection methods.

**Sensor Types:**

1. **Unipolar** (default)
   - Triggered by a single magnetic pole (usually South pole)
   - Resets when magnetic field is removed
   - Output: Active LOW when magnet present, HIGH when absent
   - Use case: Simple magnet detection, one pulse per rotation

2. **Bipolar (Latching)**
   - Requires South pole to turn ON and North pole to turn OFF
   - Maintains state until opposite pole is detected
   - Output: Latches between HIGH and LOW states
   - Use case: Motor applications, precise position sensing

3. **Omnipolar**
   - Responds to either North or South pole
   - Simplifies magnet placement and orientation
   - Output: Toggles on any magnetic field
   - Use case: Flexible installations, bidirectional sensing

4. **Analog (Linear)**
   - Outputs voltage proportional to magnetic field strength
   - Can be used in digital threshold mode
   - Output: Voltage varies with field strength
   - Use case: Distance or angle measurement, fuel gauges

**Detection Methods:**

1. **Pulse Counting** (default)
   - Counts all pulses over a configurable sampling period (default 60 seconds)
   - More accurate for steady speeds
   - Averages multiple revolutions for better precision
   - Formula: RPM = (pulses × 60000) / (sample_duration_ms × pulses_per_rev)
   - Minimum detectable RPM = 60000 / (sample_duration_ms × pulses_per_rev)
     - With 60s sampling and 1 pulse/rev: minimum 1 RPM

2. **Time-Based**
   - Measures the period between two consecutive pulses
   - More responsive to speed changes
   - Works with fewer pulses (minimum 2)
   - More flexible for different magnet types and orientations
   - Formula: RPM = 60000 / (period_ms × pulses_per_rev)

3. **Accumulated Mode** (for very low RPM < 1)
   - Counts pulses between telemetry reports (e.g., 30 minutes)
   - Enable with `rpmAccumulatedMode: true`
   - Ideal for slow-moving pumps, flow meters, or agitators
   - Formula: RPM = (accumulated_pulses × 60000) / (elapsed_ms × pulses_per_rev)
   - With sampleSeconds=1800 (30 min) and 1 pulse/rev: detects down to 0.033 RPM

**Configuration Parameters:**
- `sensorType`: "rpm"
- `rpmPin`: Digital input pin for hall effect sensor (uses internal pull-up)
- `pulsesPerRevolution`: Number of pulses generated per complete rotation (default: 1)
  - Single magnet: 1 pulse per revolution
  - Multiple magnets: Set to number of magnets
  - **Note:** For **bipolar** or **omnipolar** sensors, a single magnet generates 2 pulses per revolution (one for each pole). Set `pulsesPerRevolution` to `2 × number of magnets` in these cases.
- `hallEffectType`: Sensor type - "unipolar", "bipolar", "omnipolar", or "analog"
- `hallEffectDetection`: Detection method - "pulse" or "time"
- `rpmSampleDurationMs`: Sample duration in milliseconds (default: 60000 = 60 seconds)
  - Longer durations detect lower RPM but increase measurement time
  - For 0.1 RPM detection without accumulated mode: use 600000 (10 minutes)
- `rpmAccumulatedMode`: Set to `true` for very low RPM measurement (< 1 RPM)
  - Counts pulses between telemetry reports instead of during a fixed sample window
  - Best for applications where RPM is very slow (e.g., 0.1 RPM = 1 rotation per 10 minutes)
- `highAlarm`: Maximum expected RPM for alarm (e.g., 3000)
- `lowAlarm`: Minimum expected RPM for alarm (e.g., 100)

**Example Configuration** (Motor monitoring with 4 magnets):
```json
{
  "sensor": "rpm",
  "rpmPin": 2,
  "pulsesPerRev": 8,
  "hallEffectType": "omnipolar",
  "hallEffectDetection": "time",
  "highAlarm": 3000,
  "lowAlarm": 500
}
```
Note: With omnipolar sensor and 4 magnets, use pulsesPerRev = 8 (2 pulses per magnet × 4 magnets)

**Example Configuration** (Slow pump flow meter - 0.1 RPM detection):
```json
{
  "sensor": "rpm",
  "rpmPin": 3,
  "pulsesPerRev": 1,
  "hallEffectType": "unipolar",
  "hallEffectDetection": "pulse",
  "rpmAccumulatedMode": true,
  "highAlarm": 10,
  "lowAlarm": 0.05
}
```
Note: With accumulated mode enabled and 30-minute sample intervals, this can detect down to 0.033 RPM

**Wiring:**
- Connect hall effect sensor VCC to 5V or 3.3V (check sensor datasheet)
- Connect sensor GND to Arduino GND
- Connect sensor output to configured digital pin
- No external pull-up needed (Arduino uses internal pull-up)

**Tips:**
- Use "time" detection for faster response to speed changes
- Use "pulse" detection for better accuracy at steady speeds
- Use `rpmAccumulatedMode: true` for very slow rotation (< 1 RPM)
- For multiple magnets, set `pulsesPerRev` to the number of magnets
- For omnipolar sensors, each magnet passing creates 2 pulses (both N and S poles trigger)
- Monitor both high and low thresholds to detect over-speed and stall conditions

### Solar Charger Monitoring (SunSaver MPPT)

The system supports optional monitoring of Morningstar SunSaver MPPT solar battery chargers via Modbus RTU over RS-485. This enables:

- **Battery voltage monitoring** - Track charge state and detect low battery conditions
- **Solar panel voltage monitoring** - Verify solar input is functioning
- **Charge current monitoring** - See how much power is being harvested
- **Fault detection** - Immediate alerts for overcurrent, overvoltage, or hardware faults
- **Daily statistics** - Min/max voltage, amp-hours charged, included in daily reports
- **Battery health alerts** - SMS/email warnings when battery voltage drops below thresholds

**Required Hardware:**

1. **Arduino Opta with RS485** - Use Opta WiFi (AFX00002) or Opta RS485 (AFX00001), both of which include built-in RS485. Opta Lite (AFX00003) requires an external RS485 transceiver.

2. **Morningstar MRC-1 Adapter** (MeterBus to EIA-485)
   - Converts SunSaver's proprietary RJ-11 MeterBus to industry-standard RS-485
   - Powered by the SunSaver via RJ-11 cable - no external power needed
   - **⚠ The MRC-1's power switch MUST be ON.** With the switch OFF the adapter's LED still
     glows solid green (it idles on MeterBus power), but its RS-485 side is completely inert —
     it will not translate or respond to any bus traffic. This exact condition caused a
     months-long "dead link" on the bench (2026-04→07): two different MRC-1 units, correct
     wiring, healthy SunSaver, LED green — zero communication until the switch was flipped ON.
   - Simply connect to SunSaver RJ-11 port, wire RS-485 terminals to Opta, **switch ON**
   - Purchase from Morningstar or authorized distributors

3. **SunSaver MPPT Solar Charge Controller** - Any model in the SunSaver MPPT family

**RS-485 Wiring (Using MRC-1):**

Morningstar uses the older convention where their Terminal A is the inverting/negative line (DATA-) and Terminal B is the non-inverting/positive line (DATA+). This is opposite of the modern DATA+/DATA- convention used on the Arduino Opta, so the wires must be **crossed**:

| Arduino Opta RS485 | MRC-1 Terminal | Function |
|--------------------|----------------|----------|
| **A** (DATA+) | **Terminal B** (Morningstar "+", non-inverting, MARK=high) | Data Positive |
| **B** (DATA-) | **Terminal A** (Morningstar "-", inverting, MARK=low) | Data Negative |
| **GND** | **Terminal G** | Signal Ground |

> **Source:** Morningstar Technical Support — Terminal A on Morningstar charge controllers and the MRC-1 is inverted from the UART pin (MARK=low), and Terminal B is the same as the UART pin (MARK=high). Most modern RS-485 adapters use the opposite convention, so Morningstar A connects to the adapter's B / DATA-, and Morningstar B connects to the adapter's A / DATA+.
>
> **Troubleshooting:** If communication fails after correct wiring, verify (1) **the MRC-1's
> power switch is ON** — a solid-green LED does NOT confirm this; the adapter idles green on
> MeterBus power with its RS-485 side dead when the switch is OFF, (2) Signal Ground is
> connected, (3) the SunSaver's RJ-11 cable is fully seated into the MRC-1 (the MRC-1 is
> bus-powered from the SunSaver), (4) Modbus framing is 8N2, and (5) slave ID and baud rate
> match the SunSaver. A healthy link makes the MRC-1 LED flicker amber/red on every poll;
> steady green during active polling means the adapter is not seeing/translating traffic.

**Configuration Parameters:**

```json
{
  "solarCharger": {
    "enabled": true,
    "slaveId": 1,
    "baudRate": 9600,
    "timeoutMs": 200,
    "pollIntervalSec": 60,
    "batteryLowV": 11.8,
    "batteryCriticalV": 11.5,
    "batteryHighV": 14.8,
    "alertOnLow": true,
    "alertOnFault": true,
    "alertOnCommFail": false,
    "includeInDaily": true
  }
}
```

**Configuration Fields:**

| Field | Default | Description |
|-------|---------|-------------|
| `enabled` | `false` | Enable solar charger monitoring |
| `slaveId` | `1` | Modbus slave ID of SunSaver (usually 1) |
| `baudRate` | `9600` | Serial baud rate (typically 9600) |
| `timeoutMs` | `200` | Modbus read timeout in milliseconds |
| `pollIntervalSec` | `60` | How often to poll charger (seconds) |
| `batteryLowV` | `11.8` | Low voltage warning threshold (12V AGM) |
| `batteryCriticalV` | `11.5` | Critical voltage alarm threshold |
| `batteryHighV` | `14.8` | High voltage (overcharge) threshold |
| `alertOnLow` | `true` | Send alerts for low battery, and for a solar panel without steady sun (see Solar panel watch) |
| `alertOnFault` | `true` | Send alerts for charger faults |
| `alertOnCommFail` | `false` | Alert on RS-485 communication failure |
| `includeInDaily` | `true` | Include solar data in daily report |

**Battery Voltage Thresholds (12V AGM):**

| Voltage | State | Description |
|---------|-------|-------------|
| < 11.5V | Critical | Battery damage imminent, immediate alarm |
| 11.5-11.8V | Low | Battery should be charged soon, warning |
| 12.0-13.4V | Normal | Healthy operating range |
| 13.4-14.4V | Charging | Bulk or absorption charging |
| 14.4-14.8V | Float | Fully charged, maintenance mode |
| > 14.8V | High | Overcharge condition, investigate |

**Charge States:**

| State | Description |
|-------|-------------|
| Night | Solar offline, battery supplying loads |
| Bulk | Rapid charging (battery < 80%) |
| Absorption | Finishing charge (battery 80-100%) |
| Float | Fully charged, maintenance mode |
| Equalize | Optional equalization charge |
| Fault | Hardware fault detected |

**Data Included in Daily Report:**

When `includeInDaily` is enabled, the daily report includes:
- Current battery voltage
- Current array (solar) voltage  
- Current charge current
- Charge state
- Daily min/max battery voltage
- Amp-hours charged today
- Health status (battery OK, communication OK)
- Any active faults or alarms
- The solar panel's day (`solar.panel`): the minutes that polls covered, the minutes of them with sun on the panel, the panel's highest voltage and the best charging power; and, once the client's clock is set, its profile of the last 24 hours by the half hour (`wh`, `pk`, `prof`: see Solar panel watch), and what the charger's LOAD output gave in the day (`use`, Wh), for a day of which every poll read it

**Example Alert Message:**

```

### Non-Modbus Solar Charger Support (SunKeeper-6 / Basic Regulators)

You can still run solar-powered deployments without Modbus telemetry.

Use this path when the charge controller does not expose RS-485/Modbus data
(for example, SunKeeper-6 style PWM regulators).

What remains supported in firmware:

- Power-state control via `solarPowered`
- Battery health via `batteryMonitor` (sources from SunSaver MPPT or Vin divider; never the
  Notecard on Opta — see "Battery Voltage Monitoring" below)
- Optional analog divider voltage monitoring (`vinMonitor`)
- Daily reporting and alarm logic based on available battery sources

What is not available in this mode:

- SunSaver register telemetry (charge state, fault/alarm bitfields, array voltage, charge current)
- RS-485 communication diagnostics for the charger

Configuration guidance:

- Keep `solarPowered: true`
- Keep `solarCharger.enabled: false` (this disables Modbus path)
- Use `powerSource: solar` or `powerSource: solar_vin` for basic PWM chargers (for example SunKeeper-6)
- Use `powerSource: solar_mppt` for higher-quality non-monitored chargers (still no RS-485 monitoring)
- Enable `batteryMonitor` and/or `vinMonitor` to keep battery protection features

Hardware guidance:

- Opta Lite (AFX00003) is sufficient for this mode
- No RS-485 transceiver or MRC-1 adapter is required
Solar: Battery voltage CRITICAL (11.3V)
Site: North Tank Farm
Charge State: Night
Faults: None
Action: Check solar panel connections and battery
```

**Troubleshooting:**

| Issue | Solution |
|-------|----------|
| No communication | Check RS-485 wiring, swap A/B if needed |
| Slave not found | Verify Modbus slave ID (check SunSaver DIP switches) |
| Intermittent reads | Increase `timeoutMs` to 500, check cable length |
| No data in daily | Verify `includeInDaily` is true |
| No alerts | Check `alertOnLow` and `alertOnFault` settings |

#### Solar panel watch

A panel that stops giving power used to show only weeks later, as a flat battery: the daily report carries the panel's voltage as it is when the report is built, which is at night. So the client judges every poll of the SunSaver MPPT that succeeds. There is sun on the panel when the panel reads at least 1 V above the battery, or at least 0.2 A is going into the battery. Both voltages come from the controller on the same scale, so the test does not depend on that scale. A panel voltage or a charge current that the controller gives out of its range is not taken (the solar reader keeps the value of the poll before in its place, which the daily report's `solar.av` and the other solar alarms then carry): the watch judges such a poll by the other reading alone, and the reading that is missing is never the day's highest voltage and gives no power. So a poll without a panel voltage and with under 0.2 A going into the battery counts as no sun, which is wrong for a full battery in the sun whose panel voltage could not be read.

- **The day's figures**, from one daily report to the next, go to the server in the daily report's solar block (`solar.panel`, so `includeInDaily` has to be on): the minutes that polls covered, the minutes of them with sun, the panel's highest voltage and the best charging power. With them goes the profile of the last 24 hours by the half hour, once the client's clock is set: the energy that went into the battery while the panel had sun (`wh`, Wh: a half hour with sun counts whole, at the mean power of its polls, so that polls that missed part of it take nothing from the day), the best half hour's mean charging power (`pk`, W), and in `prof` a character for each half hour of the UTC day, the first for 00:00 to 00:30: `-` where polls covered less than 5 minutes of it, `.` where less than 5 minutes of it had sun, and `0` to `9` for its mean power in tenths of the best half hour's, which has `9`. It is of the 24 hours before the report, whenever that goes out: a half hour in which the link was down, the client was off or its clock not yet set shows as `-`, and a report has no profile until polls with a clock have covered 5 minutes of a half hour that is over. After the clock is set back by less than a day, a report has none until the clock is back in the half hour it had reached: the half hours held are still the 24 hours before that one. It adds about 80 characters to the report. A client none of whose monitors reports daily sends the daily report for this block alone (it sent none before). A client with the charger and no monitors at all needs no more configuration: it asks the server for notes as a client with monitors does (every hour on solar power and every 10 minutes on the grid, 4 and 12 times as long in ECO and LOW_POWER, and its Notecard looks for them every hour on solar power), and does not register itself as a client that awaits its configuration. Only a client with neither monitors nor a charger does that, at its start and every 6 hours, and asks for notes every minute (its Notecard every 5 minutes on solar power). Without the block it still sends none, and the day's figures are dropped at the hour of the report. Sun at any poll counts, for a minute at the least, so the minutes with sun are 0 only when no poll showed any. Two cases aside: a poll with sun that comes before the day has covered any time is not counted, and a day that polls covered for under half a minute is reported with no minutes at all. A day begins at the report that ends the day before: the first poll after that report stands in the new day only for the time since it. The time from a day's last poll to the report that ends it is in neither day: no poll of that day read it (a poll stands for the time since the poll before it), and the last poll's reading is not taken to hold until the report. That is under one poll interval as a rule (a minute by default), and the time without steady sun counts it all the same. The client copies the figures to its flash, with the half hours and the time without steady sun: 6 hours after the last copy, when the day ends, before it restarts into new firmware, and when steady sun ends a time without it of two hours or more that the copy still holds (each morning, as a rule; in broken weather not at every break in the cloud, since the copy made at the first of them holds none of the time since). That is five or six writes a day as a rule, five in clear weather. Weather made for it, with a break in the cloud just after each write, can bring a calendar day to ten at the very most (four 6-hourly writes and the day's end, each with one write for the sun's return after it). Each time the alarm has something to say adds two, each try at a firmware update one (a try that fails too), or two with the sun's return after it, and a start at which the copy cannot be read at once can add one, when the copy is given up or reads, with a day in it, only after a daily report. A restart loses up to 6 hours of the day's figures and of the half hours (those show as `-`). The time without steady sun comes back as the last copy had it: up to 6 hours short, or, when steady sun has since ended a time without it, too long by what the copy held of that time. That is under two hours, as a copy that holds more is written over when the sun ends the time (unless that write fails: the next one is then the next that is due, up to 6 hours later). A client that restarts more often than every 6 hours keeps only what the day's end and the morning's sun copied: its days come out too short for the server to judge, and its alarm comes days late. It does not write more often, to spare the flash chip: on the Opta's file system every write erases the two flash blocks that hold the directory, whatever the file's size. When solar monitoring is switched off, the day under way ends with the next daily report and is not sent, so that its figures are not those of the first report after monitoring is on again. A charger that is switched on and whose RS-485 library did not start is not polled either, and the same goes for it, except that its reports still have their solar block: the day under way is sent with the first of them, when polls covered any of it. A daily report that is made while the flash copy is still to be read (it could not be read at the start, see the alarm below) has no figures of the panel. The day that the copy holds ends with that report all the same: it is not sent, and is dropped when the copy reads, so that it does not go out as part of a later day. The time without steady sun and the alarm that the copy holds are kept. (Only the run that made the report knows of it: after a restart that comes before that run has written over the copy, which it does at once when the copy reads, with a day in it, or is given up, the copy's day is the day under way again, as after any restart.) A daily report that is not sent for lack of memory (see Daily Reports) leaves the panel's day as it is: the day runs on into the report that goes out, which is the next day's when the tries all fail, and then carries the two days as one. A report that goes out late after such tries makes the panel's day that much longer and the next one that much shorter. The server takes both per 24 hours that polls covered. The tries take a little over two hours as a rule: the sun of the late hours counts to the longer day, which shows about a thirteenth less sun than it had when those hours were dark, and the shorter one still has close to 22 hours (21 to 22 with polls set to an hour, as a day lacks the time from its last poll to the report that ends it), enough for the server to judge it. A report can be later than that (no try is made in the client's lowest power state, and in solar-only mode the tries do not end): the day after a report that was more than four hours late, when the next one comes at its hour, has under 20 hours of polls (with polls set to an hour, so can the day after one that was more than three hours late), and the server does not judge it. When a report goes out and only the panel's figures did not fit into it (its profile goes with them), the panel's day is held over: it does not end with that report, nothing is written to flash for its end, and the next report that has the memory carries the days as one, with the profile of its own last 24 hours. The server takes them as one day, with its sun per 24 hours that polls covered, so a day with too little sun can go unseen beside a good one. After a day that was held over or given up the server hears of the panel's day only with the next report, 48 hours after the last. Until that report arrives (minutes as a rule; longer when it needs tries of its own), the site page can show the panel's badge as old, a daily email that the server makes in that time has no line for the panel unless the client's alarm is on and the client said so in the last two days, and where the server has more clients than its table of panels holds (see below), one of those can take the panel's place with a report that arrives first.
- **No steady sun for 26 hours** of polls sends a solar alarm, `panel_dark`, again every 24 hours while it lasts, and `panel_ok` once polls have shown sun for 10 minutes in a row. The 10 minutes count from the first of those polls, so one reading with sun, after the link was down or between polls that come far apart, is not steady sun. They also have to lie within one day: a run of sun starts over at the daily report. Only time that polls covered counts: hours in which the client was off, its RS-485 link was down or its charger was not polled (solar monitoring switched off, or the RS-485 library not started) neither raise the alarm nor end it. (So when all of a day's light falls into such hours, the nights before and after it add up: the alarm can then come at the end of the second night for a panel that is well, and `panel_ok` follows in the morning.) An alarm that is on when the polls stop stays on until polls show steady sun again. The first poll after the polls stopped or started over covers no time and starts the 10 minutes over, however soon it comes: after solar monitoring was switched off and on again, after the solar reader was started again for new line settings (slave id, baud rate or timeout), after a firmware update that failed (the reader is stopped while the update is staged), and after the poll interval was changed. So sun at the poll before such a stop and at the poll after it is not steady sun, and the time between the two is not counted as time without it. The reading that the solar reader takes of the charger as it starts counts as a poll: at the client's start, when solar monitoring is switched on, when the reader is started again for new line settings and after a firmware update that failed. It is the first after the start or the stop, so it covers no time, and the first poll that is due after it covers the time since. (Polls set to an hour would otherwise leave the first hour after every start uncounted.) In all else it is a poll like the others: an alarm can be told at it, as at any poll without sun, and the flash copy's 6-hourly write can fall on it. It is left out when the poll interval is changed before it is counted (it was taken before that stop), when the charger is no longer polled by then (solar monitoring switched off, or the RS-485 library not started again), and while the client's flash copy of the day cannot be read yet, as the polls of that time are (see below). A start of the solar reader before it is counted takes a reading in its place. One that a firmware update that failed took in the pass of a daily report is counted as the report ends the day, in that day (so it is in no report), and the next day's first poll covers the time since it; where the report leaves the day as it is or holds it over (above), the day runs on, and the reading is counted in it at the next pass. A poll covers the time since the poll before it, up to 15 minutes, or up to three and a half times the time from one poll to the next where that is longer: polls set far apart, a client that sleeps between the passes of its loop, or one whose passes take long because its tank sensors warm up for minutes. For that time the client goes by its settings, and by how far apart its last three tries at a poll really came where that is more (their average, an hour at the most). So the time of two polls that fail between two that succeed is covered however the polls come, up to three and a half hours, which is the most that a poll ever covers. A poll that comes later than that covers no time, and starts the 10 minutes over. So does the first poll that succeeds after the polls failed for more than 24.8 days: the client's clock starts over every 49.7 days and could make that poll look minutes after the last one, so the client lets the last poll go first (in its lowest power state, which sends no daily report, the run of sun before the polls failed would otherwise go on, and one poll with sun after them would be steady sun). So a link that keeps dropping out for longer than that, and never stays up for 10 minutes, cannot show steady sun: the minutes it does cover count as time without it, and after 26 hours of them the alarm comes, with the minutes of sun it saw in bursts in its text. Sun at a poll that covers no time counts as a second of sun, and any sun is told as a minute at the least. The alarm's text is about the time from two hours into the time without steady sun on (the sun of the first two hours is taken for the day's last light), or since the alarm before it was told: it says "no sun" only when no poll of that time showed any. The client keeps an alarm in its flash until the alarm's note is made, so a restart does not lose it, and a restart at just that moment sends it a second time (so does a later one, when the write that follows the note failed, until the copy is written again). An alarm whose note cannot be made (the client lacks the memory at that moment) is tried again at the polls that follow. The note that goes out then tells of all the time until its telling: it has the hours that the time without steady sun has reached by then, so that it never gives fewer hours than a daily report sent in between, with the highest voltage and the sun in bursts of all those hours, and the alarm after it tells of the time since. A note that is made late in this way, or after a restart, is not made at a poll that shows sun: the sun may be coming back, and then `panel_ok` is the note that goes out, once the sun has lasted its 10 minutes, in the alarm's place. When the sun does not last, the next poll without it tells the alarm, with those minutes as sun in bursts. Nor is it made at a poll that read neither the panel's voltage nor the charge current, which the watch passes over: nothing is known of the panel then (after a restart, nothing yet), and the next poll that reads either makes it, unless that one shows sun. Until then the alarm waits: it goes out at the next poll that succeeds, reads the panel and shows no sun, however long that takes where the polls stop or fail meanwhile. (The sun's return that is told late is told as it was: with its hours, and with the battery's and the panel's voltage and the charge current that the poll which brought the sun back read, which the flash copy keeps with it, so that a note made later, at a poll without sun, does not give the voltage of a dark panel. A return that the flash copy of an older version owed, which kept none of these, gives the battery's voltage of the poll at which its note is made and neither of the other two. And a client that restarts after a late telling, before its flash copy is written again or after that write failed, tells the alarm a second time, from what its flash copy has and what the polls since the restart show until it is told. The copy is the one made when the alarm fell due, or a later one: while an alarm is owed the client still writes its copy every 6 hours and when a daily report ends the panel's day, and it writes nothing for a try at the note. So the second telling can give fewer hours than the first did: after any restart the time without steady sun is what the last copy had. It can also give more than the copy has: a higher panel voltage, when a poll since the restart read one, the first poll too, and more hours and sun when the alarm waits, for a poll without sun as said above or for memory.) When the next alarm falls due, 24 hours after the first, while the first is still to tell, the two are told as one. It is still the alarm it was: a first alarm goes out as the first, also in the client's lowest power state (the battery nearly flat), in which the client leaves the 24-hourly repeats out. Its text then has the sun and the highest voltage of all the time since the last alarm that was told. When that flash copy is there and cannot be read at a start (a read error, a look at the flash folder that fails, or no memory at that moment), the client writes nothing over it and tries again at each of the next solar polls, or at each daily report while the charger is not polled, five tries in all; the polls of that time are not counted. After the fifth it gives the copy up, starts from nothing and writes that over the copy at once: left on the flash, the copy could read at a later start and bring back a night that the sun has since ended. The alarm notes carry the client's time, which runs on from its last sync with the Notecard. In its lowest power state the client does not sync, and that time counts on across the 49.7-day wrap of its clock, so a `panel_ok` that ends a long time without sun is still dated after its `panel_dark`. The server sends the alarm as a text message and an email when `alertOnLow` is on, and shows it on the site page either way. Of two alarms that arrive together, as the notes of a client that was out of reach can, it sends both when they differ (`panel_dark`, then `panel_ok`), also when they carry the same time, and only the first when both say the same within five minutes. The same note again, or one that comes after a newer one (also one made while `alertOnLow` was off), it does not send. It keeps what it needs for that in memory only: after the server restarts, or where it has more than 20 clients and had to drop this one's record, such a note can be sent again, while the site page still shows the newer one. Nor does it send a late alarm that a later word of the client says otherwise of: a daily report (or another alarm) made after it and handled before it, that has the alarm off where the late note says on, or the other way round, such as a `panel_ok` that arrives after a daily report that says there is still no steady sun. The site page shows the later word then, and the text would say the opposite. That rule goes by the panel's days, which the server keeps in its flash, so it holds after a restart too. A late alarm that the later word agrees with is sent.
- **On the server**, the site page shows a panel badge for each client (press it for its details), and the daily email lists the panels that need a look. The badge tells of the client's alarm, a day with little sun, a panel that drops out, one that looks weak, too small for its site or shaded for part of the day (what the server reads from the days' profiles), a battery that looks too big for the panel, a panel that barely keeps up with the site's use, a battery of few days of backup (what the battery's settings say with the days), or an OK panel. Its details give what the profiles and the battery's settings say in the server's words and, where the panel's label is entered with the client's settings, the best half hour's power against the panels' rated power (the rated power of one panel times the number of panels), also for an OK panel, where a day on which the battery took all the panel gave through the middle of the day gave it: on other days a full battery may have set it. Beside the alarm and a day with little sun they give neither: the daily email's line leaves the profiles and the battery out there too. The server keeps each client's last 14 days, and sends an email alert when a panel drops out: on 2 of the last 3 days that it can judge (days of which polls covered 20 hours or more), of those that ended in the 60 hours up to the newest, it showed sun for less than 60% of what is usual for it. A day in those 60 hours that it cannot judge does not let an older day in: both of the others must then be short, so the alert can come a day later, and a panel whose days can be judged only every third day or less often gets none. A day whose report comes late is looked at when it comes, as one in its time is: with it, the last 3 days can begin (or end) the dropping out. What is usual is the median of its days of the last two weeks. There is a usual figure only once five of those days had half an hour of sun or more, and nothing is compared until then. So this tells of a change, not of a panel that was never better: one that drops out from the first days the server hears of it (or from the first days after its client was away for more than two weeks) has its short days become the usual ones, and no alert comes. Three good days before the short ones are enough when the short days still have half an hour of sun. Days with less do not count toward the five: after fewer than five good days no alert about a dropping out comes for such a panel either. With under 10 minutes of sun a day the alarm above comes; with 10 to 29 steady minutes only the panel's line in the daily email and its badge tell of it. The minutes of sun that the badge and the daily email give are per 24 hours that polls covered, so that a day with a gap compares with the others. A day with under 10 minutes of sun does not count toward the 2: none of its sun was steady, and such days are for the alarm above, which comes once they add up to 26 hours without steady sun. A single one between two days with sun can stay under that (with the report made near noon): its line in the daily email and the badge on the site page then tell of it, and no alert does. The server also sends an email alert of its own as each of these begins to be said: that the panel looks weak, too small for its site or shaded for part of the day, that the battery looks too big for the panel, that the panel barely keeps up with the site's use, and that the battery holds few days of backup. No second email comes while it stays said, and none comes once it has ended before its email could go out. The emails about the battery's size and its backup have the subject "TankAlarm Battery", and the others, as the one about a panel that drops out, "TankAlarm Solar Panel". The server reads the days held that carry a profile and ended in the two weeks up to the newest (after a client was away for longer, days from before would hide a panel that failed meanwhile, so the days since judge it alone, as a new client's first days do: three dim days back can say weak of a healthy panel), but of two that ended less than 20 hours apart only the newer one: a profile is of the 24 hours before its report, so a report sent sooner after the one before (its hour moved earlier, say) carries some of that one's sun again. Weak: the best half hour of those days is under half of the panels' rated power, and on 3 days near that best the battery took all the panel gave through the middle of the day (days held when a first or a higher rated power is entered, as for a panel added, do not count). It stays said while the best is under 55% of the rated power (half, on a day that lowers it), and through days with nothing to read (no profile, or snow on the panel), however many come; once none of the days held is read, a day of the two weeks whose best poll gave half the rated power ends it, as does a lower rated power entered then. Too small: weak is not said, the best is not under half, and on 5 of the last 7 days the battery took all the panel gave from morning to evening, so that it never filled. It stays said until no more than 2 of the last 7 days show that and more than 2 show the battery filling, or the days read are all under half the rated power at their best (an overcast first day back after the client was away for longer is all the days read then): days that show nothing of the battery (no report, overcast, fog until the afternoon, snow on the panel) do not end it, however many come. A day on which the power held flat after its best while the sun went down counts for neither weak nor too small: the battery was full, and its charger, not the panel, set the power. Shaded: at the same half hour, on 4 of the days read, the panel gave half or less of what it gave before and after. It stays said while 2 of the days read still show it, and then, kept by the server over a restart, through days that cannot show it (no report, overcast, snow on the panel, a day on which the battery filled), until a day on which the battery took all the panel gave through the middle of the day gives that time three quarters of what the days gave before and after it (see What the panel's days say in the server's README), and the words give the hours on the clock of the daily email's schedule (its **Time Zone** and daylight saving, marked "UTC" while that is UTC and "server time" otherwise). The first two need the panel's label (see The panel's label, below); shade does not. Too big: at a clear noon the panels' rated power (77% of it, at 14.5 V for each 12 V of battery) charges a lead-acid battery at C/21 or slower, under the C/20 that it needs to fill. That goes by the settings alone; from C/13 to C/20 (C/11 to C/20 for a flooded battery) the site page and the config page give a quiet note instead, and no email or line in the daily email does. Barely keeps up: on its best sunny day of the last two weeks on which the battery took all it gave from morning to evening, the panel put back under 2.5 days of the site's use (2.1 for lithium). Where too small or weak is said, that is said instead. Few days of backup: the battery's usable charge (half its capacity, 80% for lithium) lasts under 3 days of the site's use. Too big needs the panel's label and a lead-acid battery's capacity, at 12 or 24 V. The last two need a lead-acid, LiFePO4 or Li-ion battery, or one of custom thresholds, of 12 or 24 V (the backup its capacity as well) and the site's use, measured on the charger's LOAD output (see The site's use, below): where that is not measured they are not said, and the site page says so where a capacity is entered. These emails, as the one about a panel that drops out, go out from the server's main loop once it has handled the daily report, never while it handles it: the day and the emails it owes are in the server's file of panel days first, so a restart on the way (the watchdog's, when the Notecard does not answer) sends each once. When the Notecard does not take one of these emails, when the contacts file cannot be read (it does not open or read, whether it is there cannot be told, or it is larger than the 32 KB the server reads) or does not parse (until the contacts are saved again, which starts a new file), or when the server lacks the memory to make the email or the list of its recipients at that moment, the server tries it again until it is sent: right after each daily report of its client whose panel day the server takes in as it arrives (the report makes the client's emails due at once), and in between 5 minutes after the last try of its client's emails, or later while retries of other emails fail or while the server is paused for maintenance or its Notecard does not answer (after a restart, 5 minutes after the start at the soonest, unless a daily report of its client comes first). Tries of other clients' emails do not move that time. An email that goes out days after the panel began to drop out says that 2 of the last 3 days were short only while they still are, and else tells of the earlier days that began it. An email whose verdict reads a figure of the client's settings that a person has changed since its last daily report (the rated power, or the battery's capacity, type or voltage) is not tried in between: the next report judges the days with the new figures, and it goes out with them right after, or not at all where they no longer bear it out. The retries take the emails that are due in turn and stop at the first that cannot be sent, as the others would most often fare no better then: no retry follows for 5 minutes, also for an email that falls due in that time, one that a daily report makes due too, and the next ones begin with the email after that one (its client's next, or the next client's first) and go round, so that an email that cannot be sent while the others can (a longer one that needs more memory than there is, say) does not keep them from going out. An email that does not fit the server's buffer for email alerts (2,304 bytes with the recipients' addresses, whose length nothing limits) even without its message id is dropped, which the serial monitor and the Transmission Log ("Alert payload too large") show, and counts as sent: it is not tried again, while the badge and the daily email still say what it would have told. The days are in a file of their own on the server. When that file cannot be read whole at a start, the server leaves it as it is and tries again every 5 minutes (six tries in all). The days and alarm notes that arrive meanwhile wait in memory, up to 40 of them, and are taken once the file is read, in the order they arrived, so that the server ends with the same days as if it had read the file first. With more than 40 the oldest give way, and their days are missing as those of reports lost on the way are. A client that is removed in that time waits its turn in the same way. A restart before the file is read loses what waits, and has the panel of a client removed in that time back; no email about a panel or its battery is sent until the file is read or given up. A file that is given up is not written over: the first write after that moves it aside, to `panel_days.ndjson.unread` (an older one there is replaced), and starts a new file. A file none of whose lines is a client's panel is not tried again: the first write moves it aside to `panel_days.ndjson.bad` in the same way. When such a move fails, nothing is written to the file until the server restarts. The server keeps the panels of 20 clients. A client beyond those gets a place only with a daily report that carries its panel's day, and only when the server had not heard of one of the 20 panels for more than two days before the end of that day: until then nothing of its panel is kept (no badge, no line in the daily email, no alert email), the 20 keep their days, and its alarm's text message and email still go out. An alarm note alone never takes a place. Nor does a day that waited for the file, or that arrives in the two days after, once any of what waited gave way (more than 40 waited): the server's table then lacks reports of its own panels, and would take one that still reports for quiet. After those two days the table still lacks the reports that gave way, until their clients report again: of two panels that are quiet then, one whose client was only away for a day or two can give way where one that is gone for good would have. Reports that a restart lost while they waited for the file are not known to be missing at all: a panel whose report was among them can lose its place to a newcomer before its next report arrives, though it still reports. After more than two days in which the server heard of none of its panels (a route that failed, a carrier that was down for every site), all 20 count as quiet: the first report of a client beyond them then takes a place, and the panel that gave way can take the next one's with its own report. A client with a solar charger and no monitors at all is on the site page only while the server holds its configuration, which is also where its line in the daily email has the site's name from. The server's check for clients gone quiet goes by the monitors' records and does not see such a client: after two days without a report its badge shows as old, and the daily email leaves it out. What the badge and the daily email's line say of the panel's newest day (a day with little sun, a dropping out, what the profiles and the battery's settings say, OK), and that day's figures, are given as the panel's state only until two days after that day ended, however recent the client's last alarm note is: a client whose daily reports bring no day of the panel (they are off, or carry no solar block) while its alarm notes still come has its badge show "Panel: no recent day" and no line in the daily email once its alarm is off, and while its alarm is on, the badge tells of the alarm without that day's figures.

The alarm's text says what the panel's input read and where to look. It names no cause that nobody has checked (a failed panel, or snow on it): a dead panel, an open circuit and a panel under snow cannot be told apart from the readings. Whether snow was forecast for the site is what the server adds to it (see "The weather in a solar panel alarm" in the server's README). What the input read narrows the cause down. Close to 0 V is an open fuse, breaker or cable, or a covered panel. Some volts below the battery suggest a panel that has lost part of its cells. Sun in short bursts suggests a loose connection. A note goes without the panel's voltage (`av`) when the poll whose readings it gives did not read it: for `panel_dark` the poll at which the note is made, and for `panel_ok` the poll that brought the sun back (a `panel_ok` that the flash copy of an older version owed always goes without it). The text that says the sun is back then goes without it too. An alarm of a time in which no poll read the panel's voltage, only the charge current, has no highest voltage in its note (`avMax`), and its text says that only the charge current was read, with no voltage and no cause. A day in which no poll read it still shows 0 V as the day's highest (`solar.panel.vMax`), which the daily email's line for a day without sun and the site page's badge give.

**Not detected:** a panel that has lost part of its power but still fills the battery by mid-morning. A full battery, not the panel, then sets the charge current.

The code is in [TankAlarm-112025-Common/src/TankAlarm_PanelDay.h](../TankAlarm-112025-Common/src/TankAlarm_PanelDay.h), and `tests/host/panel_day` runs it on a PC.

**The panel's label.** On the server's Client Configuration page, a client with the Voltage Monitor set to *RS485 (SunSaver Modbus)* has a **Solar Panel** block for the figures on the panel's label sticker: the model, the rated power of one panel (Pmax), Vmp, Imp, Voc, Isc and the number of panels. They go into the client's settings as `solarPanel`, for example `{"model":"Kyocera KC70","watts":70,"vmp":16.9,"imp":4.14,"voc":21.5,"isc":4.35,"count":1}`, and only when the rated power is entered. The server judges the panel's days against the rated power times the number of panels (the panels' rated power), from the client's next daily report on, to say when the panel looks weak or too small for its site (on its badge, in the daily email and in an email alert as each begins), and a lead-acid battery's size against it; without a label it judges none of these. The other figures are for the person who reads them. The client takes no notice of the block: it comes with the rest of the settings, and the client's own copy of its settings on flash leaves it out.

The battery's capacity and model, which the same page keeps beside the battery's type and voltage in `batteryConfig` (`capacityAh`, `model`), are the server's in the same way: the client reads only `enabled`, `batteryType` and `nominalVoltage` of that block, and its copy on flash keeps only those three.

**The site's use.** With each poll of the SunSaver MPPT the client also reads the current of the charger's LOAD output, and adds up what that output gave over the panel's day: the battery's voltage times the LOAD current, for the time that the poll covers. A day of which every poll read it carries the total in its daily report (`solar.panel.use`, Wh to the tenth); a day with any time without a reading, such as the day under way when the client is updated from a version that did not read it, carries none. The server takes a typical day of the last week from it (the median of the days measured, with 3 of them to begin), adds the SunSaver's own draw of 35 mA, which neither of its current readings sees (its datasheet's figure: about 10 Wh a day at 12 V, 20 Wh at 24 V), and judges whether the panel keeps up with the site and how many days the battery lasts (see Battery capacity and model in the server's README). A typical day of the LOAD output under 40 mA, reckoned at the pack's nominal 12 or 24 V (0.48 W, about 11.5 Wh a day, at 12 V, and 0.96 W, about 23 Wh, at 24 V), counts as no use measured, and then neither is judged. At 24 V the TankAlarm's own draw, estimated at about 1.2 W and not yet checked on a bench, is only a quarter above that floor: one that draws less there may read as no use measured. **Wiring:** the use is measured only when the TankAlarm takes its power from the SunSaver's LOAD terminals. Wired to the battery's posts, as the solar wiring diagram in the tutorials draws it, its draw does not pass the LOAD output, the use reads as nothing, and the server judges neither. On the LOAD terminals the TankAlarm is behind the SunSaver's low-voltage disconnect, which switches it off with the rest of LOAD when the battery runs low: set the disconnect and the client's critical battery voltage together, so that the critical alarm goes out before the TankAlarm loses its power. With the SunSaver as the battery's source that alarm is the charger's, below `solarCharger.batteryCriticalV` (11.5 V by default, in the Configuration Fields above); the Battery Type Defaults below give the alarm only when the Vin divider is the source. Once the server says that the panel barely keeps up, or that the battery holds few days of backup, days that the disconnect cuts short begin neither: those that polls still covered for 6 hours or more hold it with any use over the 40 mA floor that they give, and end it where they give none, and a week in which polls covered no day for 6 hours shows nothing of the use, and holds it without one (see Battery capacity and model in the server's README, which says what else ends it). **Before the use is trusted**, check two things on the bench with the site's charger: that LOAD reads close to 0 A with nothing on it, by day and by night, and that the TankAlarm alone on LOAD reads within 10% of a meter in series with it, on a 24 V pack as well, where its draw is close to the floor. The server's 40 mA is reckoned at the nominal voltage, so from a battery at 13.7 V about 35 mA already comes to as much: a charger whose LOAD reads that or more with nothing on it would make a site wired to the battery's posts look measured, and the panel's keeping up and the days of backup would be judged from that reading. A note on PR 335, which programs the charger and is not part of this code: as that pull request stands, it refuses to begin while more than 0.05 A flows from the LOAD terminals, unless the request is marked as for an Opta that is not powered from them, and its guide asks for an Opta on the LOAD terminals to be moved to the battery before its charger is programmed. So a TankAlarm on LOAD, which the site's use needs, and that programming do not go together yet.

#### Known gaps in fault detection

The SunSaver MPPT status / fault / alarm registers at `0x002B`, `0x002C`, `0x002E` were not
reliably decodable on the bench-tested firmware revision (returned `faults=0x4235` on a
physically healthy unit, 2026-04-22). They are intentionally bypassed in production builds
until the addresses can be re-verified — see the bench-verification TODO in
[TankAlarm-112025-Common/src/TankAlarm_Solar.cpp](../TankAlarm-112025-Common/src/TankAlarm_Solar.cpp).

The alerts that **ARE** still produced from verified electrical readings:

| Alert | Trigger | Source |
|---|---|---|
| `SOLAR_ALERT_BATTERY_CRITICAL` | `batteryVoltage < criticalVoltage` | live ADC block |
| `SOLAR_ALERT_BATTERY_LOW` | `batteryVoltage < lowVoltage` | live ADC block |
| `SOLAR_ALERT_BATTERY_HIGH` | `batteryVoltage > highVoltage` | live ADC block |
| `SOLAR_ALERT_NO_CHARGE` | daylight detected + zero charge current for 3 consecutive polls | live ADC block |
| `SOLAR_ALERT_COMM_FAILURE` | Modbus link dead | transport |
| `panel_dark`, `panel_ok` (solar panel watch) | no steady sun on the panel for 26 hours of polls, and its end | live ADC block |

Failure modes that are **NOT** currently surfaced (would require status / fault / alarm
register verification first):

- DIP-switch tampering (`SS_FAULT_DIP_SW_FAULT`)
- EEPROM corruption (`SS_FAULT_RESET_FAULT`, `SS_ALARM_EEPROM`)
- Battery temperature sensor (RTS) wiring faults (`SS_FAULT_RTS_DISCONN/SHORT`,
  `SS_ALARM_RTS_*`, `SS_ALARM_RTS_MISWIRE`)
- Battery sense lead wiring (`SS_ALARM_BATT_SENSE`, `SS_ALARM_BATT_SENSE_DISC`)
- Controller uncalibrated (`SS_ALARM_UNCALIBRATED`)
- Internal heatsink overtemp limit (`SS_FAULT_HEATSINK_LIMIT`,
  `SS_ALARM_HEATSINK_LIMIT`) — the heatsink temperature register is also among the
  unverified set.

For most field deployments the electrical-derived alerts cover the conditions that matter
operationally; the unverified registers add wiring/hardware-integrity diagnostics that are
rare in the field. See review document
[CODE REVIEW/CODE_REVIEW_06252026_RS485_SUNSAVER_COMMUNICATION.md](../CODE%20REVIEW/CODE_REVIEW_06252026_RS485_SUNSAVER_COMMUNICATION.md)
§2 Inconsistency E for full rationale.

### Battery Voltage Monitoring

The system tracks battery voltage from one of two physical sources, auto-selected by the firmware with strict priority MPPT > Vin divider (Fix 9):

1. **SunSaver MPPT via Modbus RS-485** (preferred) — the most accurate reading, comes from the charge controller's own measurement of the battery terminal.
2. **Analog Vin voltage divider** (fallback) — a pair of external resistors on an Opta analog input.

The Notecard's `card.voltage` API is **not** used as a battery source on the Blues "Wireless for Opta" carrier (the Notecard V+ is the carrier's regulated ~5V DC-DC rail and physically cannot represent the 12V battery; see Fix 9/11). With neither source enabled the battery monitor is silent — `pollBatteryVoltage()` returns `false` and the battery alert path / daily-report battery section are skipped.

The server's Client Configuration page exposes a single **Voltage Monitor** dropdown with three options — *None*, *Voltage Divider*, *RS485 (SunSaver Modbus)* — that drives `solarCharger.enabled` and `vinMonitor.enabled` in the emitted config.

**What `batteryMonitor` provides:**

- Real-time voltage tracking from the active source
- Low / critical / high / recovery alerts (suppressed when the active source is MPPT, so the alert path does not duplicate `solarCharger.alertOnLowBattery`)
- The lowest and highest voltage sampled (every few minutes, and at the report) from readings made since the last daily report, in the daily report (until the first of them, the last reading before it stands in)
- Source identifier (`mppt` / `vin-divider`) emitted on telemetry (`vs`) and the daily-report `battery.src`

**What `batteryMonitor` no longer provides** (was previously sourced from the Notecard's trend window; removed with Fix 11):

- Daily / weekly / monthly voltage trend statistics
- State-of-charge estimation from voltage curves
- USB power fallback detection

**Configuration Parameters:**

```json
{
  "batteryConfig": {
    "enabled": true,
    "batteryType": 1,
    "batteryTypeName": "agm",
    "nominalVoltage": 12,
    "capacityAh": 75,
    "model": "Optima YELLOWTOP D31T"
  },
  "batteryMonitor": {
    "enabled": true,
    "pollIntervalSec": 300,
    "alertOnLow": true,
    "alertOnCritical": true,
    "includeInDailyReport": true
  }
}
```

Threshold voltages (`lowVoltage` / `criticalVoltage` / `highVoltage`) are derived automatically from `batteryConfig.batteryType` + `nominalVoltage` via `initBatteryConfig()`; the 12V baseline scales 2x for 24V packs.

`capacityAh` (whole amp hours of the whole bank, from 1 to 5000) and `model` are for the server, which judges the battery's size and its days of backup with the capacity (see Battery capacity and model in the server's README). The client takes no notice of either, and leaves both out of its copy of the settings on flash.

**Battery Type Defaults (12V baseline; scaled 2x for 24V):**

| Battery Type | Low V | Critical V | High V | Notes |
|--------------|-------|------------|--------|-------|
| AGM / SLA / Gel | 12.0 | 11.8 | 14.4 | Sealed lead-acid family |
| Flooded | 12.0 | 11.8 | 15.0 | Higher equalization ceiling |
| LiFePO4 12V | 12.8 | 12.0 | 14.6 | 4S LiFePO4 pack |
| Li-ion (NMC) | 11.4 | 10.5 | 12.6 | 3S NMC pack |
| LiPo (single cell) | 3.5 | 3.2 | 4.2 | Pack voltage scaling not applied |
| Custom | User | User | User | Set all thresholds manually |

**Data Included in Daily Report (`battery` sub-object):**

When `includeInDailyReport` is enabled and a valid voltage was sampled:

- `v` — current battery voltage
- `src` — active source identifier (`"mppt"` | `"vin-divider"`)
- `vMin`, `vMax` — the lowest and highest voltage sampled (every few minutes, and at the report itself) from readings made since the last daily report (until the first of them, the last reading before it stands in)

**Example Alert Message:**

```
Battery: low (11.95V)
Site: North Tank Farm
```

## Operation

### Normal Operation
1. Client wakes up at scheduled interval
2. Reads all configured tank sensors
3. Checks for alarm conditions (high/low thresholds)
4. Sends telemetry to server via Blues Notehub if:
   - Alarm condition detected, OR
   - Level changed by more than threshold, OR
   - Daily report time reached
5. Sleeps until next sample interval

### Alarm Handling
- High alarm: Tank level exceeds high threshold
- Low alarm: Tank level below low threshold
- Alarms sent immediately via Blues Notehub to server
- Server forwards alarms via SMS and/or email

### Daily Reports
- Sent once per day regardless of level changes
- Default time: 7:00 AM (configurable on server)
- Includes all tank levels and status
- When the client lacks the memory to make the report's first part, it sends nothing of that report. That part holds the list of the tank alarms that are on, and the server clears every tank alarm of the client that the list does not name, so a part that came out short could clear an alarm that is on. The report stays due and is tried again every 15 minutes, also when a config update has scheduled the next report meanwhile, nine tries in all, the last one a little over two hours after the first (each comes 15 minutes after the one before was made). After that the day's report is given up (the serial log says so), and the next one comes at its own time. No try is made in the client's lowest power state (the battery nearly flat), in which it sends no daily report at all: the tries go on when that state ends, so the last one can then come much later than that. In solar-only mode a try waits, as any report does there, for that mode's conditions, and the tries do not end while the mode lasts; when it ends, a report that has had nine tries or more is given up at its next try that fails. Nothing is written to flash for a try, and the day's counts are not started over: they go with the report that goes out, which is the next day's after a day that was given up (the I2C error alarm, which goes by the day's count, can then come for the errors of two days). Nothing of the tries is kept over a restart: a client that restarts between two tries sends its next report when one is next due (by the schedule, or in solar-only mode by that mode's rules), and the counts of the day so far are lost, as at any restart
- A monitor's entry that the client lacks the memory for is never sent cut short, as the server would read a cut entry as an empty tank. When it finds no memory in a part that already holds something, that part goes out without it, and the entry is tried once more as the first of a new part. An entry that finds no memory as the first of its part is left out of that day's report, so one block of memory that is not to be had at that moment can cost the report one monitor: the serial port says so for each one, and the serial log has one line with their count. The part before it said that more would follow. So when the monitors that are left out are the report's last, no part of it is marked as the last: the server's log calls that report incomplete when the next one arrives (where the part before had the memory to say that more would follow), and the client asks the Notecard itself for the sync that the last part would have asked for, so that the report does not wait for the Notecard's next sync of its own, which is up to 6 hours away on a solar client. (Parts that the Notecard did not take are in the client's note buffer and go out later, without that sync.)

## Communication

### Data Sent to Server
The client sends three types of notes via Blues Notehub:

1. **Telemetry** (`telemetry.qo`, delivered as `telemetry.qi` on server via ClientToServerRelay route)
   - Sent on level change or alarm
   - Contains all tank levels and status
   
2. **Alarms** (`alarm.qo`, delivered as `alarm.qi` on server via ClientToServerRelay route)
   - Immediate notification of threshold breach
   - Includes tank ID, name, level, and threshold
   
3. **Daily Reports** (`daily.qo`, delivered as `daily.qi` on server via ClientToServerRelay route)
   - Once per day summary
   - All tanks included

### Configuration Received from Server
The client listens for configuration updates (`config.qi`):
- Pushed from server web interface
- Applied immediately on receipt
- Saved to LittleFS for persistence

## Troubleshooting

### No Serial Output
- Verify baud rate is 115200
- Press reset button on Opta
- Check USB cable and connection

### Notecard Not Connecting
- Verify Notecard is activated with Blues Wireless
- Check PRODUCT_UID matches Blues Notehub project
- Verify SIM card is installed and activated
- Check cellular coverage in deployment location

### Configuration Not Loading
- Default config is created automatically on first boot
- Check serial console for config messages
- Use server web interface to push new config
- Verify server fleet name matches

### Sensor Readings Incorrect
- Check analog input connections
- Verify sensor type (voltage vs current)
- Confirm min/max calibration values
- Check sensor power supply

### Cannot Update from Server
- Verify client UID is correct in server interface
- Check that client and server are in correct fleets
- Confirm Blues Notehub shows note traffic
- Verify client is online and syncing

## Development

### Serial Console Commands
Monitor at 115200 baud for diagnostic output:
- Startup sequence and hardware detection
- Configuration loading
- Sensor readings
- Notecard communication
- Alarm conditions

### Memory Usage
- Flash: ~60-80% (varies with configuration)
- RAM: ~40-60% during operation
- LittleFS: <1KB for configuration file

## Documentation

- **[INSTALLATION.md](INSTALLATION.md)** - Complete setup guide with Arduino IDE and library installation
- **[FLEET_IMPLEMENTATION_SUMMARY.md](FLEET_IMPLEMENTATION_SUMMARY.md)** - Architecture and design details
- **[MIGRATION_GUIDE.md](MIGRATION_GUIDE.md)** - Upgrading from route-based to fleet-based setup
- **[DEVICE_TO_DEVICE_API.md](DEVICE_TO_DEVICE_API.md)** - Technical details on Blues Notecard communication

## Additional Resources

- [Arduino Opta Documentation](https://docs.arduino.cc/hardware/opta)
- [Blues Wireless Developer Portal](https://dev.blues.io)
- [ArduinoJson Documentation](https://arduinojson.org/)
- [TankAlarm 112025 Server](../TankAlarm-112025-Server-BluesOpta/)

## Support

For issues or questions:
1. Check [INSTALLATION.md](INSTALLATION.md) troubleshooting section
2. Review serial console output at 115200 baud
3. Verify Blues Notehub note traffic
4. Check GitHub issues in this repository
5. Consult Blues Wireless documentation

## License

See [LICENSE](../LICENSE) file in repository root.
