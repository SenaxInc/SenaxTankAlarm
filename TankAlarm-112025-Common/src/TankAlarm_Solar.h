/**
 * TankAlarm_Solar.h
 * 
 * SunSaver MPPT Solar Charger Monitoring via RS485 Modbus RTU
 * 
 * Hardware Requirements:
 * - Arduino Opta with built-in RS485:
 *   - Opta WiFi (AFX00002), or
 *   - Opta RS485 (AFX00001)
 *   - Opta Lite (AFX00003) requires an external RS485 transceiver
 * - Morningstar MRC-1 (MeterBus to EIA-485 Adapter) - Recommended
 *   - Powered by SunSaver via RJ-11 cable (no external power required)
 *   - Provides isolated RS-485 connection to Opta
 *   - Wiring: Opta A(-) to MRC-1 B(-), Opta B(+) to MRC-1 A(+), GND to G
 * 
 * Alternative (DIY, not recommended):
 * - Generic TTL to RS-485 module with auto-flow control (e.g., XY-017)
 *   - Warning: Requires voltage step-down from SunSaver 12V to 5V
 *   - Not isolated - risk of ground loops
 * 
 * Modbus Protocol:
 * - Protocol: Modbus RTU over RS-485
 * - Default Slave ID: 1
 * - Baud Rate: 9600 (typical)
 * - Data Format: 8N1 or 8N2
 * 
 * Copyright (c) 2025-2026 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_SOLAR_H
#define TANKALARM_SOLAR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// ============================================================================
// SunSaver MPPT registers in RAM (function code 3; the addresses as they go out on the wire)
//
// The addresses, bits and states are those of Morningstar's "SunSaver MPPT MODBUS Specification"
// v11 (3 April 2017), as in OptaView's profile of the controller, which
// tests/host/charger_watch holds them against. The five live values at 0x0008..0x000C were read
// on the bench on 2026-04-22. The first list of the others here had been guessed, and was wrong:
// what it read as the faults, 0x002C, is the day's highest battery voltage. A poll reads four of
// the live values (SolarManager::readRegisters()); the others are read by TankAlarm_ChargerWatch.h.
// ============================================================================

// Live values, filtered
#define SS_REG_BATTERY_VOLTAGE      0x0008  // adc_vb_f: filtered battery voltage
#define SS_REG_ARRAY_VOLTAGE        0x0009  // adc_va_f: filtered array (panel) voltage
#define SS_REG_LOAD_VOLTAGE         0x000A  // adc_vl_f: filtered load voltage
#define SS_REG_CHARGE_CURRENT       0x000B  // adc_ic_f: filtered charge current
#define SS_REG_LOAD_CURRENT         0x000C  // adc_il_f: filtered load current

// Temperatures: °C, signed, in the word's low byte
#define SS_REG_HEATSINK_TEMP        0x000D  // T_hs
#define SS_REG_BATTERY_TEMP         0x000E  // T_batt: the remote sensor's, else the ambient one's
#define SS_REG_AMBIENT_TEMP         0x000F  // T_amb: the sensor inside the controller
#define SS_REG_REMOTE_TEMP          0x0010  // T_rts: the remote sensor (RTS)
#define SS_REMOTE_TEMP_NONE         0x80    // ... its low byte when none is connected

// State
#define SS_REG_CHARGE_STATE         0x0011  // charge_state (SolarChargeState)
#define SS_REG_ARRAY_FAULT          0x0012  // array_fault (SS_ARRAY_FAULT_...)
#define SS_REG_LOAD_STATE           0x001A  // load_state (SolarLoadState)
#define SS_REG_LOAD_FAULT           0x001B  // load_fault (SS_LOAD_FAULT_...)
#define SS_REG_LOAD_CUTOFF          0x001C  // V_lvd: the battery voltage at which LOAD is switched off
#define SS_REG_ALARM_HI             0x0023  // alarm (SS_ALARM_...), bits 16 and up
#define SS_REG_ALARM_LO             0x0024  // ... and bits 0 to 15

// Totals, 0.1 Ah in 32 bits. They run on through a restart of the client.
#define SS_REG_CHARGE_AH_HI         0x0017  // Ahc_t: into the battery
#define SS_REG_CHARGE_AH_LO         0x0018
#define SS_REG_LOAD_AH_HI           0x001F  // Ahl_t: out of LOAD
#define SS_REG_LOAD_AH_LO           0x0020
#define SS_REG_HOURMETER_HI         0x0021  // hourmeter: the hours that the controller has run. (The
#define SS_REG_HOURMETER_LO         0x0022  // specification's worked example has the low word first)

// The panel at the controller's last sweep of it
#define SS_REG_SWEEP_VMP            0x0028  // Sweep_Vmp: the voltage of its best power
#define SS_REG_SWEEP_PMAX           0x0029  // Sweep_Pmax: that power
#define SS_REG_SWEEP_VOC            0x002A  // Sweep_Voc: the voltage without load

// The controller's day, which starts over after dark
#define SS_REG_BATTERY_V_MIN_DAILY  0x002B  // Vb_min_daily
#define SS_REG_BATTERY_V_MAX_DAILY  0x002C  // Vb_max_daily
#define SS_REG_AHC_DAILY            0x002D  // Ahc_daily: 0.1 Ah into the battery
#define SS_REG_AHL_DAILY            0x002E  // Ahl_daily: 0.1 Ah out of LOAD
#define SS_REG_ARRAY_FAULT_DAILY    0x002F  // array_fault_daily: every fault of the day
#define SS_REG_LOAD_FAULT_DAILY     0x0030  // load_fault_daily
#define SS_REG_ALARM_DAILY_HI       0x0031  // alarm_daily
#define SS_REG_ALARM_DAILY_LO       0x0032

// The controller's log of its days, 0x8000 to 0x81FF: SS_LOG_RECORDS records of SS_LOG_RECORD_WORDS
// registers each, one after the other (TankAlarm_ChargerLog.h has what is in them). It is the one part
// here that OptaView's profile does not have.
#define SS_LOG_FIRST_REGISTER       0x8000
#define SS_LOG_RECORDS              32
#define SS_LOG_RECORD_WORDS         16

// ============================================================================
// Scaling Factors for 12V System
// Formula: Actual = (Raw * Scale) / 32768
// ============================================================================
// The specification (see above) has every voltage that is read here as n * 100 * 2^-15, the
// currents as n * 79.16 * 2^-15 and the power as n * 989.5 * 2^-16, which is 100 V * 79.16 A / 8.
// Its 96.667 is the scale of one register alone, Vb_ref at 0x0014, which nothing here reads. Up
// to v2.7.1 every voltage was scaled by that figure, and so was shown 3.3 % too low. The
// controller at the Silas site settled it in December 2026. Its cut-off in effect
// (SS_REG_LOAD_CUTOFF), 11.12 V by the old figure, is 11.50 V by the specification's: the
// factory's setting. The lowest voltage in its log of the days on which it switched LOAD off is
// raw 3767, one count under the 3768 that is 11.50 V. And the first reading after it switched
// LOAD on again is 12.58 V, where the factory's setting is 12.60 V. tests/host/charger_watch
// holds the scale against the specification's own example and these figures.
#define SS_SCALE_VOLTAGE_12V        100.0f    // Voltage scaling: Raw * 100    / 32768
#define SS_SCALE_CURRENT_12V        79.16f    // Current scaling: Raw * 79.16  / 32768
#define SS_SCALE_POWER_12V          494.75f   // Power scaling:   Raw * 494.75 / 32768 (989.5 / 65536)
#define SS_SCALE_DIVISOR            32768.0f  // Common divisor

// ============================================================================
// Charge State Values
// ============================================================================
enum SolarChargeState : uint8_t {
  CHARGE_STATE_START      = 0,  // Controller starting up
  CHARGE_STATE_NIGHT_CHECK= 1,  // Checking for night
  CHARGE_STATE_DISCONNECT = 2,  // Disconnected
  CHARGE_STATE_NIGHT      = 3,  // Night mode (solar offline)
  CHARGE_STATE_FAULT      = 4,  // Fault condition
  CHARGE_STATE_BULK       = 5,  // Bulk charging (battery below 80%)
  CHARGE_STATE_ABSORPTION = 6,  // Absorption charging (battery 80-100%)
  CHARGE_STATE_FLOAT      = 7,  // Float charging (battery fully charged)
  CHARGE_STATE_EQUALIZE   = 8   // Equalization charging (if configured)
};

// ============================================================================
// States of the LOAD output (load_state)
// ============================================================================
enum SolarLoadState : uint8_t {
  LOAD_STATE_START       = 0,  // Controller starting up
  LOAD_STATE_ON          = 1,  // LOAD is on
  LOAD_STATE_LVD_WARNING = 2,  // The battery is down to the cut-off: LOAD goes off soon
  LOAD_STATE_LVD         = 3,  // LOAD is off: the battery fell to the cut-off
  LOAD_STATE_FAULT       = 4,  // LOAD is off: a fault (load_fault)
  LOAD_STATE_DISCONNECT  = 5   // LOAD is off: switched off by a command
};

// ============================================================================
// Faults of the charging side (array_fault, array_fault_daily)
// ============================================================================
#define SS_ARRAY_FAULT_OVERCURRENT      (1u << 0)
#define SS_ARRAY_FAULT_FETS_SHORTED     (1u << 1)
#define SS_ARRAY_FAULT_SOFTWARE         (1u << 2)
#define SS_ARRAY_FAULT_BATTERY_HVD      (1u << 3)  // Battery voltage too high: charging is off
#define SS_ARRAY_FAULT_ARRAY_HVD        (1u << 4)  // Array voltage too high: charging is off
#define SS_ARRAY_FAULT_EEPROM_EDIT      (1u << 5)  // A stored setting was written: a reset is due
#define SS_ARRAY_FAULT_RTS_SHORTED      (1u << 6)
#define SS_ARRAY_FAULT_RTS_DISCONNECTED (1u << 7)  // The remote sensor was there, and is not now
#define SS_ARRAY_FAULT_LOCAL_TEMP       (1u << 8)  // The controller's own sensor failed
#define SS_ARRAY_FAULT_KNOWN            0x01FFu    // every bit that has a meaning

// ============================================================================
// Faults of the LOAD output (load_fault, load_fault_daily)
// ============================================================================
#define SS_LOAD_FAULT_SHORT_CIRCUIT     (1u << 0)
#define SS_LOAD_FAULT_OVERCURRENT       (1u << 1)
#define SS_LOAD_FAULT_FETS_SHORTED      (1u << 2)
#define SS_LOAD_FAULT_SOFTWARE          (1u << 3)
#define SS_LOAD_FAULT_HVD               (1u << 4)  // Battery voltage too high: LOAD is off
#define SS_LOAD_FAULT_HEATSINK_HOT      (1u << 5)  // Heatsink too hot: LOAD is off
#define SS_LOAD_FAULT_EEPROM_EDIT       (1u << 6)  // A stored setting was written: a reset is due
#define SS_LOAD_FAULT_KNOWN             0x007Fu    // every bit that has a meaning

// ============================================================================
// Alarms (alarm, alarm_daily)
//
// The specification numbers the bits over both words and does not say how they are split. Here
// the HI word holds bits 16 and up, as in its other 32-bit values; a bench look is still owed.
// ============================================================================
#define SS_ALARM_RTS_OPEN               (1ul << 0)   // No remote sensor (none is needed)
#define SS_ALARM_RTS_SHORTED            (1ul << 1)
#define SS_ALARM_RTS_DISCONNECTED       (1ul << 2)
#define SS_ALARM_THS_OPEN               (1ul << 3)   // Heatsink sensor
#define SS_ALARM_THS_SHORTED            (1ul << 4)
#define SS_ALARM_HOT                    (1ul << 5)   // The controller is hot
#define SS_ALARM_CURRENT_LIMIT          (1ul << 6)
#define SS_ALARM_CURRENT_OFFSET         (1ul << 7)
#define SS_ALARM_UNCALIBRATED           (1ul << 10)
#define SS_ALARM_RTS_MISWIRE            (1ul << 11)
#define SS_ALARM_MISWIRE                (1ul << 14)
#define SS_ALARM_FET_OPEN               (1ul << 15)
#define SS_ALARM_P12                    (1ul << 16)
#define SS_ALARM_HIGH_VA_CURRENT_LIMIT  (1ul << 17)
#define SS_ALARM_KNOWN                  0x0003CCFFul // every bit that has a meaning

// ============================================================================
// Battery Health Thresholds (12V AGM System)
//
// The defaults of SolarConfig's three limits, and the float voltage: volts as the controller
// measures them (SS_SCALE_VOLTAGE_12V). They are set against what the controller itself does, by
// its manual, at 12 V and as it leaves the factory: it switches LOAD off at 11.5 V and on again
// at 12.6 V, warns of that from 11.7 V, holds 13.7 V in float, charges to 15.0 V at the most (its
// absorption voltage, 14.0 to 14.4 V at 25 C by the battery's type, rises by 0.03 V for every
// degree that the battery is colder), and switches LOAD off above 15.3 V.
//   - LOW and CRITICAL are what a lead-acid battery has where the client measures it by itself
//     (TankAlarm_Battery.h): about a quarter of its charge left, and a tenth.
//   - CRITICAL is the only one that asks for a text. A client that runs from LOAD has to get it
//     out before the controller switches it off, so it is 0.3 V above that cut-off, which was
//     more than a day at the Silas site (35 Ah, about 3 Ah a day). At the cut-off, where it was
//     up to v2.7.1 by its number, such a client could never tell of it.
//   - HIGH is above every voltage that the controller charges to, however cold it is, and under
//     the one at which it switches LOAD off, of which a client that runs from LOAD could not
//     tell. (The 14.8 V of before stood for 15.3 V, as the voltages were read too low. As the
//     battery's own volts it would be passed whenever a battery fills in the cold: a sealed one
//     under 2 C, an AGM one under 8 C.)
//   - FLOAT is under the controller's float voltage. A battery that is kept there counts as full
//     (SolarManager::updateHealthStatus()); one that is 0.2 V under FLOAT and gets nothing from
//     a panel in the sun raises the no-charge alarm (SolarManager::readRegisters()).
// For a 24 V bank the three limits are set by hand (they are not doubled).
// ============================================================================
#define BATTERY_VOLTAGE_CRITICAL    11.8f   // Critical low voltage (the alarm that asks for a text)
#define BATTERY_VOLTAGE_LOW         12.0f   // Low voltage warning
#define BATTERY_VOLTAGE_FLOAT       13.4f   // Float charge voltage (fully charged)
#define BATTERY_VOLTAGE_HIGH        15.2f   // High voltage warning (overcharge)

// ============================================================================
// Solar Data Structure
// ============================================================================
struct SolarData {
  // Real-time measurements
  float batteryVoltage;       // Battery voltage (V)
  float arrayVoltage;         // Solar panel voltage (V)
  float chargeCurrent;        // Charging current (A)
  float loadCurrent;          // Load current (A)
  
  // Status
  SolarChargeState chargeState; // Charge state, derived from the readings (updateHealthStatus())
  
  // Daily statistics
  float batteryVoltageMinDaily; // Minimum battery voltage today
  float batteryVoltageMaxDaily; // Maximum battery voltage today
  
  // Derived health indicators
  bool batteryHealthy;        // Overall battery health status
  bool solarHealthy;          // Overall solar system health status
  bool isCharging;            // Currently charging (bulk, absorption, or equalize)
  bool isFullyCharged;        // Battery fully charged (float mode)
  bool noChargeAlertActive;   // Solar panel daylight but zero charge alert active
  bool dailyStatsSeeded;      // True when software daily tracking has been seeded
  
  // Communication status
  bool communicationOk;       // Last Modbus read successful (5-poll smoothed via SOLAR_COMM_FAILURE_THRESHOLD)
  uint32_t lastReadMillis;    // Timestamp of last successful read (millis() since boot; 0 = never)
  uint8_t consecutiveErrors;  // Count of consecutive read errors
  // Whether arrayVoltage, chargeCurrent and loadCurrent are the last successful poll's own
  // readings. A value out of range (above 80 V, above 100 A) is not taken: the one of an earlier
  // poll stays, 0 when there was none, and the poll still counts as successful. Whoever follows
  // the panel from poll to poll (the watch of TankAlarm_PanelDay.h, which also sums the site's
  // use from the LOAD current) must not take that for a reading. (As the reader reads them now,
  // the two currents are always the poll's own: they are signed, and scale to under 79.16 A.
  // Code that uses them goes by the flags all the same, should that change.)
  bool arrayVoltageRead;
  bool chargeCurrentRead;
  bool loadCurrentRead;

  // R2 / R6 (v2.0.53): per-poll observability for ambiguous-failure disambiguation.
  bool lastPollOk;            // R6: most recent poll succeeded (NO smoothing); for realtime indicator
  uint32_t firstReadMillis;   // R2: millis() of the FIRST successful read since boot (0 = never)

  // v2.1.3: 12V vs 24V bank classification (LOCAL-ONLY — not transmitted; see header note
  // above the OPTA_SUPPLY_* constants). 0 = unknown (no successful poll yet), else 12 or 24.
  uint8_t systemNominalV;
};

// ============================================================================
// Solar Alert Types
// ============================================================================
enum SolarAlertType : uint8_t {
  SOLAR_ALERT_NONE              = 0,
  SOLAR_ALERT_BATTERY_LOW       = 1,  // Battery below low threshold
  SOLAR_ALERT_BATTERY_CRITICAL  = 2,  // Battery below critical threshold
  SOLAR_ALERT_BATTERY_HIGH      = 3,  // Battery overvoltage
  SOLAR_ALERT_COMM_FAILURE      = 6,  // Modbus communication failure
  SOLAR_ALERT_NO_CHARGE         = 8   // No charging during daylight (potential panel issue)
  // The controller's own faults and alarms are told by TankAlarm_ChargerWatch.h.
};

// ============================================================================
// 12V vs 24V system classification (v2.1.3)
// ============================================================================
// The Opta / A0602 supply spec is 12-24 VDC +/-20% => 28.8V absolute maximum.
// A "24V" lead-acid bank exceeds that while charging (absorption 28.2-28.8V,
// equalization 29.2-30.6V, plus RTS cold-weather temperature compensation), so
// 24V installations MUST power the Opta through a DC-DC buck converter (see
// Bill of Materials). Firmware classifies the bank from the live battery
// voltage on every successful poll (SolarData.systemNominalV = 12 or 24) and
// keeps it LOCAL-ONLY for future protective logic — it is deliberately NOT
// transmitted (bandwidth): the server can derive the class from the actual
// voltage readings already attached to telemetry (`v`) and the daily report
// (`v`/`vs`, plus the solar block's `bv`), all emitted only when a voltage
// source has data. No alert/SMS fires on this today (user decision
// 2026-07-02), and firmware does not write charger setpoints over Modbus
// (the EEPROM custom block is unverified, wears, needs a controller reset,
// and temp compensation would defeat a cap anyway). The constants below are
// retained for future logic.
#ifndef OPTA_SUPPLY_ABS_MAX_V
#define OPTA_SUPPLY_ABS_MAX_V  28.8f  // Opta datasheet: 12-24 VDC +/-20%
#endif
#ifndef OPTA_SUPPLY_WARN_V
#define OPTA_SUPPLY_WARN_V     28.0f  // margin below the absolute ceiling (future use)
#endif
#ifndef SOLAR_24V_SYSTEM_MIN_V
#define SOLAR_24V_SYSTEM_MIN_V 17.0f  // live battery V above this => 24V bank
#endif

// ============================================================================
// Solar Configuration
// ============================================================================
struct SolarConfig {
  bool enabled;               // true = solar monitoring enabled
  uint8_t modbusSlaveId;      // Modbus slave ID (default: 1)
  uint16_t modbusBaudRate;    // Baud rate (default: 9600)
  uint16_t modbusTimeoutMs;   // Modbus read timeout (default: 1000ms)
  uint16_t pollIntervalSec;   // Polling interval (default: 60 seconds)
  
  // Battery thresholds (customizable for different battery types)
  float batteryLowVoltage;    // Low voltage warning threshold (default: 12.0V, BATTERY_VOLTAGE_LOW)
  float batteryCriticalVoltage; // Critical voltage alarm threshold (default: 11.8V)
  float batteryHighVoltage;   // High voltage warning threshold (default: 15.2V)
  
  // Alert configuration
  bool alertOnLowBattery;     // Send alert on low battery (default: true)
  bool alertOnFault;          // Text and email for the controller's faults and alarms (default: true)
  bool alertOnCommFailure;    // Send alert on communication failure (default: false)
  bool includeInDailyReport;  // Include solar data in daily report (default: true)
};

// ============================================================================
// Default Configuration Values
// ============================================================================
#define SOLAR_DEFAULT_SLAVE_ID          1
#define SOLAR_DEFAULT_BAUD_RATE         9600
#define SOLAR_DEFAULT_TIMEOUT_MS        1000
#define SOLAR_DEFAULT_POLL_INTERVAL_SEC 60
#define SOLAR_COMM_FAILURE_THRESHOLD    5

// Bounded retry for the VERIFIED realtime register block (0x0008..0x000C) only, for RS-485
// noise immunity: a poll is tried up to SOLAR_REALTIME_MAX_ATTEMPTS times in all. After a poll that
// failed it is tried once, until one succeeds (twice while it is not known which function code the
// charger answers). A try ends at its first request without an answer, and the next one waits
// SOLAR_LATE_REPLY_MS, so on a dead bus a poll holds the loop for one time-out at a time
// (SolarManager::poll()).
#ifndef SOLAR_REALTIME_MAX_ATTEMPTS
#define SOLAR_REALTIME_MAX_ATTEMPTS     3
#endif

// How long the charger is left alone after a request that got no answer: the reply may still come,
// and would answer the next request (SolarManager::lastPollClean()). How late one can be is in no
// specification; this is the shortest poll interval, and above the longest time-out that the
// settings allow.
#ifndef SOLAR_LATE_REPLY_MS
#define SOLAR_LATE_REPLY_MS             5000UL
#endif

// How long the line rests before each request to the charger, since the request before it ended.
// Modbus RTU asks for a silence of 3.5 characters between two frames (4 ms at 9600 baud), and the
// SunSaver at the Silas site, behind its MRC-1 adapter, did not hear a request that followed its
// own reply at once (TankAlarm_Solar.cpp, solarRequestBegins()). How long a charger needs is in no
// specification and was not measured. All that read one on real hardware left most of a second:
// the bench sketch of April 2026 sent its requests 950 ms apart (firmware/sunsaver-rs485-raw), and
// the firmware up to v2.4.0 asked again a second after a request that went unheard. So the rest
// starts at a dozen of those silences and is multiplied by SOLAR_REQUEST_GAP_GROWTH when requests
// that followed an answer go unheard, up to SOLAR_REQUEST_GAP_MAX_MS, that second:
//  - until a poll has read the charger since the client started, at each such request. A start has
//    three tries, which so go out at 50, 200 and 800 ms, and the first poll after it at a second;
//  - from then on, each time SOLAR_REQUEST_GAP_MISSES of them came in a row: one reply that is lost
//    on a line that works is no reason for it, and a rest that has grown stays.
// At the Silas site the charger was read at the first try of v2.7.1's start with this rest
// (2026-12-28), and all that is read beside the polls came through the first night. No other
// SunSaver has been tried.
// It is the loop's time, like the wait for an answer: a poll's four requests have three rests
// between them, 0.15 s as the reader is built and 3 s at the most. The reads beside a poll have a
// limit of their own for theirs (SOLAR_EXTRA_REST_BUDGET_MS).
#ifndef SOLAR_REQUEST_GAP_MS
#define SOLAR_REQUEST_GAP_MS            50UL
#endif
#ifndef SOLAR_REQUEST_GAP_GROWTH
#define SOLAR_REQUEST_GAP_GROWTH        4UL
#endif
#ifndef SOLAR_REQUEST_GAP_MAX_MS
#define SOLAR_REQUEST_GAP_MAX_MS        1000UL
#endif
#ifndef SOLAR_REQUEST_GAP_MISSES
#define SOLAR_REQUEST_GAP_MISSES        3
#endif

// How long the reads beside a poll may take between two polls, all of them together
// (SolarManager::readExtra()). The loop waits for each answer in place. A SunSaver gives one within
// some tens of milliseconds: the eight that follow every poll at the most take under half a second,
// and the sixteen of the controller's log after them (TankAlarm_ChargerLog.h: for about 37 polls after a
// start, and a few every three hours) under one more. A charger or a line that takes seconds for each
// answer would hold the loop for all of them: once they have taken this long, no more is asked for
// until the next poll. A request that is under way is not cut short, so they hold the loop for this
// long and one request more at the most, besides the line's rests before them
// (SOLAR_EXTRA_REST_BUDGET_MS).
#ifndef SOLAR_EXTRA_BUDGET_MS
#define SOLAR_EXTRA_BUDGET_MS           2000UL
#endif

// How long the line may rest for those reads between two polls, all of them together
// (SOLAR_REQUEST_GAP_MS before each): no more is asked for once the rests have come to this, so
// they hold the loop for this long and one rest more at the most. As the reader is built, the
// twenty-four at the most rest for 1.2 seconds. Where the line has come to need longer rests,
// fewer are asked for after each poll, LOAD's two first as ever. Thirteen at 200 ms: all that
// follow a poll, and five to eight of the log, which takes more polls then. Four at 800 ms and
// three at a second: LOAD's two and one or two of the group whose turn it is, so that what counts
// only together (a sweep's values, a total's halves) is not taken there, and the log not read.
// The telemetry's scGap tells of a rest that has grown. The poll itself is not held to this.
#ifndef SOLAR_EXTRA_REST_BUDGET_MS
#define SOLAR_EXTRA_REST_BUDGET_MS      2500UL
#endif

// ============================================================================
// SolarManager Class Interface
// ============================================================================
#ifdef __cplusplus

class SolarManager {
public:
  SolarManager();
  
  // Initialization
  bool begin(const SolarConfig& config);
  void end();
  
  // Configuration
  void setConfig(const SolarConfig& config);
  const SolarConfig& getConfig() const { return _config; }
  
  // Polling (call periodically from main loop)
  // Returns true when a poll is over, whether it succeeded or failed. One whose try got no answer
  // goes on in a later call: every try waits until SOLAR_LATE_REPLY_MS have passed since the last
  // request without an answer. Until the poll is over, the data stay those of the one before.
  bool poll(unsigned long nowMillis);
  // Whether one goes on: its next try is made by the first call after that time. (The client's
  // loop() sleeps no longer than that then.)
  bool pollUnderWay() const { return isEnabled() && _pollTries > 0; }
  
  // Data access
  const SolarData& getData() const { return _data; }
  
  // Health assessment
  SolarAlertType checkAlerts() const;
  const char* getAlertDescription(SolarAlertType alert) const;
  const char* getChargeStateDescription() const;
  
  // Status helpers
  bool isEnabled() const { return _config.enabled && _initialized; }
  bool isCommunicationOk() const { return _data.communicationOk; }
  bool isBatteryHealthy() const { return _data.batteryHealthy; }
  bool isSolarHealthy() const { return _data.solarHealthy; }

  // R3 (v2.0.53): expose the Modbus library init state separately from the OR'd
  // isEnabled(). Lets the client emit "configured but library failed to init" in
  // telemetry instead of going silent (which looks identical to "user disabled solar").
  bool isInitialized() const { return _initialized; }

  // Modbus diagnostics for field troubleshooting of scOk:0. These let the operator
  // distinguish a transport failure (timeout/CRC/illegal address -> getLastModbusError())
  // from a CRC-valid read rejected by the plausibility clamp (wasLastReadImplausible()).
  uint32_t getModbusErrorCount() const;
  const char* getLastModbusError() const;
  uint16_t getLastModbusFailAddress() const;
  uint16_t getLastModbusResponseMs() const;
  bool wasLastReadImplausible() const;
  void resetModbusErrorStats();

  // How long the line rests before each request to the charger now: SOLAR_REQUEST_GAP_MS, or
  // longer once requests that followed an answer went unheard. 0 where there is no reader.
  uint32_t getRequestGapMs() const;

  // Whether the last poll succeeded, and no reply can still be under way. A Modbus reply does not
  // say which register it is of: one that comes after its request was given up answers the next
  // request of its kind, and every read after it is off by one. So nothing more is asked after a
  // request without an answer until SOLAR_LATE_REPLY_MS have passed: neither by the poll, which
  // goes on then, nor beside it (readExtra()), which is for after such a poll alone. Once they have,
  // this says yes again. A poll that succeeds leaves nothing under way, so that what matters most can
  // be read right after it. While a poll is under way (pollUnderWay()) this says no: a try of it
  // failed, and the data are still those of the poll before it, which may have been a good one.
  bool lastPollClean() const;

  // Reads one register beside the poll's own, by the function code that the polls found. It
  // leaves the poll's figures alone: the error counts, the last error and the response time.
  // It asks for nothing after a poll that failed (one whose battery voltage cannot be one failed
  // too, though all of it was answered), nor while a poll is under way: it sees to that itself, also
  // for a caller that did not ask lastPollClean().
  // After a request without an answer it asks for nothing until the next poll, or until
  // lastPollClean() has said yes again. Nor once its requests since the last poll have taken
  // SOLAR_EXTRA_BUDGET_MS together, or the line's rests before them SOLAR_EXTRA_REST_BUDGET_MS,
  // until the next poll.
  // Where it asks for nothing it says so, apart from a request that got no answer: the one says
  // nothing of the register, and the other counts against it (charger::Rounds).
  enum ExtraRead : uint8_t {
    EXTRA_READ_MISSED    = 0,  // No answer to the request, or none that could be read
    EXTRA_READ_REFUSED   = 1,  // The controller answered that it does not give this register
    EXTRA_READ_OK        = 2,
    EXTRA_READ_NOT_ASKED = 3   // No request was made, for one of the reasons above
  };
  // `otherFunction`: by the other of the two read function codes. The specification has one list of
  // registers for both and does not say which of them gives the log, so the reader of the log asks by
  // the one that the polls found and, where the controller refuses that, by the other.
  ExtraRead readExtra(uint16_t address, uint16_t *word, bool otherFunction = false);

  // R1 / R5 (v2.0.53): per-error-type classification. getLastModbusErrorTag() returns one
  // of "to" (Timeout), "crc" (CRC error), "ida" (Illegal data address), "ifu" (Illegal
  // function), "?" (other). Per-bucket lifetime counts mirror sSolarModbusErrorCount; the
  // sum of the five buckets equals getModbusErrorCount() in steady state.
  const char* getLastModbusErrorTag() const;
  uint32_t getModbusErrTimeout()      const;
  uint32_t getModbusErrCrc()          const;
  uint32_t getModbusErrIllegalAddr()  const;
  uint32_t getModbusErrIllegalFunc()  const;
  uint32_t getModbusErrOther()        const;

  // Reset daily statistics (call at midnight or report time)
  void resetDailyStats();

  // Force a poll execution on the next opportunity
  void forcePollSoon() { _lastPollMillis = 0; }

private:
  SolarConfig _config;
  SolarData _data;
  bool _initialized;
  unsigned long _lastPollMillis;
  uint8_t _noChargeConsecutivePolls;
  uint8_t _cachedHoldingFC; // Caches whether FC03 (holding) or FC04 (inputs) works: 3 = holding, 4 = inputs, 0 = unknown
  uint8_t _pollTries;       // tries that the poll under way has had; 0: none is under way
  
  // Modbus communication
  bool readRegisters();     // one try at a poll; true when the poll is over with it
  float scaleVoltage(uint16_t raw) const;
  float scaleCurrent(uint16_t raw) const;
  
  // Health assessment
  void updateHealthStatus();
};

#endif // __cplusplus

#endif // TANKALARM_SOLAR_H
