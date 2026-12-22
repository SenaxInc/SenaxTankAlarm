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

// ============================================================================
// Charge Setpoint Registers (used for chemistry verification vs. UI selection)
// ============================================================================
// SunSaver MPPT chemistry is selected via a 4-position DIP switch on the unit
// (Sealed/Gel/Flooded/L16) and CANNOT be set over Modbus. However the active
// setpoints derived from that DIP selection are exposed in RAM and reflect
// whatever chemistry the controller booted with. We read them back to verify
// the installer flipped the right switches against what was selected in the
// web UI. Addresses per SunSaver MPPT MODBUS Specification:
//   V_reg   = absorption / regulation voltage
//   V_float = float voltage
//   V_eq    = equalization voltage (zero for chemistries that don't equalize)
#define SS_REG_V_REG                0x0033  // Regulation (absorption) setpoint
#define SS_REG_V_FLOAT              0x0035  // Float setpoint
#define SS_REG_V_EQ                 0x0036  // Equalization setpoint (0 = disabled)

// ============================================================================
// Scaling Factors for 12V System
// Formula: Actual = (Raw * Scale) / 32768
// ============================================================================
// Per Morningstar SunSaver MPPT PDU: V_PU (12V controller) = 96.667 V, I_PU = 79.16 A.
#define SS_SCALE_VOLTAGE_12V        96.667f   // Voltage scaling: Raw * 96.667 / 32768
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
// ============================================================================
#define BATTERY_VOLTAGE_CRITICAL    11.5f   // Critical low voltage (immediate alarm)
#define BATTERY_VOLTAGE_LOW         11.8f   // Low voltage warning
#define BATTERY_VOLTAGE_NORMAL      12.0f   // Normal minimum voltage
#define BATTERY_VOLTAGE_FLOAT       13.4f   // Float charge voltage (fully charged)
#define BATTERY_VOLTAGE_HIGH        14.8f   // High voltage warning (overcharge)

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

  // Charge setpoints read from controller (reflects DIP-switch chemistry).
  // setpointsValid is false until we successfully read them at least once.
  bool setpointsValid;
  float vRegSetpoint;         // Absorption / regulation voltage (V)
  float vFloatSetpoint;       // Float voltage (V)
  float vEqSetpoint;          // Equalization voltage (V); 0 = disabled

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
// (RAM setpoint regs are read-only copies; the EEPROM custom block is
// unverified, wears, needs a controller reset, and temp compensation would
// defeat a cap anyway). The constants below are retained for future logic.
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
  float batteryLowVoltage;    // Low voltage warning threshold (default: 11.8V)
  float batteryCriticalVoltage; // Critical voltage alarm threshold (default: 11.5V)
  float batteryHighVoltage;   // High voltage warning threshold (default: 14.8V)
  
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
// charger answers). The setpoint block is intentionally NOT retried. A try ends at its first request
// without an answer, and the next one waits SOLAR_LATE_REPLY_MS, so on a dead bus a poll holds the
// loop for one time-out at a time (SolarManager::poll()).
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

  // Whether the last poll succeeded, and no reply can still be under way. A Modbus reply does not
  // say which register it is of: one that comes after its request was given up answers the next
  // request of its kind, and every read after it is off by one. So nothing more is asked after a
  // request without an answer until SOLAR_LATE_REPLY_MS have passed: neither by the poll, which
  // goes on then, nor beside it (readExtra() and probeSetpoints()), which is for after such a poll
  // alone. Once they have, this says yes again. A poll that succeeds leaves nothing under way, so
  // that what matters most can be read right after it.
  bool lastPollClean() const;

  // Reads one register beside the poll's own, by the function code that the polls found. It
  // leaves the poll's figures alone: the error counts, the last error and the response time.
  // After a request without an answer it asks for nothing until the next poll, or until
  // lastPollClean() has said yes again.
  enum ExtraRead : uint8_t {
    EXTRA_READ_MISSED  = 0,  // No answer, or none that could be read, or nothing was asked
    EXTRA_READ_REFUSED = 1,  // The controller answered that it does not give this register
    EXTRA_READ_OK      = 2
  };
  ExtraRead readExtra(uint16_t address, uint16_t *word);

  // Reads the three charge setpoints (SolarData::setpointsValid), once, for verifyChemistry() and for
  // the voltage that the no-charge alert goes by. For the client to call after each poll, when it has
  // read what matters more. It asks only after a poll that succeeded (lastPollClean()), and rests for
  // some calls, or gives up, where the controller does not give them.
  void probeSetpoints();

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

  // Chemistry verification result vs. user-selected battery type.
  enum ChemistryCheck : uint8_t {
    CHEMISTRY_CHECK_OK             = 0,  // Setpoints match expected chemistry
    CHEMISTRY_CHECK_PENDING        = 1,  // Setpoints not yet read
    CHEMISTRY_CHECK_MISMATCH       = 2,  // Setpoints out of range for selected chemistry
    CHEMISTRY_CHECK_VOLTAGE_MISMATCH = 3 // Setpoints suggest a different pack voltage
  };

  /**
   * Compare the controller's read-back setpoints against the chemistry/voltage
   * the user selected in the web UI. Returns CHEMISTRY_CHECK_PENDING until
   * setpointsValid is true. The check is intentionally lenient: it only flags
   * clear mismatches (e.g. AGM selected but V_eq is non-zero, or pack voltage
   * is half of expected).
   *
   * @param expectedType    Chemistry the user picked in the web UI
   * @param nominalVoltage  Pack voltage the user picked (12 or 24)
   * @param outDescription  Optional buffer (>= 96 chars) for human-readable explanation
   * @param descriptionLen  Length of outDescription buffer
   */
  ChemistryCheck verifyChemistry(uint8_t expectedType,
                                 uint8_t nominalVoltage,
                                 char* outDescription = nullptr,
                                 size_t descriptionLen = 0) const;
  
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
