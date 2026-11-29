/*
  Tank Alarm Client 112025 - Arduino Opta + Blues Notecard
  Version: see FIRMWARE_VERSION in TankAlarm_Common.h

  Hardware:
  - Arduino Opta Lite (STM32H747XI dual-core)
  - Arduino Pro Opta Ext A0602 (analog and current-loop expansion)
  - Blues Wireless Notecard for Opta adapter (cellular + GPS)

  Features:
  - Multi-sensor monitoring with per-monitor alarm thresholds
  - Blues Notecard telemetry for server ingestion
  - SMS alarm escalation via server
  - Daily report schedule aligned with server
  - Configuration persisted to internal flash (LittleFS)
  - Remote configuration updates pushed from server via Notecard
  - Compile output includes hardware requirement summary based on configuration

  Created: November 2025
  Using GitHub Copilot for code generation
*/

#define DEVICE_ROLE TANKALARM_ROLE_CLIENT

// Shared library - common constants and utilities
#include <TankAlarm_Common.h>

// C-T01: pure alarm debounce / rate-window helpers (no Arduino deps; host-tested in tests/host)
#include "TankAlarm_AlarmDebounce.h"

#include <Arduino.h>
#include <Wire.h>

// Arduino_Opta_Blueprint: official A0602 expansion driver. Used ONLY at boot to run the
// Blueprint reset/address-assignment handshake so the A0602 ends up at a real assigned
// I2C address (OPTA_CONTROLLER_FIRST_AVAILABLE_ADDRESS = 0x0B+) instead of the legacy
// 0x64/0x0A probe defaults that the field A0602 was never at. Once the address is
// captured, the existing v2.0.46 raw Blueprint-frame read path (configureCurrentAdcChannel
// + getAnalogChannelFunction + readCurrentAdcFramed) talks to that discovered address and
// remains in charge of every per-sample transaction -- OptaController::update() is NOT
// called in the hot loop, so it never races the raw frames on the shared I2C bus.
#include "OptaBlue.h"

#if defined(TANKALARM_DFU_MCUBOOT)
#include <MCUboot.h>
#elif defined(TANKALARM_ALLOW_NON_MCUBOOT_BUILD)
// Opt-out hatch for deliberate non-OTA test builds. Once flashed, the resulting
// binary CANNOT accept any over-the-air firmware update — Notehub will keep
// re-queuing the same image and every attempt will fail with
// "MCUboot DFU not supported in this build" in _health.qo. Recover only by
// USB-flashing a build that has TANKALARM_DFU_MCUBOOT defined.
#warning "TANKALARM_ALLOW_NON_MCUBOOT_BUILD is set — the resulting client binary CANNOT receive OTA updates. Only use for local USB-only testing."
#else
// Hard-fail the build if MCUboot DFU support is missing. Without this guard the
// developer would get a silently-broken binary: USB-flashing it ships a client
// that downloads every Notehub OTA payload but rejects the apply step (see
// _health.qo "MCUboot DFU not supported in this build"), wasting cellular data
// and triggering an "ota-stage-failed" SMS on every retry. The only recovery
// is another USB flash. Recipe: see CODE REVIEW/CODE_REVIEW_06292026_*.
#error "TANKALARM_DFU_MCUBOOT is required for the Client build. Rebuild with: arduino-cli compile --fqbn arduino:mbed_opta:opta --library TankAlarm-112025-Common --build-property \"build.extra_flags=-DTANKALARM_DFU_MCUBOOT\" TankAlarm-112025-Client-BluesOpta. To intentionally produce a non-OTA-capable test binary, also pass -DTANKALARM_ALLOW_NON_MCUBOOT_BUILD."
#endif

#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
#include <ArduinoRS485.h>
#endif

#include <ArduinoJson.h>
// The charger check as JSON (needs ArduinoJson, so TankAlarm_Common.h does not include it)
#include <TankAlarm_SunSaverReport.h>
#include <memory>
#include <math.h>
#include <string.h>

// POSIX-compliant standard library headers
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>

// Forward-declare FluidType so Arduino's auto-generated function prototypes
// (inserted near the top of the .ino) can reference it before its definition below.
enum FluidType : uint8_t;
// The same for the types of this sketch that a function takes by reference: its prototype comes
// before the type is defined (ageChargerProgramResult()).
struct ChargerResultAge;

// POSIX file I/O types (for platforms that support it)
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  #include <fcntl.h>
  #include <sys/stat.h>
#endif

// Filesystem support - Mbed OS filesystem instance
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  #include "rtos/ThisThread.h"
  #include "MBRBlockDevice.h"
  using namespace std::chrono;
  using namespace std::chrono_literals;

  // QSPI is MBR-partitioned by KeyProvisioning (standard Arduino Opta layout):
  //   p1 WiFi (unused) | p2 MCUboot OTA staging | p3 KVStore (unused) | p4 user data.
  // This application's LittleFS config store lives on partition 4. We mount/format
  // ONLY that partition: reformatting the whole device would destroy the MCUboot
  // OTA partition (p2) and break firmware updates.
  #define TANKALARM_APP_DATA_PARTITION 4

  // Mbed OS filesystem instance - mounted at "/cfg" (NOT "/fs": the MCUboot core
  // reserves "/fs" for the OTA secondary slot on partition 2; sharing that mount
  // name shadowed the core's OTA mount and silently broke firmware staging).
  static LittleFileSystem *mbedFS = nullptr;
  static BlockDevice *mbedBD = nullptr;
  static mbed::MBRBlockDevice *mbedAppPart = nullptr;
  static MbedWatchdogHelper mbedWatchdog;
  static bool gStorageAvailable = false;
  // This start found that partition 4 lost its files: it formatted the partition while it held
  // files that could not be mounted, or mounted a file system that holds no file at all (a start
  // that formatted it stopped before it wrote one). See initializeStorage() and
  // keepChargerLookAfterLostFiles().
  static bool gStorageLostFiles = false;
  
  // POSIX-compatible file path prefix for Mbed OS VFS (app config store, partition 4).
  // Must NOT be "/fs" -- that mount name is reserved by the MCUboot core for the OTA
  // secondary slot on partition 2; a shared name shadows the core's OTA mount.
  #define POSIX_FS_PREFIX "/cfg"
  #define FILESYSTEM_AVAILABLE
  #define POSIX_FILE_IO_AVAILABLE
#elif defined(ARDUINO_ARCH_STM32)
  #include <LittleFS.h>
  #include <IWatchdog.h>
  #define FILESYSTEM_AVAILABLE
  static bool gStorageAvailable = false;
#endif

static inline bool isStorageAvailable() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    return gStorageAvailable && (mbedFS != nullptr);
  #else
    return gStorageAvailable;
  #endif
#else
  return false;
#endif
}

// Debug mode - controls Serial output and Notecard debug logging
// For PRODUCTION: Leave commented out (default) to save 5-10% power consumption
// For DEVELOPMENT: Uncomment the line below for troubleshooting and monitoring
//#define DEBUG_MODE

// Solar hardware test serial output (opt-in)
// Enable during RS-485/Modbus bring-up to print one structured line per poll.
// Leave disabled for normal deployments to minimize serial/log overhead.
//#define SOLAR_HW_TEST_SERIAL

// Optional test-only override: force-enable SunSaver polling with known defaults
// even when flash config currently has solarCharger.enabled=false.
// IMPORTANT: leave this commented in production -- it bypasses the server-pushed
// flash config and forces the SunSaver poller on regardless of what the server says.
//#define SOLAR_HW_TEST_FORCE_SOLAR_CONFIG

#ifdef SOLAR_HW_TEST_SERIAL
  #define SOLAR_TEST_PRINT(x) Serial.print(x)
  #define SOLAR_TEST_PRINTLN(x) Serial.println(x)
#else
  #define SOLAR_TEST_PRINT(x)
  #define SOLAR_TEST_PRINTLN(x)
#endif

// Debug output macros - no-op when DEBUG_MODE is disabled
#ifdef DEBUG_MODE
  #define DEBUG_BEGIN(baud) Serial.begin(baud)
  #define DEBUG_PRINT(x) Serial.print(x)
  #define DEBUG_PRINTLN(x) Serial.println(x)
  #define DEBUG_PRINTF(x, y) Serial.print(x, y)
#else
  #define DEBUG_BEGIN(baud)
  #define DEBUG_PRINT(x)
  #define DEBUG_PRINTLN(x)
  #define DEBUG_PRINTF(x, y)
#endif

// Wrapper for shared library roundTo function
static inline float roundTo(float val, int decimals) { return tankalarm_roundTo(val, decimals); }

// Optional: Create a "ClientConfig.h" file in this sketch folder to set
// compile-time defaults (e.g. #define DEFAULT_PRODUCT_UID "com.company.product:project").
// If the file does not exist, the product UID must be set via the Config Generator on the server.
#if __has_include("ClientConfig.h")
  #include "ClientConfig.h"
#endif

#ifndef DEFAULT_PRODUCT_UID
#define DEFAULT_PRODUCT_UID ""  // Set via ClientConfig.h or Config Generator
#endif

// SOLAR_OUTBOUND_INTERVAL_MINUTES and SOLAR_INBOUND_INTERVAL_MINUTES
// are defined in TankAlarm_Config.h (via TankAlarm_Common.h)

#ifndef CLIENT_CONFIG_PATH
#define CLIENT_CONFIG_PATH "/client_config.json"
#endif
// The largest config file a start loads (loadConfigFromFlash()), and so the largest one
// saveConfigToFlash() writes. Each monitor takes about 1 KB of it, with every text at its
// longest about 1.2 KB: MAX_MONITORS of them and the rest take under 11 KB.
#ifndef CLIENT_CONFIG_MAX_BYTES
#define CLIENT_CONFIG_MAX_BYTES 16384
#endif

// Persisted record of the firmware build sequence that last booted on this device.
// Compared on boot to FIRMWARE_BUILD_SEQ to detect a just-installed firmware (OTA or USB)
// and trigger an immediate confirmation telemetry sync. Lives on the app data partition.
#ifndef FIRMWARE_MARKER_FILE
#define FIRMWARE_MARKER_FILE "/cfg/fw_marker.json"
#endif

// The chain this client numbers its charger reports in and the last number it gave,
// {"s": chain, "n": number}, so that its reports go on in order after a restart: see
// numberChargerReport().
#ifndef CHARGER_REPORT_ORDER_FILE
#define CHARGER_REPORT_ORDER_FILE "/cfg/charger_report.json"
#endif

// ============================================================================
// Client Notefile Names — Outbound (.qo) and Inbound (.qi)
// These override the common header where client perspective differs.
// Blues Notecard rule: note.add ONLY accepts .qo/.qos/.db/.dbs/.dbx
//                     note.get reads from .qi/.qis/.db/.dbx
// Cross-device delivery is handled by Notehub Routes (no fleet:/device: prefixes).
// ============================================================================

// Outbound data notefiles (client → Notehub → routed to server)
#define TELEMETRY_FILE TELEMETRY_OUTBOX_FILE   // "telemetry.qo"
#define ALARM_FILE     ALARM_OUTBOX_FILE       // "alarm.qo"
#define DAILY_FILE     DAILY_OUTBOX_FILE       // "daily.qo"
#define UNLOAD_FILE    UNLOAD_OUTBOX_FILE      // "unload.qo"

// Config: client reads config.qi (inbound), sends acks via config_ack.qo (outbound)
// CONFIG_INBOX_FILE, CONFIG_ACK_OUTBOX_FILE are defined in TankAlarm_Common.h

// Relay: client reads relay.qi (inbound commands from server)
// RELAY_CONTROL_FILE is already correct from common header ("relay.qi")

// Serial logs: client sends logs outbound, receives requests inbound
#define SERIAL_LOG_FILE SERIAL_LOG_OUTBOX_FILE  // "serial_log.qo"
// SERIAL_REQUEST_FILE is already correct ("serial_request.qi")

// Location: client receives requests inbound, sends responses outbound
#define LOCATION_RESPONSE_FILE LOCATION_RESPONSE_OUTBOX_FILE  // "location_response.qo"
// LOCATION_REQUEST_FILE is already correct ("location_request.qi")

// Health telemetry: client sends periodic system health status
#define HEALTH_FILE HEALTH_OUTBOX_FILE  // "health.qo"

// Diagnostics: I2C recovery events, future extension for config/DFU events
#define DIAG_FILE DIAG_OUTBOX_FILE  // "diag.qo"

// Health telemetry feature flag (disabled by default for bandwidth conservation)
// Uncomment to enable periodic system health reporting to Notehub.
//#define TANKALARM_HEALTH_TELEMETRY_ENABLED

// Health telemetry interval (default: every 6 hours)
#ifndef HEALTH_TELEMETRY_INTERVAL_MS
#define HEALTH_TELEMETRY_INTERVAL_MS (6UL * 60UL * 60UL * 1000UL)
#endif

// CLIENT_SERIAL_BUFFER_SIZE is defined in TankAlarm_Common.h

#ifndef NOTE_BUFFER_PATH
#define NOTE_BUFFER_PATH "/pending_notes.log"
#endif

#ifndef NOTE_BUFFER_TEMP_PATH
#define NOTE_BUFFER_TEMP_PATH "/pending_notes.tmp"
#endif

#ifndef NOTE_BUFFER_MAX_BYTES
#define NOTE_BUFFER_MAX_BYTES 16384
#endif

#ifndef NOTE_BUFFER_MIN_HEADROOM
#define NOTE_BUFFER_MIN_HEADROOM 2048
#endif

#ifndef MAX_MONITORS
#define MAX_MONITORS 8
#endif

// DEFAULT_SAMPLE_INTERVAL_SEC, DEFAULT_LEVEL_CHANGE_THRESHOLD,
// DEFAULT_REPORT_HOUR, DEFAULT_REPORT_MINUTE are defined in TankAlarm_Config.h
#define DEFAULT_SAMPLE_SECONDS          DEFAULT_SAMPLE_INTERVAL_SEC

#ifndef CURRENT_LOOP_I2C_ADDRESS
#define CURRENT_LOOP_I2C_ADDRESS 0x64
#endif

#ifndef CURRENT_LOOP_I2C_ALT_ADDRESS_1
#define CURRENT_LOOP_I2C_ALT_ADDRESS_1 0x0A
#endif

#ifndef CURRENT_LOOP_I2C_ALT_ADDRESS_2
#define CURRENT_LOOP_I2C_ALT_ADDRESS_2 0x00
#endif

#ifndef ALARM_DEBOUNCE_COUNT
#define ALARM_DEBOUNCE_COUNT 3  // Require 3 consecutive samples to trigger/clear alarm
#endif

// C-T01: latched edge whose alarm.qo note was denied by checkAlarmRateLimit (RAM only).
// Plain defines (not an enum) so the Arduino auto-prototypes never need the type.
#define ALARM_PENDING_NONE          0
#define ALARM_PENDING_HIGH          1
#define ALARM_PENDING_LOW           2
#define ALARM_PENDING_TRIGGERED     3
#define ALARM_PENDING_NOT_TRIGGERED 4

#ifndef SENSOR_STUCK_THRESHOLD
#define SENSOR_STUCK_THRESHOLD 10  // Same reading 10 times = stuck sensor
#endif

#ifndef SENSOR_FAILURE_THRESHOLD
#define SENSOR_FAILURE_THRESHOLD 5  // 5 consecutive read failures = sensor failed
#endif

#ifndef CURRENT_LOOP_FAULT_MA
// Below this current the 4-20mA loop is treated as broken/disconnected (live-zero fault).
// A healthy transmitter never drives below ~3.8mA; 3.6mA leaves margin for sampling noise.
#define CURRENT_LOOP_FAULT_MA 3.6f
#endif

#ifndef CURRENT_LOOP_GATED_SETTLE_MS
// Minimum inter-sample settle (ms) for power-gated 4-20mA reads. The A0602 current-loop ADC
// needs time to deliver a fresh conversion after the channel is selected; the validated
// standalone gating test (P1_Transistor_Gating_Test) sampled at 300ms and read correctly,
// while a too-small configured delay returns stale/constant values that look like a pegged
// reading. When gating is on, the effective settle is floored to this value.
#define CURRENT_LOOP_GATED_SETTLE_MS 300
#endif

#ifndef CURRENT_LOOP_OVER_RANGE_MA
// Above this current a 4-20mA loop reading is rejected as a fault. A healthy transmitter cannot
// legitimately exceed 20mA full scale; a value above ~21mA (e.g. a raw 0xFFFF read that scales
// to 25mA, or a near-full-scale garbage frame) is an I2C/loop fault, not a real reading. Without
// this guard linearMap(mA,4,20,...) extrapolates the bad value into a fabricated level/pressure.
#define CURRENT_LOOP_OVER_RANGE_MA 21.0f
#endif

#ifndef A0602_WIRE_TIMEOUT_MS
// Scoped Wire byte-timeout (ms) for A0602 current-loop transactions. The A0602 does NOT clock-
// stretch, so it needs only a short timeout; failing fast lets the loop() bus recovery engage
// sooner instead of blocking. The Notecard (which DOES clock-stretch) keeps I2C_WIRE_TIMEOUT_MS.
#define A0602_WIRE_TIMEOUT_MS 25
#endif

#ifndef A0602_PEROP_I2C_CLOCK_HZ
// Per-operation I2C clock for A0602 framed transactions. Raised ONLY around the A0602 frames
// (then restored to I2C_NORMAL_CLOCK_HZ before any Notecard op) to shrink the A0602's bus-
// occupancy window ~4x WITHOUT ever running the clock-sensitive Notecard at 400kHz.
#define A0602_PEROP_I2C_CLOCK_HZ 400000
#endif

#ifndef I2C_NORMAL_CLOCK_HZ
// Shared-bus default clock (Notecard-safe). Restored after every A0602 per-op window.
#define I2C_NORMAL_CLOCK_HZ 100000
#endif

// Sensor loop-power modes (v2.1.3). Selected per-monitor via config key "loopPowerMode".
#define LOOP_POWER_MODE_DAC 0  // channel's own DAC drives ~11V out the sensor terminals (2-wire)
#define LOOP_POWER_MODE_PWM 1  // P1-P4 transistor switches an external 12-24V supply (soft-ramped)

#ifndef MAX_ALARMS_PER_HOUR
#define MAX_ALARMS_PER_HOUR 10  // Maximum alarms per monitor per hour
#endif

#ifndef MAX_GLOBAL_ALARMS_PER_HOUR
#define MAX_GLOBAL_ALARMS_PER_HOUR 30  // Maximum alarms across ALL sensors per hour
#endif

#ifndef TELEMETRY_OUTBOX_MAX_PENDING
#define TELEMETRY_OUTBOX_MAX_PENDING 15  // Max telemetry.qo notes in outbox; older ones are dropped
#endif

#ifndef TELEMETRY_NOTE_ID_LEN
#define TELEMETRY_NOTE_ID_LEN 48         // Max length of a Notecard note ID string
#endif

#ifndef TELEMETRY_TRIM_COLLECTION_HEADROOM
#define TELEMETRY_TRIM_COLLECTION_HEADROOM 4  // Extra IDs collected beyond the limit to detect overflow
#endif

// Config schema versioning — bump when adding/removing fields to detect stale configs
#ifndef CONFIG_SCHEMA_VERSION
#define CONFIG_SCHEMA_VERSION 3
#endif

#ifndef MIN_ALARM_INTERVAL_SECONDS
#define MIN_ALARM_INTERVAL_SECONDS 300  // Minimum 5 minutes between same alarm type
#endif

// Tank unload detection constants
#ifndef UNLOAD_DEFAULT_DROP_PERCENT
#define UNLOAD_DEFAULT_DROP_PERCENT 50.0f  // Default: 50% drop from peak = unload event
#endif

#ifndef UNLOAD_DEFAULT_EMPTY_HEIGHT
#define UNLOAD_DEFAULT_EMPTY_HEIGHT 2.0f  // Default empty height when at/below sensor (inches)
#endif

#ifndef UNLOAD_MIN_PEAK_HEIGHT
#define UNLOAD_MIN_PEAK_HEIGHT 12.0f  // Minimum peak height before tracking starts (inches)
#endif

#ifndef UNLOAD_DEBOUNCE_COUNT
#define UNLOAD_DEBOUNCE_COUNT 3  // Require 3 consecutive low readings to confirm unload
#endif

// Default momentary relay duration (30 minutes in seconds)
#ifndef DEFAULT_RELAY_MOMENTARY_SECONDS
#define DEFAULT_RELAY_MOMENTARY_SECONDS 1800  // 30 minutes
#endif

// ============================================================================
// Power Conservation State Machine
// Progressive duty-cycle reduction based on battery voltage.
// Uses hysteresis thresholds to prevent oscillation during charge/discharge.
// Voltage source: getEffectiveBatteryVoltage() — SunSaver MPPT (Modbus) preferred,
// analog Vin divider as fallback. Notecard card.voltage is never used (Fix 9/11).
// ============================================================================
enum PowerState : uint8_t {
  POWER_STATE_NORMAL            = 0,  // Full operation
  POWER_STATE_ECO               = 1,  // Reduced polling, longer sleep
  POWER_STATE_LOW_POWER         = 2,  // Minimal polling, relays frozen
  POWER_STATE_CRITICAL_HIBERNATE = 3  // Essential monitoring only, relays OFF
};

// --- Entry thresholds (voltage falling) ---
// We enter a worse state when battery drops BELOW these values.
#ifndef POWER_ECO_ENTER_VOLTAGE
#define POWER_ECO_ENTER_VOLTAGE            12.0f   // Enter ECO below 12.0V (~25% SOC lead-acid)
#endif
#ifndef POWER_LOW_ENTER_VOLTAGE
#define POWER_LOW_ENTER_VOLTAGE            11.8f   // Enter LOW_POWER below 11.8V (~10% SOC)
#endif
#ifndef POWER_CRITICAL_ENTER_VOLTAGE
#define POWER_CRITICAL_ENTER_VOLTAGE       11.5f   // Enter CRITICAL below 11.5V (risk of damage)
#endif

// --- Exit thresholds (voltage rising, with hysteresis) ---
// We return to a better state when battery rises ABOVE these values.
// The gap between enter and exit prevents rapid state toggling.
#ifndef POWER_CRITICAL_EXIT_VOLTAGE
#define POWER_CRITICAL_EXIT_VOLTAGE        12.2f   // Exit CRITICAL above 12.2V (+0.7V hysteresis)
#endif
#ifndef POWER_LOW_EXIT_VOLTAGE
#define POWER_LOW_EXIT_VOLTAGE             12.3f   // Exit LOW_POWER above 12.3V (+0.5V hysteresis)
#endif
#ifndef POWER_ECO_EXIT_VOLTAGE
#define POWER_ECO_EXIT_VOLTAGE             12.4f   // Exit ECO above 12.4V (+0.4V hysteresis)
#endif

// --- Timing for each power state ---
// Loop sleep duration (rtos::ThisThread::sleep_for)
#ifndef POWER_NORMAL_SLEEP_MS
#define POWER_NORMAL_SLEEP_MS              100       // 100ms (existing default)
#endif
#ifndef POWER_ECO_SLEEP_MS
#define POWER_ECO_SLEEP_MS                 5000      // 5 seconds
#endif
#ifndef POWER_LOW_SLEEP_MS
#define POWER_LOW_SLEEP_MS                 30000     // 30 seconds
#endif
#ifndef POWER_CRITICAL_SLEEP_MS
#define POWER_CRITICAL_SLEEP_MS            300000    // 5 minutes
#endif

// Daily firmware-update safety net (power-state override). In LOW_POWER and
// CRITICAL_HIBERNATE the frequent DFU check is skipped to conserve energy, but an OTA must
// NEVER be permanently blocked by power state. At least once per this interval the device
// force-checks (and applies) a pending firmware update regardless of voltage or power state.
#ifndef DAILY_DFU_CHECK_INTERVAL_MS
#define DAILY_DFU_CHECK_INTERVAL_MS        86400000UL  // 24 hours
#endif
// Grace period after boot before the first low-power DFU check, so the Notecard has time to
// connect/sync before we query it.
#ifndef DAILY_DFU_BOOT_GRACE_MS
#define DAILY_DFU_BOOT_GRACE_MS            120000UL    // 2 minutes
#endif

#ifndef POWER_STATE_PERIODIC_LOG_MS
#define POWER_STATE_PERIODIC_LOG_MS        1800000UL // 30 minutes
#endif

#ifndef POWER_STATE_TRANSITION_LOG_MIN_MS
#define POWER_STATE_TRANSITION_LOG_MIN_MS  300000UL  // 5 minutes
#endif

// Outbound sync multipliers (applied to base outbound interval)
#ifndef POWER_ECO_OUTBOUND_MULTIPLIER
#define POWER_ECO_OUTBOUND_MULTIPLIER      2    // 2x slower (e.g., 12h instead of 6h)
#endif
#ifndef POWER_LOW_OUTBOUND_MULTIPLIER
#define POWER_LOW_OUTBOUND_MULTIPLIER      4    // 4x slower (e.g., 24h instead of 6h)
#endif

// Inbound check multipliers
#ifndef POWER_ECO_INBOUND_MULTIPLIER
#define POWER_ECO_INBOUND_MULTIPLIER       4    // 4x slower
#endif
#ifndef POWER_LOW_INBOUND_MULTIPLIER
#define POWER_LOW_INBOUND_MULTIPLIER       12   // 12x slower
#endif

// Awaiting-config inbound poll interval (grid mode, software poll only)
// Used when monitorCount == 0 — device is unconfigured and needs to receive
// its first config from the server as quickly as possible.
#ifndef AWAITING_CONFIG_INBOUND_INTERVAL_MS
#define AWAITING_CONFIG_INBOUND_INTERVAL_MS  60000UL  // 1 minute
#endif

// Awaiting-config Notecard inbound interval (solar/periodic mode only)
// Overrides SOLAR_INBOUND_INTERVAL_MINUTES when monitorCount == 0 so the
// Notecard wakes to check for inbound notes more aggressively during provisioning.
// Restores to SOLAR_INBOUND_INTERVAL_MINUTES automatically once config arrives
// (configureNotecardHubMode() is called by applyConfigUpdate).
#ifndef AWAITING_CONFIG_SOLAR_INBOUND_MINUTES
#define AWAITING_CONFIG_SOLAR_INBOUND_MINUTES  5  // 5 minutes
#endif

// Sample interval multiplier
#ifndef POWER_ECO_SAMPLE_MULTIPLIER
#define POWER_ECO_SAMPLE_MULTIPLIER        2    // 2x slower
#endif
#ifndef POWER_LOW_SAMPLE_MULTIPLIER
#define POWER_LOW_SAMPLE_MULTIPLIER        4    // 4x slower
#endif

// Minimum consecutive readings before changing power state (debounce)
#ifndef POWER_STATE_DEBOUNCE_COUNT
#define POWER_STATE_DEBOUNCE_COUNT         3
#endif

// Digital sensor (float switch) constants
#ifndef DIGITAL_SWITCH_THRESHOLD
#define DIGITAL_SWITCH_THRESHOLD 0.5f  // Threshold to determine activated vs not-activated state
#endif

#ifndef DIGITAL_SENSOR_ACTIVATED_VALUE
#define DIGITAL_SENSOR_ACTIVATED_VALUE 1.0f  // Value returned when switch is activated
#endif

#ifndef DIGITAL_SENSOR_NOT_ACTIVATED_VALUE
#define DIGITAL_SENSOR_NOT_ACTIVATED_VALUE 0.0f  // Value returned when switch is not activated
#endif

// Helper function: Get pressure-to-inches conversion factor by unit name string
static float getPressureConversionFactorByName(const char* unit) {
  if (strcmp(unit, "bar") == 0) return getPressureConversionFactor(PressureUnit::BAR);
  if (strcmp(unit, "kPa") == 0) return getPressureConversionFactor(PressureUnit::KPA);
  if (strcmp(unit, "mbar") == 0) return getPressureConversionFactor(PressureUnit::MBAR);
  if (strcmp(unit, "inH2O") == 0) return getPressureConversionFactor(PressureUnit::IN_H2O);
  return getPressureConversionFactor(PressureUnit::PSI); // Default: PSI
}

// Helper function: Get distance-to-inches conversion factor by unit name string
static float getDistanceConversionFactorByName(const char* unit) {
  if (strcmp(unit, "m") == 0) return getDistanceConversionFactor(DistanceUnit::METER);
  if (strcmp(unit, "cm") == 0) return getDistanceConversionFactor(DistanceUnit::CENTIMETER);
  if (strcmp(unit, "ft") == 0) return getDistanceConversionFactor(DistanceUnit::FOOT);
  return getDistanceConversionFactor(DistanceUnit::INCH); // Default: assume inches
}

// Forward decl: defined after MonitorConfig is in scope below.
struct MonitorConfig;
static float getEffectiveSpecificGravity(const MonitorConfig &cfg);

// Object types - what is being monitored
enum ObjectType : uint8_t {
  OBJECT_TANK = 0,        // Liquid storage tank (level monitoring)
  OBJECT_ENGINE = 1,      // Engine or motor (RPM monitoring)
  OBJECT_PUMP = 2,        // Pump (status or flow monitoring)
  OBJECT_GAS = 3,         // Gas pressure system (propane, natural gas, etc.)
  OBJECT_FLOW = 4,        // Flow meter (liquid or gas flow rate)
  OBJECT_CUSTOM = 255     // User-defined/other
};

// Fluid type presets - used to derive specific gravity for pressure->height conversion.
// Specific gravity (SG) is the ratio of fluid density to water density at standard conditions.
// SG affects how much head pressure a column of fluid produces:
//   inches_of_fluid = (PSI * 27.68) / SG
// So a 27.68 in/PSI conversion (assuming water) under-reports level for fluids lighter
// than water (e.g., diesel SG=0.85 reads ~17% low) and over-reports for heavier fluids.
enum FluidType : uint8_t {
  FLUID_WATER = 0,         // 1.00
  FLUID_DIESEL = 1,        // 0.85
  FLUID_GASOLINE = 2,      // 0.74
  FLUID_HEATING_OIL = 3,   // 0.85
  FLUID_PROPANE_LPG = 4,   // 0.50 (liquid LPG)
  FLUID_BRINE = 5,         // 1.20
  FLUID_CRUDE_OIL = 6,     // 0.83
  FLUID_USED_OIL = 7,      // 0.92
  FLUID_GLYCOL_50 = 8,     // 1.07 (50/50 propylene glycol antifreeze)
  FLUID_DEF_ADBLUE = 9,    // 1.09 (Diesel Exhaust Fluid / AdBlue)
  FLUID_ETHANOL = 10,      // 0.79
  FLUID_CUSTOM = 255       // Use MonitorConfig.fluidSpecificGravity (manual entry)
};

// Returns the preset SG for a fluid type. For FLUID_CUSTOM, returns 0.0 to signal
// "caller must use the manually entered fluidSpecificGravity".
static float getPresetSpecificGravity(FluidType ft) {
  switch (ft) {
    case FLUID_WATER:        return 1.00f;
    case FLUID_DIESEL:       return 0.85f;
    case FLUID_GASOLINE:     return 0.74f;
    case FLUID_HEATING_OIL:  return 0.85f;
    case FLUID_PROPANE_LPG:  return 0.50f;
    case FLUID_BRINE:        return 1.20f;
    case FLUID_CRUDE_OIL:    return 0.83f;
    case FLUID_USED_OIL:     return 0.92f;
    case FLUID_GLYCOL_50:    return 1.07f;
    case FLUID_DEF_ADBLUE:   return 1.09f;
    case FLUID_ETHANOL:      return 0.79f;
    case FLUID_CUSTOM:       return 0.0f;  // signal: use manual override
    default:                 return 1.00f;
  }
}

static FluidType parseFluidTypeName(const char *name) {
  if (!name) return FLUID_WATER;
  if (strcmp(name, "water") == 0)        return FLUID_WATER;
  if (strcmp(name, "diesel") == 0)       return FLUID_DIESEL;
  if (strcmp(name, "gasoline") == 0)     return FLUID_GASOLINE;
  if (strcmp(name, "heatingOil") == 0)   return FLUID_HEATING_OIL;
  if (strcmp(name, "propane") == 0 || strcmp(name, "lpg") == 0) return FLUID_PROPANE_LPG;
  if (strcmp(name, "brine") == 0)        return FLUID_BRINE;
  if (strcmp(name, "crudeOil") == 0)     return FLUID_CRUDE_OIL;
  if (strcmp(name, "usedOil") == 0)      return FLUID_USED_OIL;
  if (strcmp(name, "glycol50") == 0)     return FLUID_GLYCOL_50;
  if (strcmp(name, "def") == 0 || strcmp(name, "adblue") == 0) return FLUID_DEF_ADBLUE;
  if (strcmp(name, "ethanol") == 0)      return FLUID_ETHANOL;
  if (strcmp(name, "custom") == 0)       return FLUID_CUSTOM;
  return FLUID_WATER;
}

static const char *fluidTypeName(FluidType ft) {
  switch (ft) {
    case FLUID_WATER:       return "water";
    case FLUID_DIESEL:      return "diesel";
    case FLUID_GASOLINE:    return "gasoline";
    case FLUID_HEATING_OIL: return "heatingOil";
    case FLUID_PROPANE_LPG: return "propane";
    case FLUID_BRINE:       return "brine";
    case FLUID_CRUDE_OIL:   return "crudeOil";
    case FLUID_USED_OIL:    return "usedOil";
    case FLUID_GLYCOL_50:   return "glycol50";
    case FLUID_DEF_ADBLUE:  return "def";
    case FLUID_ETHANOL:     return "ethanol";
    case FLUID_CUSTOM:      return "custom";
    default:                return "water";
  }
}

// Sensor interface types - how the measurement is taken
enum SensorInterface : uint8_t {
  SENSOR_DIGITAL = 0,       // Binary on/off (float switch, relay contact)
  SENSOR_ANALOG = 1,        // Voltage output (0-10V, 1-5V)
  SENSOR_CURRENT_LOOP = 2,  // 4-20mA current loop
  SENSOR_PULSE = 3          // Pulse/frequency counting (hall effect, flow meter)
};

// 4-20mA current loop sensor subtypes
enum CurrentLoopSensorType : uint8_t {
  CURRENT_LOOP_PRESSURE = 0,    // Pressure sensor mounted near bottom of tank (e.g., Dwyer 626-06-CB-P1-E5-S1)
                                // 4mA = empty (0 PSI), 20mA = full (max PSI)
  CURRENT_LOOP_ULTRASONIC = 1   // Ultrasonic sensor mounted on top of tank (e.g., Siemens Sitrans LU240)
                                // 4mA = full (sensor close to liquid), 20mA = empty (sensor far from liquid)
};

// Hall effect sensor types for RPM measurement
enum HallEffectSensorType : uint8_t {
  HALL_EFFECT_UNIPOLAR = 0,     // Triggered by single pole (usually South), reset when field removed
  HALL_EFFECT_BIPOLAR = 1,      // Latching: South pole turns ON, North pole turns OFF
  HALL_EFFECT_OMNIPOLAR = 2,    // Responds to either North or South pole
  HALL_EFFECT_ANALOG = 3        // Linear/analog: outputs voltage proportional to magnetic field strength
};

// Hall effect detection method
enum HallEffectDetectionMethod : uint8_t {
  HALL_DETECT_PULSE = 0,        // Count pulses (transitions) - traditional method
  HALL_DETECT_TIME_BASED = 1    // Measure time between pulses - more flexible for different magnet types
};

// Relay trigger conditions - which alarm type triggers the relay
enum RelayTrigger : uint8_t {
  RELAY_TRIGGER_ANY = 0,   // Trigger on any alarm (high or low)
  RELAY_TRIGGER_HIGH = 1,  // Trigger only on high alarm
  RELAY_TRIGGER_LOW = 2    // Trigger only on low alarm
};

// Relay engagement mode - how long the relay stays on
enum RelayMode : uint8_t {
  RELAY_MODE_MOMENTARY = 0,     // Momentary on for configurable duration, then auto-off
  RELAY_MODE_UNTIL_CLEAR = 1,   // Stay on until alarm clears
  RELAY_MODE_MANUAL_RESET = 2   // Stay on until manually reset from server
};

// Default relay engagement duration (30 minutes in seconds)
#define RELAY_DEFAULT_MOMENTARY_SECONDS 1800

struct MonitorConfig {
  char id;                 // Friendly identifier (A, B, C ...)
  char name[24];           // Label shown in reports (e.g., "North Tank", "Main Pump")
  char contents[24];       // What the tank contains (e.g., "Diesel", "Water") - not used for RPM monitors
  uint8_t sensorIndex;   // Numeric reference (1, 2, 3...)
  uint8_t userNumber;    // Optional user-assigned display number (0 = unset)
  ObjectType objectType;   // What is being monitored (tank, engine, pump, gas, flow)
  SensorInterface sensorInterface; // How measurement is taken (digital, analog, currentLoop, pulse)
  int16_t primaryPin;      // Digital pin or analog channel
  int16_t secondaryPin;    // Optional secondary pin (unused by default)
  int16_t currentLoopChannel; // 4-20mA channel index (-1 if unused)
  int16_t pulsePin;        // Pulse sensor pin for RPM/flow (-1 if unused)
  uint8_t pulsesPerUnit;   // Pulses per revolution (RPM) or per gallon (flow), default 1
  HallEffectSensorType hallEffectType; // Type of hall effect sensor (unipolar, bipolar, omnipolar, analog)
  HallEffectDetectionMethod hallEffectDetection; // Detection method (pulse counting or time-based)
  uint32_t pulseSampleDurationMs; // Sample duration for pulse measurement (default 60000ms = 60s)
  bool pulseAccumulatedMode; // If true, count pulses between telemetry reports for very low rates
  bool alarmsEnabled;      // True only when alarm thresholds were explicitly configured
  float highAlarmThreshold;   // High threshold for triggering alarm
  float lowAlarmThreshold;    // Low threshold for triggering alarm
  float hysteresisValue;   // Hysteresis band (default 2.0)
  bool enableDailyReport;  // Include in daily summary
  bool enableAlarmSms;     // Escalate SMS when alarms trigger
  bool enableServerUpload; // Send telemetry to server
  float reportThreshold;   // Minimum change, in THIS monitor's own measurement unit, before a
                           // change-based telemetry note is sent. 0 = disabled (baseline + daily +
                           // alarms only). Unit-agnostic: inches for tanks, PSI for gas, RPM for
                           // engines, GPM for flow, etc.
  char relayTargetClient[48]; // Client UID to trigger relays on (empty = none)
  uint8_t relayMask;       // Bitmask of relays to trigger (bit 0=relay 1, etc.)
  RelayTrigger relayTrigger; // Which alarm type triggers the relay (any, high, low)
  RelayMode relayMode;     // How long relay stays on (momentary, until_clear, manual_reset)
  uint16_t relayMomentarySeconds[4]; // Per-relay momentary duration in seconds (0 = use default 30 min)
  uint32_t relayMaxOnSeconds;  // Max ON duration for MANUAL_RESET mode (0 = no limit, default)
  // Digital sensor (float switch) specific settings
  char digitalTrigger[16]; // 'activated' or 'not_activated' - when to trigger alarm for digital sensors
  char digitalSwitchMode[4]; // 'NO' for normally-open, 'NC' for normally-closed (default: NO)
  // 4-20mA current loop sensor settings
  CurrentLoopSensorType currentLoopType; // Pressure (bottom-mounted) or Ultrasonic (top-mounted)
  float sensorMountHeight; // For ultrasonic: distance from sensor to tank bottom (inches)
                           // For pressure: height of sensor above tank bottom (inches, usually 0-2)
  float sensorRangeMin;    // Minimum native sensor range (e.g., 0 for 0-5 PSI or 0-10m)
  float sensorRangeMax;    // Maximum native sensor range (e.g., 5 for 0-5 PSI, 10 for 0-10m)
  char sensorRangeUnit[8]; // Unit for sensor range: "PSI", "bar", "m", "ft", "in", etc.
  // Sensor loop power (v2.1.0, extended v2.1.3): the 4-20mA transmitter is powered either
  // by the A0602 channel's own DAC (~11V out the channel's +/- screw terminals, current ADC
  // overlaid on the same channel) or — reinstated in v2.1.3 for transmitters that need more
  // than the 11V DAC ceiling minus the ~2V full-scale drop across the internal 100R sense
  // resistor — by a P1-P4 high-side transistor switching an external 12-24V supply
  // (soft-ramped on/off to protect the gate MOSFET; see the P1 failure post-mortem).
  bool loopPowerEnabled;         // Duty-cycled loop power enabled (false = externally powered, always-on loop)
  uint8_t loopPowerMode;         // LOOP_POWER_MODE_DAC (default) or LOOP_POWER_MODE_PWM
  int16_t loopPowerPwmChannel;   // PWM mode only: transistor output index (0 = P1 .. 3 = P4)
  uint32_t loopPowerWarmup;      // ms of transmitter power-up stabilization before sampling (default 3000)
  uint16_t loopPowerSampleDelay; // ms between individual samples in the averaging loop (default 300)
  float sensorMinVoltage;        // v2.1.3: transmitter's datasheet minimum supply voltage (default 10.0V);
                                 // used by assessLoopClipping() to compute the max un-clipped loop current
  // Fluid characterization (for liquid tanks; ignored for OBJECT_GAS / non-tank objects).
  // Used as the fallback SG before the server's calibration learning takes over.
  FluidType fluidType;             // Fluid preset (default FLUID_WATER)
  float fluidSpecificGravity;      // Manual SG override; only used when fluidType == FLUID_CUSTOM
  // Server-pushed learned calibration (current-loop sensors only). When hasLearnedCalibration
  // is set, the client applies level = calSlope*mA + calOffset + calTempCoef*(calTempF-70)
  // instead of the theoretical conversion, so the client's level (and therefore its alarm
  // thresholds) match the server's calibrated display. calVersion (cv) is echoed back in
  // every note so the server knows which calibration the client used.
  bool hasLearnedCalibration;      // True once the server has pushed a learned calibration
  float calSlope;                  // Learned inches per mA
  float calOffset;                 // Learned offset (inches)
  float calTempCoef;               // Temp coefficient (inches per °F from 70°F); 0 = no temp comp
  float calTempF;                  // Server-pushed temperature for tempCoef (°F); used only when calTempCoef != 0
  uint32_t calVersion;             // Calibration version (cv) echoed back to the server
  // Analog voltage sensor settings (for sensors like Dwyer 626 with voltage output)
  float analogVoltageMin;  // Minimum voltage output (e.g., 0.0 for 0-10V, 1.0 for 1-5V)
  float analogVoltageMax;  // Maximum voltage output (e.g., 10.0 for 0-10V, 5.0 for 1-5V)
  // Measurement unit for display/reporting
  char measurementUnit[8]; // "inches", "psi", "rpm", "gpm", etc.
  // Expected pulse rate for baseline comparison (by object type)
  float expectedPulseRate; // Expected RPM for engines, GPM for flow, etc. (0 = not configured)
  // Stuck sensor detection
  bool stuckDetectionEnabled; // true = flag sensor as failed after 10 identical readings
  // Tank unload tracking configuration
  bool trackUnloads;          // true = this tank is regularly emptied, track unload events
  float unloadEmptyHeight;    // Default empty height when level drops to/below sensor height (inches)
  float unloadDropThreshold;  // Minimum drop to consider as unload (inches, default 50% of tank height)
  float unloadDropPercent;    // Alternative: minimum drop as percentage of peak height (0-100, default 50)
  bool unloadAlarmSms;        // Send SMS notification when tank is unloaded
  bool unloadAlarmEmail;      // Include unload events in daily email
};

struct ClientConfig {
  uint8_t configSchemaVersion;  // Schema version for forward/backward compat detection
  char siteName[32];
  char deviceUid[48];   // Device UID (e.g., dev:...), as long as gDeviceUID: see lookUpDeviceUid()
  char deviceLabel[24];
  char clientFleet[32]; // Fleet for this device context
  char serverFleet[32]; // Target fleet name for server (e.g., "tankalarm-server")
  char productUid[64];  // Notehub product UID (configurable for different fleets)
  char dailyEmail[64];
  uint16_t sampleSeconds;
  uint8_t reportHour;
  uint8_t reportMinute;
  uint8_t monitorCount;
  MonitorConfig monitors[MAX_MONITORS];
  // Optional clear button configuration
  int8_t clearButtonPin;        // Pin for physical clear button (-1 = disabled)
  bool clearButtonActiveHigh;   // true = button active when HIGH, false = active when LOW (with pullup)
  // Power saving configuration
  bool solarPowered;            // true = solar powered (use power saving features), false = grid-tied
  // I2C sensor configuration  
  uint8_t currentLoopI2cAddress; // I2C address for 4-20mA current loop sensor (default 0x64)
  // Solar/Battery charger monitoring configuration (SunSaver MPPT via RS-485)
  // Requires: Arduino Opta with RS485 + Morningstar MRC-1 adapter
  SolarConfig solarCharger;     // Solar charger monitoring configuration
  // Battery voltage monitoring via Notecard (when wired directly to battery)
  // Provides low voltage alerts and trend analysis
  BatteryConfig batteryMonitor; // Notecard battery voltage monitoring
  // Analog voltage divider for reading actual battery voltage (Vin)
  // Requires external resistor divider wired to an Opta analog input
  VinMonitorConfig vinMonitor;  // Optional analog Vin voltage divider
  // Solar-Only (No Battery) mode configuration
  // For installations powered directly by solar panel without battery backup
  SolarOnlyConfig solarOnlyConfig;
  // Remote-tunable power conservation thresholds (0.0 = use compile-time default)
  // Allows server to adjust voltage trip points without firmware update
  float powerEcoEnterV;       // Enter ECO below this voltage (default: POWER_ECO_ENTER_VOLTAGE)
  float powerLowEnterV;       // Enter LOW_POWER below this voltage
  float powerCriticalEnterV;  // Enter CRITICAL below this voltage
  float powerEcoExitV;        // Exit ECO above this voltage
  float powerLowExitV;        // Exit LOW_POWER above this voltage
  float powerCriticalExitV;   // Exit CRITICAL above this voltage
  // Remote-tunable health check interval (0 = use compile-time default)
  uint32_t healthCheckBaseIntervalMs;  // Base Notecard health check interval in ms
  uint32_t configEpoch;                // Generation timestamp of the currently active configuration
};

struct MonitorRuntime {
  float currentValue;           // Latest reading in the monitor's own measurement unit:
                                // inches for level, psi for pressure, rpm for engines,
                                // gpm for flow, 1.0/0.0 for digital float switches.
  float currentSensorMa;        // Raw sensor reading in milliamps (for 4-20mA sensors)
  float currentSensorVoltage;   // Raw sensor reading in volts (for analog voltage sensors)
  double lastReadingEpoch;      // Epoch when current reading was actually acquired
  bool sampleReused;            // True when this cycle reused the previous reading
  bool sampleBeforeRun;         // True when this cycle's reading is a pulse monitor's from before a
                                // charger programming run, or its placeholder before a count of it
                                // has ended: not taken for an unload (readPulseSensor(),
                                // sampleMonitors())
  bool sampleStandsIn;          // And neither a measurement nor a failed read: not validated either,
                                // until a count that started after the run, or the first count, has
                                // ended
  bool lastLoopPowerOk;        // result of the last loop power-up (v2.1.0: DAC loop-power config)
  bool clipSuspected;           // v2.1.3: last mA reading may be supply-voltage clipped (see assessLoopClipping)
  float lastSupplyVoltage;      // v2.1.3: loop supply voltage used for the clip assessment (0 = unknown)
  float lastReportedValue;   // Last value pushed via change-based telemetry (monitor's own unit)
  float lastDailySentValue;  // Last value included in a daily report (monitor's own unit)
  bool highAlarmLatched;
  bool lowAlarmLatched;
  uint8_t pendingAlarm;         // C-T01: ALARM_PENDING_* edge awaiting its note; RAM only
  unsigned long lastSampleMillis;
  unsigned long lastAlarmSendMillis;
  // Debouncing state
  uint8_t highAlarmDebounceCount;
  uint8_t lowAlarmDebounceCount;
  uint8_t highClearDebounceCount;
  uint8_t lowClearDebounceCount;
  // Sensor failure detection
  float lastValidReading;
  bool hasLastValidReading;
  uint8_t consecutiveFailures;
  uint8_t stuckReadingCount;
  bool sensorFailed;
  uint8_t recoveryCount;         // Consecutive good readings after failure (debounce)
  // Rate limiting
  unsigned long alarmTimestamps[MAX_ALARMS_PER_HOUR];
  uint8_t alarmCount;
  unsigned long lastHighAlarmMillis;
  unsigned long lastLowAlarmMillis;
  unsigned long lastClearAlarmMillis;
  unsigned long lastSensorFaultMillis;
  // Tank unload tracking state
  float unloadPeakInches;         // Highest level seen since last unload event
  float unloadPeakSensorMa;       // Sensor mA at peak level (for logging)
  double unloadPeakEpoch;         // Timestamp of peak reading
  bool unloadTracking;            // true = currently tracking fill cycle
};

static ClientConfig gConfig;
static MonitorRuntime gMonitorState[MAX_MONITORS];

// Global alarm rate limiting (across all sensors)
static unsigned long gGlobalAlarmTimestamps[MAX_GLOBAL_ALARMS_PER_HOUR];
static uint8_t gGlobalAlarmCount = 0;

// Solar/Battery charger monitoring (SunSaver MPPT via RS-485)
static SolarManager gSolarManager;
static unsigned long gLastSolarAlarmMillis = 0;
static SolarAlertType gLastSolarAlert = SOLAR_ALERT_NONE;
#define SOLAR_ALARM_MIN_INTERVAL_MS 3600000UL  // Min 1 hour between same solar alarm

// Charger check: the client reads what the SunSaver has stored (its charging profile, LVD and
// LVR, the DIP switches), judges it against the configured battery and reports it to the server.
// It only reads. A pass runs once the RS-485 link works after boot, after a change to the
// battery or charger config, and once a day.
#define CHARGER_CHECK_INTERVAL_MS   (24UL * 60UL * 60UL * 1000UL)        // a new pass once a day
#define CHARGER_CHECK_RETRY_MS      (10UL * 60UL * 1000UL)               // after a pass the link did not carry
#define CHARGER_CHECK_MAX_FAILURES  3                                    // such passes in a row, then wait a day
#define CHARGER_REPORT_REFRESH_MS   (7UL * 24UL * 60UL * 60UL * 1000UL)  // an unchanged report is sent again weekly
#define CHARGER_REPORT_RETRY_MS     (10UL * 60UL * 1000UL)               // after a report nothing would take
static bool gChargerCheckWanted = false;          // a config change asks for a pass now
static bool gChargerReportSyncNow = false;        // and for its report to be sent at once
static unsigned long gChargerCheckEndMillis = 0;  // when the last pass ended, done or failed
static uint8_t gChargerCheckFailures = 0;         // passes in a row that the link did not carry
static bool gChargerCheckOverdue = false;         // the wait after it is over: see serviceChargerCheck()
static sunsaver::LineTurns gSolarTurns;           // who of the poll, the check and programming has a pass
static bool gChargerReportSent = false;           // a report has gone out since boot
static uint32_t gChargerReportFingerprint = 0;    // sunsaver::settingsFingerprint() of that report
static unsigned long gChargerReportMillis = 0;    // when it went out
static bool gChargerReportStale = false;          // and it is a week old or more: see serviceChargerCheck()
// The report that still has to go out, kept apart from the pass that made it so that it can
// wait: for the clock (it goes with the time of its check), or for a Notecard that would not
// take it. See sendDueChargerReport().
static bool gChargerReportDue = false;
static sunsaver::Snapshot gChargerReportSnapshot;      // what it holds
static sunsaver::Evaluation gChargerReportEvaluation;  // and how that was judged
static uint32_t gChargerReportDueFingerprint = 0;
static uint32_t gChargerReportEpoch = 0;               // when its pass ended, once the clock has a time; 0 until then
static uint32_t gChargerReportAgeSeconds = 0;          // until then how long ago that was, in whole seconds,
static unsigned long gChargerReportAgedMillis = 0;     // as of this millis(): see ageChargerReport()
static bool gChargerReportWaited = false;              // it could not go out when its pass ended
static bool gChargerReportTried = false;               // nothing would take it at the last try
static unsigned long gChargerReportTryMillis = 0;      // which was then
// Where the report that is due stands among this client's reports: see numberChargerReport().
static uint32_t gChargerReportChain = 0;               // the chain they are numbered in, 0 until one is known
static uint32_t gChargerReportNumber = 0;              // the last number it gave, the due report's once it has one
static bool gChargerReportChainKept = false;           // flash holds the chain at that number
// What the server may hold besides the last report that went out: see sendDueChargerReport().
static bool gChargerReportUnsure = false;              // a try has failed since a report last went out

// Charger programming: a config can ask the client to write a LiFePO4 charging profile and the
// LVD and LVR into the SunSaver ("solarCharger.program", with the id and the time the server
// gives a request). The procedure, its limits and its journal are in TankAlarm_SunSaverProgram.h
// (Common library); SolarManager runs it, and only in firmware built with
// TANKALARM_SUNSAVER_PROGRAMMING set to 1 in TankAlarm_Solar.h. Other firmware answers every
// request with "not built", and keeps what its journal says is owed to the charger for firmware
// that can settle it. The journal in flash keeps the requests answered, a request that
// waits and the result that has yet to go out, and lets a run that a restart of this client cut
// short be settled when it starts again. Every result goes to the server.
#define CHARGER_JOURNAL_FILE "/cfg/charger_journal.json"
#define CHARGER_JOURNAL_TMP_FILE CHARGER_JOURNAL_FILE ".tmp"  // where tankalarm_posix_write_file_atomic() writes it first
#define CHARGER_JOURNAL_KEPT_FILE CHARGER_JOURNAL_FILE ".bad"  // one that could not be read, kept aside
// The newest request this client had answered or taken on when it last saved its config
// (sunsaver::Journal::answeredId), as the config file keeps it ("chargerAnswered"). Every request
// comes with a config, which is saved after its request was answered: where flash took the
// config but not the journal, and the result went out to the Notecard all the same (it may be
// the refusal that says flash failed), a start would read a journal without that answer, and the
// same request, in a config the server sent again or one left in the inbox, would be taken on
// again although its answer had gone. A start takes this into the journal it reads
// (beginChargerProgramming() in setup()), so that such a request is not answered twice.
static uint32_t gChargerAnsweredKept = 0;
// A config named another charger, or turned the charger off, while the journal owed a look to
// none that it names, and the look was bound to the charger named before
// (bindChargerDutyBeforeOtherCharger()), but flash has not taken the journal that says so yet.
// Until it has, no config is saved (persistConfigIfDirty()).
static bool gChargerDutyBindingUnsaved = false;
#if defined(POSIX_FILE_IO_AVAILABLE)
// loadChargerJournal() read the journal from its .tmp, which holds its only copy until
// saveChargerJournal() renames it into place.
static bool gChargerJournalInTmp = false;
// The journal could not be read at this start, nor kept aside (keepUnreadChargerJournal()):
// nothing is written over it until the next start.
static bool gChargerJournalHeld = false;
// The journal kept aside was taken in (takeKeptChargerJournal()) and its file is still there:
// saveChargerJournal() removes it once flash holds a journal that says so.
static bool gChargerKeptToRemove = false;
// The journal kept aside was taken in without the duty it owes a controller, because the journal
// owed one to another controller (sunsaver::keptDutyLeftOut()): its file stays, and the duty is
// taken up once none is owed (takeKeptChargerDuty()), from the journal this start read from that
// file and the check value of its text, held here until then. Read again then, a file that did
// not read, or a parse that ran out of memory, would lose the duty for the rest of this run, and
// a request could run before it.
static bool gChargerKeptDutyWaits = false;
static sunsaver::Journal gChargerKeptJournal;
static uint32_t gChargerKeptCheck = 0;
// What readChargerJournalFile() found.
static const uint8_t CHARGER_JOURNAL_READ = 0;    // the file's text
static const uint8_t CHARGER_JOURNAL_ABSENT = 1;  // no such file
static const uint8_t CHARGER_JOURNAL_UNREAD = 2;  // there, or maybe there, and it does not open or read
#define CHARGER_JOURNAL_READ_TRIES 3
#define CHARGER_JOURNAL_RETRY_PAUSE_MS 100UL
#endif
#define CHARGER_PROGRAM_REPORT_RETRY_MS (10UL * 60UL * 1000UL)  // after a result the Notecard did not take
// The result that waits to go out (SolarManager::chargerProgramming()), as this sketch has seen
// it. See sendDueChargerProgramReport().
static bool gChargerProgramReportSeen = false;          // it has been shown on the serial console
static uint32_t gChargerProgramReportId = 0;            // the request it answers
static uint32_t gChargerProgramReportAt = 0;            // the millis() it came about
static uint32_t gChargerProgramReportEpoch = 0;         // that moment as a time, once the clock has one
// The age of each result that waits without a time of its own, counted in every pass as a
// charger report's is (see ageChargerReport()): whole seconds, and the millis() they run to. The
// journal keeps two that may both wait, the result of a request and a look (sunsaver::Supervisor),
// and both are counted, the one that waits behind the other too: counted only once its turn
// came, its age would be one millis() difference, short by 49.7 days for each turn of millis()
// it waited. See ageChargerProgramResults().
struct ChargerResultAge {
  bool counted;        // a result is counted: the one of `requestId` that came about at `at`
  uint32_t requestId;  // 0 for the look
  uint32_t at;         // the supervisor's millis() of it (resultMillis(), lookMillis())
  uint32_t seconds;
  uint32_t agedMillis;
};
static ChargerResultAge gChargerResultAges[2];          // [0] the result of a request, [1] the look
static bool gChargerProgramReportTried = false;         // the Notecard did not take it at the last try
static unsigned long gChargerProgramReportTryMillis = 0;

// Battery voltage monitoring via Notecard (when wired directly to battery)
static BatteryData gBatteryData;
static unsigned long gLastBatteryPollMillis = 0;
static unsigned long gLastBatteryAlarmMillis = 0;
static BatteryAlertType gLastBatteryAlert = BATTERY_ALERT_NONE;
static float gLastBatteryAlertVoltage = 0.0f;

// Analog Vin voltage divider monitoring
static float gVinVoltage = 0.0f;          // Last reading from voltage divider (actual battery V)
static unsigned long gLastVinPollMillis = 0;

// Solar-Only (No Battery) runtime state
static bool gSolarOnlyStartupComplete = false;   // Has startup debounce/warmup passed?
static bool gSolarOnlySensorsReady = false;       // Is voltage high enough for sensors?
static bool gSolarOnlySunsetActive = false;       // Is sunset protocol in progress?
static unsigned long gSolarOnlySunsetStart = 0;   // When voltage decline was first detected
static float gSolarOnlyLastVin = 0.0f;            // Previous Vin reading for trend detection
static double gSolarOnlyLastReportEpoch = 0.0;    // Last daily report epoch (persisted to flash)
static uint32_t gSolarOnlyBootCount = 0;          // Boot counter (persisted to flash)
static bool gSolarOnlyBatteryFailed = false;      // Battery failure fallback active?
static uint8_t gSolarOnlyBatFailCount = 0;        // Consecutive critical battery readings
// Set true on the first boot after a firmware version change (OTA or USB update). Triggers an
// immediate confirmation telemetry sync so transmission can be verified without waiting for the
// next periodic/daily sync window.
static bool gFirmwareJustUpdated = false;
static unsigned long gSolarOnlyBatFailLastIncrMillis = 0; // When bat-fail count was last incremented
static bool gSolarOnlyStateSaved = false;         // Has state been saved during sunset?

// 24-hour decay period for battery failure counter (prevents long-term false accumulation)
#ifndef SOLAR_BAT_FAIL_DECAY_MS
#define SOLAR_BAT_FAIL_DECAY_MS (24UL * 60UL * 60UL * 1000UL)  // 24 hours
#endif

// Is solar-only behavior active (either configured or battery failure fallback)?
static bool isSolarOnlyActive() {
  return gConfig.solarOnlyConfig.enabled || gSolarOnlyBatteryFailed;
}

// Power conservation state machine
static PowerState gPowerState = POWER_STATE_NORMAL;
static PowerState gPreviousPowerState = POWER_STATE_NORMAL;
static float gEffectiveBatteryVoltage = 0.0f;  // Best voltage from either source
static const char *gEffectiveVoltageSource = nullptr;  // Fix 7: source of the last effective voltage ("mppt" | "vin-divider"); nullptr when none
static uint8_t gPowerStateDebounce = 0;        // Consecutive readings at proposed new state
static unsigned long gPowerStateChangeMillis = 0; // When the current power state was entered
static unsigned long gLastPowerStateLogMillis = 0; // Rate-limit power state log messages
static unsigned long gLastPowerStateTransitionLogMillis = 0; // Rate-limit transition log spam

// Health telemetry tracking
#ifdef TANKALARM_HEALTH_TELEMETRY_ENABLED
static unsigned long gLastHealthTelemetryMillis = 0;
static uint32_t gHeapMinFreeBytes = UINT32_MAX;  // Low-watermark tracker
static uint32_t gNotecardCommErrorCount = 0;      // Cumulative I2C/serial comm failures
static uint32_t gStorageWriteErrorCount = 0;      // Cumulative flash write failures
#endif

static Notecard notecard;
static char gDeviceUID[48] = {0};
static unsigned long gLastTelemetryMillis = 0;
static unsigned long gLastHeartbeatMillis = 0;
static unsigned long gLastConfigCheckMillis = 0;
static unsigned long gLastTimeSyncMillis = 0;  // when the clock was last set from the Notecard
static double gLastSyncedEpoch = 0.0;          // what it was set to, 0 while it never was
// The clock: the time at gClockMillis, moved on in whole seconds in every pass of loop()
// (keepClock()). Taken as one millis() difference from the last sync, it would lose 49.7 days
// once millis() came round with no sync in between: in 50 days of hibernation, which syncs
// nothing, or of a Notecard that has no time.
static double gClockEpoch = 0.0;
static unsigned long gClockMillis = 0;
static bool gTimeSyncDue = false;  // the clock was set 6 hours ago or more: see keepClock()
// Asking the Notecard again for its device UID: see loop() and lookUpDeviceUid().
#define DEVICE_UID_RETRY_MS (10UL * 60UL * 1000UL)
static unsigned long gDeviceUidAskedMillis = 0;
static bool gDeviceUidFromNotecard = false;  // the Notecard gave gDeviceUID at this start
static double gNextDailyReportEpoch = 0.0;

// DFU (Device Firmware Update) state tracking
static unsigned long gLastDfuCheckMillis = 0;
// Last forced daily DFU check while in a low-power state (LOW_POWER/CRITICAL_HIBERNATE).
// 0 = not yet run this boot; the first check fires after DAILY_DFU_BOOT_GRACE_MS.
static unsigned long gLastDailyDfuCheckMillis = 0;
static bool gDfuUpdateAvailable = false;
static char gDfuVersion[32] = {0};
static bool gDfuInProgress = false;

static bool gConfigDirty = false;
// BugFix v1.6.2 (I-11): Deferred ACK state — ACK is sent only after persistence succeeds.
static bool gPendingConfigAck = false;
static char gPendingConfigAckVersion[16] = {0};
static bool gPendingConfigAckSuccess = true;
static char gPendingConfigAckMessage[48] = "Config applied and persisted";
static unsigned long gPendingConfigAckRetryAt = 0;
static unsigned long gPendingConfigAckRetryDelayMs = 5000UL;
// The acknowledgement that waits answers a config that was set aside (answerRepeatedConfig()), not
// one that was applied: it keeps its message, and a failed save does not make it a failed one.
static bool gPendingConfigAckRepeated = false;
static bool gHardwareSummaryPrinted = false;

// Network failure handling
static unsigned long gLastSuccessfulNotecardComm = 0;
static unsigned long gLastSuccessfulNoteSend = 0;  // Last successful note.add (separate from card.wireless)
static uint8_t gNotecardFailureCount = 0;
static bool gNotecardAvailable = true;
#define NOTECARD_RETRY_INTERVAL 60000UL  // Retry after 60 seconds
#define NOTECARD_MODEM_STALL_MS (4UL * 60UL * 60UL * 1000UL)  // 4 hours without note send = modem stall

// Cellular signal strength cache (updated by checkNotecardHealth via card.wireless)
static int8_t gSignalBars = -1;     // 0-4 bars, -1 = unknown
static int16_t gSignalRssi = 0;     // RSSI in dBm
static int16_t gSignalRsrp = 0;     // RSRP in dBm (LTE reference signal power)
static int16_t gSignalRsrq = 0;     // RSRQ in dB  (LTE reference signal quality)
static char gSignalRat[8] = {0};    // Radio access technology (e.g., "lte", "catm")

// I2C bus error tracking (current loop / A0602)
// Non-static: extern-linked via TankAlarm_I2C.h shared functions
uint32_t gCurrentLoopI2cErrors = 0;
uint32_t gI2cBusRecoveryCount = 0;

// v2.0.47: A0602 managed-addressing state. Blueprint expansions are assigned a dynamic I2C
// address (from OPTA_CONTROLLER_FIRST_AVAILABLE_ADDRESS = 0x0B upward) when the controller
// runs its bootstrap; the legacy 0x64/0x0A probe missed those entirely. bootstrapA0602Managed()
// in setup() runs OptaController.begin()+update() ONCE to discover the real assigned address
// (and turn the A0602 status LED GREEN). gConfig.currentLoopI2cAddress is then steered at that
// address so the existing v2.0.46 framed-protocol read path talks to the right place. The
// controller is NOT polled after bootstrap (no OptaController.update() in the hot loop), so it
// never competes with the raw Blueprint frames for the shared I2C bus.
static int     gA0602DeviceIndex    = -1;     // -1 => bootstrap failed / no expansion
static uint8_t gA0602ManagedAddress = 0x00;   // assigned address (0x0B..) captured at boot
static bool    gOptaControllerReady = false;

// v2.0.46: A0602 current-loop diagnostics (daily-windowed; reset with gCurrentLoopI2cErrors).
// Make the shared-bus health observable in Notehub so a field A0602 fault is measurable, and
// so the per-op 400kHz window's effect on read latency (gLastClBurstMicros) can be confirmed.
enum ClFaultReason : uint8_t {
  CL_FAULT_NONE = 0,        // last A0602 read OK
  CL_FAULT_PWM_NACK = 1,    // PWM loop-power enable NACKed (reinstated v2.1.3 for PWM mode)
  CL_FAULT_CONFIG_NACK = 2, // channel config NACKed (DAC loop power or ext-power ADC)
  CL_FAULT_FUNC_WRONG = 3,  // RETIRED v2.1.0 (was: channel not in current-ADC mode; 0x40 GET unreliable)
  CL_FAULT_READ_FAIL = 4,   // every framed sample failed
  CL_FAULT_OVER_RANGE = 5,  // reading rejected as >21mA / 0xFFFF garbage
  CL_FAULT_UNDER_RANGE = 6  // reading valid but below 4-20mA live-zero threshold (loop open?)
};

// Fix 12 (v2.0.51): stable short strings for the current-loop fault enum, emitted in
// telemetry/daily/alarm payloads when a current-loop read fails. Server-side dashboards
// can show these directly (or map them to human-readable text), so a failed read can never
// be confused for a successful 0.0 PSI / 0.0 in reading.
static inline const char *clFaultReasonString(uint8_t reason) {
  switch (reason) {
    case CL_FAULT_NONE:        return "ok";
    case CL_FAULT_PWM_NACK:    return "pwm_nack";
    case CL_FAULT_CONFIG_NACK: return "config_nack";
    case CL_FAULT_FUNC_WRONG:  return "func_wrong";
    case CL_FAULT_READ_FAIL:   return "read_fail";
    case CL_FAULT_OVER_RANGE:  return "over_range";
    case CL_FAULT_UNDER_RANGE: return "under_range";
    default:                   return "unknown";
  }
}
uint32_t gCurrentLoopReadsOk = 0;            // valid A0602 reads this window
uint32_t gCurrentLoopOverRange = 0;          // reads rejected as over-range/garbage this window
uint8_t  gLastClFaultReason = CL_FAULT_NONE; // last A0602 fault code (see ClFaultReason)
uint32_t gLastClBurstMicros = 0;             // duration (us) of the last A0602 read burst

// Startup I2C scan results — persisted for first health telemetry report
static bool gStartupNotecardFound = false;
static bool gStartupCurrentLoopFound = false;
static uint8_t gStartupScanRetries = 0;
static uint8_t gStartupUnexpectedDevices = 0;
static bool gStartupScanReported = false;

static const size_t DAILY_NOTE_PAYLOAD_LIMIT = 960U;

// Relay control state
// MAX_RELAYS is defined in TankAlarm_Common.h
static bool gRelayState[MAX_RELAYS] = {false, false, false, false};
static unsigned long gLastRelayCheckMillis = 0;

// Per-relay runtime state (RelayRuntime struct defined in TankAlarm_Common.h)
static RelayRuntime gRelayRuntime[MAX_RELAYS] = {};

// Forward declarations for relay helper functions
// (Arduino auto-prototyping does not handle default parameters correctly)
static uint8_t findMonitorForRelay(uint8_t relayNum);
static void activateRelayForMonitor(uint8_t monitorIdx, uint8_t relayMask,
                                     RelaySource source, unsigned long now,
                                     uint32_t customDurationSec = 0);
static void deactivateRelayForMonitor(uint8_t monitorIdx, uint8_t relayMask);
static bool isMonitorRelayActive(uint8_t monitorIdx);
static uint8_t getMonitorActiveRelayMask(uint8_t monitorIdx);

// Clear button state for debouncing
static unsigned long gClearButtonLastPressTime = 0;
static bool gClearButtonLastState = false;
static bool gClearButtonInitialized = false;
#define CLEAR_BUTTON_DEBOUNCE_MS 50
#define CLEAR_BUTTON_MIN_PRESS_MS 500  // Require 500ms press to clear (prevent accidental triggers)

// On-board front-panel USER button (BTN_USER) — short-press triggers an
// immediate hub.sync so the operator can pull pending config/relay updates
// from Notehub without waiting for the next polling interval.
#ifdef BTN_USER
static bool gUserButtonInitialized = false;
static bool gUserButtonLastState = false;          // debounced pressed-state
static unsigned long gUserButtonChangeTime = 0;    // last raw transition
static unsigned long gUserButtonLastSyncTime = 0;  // last hub.sync trigger
#define USER_BUTTON_DEBOUNCE_MS 50
#define USER_BUTTON_SYNC_COOLDOWN_MS 30000UL  // throttle hub.sync to once per 30s
#endif

// Temporary continuous-mode "service window" — opened by USER button on
// solar/periodic clients so any inbound notes that arrive at Notehub during
// the window are delivered immediately. Auto-restores to periodic when expired.
static unsigned long gServiceWindowUntil = 0;     // 0 = inactive; else millis() expiry
static bool gServiceWindowActive = false;
#define SERVICE_WINDOW_DURATION_MS 1800000UL  // 30 minutes

// RPM sensor state for Hall effect pulse counting
// We track pulses per monitor that uses an RPM sensor
static unsigned long gRpmLastSampleMillis[MAX_MONITORS] = {0};
static float gRpmLastReading[MAX_MONITORS] = {0.0f};
static int gRpmLastPinState[MAX_MONITORS];  // Initialized dynamically in setup()
// For time-based detection: track time between pulses
static unsigned long gRpmLastPulseTime[MAX_MONITORS] = {0};
static unsigned long gRpmPulsePeriodMs[MAX_MONITORS] = {0};
// For accumulated mode: count pulses between telemetry reports
static volatile uint32_t gRpmAccumulatedPulses[MAX_MONITORS] = {0};
static unsigned long gRpmAccumulatedStartMillis[MAX_MONITORS] = {0};
static bool gRpmAccumulatedInitialized[MAX_MONITORS] = {false};
// An accumulated count gives no result once a charger programming run has held up one of its
// samples: the time it divides by then takes in the run, and its pulses do not
// (restartPulseCountsAfterChargerRun()).
static bool gRpmAccumulatedCutByRun[MAX_MONITORS] = {false};
// From a charger programming run that cut into a monitor's count until a count that started after
// the run measures something: the monitor reads as before the run, and that reading is not a new
// measurement (readPulseSensor()).
static bool gRpmReadingBeforeRun[MAX_MONITORS] = {false};
// While that mark holds, a count of the time between two pulses that started after the run saw no
// second one. The reading is still the one from before the run, but it is validated from here on,
// as such a count's reading is without a run (readPulseSensor()).
static bool gRpmTimedOutAfterRun[MAX_MONITORS] = {false};
// A count of the monitor has ended since boot, or since a config started its count again
// (resetPulseMonitor()). Until one has, the reading is a placeholder, not a measurement
// (readPulseSensor()).
static bool gPulseCountEnded[MAX_MONITORS] = {false};
// A reading of the monitor that is a measurement has been taken since boot, or since a config
// started its count again (resetPulseMonitor()). Until one has, what telemetry sent of it, if
// anything, was a placeholder that measured nothing, and the first measurement goes out whatever
// its change (sampleMonitors()).
static bool gPulseMeasured[MAX_MONITORS] = {false};

// Atomic access helpers for volatile pulse counter (protects against future interrupt use)
// On 32-bit ARM (Cortex-M7 in STM32H747XI), 32-bit aligned reads/writes are atomic,
// but we use interrupt guards for portability and read-modify-write safety
static inline uint32_t atomicReadAndResetPulses(uint8_t idx) {
  noInterrupts();
  uint32_t count = gRpmAccumulatedPulses[idx];
  gRpmAccumulatedPulses[idx] = 0;
  interrupts();
  return count;
}

static inline void atomicResetPulses(uint8_t idx) {
  noInterrupts();
  gRpmAccumulatedPulses[idx] = 0;
  interrupts();
}

static inline void atomicIncrementPulses(uint8_t idx) {
  noInterrupts();
  gRpmAccumulatedPulses[idx]++;
  interrupts();
}

static inline uint32_t atomicReadPulses(uint8_t idx) {
  noInterrupts();
  uint32_t count = gRpmAccumulatedPulses[idx];
  interrupts();
  return count;
}

// Default RPM sampling duration in milliseconds (60 seconds for 1 RPM minimum detection)
// To detect 0.1 RPM, use pulseAccumulatedMode=true with sampleSeconds >= 600
#ifndef RPM_SAMPLE_DURATION_MS
#define RPM_SAMPLE_DURATION_MS 60000
#endif

// Helper: Get recommended pulse sampling parameters based on expected rate
// This helps configure optimal sampling for the expected RPM/flow rate range
// Returns: pulseSampleDurationMs, pulseAccumulatedMode recommendations
struct PulseSamplingRecommendation {
  uint32_t sampleDurationMs;  // Recommended sample duration
  bool accumulatedMode;       // Whether to use accumulated mode
  const char *description;    // Human-readable description
};

// Serial log buffer structure for client
struct SerialLogEntry {
  double timestamp;
  char message[160];
};

struct ClientSerialLog {
  SerialLogEntry entries[CLIENT_SERIAL_BUFFER_SIZE];
  uint8_t writeIndex;
  uint8_t count;
};

static ClientSerialLog gSerialLog;
static unsigned long gLastSerialRequestCheckMillis = 0;
static unsigned long gLastLocationRequestCheckMillis = 0;
static unsigned long gLastTelemetryRequestCheckMillis = 0;
static unsigned long gLastTelemetryRequestHandledMillis = 0;  // throttle: ignore duplicate requests within cooldown

// Forward declarations
static PulseSamplingRecommendation getRecommendedPulseSampling(float expectedRate);
static inline bool detectPulseEdge(HallEffectSensorType hallType, int lastState, int currentState);
static void startPulseSample(uint8_t idx, const MonitorConfig &cfg);
static float getMonitorHeight(const MonitorConfig &cfg);
static void initializeStorage();
static void ensureConfigLoaded();
static void printConfigSummary();
static void createDefaultConfig(ClientConfig &cfg);
static bool loadConfigFromFlash(ClientConfig &cfg);
static void initMonitorDefaults(MonitorConfig &mon, uint8_t index);
static void parseMonitorFromJson(MonitorConfig &mon, JsonObjectConst t, uint8_t index);
static bool saveConfigToFlash(const ClientConfig &cfg);
static void printHardwareRequirements(const ClientConfig &cfg);
static bool i2cAck(uint8_t address);
static uint8_t resolveCurrentLoopI2cAddress(uint8_t preferredAddress);
static void initializeNotecard();
static void configureNotecardHubMode();
static void syncTimeFromNotecard();
static double currentEpoch();
static void scheduleNextDailyReport();
static void checkForFirmwareUpdate();
static void enableDfuMode();
static void pollForConfigUpdates();
static void applyConfigUpdate(const JsonDocument &doc);
static bool sendConfigAck(bool success, const char *message, const char *configVersion);
static void answerRepeatedConfig(const char *cv);
static bool sendOtaReportNote(const char *st, const char *targetV, const char *reason);
static void reportOtaOutcome();
static void persistConfigIfDirty();
static void retryPendingConfigAckIfDue();
static void sampleMonitors();
static float readDigitalSensor(const MonitorConfig &cfg, uint8_t idx);
static float readAnalogSensor(const MonitorConfig &cfg, uint8_t idx);
static float readCurrentLoopSensor(const MonitorConfig &cfg, uint8_t idx);
static void assessLoopClipping(const MonitorConfig &cfg, uint8_t idx, float milliamps, bool pwmMode);
static float readPulseSensor(const MonitorConfig &cfg, uint8_t idx);
static float readMonitorSensor(uint8_t idx);
static void resetPulseMonitor(uint8_t idx);
static bool pulseMonitorChanged(const MonitorConfig &was, const MonitorConfig &now);

// ============================================================================
// Non-blocking Pulse Sampler State Machine
// ============================================================================
// Instead of blocking the main loop with delay(1) for up to 60 seconds,
// the pulse sampler runs as a cooperative state machine. Each call to
// pollPulseSampler() does a short burst of work (up to PULSE_POLL_BURST_MS),
// then returns. When the configured sample duration has elapsed, the result
// is finalized and made available via readPulseSensorResult().
// Between sampling periods, readMonitorSensor() returns the last computed value.
// ============================================================================
#ifndef PULSE_POLL_BURST_MS
#define PULSE_POLL_BURST_MS 50  // Max ms per poll call (keeps loop responsive)
#endif

enum PulseSamplerState : uint8_t {
  PULSE_STATE_IDLE = 0,        // Not sampling, waiting for next sample request
  PULSE_STATE_SAMPLING = 1,    // Actively counting pulses/edges
  PULSE_STATE_COMPLETE = 2     // Sample complete, result ready
};

struct PulseSamplerContext {
  PulseSamplerState state;
  unsigned long sampleStartMs;
  uint32_t sampleDurationMs;
  bool useAccumulatedMode;
  bool useTimeBased;
  uint8_t pulsesPerRev;
  HallEffectSensorType hallType;
  int pin;
  // Pulse counting state
  uint32_t pulseCount;
  unsigned long lastPulseTimeMs;
  int lastPinState;
  // Time-based state
  unsigned long firstPulseTime;
  unsigned long secondPulseTime;
  bool firstPulseDetected;
  bool secondPulseDetected;
  // Result
  float resultRpm;
  bool resultReady;
  bool resultStandsIn;  // the result is the last reading, and measures nothing: a run cut into the
                        // count, or a count of the time between two pulses saw no second one
};

static PulseSamplerContext gPulseSampler[MAX_MONITORS];
static bool gPulseSamplerInitialized = false;

static void initPulseSamplers() {
  if (gPulseSamplerInitialized) return;
  memset(gPulseSampler, 0, sizeof(gPulseSampler));
  gPulseSamplerInitialized = true;
}

// Detect an edge based on hall effect sensor type
static inline bool detectPulseEdge(HallEffectSensorType hallType, int lastState, int currentState) {
  switch (hallType) {
    case HALL_EFFECT_UNIPOLAR:
    case HALL_EFFECT_ANALOG:
      return (lastState == HIGH && currentState == LOW);
    case HALL_EFFECT_BIPOLAR:
    case HALL_EFFECT_OMNIPOLAR:
      return (lastState != currentState);
    default:
      return (lastState == HIGH && currentState == LOW);
  }
}

// Start a new sampling period for a pulse sensor
static void startPulseSample(uint8_t idx, const MonitorConfig &cfg) {
  PulseSamplerContext &ctx = gPulseSampler[idx];

  int pin = (cfg.pulsePin >= 0 && cfg.pulsePin < 255) ? cfg.pulsePin :
            ((cfg.primaryPin >= 0 && cfg.primaryPin < 255) ? cfg.primaryPin : (2 + idx));
  pinMode(pin, INPUT_PULLUP);

  uint8_t pulsesPerRev = (cfg.pulsesPerUnit > 0) ? cfg.pulsesPerUnit : 1;

  // Determine sampling parameters
  uint32_t sampleDurationMs;
  bool useAccumulatedMode;

  if (cfg.pulseSampleDurationMs > 0) {
    sampleDurationMs = cfg.pulseSampleDurationMs;
    useAccumulatedMode = cfg.pulseAccumulatedMode;
  } else if (cfg.expectedPulseRate > 0.0f) {
    PulseSamplingRecommendation rec = getRecommendedPulseSampling(cfg.expectedPulseRate);
    sampleDurationMs = rec.sampleDurationMs;
    useAccumulatedMode = rec.accumulatedMode;
  } else {
    sampleDurationMs = RPM_SAMPLE_DURATION_MS;
    useAccumulatedMode = cfg.pulseAccumulatedMode;
  }

  ctx.state = PULSE_STATE_SAMPLING;
  ctx.sampleStartMs = millis();
  ctx.sampleDurationMs = sampleDurationMs;
  ctx.useAccumulatedMode = useAccumulatedMode;
  ctx.useTimeBased = (!useAccumulatedMode && cfg.hallEffectDetection == HALL_DETECT_TIME_BASED);
  ctx.pulsesPerRev = pulsesPerRev;
  ctx.hallType = cfg.hallEffectType;
  ctx.pin = pin;
  ctx.pulseCount = 0;
  ctx.lastPulseTimeMs = 0;
  ctx.lastPinState = digitalRead(pin);
  ctx.firstPulseTime = 0;
  ctx.secondPulseTime = 0;
  ctx.firstPulseDetected = false;
  ctx.secondPulseDetected = false;
  ctx.resultReady = false;
  ctx.resultStandsIn = false;

  // For accumulated mode, use the global accumulated counter
  if (useAccumulatedMode && !gRpmAccumulatedInitialized[idx]) {
    atomicResetPulses(idx);
    gRpmAccumulatedStartMillis[idx] = millis();
    gRpmLastPinState[idx] = ctx.lastPinState;
    gRpmAccumulatedInitialized[idx] = true;
    gRpmAccumulatedCutByRun[idx] = false;  // a count that starts now has no run's time in it
  }
}

// Poll the pulse sampler for a short burst. Returns true when the sample is complete.
static bool pollPulseSampler(uint8_t idx) {
  PulseSamplerContext &ctx = gPulseSampler[idx];
  if (ctx.state != PULSE_STATE_SAMPLING) return (ctx.state == PULSE_STATE_COMPLETE);

  const unsigned long DEBOUNCE_MS = 2;
  const float MS_PER_MINUTE = 60000.0f;
  unsigned long now = millis();
  unsigned long elapsed = now - ctx.sampleStartMs;

  // --- ACCUMULATED MODE ---
  if (ctx.useAccumulatedMode) {
    // Short burst to catch pulses (up to PULSE_POLL_BURST_MS)
    unsigned long burstStart = millis();
    int lastState = gRpmLastPinState[idx];
    unsigned long lastPulseTime = ctx.lastPulseTimeMs;

    while ((millis() - burstStart) < PULSE_POLL_BURST_MS) {
      int currentState = digitalRead(ctx.pin);
      if (detectPulseEdge(ctx.hallType, lastState, currentState)) {
        unsigned long pt = millis();
        if (pt - lastPulseTime >= DEBOUNCE_MS) {
          atomicIncrementPulses(idx);
          lastPulseTime = pt;
        }
      }
      lastState = currentState;
    }
    gRpmLastPinState[idx] = lastState;
    ctx.lastPulseTimeMs = lastPulseTime;

    // Accumulated mode: finalize when the telemetry sample interval has elapsed
    // (the caller drives this via sampleDurationMs, typically == sampleSeconds * 1000)
    unsigned long accumElapsed = now - gRpmAccumulatedStartMillis[idx];
    if (accumElapsed >= ctx.sampleDurationMs || (accumElapsed > 1000 && elapsed >= ctx.sampleDurationMs)) {
      uint32_t pulseCount = atomicReadAndResetPulses(idx);
      if (gRpmAccumulatedCutByRun[idx]) {
        // A charger programming run held up a sample of this count: the last reading stands, and
        // the next count starts now, as after any result.
        ctx.resultRpm = gRpmLastReading[idx];
        ctx.resultStandsIn = true;
        gRpmAccumulatedCutByRun[idx] = false;
      } else if (accumElapsed > 1000 && pulseCount > 0) {
        ctx.resultRpm = ((float)pulseCount * MS_PER_MINUTE) /
                        ((float)accumElapsed * (float)ctx.pulsesPerRev);
      } else {
        ctx.resultRpm = 0.0f;
      }
      gRpmAccumulatedStartMillis[idx] = now;
      ctx.resultReady = true;
      ctx.state = PULSE_STATE_COMPLETE;
      return true;
    }
    return false;
  }

  // Check if sample duration has elapsed (for non-accumulated modes)
  bool timeUp = (elapsed >= ctx.sampleDurationMs);

  // --- TIME-BASED MODE ---
  if (ctx.useTimeBased) {
    if (!ctx.secondPulseDetected) {
      unsigned long burstStart = millis();
      int lastState = ctx.lastPinState;

      while ((millis() - burstStart) < PULSE_POLL_BURST_MS && !ctx.secondPulseDetected) {
        int currentState = digitalRead(ctx.pin);
        if (detectPulseEdge(ctx.hallType, lastState, currentState)) {
          unsigned long pt = millis();
          if (pt - ctx.lastPulseTimeMs >= DEBOUNCE_MS) {
            ctx.lastPulseTimeMs = pt;
            if (!ctx.firstPulseDetected) {
              ctx.firstPulseTime = pt;
              ctx.firstPulseDetected = true;
            } else {
              ctx.secondPulseTime = pt;
              ctx.secondPulseDetected = true;
            }
          }
        }
        lastState = currentState;
      }
      ctx.lastPinState = lastState;
    }

    // Early exit if we got both pulses, or time is up. Without a period the last reading stands
    // in for a result: it measures nothing (resultStandsIn), which readPulseSensor() heeds after a
    // charger programming run.
    if (ctx.secondPulseDetected || timeUp) {
      if (ctx.secondPulseDetected) {
        unsigned long period = ctx.secondPulseTime - ctx.firstPulseTime;
        if (period > 0) {
          ctx.resultRpm = MS_PER_MINUTE / ((float)period * (float)ctx.pulsesPerRev);
        } else {
          ctx.resultRpm = gRpmLastReading[idx];
          ctx.resultStandsIn = true;
        }
      } else {
        ctx.resultRpm = gRpmLastReading[idx]; // Keep last reading
        ctx.resultStandsIn = true;
      }
      ctx.resultReady = true;
      ctx.state = PULSE_STATE_COMPLETE;
      return true;
    }
    return false;
  }

  // --- PULSE COUNTING MODE ---
  {
    unsigned long burstStart = millis();
    int lastState = ctx.lastPinState;

    while ((millis() - burstStart) < PULSE_POLL_BURST_MS) {
      int currentState = digitalRead(ctx.pin);
      if (detectPulseEdge(ctx.hallType, lastState, currentState)) {
        unsigned long pt = millis();
        if (pt - ctx.lastPulseTimeMs >= DEBOUNCE_MS) {
          ctx.pulseCount++;
          ctx.lastPulseTimeMs = pt;
        }
      }
      lastState = currentState;
    }
    ctx.lastPinState = lastState;

    if (timeUp) {
      ctx.resultRpm = ((float)ctx.pulseCount * MS_PER_MINUTE) /
                      ((float)ctx.sampleDurationMs * (float)ctx.pulsesPerRev);
      ctx.resultReady = true;
      ctx.state = PULSE_STATE_COMPLETE;
      return true;
    }
    return false;
  }
}

// Read the pulse sensor result for a given index.
// If a sample is still in progress, returns the last known reading.
// If a sample just completed, returns the new result and resets state.
static float readPulseSensorResult(uint8_t idx) {
  PulseSamplerContext &ctx = gPulseSampler[idx];
  if (ctx.resultReady) {
    float rpm = ctx.resultRpm;
    gRpmLastReading[idx] = rpm;
    ctx.state = PULSE_STATE_IDLE;
    ctx.resultReady = false;
    return rpm;
  }
  return gRpmLastReading[idx];
}

// A monitor's pulse count as at boot: no count under way, no last reading, no accumulated pulses,
// no mark of a charger programming run, and no count ended, so that its readings are
// placeholders until one has (readPulseSensor()), and none measured, so that the first
// measurement goes out (sampleMonitors()). The slot's value and its time go too, as at boot: a
// placeholder is sent with them (sampleMonitors() keeps the value of a reading that stands in),
// and the new monitor has measured neither. For a slot that a config empties, fills, or gives
// another sensor or other pulse settings (applyConfigUpdate(), pulseMonitorChanged()): what the
// slot keeps is the old monitor's. A count under way would go on with the old pin and settings,
// a count of the time between two pulses that sees no second one gives the last reading again,
// the mark of a run that cut into the old monitor's count would keep every reading of the new
// one marked reused until a count of it measures something, and the placeholders would send the
// old monitor's value and time under the new one's number. A sensor that gives no pulses would
// never get there: with stuck detection off, its alarms would never be judged.
static void resetPulseMonitor(uint8_t idx) {
  if (idx >= MAX_MONITORS) {
    return;
  }
  memset(&gPulseSampler[idx], 0, sizeof(gPulseSampler[idx]));  // PULSE_STATE_IDLE: the next sample starts a count
  gRpmLastReading[idx] = 0.0f;
  atomicResetPulses(idx);
  gRpmAccumulatedStartMillis[idx] = millis();
  gRpmAccumulatedInitialized[idx] = false;
  gRpmAccumulatedCutByRun[idx] = false;
  gRpmReadingBeforeRun[idx] = false;
  gRpmTimedOutAfterRun[idx] = false;
  gPulseCountEnded[idx] = false;
  gPulseMeasured[idx] = false;
  gMonitorState[idx].currentValue = 0.0f;
  gMonitorState[idx].lastReadingEpoch = 0.0;
}

// Whether the monitor a config puts in a slot is another sensor than the one it held (another
// interface or number), or one counted another way (startPulseSample() takes all of these).
static bool pulseMonitorChanged(const MonitorConfig &was, const MonitorConfig &now) {
  return was.sensorInterface != now.sensorInterface || was.sensorIndex != now.sensorIndex ||
         was.pulsePin != now.pulsePin || was.primaryPin != now.primaryPin || was.pulsesPerUnit != now.pulsesPerUnit ||
         was.hallEffectType != now.hallEffectType || was.hallEffectDetection != now.hallEffectDetection ||
         was.pulseSampleDurationMs != now.pulseSampleDurationMs || was.pulseAccumulatedMode != now.pulseAccumulatedMode ||
         was.expectedPulseRate != now.expectedPulseRate;
}
static void evaluateAlarms(uint8_t idx);
static void sendTelemetry(uint8_t idx, const char *reason, bool syncNow);
static float getEffectiveBatteryVoltage();
static void sendRegistration(const char *reason);
static void sendAlarm(uint8_t idx, const char *alarmType, float inches);
static void publishAlarmNote(uint8_t idx, const char *alarmType, float inches);
static void notifyAlarmEdge(uint8_t idx, const char *alarmType, float inches, bool isRetry);
static void retryPendingAlarm(uint8_t idx, uint8_t pendingAtEntry, bool highInAlarm, bool lowInAlarm);
static uint8_t alarmPendingCodeFor(const char *alarmType);
static const char *alarmPendingName(uint8_t code);
static bool digitalAlarmCondition(const MonitorConfig &cfg, float value, bool &triggerOnActivated);
static bool alarmTriggersRelay(const MonitorConfig &cfg, const char *alarmType);
static void queueLatchedAlarmReassertion(uint8_t idx, float reading);
static bool checkAlarmRateLimit(uint8_t idx, const char *alarmType);
static void sendDailyReport();
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow);
static bool publishNoteToNotecard(const char *fileName, JsonDocument &doc, bool syncNow);
static bool sendNote(const char *fileName, JsonDocument &doc, bool syncNow, bool mayBuffer);
static bool bufferNoteForRetry(const char *fileName, const char *payload, bool syncNow);
static void flushBufferedNotes();
static void pruneNoteBufferIfNeeded();
static void trimTelemetryOutbox();
static void ensureTimeSync();
static void updateDailyScheduleIfNeeded();
static bool checkNotecardHealth();
static bool appendDailyMonitor(JsonDocument &doc, JsonArray &array, uint8_t monitorIndex, size_t payloadLimit);
static void pollForRelayCommands();
static void processRelayCommand(const JsonDocument &doc);
static void setRelayState(uint8_t relayNum, bool state);
static void initializeRelays();
static void triggerRemoteRelays(const char *targetClient, uint8_t relayMask, bool activate);
static int getRelayPin(uint8_t relayIndex);
static float readVinDividerVoltage();
static void checkRelayMomentaryTimeout(unsigned long now);
static const char *relayTimeUp(uint8_t r, unsigned long now);
static void switchOffRelaysTimeUp();
static bool relayTimeRunsOutDuringChargerRun();
static bool fetchNotecardLocation(float &latitude, float &longitude);
static void resetRelayForMonitor(uint8_t idx);
static void initializeClearButton();
static void checkClearButton(unsigned long now);
static void initializeUserButton();
static void checkUserButton(unsigned long now);
static void openServiceWindow(unsigned long now);
static void checkServiceWindowExpiry(unsigned long now);
static void clearAllRelayAlarms();
static void addSerialLog(const char *message);
static void pollForSerialRequests();
static void pollForLocationRequests();
static void pollForSyncRequests();
static void pollForTelemetryRequests();
static void sendSerialLogs();
static void sendSerialAck(const char *status);
static void evaluateUnload(uint8_t idx);
static void sendUnloadEvent(uint8_t idx, float peakInches, float currentValue, double peakEpoch);
static void sendSolarAlarm(SolarAlertType alertType);
static void logSolarHardwareTestHeartbeat(unsigned long now);
static void logSolarPollSnapshot(unsigned long now, SolarAlertType alertType);
static bool appendSolarDataToDaily(JsonDocument &doc);
static void requestChargerCheck();
static bool chargerCheckHeldBack();
static void serviceChargerCheck(unsigned long now, bool lineFree);
static void finishChargerCheck(unsigned long now);
static void ageChargerReport();
static bool deviceUidKnown();
static bool lookUpDeviceUid();
static void keepClock();
static uint8_t configuredPackVolts();
static uint8_t chargerCheckChemistry();
static void sendDueChargerReport(unsigned long now);
static void loadChargerReportOrder();
static void numberChargerReport();
static void startChargerReportChain();
static bool randomChargerReportChain(uint32_t *chain);
static bool keepChargerReportOrder(uint32_t chain, uint32_t number);
static sunsaver::Journal loadChargerJournal();
static bool saveChargerJournal(const sunsaver::Journal &journal);
#if defined(POSIX_FILE_IO_AVAILABLE)
static uint8_t readChargerJournalFile(const char *path, char *buf, size_t size);
static bool keepUnreadChargerJournal(const char *path);
static sunsaver::Journal takeKeptChargerJournal(sunsaver::Journal journal, bool absent);
static uint32_t keptChargerJournalCheck(const char *text);
static void removeKeptChargerJournal();
static void takeKeptChargerDuty();
#endif
static void keepChargerLookAfterLostFiles();
static void handleChargerProgramRequest(JsonObjectConst program);
static void takeChargerProgramRequest(JsonObjectConst program, uint32_t requestId);
static void withdrawUnsuitedChargerProgram();
static void withdrawChargerProgramForOtherCharger(uint8_t before);
static void bindChargerDutyBeforeOtherCharger(uint8_t before, bool wasOn);
static unsigned long sampleIntervalMs();
static bool chargerRunWouldHoldSample();
static void restartPulseCountsAfterChargerRun();
static void takeSampleDueAfterChargerRun();
static bool serviceChargerProgramming(unsigned long now, bool allowed);
static void sendDueChargerProgramReport(unsigned long now);
static void recoverI2CBus();
static void logI2CRecoveryEvent(I2CRecoveryTrigger trigger);
// Battery voltage monitoring (sourced from SunSaver MPPT or Vin divider via
// getEffectiveBatteryVoltage(); Fix 11: Notecard card.voltage is never used).
static bool pollBatteryVoltage(BatteryData &data, const BatteryConfig &cfg);
static void checkBatteryAlerts(const BatteryData &data, const BatteryConfig &cfg);
static void sendBatteryAlarm(BatteryAlertType alertType, float voltage);
static bool appendBatteryDataToDaily(JsonDocument &doc);
// Power conservation
static void updatePowerState();
static void sendPowerStateChange(PowerState oldState, PowerState newState, float voltage);
static const char* getPowerStateDescription(PowerState state);
static unsigned long getPowerStateSleepMs(PowerState state);
// Solar-only (no battery) mode
static void loadSolarStateFromFlash();
static void saveSolarStateToFlash();
// Firmware-update detection: compares persisted build seq to FIRMWARE_BUILD_SEQ at boot
static void checkFirmwareUpdateMarker();
static void performStartupDebounce();
static void checkSolarOnlySunsetProtocol(unsigned long now);
static bool isSensorVoltageGateOpen();
// Diagnostics
static uint32_t freeRam();
static void safeSleep(unsigned long ms);
#ifdef TANKALARM_HEALTH_TELEMETRY_ENABLED
static void sendHealthTelemetry();
#endif

static bool i2cAck(uint8_t address) {
  if (address < 0x08 || address > 0x77) {
    return false;
  }
  Wire.beginTransmission(address);
  return (Wire.endTransmission() == 0);
}

static uint8_t resolveCurrentLoopI2cAddress(uint8_t preferredAddress) {
  const uint8_t fallbackAddress = CURRENT_LOOP_I2C_ADDRESS;
  const uint8_t candidates[] = {
    preferredAddress,
    fallbackAddress,
    CURRENT_LOOP_I2C_ALT_ADDRESS_1,
    CURRENT_LOOP_I2C_ALT_ADDRESS_2
  };

  for (uint8_t idx = 0; idx < (uint8_t)(sizeof(candidates) / sizeof(candidates[0])); ++idx) {
    uint8_t candidate = candidates[idx];
    if (candidate < 0x08 || candidate > 0x77 || candidate == NOTECARD_I2C_ADDRESS) {
      continue;
    }

    bool duplicate = false;
    for (uint8_t prev = 0; prev < idx; ++prev) {
      if (candidates[prev] == candidate) {
        duplicate = true;
        break;
      }
    }
    if (duplicate) {
      continue;
    }

    if (i2cAck(candidate)) {
      return candidate;
    }
  }

  if (preferredAddress >= 0x08 && preferredAddress <= 0x77 && preferredAddress != NOTECARD_I2C_ADDRESS) {
    return preferredAddress;
  }
  return fallbackAddress;
}

// v2.0.47: Run the official Arduino_Opta_Blueprint controller bootstrap ONCE to discover
// the A0602's assigned I2C address (Blueprint assigns from OPTA_CONTROLLER_FIRST_AVAILABLE_ADDRESS
// = 0x0B upward). This replaces blind probing of the legacy 0x64 / 0x0A defaults that the field
// A0602 was never at -- the root cause of the "stuck ~18 mA" symptom: every Blueprint frame
// was silently NACKed at the wrong address so the read path returned stale/garbage bytes.
//
// Side effects of OptaController::begin():
//  - Calls Wire.begin() (idempotent) and Wire.setClock(400000). We restore 100 kHz before
//    returning so the next Notecard transaction sees the documented-stable bus speed.
//  - Emits OPTA_CONTROLLER_RESET to every expansion and re-runs address assignment. This is
//    expensive; MUST NOT be called outside setup(). After bootstrap we do NOT call
//    OptaController.update() in the hot loop, so the controller never races the v2.0.46
//    raw framed read path for the shared bus.
//
// Returns true if an EXPANSION_OPTA_ANALOG was discovered (LED turns GREEN on the module).
// On false the caller should fall back to legacy probing -- callable raw frames at the legacy
// addresses still work if the module was previously addressed.
static bool bootstrapA0602Managed() {
  OptaController.begin();
  OptaController.update();
  delay(20);
  OptaController.update();

  int n = OptaController.getExpansionNum();
  for (int i = 0; i < n; ++i) {
    if (OptaController.getExpansionType(i) == EXPANSION_OPTA_ANALOG) {
      gA0602DeviceIndex    = i;
      gA0602ManagedAddress = OptaController.getExpansionI2Caddress(i);
      break;
    }
  }
  gOptaControllerReady = (gA0602DeviceIndex >= 0);

  // Restore the Notecard-safe I2C clock (OptaController forced 400 kHz). Mirrors the
  // v2.0.46 per-op clock-window discipline used inside the raw read path.
  Wire.setClock(I2C_NORMAL_CLOCK_HZ);
  return gOptaControllerReady;
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 2000) {
    delay(10);
  }

  Serial.println();
  Serial.print(F("Tank Alarm Client 112025 v"));
  Serial.print(F(FIRMWARE_VERSION));
  Serial.print(F(" ("));
  Serial.print(F(FIRMWARE_BUILD_DATE));
  Serial.println(F(")"));

#if defined(TANKALARM_DFU_MCUBOOT)
  Serial.println(F("  OTA: MCUboot ENABLED"));
#else
  Serial.println(F("  OTA: MCUboot DISABLED (no -DTANKALARM_DFU_MCUBOOT)"));
#endif

#if defined(TANKALARM_DFU_MCUBOOT)
  // Confirm this image unconditionally as early as possible so MCUboot does not
  // roll back even when QSPI storage or Notecard are unavailable (e.g. right
  // after a USB flash that erased the QSPI MBR). The loop() gate below provides
  // a belt-and-suspenders second confirmation once peripherals are fully up.
  MCUboot::confirmSketch();
  Serial.println(F("MCUboot: sketch confirmed (early, unconditional)"));
#endif

  // Initialize serial log buffer
  memset(&gSerialLog, 0, sizeof(ClientSerialLog));

  // Set analog resolution to 12-bit to match the /4095.0f divisor used in readMonitorSensor
  analogReadResolution(12);

  initializeStorage();
  ensureConfigLoaded();
  loadChargerReportOrder();
  printConfigSummary();

#if defined(SOLAR_HW_TEST_SERIAL) && defined(SOLAR_HW_TEST_FORCE_SOLAR_CONFIG)
  // Test override so RS-485 bring-up can be exercised without editing flash JSON.
  gConfig.solarCharger.enabled = true;
  gConfig.solarCharger.modbusSlaveId = 1;
  gConfig.solarCharger.modbusBaudRate = 9600;
  gConfig.solarCharger.modbusTimeoutMs = 500;
  gConfig.solarCharger.pollIntervalSec = 10;
  gConfig.solarCharger.alertOnCommFailure = true;
  Serial.println(F("Solar HW test: forced solarCharger config enabled"));
#endif

  printHardwareRequirements(gConfig);

  Wire.begin();
  Wire.setTimeout(I2C_WIRE_TIMEOUT_MS);  // Guard against indefinite blocking on bus hang

  // v2.0.47: A0602 managed bootstrap -- one-shot Blueprint controller handshake to discover
  // the real assigned I2C address (0x0B+) and turn the A0602 status LED GREEN. Restores the
  // 100 kHz Notecard-safe clock before returning. Must run after Wire.begin() and BEFORE the
  // bus scan + Notecard init below so the rest of setup() addresses the A0602 correctly.
  bool a0602Managed = bootstrapA0602Managed();
  if (a0602Managed) {
    Serial.print(F("A0602: managed at 0x"));
    if (gA0602ManagedAddress < 0x10) Serial.print('0');
    Serial.print(gA0602ManagedAddress, HEX);
    Serial.print(F(" (device index "));
    Serial.print(gA0602DeviceIndex);
    Serial.println(F(")"));
    // Steer the v2.0.46 raw framed read path at the actually-assigned address rather than
    // the legacy 0x64 / 0x0A defaults the field A0602 was never at.
    gConfig.currentLoopI2cAddress = gA0602ManagedAddress;
  } else {
    Serial.println(F("A0602: managed bootstrap FAILED -- falling back to legacy address probe"));
  }

  uint8_t configuredCurrentLoopAddr = gConfig.currentLoopI2cAddress;
  if (configuredCurrentLoopAddr < 0x08 || configuredCurrentLoopAddr > 0x77 || configuredCurrentLoopAddr == NOTECARD_I2C_ADDRESS) {
    configuredCurrentLoopAddr = CURRENT_LOOP_I2C_ADDRESS;
  }
  uint8_t resolvedCurrentLoopAddr = resolveCurrentLoopI2cAddress(configuredCurrentLoopAddr);
  if (resolvedCurrentLoopAddr != configuredCurrentLoopAddr) {
    Serial.print(F("I2C: current loop address override 0x"));
    if (configuredCurrentLoopAddr < 0x10) Serial.print('0');
    Serial.print(configuredCurrentLoopAddr, HEX);
    Serial.print(F(" -> 0x"));
    if (resolvedCurrentLoopAddr < 0x10) Serial.print('0');
    Serial.println(resolvedCurrentLoopAddr, HEX);
  }
  gConfig.currentLoopI2cAddress = resolvedCurrentLoopAddr;

  // ---- I2C bus scan: verify expected devices are present ----
  {
    const uint8_t expectedAddrs[] = { NOTECARD_I2C_ADDRESS, resolvedCurrentLoopAddr };
    const char *expectedNames[] = { "Notecard", "A0602 Current Loop" };
    I2CScanResult scanResult = tankalarm_scanI2CBus(expectedAddrs, expectedNames, 2);

    // Persist results for first health telemetry report (3.2.5)
    gStartupScanRetries = scanResult.retryCount;
    gStartupUnexpectedDevices = scanResult.unexpectedCount;

    // Determine per-device status via quick probes
    Wire.beginTransmission(NOTECARD_I2C_ADDRESS);
    gStartupNotecardFound = (Wire.endTransmission() == 0);
    Wire.beginTransmission(resolvedCurrentLoopAddr);
    gStartupCurrentLoopFound = (Wire.endTransmission() == 0);
  }

  initializeNotecard();
#if defined(TANKALARM_DFU_MCUBOOT)
  tankalarm_otaSelfCheck();   // print OTA partition readiness for diagnostics
  tankalarm_resolvePendingOta(notecard);
#endif
  ensureTimeSync();
  scheduleNextDailyReport();

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  // Initialize watchdog timer
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS Watchdog
    uint32_t timeoutMs = WATCHDOG_TIMEOUT_SECONDS * 1000;
    if (mbedWatchdog.start(timeoutMs)) {
      Serial.print(F("Mbed Watchdog enabled: "));
      Serial.print(WATCHDOG_TIMEOUT_SECONDS);
      Serial.println(F(" seconds"));
    } else {
      Serial.println(F("Warning: Watchdog initialization failed"));
    }
  #else
    // STM32duino Watchdog
    IWatchdog.begin(WATCHDOG_TIMEOUT_SECONDS * 1000000UL);
    Serial.print(F("Watchdog timer enabled: "));
    Serial.print(WATCHDOG_TIMEOUT_SECONDS);
    Serial.println(F(" seconds"));
  #endif
#else
  Serial.println(F("Warning: Watchdog timer not available on this platform"));
#endif

  // Initialize RPM sensor state arrays dynamically
  for (uint8_t i = 0; i < MAX_MONITORS; ++i) {
    // Read actual pin state if RPM pin is configured, to avoid phantom edge detection
    int rpmPin = (i < gConfig.monitorCount) ? gConfig.monitors[i].pulsePin : -1;
    if (rpmPin >= 0) {
      pinMode(rpmPin, INPUT_PULLUP);
      gRpmLastPinState[i] = digitalRead(rpmPin);
    } else {
      gRpmLastPinState[i] = HIGH;
    }
    gRpmLastSampleMillis[i] = 0;
    gRpmLastReading[i] = 0.0f;
    gRpmLastPulseTime[i] = 0;
    gRpmPulsePeriodMs[i] = 0;
  }

  // Explicitly initialize relay runtime state
  for (uint8_t i = 0; i < MAX_RELAYS; ++i) {
    gRelayRuntime[i] = {};
  }

  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    gMonitorState[i].currentValue = 0.0f;
    gMonitorState[i].currentSensorMa = 0.0f;
    gMonitorState[i].currentSensorVoltage = 0.0f;
    gMonitorState[i].lastReadingEpoch = 0.0;
    gMonitorState[i].sampleReused = false;
    gMonitorState[i].sampleBeforeRun = false;
    gMonitorState[i].sampleStandsIn = false;
    gMonitorState[i].lastReportedValue = -9999.0f;
    gMonitorState[i].lastDailySentValue = -9999.0f;
    gMonitorState[i].highAlarmLatched = false;
    gMonitorState[i].lowAlarmLatched = false;
    gMonitorState[i].pendingAlarm = ALARM_PENDING_NONE;
    gMonitorState[i].lastSampleMillis = 0;
    gMonitorState[i].lastAlarmSendMillis = 0;
    gMonitorState[i].highAlarmDebounceCount = 0;
    gMonitorState[i].lowAlarmDebounceCount = 0;
    gMonitorState[i].highClearDebounceCount = 0;
    gMonitorState[i].lowClearDebounceCount = 0;
    gMonitorState[i].lastValidReading = 0.0f;
    gMonitorState[i].hasLastValidReading = false;
    gMonitorState[i].consecutiveFailures = 0;
    gMonitorState[i].stuckReadingCount = 0;
    gMonitorState[i].sensorFailed = false;
    gMonitorState[i].recoveryCount = 0;
    gMonitorState[i].alarmCount = 0;
    // BugFix v1.6.2 (M-13): Initialize last-alarm timestamps so the first alarm
    // after boot is NOT suppressed by the per-type minimum-interval check.
    // C-T01: stamp each one interval + 1 ms in the past. The subtraction wraps when millis()
    // is small and checkAlarmRateLimit tests (now - last) < interval modulo 2^32, so the first
    // alarm of each type passes at any uptime. The previous clamp to 0 suppressed high/low/
    // fault notes for the first 300 s of uptime (F-05/M-12a).
    {
      const unsigned long expired = millis() - (MIN_ALARM_INTERVAL_SECONDS * 1000UL + 1UL);
      gMonitorState[i].lastHighAlarmMillis = expired;
      gMonitorState[i].lastLowAlarmMillis = expired;
      gMonitorState[i].lastClearAlarmMillis = expired;
      gMonitorState[i].lastSensorFaultMillis = expired;
    }
    // Initialize unload tracking state
    gMonitorState[i].unloadPeakInches = 0.0f;
    gMonitorState[i].unloadPeakSensorMa = 0.0f;
    gMonitorState[i].unloadPeakEpoch = 0.0;
    gMonitorState[i].unloadTracking = false;
    for (uint8_t j = 0; j < MAX_ALARMS_PER_HOUR; ++j) {
      gMonitorState[i].alarmTimestamps[j] = 0;
    }
  }

  initializeRelays();
  initializeClearButton();
  initializeUserButton();
  
  // Initialize solar/battery charger monitoring (SunSaver MPPT via RS-485)
  gSolarManager.setPackVolts(configuredPackVolts());  // both kept across begin() and end()
  gSolarManager.setPackChemistry(chargerCheckChemistry());
  if (gConfig.solarCharger.enabled) {
    if (gSolarManager.begin(gConfig.solarCharger)) {
      if (gSolarManager.isCommunicationOk()) {
        Serial.println(F("Solar charger monitoring enabled"));
        addSerialLog("Solar charger monitoring initialized");
      } else {
        Serial.println(F("Solar charger transport initialized, initial Modbus read failed"));
        addSerialLog("Solar charger initial Modbus read failed");
      }
    } else {
      Serial.println(F("Warning: Solar charger initialization failed"));
      addSerialLog("Solar charger init failed");
    }
  } else {
    // No poll runs. The link's settings are kept all the same: a look at the charger that a run
    // cut short left owed is made on them (see SolarManager::serviceChargerProgramming()).
    gSolarManager.setConfig(gConfig.solarCharger);
  }

  // Charger programming: whether a run that a restart of this client cut short left the charger
  // owed a look. A request is run only once a poll in loop() has worked. The look goes to the
  // charger that run talked to, and needs no poll when none speaks for that charger.
  // A journal that lacks requests the config file says were answered (gChargerAnsweredKept) is
  // older than the last config this client saved: flash did not take the journal after them.
  // They count as answered, whether or not their results reached the server.
  sunsaver::Journal chargerJournal = loadChargerJournal();
  if (chargerJournal.answeredId < gChargerAnsweredKept) {
    char line[128];
    snprintf(line, sizeof(line), "Charger programming: the journal lacks the requests answered up to %lu, which count as answered",
             (unsigned long)gChargerAnsweredKept);
    Serial.println(line);
    addSerialLog(line);
    chargerJournal.answeredId = gChargerAnsweredKept;
  }
  gSolarManager.beginChargerProgramming(chargerJournal, saveChargerJournal);
  // A run holds loop() for as long as it takes (SolarManager::serviceChargerProgramming()), and a
  // relay's time does not wait for it. No run starts while one would run out before the run
  // returns (relayTimeRunsOutDuringChargerRun()); the hook is the second line.
  gSolarManager.setChargerRunHook(switchOffRelaysTimeUp);

  // Initialize battery voltage monitoring
  // Fix 11: source is auto-picked by getEffectiveBatteryVoltage() (SunSaver MPPT preferred,
  // analog Vin divider as fallback, or nothing). No Notecard I/O and no platform compile
  // guard required — the previous Fix 10 Opta gate is no longer needed here because
  // pollBatteryVoltage() never touches the Notecard.
  if (gConfig.batteryMonitor.enabled) {
    Serial.println(F("Battery voltage monitoring enabled (source: MPPT/Vin auto-select)"));
    addSerialLog("Battery voltage monitoring initialized");
    // Initialize battery data structure
    memset(&gBatteryData, 0, sizeof(BatteryData));
    // Do initial poll
    pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor);
  }

  // Initialize analog Vin voltage divider monitoring
  if (gConfig.vinMonitor.enabled) {
    float ratio = vinDividerRatio(&gConfig.vinMonitor);
    float maxV = vinMaxReadableVoltage(&gConfig.vinMonitor);
    Serial.print(F("Vin monitor enabled: pin=A"));
    Serial.print(gConfig.vinMonitor.analogPin);
    Serial.print(F(" R1="));
    Serial.print(gConfig.vinMonitor.r1Kohm, 1);
    Serial.print(F("k R2="));
    Serial.print(gConfig.vinMonitor.r2Kohm, 1);
    Serial.print(F("k ratio="));
    Serial.print(ratio, 4);
    Serial.print(F(" maxV="));
    Serial.println(maxV, 1);
    addSerialLog("Vin voltage divider monitoring initialized");
    // Do initial read
    gVinVoltage = readVinDividerVoltage();
  }

  // Solar-Only (No Battery) mode initialization
  if (isSolarOnlyActive()) {
    loadSolarStateFromFlash();
    gSolarOnlyBootCount++;
    Serial.print(F("Solar-only mode: boot #"));
    Serial.println(gSolarOnlyBootCount);
    if (gSolarOnlyLastReportEpoch > 0.0) {
      Serial.print(F("  Last report epoch: "));
      Serial.println((unsigned long)gSolarOnlyLastReportEpoch);
    }
    addSerialLog("Solar-only mode active");
    // Perform startup debounce (blocks until power is stable)
    performStartupDebounce();
    // Save updated boot count
    saveSolarStateToFlash();
  } else {
    // Non-solar-only: startup is always complete
    gSolarOnlyStartupComplete = true;
    gSolarOnlySensorsReady = true;
  }

  // Detect a just-installed firmware (version changed since the last boot, via OTA or USB).
  // When true, we force an immediate sync after the boot note below so transmission can be
  // confirmed right away instead of waiting for the next periodic/daily sync window.
  checkFirmwareUpdateMarker();

  // Immediate boot telemetry so the server sees this device right away
  // instead of waiting for the first sample interval (default 30 min).
  // Solar-only clients with monitors configured skip this to avoid
  // wasting power on brownout reboots — they rely on the loop interval.
  // However, unconfigured solar-only clients (monitorCount == 0) DO send
  // a registration note at boot because there is no other way for the
  // server to discover them and push an initial configuration.
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  // Reset watchdog before boot telemetry — the Notecard I2C transaction
  // inside publishNote() can block for up to 30 s, which combined with
  // post-watchdog-enable init could exceed the watchdog window.
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif
  if (gConfig.monitorCount > 0) {
    if (!isSolarOnlyActive()) {
      Serial.println(F("Sending boot telemetry..."));
      addSerialLog("Boot telemetry");
      sampleMonitors();
    }
    // Solar clients with monitors rely on loop sample interval
  } else {
    // No monitors configured — send a lightweight registration note
    // so the server discovers this device and can push a config to it.
    // This is safe for solar-only clients: the registration payload is
    // tiny, startup debounce has already confirmed stable power, and
    // the device will never be discoverable otherwise.
    Serial.println(F("No monitors configured — sending registration..."));
    addSerialLog("Boot registration (no monitors)");
    sendRegistration("boot");
  }

  // Firmware-update confirmation: if a new firmware version just booted, force an immediate
  // sync so the boot note above (telemetry for configured clients, registration otherwise)
  // transmits right now. This lets an operator verify two-way communication immediately after
  // an update rather than waiting up to the periodic outbound window (6 h on solar clients).
  if (gFirmwareJustUpdated) {
    Serial.println(F("Firmware updated — forcing immediate sync to confirm transmission"));
    addSerialLog("Firmware updated - immediate transmission test");
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif
    J *fwSyncReq = notecard.newRequest("hub.sync");
    if (fwSyncReq) {
      J *fwSyncRsp = notecard.requestAndResponse(fwSyncReq);
      if (fwSyncRsp) {
        const char *fwSyncErr = JGetString(fwSyncRsp, "err");
        if (fwSyncErr && fwSyncErr[0] != '\0') {
          Serial.print(F("Firmware-update sync warning: "));
          Serial.println(fwSyncErr);
        } else {
          Serial.println(F("Firmware-update confirmation sync initiated"));
        }
        notecard.deleteResponse(fwSyncRsp);
      }
    }
  }

  // Report any pending OTA outcome (applied/reverted) to the server so the dashboard reflects
  // update success/failure instead of it only living in Notehub's dfu.status.
  reportOtaOutcome();

  Serial.println(F("Client setup complete"));
  tankalarm_printHeapStats();
  addSerialLog("Client started successfully");
}

void loop() {
#if defined(TANKALARM_DFU_MCUBOOT)
  // Belt-and-suspenders secondary confirmation once peripherals are up.
  // The unconditional early confirmSketch() in setup() is the primary gate;
  // this catches the case where loop() is reached with Notecard available.
  tankalarm_markFirmwareHealthy();
#endif

  unsigned long now = millis();
  keepClock();  // in every pass, hibernating or not

  logSolarHardwareTestHeartbeat(now);

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  // Reset watchdog timer to prevent system reset
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif

  // Check notecard health periodically (with exponential backoff)
  // Use remote-tunable base interval if configured, otherwise compile-time default
  static unsigned long lastHealthCheck = 0;
  const unsigned long healthBaseInterval = (gConfig.healthCheckBaseIntervalMs > 0) 
    ? gConfig.healthCheckBaseIntervalMs 
    : NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS;
  static unsigned long healthCheckInterval = NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS;
  if (now - lastHealthCheck > healthCheckInterval) {
    lastHealthCheck = now;
    if (!gNotecardAvailable) {
      bool recovered = checkNotecardHealth();
      if (recovered) {
        // Notecard recovered — reset backoff to base interval
        healthCheckInterval = healthBaseInterval;
        Serial.println(F("Notecard health check interval reset to base"));
      } else {
        // Still failing — exponential backoff up to max
        if (healthCheckInterval < NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS) {
          healthCheckInterval *= 2;
          if (healthCheckInterval > NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS) {
            healthCheckInterval = NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS;
          }
        }
        // Enforce higher floor in low-power states to conserve battery
        if (gPowerState >= POWER_STATE_LOW_POWER && healthCheckInterval < 1200000UL) {
          healthCheckInterval = 1200000UL;  // 20 min floor in LOW_POWER+
        } else if (gPowerState >= POWER_STATE_ECO && healthCheckInterval < 600000UL) {
          healthCheckInterval = 600000UL;   // 10 min floor in ECO
        }
        Serial.print(F("Notecard health check backoff: next in "));
        Serial.print(healthCheckInterval / 60000UL);
        Serial.println(F(" min"));
      }
    }
  }

  // The client's id, when the Notecard did not give it at this start. The UID an earlier start
  // kept stands in for it in the notes until then (initializeNotecard()), but it may be the UID of
  // a Notecard this one replaced. The health check above asks again only while the Notecard is
  // unavailable, and a working Notecard would leave the charger report waiting for the id
  // (deviceUidKnown()) for good, and the notes under the old UID. Not while a firmware update is
  // staged, and not in hibernation, which sends no report either.
  if (gNotecardAvailable && !deviceUidKnown() && !gDfuInProgress && gPowerState != POWER_STATE_CRITICAL_HIBERNATE &&
      now - gDeviceUidAskedMillis >= DEVICE_UID_RETRY_MS) {
    gDeviceUidAskedMillis = now;
    if (lookUpDeviceUid()) {
      Serial.print(F("Device UID resolved: "));
      Serial.println(gDeviceUID);
    }
  }

  // ---- Prolonged I2C failure detection ----
  // If both Notecard AND all current-loop sensors are failing for an extended
  // period, the system is in a "zombie" state (alive but blind).  Force a
  // hardware reset via the watchdog rather than running indefinitely broken.
  {
    static uint32_t consecutiveTotalI2cFailLoops = 0;
    bool notecardDown = !gNotecardAvailable;
    bool anyCurrentLoopFailed = false;
    for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
      if (gConfig.monitors[i].sensorInterface == SENSOR_CURRENT_LOOP &&
          gMonitorState[i].consecutiveFailures >= SENSOR_FAILURE_THRESHOLD) {
        anyCurrentLoopFailed = true;
        break;
      }
    }
    if (notecardDown && anyCurrentLoopFailed) {
      consecutiveTotalI2cFailLoops++;
      if (consecutiveTotalI2cFailLoops == I2C_DUAL_FAIL_RECOVERY_LOOPS) {
        // First escalation: attempt I2C bus recovery
        Serial.println(F("I2C: sustained dual failure — attempting bus recovery"));
        recoverI2CBus();
        logI2CRecoveryEvent(I2C_RECOVERY_DUAL_FAILURE);
        tankalarm_ensureNotecardBinding(notecard);
        // Fix C1 (v2.0.50): the A0602's Blueprint-assigned address lives in its own MCU's
        // RAM and normally survives a tankalarm_recoverI2CBus() SCL-toggle cycle. BUT if
        // the module was externally power-cycled (brownout, loop-power loss, hardware reset)
        // it lost its 0x0B assignment and is now listening at the OPTA_DEFAULT_SLAVE_I2C_ADDRESS
        // (0x0A == CURRENT_LOOP_I2C_ALT_ADDRESS_1). A lightweight re-probe finds it and
        // steers gConfig.currentLoopI2cAddress at runtime (not persisted). We deliberately do
        // NOT call bootstrapA0602Managed() here — see the comment block at its definition for
        // why (OPTA_CONTROLLER_RESET is broadcast + expensive). See review document
        // CODE_REVIEW_06252026_CURRENT_LOOP_SENSORS.md §10 for full rationale.
        if (!gDfuInProgress) {
          delay(50);  // brief peripheral settle after Wire.end()/begin() (§7.1)
          uint8_t prev = gConfig.currentLoopI2cAddress;
          uint8_t resolved = resolveCurrentLoopI2cAddress(prev);
          if (resolved != prev) {
            gConfig.currentLoopI2cAddress = resolved;  // runtime steering only
            Serial.print(F("A0602: post-recovery re-probe address change 0x"));
            if (prev < 0x10) Serial.print('0');
            Serial.print(prev, HEX);
            Serial.print(F(" -> 0x"));
            if (resolved < 0x10) Serial.print('0');
            Serial.println(resolved, HEX);
          }
          if (resolved == 0x0A) {
            // §9.3: distinguish "address found" from "sensor working." A re-probe to 0x0A
            // means the A0602 is at its UNMANAGED default; raw framed reads MAY or MAY NOT
            // be serviced by an unmanaged module. Operator should treat this as a hint that
            // a maintenance-window re-management may be needed.
            Serial.println(F("WARNING: A0602 at unmanaged default 0x0A after recovery; "
                             "framed reads may still fail until module is re-managed"));
          }
        }
      } else if (consecutiveTotalI2cFailLoops >= I2C_DUAL_FAIL_RESET_LOOPS) {
        // Prolonged dual failure — force watchdog reset
        Serial.println(F("FATAL: Prolonged I2C failure on all buses. Forcing reset."));
        // Stop kicking the watchdog — triggers hardware reset within 30s
        while (true) { delay(100); }
      }
    } else {
      consecutiveTotalI2cFailLoops = 0;
    }
  }

  // ---- Current-loop-only I2C failure detection ----
  // If all current-loop sensors are failing but Notecard is fine, the A0602
  // expansion may have locked up.  Attempt bus recovery independently.
  // Uses exponential backoff to avoid excessive recovery cycles on
  // persistent hardware faults (threshold doubles each time, capped at
  // I2C_SENSOR_RECOVERY_MAX_BACKOFF × base threshold).
  {
    static uint16_t consecutiveSensorOnlyFailLoops = 0;
    static uint8_t sensorRecoveryBackoff = 1;
    static uint8_t sensorRecoveryTotalAttempts = 0;
    static uint32_t readsOkAtLastRecovery = 0;  // v2.1.4: watermark for real recovery detection
    if (gNotecardAvailable) {  // Notecard is OK — isolate to sensor bus
      bool allCurrentLoopFailed = false;
      uint8_t currentLoopCount = 0;
      uint8_t failedCount = 0;
      for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
        if (gConfig.monitors[i].sensorInterface == SENSOR_CURRENT_LOOP) {
          currentLoopCount++;
          if (gMonitorState[i].consecutiveFailures >= SENSOR_FAILURE_THRESHOLD) {
            failedCount++;
          }
        }
      }
      allCurrentLoopFailed = (currentLoopCount > 0 && failedCount == currentLoopCount);
      // v2.1.4: only escalate to bus recovery when the fault signature actually implicates
      // the bus/expansion (NACKs, framing/CRC failures). UNDER_RANGE and OVER_RANGE mean the
      // framed read passed CRC + channel-echo validation — the I2C path is healthy and the
      // loop itself is open/unpowered/out-of-range. SCL toggling cannot fix a de-energized
      // loop, and every attempt publishes a diag.qo (7-event burst observed 2026-07-02 with
      // i2c_errs:0 + cl_fault:6 while the stored config drove PWM on an unused terminal).
      // The sensor-fault alarm + telemetry fault:"under_range"/ma_raw already give the
      // operator full visibility of an open loop.
      if (allCurrentLoopFailed &&
          (gLastClFaultReason == CL_FAULT_UNDER_RANGE ||
           gLastClFaultReason == CL_FAULT_OVER_RANGE)) {
        allCurrentLoopFailed = false;  // loop fault, not a bus fault — skip recovery
      }
      if (allCurrentLoopFailed) {
        consecutiveSensorOnlyFailLoops++;
        uint16_t effectiveThreshold = (uint16_t)I2C_SENSOR_ONLY_RECOVERY_THRESHOLD * sensorRecoveryBackoff;
        if (consecutiveSensorOnlyFailLoops >= effectiveThreshold) {
          if (sensorRecoveryTotalAttempts >= I2C_SENSOR_RECOVERY_MAX_ATTEMPTS) {
            // Circuit breaker: stop retrying after max total attempts
            if (sensorRecoveryTotalAttempts == I2C_SENSOR_RECOVERY_MAX_ATTEMPTS) {
              Serial.println(F("I2C: sensor recovery attempts exhausted — permanent fault"));
              sensorRecoveryTotalAttempts++;  // prevent repeat log
            }
          } else {
            Serial.print(F("I2C: all current-loop sensors failing — bus recovery (backoff x"));
            Serial.print(sensorRecoveryBackoff);
            Serial.println(F(")"));
            recoverI2CBus();
            // v2.0.46: recoverI2CBus() does Wire.end()/begin(); re-bind the Notecard so its
            // I2C session survives the bus cycle (mirrors the dual-failure recovery path).
            tankalarm_ensureNotecardBinding(notecard);
            // Fix C1 (v2.0.50): same as the dual-failure site — lightweight re-probe to catch
            // an externally power-cycled A0602 that dropped to its 0x0A unmanaged default.
            // See CODE_REVIEW_06252026_CURRENT_LOOP_SENSORS.md §10 for rationale.
            if (!gDfuInProgress) {
              delay(50);  // brief peripheral settle (§7.1)
              uint8_t prev = gConfig.currentLoopI2cAddress;
              uint8_t resolved = resolveCurrentLoopI2cAddress(prev);
              if (resolved != prev) {
                gConfig.currentLoopI2cAddress = resolved;  // runtime steering only
                Serial.print(F("A0602: post-recovery re-probe address change 0x"));
                if (prev < 0x10) Serial.print('0');
                Serial.print(prev, HEX);
                Serial.print(F(" -> 0x"));
                if (resolved < 0x10) Serial.print('0');
                Serial.println(resolved, HEX);
              }
              if (resolved == 0x0A) {
                Serial.println(F("WARNING: A0602 at unmanaged default 0x0A after recovery; "
                                 "framed reads may still fail until module is re-managed"));
              }
            }
            logI2CRecoveryEvent(I2C_RECOVERY_SENSOR_ONLY);
            sensorRecoveryTotalAttempts++;
            readsOkAtLastRecovery = gCurrentLoopReadsOk;  // v2.1.4: arm the recovery watermark
            // Reset sensor failure counters to give them a fresh chance
            for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
              if (gConfig.monitors[i].sensorInterface == SENSOR_CURRENT_LOOP) {
                gMonitorState[i].consecutiveFailures = 0;
                gMonitorState[i].sensorFailed = false;
              }
            }
            // Exponential backoff: double threshold each time, capped
            if (sensorRecoveryBackoff < I2C_SENSOR_RECOVERY_MAX_BACKOFF) {
              sensorRecoveryBackoff *= 2;
            }
          }
          consecutiveSensorOnlyFailLoops = 0;
        }
      } else {
        consecutiveSensorOnlyFailLoops = 0;
        // v2.1.4: only treat the sensors as "recovered" when a framed read has actually
        // succeeded since the last recovery attempt. The old unconditional reset
        // self-defeated both the exponential backoff and the circuit breaker: each
        // recovery zeroes consecutiveFailures (above), which makes allCurrentLoopFailed
        // false on the very next pass and landed here — resetting backoff to x1 before
        // it could grow (observed as "backoff x1" on every attempt, 2026-07-02 bench).
        if (gCurrentLoopReadsOk != readsOkAtLastRecovery) {
          sensorRecoveryBackoff = 1;        // Reset backoff — a real read succeeded
          sensorRecoveryTotalAttempts = 0;  // Reset circuit breaker on true recovery
        }
      }
    } else {
      consecutiveSensorOnlyFailLoops = 0;  // dual-fail path handles this
    }
  }

  // ---- Power-state-aware sample interval ----
  // In ECO/LOW_POWER states, sample less frequently to conserve energy
  const unsigned long sampleInterval = sampleIntervalMs();
  // In CRITICAL_HIBERNATE, skip sampling entirely
  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    if (now - gLastTelemetryMillis >= sampleInterval) {
      gLastTelemetryMillis = now;
      if (gConfig.monitorCount > 0) {
        sampleMonitors();
      } else if (now - gLastHeartbeatMillis >= HEALTH_TELEMETRY_INTERVAL_MS) {
        // No monitors configured — send infrequent heartbeat (every 6h)
        // so the server knows this device is still online and awaiting configuration.
        gLastHeartbeatMillis = now;
        sendRegistration("heartbeat");
      }
    }
  }

  // ---- Power-state-aware polling intervals ----
  // Determine base polling interval based on power source.
  // When unconfigured (monitorCount == 0) use an aggressive interval regardless
  // of power source — the device is idle and needs config as fast as possible.
  unsigned long baseInboundInterval;
  if (gConfig.monitorCount == 0) {
    baseInboundInterval = AWAITING_CONFIG_INBOUND_INTERVAL_MS;  // 1 min — awaiting first config
  } else if (gConfig.solarPowered) {
    baseInboundInterval = (unsigned long)SOLAR_INBOUND_INTERVAL_MINUTES * 60000UL;
  } else {
    baseInboundInterval = 600000UL; // 10 minutes for grid power
  }

  // Apply power-state multiplier (skipped when awaiting config)
  unsigned long inboundInterval = baseInboundInterval;
  if (gConfig.monitorCount > 0) {
    if (gPowerState == POWER_STATE_ECO) {
      inboundInterval *= POWER_ECO_INBOUND_MULTIPLIER;
    } else if (gPowerState == POWER_STATE_LOW_POWER) {
      inboundInterval *= POWER_LOW_INBOUND_MULTIPLIER;
    }
  }
  // In CRITICAL_HIBERNATE, skip all inbound polling

  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    if (now - gLastConfigCheckMillis >= inboundInterval) {
      gLastConfigCheckMillis = now;
      pollForConfigUpdates();
    }

    if (now - gLastRelayCheckMillis >= inboundInterval) {
      gLastRelayCheckMillis = now;
      pollForRelayCommands();
    }

    if (now - gLastSerialRequestCheckMillis >= inboundInterval) {
      gLastSerialRequestCheckMillis = now;
      pollForSerialRequests();
    }

    if (now - gLastLocationRequestCheckMillis >= inboundInterval) {
      gLastLocationRequestCheckMillis = now;
      pollForLocationRequests();
    }

    // Check for server-requested sync (helps push pending inbound notes
    // through weak cellular links — see Phase 3 sync-on-demand)
    if (now - gLastConfigCheckMillis < 2000UL) {
      // Poll sync_request.qi right after config check (same cadence, minimal overhead)
      pollForSyncRequests();
    }

    // Check for server-requested fresh telemetry (dashboard "Update" button).
    // Piggybacks on the same inbound cadence so we only open one Notecard
    // session per cycle. When triggered, takes a fresh sensor reading,
    // force-publishes each enabled monitor, then forces hub.sync so the new
    // reading reaches Notehub immediately instead of waiting for the next
    // outbound window (up to 6 hours on solar/periodic clients).
    if (now - gLastTelemetryRequestCheckMillis >= inboundInterval) {
      gLastTelemetryRequestCheckMillis = now;
      pollForTelemetryRequests();
    }
  }

  // Check for momentary relay timeout (30 minutes) — skip in CRITICAL (relays are off)
  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    checkRelayMomentaryTimeout(now);
  }
  
  // Check for physical clear button press
  checkClearButton(now);

  // Check for front-panel USER button press (triggers immediate hub.sync)
  checkUserButton(now);

  // Restore periodic mode when the temporary service window expires
  checkServiceWindowExpiry(now);
  
  // Poll solar charger for battery health data (SunSaver MPPT via RS-485)
  // In CRITICAL_HIBERNATE we still poll the solar charger (if enabled) to detect
  // battery recovery, but at reduced frequency (controlled by sleep duration).
  //
  // The poll, the charger check and charger programming all talk to the charger, so a pass of
  // loop() reads for one of them only, and the poll comes first. A short poll interval with the
  // long sleep of ECO or LOW_POWER makes every pass due to poll: then, after a poll, the next pass
  // in which the line is free goes to a check that is under way, or to programming that has
  // something due, and the poll waits for the pass after (see sunsaver::LineTurns).
  bool solarPolled = false;
  if (gSolarManager.isEnabled()) {
    // Only for those that will talk to the charger in the next pass: not a check that is held
    // back, which serviceChargerCheck() drops without reading (in hibernation the poll is what
    // tells that the battery recovered), and not programming while a firmware update is being
    // staged.
    const bool othersWant =
        (!chargerCheckHeldBack() && gSolarManager.chargerCheckActive()) ||
        (!gDfuInProgress && !chargerRunWouldHoldSample() && !relayTimeRunsOutDuringChargerRun() &&
         gSolarManager.chargerProgrammingWantsLine(currentEpoch()));
    solarPolled = !gSolarTurns.pollWaits(othersWant) && gSolarManager.poll(now);
    gSolarTurns.afterPoll(solarPolled, gSolarManager.lineResting());
    if (solarPolled) {
      // A poll was attempted - check alerts using the refreshed communication state
      // (suppress alarm sending in CRITICAL to save power).
      SolarAlertType alert = gSolarManager.checkAlerts();
      if (alert != SOLAR_ALERT_NONE && gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
        // SMS-1 fix: no gNotecardAvailable gate — sendSolarAlarm buffers via publishNote.
        // Only send alert if different from last, or enough time has passed
        if (alert != gLastSolarAlert || 
            (now - gLastSolarAlarmMillis >= SOLAR_ALARM_MIN_INTERVAL_MS)) {
          sendSolarAlarm(alert);
          gLastSolarAlert = alert;
          gLastSolarAlarmMillis = now;
        }
      } else if (alert == SOLAR_ALERT_NONE) {
        gLastSolarAlert = SOLAR_ALERT_NONE;  // Clear last alert state
      }

      // Optional serial output for hardware bring-up.
      logSolarPollSnapshot(now, alert);
    }
  }

  // Charger programming: a request from a config, or a look that a run cut short by a restart
  // of this client left owed. It comes before the check, and runs in every pass whether the
  // charger is enabled or not, so that a request that waits runs out of time and a look that is
  // owed is made all the same.
  const bool programmed = serviceChargerProgramming(now, !solarPolled);

  if (gSolarManager.isEnabled()) {
    // In every pass: a check that is due is set up and a report that waits is sent, which talk
    // to nobody. A few registers of a check that is under way are read only in a pass in which
    // nothing else talked to the charger.
    serviceChargerCheck(now, !solarPolled && !programmed);
  }
  
  // Poll battery voltage (sourced from MPPT/Vin divider — never the Notecard)
  // Always poll even in CRITICAL — needed to detect battery recovery.
  // Fix 11: pollBatteryVoltage no longer issues Notecard I/O, so the previous Fix 10 Opta
  // compile guard and the `gNotecardAvailable` gate are no longer required for the poll
  // itself. sendBatteryAlarm() publishes via publishNote(), which buffers to flash when the
  // Notecard is unavailable (SMS-1 fix).
  if (gConfig.batteryMonitor.enabled) {
    unsigned long batteryPollInterval = (unsigned long)gConfig.batteryMonitor.pollIntervalSec * 1000UL;
    // In reduced power states, poll less often (but still poll for recovery detection)
    if (gPowerState >= POWER_STATE_LOW_POWER) {
      batteryPollInterval *= 2;  // 2x slower when conserving
    }
    if (now - gLastBatteryPollMillis >= batteryPollInterval) {
      gLastBatteryPollMillis = now;
      if (pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor)) {
        // Suppress normal battery alert processing in CRITICAL to avoid redundant alarms
        if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
          checkBatteryAlerts(gBatteryData, gConfig.batteryMonitor);
        }
      }
    }
  }
  
  // Poll analog Vin voltage divider (when hardware is connected)
  // Always poll even in CRITICAL — needed to detect battery recovery.
  if (gConfig.vinMonitor.enabled) {
    unsigned long vinPollInterval = (unsigned long)gConfig.vinMonitor.pollIntervalSec * 1000UL;
    if (gPowerState >= POWER_STATE_LOW_POWER) {
      vinPollInterval *= 2;  // 2x slower when conserving
    }
    if (now - gLastVinPollMillis >= vinPollInterval) {
      gLastVinPollMillis = now;
      gVinVoltage = readVinDividerVoltage();
    }
  }
  
  // ---- Update power conservation state (after polling battery sources) ----
  updatePowerState();
  
  // Periodic firmware update check via Notecard host-pull MCUboot DFU
  // Interval matches inbound poll: 10 min (grid) / 1 hour (solar)
  // Skip in LOW_POWER and CRITICAL — firmware updates are not urgent
  if (gPowerState <= POWER_STATE_ECO) {
    unsigned long dfuInterval = gConfig.solarPowered
        ? (unsigned long)SOLAR_INBOUND_INTERVAL_MINUTES * 60000UL  // 1 hour (solar)
        : 600000UL;  // 10 minutes (grid)
    if (now - gLastDfuCheckMillis > dfuInterval) {
      if (!gDfuInProgress && gNotecardAvailable) {
        gLastDfuCheckMillis = now;  // only advance the timer when a check actually runs
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();  // QSPI blacklist mount + dfu.status query can be slow
  #else
        IWatchdog.reload();
  #endif
#endif
        checkForFirmwareUpdate();
        // Always apply a pushed OTA update from Notehub when one is available. The per-client
        // update policy was removed — the device unconditionally accepts firmware pushed to it.
        if (gDfuUpdateAvailable) {
          Serial.println(F("Auto-DFU: Applying available firmware update (MCUboot)..."));
          enableDfuMode();
        }
      } else {
        // Could not check this cycle (DFU busy or Notecard offline). Do NOT burn the
        // full interval — a brief Notecard/I2C hiccup at the tick should not defer the
        // OTA check by a whole hour. Retry in ~1 min. (now > dfuInterval in this branch
        // because gLastDfuCheckMillis >= 0, so the subtraction cannot underflow.)
        gLastDfuCheckMillis = now - dfuInterval + 60000UL;
        Serial.println(F("DFU check deferred (DFU busy or Notecard offline) - retrying ~1 min"));
      }
    }
  }

  // ---- Daily firmware-update safety net (power-state override) ----
  // The frequent DFU check above is intentionally skipped in LOW_POWER and CRITICAL_HIBERNATE
  // to conserve energy. But an OTA must NEVER be permanently blocked by power state — otherwise
  // a device that mis-reads its voltage (or has a genuinely weak battery) could get stuck on
  // broken firmware with no remote way to recover. So at least once per day, regardless of
  // voltage or power state, force a sync + DFU check and apply any pending update. The device
  // already wakes every POWER_CRITICAL_SLEEP_MS (5 min) even in hibernate, so this needs no RTC
  // alarm — it just runs on a normal loop iteration once the daily interval has elapsed.
  if (gPowerState > POWER_STATE_ECO) {  // only LOW_POWER / CRITICAL_HIBERNATE (ECO/NORMAL handled above)
    bool dailyDfuDue = (gLastDailyDfuCheckMillis == 0)
        ? (now >= DAILY_DFU_BOOT_GRACE_MS)
        : (now - gLastDailyDfuCheckMillis >= DAILY_DFU_CHECK_INTERVAL_MS);
    if (dailyDfuDue && !gDfuInProgress && gNotecardAvailable) {
      gLastDailyDfuCheckMillis = now;
      Serial.println(F("Daily DFU window: checking for firmware update (power-state override)"));
      addSerialLog("Daily DFU check (low-power override)");
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
  #else
      IWatchdog.reload();
  #endif
#endif
      // Force a sync so the Notecard pulls the latest dfu.status/firmware from Notehub even
      // though inbound polling is otherwise suspended in this state.
      J *dfuSyncReq = notecard.newRequest("hub.sync");
      if (dfuSyncReq) {
        J *dfuSyncRsp = notecard.requestAndResponse(dfuSyncReq);
        if (dfuSyncRsp) notecard.deleteResponse(dfuSyncRsp);
      }
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
  #else
      IWatchdog.reload();
  #endif
#endif
      checkForFirmwareUpdate();
      // Apply regardless of power state — recovery from broken/old firmware takes priority over
      // power conservation. enableDfuMode() kicks the watchdog throughout the staging operation.
      // The per-client update policy was removed: a pushed OTA is always accepted.
      if (gDfuUpdateAvailable) {
        Serial.println(F("Daily DFU window: applying available firmware update (MCUboot)..."));
        addSerialLog("Daily DFU apply (low-power override)");
        enableDfuMode();
      }
    }
  }

  persistConfigIfDirty();
  retryPendingConfigAckIfDue();

  // Periodic health telemetry (when enabled, skip in CRITICAL to save power)
#ifdef TANKALARM_HEALTH_TELEMETRY_ENABLED
  if (gPowerState <= POWER_STATE_ECO && gNotecardAvailable) {
    if (now - gLastHealthTelemetryMillis >= HEALTH_TELEMETRY_INTERVAL_MS) {
      gLastHealthTelemetryMillis = now;
      sendHealthTelemetry();
    }
    // Track heap low-watermark on every loop iteration (cheap operation)
    uint32_t currentHeap = tankalarm_freeRam();
    if (currentHeap > 0 && currentHeap < gHeapMinFreeBytes) {
      gHeapMinFreeBytes = currentHeap;
    }
  }
#endif
  
  // Skip time sync and daily reports in CRITICAL_HIBERNATE
  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    ensureTimeSync();
    updateDailyScheduleIfNeeded();

    bool reportDue = false;
    if (isSolarOnlyActive()) {
      // Opportunistic reporting: send ASAP if overdue by configured threshold
      double nowEpoch = currentEpoch();
      if (nowEpoch > 0.0 && gSolarOnlyStartupComplete && isSensorVoltageGateOpen()) {
        double hoursSinceLastReport = 9999.0;
        if (gSolarOnlyLastReportEpoch > 0.0) {
          hoursSinceLastReport = (nowEpoch - gSolarOnlyLastReportEpoch) / 3600.0;
        }
        if (hoursSinceLastReport >= (double)gConfig.solarOnlyConfig.opportunisticReportHours) {
          reportDue = true;
        }
        // Also honor the scheduled time if it has passed
        if (gNextDailyReportEpoch > 0.0 && nowEpoch >= gNextDailyReportEpoch) {
          reportDue = true;
        }
      }
    } else {
      // Standard scheduled reporting
      reportDue = (gNextDailyReportEpoch > 0.0 && currentEpoch() >= gNextDailyReportEpoch);

      // Fallback: if Notecard time never syncs (no cellular/GPS), fire daily
      // report based on millis() every 24h to avoid permanent blackout.
      if (!reportDue && currentEpoch() <= 0.0) {
        static unsigned long lastFallbackReportMillis = 0;
        if (lastFallbackReportMillis == 0) {
          // First check: only fire after 24h of uptime (allow time for Notecard sync)
          if (millis() >= 24UL * 60UL * 60UL * 1000UL) {
            Serial.println(F("WARNING: No time sync — sending daily report via millis fallback"));
            reportDue = true;
            lastFallbackReportMillis = millis();
          }
        } else if ((millis() - lastFallbackReportMillis) >= 24UL * 60UL * 60UL * 1000UL) {
          Serial.println(F("WARNING: No time sync — sending daily report via millis fallback"));
          reportDue = true;
          lastFallbackReportMillis = millis();
        }
      }
    }

    if (reportDue) {
      sendDailyReport();
      gSolarOnlyLastReportEpoch = currentEpoch();
      if (isSolarOnlyActive()) {
        saveSolarStateToFlash();  // Persist last report epoch across power cycles
      }
      scheduleNextDailyReport();
    }
  }
  
  // Solar-only sunset protocol: detect declining voltage and save state
  if (isSolarOnlyActive() && gSolarOnlyStartupComplete) {
    checkSolarOnlySunsetProtocol(now);
  }

  // Sleep to reduce power consumption between loop iterations
  // Duration is controlled by the power conservation state machine.
  // Higher states = longer sleep = lower power draw.
  // For sleep durations longer than the watchdog timeout, we sleep in chunks
  // and kick the watchdog between each chunk to prevent a hardware reset.
  // Not after a pass in which charger programming had a turn (a run, or a look at the charger):
  // that held the pass for as long as the turn took, and the next one sends its result. A sample
  // that came due meanwhile was taken as the turn returned (serviceChargerProgramming()).
  if (!programmed) {
    unsigned long sleepMs = getPowerStateSleepMs(gPowerState);
    safeSleep(sleepMs);
  }
}

// Helper: Get recommended pulse sampling parameters based on expected rate
// This helps configure optimal sampling for the expected RPM/flow rate range
// Returns: pulseSampleDurationMs, pulseAccumulatedMode recommendations
static PulseSamplingRecommendation getRecommendedPulseSampling(float expectedRate) {
  PulseSamplingRecommendation rec;
  
  if (expectedRate <= 0.0f) {
    // No expected rate configured - use defaults
    rec.sampleDurationMs = RPM_SAMPLE_DURATION_MS;
    rec.accumulatedMode = false;
    rec.description = "Default (60s sample)";
  } else if (expectedRate < 1.0f) {
    // Very low rate (< 1 RPM/GPM): use accumulated mode
    // Count pulses over entire telemetry interval for accuracy
    rec.sampleDurationMs = 60000;  // 60s sample within each interval
    rec.accumulatedMode = true;
    rec.description = "Accumulated mode (very low rate)";
  } else if (expectedRate < 10.0f) {
    // Low rate (1-10 RPM/GPM): longer sample for accuracy
    rec.sampleDurationMs = 60000;  // 60 seconds
    rec.accumulatedMode = false;
    rec.description = "60s sample (low rate)";
  } else if (expectedRate < 100.0f) {
    // Medium rate (10-100 RPM/GPM): moderate sample
    rec.sampleDurationMs = 30000;  // 30 seconds
    rec.accumulatedMode = false;
    rec.description = "30s sample (medium rate)";
  } else if (expectedRate < 1000.0f) {
    // High rate (100-1000 RPM/GPM): shorter sample is sufficient
    rec.sampleDurationMs = 10000;  // 10 seconds
    rec.accumulatedMode = false;
    rec.description = "10s sample (high rate)";
  } else {
    // Very high rate (> 1000 RPM): quick sample
    rec.sampleDurationMs = 3000;   // 3 seconds
    rec.accumulatedMode = false;
    rec.description = "3s sample (very high rate)";
  }
  
  return rec;
}

// Helper function: Get tank height/capacity based on sensor configuration
static float getMonitorHeight(const MonitorConfig &cfg) {
  // Gas pressure monitors don't have a meaningful "height" — return the raw
  // pressure full-scale value so callers that compare current reading vs height
  // (e.g., percentage gauges) still get sensible numbers in the sensor's own units.
  if (cfg.objectType == OBJECT_GAS) {
    return cfg.sensorRangeMax;
  }
  if (cfg.sensorInterface == SENSOR_CURRENT_LOOP) {
    if (cfg.currentLoopType == CURRENT_LOOP_ULTRASONIC) {
      // For ultrasonic sensors, mount height IS the tank height (distance to bottom)
      return cfg.sensorMountHeight;
    } else {
      // Pressure-driven liquid level: divide by SG so non-water fluids size correctly.
      float sg = getEffectiveSpecificGravity(cfg);
      float rangeInches = cfg.sensorRangeMax * getPressureConversionFactorByName(cfg.sensorRangeUnit) / sg;
      return rangeInches + cfg.sensorMountHeight;
    }
  } else if (cfg.sensorInterface == SENSOR_ANALOG) {
    float sg = getEffectiveSpecificGravity(cfg);
    float rangeInches = cfg.sensorRangeMax * getPressureConversionFactorByName(cfg.sensorRangeUnit) / sg;
    return rangeInches + cfg.sensorMountHeight;
  } else if (cfg.sensorInterface == SENSOR_DIGITAL) {
    // Digital sensors are binary, treat 1.0 as full
    return 1.0f;
  }
  return 0.0f;
}

// Returns the specific gravity to use for pressure->height conversion in the client's
// local fallback path (used until/unless the server's calibration learning takes over).
// Priority:  manual override (FLUID_CUSTOM + fluidSpecificGravity > 0)  >  fluid preset  >  water (1.0)
static float getEffectiveSpecificGravity(const MonitorConfig &cfg) {
  if (cfg.fluidType == FLUID_CUSTOM && cfg.fluidSpecificGravity >= 0.3f && cfg.fluidSpecificGravity <= 2.0f) {
    return cfg.fluidSpecificGravity;
  }
  // For non-custom presets, fluidSpecificGravity > 0 still wins as an explicit override
  // (lets the server push a learned-calibration-derived SG without changing the type label).
  if (cfg.fluidSpecificGravity >= 0.3f && cfg.fluidSpecificGravity <= 2.0f) {
    return cfg.fluidSpecificGravity;
  }
  float preset = getPresetSpecificGravity(cfg.fluidType);
  return (preset > 0.0f) ? preset : 1.0f;
}

/**
 * Recover from interrupted atomic writes at boot.
 * Called once during initializeStorage() after filesystem mount.
 *
 * If a .tmp file exists but the target does NOT, the rename failed
 * after a write completed — complete the rename now.
 * If BOTH exist, the original is still valid — delete stale .tmp.
 * The charger journal is not done here: a journal that is there and
 * fails to open would pass for one that is not, and a .tmp that a lost
 * save left half written would take its place. loadChargerJournal() reads
 * its .tmp only when the journal itself is not there (ENOENT), and
 * saveChargerJournal() puts that .tmp in place before it writes another.
 */
#ifdef POSIX_FILE_IO_AVAILABLE
static void recoverOrphanedTmpFiles() {
  static const char * const criticalFiles[] = {
    "/cfg/client_config.json",
    "/cfg/pending_notes.log",
    nullptr
  };

  for (int i = 0; criticalFiles[i] != nullptr; ++i) {
    char tmpPath[256];
    snprintf(tmpPath, sizeof(tmpPath), "%s.tmp", criticalFiles[i]);

    if (tankalarm_posix_file_exists(tmpPath)) {
      if (!tankalarm_posix_file_exists(criticalFiles[i])) {
        // Target missing + tmp exists → rename was interrupted; complete it
        if (rename(tmpPath, criticalFiles[i]) == 0) {
          Serial.print(F("Recovered config from .tmp: "));
          Serial.println(criticalFiles[i]);
        } else {
          Serial.print(F("ERROR: Could not recover: "));
          Serial.println(criticalFiles[i]);
        }
      } else {
        // Both exist → original is valid; clean up stale tmp
        remove(tmpPath);
        #ifdef DEBUG_MODE
        Serial.print(F("Cleaned stale .tmp: "));
        Serial.println(tmpPath);
        #endif
      }
    }
  }
}
#endif // POSIX_FILE_IO_AVAILABLE

#if defined(FILESYSTEM_AVAILABLE) && (defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED))
// Whether partition 4 holds nothing yet: the first two blocks of LittleFileSystem, where it keeps
// its superblocks, are erased. They never are once the partition was formatted, and they are on
// a partition that never held a file system (KeyProvisioning makes the partition table and
// formats only partition 2). False when it cannot tell.
static bool appPartitionBlank(mbed::BlockDevice *part) {
  const int erased = part->get_erase_value();
  const mbed::bd_size_t readSize = part->get_read_size();
  uint8_t chunk[256];
  // LittleFileSystem's block is the larger of the erase size and 512 bytes, so two blocks of at
  // least 4096 bytes hold both superblocks.
  mbed::bd_size_t block = part->get_erase_size();
  if (block < 4096) {
    block = 4096;
  }
  const mbed::bd_size_t span = 2 * block;
  if (erased < 0 || readSize == 0 || sizeof(chunk) % readSize != 0 || span > part->size()) {
    return false;
  }
  for (mbed::bd_addr_t addr = 0; addr < span; addr += sizeof(chunk)) {
    if (part->read(chunk, addr, sizeof(chunk)) != 0) {
      return false;
    }
    for (size_t i = 0; i < sizeof(chunk); ++i) {
      if (chunk[i] != (uint8_t)erased) {
        return false;
      }
    }
  }
  return true;
}

// Whether the mounted file system on partition 4 holds no file at all. Every start writes the
// config when it finds none (ensureConfigLoaded()), so such a file system was formatted at a start
// that stopped before it wrote one. False when it cannot tell, which includes a listing that does
// not show ".", as LittleFileSystem's always does: this is asked at every start, and a listing
// that fails must not have every client look at its charger.
static bool appFileSystemEmpty() {
  DIR *dir = opendir(POSIX_FS_PREFIX "/");
  if (dir == nullptr) {
    return false;
  }
  bool self = false;
  bool other = false;
  errno = 0;
  for (struct dirent *entry = readdir(dir); entry != nullptr; entry = readdir(dir)) {
    if (strcmp(entry->d_name, ".") == 0) {
      self = true;
    } else if (strcmp(entry->d_name, "..") != 0) {
      other = true;
      break;
    }
  }
  const bool listed = errno == 0;  // readdir() sets it only for an error, not at the end
  closedir(dir);
  return listed && self && !other;
}
#endif

static void initializeStorage() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS LittleFileSystem initialization.
    //
    // The QSPI flash is MBR-partitioned (see KeyProvisioning). We mount LittleFS
    // on partition 4 (user data) ONLY, leaving partition 2 reserved for MCUboot
    // OTA staging. We must NEVER reformat the whole device, or we would destroy
    // the OTA partition and break firmware updates.
    gStorageAvailable = false;
    mbedBD = BlockDevice::get_default_instance();
    if (!mbedBD) {
      Serial.println(F("Error: No default block device found"));
      Serial.println(F("Warning: Filesystem not available - configuration will not persist"));
      return;
    }

    // Wrap partition 4 (requires an MBR created by KeyProvisioning).
    mbedAppPart = new mbed::MBRBlockDevice(mbedBD, TANKALARM_APP_DATA_PARTITION);
    if (mbedAppPart->init() != 0) {
      // No MBR / partition 4 present -> board not provisioned for the MCUboot
      // layout. Do NOT reformat the whole device (that would erase the OTA
      // partition). Run without persistence and tell the operator to provision.
      Serial.println(F("ERROR: QSPI partition 4 not found - board not provisioned for MCUboot layout."));
      Serial.println(F("Run TankAlarm-112025-KeyProvisioning to create the MBR partition table."));
      Serial.println(F("Running without persistence to protect the OTA partition."));
      delete mbedAppPart;
      mbedAppPart = nullptr;
      return;
    }

    mbedFS = new LittleFileSystem("cfg");
    int err = mbedFS->mount(mbedAppPart);
    bool formatted = false;
    if (err) {
      // Format ONLY partition 4 (never the whole device).
      Serial.println(F("Filesystem mount failed, formatting app partition (p4)..."));
      // At a board's first start the partition holds nothing yet. Otherwise its files are lost.
      const bool blank = appPartitionBlank(mbedAppPart);
      err = mbedFS->reformat(mbedAppPart);
      if (err) {
        Serial.println(F("LittleFS format failed; running without persistence"));
        delete mbedFS;
        mbedFS = nullptr;
        return;
      }
      formatted = true;
      gStorageLostFiles = !blank;
      if (gStorageLostFiles) {
        Serial.println(F("The app partition held files that could not be read: they are lost"));
      }
    }
    gStorageAvailable = true;
    Serial.println(F("Mbed OS LittleFileSystem initialized (QSPI partition 4)"));
    // Recover from any interrupted atomic writes (power loss during rename)
    recoverOrphanedTmpFiles();
    if (!formatted && appFileSystemEmpty()) {
      // A start formatted it and stopped before it wrote a file: maybe over files, before the
      // journal could go in. A new board stopped in that moment of its first start reads the same.
      gStorageLostFiles = true;
      Serial.println(F("The app partition holds no file: a start that formatted it stopped at once, so its files may be lost"));
    }
    // Before anything else writes to it.
    keepChargerLookAfterLostFiles();
  #else
    // STM32duino LittleFS
    if (!LittleFS.begin()) {
      gStorageAvailable = false;
      Serial.println(F("LittleFS init failed; running without persistence"));
      return;
    }
    gStorageAvailable = true;
  #endif
#else
  Serial.println(F("Warning: Filesystem not available on this platform - configuration will not persist"));
#endif
}

static void ensureConfigLoaded() {
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    // Degraded mode: run with defaults in RAM only.
    createDefaultConfig(gConfig);
    Serial.println(F("Warning: Using default config (filesystem unavailable)"));
    return;
  }
  if (!loadConfigFromFlash(gConfig)) {
    createDefaultConfig(gConfig);
    gConfigDirty = true;
    persistConfigIfDirty();
    Serial.println(F("Default configuration written to flash"));
  }
#else
  // Filesystem not available - create default config in RAM only
  createDefaultConfig(gConfig);
  Serial.println(F("Warning: Using default config (no persistence available)"));
#endif
}

// v2.1.4: one-glance confirmation of WHICH config is active, printed at boot and after
// every server config apply. The 2026-07-02 diag-burst review initially concluded the
// saved config had been "lost during OTA" because nothing at boot showed the loaded
// site/monitor identity — the device had simply never been given customer names. Print
// them explicitly so a default-config fallback is instantly distinguishable from a
// customer config, and so the active loop-power mode/terminal is visible on serial.
static void printConfigSummary() {
  Serial.print(F("Config active: site=\""));
  Serial.print(gConfig.siteName);
  Serial.print(F("\" monitors="));
  Serial.print(gConfig.monitorCount);
  Serial.print(F(" epoch="));
  Serial.println((unsigned long)gConfig.configEpoch);
  for (uint8_t i = 0; i < gConfig.monitorCount && i < MAX_MONITORS; i++) {
    const MonitorConfig &m = gConfig.monitors[i];
    Serial.print(F("  ["));
    Serial.print(m.id);
    Serial.print(F("] \""));
    Serial.print(m.name);
    Serial.print(F("\""));
    if (m.sensorInterface == SENSOR_CURRENT_LOOP) {
      Serial.print(F(" currentLoop ch"));
      Serial.print(m.currentLoopChannel);
      Serial.print(F(" power="));
      if (!m.loopPowerEnabled) Serial.print(F("ext"));
      else if (m.loopPowerMode == LOOP_POWER_MODE_PWM) {
        Serial.print(F("pwm@P"));
        Serial.print((int)(m.loopPowerPwmChannel + 1));
      } else {
        Serial.print(F("dac"));
      }
    }
    Serial.println();
  }
}

static void createDefaultConfig(ClientConfig &cfg) {
  memset(&cfg, 0, sizeof(ClientConfig));
  cfg.configSchemaVersion = CONFIG_SCHEMA_VERSION;
  strlcpy(cfg.siteName, "Opta Tank Site", sizeof(cfg.siteName));
  strlcpy(cfg.deviceLabel, "Unconfigured Client", sizeof(cfg.deviceLabel));
  strlcpy(cfg.clientFleet, "tankalarm-clients", sizeof(cfg.clientFleet));
  strlcpy(cfg.serverFleet, "tankalarm-server", sizeof(cfg.serverFleet));
  strlcpy(cfg.dailyEmail, "reports@example.com", sizeof(cfg.dailyEmail));
  cfg.sampleSeconds = DEFAULT_SAMPLE_SECONDS;
  cfg.reportHour = DEFAULT_REPORT_HOUR;
  cfg.reportMinute = DEFAULT_REPORT_MINUTE;
  cfg.monitorCount = 1;

  cfg.monitors[0].id = 'A';
  strlcpy(cfg.monitors[0].name, "Primary Tank", sizeof(cfg.monitors[0].name));
  cfg.monitors[0].contents[0] = '\0'; // Empty by default
  cfg.monitors[0].sensorIndex = 1;
  cfg.monitors[0].objectType = OBJECT_TANK;          // Default: tank level monitoring
  cfg.monitors[0].sensorInterface = SENSOR_ANALOG;   // Default: analog voltage sensor
  cfg.monitors[0].primaryPin = 0; // A0 on Opta Ext
  cfg.monitors[0].secondaryPin = -1;
  cfg.monitors[0].currentLoopChannel = -1;
  cfg.monitors[0].pulsePin = -1; // No pulse sensor by default
  cfg.monitors[0].pulsesPerUnit = 1; // Default: 1 pulse per revolution/gallon
  cfg.monitors[0].hallEffectType = HALL_EFFECT_UNIPOLAR; // Default: unipolar sensor
  cfg.monitors[0].hallEffectDetection = HALL_DETECT_PULSE; // Default: pulse counting method
  cfg.monitors[0].pulseSampleDurationMs = RPM_SAMPLE_DURATION_MS; // Default: 60 seconds
  cfg.monitors[0].pulseAccumulatedMode = false; // Default: single sample mode
  cfg.monitors[0].alarmsEnabled = false; // No alarms until explicitly configured
  cfg.monitors[0].highAlarmThreshold = 1e9f;  // Inert default — unreachable for any unit
  cfg.monitors[0].lowAlarmThreshold = -1e9f;  // Inert default — unreachable for any unit
  cfg.monitors[0].hysteresisValue = 2.0f; // 2 unit hysteresis band
  cfg.monitors[0].enableDailyReport = true;
  cfg.monitors[0].enableAlarmSms = false; // No SMS until explicitly configured
  cfg.monitors[0].enableServerUpload = true;
  cfg.monitors[0].reportThreshold = DEFAULT_LEVEL_CHANGE_THRESHOLD; // 0 = change-based telemetry off
  cfg.monitors[0].relayTargetClient[0] = '\0'; // No relay target by default
  cfg.monitors[0].relayMask = 0; // No relays triggered by default
  cfg.monitors[0].relayTrigger = RELAY_TRIGGER_ANY; // Default: trigger on any alarm
  cfg.monitors[0].relayMode = RELAY_MODE_MOMENTARY; // Default: momentary activation
  // Default: all relays use 30 minutes (0 = use default)
  for (uint8_t r = 0; r < 4; ++r) {
    cfg.monitors[0].relayMomentarySeconds[r] = 0;
  }
  cfg.monitors[0].digitalTrigger[0] = '\0'; // Not a digital sensor by default
  strlcpy(cfg.monitors[0].digitalSwitchMode, "NO", sizeof(cfg.monitors[0].digitalSwitchMode)); // Default: normally-open
  cfg.monitors[0].currentLoopType = CURRENT_LOOP_PRESSURE; // Default: pressure sensor (most common)
  cfg.monitors[0].sensorMountHeight = 0.0f; // Default: sensor at tank bottom
  cfg.monitors[0].sensorRangeMin = 0.0f;    // Default: 0 (e.g., 0 PSI or 0 meters)
  cfg.monitors[0].sensorRangeMax = 5.0f;    // Default: 5 (e.g., 5 PSI for typical pressure sensor)
  strlcpy(cfg.monitors[0].sensorRangeUnit, "PSI", sizeof(cfg.monitors[0].sensorRangeUnit)); // Default: PSI
  cfg.monitors[0].loopPowerEnabled = true;  // Default: DAC loop power on (2-wire transmitter on channel terminals)
  cfg.monitors[0].loopPowerMode = LOOP_POWER_MODE_DAC; // Default: 11V DAC (PWM selectable for 12-24V rails)
  cfg.monitors[0].loopPowerPwmChannel = 0;  // PWM mode only: P1
  cfg.monitors[0].loopPowerWarmup = 3000;   // Default: 3000ms stabilization delay
  cfg.monitors[0].loopPowerSampleDelay = 300; // Default: 300ms sensor read/debounce delay
  cfg.monitors[0].sensorMinVoltage = 10.0f; // Default: 10V transmitter minimum (Dwyer 626 class)
  cfg.monitors[0].analogVoltageMin = 0.0f;  // Default: 0V (for 0-10V sensors)
  cfg.monitors[0].analogVoltageMax = 10.0f; // Default: 10V (for 0-10V sensors)
  cfg.monitors[0].fluidType = FLUID_WATER;       // Default fluid: water (SG 1.0)
  cfg.monitors[0].fluidSpecificGravity = 0.0f;   // 0 = use preset for fluidType
  cfg.monitors[0].hasLearnedCalibration = false; // No server-pushed calibration yet
  cfg.monitors[0].calSlope = 0.0f;
  cfg.monitors[0].calOffset = 0.0f;
  cfg.monitors[0].calTempCoef = 0.0f;
  cfg.monitors[0].calTempF = 0.0f;
  cfg.monitors[0].calVersion = 0;
  strlcpy(cfg.monitors[0].measurementUnit, "inches", sizeof(cfg.monitors[0].measurementUnit)); // Default: inches
  cfg.monitors[0].expectedPulseRate = 0.0f; // Default: not configured (0 = no baseline)
  cfg.monitors[0].stuckDetectionEnabled = false; // Default: off (opt-in via config)
  // Tank unload tracking defaults (disabled)
  cfg.monitors[0].trackUnloads = false;     // Default: not a fill-and-empty tank
  cfg.monitors[0].unloadEmptyHeight = UNLOAD_DEFAULT_EMPTY_HEIGHT; // Default empty reading
  cfg.monitors[0].unloadDropThreshold = 0.0f; // Default: use percentage instead
  cfg.monitors[0].unloadDropPercent = UNLOAD_DEFAULT_DROP_PERCENT; // Default: 50% drop = unload
  cfg.monitors[0].unloadAlarmSms = false;   // Default: no SMS on unload
  cfg.monitors[0].unloadAlarmEmail = true;  // Default: include in email summary
  
  // Clear button defaults (disabled)
  cfg.clearButtonPin = -1;           // -1 = disabled
  cfg.clearButtonActiveHigh = false; // Active LOW with pullup (button connects to GND)
  
  // Power saving defaults (grid-tied, no special power saving)
  cfg.solarPowered = false;          // false = grid-tied (default)
  
  // I2C address defaults
  cfg.currentLoopI2cAddress = CURRENT_LOOP_I2C_ADDRESS; // Default 0x64
  
  // Solar/Battery charger monitoring defaults (disabled)
  // Requires: Arduino Opta with RS485 (Opta WiFi AFX00002 or Opta RS485 AFX00001),
  // Morningstar MRC-1 adapter, and SunSaver MPPT
  cfg.solarCharger.enabled = false;                          // Disabled by default
  cfg.solarCharger.modbusSlaveId = SOLAR_DEFAULT_SLAVE_ID;   // Default: 1
  cfg.solarCharger.modbusBaudRate = SOLAR_DEFAULT_BAUD_RATE; // Default: 9600
  cfg.solarCharger.modbusTimeoutMs = SOLAR_DEFAULT_TIMEOUT_MS; // Default: 1000ms (begin() floors to 500ms min)
  cfg.solarCharger.pollIntervalSec = SOLAR_DEFAULT_POLL_INTERVAL_SEC; // Default: 60s
  cfg.solarCharger.batteryLowVoltage = BATTERY_VOLTAGE_LOW;  // Default: 11.8V
  cfg.solarCharger.batteryCriticalVoltage = BATTERY_VOLTAGE_CRITICAL; // Default: 11.5V
  cfg.solarCharger.batteryHighVoltage = BATTERY_VOLTAGE_HIGH; // Default: 14.8V
  cfg.solarCharger.alertOnLowBattery = true;                 // Send alerts for low battery
  cfg.solarCharger.alertOnFault = false;                     // Disabled until SunSaver fault register addresses are bench-verified (2026-04-22)
  cfg.solarCharger.alertOnCommFailure = false;               // Don't alert on comm failures (too noisy)
  cfg.solarCharger.includeInDailyReport = true;              // Include in daily report
  
  // Battery voltage monitoring defaults (Notecard direct to battery)
  // Requires: Notecard VIN wired directly to 12V battery (not through 5V regulator)
  initBatteryConfig(&cfg.batteryMonitor, BATTERY_TYPE_AGM, 12);
  cfg.batteryMonitor.enabled = false;                        // Disabled by default
  
  // Analog Vin voltage divider defaults (disabled)
  // Requires: External resistor divider wired from battery to an Opta analog input
  initVinMonitorConfig(&cfg.vinMonitor);                     // Disabled by default
  
  // Solar-Only (No Battery) mode defaults (disabled)
  initSolarOnlyConfig(&cfg.solarOnlyConfig);                 // Disabled by default
}

// ============================================================================
// Monitor Config Parsing Helpers
// ============================================================================
// Shared by loadConfigFromFlash() and applyConfigUpdate() to eliminate
// ~150 lines of duplicated per-monitor JSON field parsing.
//
// Usage:
//   loadConfigFromFlash:  initMonitorDefaults(mon, i);  parseMonitorFromJson(mon, t, i);
//   applyConfigUpdate:    parseMonitorFromJson(mon, t, i);  // keeps existing values
// ============================================================================

/**
 * Initialize a MonitorConfig with sensible defaults before JSON parsing.
 * Called during loadConfigFromFlash; not needed for applyConfigUpdate
 * (which preserves existing values for absent fields).
 */
static void initMonitorDefaults(MonitorConfig &mon, uint8_t index) {
  // Identity
  mon.id = 'A' + index;
  strlcpy(mon.name, "Tank", sizeof(mon.name));
  mon.contents[0] = '\0';
  mon.sensorIndex = index + 1;
  mon.userNumber = 0;
  mon.objectType = OBJECT_TANK;

  // Sensor hardware
  mon.sensorInterface = SENSOR_ANALOG;
  mon.primaryPin = 0;
  mon.secondaryPin = -1;
  mon.currentLoopChannel = -1;
  mon.pulsePin = -1;
  mon.pulsesPerUnit = 1;
  mon.hallEffectType = HALL_EFFECT_UNIPOLAR;
  mon.hallEffectDetection = HALL_DETECT_PULSE;
  mon.pulseSampleDurationMs = RPM_SAMPLE_DURATION_MS;
  mon.pulseAccumulatedMode = false;
  mon.expectedPulseRate = 0.0f;

  // Alarm thresholds
  mon.alarmsEnabled = false; // No alarms until explicitly configured
  mon.highAlarmThreshold = 1e9f;  // Inert default — unreachable for any unit
  mon.lowAlarmThreshold = -1e9f;  // Inert default — unreachable for any unit
  mon.hysteresisValue = 2.0f;

  // Notifications
  mon.enableDailyReport = true;
  mon.enableAlarmSms = false; // No SMS until explicitly configured
  mon.enableServerUpload = true;
  mon.reportThreshold = DEFAULT_LEVEL_CHANGE_THRESHOLD; // 0 = change-based telemetry off

  // Relay control
  mon.relayTargetClient[0] = '\0';
  mon.relayMask = 0;
  mon.relayTrigger = RELAY_TRIGGER_ANY;
  mon.relayMode = RELAY_MODE_MOMENTARY;
  for (uint8_t r = 0; r < 4; ++r) {
    mon.relayMomentarySeconds[r] = 0;
  }

  // Digital sensor
  mon.digitalTrigger[0] = '\0';
  strlcpy(mon.digitalSwitchMode, "NO", sizeof(mon.digitalSwitchMode));

  // Current loop
  mon.currentLoopType = CURRENT_LOOP_PRESSURE;
  mon.sensorMountHeight = 0.0f;

  // Sensor range
  mon.sensorRangeMin = 0.0f;
  mon.sensorRangeMax = 5.0f;
  strlcpy(mon.sensorRangeUnit, "PSI", sizeof(mon.sensorRangeUnit));
  mon.loopPowerEnabled = true;  // Default: DAC loop power on (2-wire transmitter on channel terminals)
  mon.loopPowerMode = LOOP_POWER_MODE_DAC; // Default: 11V DAC (PWM selectable for 12-24V rails)
  mon.loopPowerPwmChannel = 0;  // PWM mode only: P1
  mon.loopPowerWarmup = 3000;   // Default: 3000ms stabilization delay
  mon.loopPowerSampleDelay = 300; // Default: 300ms sensor read/debounce delay
  mon.sensorMinVoltage = 10.0f; // Default: 10V transmitter minimum (Dwyer 626 class)
  mon.analogVoltageMin = 0.0f;
  mon.analogVoltageMax = 10.0f;

  // Fluid characterization defaults (water, no manual SG override)
  mon.fluidType = FLUID_WATER;
  mon.fluidSpecificGravity = 0.0f;
  mon.hasLearnedCalibration = false;
  mon.calSlope = 0.0f;
  mon.calOffset = 0.0f;
  mon.calTempCoef = 0.0f;
  mon.calTempF = 0.0f;
  mon.calVersion = 0;

  // Stuck sensor detection
  mon.stuckDetectionEnabled = true;
  // Unload tracking
  mon.trackUnloads = false;
  mon.unloadEmptyHeight = UNLOAD_DEFAULT_EMPTY_HEIGHT;
  mon.unloadDropThreshold = 0.0f;
  mon.unloadDropPercent = UNLOAD_DEFAULT_DROP_PERCENT;
  mon.unloadAlarmSms = false;
  mon.unloadAlarmEmail = true;
}

/**
 * Parse monitor configuration fields from a JSON object into a MonitorConfig.
 * Uses "update if present" semantics: fields absent from JSON are left unchanged.
 * This allows the same function to serve both:
 *   - loadConfigFromFlash: MonitorConfig is pre-initialized via initMonitorDefaults()
 *   - applyConfigUpdate:   MonitorConfig already holds live values
 *
 * Supports both old and new JSON field name variants for backwards compatibility:
 *   sensorInterface / sensor,  pulsePin / rpmPin,  pulsesPerUnit / pulsesPerRev,
 *   pulseSampleDurationMs / rpmSampleDurationMs,  pulseAccumulatedMode / rpmAccumulatedMode
 */
static void parseMonitorFromJson(MonitorConfig &mon, JsonObjectConst t, uint8_t index) {
  // ---- Identity ----
  const char *idStr = t["id"].as<const char *>();
  if (idStr) mon.id = idStr[0];

  const char *nameStr = t["name"].as<const char *>();
  if (nameStr) strlcpy(mon.name, nameStr, sizeof(mon.name));

  const char *contentsStr = t["contents"].as<const char *>();
  if (contentsStr) strlcpy(mon.contents, contentsStr, sizeof(mon.contents));

  if (t["number"].is<uint8_t>()) mon.sensorIndex = t["number"].as<uint8_t>();
  if (t["userNumber"].is<uint8_t>()) mon.userNumber = t["userNumber"].as<uint8_t>();

  // Object type (what is being monitored)
  const char *objType = t["monitorType"].as<const char *>();
  if (objType) {
    if (strcmp(objType, "engine") == 0)      mon.objectType = OBJECT_ENGINE;
    else if (strcmp(objType, "pump") == 0)   mon.objectType = OBJECT_PUMP;
    else if (strcmp(objType, "gas") == 0)    mon.objectType = OBJECT_GAS;
    else if (strcmp(objType, "flow") == 0)   mon.objectType = OBJECT_FLOW;
    else if (strcmp(objType, "rpm") == 0)    mon.objectType = OBJECT_ENGINE;
    else                                     mon.objectType = OBJECT_TANK;
  }

  // ---- Sensor interface ----
  const char *sensor = t["sensor"].as<const char *>();
  if (sensor) {
    if (strcmp(sensor, "digital") == 0) {
      mon.sensorInterface = SENSOR_DIGITAL;
    } else if (strcmp(sensor, "current") == 0 || strcmp(sensor, "currentLoop") == 0) {
      mon.sensorInterface = SENSOR_CURRENT_LOOP;
    } else if (strcmp(sensor, "rpm") == 0 || strcmp(sensor, "pulse") == 0) {
      mon.sensorInterface = SENSOR_PULSE;
    } else {
      mon.sensorInterface = SENSOR_ANALOG;
    }
  }

  // ---- Pin assignments ----
  if (t["primaryPin"].is<int>()) {
    mon.primaryPin = t["primaryPin"].as<int>();
  } else if (mon.sensorInterface == SENSOR_DIGITAL && mon.primaryPin <= 0) {
    // Default digital sensor to pin 2 when not explicitly configured
    mon.primaryPin = 2;
  }
  if (t["secondaryPin"].is<int>()) mon.secondaryPin = t["secondaryPin"].as<int>();
  if (t["loopChannel"].is<int>()) mon.currentLoopChannel = t["loopChannel"].as<int>();

  if (t["rpmPin"].is<int>()) {
    mon.pulsePin = t["rpmPin"].as<int>();
  }

  if (t["pulsesPerRev"].is<uint8_t>()) {
    mon.pulsesPerUnit = max((uint8_t)1, t["pulsesPerRev"].as<uint8_t>());
  }

  // ---- Hall effect config ----
  const char *hallType = t["hallEffectType"].as<const char *>();
  if (hallType) {
    if (strcmp(hallType, "bipolar") == 0)        mon.hallEffectType = HALL_EFFECT_BIPOLAR;
    else if (strcmp(hallType, "omnipolar") == 0)  mon.hallEffectType = HALL_EFFECT_OMNIPOLAR;
    else if (strcmp(hallType, "analog") == 0)     mon.hallEffectType = HALL_EFFECT_ANALOG;
    else                                          mon.hallEffectType = HALL_EFFECT_UNIPOLAR;
  }

  const char *hallDetect = t["hallEffectDetection"].as<const char *>();
  if (hallDetect) {
    if (strcmp(hallDetect, "time") == 0) mon.hallEffectDetection = HALL_DETECT_TIME_BASED;
    else                                 mon.hallEffectDetection = HALL_DETECT_PULSE;
  }

  // ---- Pulse sampling ----
  if (t["rpmSampleDurationMs"].is<uint32_t>()) {
    mon.pulseSampleDurationMs = t["rpmSampleDurationMs"].as<uint32_t>();
  }

  if (t["rpmAccumulatedMode"].is<bool>()) {
    mon.pulseAccumulatedMode = t["rpmAccumulatedMode"].as<bool>();
  }

  if (t["expectedPulseRate"].is<float>()) mon.expectedPulseRate = t["expectedPulseRate"].as<float>();

  // ---- Alarm thresholds ----
  if (t["alarmsEnabled"].is<bool>()) {
    mon.alarmsEnabled = t["alarmsEnabled"].as<bool>();
  } else {
    // Legacy configs: infer alarmsEnabled from presence of threshold fields
    mon.alarmsEnabled = t["highAlarm"].is<float>() || t["lowAlarm"].is<float>();
  }
  if (t["highAlarm"].is<float>()) mon.highAlarmThreshold = t["highAlarm"].as<float>();
  if (t["lowAlarm"].is<float>()) mon.lowAlarmThreshold = t["lowAlarm"].as<float>();
  if (t["hysteresis"].is<float>()) {
    float hysteresis = t["hysteresis"].as<float>();
    mon.hysteresisValue = (hysteresis >= 0.0f) ? hysteresis : 0.0f;
  }

  // ---- Notification flags ----
  if (t["daily"].is<bool>()) mon.enableDailyReport = t["daily"].as<bool>();
  if (t["alarmSms"].is<bool>()) mon.enableAlarmSms = t["alarmSms"].as<bool>();
  if (t["upload"].is<bool>()) mon.enableServerUpload = t["upload"].as<bool>();

  // ---- Change-based telemetry threshold (monitor's own unit; 0 = disabled) ----
  if (t["reportThreshold"].is<float>()) {
    float rt = t["reportThreshold"].as<float>();
    mon.reportThreshold = (rt > 0.0f) ? rt : 0.0f;
  }

  // ---- Relay control ----
  const char *relayTarget = t["relayTargetClient"].as<const char *>();
  if (relayTarget) strlcpy(mon.relayTargetClient, relayTarget, sizeof(mon.relayTargetClient));

  if (t["relayMask"].is<uint8_t>()) mon.relayMask = t["relayMask"].as<uint8_t>();

  const char *relayTriggerStr = t["relayTrigger"].as<const char *>();
  if (relayTriggerStr) {
    if (strcmp(relayTriggerStr, "high") == 0)       mon.relayTrigger = RELAY_TRIGGER_HIGH;
    else if (strcmp(relayTriggerStr, "low") == 0)    mon.relayTrigger = RELAY_TRIGGER_LOW;
    else                                             mon.relayTrigger = RELAY_TRIGGER_ANY;
  }

  const char *relayModeStr = t["relayMode"].as<const char *>();
  if (relayModeStr) {
    if (strcmp(relayModeStr, "until_clear") == 0)       mon.relayMode = RELAY_MODE_UNTIL_CLEAR;
    else if (strcmp(relayModeStr, "manual_reset") == 0)  mon.relayMode = RELAY_MODE_MANUAL_RESET;
    else                                                 mon.relayMode = RELAY_MODE_MOMENTARY;
  }

  if (!t["relayMomentaryDurations"].isNull()) {
    JsonArrayConst durations = t["relayMomentaryDurations"].as<JsonArrayConst>();
    for (uint8_t r = 0; r < 4 && r < durations.size(); r++) {
      uint16_t dur = durations[r].as<uint16_t>();
      mon.relayMomentarySeconds[r] = (dur > 86400) ? (uint16_t)86400 : dur;
    }
  }

  // Max ON duration safety timeout for MANUAL_RESET mode (0 = no limit)
  mon.relayMaxOnSeconds = t["relayMaxOnSeconds"] | (uint32_t)0;
  if (mon.relayMaxOnSeconds > 604800) mon.relayMaxOnSeconds = 604800;  // Cap at 7 days

  // ---- Digital sensor ----
  const char *digitalTriggerStr = t["digitalTrigger"].as<const char *>();
  if (digitalTriggerStr) strlcpy(mon.digitalTrigger, digitalTriggerStr, sizeof(mon.digitalTrigger));

  const char *digitalSwitchModeStr = t["digitalSwitchMode"].as<const char *>();
  if (digitalSwitchModeStr) {
    if (strcmp(digitalSwitchModeStr, "NC") == 0) {
      strlcpy(mon.digitalSwitchMode, "NC", sizeof(mon.digitalSwitchMode));
    } else {
      strlcpy(mon.digitalSwitchMode, "NO", sizeof(mon.digitalSwitchMode));
    }
  }

  // ---- Current loop / sensor calibration ----
  const char *currentLoopTypeStr = t["currentLoopType"].as<const char *>();
  if (currentLoopTypeStr) {
    if (strcmp(currentLoopTypeStr, "ultrasonic") == 0)  mon.currentLoopType = CURRENT_LOOP_ULTRASONIC;
    else                                                mon.currentLoopType = CURRENT_LOOP_PRESSURE;
  }

  if (t["sensorMountHeight"].is<float>()) {
    mon.sensorMountHeight = fmaxf(0.0f, t["sensorMountHeight"].as<float>());
  }

  // ---- Sensor loop power (v2.1.0 DAC; v2.1.3 adds selectable PWM mode) ----
  // Key precedence / migration:
  //   1. "loopPowerMode" ("dac"/"pwm") — v2.1.3+ servers.
  //   2. legacy "pwmGating*" keys with NO loopPower* keys — pre-2.1.0 config: those
  //      installations are physically wired through a P1-P4 transistor, so they migrate
  //      to PWM mode with their original gating channel preserved.
  //   3. "loopPowerEnabled" with no mode key — v2.1.0-2.1.2 config: DAC mode (rewired era).
  if (t.containsKey("loopPowerEnabled")) {
    mon.loopPowerEnabled = t["loopPowerEnabled"].as<bool>();
  } else if (t.containsKey("pwmGatingEnabled")) {
    mon.loopPowerEnabled = t["pwmGatingEnabled"].as<bool>();
    mon.loopPowerMode = LOOP_POWER_MODE_PWM; // pre-2.1.0 wiring is transistor-gated
  }
  const char *lpModeStr = t["loopPowerMode"].as<const char *>();
  if (lpModeStr) {
    mon.loopPowerMode = (strcmp(lpModeStr, "pwm") == 0) ? LOOP_POWER_MODE_PWM : LOOP_POWER_MODE_DAC;
  }
  if (t["loopPowerPwmChannel"].is<int>()) {
    mon.loopPowerPwmChannel = t["loopPowerPwmChannel"].as<int>();
  } else if (t["pwmGatingChannel"].is<int>()) {
    mon.loopPowerPwmChannel = t["pwmGatingChannel"].as<int>();
  }
  if (t["loopPowerWarmup"].is<uint32_t>()) {
    mon.loopPowerWarmup = t["loopPowerWarmup"].as<uint32_t>();
  } else if (t["pwmGatingWarmup"].is<uint32_t>()) {
    mon.loopPowerWarmup = t["pwmGatingWarmup"].as<uint32_t>();
  }
  if (t["loopPowerSampleDelay"].is<uint16_t>()) {
    mon.loopPowerSampleDelay = t["loopPowerSampleDelay"].as<uint16_t>();
  } else if (t["pwmGatingSampleDelay"].is<uint16_t>()) {
    mon.loopPowerSampleDelay = t["pwmGatingSampleDelay"].as<uint16_t>();
  }
  if (t["sensorMinVoltage"].is<float>()) {
    float smv = t["sensorMinVoltage"].as<float>();
    if (smv >= 0.0f && smv <= 30.0f) mon.sensorMinVoltage = smv;
  }

  // ---- Sensor range ----
  if (t["sensorRangeMin"].is<float>()) mon.sensorRangeMin = t["sensorRangeMin"].as<float>();
  if (t["sensorRangeMax"].is<float>()) mon.sensorRangeMax = t["sensorRangeMax"].as<float>();

  const char *rangeUnitStr = t["sensorRangeUnit"].as<const char *>();
  if (rangeUnitStr) strlcpy(mon.sensorRangeUnit, rangeUnitStr, sizeof(mon.sensorRangeUnit));

  // ---- Fluid characterization (liquid tanks only; ignored for OBJECT_GAS / RPM / flow) ----
  // Accept either a preset name ("diesel", "gasoline", ...) or numeric enum value.
  const char *fluidTypeStr = t["fluidType"].as<const char *>();
  if (fluidTypeStr) {
    mon.fluidType = parseFluidTypeName(fluidTypeStr);
  } else if (t["fluidType"].is<uint8_t>()) {
    mon.fluidType = (FluidType)t["fluidType"].as<uint8_t>();
  }
  if (t["fluidSpecificGravity"].is<float>()) {
    float sg = t["fluidSpecificGravity"].as<float>();
    // Reject implausible values silently; SG between 0.3 and 2.0 covers anything realistic.
    if (sg >= 0.3f && sg <= 2.0f) {
      mon.fluidSpecificGravity = sg;
    } else if (sg == 0.0f) {
      mon.fluidSpecificGravity = 0.0f;  // 0 = use preset table value
    }
  }

  // ---- Server-pushed learned calibration (current-loop sensors) ----
  // The server fits the regression and pushes the coefficients (plus the version cv and the
  // temperature it used) so the client applies the same calibrated level locally — keeping
  // the client's alarm thresholds aligned with the server's calibrated display.
  if (t["calHasCal"].is<bool>() && t["calHasCal"].as<bool>()) {
    mon.hasLearnedCalibration = true;
    mon.calSlope = t["calSlope"] | 0.0f;
    mon.calOffset = t["calOffset"] | 0.0f;
    mon.calTempCoef = t["calTempCoef"] | 0.0f;
    mon.calTempF = t["calTempF"] | 0.0f;
    mon.calVersion = t["calVersion"] | (uint32_t)0;
  } else {
    mon.hasLearnedCalibration = false;
    mon.calSlope = 0.0f;
    mon.calOffset = 0.0f;
    mon.calTempCoef = 0.0f;
    mon.calTempF = 0.0f;
    mon.calVersion = 0;
  }

  // ---- Measurement unit (for display/reporting) ----
  // Explicit field takes priority; otherwise derive from object type and sensor config
  const char *muStr = t["measurementUnit"].as<const char *>();
  if (muStr && muStr[0] != '\0') {
    strlcpy(mon.measurementUnit, muStr, sizeof(mon.measurementUnit));
  } else if (mon.measurementUnit[0] == '\0' || mon.objectType != OBJECT_TANK) {
    // Derive from context if not already set, or if non-tank type still has default "inches"
    switch (mon.objectType) {
      case OBJECT_GAS:
        // Gas pressure: use sensor range unit (PSI, bar, etc.), normalized to lowercase
        if (mon.sensorRangeUnit[0] != '\0') {
          strlcpy(mon.measurementUnit, mon.sensorRangeUnit, sizeof(mon.measurementUnit));
          for (char *p = mon.measurementUnit; *p; ++p) *p = tolower((unsigned char)*p);
        } else {
          strlcpy(mon.measurementUnit, "psi", sizeof(mon.measurementUnit));
        }
        break;
      case OBJECT_ENGINE:
        strlcpy(mon.measurementUnit, "rpm", sizeof(mon.measurementUnit));
        break;
      case OBJECT_FLOW:
        strlcpy(mon.measurementUnit, "gpm", sizeof(mon.measurementUnit));
        break;
      default:
        // Tank and others: use sensor range unit if non-tank, otherwise inches
        if (mon.sensorInterface == SENSOR_CURRENT_LOOP && mon.sensorRangeUnit[0] != '\0'
            && strcmp(mon.sensorRangeUnit, "PSI") != 0) {
          // Current loop with non-default range unit
          strlcpy(mon.measurementUnit, mon.sensorRangeUnit, sizeof(mon.measurementUnit));
        }
        // For sensors with PSI pressure sensors, leave empty — server converts PSI→inches
        break;
    }
  }

  // ---- Analog voltage range ----
  if (t["analogVoltageMin"].is<float>()) mon.analogVoltageMin = t["analogVoltageMin"].as<float>();
  if (t["analogVoltageMax"].is<float>()) mon.analogVoltageMax = t["analogVoltageMax"].as<float>();

  // ---- Stuck sensor detection ----
  if (t["stuckDetection"].is<bool>()) mon.stuckDetectionEnabled = t["stuckDetection"].as<bool>();

  // ---- Unload tracking ----
  if (t["trackUnloads"].is<bool>()) mon.trackUnloads = t["trackUnloads"].as<bool>();
  if (t["unloadEmptyHeight"].is<float>()) {
    mon.unloadEmptyHeight = fmaxf(0.0f, t["unloadEmptyHeight"].as<float>());
  }
  if (t["unloadDropThreshold"].is<float>()) {
    mon.unloadDropThreshold = fmaxf(0.0f, t["unloadDropThreshold"].as<float>());
  }
  if (t["unloadDropPercent"].is<float>()) {
    float pct = t["unloadDropPercent"].as<float>();
    mon.unloadDropPercent = constrain(pct, 10.0f, 95.0f);
  }
  if (t["unloadAlarmSms"].is<bool>()) mon.unloadAlarmSms = t["unloadAlarmSms"].as<bool>();
  if (t["unloadAlarmEmail"].is<bool>()) mon.unloadAlarmEmail = t["unloadAlarmEmail"].as<bool>();
}

static void sanitizeSolarConfig(SolarConfig &sc) {
  // modbusSlaveId: 1..247 (reject 0 broadcast and >247)
  if (sc.modbusSlaveId == 0 || sc.modbusSlaveId > 247) {
    sc.modbusSlaveId = SOLAR_DEFAULT_SLAVE_ID;
  }
  // modbusBaudRate: allowlist {9600, 19200, 38400, 57600, 115200}
  if (sc.modbusBaudRate != 9600 && sc.modbusBaudRate != 19200 &&
      sc.modbusBaudRate != 38400 && sc.modbusBaudRate != 57600 &&
      sc.modbusBaudRate != 115200) {
    sc.modbusBaudRate = SOLAR_DEFAULT_BAUD_RATE;
  }
  // pollIntervalSec: floor at 5s to avoid bus saturation, ceiling at 3600
  if (sc.pollIntervalSec < 5) sc.pollIntervalSec = 5;
  if (sc.pollIntervalSec > 3600) sc.pollIntervalSec = 3600;
  // battery thresholds ordering: Critical < Low < High
  if (sc.batteryCriticalVoltage >= sc.batteryLowVoltage || sc.batteryLowVoltage >= sc.batteryHighVoltage) {
    Serial.println(F("WARNING: Solar battery thresholds out of order; using defaults"));
    sc.batteryLowVoltage = BATTERY_VOLTAGE_LOW;
    sc.batteryCriticalVoltage = BATTERY_VOLTAGE_CRITICAL;
    sc.batteryHighVoltage = BATTERY_VOLTAGE_HIGH;
  }
  // modbusTimeoutMs floor of 500 ms (clamped in begin() but keep here for consistency)
  if (sc.modbusTimeoutMs < 500) sc.modbusTimeoutMs = 500;
  // ...and a ceiling of 4000 ms. A single realtime read tries both Modbus function codes
  // (up to 2 x timeout), and v2.0.43 wraps it in SOLAR_REALTIME_MAX_ATTEMPTS retries; capping
  // the timeout keeps the whole solar poll well under WATCHDOG_TIMEOUT_SECONDS (30 s) even on a
  // dead bus. A legitimate SunSaver/MRC-1 reply is sub-second, so 4 s is a generous ceiling.
  if (sc.modbusTimeoutMs > 4000) sc.modbusTimeoutMs = 4000;
}

static bool loadConfigFromFlash(ClientConfig &cfg) {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS file operations
    if (!mbedFS) return false;
    
    FILE *file = fopen("/cfg/client_config.json", "r");
    if (!file) {
      return false;
    }
    
    // Read file into buffer
    fseek(file, 0, SEEK_END);
    long fileSize = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    if (fileSize <= 0 || fileSize > (long)CLIENT_CONFIG_MAX_BYTES) {
      fclose(file);
      return false;
    }
    
    char *buffer = (char *)malloc(fileSize + 1);
    if (!buffer) {
      fclose(file);
      return false;
    }
    
    size_t bytesRead = fread(buffer, 1, fileSize, file);
    buffer[bytesRead] = '\0';
    fclose(file);
    
    std::unique_ptr<JsonDocument> docPtr(new JsonDocument());
    if (!docPtr) {
      free(buffer);
      return false;
    }
    JsonDocument &doc = *docPtr;
    DeserializationError err = deserializeJson(doc, buffer);
    free(buffer);
  #else
    // STM32duino file operations
    if (!LittleFS.exists(CLIENT_CONFIG_PATH)) {
      return false;
    }

    File file = LittleFS.open(CLIENT_CONFIG_PATH, "r");
    if (!file) {
      return false;
    }

    std::unique_ptr<JsonDocument> docPtr(new JsonDocument());
    if (!docPtr) {
      file.close();
      return false;
    }
    JsonDocument &doc = *docPtr;
    DeserializationError err = deserializeJson(doc, file);
    file.close();
  #endif

  if (err) {
    Serial.println(F("Config deserialization failed"));
    return false;
  }

  memset(&cfg, 0, sizeof(ClientConfig));

  // Config schema versioning: detect stale configs from older firmware
  cfg.configSchemaVersion = doc["configSchemaVersion"].is<int>() 
    ? (uint8_t)doc["configSchemaVersion"].as<int>() 
    : 0;
  if (cfg.configSchemaVersion != CONFIG_SCHEMA_VERSION) {
    Serial.print(F("Config schema mismatch: stored="));
    Serial.print(cfg.configSchemaVersion);
    Serial.print(F(" expected="));
    Serial.println(CONFIG_SCHEMA_VERSION);
    // Continue loading — fields absent in older schema get safe defaults from memset(0)
    // The config will be re-saved with the current schema version on next persist
    cfg.configSchemaVersion = CONFIG_SCHEMA_VERSION;
  }

  strlcpy(cfg.siteName, doc["site"].as<const char *>() ? doc["site"].as<const char *>() : "", sizeof(cfg.siteName));
  {
    // Kept whole or not at all: a UID cut short could be another client's id.
    const char *storedUid = doc["deviceUid"].as<const char *>() ? doc["deviceUid"].as<const char *>() : "";
    strlcpy(cfg.deviceUid, strlen(storedUid) < sizeof(cfg.deviceUid) ? storedUid : "", sizeof(cfg.deviceUid));
  }
  strlcpy(cfg.deviceLabel, doc["deviceLabel"].as<const char *>() ? doc["deviceLabel"].as<const char *>() : "", sizeof(cfg.deviceLabel));
  strlcpy(cfg.serverFleet, doc["serverFleet"].as<const char *>() ? doc["serverFleet"].as<const char *>() : "", sizeof(cfg.serverFleet));
  strlcpy(cfg.clientFleet, doc["clientFleet"].as<const char *>() ? doc["clientFleet"].as<const char *>() : "", sizeof(cfg.clientFleet));
  strlcpy(cfg.dailyEmail, doc["dailyEmail"].as<const char *>() ? doc["dailyEmail"].as<const char *>() : "", sizeof(cfg.dailyEmail));
  // Product UID: persisted so a remotely-configured UID survives reboot
  strlcpy(cfg.productUid, doc["productUid"].as<const char *>() ? doc["productUid"].as<const char *>() : "", sizeof(cfg.productUid));

  cfg.sampleSeconds = doc["sampleSeconds"].is<uint16_t>() ? doc["sampleSeconds"].as<uint16_t>() : DEFAULT_SAMPLE_SECONDS;
  cfg.reportHour = doc["reportHour"].is<uint8_t>() ? doc["reportHour"].as<uint8_t>() : DEFAULT_REPORT_HOUR;
  cfg.reportMinute = doc["reportMinute"].is<uint8_t>() ? doc["reportMinute"].as<uint8_t>() : DEFAULT_REPORT_MINUTE;
  
  // Load clear button configuration
  cfg.clearButtonPin = doc["clearButtonPin"].is<int>() ? doc["clearButtonPin"].as<int8_t>() : -1;
  cfg.clearButtonActiveHigh = doc["clearButtonActiveHigh"].is<bool>() ? doc["clearButtonActiveHigh"].as<bool>() : false;
  
  // Load power saving configuration
  cfg.solarPowered = doc["solarPowered"].is<bool>() ? doc["solarPowered"].as<bool>() : false;
  
  // Load I2C address configuration (allows runtime override of compile-time default)
  cfg.currentLoopI2cAddress = doc["currentLoopI2cAddress"].is<int>() 
    ? (uint8_t)doc["currentLoopI2cAddress"].as<int>() 
    : CURRENT_LOOP_I2C_ADDRESS;

  // Load solar charger configuration (SunSaver MPPT via RS-485)
  JsonObject solarCfg = doc["solarCharger"].as<JsonObject>();
  if (solarCfg) {
    cfg.solarCharger.enabled = solarCfg["enabled"].is<bool>() ? solarCfg["enabled"].as<bool>() : false;
    cfg.solarCharger.modbusSlaveId = solarCfg["slaveId"].is<int>() ? (uint8_t)solarCfg["slaveId"].as<int>() : SOLAR_DEFAULT_SLAVE_ID;
    cfg.solarCharger.modbusBaudRate = solarCfg["baudRate"].is<int>() ? (uint16_t)solarCfg["baudRate"].as<int>() : SOLAR_DEFAULT_BAUD_RATE;
    cfg.solarCharger.modbusTimeoutMs = solarCfg["timeoutMs"].is<int>() ? (uint16_t)solarCfg["timeoutMs"].as<int>() : SOLAR_DEFAULT_TIMEOUT_MS;
    cfg.solarCharger.pollIntervalSec = solarCfg["pollIntervalSec"].is<int>() ? (uint16_t)solarCfg["pollIntervalSec"].as<int>() : SOLAR_DEFAULT_POLL_INTERVAL_SEC;
    cfg.solarCharger.batteryLowVoltage = solarCfg["batteryLowV"].is<float>() ? solarCfg["batteryLowV"].as<float>() : BATTERY_VOLTAGE_LOW;
    cfg.solarCharger.batteryCriticalVoltage = solarCfg["batteryCriticalV"].is<float>() ? solarCfg["batteryCriticalV"].as<float>() : BATTERY_VOLTAGE_CRITICAL;
    cfg.solarCharger.batteryHighVoltage = solarCfg["batteryHighV"].is<float>() ? solarCfg["batteryHighV"].as<float>() : BATTERY_VOLTAGE_HIGH;
    cfg.solarCharger.alertOnLowBattery = solarCfg["alertOnLow"].is<bool>() ? solarCfg["alertOnLow"].as<bool>() : true;
    cfg.solarCharger.alertOnFault = solarCfg["alertOnFault"].is<bool>() ? solarCfg["alertOnFault"].as<bool>() : false;
    cfg.solarCharger.alertOnCommFailure = solarCfg["alertOnCommFail"].is<bool>() ? solarCfg["alertOnCommFail"].as<bool>() : false;
    cfg.solarCharger.includeInDailyReport = solarCfg["includeInDaily"].is<bool>() ? solarCfg["includeInDaily"].as<bool>() : true;
  } else {
    // Default values if solarCharger object not present
    cfg.solarCharger.enabled = false;
    cfg.solarCharger.modbusSlaveId = SOLAR_DEFAULT_SLAVE_ID;
    cfg.solarCharger.modbusBaudRate = SOLAR_DEFAULT_BAUD_RATE;
    cfg.solarCharger.modbusTimeoutMs = SOLAR_DEFAULT_TIMEOUT_MS;
    cfg.solarCharger.pollIntervalSec = SOLAR_DEFAULT_POLL_INTERVAL_SEC;
    cfg.solarCharger.batteryLowVoltage = BATTERY_VOLTAGE_LOW;
    cfg.solarCharger.batteryCriticalVoltage = BATTERY_VOLTAGE_CRITICAL;
    cfg.solarCharger.batteryHighVoltage = BATTERY_VOLTAGE_HIGH;
    cfg.solarCharger.alertOnLowBattery = true;
    cfg.solarCharger.alertOnFault = false;
    cfg.solarCharger.alertOnCommFailure = false;
    cfg.solarCharger.includeInDailyReport = true;
  }
  
  // Sanitize and clamp loaded solar configuration (Task 1.3)
  sanitizeSolarConfig(cfg.solarCharger);

  // Load decoupled batteryConfig block (server v1.6.8+ generator).
  // Carries chemistry + nominal pack voltage; initBatteryConfig() computes
  // scaled thresholds. This is the single source of truth for battery setup.
  JsonObject batCfgNew = doc["batteryConfig"].as<JsonObject>();
  if (batCfgNew) {
    bool batEnabled = batCfgNew["enabled"].is<bool>() ? batCfgNew["enabled"].as<bool>() : true;
    BatteryType bt = batCfgNew["batteryType"].is<int>()
      ? (BatteryType)batCfgNew["batteryType"].as<int>()
      : BATTERY_TYPE_AGM;
    uint8_t nominalV = batCfgNew["nominalVoltage"].is<int>()
      ? (uint8_t)batCfgNew["nominalVoltage"].as<int>()
      : 12;
    initBatteryConfig(&cfg.batteryMonitor, bt, nominalV);
    cfg.batteryMonitor.enabled = batEnabled && (bt != BATTERY_TYPE_NONE);
    Serial.print(F("Battery config: type="));
    Serial.print(batteryTypeLabel(bt));
    Serial.print(F(" nominalV="));
    Serial.print(nominalV);
    Serial.print(F(" enabled="));
    Serial.println(cfg.batteryMonitor.enabled ? F("yes") : F("no"));
  } else {
    // No batteryConfig block — apply safe defaults (AGM 12V, monitoring disabled).
    initBatteryConfig(&cfg.batteryMonitor, BATTERY_TYPE_AGM, 12);
    cfg.batteryMonitor.enabled = false;
  }

  // Load analog Vin voltage divider configuration
  JsonObject vinCfg = doc["vinMonitor"].as<JsonObject>();
  if (vinCfg) {
    cfg.vinMonitor.enabled = vinCfg["enabled"].is<bool>() ? vinCfg["enabled"].as<bool>() : false;
    cfg.vinMonitor.analogPin = vinCfg["pin"].is<int>() ? (uint8_t)vinCfg["pin"].as<int>() : VIN_MONITOR_DEFAULT_PIN;
    cfg.vinMonitor.r1Kohm = vinCfg["r1Kohm"].is<float>() ? vinCfg["r1Kohm"].as<float>() : VIN_MONITOR_DEFAULT_R1_KOHM;
    cfg.vinMonitor.r2Kohm = vinCfg["r2Kohm"].is<float>() ? vinCfg["r2Kohm"].as<float>() : VIN_MONITOR_DEFAULT_R2_KOHM;
    cfg.vinMonitor.pollIntervalSec = vinCfg["pollIntervalSec"].is<int>() ? (uint16_t)vinCfg["pollIntervalSec"].as<int>() : VIN_MONITOR_DEFAULT_POLL_SEC;
    cfg.vinMonitor.includeInDailyReport = vinCfg["includeInDaily"].is<bool>() ? vinCfg["includeInDaily"].as<bool>() : true;
    // Validate pin range (A0-A7)
    if (cfg.vinMonitor.analogPin > 7) cfg.vinMonitor.analogPin = VIN_MONITOR_DEFAULT_PIN;
    // Validate resistor values
    if (cfg.vinMonitor.r1Kohm <= 0.0f) cfg.vinMonitor.r1Kohm = VIN_MONITOR_DEFAULT_R1_KOHM;
    if (cfg.vinMonitor.r2Kohm <= 0.0f) cfg.vinMonitor.r2Kohm = VIN_MONITOR_DEFAULT_R2_KOHM;
  } else {
    initVinMonitorConfig(&cfg.vinMonitor);
  }

  // Load solar-only (no battery) mode configuration
  JsonObject soCfg = doc["solarOnlyConfig"].as<JsonObject>();
  if (soCfg) {
    cfg.solarOnlyConfig.enabled = soCfg["enabled"].is<bool>() ? soCfg["enabled"].as<bool>() : false;
    cfg.solarOnlyConfig.startupDebounceVoltage = soCfg["startupDebounceVoltage"].is<float>() ? soCfg["startupDebounceVoltage"].as<float>() : SOLAR_ONLY_DEFAULT_DEBOUNCE_VOLTAGE;
    cfg.solarOnlyConfig.startupDebounceSec = soCfg["startupDebounceSec"].is<int>() ? (uint16_t)soCfg["startupDebounceSec"].as<int>() : SOLAR_ONLY_DEFAULT_DEBOUNCE_SEC;
    cfg.solarOnlyConfig.startupWarmupSec = soCfg["startupWarmupSec"].is<int>() ? (uint16_t)soCfg["startupWarmupSec"].as<int>() : SOLAR_ONLY_DEFAULT_WARMUP_SEC;
    cfg.solarOnlyConfig.sensorGateVoltage = soCfg["sensorGateVoltage"].is<float>() ? soCfg["sensorGateVoltage"].as<float>() : SOLAR_ONLY_DEFAULT_SENSOR_GATE_VOLTAGE;
    cfg.solarOnlyConfig.sunsetVoltage = soCfg["sunsetVoltage"].is<float>() ? soCfg["sunsetVoltage"].as<float>() : SOLAR_ONLY_DEFAULT_SUNSET_VOLTAGE;
    cfg.solarOnlyConfig.sunsetConfirmSec = soCfg["sunsetConfirmSec"].is<int>() ? (uint16_t)soCfg["sunsetConfirmSec"].as<int>() : SOLAR_ONLY_DEFAULT_SUNSET_CONFIRM_SEC;
    cfg.solarOnlyConfig.opportunisticReportHours = soCfg["opportunisticReportHours"].is<int>() ? (uint16_t)soCfg["opportunisticReportHours"].as<int>() : SOLAR_ONLY_DEFAULT_REPORT_HOURS;
    cfg.solarOnlyConfig.batteryFailureFallback = soCfg["batteryFailureFallback"].is<bool>() ? soCfg["batteryFailureFallback"].as<bool>() : false;
    cfg.solarOnlyConfig.batteryFailureThreshold = soCfg["batteryFailureThreshold"].is<int>() ? (uint8_t)soCfg["batteryFailureThreshold"].as<int>() : SOLAR_ONLY_DEFAULT_FAILURE_THRESHOLD;
  } else {
    initSolarOnlyConfig(&cfg.solarOnlyConfig);
  }

  // Load remote-tunable power thresholds (0.0 = use compile-time default)
  cfg.powerEcoEnterV = doc["powerEcoEnterV"].is<float>() ? doc["powerEcoEnterV"].as<float>() : 0.0f;
  cfg.powerLowEnterV = doc["powerLowEnterV"].is<float>() ? doc["powerLowEnterV"].as<float>() : 0.0f;
  cfg.powerCriticalEnterV = doc["powerCriticalEnterV"].is<float>() ? doc["powerCriticalEnterV"].as<float>() : 0.0f;
  cfg.powerEcoExitV = doc["powerEcoExitV"].is<float>() ? doc["powerEcoExitV"].as<float>() : 0.0f;
  cfg.powerLowExitV = doc["powerLowExitV"].is<float>() ? doc["powerLowExitV"].as<float>() : 0.0f;
  cfg.powerCriticalExitV = doc["powerCriticalExitV"].is<float>() ? doc["powerCriticalExitV"].as<float>() : 0.0f;

  // Load remote-tunable health check interval
  cfg.healthCheckBaseIntervalMs = doc["healthCheckBaseIntervalMs"].is<int>() 
    ? (uint32_t)doc["healthCheckBaseIntervalMs"].as<int>() 
    : 0;

  // Load config epoch timestamp
  cfg.configEpoch = doc["configEpoch"].is<int>() ? (uint32_t)doc["configEpoch"].as<int>() : 0;
  // The requests answered as this config's save knew them (see gChargerAnsweredKept)
  gChargerAnsweredKept = doc["chargerAnswered"].is<uint32_t>() ? doc["chargerAnswered"].as<uint32_t>() : 0;

  // Support both "sensors" (from server) and "monitors" (local config) array names
  JsonArray monitorsArray = doc["sensors"].as<JsonArray>();
  if (!monitorsArray) {
    monitorsArray = doc["monitors"].as<JsonArray>();
  }
  cfg.monitorCount = monitorsArray ? min<uint8_t>(monitorsArray.size(), MAX_MONITORS) : 0;

  for (uint8_t i = 0; i < cfg.monitorCount; ++i) {
    JsonObjectConst t = monitorsArray[i];
    initMonitorDefaults(cfg.monitors[i], i);
    parseMonitorFromJson(cfg.monitors[i], t, i);
  }

  // Warn about overlapping relay ownership (ambiguous timeout behavior)
  for (uint8_t i = 0; i < cfg.monitorCount; i++) {
    for (uint8_t j = i + 1; j < cfg.monitorCount; j++) {
      if (cfg.monitors[i].relayMask & cfg.monitors[j].relayMask) {
        Serial.print(F("WARNING: Monitors "));
        Serial.print(i);
        Serial.print(F(" and "));
        Serial.print(j);
        Serial.println(F(" share relay bits - timeout behavior may be ambiguous"));
      }
    }
  }

  return true;
#else
  return false; // Filesystem not available
#endif
}

static bool saveConfigToFlash(const ClientConfig &cfg) {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) return false;
  #endif
  
  std::unique_ptr<JsonDocument> docPtr(new JsonDocument());
  if (!docPtr) return false;
  JsonDocument &doc = *docPtr;

  doc["configSchemaVersion"] = cfg.configSchemaVersion;
  doc["site"] = cfg.siteName;
  doc["deviceUid"] = cfg.deviceUid;
  doc["deviceLabel"] = cfg.deviceLabel;
  doc["clientFleet"] = cfg.clientFleet;
  doc["serverFleet"] = cfg.serverFleet;
  // Product UID: persist to flash so a remotely-pushed UID survives reboot
  if (cfg.productUid[0] != '\0') {
    doc["productUid"] = cfg.productUid;
  }
  doc["sampleSeconds"] = cfg.sampleSeconds;
  doc["reportHour"] = cfg.reportHour;
  doc["reportMinute"] = cfg.reportMinute;
  doc["dailyEmail"] = cfg.dailyEmail;
  
  // Save clear button configuration
  doc["clearButtonPin"] = cfg.clearButtonPin;
  doc["clearButtonActiveHigh"] = cfg.clearButtonActiveHigh;
  
  // Save power saving configuration
  doc["solarPowered"] = cfg.solarPowered;
  
  // Save I2C address configuration
  doc["currentLoopI2cAddress"] = cfg.currentLoopI2cAddress;

  // Save solar charger configuration (SunSaver MPPT via RS-485)
  JsonObject solarCfg = doc["solarCharger"].to<JsonObject>();
  solarCfg["enabled"] = cfg.solarCharger.enabled;
  solarCfg["slaveId"] = cfg.solarCharger.modbusSlaveId;
  solarCfg["baudRate"] = cfg.solarCharger.modbusBaudRate;
  solarCfg["timeoutMs"] = cfg.solarCharger.modbusTimeoutMs;
  solarCfg["pollIntervalSec"] = cfg.solarCharger.pollIntervalSec;
  solarCfg["batteryLowV"] = cfg.solarCharger.batteryLowVoltage;
  solarCfg["batteryCriticalV"] = cfg.solarCharger.batteryCriticalVoltage;
  solarCfg["batteryHighV"] = cfg.solarCharger.batteryHighVoltage;
  solarCfg["alertOnLow"] = cfg.solarCharger.alertOnLowBattery;
  solarCfg["alertOnFault"] = cfg.solarCharger.alertOnFault;
  solarCfg["alertOnCommFail"] = cfg.solarCharger.alertOnCommFailure;
  solarCfg["includeInDaily"] = cfg.solarCharger.includeInDailyReport;

  // Save battery configuration (decoupled chemistry + nominal voltage).
  // Mirrors the schema produced by the server config generator so the loader's
  // single `batteryConfig` parser handles both server-pushed and flash-restored
  // configs.
  JsonObject batCfg = doc["batteryConfig"].to<JsonObject>();
  batCfg["enabled"] = cfg.batteryMonitor.enabled;
  batCfg["batteryType"] = (int)cfg.batteryMonitor.batteryType;
  batCfg["nominalVoltage"] = cfg.batteryMonitor.nominalVoltage;

  // Save analog Vin voltage divider configuration (I-25 fix v1.6.13).
  // applyConfigUpdate() applies inbound vinMonitor settings, so the save
  // path must mirror the loader to keep the round-trip durable.
  JsonObject vinCfg = doc["vinMonitor"].to<JsonObject>();
  vinCfg["enabled"] = cfg.vinMonitor.enabled;
  vinCfg["pin"] = cfg.vinMonitor.analogPin;
  vinCfg["r1Kohm"] = cfg.vinMonitor.r1Kohm;
  vinCfg["r2Kohm"] = cfg.vinMonitor.r2Kohm;
  vinCfg["pollIntervalSec"] = cfg.vinMonitor.pollIntervalSec;
  vinCfg["includeInDaily"] = cfg.vinMonitor.includeInDailyReport;

  // Save solar-only (no-battery) mode configuration (I-26 fix v1.6.13).
  // Same shape as the load/apply path so a server-pushed solarOnlyConfig
  // survives a reboot in offline-only deployments.
  JsonObject soCfg = doc["solarOnlyConfig"].to<JsonObject>();
  soCfg["enabled"] = cfg.solarOnlyConfig.enabled;
  soCfg["startupDebounceVoltage"] = cfg.solarOnlyConfig.startupDebounceVoltage;
  soCfg["startupDebounceSec"] = cfg.solarOnlyConfig.startupDebounceSec;
  soCfg["startupWarmupSec"] = cfg.solarOnlyConfig.startupWarmupSec;
  soCfg["sensorGateVoltage"] = cfg.solarOnlyConfig.sensorGateVoltage;
  soCfg["sunsetVoltage"] = cfg.solarOnlyConfig.sunsetVoltage;
  soCfg["sunsetConfirmSec"] = cfg.solarOnlyConfig.sunsetConfirmSec;
  soCfg["opportunisticReportHours"] = cfg.solarOnlyConfig.opportunisticReportHours;
  soCfg["batteryFailureFallback"] = cfg.solarOnlyConfig.batteryFailureFallback;
  soCfg["batteryFailureThreshold"] = cfg.solarOnlyConfig.batteryFailureThreshold;

  JsonArray sensors = doc["sensors"].to<JsonArray>();
  for (uint8_t i = 0; i < cfg.monitorCount; ++i) {
    JsonObject t = sensors.add<JsonObject>();
    char idBuffer[2] = {cfg.monitors[i].id, '\0'};
    t["id"] = idBuffer;
    t["name"] = cfg.monitors[i].name;
    if (cfg.monitors[i].contents[0] != '\0') {
      t["contents"] = cfg.monitors[i].contents;
    }
    t["number"] = cfg.monitors[i].sensorIndex;
    if (cfg.monitors[i].userNumber > 0) {
      t["userNumber"] = cfg.monitors[i].userNumber;
    }
    // Serialize object type (matches config generator key)
    switch (cfg.monitors[i].objectType) {
      case OBJECT_ENGINE: t["monitorType"] = "rpm"; break;
      case OBJECT_PUMP:   t["monitorType"] = "pump"; break;
      case OBJECT_GAS:    t["monitorType"] = "gas"; break;
      case OBJECT_FLOW:   t["monitorType"] = "flow"; break;
      default:            t["monitorType"] = "tank"; break;
    }
    switch (cfg.monitors[i].sensorInterface) {
      case SENSOR_DIGITAL: t["sensor"] = "digital"; break;
      case SENSOR_CURRENT_LOOP: t["sensor"] = "current"; break;
      case SENSOR_PULSE: t["sensor"] = "rpm"; break;
      default: t["sensor"] = "analog"; break;
    }
    t["primaryPin"] = cfg.monitors[i].primaryPin;
    t["secondaryPin"] = cfg.monitors[i].secondaryPin;
    t["loopChannel"] = cfg.monitors[i].currentLoopChannel;
    t["rpmPin"] = cfg.monitors[i].pulsePin;
    t["pulsesPerRev"] = cfg.monitors[i].pulsesPerUnit;
    // Save hall effect sensor type
    switch (cfg.monitors[i].hallEffectType) {
      case HALL_EFFECT_BIPOLAR: t["hallEffectType"] = "bipolar"; break;
      case HALL_EFFECT_OMNIPOLAR: t["hallEffectType"] = "omnipolar"; break;
      case HALL_EFFECT_ANALOG: t["hallEffectType"] = "analog"; break;
      case HALL_EFFECT_UNIPOLAR:
      default: t["hallEffectType"] = "unipolar"; break;
    }
    // Save hall effect detection method
    switch (cfg.monitors[i].hallEffectDetection) {
      case HALL_DETECT_TIME_BASED: t["hallEffectDetection"] = "time"; break;
      case HALL_DETECT_PULSE:
      default: t["hallEffectDetection"] = "pulse"; break;
    }
    // Save RPM sampling configuration
    t["rpmSampleDurationMs"] = cfg.monitors[i].pulseSampleDurationMs;
    t["rpmAccumulatedMode"] = cfg.monitors[i].pulseAccumulatedMode;
    if (cfg.monitors[i].expectedPulseRate > 0.0f) {
      t["expectedPulseRate"] = cfg.monitors[i].expectedPulseRate;
    }
    t["alarmsEnabled"] = cfg.monitors[i].alarmsEnabled;
    t["highAlarm"] = cfg.monitors[i].highAlarmThreshold;
    t["lowAlarm"] = cfg.monitors[i].lowAlarmThreshold;
    t["hysteresis"] = cfg.monitors[i].hysteresisValue;
    t["daily"] = cfg.monitors[i].enableDailyReport;
    t["alarmSms"] = cfg.monitors[i].enableAlarmSms;
    t["upload"] = cfg.monitors[i].enableServerUpload;
    t["reportThreshold"] = cfg.monitors[i].reportThreshold;
    // Save relay control settings
    t["relayTargetClient"] = cfg.monitors[i].relayTargetClient;
    t["relayMask"] = cfg.monitors[i].relayMask;
    // Save relay trigger condition as string
    switch (cfg.monitors[i].relayTrigger) {
      case RELAY_TRIGGER_HIGH: t["relayTrigger"] = "high"; break;
      case RELAY_TRIGGER_LOW: t["relayTrigger"] = "low"; break;
      default: t["relayTrigger"] = "any"; break;
    }
    // Save relay mode as string
    switch (cfg.monitors[i].relayMode) {
      case RELAY_MODE_UNTIL_CLEAR: t["relayMode"] = "until_clear"; break;
      case RELAY_MODE_MANUAL_RESET: t["relayMode"] = "manual_reset"; break;
      default: t["relayMode"] = "momentary"; break;
    }
    // Save per-relay momentary durations
    JsonArray durations = t["relayMomentaryDurations"].to<JsonArray>();
    for (uint8_t r = 0; r < 4; ++r) {
      durations.add(cfg.monitors[i].relayMomentarySeconds[r]);
    }
    // Save max ON duration for MANUAL_RESET safety timeout
    if (cfg.monitors[i].relayMaxOnSeconds > 0) {
      t["relayMaxOnSeconds"] = cfg.monitors[i].relayMaxOnSeconds;
    }
    // Save digital sensor trigger state (for float switches)
    if (cfg.monitors[i].digitalTrigger[0] != '\0') {
      t["digitalTrigger"] = cfg.monitors[i].digitalTrigger;
    }
    // Save digital switch mode (NO/NC)
    t["digitalSwitchMode"] = cfg.monitors[i].digitalSwitchMode;
    // Save 4-20mA current loop sensor type
    switch (cfg.monitors[i].currentLoopType) {
      case CURRENT_LOOP_ULTRASONIC: t["currentLoopType"] = "ultrasonic"; break;
      default: t["currentLoopType"] = "pressure"; break;
    }
    // Save sensor mount height (for calibration)
    t["sensorMountHeight"] = cfg.monitors[i].sensorMountHeight;
    // Save sensor loop power configuration (v2.1.0 DAC; v2.1.3 selectable PWM mode)
    t["loopPowerEnabled"] = cfg.monitors[i].loopPowerEnabled;
    t["loopPowerMode"] = (cfg.monitors[i].loopPowerMode == LOOP_POWER_MODE_PWM) ? "pwm" : "dac";
    t["loopPowerPwmChannel"] = cfg.monitors[i].loopPowerPwmChannel;
    t["loopPowerWarmup"] = cfg.monitors[i].loopPowerWarmup;
    t["loopPowerSampleDelay"] = cfg.monitors[i].loopPowerSampleDelay;
    t["sensorMinVoltage"] = cfg.monitors[i].sensorMinVoltage;
    // Save sensor native range settings
    t["sensorRangeMin"] = cfg.monitors[i].sensorRangeMin;
    t["sensorRangeMax"] = cfg.monitors[i].sensorRangeMax;
    t["sensorRangeUnit"] = cfg.monitors[i].sensorRangeUnit;
    // Save fluid characterization (allows server to display preset and round-trip custom SG)
    t["fluidType"] = fluidTypeName(cfg.monitors[i].fluidType);
    if (cfg.monitors[i].fluidSpecificGravity > 0.0f) {
      t["fluidSpecificGravity"] = cfg.monitors[i].fluidSpecificGravity;
    }
    // Persist server-pushed learned calibration so it survives reboots until the next push.
    if (cfg.monitors[i].hasLearnedCalibration) {
      t["calHasCal"] = true;
      t["calSlope"] = cfg.monitors[i].calSlope;
      t["calOffset"] = cfg.monitors[i].calOffset;
      t["calTempCoef"] = cfg.monitors[i].calTempCoef;
      t["calTempF"] = cfg.monitors[i].calTempF;
      t["calVersion"] = cfg.monitors[i].calVersion;
    }
    // Save analog voltage range settings
    t["analogVoltageMin"] = cfg.monitors[i].analogVoltageMin;
    t["analogVoltageMax"] = cfg.monitors[i].analogVoltageMax;
    // Save stuck sensor detection setting
    t["stuckDetection"] = cfg.monitors[i].stuckDetectionEnabled;
    // Save tank unload tracking settings
    t["trackUnloads"] = cfg.monitors[i].trackUnloads;
    t["unloadEmptyHeight"] = cfg.monitors[i].unloadEmptyHeight;
    t["unloadDropThreshold"] = cfg.monitors[i].unloadDropThreshold;
    t["unloadDropPercent"] = cfg.monitors[i].unloadDropPercent;
    t["unloadAlarmSms"] = cfg.monitors[i].unloadAlarmSms;
    t["unloadAlarmEmail"] = cfg.monitors[i].unloadAlarmEmail;
  }

  // Save remote-tunable power thresholds (only if non-default)
  if (cfg.powerEcoEnterV > 0.0f) doc["powerEcoEnterV"] = cfg.powerEcoEnterV;
  if (cfg.powerLowEnterV > 0.0f) doc["powerLowEnterV"] = cfg.powerLowEnterV;
  if (cfg.powerCriticalEnterV > 0.0f) doc["powerCriticalEnterV"] = cfg.powerCriticalEnterV;
  if (cfg.powerEcoExitV > 0.0f) doc["powerEcoExitV"] = cfg.powerEcoExitV;
  if (cfg.powerLowExitV > 0.0f) doc["powerLowExitV"] = cfg.powerLowExitV;
  if (cfg.powerCriticalExitV > 0.0f) doc["powerCriticalExitV"] = cfg.powerCriticalExitV;

  // Save remote-tunable health check interval (only if non-default)
  if (cfg.healthCheckBaseIntervalMs > 0) doc["healthCheckBaseIntervalMs"] = cfg.healthCheckBaseIntervalMs;

  // Save config epoch
  doc["configEpoch"] = cfg.configEpoch;
  // And the newest request answered (gChargerAnsweredKept), which never goes down: a save before
  // the journal is read at a start keeps the one the file had.
  uint32_t answered = gSolarManager.chargerProgramming().journal().answeredId;
  if (answered < gChargerAnsweredKept) {
    answered = gChargerAnsweredKept;
  }
  doc["chargerAnswered"] = answered;

  // Nothing is written from a document that ran out of memory: it lacks what did not fit, and
  // the next start would take that for the config. Nor a text longer than a start loads
  // (CLIENT_CONFIG_MAX_BYTES): a start that cannot load the file writes the defaults over it.
  // The text goes into a buffer of its own size. The 4 KB buffer this had cut off a config of
  // three monitors or more, which the next start then replaced with the defaults. A save that
  // fails leaves the file as it was, and persistConfigIfDirty() tries again.
  if (doc.overflowed()) {
    Serial.println(F("Failed to serialize config: out of memory"));
    return false;
  }
  const size_t need = measureJson(doc);
  if (need == 0 || need > CLIENT_CONFIG_MAX_BYTES) {
    static size_t reported = 0;  // once for each size: the save is tried in every pass of loop()
    if (need != reported) {
      Serial.print(F("Failed to serialize config: "));
      Serial.print((unsigned long)need);
      Serial.print(F(" bytes, more than the "));
      Serial.print((unsigned long)CLIENT_CONFIG_MAX_BYTES);
      Serial.println(F(" a start loads"));
      reported = need;
    }
    return false;
  }
  char *jsonBuf = (char *)malloc(need + 1);
  if (jsonBuf == nullptr) {
    Serial.println(F("Failed to serialize config: out of memory"));
    return false;
  }
  const size_t len = serializeJson(doc, jsonBuf, need + 1);
  bool written = false;
  if (len != need) {
    Serial.println(F("Failed to serialize config"));
  } else {
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS — atomic write-to-temp-then-rename
    written = tankalarm_posix_write_file_atomic("/cfg/client_config.json", jsonBuf, len);
  #else
    written = tankalarm_littlefs_write_file_atomic(CLIENT_CONFIG_PATH, (const uint8_t *)jsonBuf, len);
  #endif
    if (!written) {
      Serial.println(F("Failed to write config"));
    }
  }
  free(jsonBuf);
  if (written) {
    gChargerAnsweredKept = answered;
  }
  return written;
#else
  return false; // Filesystem not available
#endif
}

static void printHardwareRequirements(const ClientConfig &cfg) {
  if (gHardwareSummaryPrinted) {
    return;
  }
  gHardwareSummaryPrinted = true;

  bool needsAnalogExpansion = false;
  bool needsCurrentLoop = false;
  bool needsRelayOutput = false;
  bool needsRpmSensor = false;
  bool hasPressureSensor = false;
  bool hasUltrasonicSensor = false;

  for (uint8_t i = 0; i < cfg.monitorCount; ++i) {
    if (cfg.monitors[i].sensorInterface == SENSOR_ANALOG) {
      needsAnalogExpansion = true;
    }
    if (cfg.monitors[i].sensorInterface == SENSOR_CURRENT_LOOP) {
      needsCurrentLoop = true;
      if (cfg.monitors[i].currentLoopType == CURRENT_LOOP_PRESSURE) {
        hasPressureSensor = true;
      } else if (cfg.monitors[i].currentLoopType == CURRENT_LOOP_ULTRASONIC) {
        hasUltrasonicSensor = true;
      }
    }
    if (cfg.monitors[i].sensorInterface == SENSOR_PULSE) {
      needsRpmSensor = true;
    }
    if (cfg.monitors[i].enableAlarmSms) {
      needsRelayOutput = true; // indicates coil notifications on Opta outputs
    }
  }

  Serial.println(F("--- Hardware Requirements ---"));
  Serial.println(F("Base: Arduino Opta Lite"));
  Serial.println(F("Connectivity: Blues Wireless Notecard (I2C 0x17)"));
  if (needsAnalogExpansion || needsCurrentLoop) {
    Serial.println(F("Analog/Current: Arduino Pro Opta Ext A0602"));
  }
  if (needsCurrentLoop) {
    Serial.println(F("Current loop interface required (4-20mA module)"));
    if (hasPressureSensor) {
      Serial.println(F("  - Pressure sensor (bottom-mounted, e.g., Dwyer 626-06-CB-P1-E5-S1)"));
    }
    if (hasUltrasonicSensor) {
      Serial.println(F("  - Ultrasonic sensor (top-mounted, e.g., Siemens Sitrans LU240)"));
    }
  }
  if (needsRpmSensor) {
    Serial.println(F("Hall effect RPM sensor connected to digital input"));
  }
  if (needsRelayOutput) {
    Serial.println(F("Relay outputs wired for audible/visual alarm"));
  }
  if (cfg.solarCharger.enabled) {
    Serial.println(F("Solar Charger Monitoring (SunSaver MPPT):"));
    Serial.println(F("  - Arduino Opta WiFi (AFX00002) or Opta RS485 (AFX00001)"));
    Serial.println(F("    Opta Lite (AFX00003) requires external RS485 transceiver"));
    Serial.println(F("  - Morningstar MRC-1 (MeterBus to EIA-485 Adapter)"));
    Serial.println(F("    Powered by SunSaver via RJ-11, no external power needed"));
    Serial.println(F("    POWER SWITCH MUST BE ON (LED is solid green either way;"));
    Serial.println(F("    switch OFF = RS-485 side inert, no comms despite green LED)"));
    Serial.println(F("  - RS485 Wiring: Opta A(-) to MRC-1 B(-), Opta B(+) to MRC-1 A(+)"));
    Serial.print(F("  - Modbus: Slave ID "));
    Serial.print(cfg.solarCharger.modbusSlaveId);
    Serial.print(F(", "));
    Serial.print(cfg.solarCharger.modbusBaudRate);
    Serial.println(F(" baud"));
  } else if (cfg.solarPowered) {
    Serial.println(F("Solar Power (Non-Modbus Charger):"));
    Serial.println(F("  - Compatible with simple regulators (e.g., SunKeeper-6)"));
    Serial.println(F("  - No RS485 or Modbus telemetry required"));
    Serial.println(F("  - Use batteryMonitor and/or vinMonitor for voltage health"));
  }
  if (cfg.batteryMonitor.enabled) {
    Serial.println(F("Battery Voltage Monitoring (Notecard direct):"));
    Serial.println(F("  - Notecard VIN wired directly to 12V battery"));
    Serial.println(F("  - Optional: Schottky diode for reverse polarity protection"));
    Serial.print(F("  - Battery type: "));
    Serial.print(batteryTypeLabel(cfg.batteryMonitor.batteryType));
    Serial.print(F(" / "));
    Serial.print(cfg.batteryMonitor.nominalVoltage);
    Serial.println(F("V nominal"));
    Serial.print(F("  - Thresholds: Low="));
    Serial.print(cfg.batteryMonitor.lowVoltage, 1);
    Serial.print(F("V, Critical="));
    Serial.print(cfg.batteryMonitor.criticalVoltage, 1);
    Serial.println(F("V"));
  }
  if (cfg.vinMonitor.enabled) {
    float ratio = vinDividerRatio(&cfg.vinMonitor);
    float maxV = vinMaxReadableVoltage(&cfg.vinMonitor);
    Serial.println(F("Vin Voltage Divider Monitor:"));
    Serial.print(F("  - Analog pin: A"));
    Serial.println(cfg.vinMonitor.analogPin);
    Serial.print(F("  - Resistors: R1="));
    Serial.print(cfg.vinMonitor.r1Kohm, 1);
    Serial.print(F("k, R2="));
    Serial.print(cfg.vinMonitor.r2Kohm, 1);
    Serial.println(F("k"));
    Serial.print(F("  - Divider ratio: "));
    Serial.print(ratio, 4);
    Serial.print(F(", Max readable: "));
    Serial.print(maxV, 1);
    Serial.println(F("V"));
  }
  if (cfg.solarOnlyConfig.enabled) {
    Serial.println(F("Solar-Only (No Battery) Mode:"));
    Serial.println(F("  - Device operates only during daylight hours"));
    Serial.println(F("  - Daily reports sent opportunistically on startup"));
    if (cfg.vinMonitor.enabled) {
      Serial.print(F("  - Startup debounce: "));
      Serial.print(cfg.solarOnlyConfig.startupDebounceVoltage, 1);
      Serial.print(F("V for "));
      Serial.print(cfg.solarOnlyConfig.startupDebounceSec);
      Serial.println(F("s"));
      Serial.print(F("  - Sensor gate voltage: "));
      Serial.print(cfg.solarOnlyConfig.sensorGateVoltage, 1);
      Serial.println(F("V"));
      Serial.print(F("  - Sunset threshold: "));
      Serial.print(cfg.solarOnlyConfig.sunsetVoltage, 1);
      Serial.println(F("V"));
    } else {
      Serial.print(F("  - Startup warmup: "));
      Serial.print(cfg.solarOnlyConfig.startupWarmupSec);
      Serial.println(F("s (no Vin divider)"));
    }
    Serial.print(F("  - Opportunistic report threshold: "));
    Serial.print(cfg.solarOnlyConfig.opportunisticReportHours);
    Serial.println(F("h"));
  }
  if (cfg.solarOnlyConfig.batteryFailureFallback) {
    Serial.println(F("Battery Failure Fallback:"));
    Serial.print(F("  - Auto-enable solar-only behaviors after "));
    Serial.print(cfg.solarOnlyConfig.batteryFailureThreshold);
    Serial.println(F(" consecutive critical readings"));
  }
  Serial.println(F("-----------------------------"));
}

static void configureNotecardHubMode() {
  // Configure Notecard hub mode based on power source
  J *req = notecard.newRequest("hub.set");
  if (req) {
    // Use configurable product UID - allows fleet-specific deployments without recompilation
    const char *productUid = (gConfig.productUid[0] != '\0') ? gConfig.productUid : DEFAULT_PRODUCT_UID;
    if (productUid[0] == '\0') {
      Serial.println(F("WARNING: No Product UID configured!"));
      Serial.println(F("  Create ClientConfig.h or push config from server Config Generator."));
      addSerialLog("No Product UID - Notecard will not sync");
    }
    JAddStringToObject(req, "product", productUid);
    if (gConfig.clientFleet[0] != '\0') {
      JAddStringToObject(req, "fleet", gConfig.clientFleet);
    }
    Serial.print(F("Product UID: "));
    Serial.println(productUid);
    
    // Power saving configuration based on power source
    if (gConfig.solarPowered) {
      // Solar powered: Use periodic mode with extended inbound check to save power.
      // When unconfigured, use a short inbound interval so the Notecard wakes
      // frequently to receive the first config push from the server.
      // configureNotecardHubMode() is called again by applyConfigUpdate(), which
      // restores SOLAR_INBOUND_INTERVAL_MINUTES once monitors are configured.
      int inboundMinutes = (gConfig.monitorCount == 0)
          ? AWAITING_CONFIG_SOLAR_INBOUND_MINUTES
          : SOLAR_INBOUND_INTERVAL_MINUTES;
      JAddStringToObject(req, "mode", "periodic");
      JAddIntToObject(req, "outbound", SOLAR_OUTBOUND_INTERVAL_MINUTES);  // Sync every 6 hours
      JAddIntToObject(req, "inbound", inboundMinutes);
    } else {
      // Grid-tied: Use continuous mode for faster response times
      JAddStringToObject(req, "mode", "continuous");
      // In continuous mode, outbound/inbound are not used - always connected
    }
    
    // Verify hub mode was set — if this fails the Notecard stays in
    // "minimum" mode and won't pull inbound notes (config.qi).
    // checkNotecardHealth() will retry on recovery if it fails here.
    J *rsp = notecard.requestAndResponse(req);
    if (rsp) {
      const char *err = JGetString(rsp, "err");
      if (err && err[0] != '\0') {
        Serial.print(F("WARNING: hub.set failed: "));
        Serial.println(err);
      }
      notecard.deleteResponse(rsp);
    } else {
      Serial.println(F("WARNING: hub.set no response (Notecard not ready?)"));
    }
  }
  
  // Disable GPS location tracking for power savings
  // GPS is one of the most power-hungry components on the Notecard and is not used by this application
  req = notecard.newRequest("card.location.mode");
  if (req) {
    JAddStringToObject(req, "mode", "off");
    notecard.sendRequest(req);
  }
  
  // Disable accelerometer motion tracking for power savings
  // The accelerometer is not used by this sensor monitoring application
  // card.motion.sync controls motion-triggered syncing; stop prevents
  // the Notecard from syncing on motion detection.
  req = notecard.newRequest("card.motion.sync");
  if (req) {
    JAddBoolToObject(req, "stop", true);
    notecard.sendRequest(req);
  }
}

static void initializeNotecard() {
#ifdef DEBUG_MODE
  notecard.setDebugOutputStream(Serial);
#endif
  tankalarm_ensureNotecardBinding(notecard);

  // Configure hub mode (fire-and-forget — if the Notecard isn't ready yet,
  // these will silently fail; checkNotecardHealth() reconfigures hub mode
  // when the Notecard next responds, ensuring inbound sync is established).
  configureNotecardHubMode();

  // Enable user DFU before the first startup sync so Notehub firmware is
  // accepted into the host-pull channel instead of any persisted ODFU channel.
  tankalarm_enableIapDfu(notecard);

  // Take the Notecard OUT of outboard DFU (ODFU) mode. The Blues Wireless for
  // Opta carrier does not route the BOOT0/NRST/USART1 lines the Notecard needs
  // to flash the STM32 host directly, so any ODFU attempt always fails with
  // "stmConnectToBootloader: timeout" ({odfu-fail}). Setting name:"-" clears
  // the outboard host MCU type so Notehub never tries to push firmware to the
  // host itself. Instead the delivered image stays in Notecard storage and the
  // host pulls it via dfu.get + applies it with MCUboot
  // (tankalarm_performMcubootUpdate). off:true is kept as a belt-and-suspenders
  // guard against any autonomous host reset.
  {
    J *dfuReq = notecard.newRequest("card.dfu");
    if (dfuReq) {
      JAddStringToObject(dfuReq, "name", "-");
      JAddBoolToObject(dfuReq, "off", true);
      J *dfuRsp = notecard.requestAndResponse(dfuReq);
      if (dfuRsp) {
        notecard.deleteResponse(dfuRsp);
      }
    }
  }

  // Force an immediate sync so any inbound notes queued on Notehub
  // (e.g. config.qi) are pulled down right away at startup. This must happen
  // after clearing ODFU so a persisted stm32 host type cannot trigger a failed
  // outboard DFU attempt during the first sync after a USB update.
  J *syncReq = notecard.newRequest("hub.sync");
  if (syncReq) {
    J *syncRsp = notecard.requestAndResponse(syncReq);
    if (syncRsp) {
      const char *syncErr = JGetString(syncRsp, "err");
      if (syncErr && syncErr[0] != '\0') {
        Serial.print(F("Startup hub.sync warning: "));
        Serial.println(syncErr);
      } else {
        Serial.println(F("Startup hub.sync initiated"));
      }
      notecard.deleteResponse(syncRsp);
    }
  }

  // Try to retrieve the Notecard's Device UID (e.g. "dev:860322068012345").
  lookUpDeviceUid();

  // Fallback chain: persisted UID from config → deviceLabel → hardcoded default
  if (gDeviceUID[0] == '\0' && gConfig.deviceUid[0] != '\0') {
    strlcpy(gDeviceUID, gConfig.deviceUid, sizeof(gDeviceUID));
    Serial.println(F("Device UID loaded from config (Notecard not ready)"));
  }
  if (gDeviceUID[0] == '\0') {
    strlcpy(gDeviceUID, gConfig.deviceLabel, sizeof(gDeviceUID));
    Serial.println(F("Warning: Using deviceLabel as UID fallback"));
  }

  Serial.print(F("Device UID: "));
  Serial.println(gDeviceUID);
}

// Asks the Notecard for its device UID ("dev:..."), the client's id, and keeps it in gDeviceUID
// and in the config, so that the notes of a start that finds the Notecard not ready still go out
// under it (and the client is not taken for another one). What must not go to another client
// waits until the Notecard has given it at this start (deviceUidKnown()): the UID kept is the old
// one after a Notecard is swapped. Only a UID that fits whole: one cut short could be another
// client's id. True when the Notecard gave one that fits.
// A UID too long to keep is still an answer: the UID the config kept from an earlier start is not
// this Notecard's (it may be the one this Notecard replaced), so it is forgotten, and the client
// goes by its device label, as when no UID is known (initializeNotecard()). What waits for the id
// (deviceUidKnown()) goes on waiting, and nothing goes out under another client's id.
static bool lookUpDeviceUid() {
  J *req = notecard.newRequest("hub.get");
  if (!req) {
    return false;
  }
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    return false;
  }
  bool kept = false;
  const char *uid = JGetString(rsp, "device");
  if (uid != nullptr && uid[0] != '\0') {
    if (strlen(uid) >= sizeof(gDeviceUID) || strlen(uid) >= sizeof(gConfig.deviceUid)) {
      Serial.println(F("Device UID too long to keep: not used"));
      if (gConfig.deviceUid[0] != '\0') {
        if (strcmp(gDeviceUID, gConfig.deviceUid) == 0) {
          strlcpy(gDeviceUID, gConfig.deviceLabel, sizeof(gDeviceUID));
        }
        gConfig.deviceUid[0] = '\0';
        gConfigDirty = true;
        Serial.println(F("Device UID kept from an earlier start forgotten: not this Notecard's"));
      }
      gDeviceUidFromNotecard = false;
    } else {
      strlcpy(gDeviceUID, uid, sizeof(gDeviceUID));
      if (strcmp(gConfig.deviceUid, uid) != 0) {
        strlcpy(gConfig.deviceUid, uid, sizeof(gConfig.deviceUid));
        gConfigDirty = true;
      }
      gDeviceUidFromNotecard = true;
      kept = true;
    }
  }
  notecard.deleteResponse(rsp);
  return kept;
}

static bool checkNotecardHealth() {
  J *req = notecard.newRequest("card.wireless");
  if (!req) {
    gNotecardFailureCount++;
    if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD && gNotecardAvailable) {
      gNotecardAvailable = false;
      Serial.println(F("Notecard unavailable - entering offline mode"));
    }
    // After sustained failures beyond threshold, attempt I2C bus recovery
    if (gNotecardFailureCount == I2C_NOTECARD_RECOVERY_THRESHOLD) {
      Serial.println(F("Sustained Notecard failure - attempting I2C bus recovery"));
      recoverI2CBus();
      logI2CRecoveryEvent(I2C_RECOVERY_NOTECARD_FAILURE);
      tankalarm_ensureNotecardBinding(notecard);
    }
    return false;
  }
  
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    gNotecardFailureCount++;
    if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD && gNotecardAvailable) {
      gNotecardAvailable = false;
      Serial.println(F("Notecard unavailable - entering offline mode"));
    }
    // After sustained failures beyond threshold, attempt I2C bus recovery
    if (gNotecardFailureCount == I2C_NOTECARD_RECOVERY_THRESHOLD) {
      Serial.println(F("Sustained Notecard failure - attempting I2C bus recovery"));
      recoverI2CBus();
      logI2CRecoveryEvent(I2C_RECOVERY_NOTECARD_FAILURE);
      tankalarm_ensureNotecardBinding(notecard);
    }
    return false;
  }
  
  // Check for error in card.wireless response
  const char *wirelessErr = JGetString(rsp, "err");
  if (wirelessErr && wirelessErr[0] != '\0') {
    Serial.print(F("card.wireless error: "));
    Serial.println(wirelessErr);
    notecard.deleteResponse(rsp);
    // The Notecard answered over I2C, so the transport is healthy even though the
    // cellular layer reported an error. Mark it available so OTA checks and note
    // sends are not blocked by a wireless-only fault - otherwise a unit that
    // briefly went offline could stay flagged offline indefinitely.
    if (!gNotecardAvailable) {
      Serial.println(F("Notecard responding (I2C OK, wireless error) - online mode restored"));
      tankalarm_ensureNotecardBinding(notecard);
      configureNotecardHubMode();
    }
    gNotecardAvailable = true;
    gNotecardFailureCount = 0;
    gLastSuccessfulNotecardComm = millis();
    return true;  // Notecard is responding (I2C OK), just wireless issue
  }

  // Extract cellular signal strength from card.wireless response
  J *net = JGetObject(rsp, "net");
  if (net) {
    int bars = JGetInt(rsp, "bars");
    if (bars >= 0 && bars <= 4) gSignalBars = (int8_t)bars;
    int rssi = JGetInt(net, "rssi");
    if (rssi != 0) gSignalRssi = (int16_t)rssi;
    int rsrp = JGetInt(net, "rsrp");
    if (rsrp != 0) gSignalRsrp = (int16_t)rsrp;
    int rsrq = JGetInt(net, "rsrq");
    if (rsrq != 0) gSignalRsrq = (int16_t)rsrq;
    const char *rat = JGetString(net, "rat");
    if (rat && rat[0] != '\0') strlcpy(gSignalRat, rat, sizeof(gSignalRat));
  } else {
    // Fallback: some Notecard firmware versions put bars at top level
    int bars = JGetInt(rsp, "bars");
    if (bars >= 0 && bars <= 4) gSignalBars = (int8_t)bars;
  }
  notecard.deleteResponse(rsp);
  
  // Notecard is responding — reinitialize Notecard I2C binding if recovering
  if (!gNotecardAvailable) {
    Serial.println(F("Notecard recovered - online mode restored"));
    // Re-attach Notecard to Wire in case bus was recovered
    tankalarm_ensureNotecardBinding(notecard);
    // Reconfigure hub mode — the initial boot-time hub.set may have failed
    // silently while the Notecard was unresponsive, leaving it in "minimum"
    // mode which does not pull inbound notes (config.qi would stay on Notehub).
    configureNotecardHubMode();
  }
  gNotecardAvailable = true;
  gNotecardFailureCount = 0;
  gLastSuccessfulNotecardComm = millis();

  // Modem stall detection: card.wireless responds (I2C OK) but no note has
  // been successfully sent in 4+ hours. This indicates the modem may be stuck
  // internally (e.g., locked in a bad cellular state). Issue card.restart to
  // reset the modem and re-establish the cellular connection.
  if (gLastSuccessfulNoteSend > 0 &&
      (millis() - gLastSuccessfulNoteSend) > NOTECARD_MODEM_STALL_MS) {
    Serial.println(F("WARNING: Modem stall detected — card.wireless OK but no notes sent in 4+ hours"));
    Serial.println(F("Issuing card.restart to reset modem..."));
    addSerialLog("Modem stall: card.restart issued");
    J *restartReq = notecard.newRequest("card.restart");
    if (restartReq) {
      J *restartRsp = notecard.requestAndResponse(restartReq);
      if (restartRsp) {
        const char *restartErr = JGetString(restartRsp, "err");
        if (restartErr && restartErr[0] != '\0') {
          Serial.print(F("WARNING: card.restart failed: "));
          Serial.println(restartErr);
        }
        notecard.deleteResponse(restartRsp);
      } else {
        Serial.println(F("WARNING: card.restart no response"));
      }
    }
    gLastSuccessfulNoteSend = millis();  // Reset to avoid repeated restarts
    gNotecardAvailable = false;  // Mark unavailable until next health check confirms recovery
    return true;  // Health check itself succeeded
  }

  // Deferred UID resolution: if the Notecard wasn't ready at boot, the device
  // UID may still be a fallback (the UID an earlier start kept, or the
  // deviceLabel).  Now that the Notecard is healthy, retry hub.get to obtain
  // the real UID and persist it.
  if (!deviceUidKnown() && lookUpDeviceUid()) {
    Serial.print(F("Device UID resolved: "));
    Serial.println(gDeviceUID);
  }

  flushBufferedNotes();
  return true;
}

static void syncTimeFromNotecard() {
  J *req = notecard.newRequest("card.time");
  if (!req) {
    gNotecardFailureCount++;
    return;
  }
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    gNotecardFailureCount++;
    return;
  }

  // Check for error response (e.g., "time is not yet set {no-time}")
  // This is normal during startup before Notecard syncs with cloud
  const char *err = JGetString(rsp, "err");
  if (err && strlen(err) > 0) {
    // Time not yet available - this is expected during startup
    // Will retry on next call - don't count this as a failure
    notecard.deleteResponse(rsp);
    return;
  }

  double time = JGetNumber(rsp, "time");
  if (time > 0) {
    gLastSyncedEpoch = time;
    gLastTimeSyncMillis = millis();
    gClockEpoch = time;
    gClockMillis = gLastTimeSyncMillis;
    gTimeSyncDue = false;
    gLastSuccessfulNotecardComm = millis();
    gNotecardFailureCount = 0;
  }
  notecard.deleteResponse(rsp);
}

// Called at the top of every pass of loop(), hibernating or not: moves the clock on by the whole
// seconds since the last pass, so that the millis() difference that currentEpoch() adds never
// comes near a turn of millis(). The same for the 6 hours after which the clock is set from the
// Notecard again: latched here, it does not wait most of another 49.7 days once millis() has
// come round.
static void keepClock() {
  const unsigned long nowMs = millis();
  if (gClockEpoch > 0.0) {
    const unsigned long seconds = (nowMs - gClockMillis) / 1000UL;
    gClockEpoch += (double)seconds;
    gClockMillis += seconds * 1000UL;
  }
  if (nowMs - gLastTimeSyncMillis > 6UL * 60UL * 60UL * 1000UL) {
    gTimeSyncDue = true;
  }
}

static double currentEpoch() {
  if (gClockEpoch <= 0.0) {
    return 0.0;
  }
  return gClockEpoch + (double)(millis() - gClockMillis) / 1000.0;
}

// Note times: whole minutes, truncated, so a reading never moves to another UTC day. Always
// written as an integer, never as a double: ArduinoJson stores a double that fits a float as a
// float and prints 7 significant digits (up to ~500 s off). currentEpoch() itself stays precise
// for schedules. 0 = clock not set.
static uint32_t noteEpochMinute(double epoch) {
  if (!(epoch > 0.0)) {
    return 0;
  }
  uint32_t seconds = (uint32_t)epoch;
  return seconds - (seconds % 60U);
}

static void ensureTimeSync() {
  if (gTimeSyncDue || gLastSyncedEpoch <= 0.0) {
    syncTimeFromNotecard();
  }
}

static void scheduleNextDailyReport() {
  double epoch = currentEpoch();
  if (epoch <= 0.0) {
    gNextDailyReportEpoch = 0.0;
    return;
  }

  double dayStart = floor(epoch / 86400.0) * 86400.0;
  double scheduled = dayStart + (double)gConfig.reportHour * 3600.0 + (double)gConfig.reportMinute * 60.0;
  if (scheduled <= epoch) {
    scheduled += 86400.0;
  }

  gNextDailyReportEpoch = scheduled;
}

// ============================================================================
// Device Firmware Update (DFU) via Blues Notecard — host-pull MCUboot mode
// Firmware is downloaded by the Notecard, then the host pulls it with dfu.get,
// stages it in the MCUboot secondary slot, and reboots into the trial image.
// ============================================================================

// Firmware length from last dfu.status (needed by enableDfuMode)
static uint32_t gDfuFirmwareLength = 0;
static TankAlarmDfuStatus gDfuStatus;

// Stop a Notehub-pushed DFU we are deliberately refusing (downgrade/equal version
// or a locally blacklisted version) so the Notecard stops advertising mode:"ready"
// and the host does not re-evaluate the same image on every check. Deduped by
// version so a given refused image is stopped/logged only once. Returns true if
// this call actually issued the stop (i.e. the version was not already handled).
static bool stopRefusedFirmware(const char *version, const char *reason) {
  static char lastStopped[24] = {0};
  if (version && strncmp(lastStopped, version, sizeof(lastStopped)) == 0) {
    return false;  // already handled this version
  }
  J *req = notecard.newRequest("dfu.status");
  if (req) {
    JAddBoolToObject(req, "stop", true);
    JAddStringToObject(req, "status", reason);
    JAddStringToObject(req, "name", "user");
    J *rsp = notecard.requestAndResponse(req);
    if (rsp) notecard.deleteResponse(rsp);
  }
  if (version) strlcpy(lastStopped, version, sizeof(lastStopped));
  return true;
}

static void checkForFirmwareUpdate() {
  TankAlarmDfuStatus dfuStatus;
  if (!tankalarm_checkDfuStatus(notecard, dfuStatus)) {
    // Notecard comm failure: clear any stale "update available" so a prior
    // cycle's metadata cannot drive an apply with outdated length/version.
    Serial.println(F("DFU check: dfu.status query failed (Notecard comm) - skipping"));
    gDfuUpdateAvailable = false;
    gDfuFirmwareLength = 0;
    gDfuVersion[0] = '\0';
    return;
  }

  // Track downloading state.
  // The Notecard reports mode="downloading" while it pulls the image into its
  // OWN storage — the host has not begun staging yet. We must NOT set
  // gDfuInProgress here: that flag is owned exclusively by enableDfuMode() to
  // mark an active host staging/apply. Setting it on a transient Notecard
  // download would latch it true forever (both loop() DFU paths only call this
  // function when !gDfuInProgress), permanently suppressing all future checks
  // so the device never sees the eventual mode="ready". Just clear the
  // available flags and return; the next check picks up "ready".
  if (dfuStatus.downloading) {
    Serial.println(F("DFU download in progress (Notecard pulling image)..."));
    gDfuUpdateAvailable = false;
    gDfuFirmwareLength = 0;
    return;
  }

  // Track errors
  if (dfuStatus.error) {
    Serial.print(F("DFU error: "));
    Serial.println(dfuStatus.errorMsg);
    // Clear stale state so the error path cannot leave a previous cycle's
    // "available" flag set and trigger an apply with outdated metadata.
    gDfuUpdateAvailable = false;
    gDfuFirmwareLength = 0;
    gDfuVersion[0] = '\0';
    return;
  }

  // Detect update available
  if (dfuStatus.updateAvailable && dfuStatus.version[0] != '\0') {
    // Check local blacklist before anything else
#if defined(TANKALARM_DFU_MCUBOOT)
    if (tankalarm_isVersionBlacklisted(dfuStatus.version)) {
      if (stopRefusedFirmware(dfuStatus.version, "blacklisted (previous rollback)")) {
        Serial.print(F("DFU: Version "));
        Serial.print(dfuStatus.version);
        Serial.println(F(" is locally blacklisted - stopped."));
      }
      return;
    }

    // Downgrade guard: only auto-apply a STRICTLY NEWER image. Notehub is
    // expected to assign the intended target, but a stale/incorrect assignment
    // (or an older .slot.bin) must never trigger a downgrade-then-rollback loop.
    // Compare offered vs running by monotonic semantic-version sequence (versionToSeq).
    // Must compare against the running FIRMWARE_VERSION's sequence, NOT FIRMWARE_BUILD_SEQ
    // (a separate monotonic build counter that only coincided with versionToSeq through 1.9.x).
    if (tankalarm_versionToSeq(dfuStatus.version) <= tankalarm_versionToSeq(FIRMWARE_VERSION)) {
      if (stopRefusedFirmware(dfuStatus.version, "not newer than running firmware")) {
        Serial.print(F("DFU: Offered v"));
        Serial.print(dfuStatus.version);
        Serial.print(F(" is not newer than running v"));
        Serial.print(F(FIRMWARE_VERSION));
        Serial.println(F(" - ignoring (no downgrade), stopped."));
      }
      gDfuUpdateAvailable = false;
      gDfuVersion[0] = '\0';
      gDfuFirmwareLength = 0;
      return;
    }
#endif

    gDfuStatus = dfuStatus;

    if (!gDfuUpdateAvailable || strcmp(gDfuVersion, dfuStatus.version) != 0) {
      gDfuUpdateAvailable = true;
      gDfuFirmwareLength = dfuStatus.firmwareLength;
      strlcpy(gDfuVersion, dfuStatus.version, sizeof(gDfuVersion));

      Serial.println(F("========================================"));
      Serial.print(F("FIRMWARE UPDATE AVAILABLE: v"));
      Serial.println(gDfuVersion);
      Serial.print(F("Current version: "));
      Serial.println(F(FIRMWARE_VERSION));
      Serial.print(F("Size: "));
      Serial.print(gDfuFirmwareLength);
      Serial.println(F(" bytes"));
      Serial.println(F("Device will auto-update on next check (MCUboot)"));
      Serial.println(F("========================================"));

      addSerialLog("Firmware update available (MCUboot)");
    }
  } else if (gDfuUpdateAvailable) {
    gDfuUpdateAvailable = false;
    gDfuVersion[0] = '\0';
    gDfuFirmwareLength = 0;
    memset(&gDfuStatus, 0, sizeof(gDfuStatus));
  }
}

static void dfuKickWatchdog() {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif
}

static bool sendOtaReportNote(const char *st, const char *targetV, const char *reason) {
  if (!gNotecardAvailable) return false;
  J *req = notecard.newRequest("note.add");
  if (!req) return false;
  JAddStringToObject(req, "file", CONFIG_ACK_OUTBOX_FILE);
  JAddBoolToObject(req, "sync", true);
  J *body = JCreateObject();
  if (!body) { JDelete(req); return false; }
  JAddStringToObject(body, "c", gDeviceUID);
  JAddStringToObject(body, "st", st);
  if (targetV && targetV[0] != '\0') JAddStringToObject(body, "target_v", targetV);
  JAddStringToObject(body, "from_v", FIRMWARE_VERSION);
  if (reason && reason[0] != '\0') JAddStringToObject(body, "reason", reason);
  JAddNumberToObject(body, "epoch", currentEpoch());
  JAddItemToObject(req, "body", body);
  bool ok = false;
  J *rsp = notecard.requestAndResponse(req);
  if (rsp) {
    const char *err = JGetString(rsp, "err");
    ok = (!err || err[0] == '\0');
    notecard.deleteResponse(rsp);
  }
  Serial.print(F("OTA report ("));
  Serial.print(st);
  Serial.print(F("): "));
  Serial.println(ok ? F("queued") : F("failed"));
  return ok;
}

// Bridge any pending MCUboot OTA outcome (applied/reverted) to the server for dashboard
// visibility. Best-effort, fires once per outcome (deduped on QSPI). Safe no-op if nothing pending.
static void reportOtaOutcome() {
#if defined(TANKALARM_DFU_MCUBOOT)
  TankAlarmOtaReport rep;
  if (!tankalarm_peekOtaReport(rep)) return;
  const bool applied = (strcmp(rep.status, "applied") == 0);
  bool sent = sendOtaReportNote(applied ? "ota-applied" : "ota-reverted", rep.targetV,
                                applied ? nullptr : "trial boot reverted by MCUboot");
  if (sent) {
    tankalarm_markOtaReported(rep.targetV, rep.status);
    addSerialLog(applied ? "OTA applied reported to server" : "OTA reverted reported to server");
  }
#endif
}

static void enableDfuMode() {
  if (gDfuInProgress) {
    Serial.println(F("DFU already in progress"));
    return;
  }
  if (gDfuFirmwareLength == 0) {
    Serial.println(F("ERROR: No firmware length — cannot apply update"));
    return;
  }

  gDfuInProgress = true;
  if (gConfigDirty) {
    persistConfigIfDirty(); // Save state first
  }

  const char *restoreMode = gConfig.solarPowered ? "periodic" : "continuous";

  Serial.println(F("========================================"));
  Serial.println(F("MCUboot DFU: Staging update to QSPI..."));
  Serial.println(F("========================================"));
  addSerialLog("MCUboot staging started");

  // Disable solar manager polling to avoid serial/modbus/I2C contention
  if (gSolarManager.isEnabled()) {
    gSolarManager.end();
  }

#if defined(TANKALARM_DFU_MCUBOOT)
  bool ok = tankalarm_performMcubootUpdate(
      notecard, gDfuStatus, restoreMode, DEVICE_ROLE, dfuKickWatchdog);
#else
  bool ok = false;
  // MCUboot DFU support is not compiled in — stop the pending update so the
  // Client does not repeatedly attempt to apply it on every DFU check cycle.
  {
    J *req = notecard.newRequest("dfu.status");
    if (req) {
      JAddBoolToObject(req, "stop", true);
      JAddStringToObject(req, "status", "MCUboot DFU not supported in this build");
      JAddStringToObject(req, "name", "user");
      J *rsp = notecard.requestAndResponse(req);
      if (rsp) notecard.deleteResponse(rsp);
    }
  }
#endif

  gDfuInProgress = false; // Only reached on failure

  if (!ok) {
    Serial.println(F("MCUboot DFU failed — resuming normal operation"));
    addSerialLog("MCUboot staging failed");
    // Tell the server the staging attempt failed (host never swapped) for dashboard visibility.
    sendOtaReportNote("ota-stage-failed", gDfuStatus.version, "MCUboot staging failed");
    // Clear the pending-update flags so a failed staging attempt (preflight reject,
    // role mismatch, transient error) does not retry the same image every check.
    // A genuinely newer image is re-detected on the next successful check.
    gDfuUpdateAvailable = false;
    gDfuVersion[0] = '\0';
    gDfuFirmwareLength = 0;
    if (gConfig.solarCharger.enabled) {
      gSolarManager.begin(gConfig.solarCharger);
    }
  }
}

static void updateDailyScheduleIfNeeded() {
  if (gNextDailyReportEpoch <= 0.0 && gLastSyncedEpoch > 0.0) {
    scheduleNextDailyReport();
  }
}

static bool sendConfigAck(bool success, const char *message, const char *configVersion) {
  J *req = notecard.newRequest("note.add");
  if (!req) {
    return false;
  }
  JAddStringToObject(req, "file", CONFIG_ACK_OUTBOX_FILE);
  JAddBoolToObject(req, "sync", true);

  J *body = JCreateObject();
  if (!body) {
    JDelete(req);
    return false;
  }

  JAddStringToObject(body, "c", gDeviceUID);
  JAddStringToObject(body, "st", success ? "applied" : "failed");
  if (configVersion && configVersion[0] != '\0') {
    JAddStringToObject(body, "cv", configVersion);
  }
  if (message) {
    JAddStringToObject(body, "message", message);
  }
  JAddNumberToObject(body, "epoch", currentEpoch());
  JAddItemToObject(req, "body", body);

  bool ackQueued = false;
  J *rsp = notecard.requestAndResponse(req);
  if (rsp) {
    const char *err = JGetString(rsp, "err");
    if (err && err[0] != '\0') {
      Serial.print(F("WARNING: Config ACK failed to queue: "));
      Serial.println(err);
    } else {
      Serial.print(F("Config ACK sent: "));
      Serial.println(success ? F("applied") : F("failed"));
      ackQueued = true;
    }
    notecard.deleteResponse(rsp);
  } else {
    Serial.println(F("WARNING: Config ACK no response from Notecard"));
  }
  return ackQueued;
}

static void pollForConfigUpdates() {
  // Skip if notecard is known to be offline
  if (!gNotecardAvailable) {
    unsigned long now = millis();
    if (now - gLastSuccessfulNotecardComm > NOTECARD_RETRY_INTERVAL) {
      // Periodically retry to see if notecard is back
      checkNotecardHealth();
    }
    return;
  }

  J *req = notecard.newRequest("note.get");
  if (!req) {
    gNotecardFailureCount++;
    return;
  }

  JAddStringToObject(req, "file", CONFIG_INBOX_FILE);
  // Peek without deleting — delete after successful processing for crash safety

  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    gNotecardFailureCount++;
    if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD) {
      checkNotecardHealth();
    }
    return;
  }

  gLastSuccessfulNotecardComm = millis();
  gNotecardFailureCount = 0;

  J *body = JGetObject(rsp, "body");
  if (body) {
    bool ackSent = false;
    char *json = JConvertToJSONString(body);
    if (json) {
      std::unique_ptr<JsonDocument> docPtr(new JsonDocument());
      if (docPtr) {
        JsonDocument &doc = *docPtr;
        DeserializationError err = deserializeJson(doc, json);
        NoteFree(json);
        if (!err) {
          // Extract config version hash for ACK tracking (injected by server)
          const char *cv = doc["_cv"] | "";
          uint32_t inboundTs = doc["_ts"] | (uint32_t)0;
          
          if (inboundTs > 0 && inboundTs <= gConfig.configEpoch) {
            Serial.print(F("Ignoring obsolete queued config (newer version already active). Inbound TS: "));
            Serial.print(inboundTs);
            Serial.print(F(" Active TS: "));
            Serial.println(gConfig.configEpoch);
            // Acknowledged as taken but bypassed, to prevent overwriting (answerRepeatedConfig()).
            answerRepeatedConfig(cv);
            ackSent = true;
          } else {
            if (inboundTs > 0) {
              gConfig.configEpoch = inboundTs;
            }
            applyConfigUpdate(doc);
            // BugFix v1.6.2 (I-11): Defer ACK until persistence succeeds.
            // Store the config version and mark pending — persistConfigIfDirty()
            // will send the ACK after saveConfigToFlash() completes.
            strlcpy(gPendingConfigAckVersion, cv, sizeof(gPendingConfigAckVersion));
            gPendingConfigAck = true;
            gPendingConfigAckRepeated = false;
            gPendingConfigAckSuccess = true;
            strlcpy(gPendingConfigAckMessage, "Config applied and persisted", sizeof(gPendingConfigAckMessage));
            gPendingConfigAckRetryAt = 0;
            gPendingConfigAckRetryDelayMs = 5000UL;
            gConfigDirty = true;
            // Delete the inbound note now — the config is in memory and will be
            // persisted shortly. If persistence fails, a failure ACK is sent.
            ackSent = true;
          }
        } else {
          Serial.println(F("Config update invalid JSON"));
          sendConfigAck(false, "Invalid JSON", nullptr);
          ackSent = true;  // Delete note even on parse failure (note is useless)
        }
      } else {
        NoteFree(json);
        Serial.println(F("OOM processing config update"));
      }
    }
    // Only consume the note if ACK was sent (or note was unparseable).
    // If ACK failed, keep the note so it is retried on the next poll cycle.
    if (ackSent) {
      J *delReq = notecard.newRequest("note.get");
      if (delReq) {
        JAddStringToObject(delReq, "file", CONFIG_INBOX_FILE);
        JAddBoolToObject(delReq, "delete", true);
        J *delRsp = notecard.requestAndResponse(delReq);
        if (delRsp) notecard.deleteResponse(delRsp);
      }
    } else {
      Serial.println(F("Config ACK failed — keeping config.qi for retry"));
    }
  }

  notecard.deleteResponse(rsp);
}

// A pulse monitor that reads as before a charger programming run (gRpmReadingBeforeRun, see
// readPulseSensor()): a config keeps its latches, which there is no reading to judge by
// (reinitializeHardware()), and moves the relays of its alarm with it (moveHeldAlarmRelays()).
static bool alarmsHeldAcrossConfig(uint8_t idx) {
  return idx < gConfig.monitorCount && gConfig.monitors[idx].sensorInterface == SENSOR_PULSE &&
         gRpmReadingBeforeRun[idx];
}

// Whether an alarm of `alarmType` ("high", "low", ...) switches the monitor's relays on, by its
// relay trigger (sendAlarm()).
static bool alarmTriggersRelay(const MonitorConfig &cfg, const char *alarmType) {
  return cfg.relayTrigger == RELAY_TRIGGER_ANY ||
         (cfg.relayTrigger == RELAY_TRIGGER_HIGH && strcmp(alarmType, "high") == 0) ||
         (cfg.relayTrigger == RELAY_TRIGGER_LOW && strcmp(alarmType, "low") == 0);
}

// Whether an alarm of the monitor has relays on (gRelayRuntime, RELAY_SRC_ALARM), and since when
// (`onAt`): an alarm switches its relays on together.
static bool alarmRelaysOnSince(uint8_t idx, unsigned long &onAt) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (gRelayRuntime[r].active && gRelayRuntime[r].ownerMonitor == idx && gRelayRuntime[r].source == RELAY_SRC_ALARM) {
      onAt = gRelayRuntime[r].activatedAt;
      return true;
    }
  }
  return false;
}

// A config gave the monitor another relay target or mask while an alarm of it had relays on
// (since `onAt`), and has switched those off (applyConfigUpdate()). A monitor whose latches the
// config keeps (alarmsHeldAcrossConfig()) makes no new edge for its alarm, which would switch on
// the relays the config names now, and waits for a measurement that may not come for as long as
// its sensor gives no pulses: its alarm switches them on here, as its edge would have (its relay
// trigger), from the time it switched the old ones on, so that a momentary relay's time and the
// safety limit of one that stays on until it is reset run on from then. Any other monitor's
// latches go with the config (reinitializeHardware()), and its next edge switches its relays.
static void moveHeldAlarmRelays(uint8_t idx, unsigned long onAt) {
  if (!alarmsHeldAcrossConfig(idx)) {
    return;
  }
  const MonitorConfig &cfg = gConfig.monitors[idx];
  const MonitorRuntime &state = gMonitorState[idx];
  const char *latched = state.highAlarmLatched ? "high" : (state.lowAlarmLatched ? "low" : nullptr);
  if (latched == nullptr || cfg.relayTargetClient[0] == '\0' || cfg.relayMask == 0 || !alarmTriggersRelay(cfg, latched)) {
    return;
  }
  triggerRemoteRelays(cfg.relayTargetClient, cfg.relayMask, true);
  activateRelayForMonitor(idx, cfg.relayMask, RELAY_SRC_ALARM, onAt);
  Serial.print(F("Relay moved with the config for the held "));
  Serial.print(latched);
  Serial.print(F(" alarm of monitor "));
  Serial.println(idx);
}

static void reinitializeHardware() {
  // Reinitialize I2C bus in case of configuration changes or bus issues
  Wire.end();
  delay(10);
  Wire.begin();
  Wire.setTimeout(I2C_WIRE_TIMEOUT_MS);  // Guard against indefinite blocking on bus hang

  // Reinitialize all monitor sensors with new configuration
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    const MonitorConfig &cfg = gConfig.monitors[i];
    
    // Configure digital pins if needed
    if (cfg.sensorInterface == SENSOR_DIGITAL) {
      if (cfg.primaryPin >= 0 && cfg.primaryPin < 255) {
        pinMode(cfg.primaryPin, INPUT_PULLUP);
      }
      if (cfg.secondaryPin >= 0 && cfg.secondaryPin < 255) {
        pinMode(cfg.secondaryPin, INPUT_PULLUP);
      }
    }
    
    // If sensor was in a failed/stuck state, notify server before clearing
    if (gMonitorState[i].sensorFailed) {
      Serial.print(F("Sending sensor-recovered for sensor "));
      Serial.println(cfg.name);
      if (checkAlarmRateLimit(i, "sensor-recovered")) {
        JsonDocument recovDoc;
        recovDoc["c"] = gDeviceUID;
        recovDoc["s"] = gConfig.siteName;
        recovDoc["k"] = cfg.sensorIndex;
        recovDoc["y"] = "sensor-recovered";
        recovDoc["rd"] = 0;
        recovDoc["t"] = noteEpochMinute(currentEpoch());
        publishNote(ALARM_FILE, recovDoc, true);
      }
    }

    // A pulse monitor that reads as before a charger programming run (gRpmReadingBeforeRun, see
    // readPulseSensor()) has no measurement to judge its alarms by, and evaluateAlarms() holds
    // them until a count that started after the run measures something: one whose sensor gives
    // no pulses may never get there. Cleared here, an alarm would be reported cleared and not
    // raised again, so its latches and the edge that waits to go out are held too, also when the
    // config changed its thresholds: there is no reading to judge them by. Its evidence goes, as
    // every monitor's. The config started the count again of a monitor it changed
    // (resetPulseMonitor(), which takes the mark away), so such a monitor is cleared and judged
    // anew, and the alarms of a monitor whose alarms it switched off are cleared already
    // (applyConfigUpdate(), which also moves the relays of a held alarm to those it names).
    const bool alarmsHeld = alarmsHeldAcrossConfig(i);
    // The sensor-recovered note above, of a monitor that had failed, is a clear to the server: a
    // monitor whose latches are held re-asserts its latched edge (NEW-B, see
    // validateSensorReading()), which goes out with the first measurement in alarm. Any other
    // monitor's latches go below, and a clear goes out for them.
    if (alarmsHeld && gMonitorState[i].sensorFailed) {
      queueLatchedAlarmReassertion(i, gMonitorState[i].currentValue);
    }

    // If alarm was latched, send clear to server before resetting
    if (!alarmsHeld && (gMonitorState[i].highAlarmLatched || gMonitorState[i].lowAlarmLatched)) {
      Serial.print(F("Clearing latched alarm for sensor "));
      Serial.println(cfg.name);
      JsonDocument clearDoc;
      clearDoc["c"] = gDeviceUID;
      clearDoc["s"] = gConfig.siteName;
      clearDoc["k"] = cfg.sensorIndex;
      clearDoc["y"] = "clear";
      clearDoc["rd"] = 0;
      clearDoc["t"] = noteEpochMinute(currentEpoch());
      publishNote(ALARM_FILE, clearDoc, true);
    }

    // Reset monitor runtime state for hardware changes
    gMonitorState[i].highAlarmDebounceCount = 0;
    gMonitorState[i].lowAlarmDebounceCount = 0;
    gMonitorState[i].highClearDebounceCount = 0;
    gMonitorState[i].lowClearDebounceCount = 0;
    if (!alarmsHeld) {
      gMonitorState[i].highAlarmLatched = false;
      gMonitorState[i].lowAlarmLatched = false;
      gMonitorState[i].pendingAlarm = ALARM_PENDING_NONE;  // C-T01: latches reset; drop any unsent edge
    }
    gMonitorState[i].consecutiveFailures = 0;
    gMonitorState[i].stuckReadingCount = 0;
    gMonitorState[i].sensorFailed = false;
    gMonitorState[i].lastValidReading = 0.0f;
    gMonitorState[i].hasLastValidReading = false;
    gMonitorState[i].lastReportedValue = -9999.0f;
  }
  
  // Re-attach Notecard after Wire reinit
  tankalarm_ensureNotecardBinding(notecard);

  // Reconfigure Notecard hub settings (may have changed due to power mode)
  configureNotecardHubMode();
  
  Serial.println(F("Hardware reinitialized after config update"));
}

static void resetTelemetryBaselines() {
  for (uint8_t i = 0; i < MAX_MONITORS; ++i) {
    gMonitorState[i].lastReportedValue = -9999.0f;
  }
}

static void clearPendingConfigAckState() {
  gPendingConfigAck = false;
  gPendingConfigAckRepeated = false;
  gPendingConfigAckVersion[0] = '\0';
  gPendingConfigAckSuccess = true;
  strlcpy(gPendingConfigAckMessage, "Config applied and persisted", sizeof(gPendingConfigAckMessage));
  gPendingConfigAckRetryAt = 0;
  gPendingConfigAckRetryDelayMs = 5000UL;
}

static bool isPendingConfigAckRetryDue() {
  if (gPendingConfigAckRetryAt == 0) {
    return true;
  }
  return (long)(millis() - gPendingConfigAckRetryAt) >= 0;
}

static void schedulePendingConfigAckRetry() {
  unsigned long delayMs = gPendingConfigAckRetryDelayMs;
  if (delayMs < 5000UL) {
    delayMs = 5000UL;
  }
  gPendingConfigAckRetryAt = millis() + delayMs;
  if (gPendingConfigAckRetryDelayMs < 60000UL) {
    gPendingConfigAckRetryDelayMs *= 2;
    if (gPendingConfigAckRetryDelayMs > 60000UL) {
      gPendingConfigAckRetryDelayMs = 60000UL;
    }
  }
}

static void attemptPendingConfigAckSend() {
  if (!gPendingConfigAck || !isPendingConfigAckRetryDue()) {
    return;
  }
  // Not while a result of charger programming is in RAM alone, such as the answer to a request
  // the config carried: flash did not take the journal, and the Notecard does not have the result
  // yet. Until the config is acknowledged the server sends it again, a minute apart and up to five
  // times (its MAX_CONFIG_DISPATCH_RETRIES), and with it the request: a client that restarted in
  // that time, before flash took the config, takes the request on again. Once flash has the
  // config, it has the request's answer too (gChargerAnsweredKept), and a restart does not take
  // it on again. The next pass looks again (retryPendingConfigAckIfDue()).
  // A config that arrives again and is set aside is acknowledged here too (answerRepeatedConfig()).
  static bool heldForResult = false;
  if (gSolarManager.chargerProgramming().resultOnlyInRam()) {
    if (!heldForResult) {
      Serial.println(F("Config ACK waits: a charger programming result is neither in flash nor with the Notecard yet"));
      heldForResult = true;
    }
    return;
  }
  heldForResult = false;
  if (sendConfigAck(gPendingConfigAckSuccess, gPendingConfigAckMessage, gPendingConfigAckVersion)) {
    clearPendingConfigAckState();
  } else {
    schedulePendingConfigAckRetry();
  }
}

// A config whose time ("_ts") is not later than that of the config this client holds, which is
// not applied again, and with it the charger request it carries. One with that very time is the
// config held, delivered once more (the server gives each config it sends a later time than the
// one before, so its own retries are applied): its request was answered when that config was
// applied, and the config file says so (gChargerAnsweredKept), also to a start whose journal
// lost the answer, which may have reached the server. It is acknowledged as an applied config
// is, when no result of charger programming is in RAM alone (attemptPendingConfigAckSend()):
// that acknowledgement stops the server from sending the config again, and with it the request.
// An acknowledgement that waits already answers for this client. While the config this client
// holds is not in flash (gConfigDirty), the acknowledgement waits for a save that succeeds
// (persistConfigIfDirty()), as for a config just applied: a restart would bring the config
// before it back, and the server would not send this one again. It never goes out as a failed
// one: that would end the server's sending all the same, and says nothing of this config.
static void answerRepeatedConfig(const char *cv) {
  if (gPendingConfigAck) {
    return;
  }
  strlcpy(gPendingConfigAckVersion, cv, sizeof(gPendingConfigAckVersion));
  gPendingConfigAck = true;
  gPendingConfigAckRepeated = true;
  gPendingConfigAckSuccess = true;
  strlcpy(gPendingConfigAckMessage, "Config bypassed: newer version already exists", sizeof(gPendingConfigAckMessage));
  gPendingConfigAckRetryAt = 0;
  gPendingConfigAckRetryDelayMs = 5000UL;
  if (gConfigDirty) {
    return;  // persistConfigIfDirty() sends it once flash has the config
  }
  attemptPendingConfigAckSend();
}

static void applyConfigUpdate(const JsonDocument &doc) {
  bool hardwareChanged = false;
  
  if (!doc["site"].isNull()) {
    strlcpy(gConfig.siteName, doc["site"].as<const char *>(), sizeof(gConfig.siteName));
  }
  if (!doc["deviceLabel"].isNull()) {
    strlcpy(gConfig.deviceLabel, doc["deviceLabel"].as<const char *>(), sizeof(gConfig.deviceLabel));
  }
  if (!doc["serverFleet"].isNull()) {
    strlcpy(gConfig.serverFleet, doc["serverFleet"].as<const char *>(), sizeof(gConfig.serverFleet));
  }
  if (!doc["clientFleet"].isNull()) {
    const char *newFleet = doc["clientFleet"].as<const char *>();
    if (newFleet && strcmp(gConfig.clientFleet, newFleet) != 0) {
      strlcpy(gConfig.clientFleet, newFleet, sizeof(gConfig.clientFleet));
      hardwareChanged = true;  // Fleet change requires Notecard hub.set reconfiguration
    }
  }
  // Product UID: allow server to push a Notehub product UID to unconfigured devices
  if (!doc["productUid"].isNull()) {
    const char *newPuid = doc["productUid"].as<const char *>();
    if (newPuid && strcmp(gConfig.productUid, newPuid) != 0) {
      strlcpy(gConfig.productUid, newPuid, sizeof(gConfig.productUid));
      hardwareChanged = true;  // Product UID change requires Notecard hub.set reconfiguration
    }
  }
  if (!doc["sampleSeconds"].isNull()) {
    gConfig.sampleSeconds = doc["sampleSeconds"].as<uint16_t>();
  }
  if (!doc["reportHour"].isNull()) {
    gConfig.reportHour = doc["reportHour"].as<uint8_t>();
  }
  if (!doc["reportMinute"].isNull()) {
    gConfig.reportMinute = doc["reportMinute"].as<uint8_t>();
  }
  if (!doc["dailyEmail"].isNull()) {
    strlcpy(gConfig.dailyEmail, doc["dailyEmail"].as<const char *>(), sizeof(gConfig.dailyEmail));
  }
  
  // Handle clear button configuration
  if (!doc["clearButtonPin"].isNull()) {
    int8_t newPin = doc["clearButtonPin"].as<int8_t>();
    if (newPin != gConfig.clearButtonPin) {
      gConfig.clearButtonPin = newPin;
      hardwareChanged = true;  // Need to reinitialize button pin
    }
  }
  if (!doc["clearButtonActiveHigh"].isNull()) {
    gConfig.clearButtonActiveHigh = doc["clearButtonActiveHigh"].as<bool>();
  }
  
  // Handle power saving configuration
  if (!doc["solarPowered"].isNull()) {
    bool newSolarPowered = doc["solarPowered"].as<bool>();
    if (newSolarPowered != gConfig.solarPowered) {
      gConfig.solarPowered = newSolarPowered;
      hardwareChanged = true;  // Need to reconfigure Notecard hub settings
    }
  }

  // Handle battery configuration (chemistry + nominal pack voltage).
  // Mirrors the loadConfigFromFlash() parser: when present, this overrides
  // any prior thresholds via initBatteryConfig() so chemistry changes pushed
  // from the server take effect without requiring a reboot.
  if (!doc["batteryConfig"].isNull()) {    JsonObjectConst batCfg = doc["batteryConfig"].as<JsonObjectConst>();
    bool batEnabled = batCfg["enabled"].is<bool>() ? batCfg["enabled"].as<bool>() : true;
    BatteryType bt = batCfg["batteryType"].is<int>()
      ? (BatteryType)batCfg["batteryType"].as<int>()
      : gConfig.batteryMonitor.batteryType;
    uint8_t nominalV = batCfg["nominalVoltage"].is<int>()
      ? (uint8_t)batCfg["nominalVoltage"].as<int>()
      : gConfig.batteryMonitor.nominalVoltage;
    BatteryType prevType = gConfig.batteryMonitor.batteryType;
    uint8_t prevNominal  = gConfig.batteryMonitor.nominalVoltage;
    bool prevEnabled     = gConfig.batteryMonitor.enabled;
    initBatteryConfig(&gConfig.batteryMonitor, bt, nominalV);
    gConfig.batteryMonitor.enabled = batEnabled && (bt != BATTERY_TYPE_NONE);
    gSolarManager.setPackVolts(configuredPackVolts());
    gSolarManager.setPackChemistry(chargerCheckChemistry());
    // The voltage as initBatteryConfig() keeps it: the server sends 0 for no battery, which is
    // kept as 12, and the same config sent again would otherwise ask for a charger check each time.
    if (prevType != bt || prevNominal != gConfig.batteryMonitor.nominalVoltage ||
        prevEnabled != gConfig.batteryMonitor.enabled) {
      Serial.print(F("Battery config updated: type="));
      Serial.print(batteryTypeLabel(bt));
      Serial.print(F(" nominalV="));
      Serial.print(gConfig.batteryMonitor.nominalVoltage);
      Serial.print(F(" enabled="));
      Serial.println(gConfig.batteryMonitor.enabled ? F("yes") : F("no"));
      // The charger's settings are judged against the battery: judge them again, and send the
      // server the new report at once, since someone is waiting for it at the config page.
      requestChargerCheck();
    }
  }

  // Handle solar charger (SunSaver MPPT via RS-485) configuration update.
  // I-24 fix (v1.6.13): mirror the loadConfigFromFlash()/saveConfigToFlash()
  // schema so server-pushed solarCharger changes actually take effect at
  // runtime instead of being silently dropped and overwritten on next save.
  // If the enabled flag or transport parameters change, restart the
  // SolarManager so the RS-485 transport picks up the new settings.
  const uint8_t chargerBefore = gConfig.solarCharger.modbusSlaveId;  // see withdrawChargerProgramForOtherCharger()
  const bool chargerWasOn = gConfig.solarCharger.enabled;            // and bindChargerDutyBeforeOtherCharger()
  if (!doc["solarCharger"].isNull()) {
    JsonObjectConst solarCfg = doc["solarCharger"].as<JsonObjectConst>();
    bool prevEnabled  = gConfig.solarCharger.enabled;
    uint8_t prevSlave = gConfig.solarCharger.modbusSlaveId;
    uint16_t prevBaud = gConfig.solarCharger.modbusBaudRate;
    uint16_t prevTo   = gConfig.solarCharger.modbusTimeoutMs;

    if (solarCfg["enabled"].is<bool>())            gConfig.solarCharger.enabled = solarCfg["enabled"].as<bool>();
    if (solarCfg["slaveId"].is<int>())             gConfig.solarCharger.modbusSlaveId = (uint8_t)solarCfg["slaveId"].as<int>();
    if (solarCfg["baudRate"].is<int>())            gConfig.solarCharger.modbusBaudRate = (uint16_t)solarCfg["baudRate"].as<int>();
    if (solarCfg["timeoutMs"].is<int>())           gConfig.solarCharger.modbusTimeoutMs = (uint16_t)solarCfg["timeoutMs"].as<int>();
    if (solarCfg["pollIntervalSec"].is<int>())     gConfig.solarCharger.pollIntervalSec = (uint16_t)solarCfg["pollIntervalSec"].as<int>();
    if (solarCfg["batteryLowV"].is<float>())       gConfig.solarCharger.batteryLowVoltage = solarCfg["batteryLowV"].as<float>();
    if (solarCfg["batteryCriticalV"].is<float>())  gConfig.solarCharger.batteryCriticalVoltage = solarCfg["batteryCriticalV"].as<float>();
    if (solarCfg["batteryHighV"].is<float>())      gConfig.solarCharger.batteryHighVoltage = solarCfg["batteryHighV"].as<float>();
    if (solarCfg["alertOnLow"].is<bool>())         gConfig.solarCharger.alertOnLowBattery = solarCfg["alertOnLow"].as<bool>();
    if (solarCfg["alertOnFault"].is<bool>())       gConfig.solarCharger.alertOnFault = solarCfg["alertOnFault"].as<bool>();
    if (solarCfg["alertOnCommFail"].is<bool>())    gConfig.solarCharger.alertOnCommFailure = solarCfg["alertOnCommFail"].as<bool>();
    if (solarCfg["includeInDaily"].is<bool>())     gConfig.solarCharger.includeInDailyReport = solarCfg["includeInDaily"].as<bool>();

    // Sanitize and clamp configuration parameters (Task 1.3)
    sanitizeSolarConfig(gConfig.solarCharger);

    // The link's settings as sanitizeSolarConfig() keeps them: it replaces a value out of range
    // (the 200 ms timeout of older configs by 500, say), and the same config sent again would
    // otherwise restart the link and ask for a charger check each time.
    bool transportChanged = (prevSlave != gConfig.solarCharger.modbusSlaveId) ||
                            (prevBaud  != gConfig.solarCharger.modbusBaudRate) ||
                            (prevTo    != gConfig.solarCharger.modbusTimeoutMs);

    if (gConfig.solarCharger.enabled && (!prevEnabled || transportChanged)) {
      // (Re)initialize transport with the new config.
      gSolarManager.end();
      if (gSolarManager.begin(gConfig.solarCharger)) {
        Serial.println(F("Solar charger reinitialized via config update"));
        addSerialLog("Solar charger reinitialized via config update");
        requestChargerCheck();
      } else {
        Serial.println(F("Solar charger reinit FAILED via config update"));
        addSerialLog("Solar charger reinit failed via config update");
      }
    } else if (!gConfig.solarCharger.enabled && prevEnabled) {
      gSolarManager.end();
      gSolarManager.setConfig(gConfig.solarCharger);  // for a look at the charger that is owed: see setup()
      Serial.println(F("Solar charger disabled via config update"));
      addSerialLog("Solar charger disabled via config update");
    } else if (!gConfig.solarCharger.enabled) {
      gSolarManager.setConfig(gConfig.solarCharger);  // as above: the link's settings may have changed
    } else if (gConfig.solarCharger.enabled && prevEnabled && !transportChanged) {
      // Non-transport change: refresh thresholds/flags directly (Task 1.1)
      uint16_t prevPoll = gSolarManager.getConfig().pollIntervalSec;
      gSolarManager.setConfig(gConfig.solarCharger);
      if (prevPoll != gConfig.solarCharger.pollIntervalSec) {
        gSolarManager.forcePollSoon();
      }
      Serial.println(F("Solar: runtime config refreshed (no transport restart)"));
    }
  }
  // Charger programming, for every config this client applies: one without "program", and so
  // one without a "solarCharger" block, withdraws a request that waits. The battery block and
  // the charger block above have been applied, and the link restarted if the transport changed,
  // so the client's own refusals go by the new config. A config that names another charger
  // withdraws it first, also when it carries the request again, and a look owed to no charger
  // the journal names stays with the one the config named before, also when it turns the
  // charger off.
  bindChargerDutyBeforeOtherCharger(chargerBefore, chargerWasOn);
  withdrawChargerProgramForOtherCharger(chargerBefore);
  handleChargerProgramRequest(doc["solarCharger"]["program"].as<JsonObjectConst>());
  // A request that waits goes on only while the client could still take it on.
  withdrawUnsuitedChargerProgram();

  // Handle Vin voltage divider configuration
  if (!doc["vinMonitor"].isNull()) {
    JsonObjectConst vinCfg = doc["vinMonitor"].as<JsonObjectConst>();
    bool wasEnabled = gConfig.vinMonitor.enabled;
    gConfig.vinMonitor.enabled = vinCfg["enabled"].is<bool>() ? vinCfg["enabled"].as<bool>() : false;
    if (vinCfg["pin"].is<int>()) {
      uint8_t newPin = (uint8_t)vinCfg["pin"].as<int>();
      if (newPin <= 7) gConfig.vinMonitor.analogPin = newPin;
    }
    if (vinCfg["r1Kohm"].is<float>() && vinCfg["r1Kohm"].as<float>() > 0.0f) {
      gConfig.vinMonitor.r1Kohm = vinCfg["r1Kohm"].as<float>();
    }
    if (vinCfg["r2Kohm"].is<float>() && vinCfg["r2Kohm"].as<float>() > 0.0f) {
      gConfig.vinMonitor.r2Kohm = vinCfg["r2Kohm"].as<float>();
    }
    if (vinCfg["pollIntervalSec"].is<int>()) {
      gConfig.vinMonitor.pollIntervalSec = (uint16_t)vinCfg["pollIntervalSec"].as<int>();
    }
    if (gConfig.vinMonitor.enabled && !wasEnabled) {
      gLastVinPollMillis = 0;  // Force immediate first read
      gVinVoltage = 0.0f;
      Serial.println(F("Vin monitor enabled"));
    } else if (!gConfig.vinMonitor.enabled && wasEnabled) {
      gVinVoltage = 0.0f;
      Serial.println(F("Vin monitor disabled"));
    }
  }

  // Handle Solar-Only (No Battery) configuration update
  if (!doc["solarOnlyConfig"].isNull()) {
    JsonObjectConst soCfg = doc["solarOnlyConfig"].as<JsonObjectConst>();
    bool wasEnabled = gConfig.solarOnlyConfig.enabled;
    gConfig.solarOnlyConfig.enabled = soCfg["enabled"].is<bool>() ? soCfg["enabled"].as<bool>() : false;
    if (soCfg["startupDebounceVoltage"].is<float>()) gConfig.solarOnlyConfig.startupDebounceVoltage = soCfg["startupDebounceVoltage"].as<float>();
    if (soCfg["startupDebounceSec"].is<int>()) gConfig.solarOnlyConfig.startupDebounceSec = (uint16_t)soCfg["startupDebounceSec"].as<int>();
    if (soCfg["startupWarmupSec"].is<int>()) gConfig.solarOnlyConfig.startupWarmupSec = (uint16_t)soCfg["startupWarmupSec"].as<int>();
    if (soCfg["sensorGateVoltage"].is<float>()) gConfig.solarOnlyConfig.sensorGateVoltage = soCfg["sensorGateVoltage"].as<float>();
    if (soCfg["sunsetVoltage"].is<float>()) gConfig.solarOnlyConfig.sunsetVoltage = soCfg["sunsetVoltage"].as<float>();
    if (soCfg["sunsetConfirmSec"].is<int>()) gConfig.solarOnlyConfig.sunsetConfirmSec = (uint16_t)soCfg["sunsetConfirmSec"].as<int>();
    if (soCfg["opportunisticReportHours"].is<int>()) gConfig.solarOnlyConfig.opportunisticReportHours = (uint16_t)soCfg["opportunisticReportHours"].as<int>();
    if (soCfg["batteryFailureFallback"].is<bool>()) gConfig.solarOnlyConfig.batteryFailureFallback = soCfg["batteryFailureFallback"].as<bool>();
    if (soCfg["batteryFailureThreshold"].is<int>()) gConfig.solarOnlyConfig.batteryFailureThreshold = (uint8_t)soCfg["batteryFailureThreshold"].as<int>();
    if (gConfig.solarOnlyConfig.enabled && !wasEnabled) {
      // Device is already running with stable power — skip startup debounce.
      // performStartupDebounce() is only called from setup() on boot.
      gSolarOnlyStartupComplete = true;
      gSolarOnlySensorsReady = true;
      gSolarOnlySunsetActive = false;
      gSolarOnlyStateSaved = false;
      loadSolarStateFromFlash();
      Serial.println(F("Solar-only mode enabled (runtime)"));
      addSerialLog("Solar-only mode enabled via config update");
    } else if (!gConfig.solarOnlyConfig.enabled && wasEnabled) {
      gSolarOnlyStartupComplete = true;
      gSolarOnlySensorsReady = true;
      gSolarOnlyBatteryFailed = false;
      gSolarOnlyBatFailCount = 0;
      Serial.println(F("Solar-only mode disabled"));
      addSerialLog("Solar-only mode disabled via config update");
    }
  }

  // Handle remote-tunable power conservation thresholds
  if (!doc["powerEcoEnterV"].isNull()) gConfig.powerEcoEnterV = doc["powerEcoEnterV"].as<float>();
  if (!doc["powerLowEnterV"].isNull()) gConfig.powerLowEnterV = doc["powerLowEnterV"].as<float>();
  if (!doc["powerCriticalEnterV"].isNull()) gConfig.powerCriticalEnterV = doc["powerCriticalEnterV"].as<float>();
  if (!doc["powerEcoExitV"].isNull()) gConfig.powerEcoExitV = doc["powerEcoExitV"].as<float>();
  if (!doc["powerLowExitV"].isNull()) gConfig.powerLowExitV = doc["powerLowExitV"].as<float>();
  if (!doc["powerCriticalExitV"].isNull()) gConfig.powerCriticalExitV = doc["powerCriticalExitV"].as<float>();

  // Validate hysteresis: exit voltage must be greater than enter voltage for each tier
  if (gConfig.powerEcoExitV > 0.0f && gConfig.powerEcoEnterV > 0.0f &&
      gConfig.powerEcoExitV <= gConfig.powerEcoEnterV) {
    gConfig.powerEcoExitV = gConfig.powerEcoEnterV + 0.2f;
    Serial.println(F("WARNING: powerEcoExitV <= powerEcoEnterV — corrected (+0.2V)"));
  }
  if (gConfig.powerLowExitV > 0.0f && gConfig.powerLowEnterV > 0.0f &&
      gConfig.powerLowExitV <= gConfig.powerLowEnterV) {
    gConfig.powerLowExitV = gConfig.powerLowEnterV + 0.2f;
    Serial.println(F("WARNING: powerLowExitV <= powerLowEnterV — corrected (+0.2V)"));
  }
  if (gConfig.powerCriticalExitV > 0.0f && gConfig.powerCriticalEnterV > 0.0f &&
      gConfig.powerCriticalExitV <= gConfig.powerCriticalEnterV) {
    gConfig.powerCriticalExitV = gConfig.powerCriticalEnterV + 0.2f;
    Serial.println(F("WARNING: powerCriticalExitV <= powerCriticalEnterV — corrected (+0.2V)"));
  }

  // Handle remote-tunable health check interval
  if (!doc["healthCheckBaseIntervalMs"].isNull()) {
    gConfig.healthCheckBaseIntervalMs = (uint32_t)doc["healthCheckBaseIntervalMs"].as<int>();
  }

  if (!doc["sensors"].isNull()) {
    hardwareChanged = true;  // Monitor configuration affects hardware
    JsonArrayConst sensors = doc["sensors"].as<JsonArrayConst>();
    uint8_t newCount = min<uint8_t>(sensors.size(), MAX_MONITORS);

    // Clean up state for monitors being removed (count decreasing)
    for (uint8_t i = newCount; i < gConfig.monitorCount; ++i) {
      // Send recovery/clear notes for removed monitors with active alarms
      if (gMonitorState[i].sensorFailed) {
        JsonDocument recovDoc;
        recovDoc["c"] = gDeviceUID;
        recovDoc["s"] = gConfig.siteName;
        recovDoc["k"] = gConfig.monitors[i].sensorIndex;
        recovDoc["y"] = "sensor-recovered";
        recovDoc["rd"] = 0;
        recovDoc["t"] = noteEpochMinute(currentEpoch());
        publishNote(ALARM_FILE, recovDoc, true);
      }
      if (gMonitorState[i].highAlarmLatched || gMonitorState[i].lowAlarmLatched) {
        JsonDocument clearDoc;
        clearDoc["c"] = gDeviceUID;
        clearDoc["s"] = gConfig.siteName;
        clearDoc["k"] = gConfig.monitors[i].sensorIndex;
        clearDoc["y"] = "clear";
        clearDoc["rd"] = 0;
        clearDoc["t"] = noteEpochMinute(currentEpoch());
        publishNote(ALARM_FILE, clearDoc, true);
      }
      // Zero out stale runtime state so it's clean if monitor is re-added later
      memset(&gMonitorState[i], 0, sizeof(MonitorRuntime));
      resetPulseMonitor(i);  // and its pulse count
    }

    const uint8_t oldCount = gConfig.monitorCount;
    gConfig.monitorCount = newCount;
    for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
      // Capture previous state before config update
      const MonitorConfig was = gConfig.monitors[i];
      bool wasAlarmsEnabled = gConfig.monitors[i].alarmsEnabled;
      bool wasStuckEnabled = gConfig.monitors[i].stuckDetectionEnabled;
      char wasRelayTarget[48];
      strlcpy(wasRelayTarget, gConfig.monitors[i].relayTargetClient, sizeof(wasRelayTarget));
      uint8_t wasRelayMask = gConfig.monitors[i].relayMask;

      JsonObjectConst t = sensors[i];
      parseMonitorFromJson(gConfig.monitors[i], t, i);
      // A monitor in a slot that held none, or another sensor than before, or one counted another
      // way: its pulse count starts as at boot (resetPulseMonitor()). One the config leaves as it
      // was keeps its count, also when the config gives its accumulated mode again, unchanged:
      // started again there, an accumulated count would end with the sample under way, whose
      // time ran from before the config (pollPulseSampler()), and a count of a few seconds would
      // be taken as a measurement, one that may read 0.
      if (i >= oldCount || pulseMonitorChanged(was, gConfig.monitors[i])) {
        resetPulseMonitor(i);
      }

      // BugFix 04022026: When alarmsEnabled transitions from true to false,
      // clear any latched alarm state and send a "clear" note to the server.
      // Previously, stale highAlarmLatched/lowAlarmLatched persisted and were
      // reported in daily reports, causing phantom alarms on the dashboard.
      if (wasAlarmsEnabled && !gConfig.monitors[i].alarmsEnabled) {
        gMonitorState[i].pendingAlarm = ALARM_PENDING_NONE;  // C-T01: never retry once alarms are off
        if (gMonitorState[i].highAlarmLatched || gMonitorState[i].lowAlarmLatched) {
          gMonitorState[i].highAlarmLatched = false;
          gMonitorState[i].lowAlarmLatched = false;
          gMonitorState[i].highAlarmDebounceCount = 0;
          gMonitorState[i].lowAlarmDebounceCount = 0;
          gMonitorState[i].highClearDebounceCount = 0;
          gMonitorState[i].lowClearDebounceCount = 0;
          // Send explicit clear so server clears its alarmActive flag
          sendAlarm(i, "clear", gMonitorState[i].currentValue);
          // Deactivate any local alarm (relay/buzzer)
          activateLocalAlarm(i, false);
        }
      }

      // BugFix 04022026: When stuckDetectionEnabled transitions true -> false,
      // clear sensorFailed and related state. Previously, a sensor marked as
      // failed would remain suppressed (no alarms, no telemetry) until reboot.
      if (wasStuckEnabled && !gConfig.monitors[i].stuckDetectionEnabled) {
        if (gMonitorState[i].sensorFailed) {
          // Send recovery note so server clears its sensor-stuck alarm
          JsonDocument recovDoc;
          recovDoc["c"] = gDeviceUID;
          recovDoc["s"] = gConfig.siteName;
          recovDoc["k"] = gConfig.monitors[i].sensorIndex;
          recovDoc["y"] = "sensor-recovered";
          recovDoc["rd"] = 0;
          recovDoc["t"] = noteEpochMinute(currentEpoch());
          publishNote(ALARM_FILE, recovDoc, true);
          // C-T01 (NEW-B): the server takes it as a clear, so the latched edge is re-asserted
          // (see validateSensorReading()). reinitializeHardware() below drops it with the latch
          // of a monitor whose alarms it clears, and sends a clear; a monitor whose alarms it
          // holds (a pulse monitor that reads as before a charger programming run) keeps both,
          // and the edge goes out with the first measurement in alarm.
          queueLatchedAlarmReassertion(i, gMonitorState[i].currentValue);
        }
        gMonitorState[i].sensorFailed = false;
        gMonitorState[i].stuckReadingCount = 0;
        gMonitorState[i].consecutiveFailures = 0;
        gMonitorState[i].hasLastValidReading = false;
        gMonitorState[i].recoveryCount = 0;
      }

      // BugFix 04022026: When relay config is removed from an existing monitor
      // (relayMask set to 0 or relayTargetClient cleared), deactivate active
      // relays that were energized under the old config. Previously, relay
      // runtime state persisted and relays stayed energized indefinitely.
      if (isMonitorRelayActive(i)) {
        bool relayRemoved = (gConfig.monitors[i].relayMask == 0) ||
                            (gConfig.monitors[i].relayTargetClient[0] == '\0');
        bool relayTargetChanged = (wasRelayTarget[0] != '\0') &&
                                  (strcmp(wasRelayTarget, gConfig.monitors[i].relayTargetClient) != 0);
        bool relayMaskChanged = (wasRelayMask != 0) && (wasRelayMask != gConfig.monitors[i].relayMask);
        if (relayRemoved || relayTargetChanged || relayMaskChanged) {
          unsigned long alarmRelaysOnAt = 0;  // see moveHeldAlarmRelays()
          const bool alarmRelaysOn = alarmRelaysOnSince(i, alarmRelaysOnAt);
          // Deactivate relays using the OLD config (where the target/mask was)
          if (wasRelayTarget[0] != '\0' && wasRelayMask != 0) {
            triggerRemoteRelays(wasRelayTarget, wasRelayMask, false);
          }
          uint8_t activeMask = getMonitorActiveRelayMask(i);
          deactivateRelayForMonitor(i, activeMask);
          Serial.print(F("Relay deactivated: config removed/changed for monitor "));
          Serial.println(i);
          if (alarmRelaysOn && !relayRemoved) {
            moveHeldAlarmRelays(i, alarmRelaysOnAt);
          }
        }
      }

      // BugFix 04022026: Reset unload tracking unconditionally when the field
      // is present, not only when enabled. Previously, disabling trackUnloads
      // left stale peak/epoch state that could cause false unload events if
      // the feature was later re-enabled.
      if (!t["trackUnloads"].isNull()) {
        gMonitorState[i].unloadTracking = false;
        gMonitorState[i].unloadPeakInches = 0.0f;
        gMonitorState[i].unloadPeakEpoch = 0.0;
      }
    }
  }

  gConfigDirty = true;
  
  if (hardwareChanged) {
    reinitializeHardware();
    // Hardware change invalidates old sensor baselines — force fresh readings
    resetTelemetryBaselines();
    // Reset power state so voltage thresholds are re-evaluated cleanly
    gPowerState = POWER_STATE_NORMAL;
    gPowerStateDebounce = 0;
  }
  
  printHardwareRequirements(gConfig);
  printConfigSummary();
  scheduleNextDailyReport();
  Serial.println(F("Configuration updated from server"));
  addSerialLog("Config updated from server");
}

static void persistConfigIfDirty() {
  if (!gConfigDirty) {
    return;
  }
  // A look owed to no charger the journal named was bound to the one the config named before it
  // named another, or turned the charger off (bindChargerDutyBeforeOtherCharger()): the config
  // waits until flash has the journal that says so, which Supervisor::maintain() writes again
  // until it does.
  if (gChargerDutyBindingUnsaved) {
    if (gSolarManager.chargerProgramming().journalUnsaved()) {
      return;
    }
    gChargerDutyBindingUnsaved = false;
  }

#ifdef FILESYSTEM_AVAILABLE
  static bool warned = false;
  if (!isStorageAvailable()) {
    if (!warned) {
      Serial.println(F("Warning: Filesystem unavailable - skipping config persistence"));
      warned = true;
    }
    return;
  }
#endif

  if (saveConfigToFlash(gConfig)) {
    gConfigDirty = false;
    // BugFix v1.6.2 (I-11): Now that config is safely on flash, send the deferred ACK.
    if (gPendingConfigAck) {
      gPendingConfigAckSuccess = true;
      if (!gPendingConfigAckRepeated) {  // one for a config set aside says so (answerRepeatedConfig())
        strlcpy(gPendingConfigAckMessage, "Config applied and persisted", sizeof(gPendingConfigAckMessage));
      }
      attemptPendingConfigAckSend();
    }
  } else {
    // Persistence failed — notify server so it can flag the issue. Not for a config set aside:
    // its acknowledgement waits for a save that succeeds (answerRepeatedConfig()).
    if (gPendingConfigAck && !gPendingConfigAckRepeated) {
      gPendingConfigAckSuccess = false;
      strlcpy(gPendingConfigAckMessage, "Flash persistence failed", sizeof(gPendingConfigAckMessage));
      attemptPendingConfigAckSend();
    }
  }
}

static void retryPendingConfigAckIfDue() {
  if (!gPendingConfigAck || gConfigDirty) {
    return;
  }
  attemptPendingConfigAckSend();
}

/**
 * Attempt to recover a hung I2C bus.
 * Thin wrapper around tankalarm_recoverI2CBus() from TankAlarm_I2C.h,
 * providing Client-specific DFU guard and watchdog kick.
 */
static void recoverI2CBus() {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  // Provide a watchdog-kick callback for the shared recovery function
  auto kickWd = []() {
    #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
    #else
      IWatchdog.reload();
    #endif
  };
  tankalarm_recoverI2CBus(gDfuInProgress, kickWd);
#else
  tankalarm_recoverI2CBus(gDfuInProgress);
#endif
}

/**
 * Publish an I2C recovery diagnostic event via Notecard.
 *
 * Sends a lightweight "diag.qo" note containing trigger type, cumulative
 * recovery count, current I2C error count, and timestamp.  Only publishes
 * when the Notecard is reachable (SENSOR_ONLY trigger); for NOTECARD_FAILURE
 * and DUAL_FAILURE triggers the Notecard is down, so the event is recorded
 * only in the daily counter and Serial log.
 *
 * Rate-limited to at most one note per 60 seconds to prevent flooding
 * during rapid-fire recovery cycles.
 */
static void logI2CRecoveryEvent(I2CRecoveryTrigger trigger) {
  // Rate limit: at most one diagnostic note per 60 seconds
  static unsigned long lastDiagNoteMillis = 0;
  const unsigned long DIAG_RATE_LIMIT_MS = 60000UL;
  unsigned long now = millis();

  if (!gNotecardAvailable || (now - lastDiagNoteMillis < DIAG_RATE_LIMIT_MS && lastDiagNoteMillis != 0)) {
    // Can't publish (Notecard down) or rate-limited — just log to Serial
    Serial.print(F("I2C recovery event (trigger="));
    Serial.print((uint8_t)trigger);
    Serial.print(F(", count="));
    Serial.print(gI2cBusRecoveryCount);
    Serial.println(F(") — not published"));
    return;
  }

  lastDiagNoteMillis = now;

  JsonDocument doc;
  doc["ev"] = "i2c-recovery";
  doc["trigger"] = (uint8_t)trigger;
  doc["count"] = gI2cBusRecoveryCount;
  doc["i2c_errs"] = gCurrentLoopI2cErrors;
  doc["cl_ok"] = gCurrentLoopReadsOk;
  doc["cl_fault"] = gLastClFaultReason;
  doc["cl_dur_us"] = gLastClBurstMicros;
  double epoch = currentEpoch();
  if (epoch > 0) {
    doc["t"] = epoch;
  }

  publishNote(DIAG_FILE, doc, false);  // false = don't force immediate sync
  Serial.print(F("I2C recovery event published (trigger="));
  Serial.print((uint8_t)trigger);
  Serial.println(F(")"));
}

/**
 * Read a 4-20mA current loop value from the A0602 expansion module.
 * Thin wrapper around tankalarm_readCurrentLoopMilliamps() from TankAlarm_I2C.h,
 * using the runtime-configurable I2C address from gConfig.
 */
static float readCurrentLoopMilliamps(int16_t channel) {
  // Use runtime-configurable I2C address (falls back to compile-time default)
  uint8_t i2cAddr = gConfig.currentLoopI2cAddress;
  if (i2cAddr < 0x08 || i2cAddr > 0x77 || i2cAddr == NOTECARD_I2C_ADDRESS) {
    i2cAddr = CURRENT_LOOP_I2C_ADDRESS;
  }
  return tankalarm_readCurrentLoopMilliamps(channel, i2cAddr);
}

static float linearMap(float value, float inMin, float inMax, float outMin, float outMax) {
  if (fabs(inMax - inMin) < 0.0001f) {
    return outMin;
  }
  float pct = (value - inMin) / (inMax - inMin);
  pct = constrain(pct, 0.0f, 1.0f);
  return outMin + pct * (outMax - outMin);
}

static bool validateSensorReading(uint8_t idx, float reading) {
  if (idx >= gConfig.monitorCount) {
    return false;
  }

  // Reject non-finite readings (NaN/inf) up front. A NaN compares false against every
  // bound below, so without this gate a faulted reading (e.g. an under-range current loop
  // returning NAN, or a degenerate linearMap) would slip through as "valid".
  if (!isfinite(reading)) {
    MonitorRuntime &nfState = gMonitorState[idx];
    nfState.consecutiveFailures++;
    if (nfState.consecutiveFailures >= SENSOR_FAILURE_THRESHOLD && !nfState.sensorFailed) {
      nfState.sensorFailed = true;
      Serial.print(F("Non-finite sensor reading for monitor "));
      Serial.println(gConfig.monitors[idx].name);
      if (checkAlarmRateLimit(idx, "sensor-fault")) {
        JsonDocument doc;
        doc["c"] = gDeviceUID;
        doc["s"] = gConfig.siteName;
        doc["k"] = gConfig.monitors[idx].sensorIndex;
        doc["y"] = "sensor-fault";
        doc["t"] = noteEpochMinute(currentEpoch());
        publishNote(ALARM_FILE, doc, true);
      }
    }
    return false;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  // Calculate valid range based on sensor type
  float minValid;
  float maxValid;
  
  // Check if sensor has native range configured (current loop or analog with voltage range)
  bool hasNativeRange = (cfg.sensorRangeMax > cfg.sensorRangeMin);
  bool isCurrentLoop = (cfg.sensorInterface == SENSOR_CURRENT_LOOP);
  bool isAnalogWithVoltageRange = (cfg.sensorInterface == SENSOR_ANALOG && 
                                    cfg.analogVoltageMax > cfg.analogVoltageMin &&
                                    hasNativeRange);
  
  if ((isCurrentLoop || isAnalogWithVoltageRange) && hasNativeRange) {
    // For sensors with native range, calculate max from sensor range
    if (cfg.objectType == OBJECT_GAS) {
      // Gas pressure: bound is just the raw range (no inches conversion / mount add).
      maxValid = cfg.sensorRangeMax * 1.1f;
    } else if (isCurrentLoop && cfg.currentLoopType == CURRENT_LOOP_ULTRASONIC) {
      // Ultrasonic: max level is sensorMountHeight (when tank is full)
      maxValid = cfg.sensorMountHeight * 1.1f;
    } else {
      // Pressure-driven liquid level: include SG so bounds match the actual fluid column.
      float conversionFactor = getPressureConversionFactorByName(cfg.sensorRangeUnit);
      float sg = getEffectiveSpecificGravity(cfg);
      maxValid = ((cfg.sensorRangeMax * conversionFactor / sg) + cfg.sensorMountHeight) * 1.1f;
    }
    minValid = -maxValid * 0.1f;
  } else if (cfg.sensorInterface == SENSOR_DIGITAL) {
    // Digital sensors have simple 0/1 values
    minValid = -0.5f;
    maxValid = 1.5f;
  } else {
    // For RPM and other sensors without native range, use alarm thresholds as reference
    maxValid = cfg.highAlarmThreshold * 2.0f; // Allow up to 2x high alarm as valid
    minValid = -maxValid * 0.1f;
  }
  
  if (reading < minValid || reading > maxValid) {
    state.consecutiveFailures++;
    if (state.consecutiveFailures >= SENSOR_FAILURE_THRESHOLD) {
      if (!state.sensorFailed) {
        state.sensorFailed = true;
        Serial.print(F("Sensor failure detected for monitor "));
        Serial.println(cfg.name);
        // Send sensor failure alert with rate limiting
        if (checkAlarmRateLimit(idx, "sensor-fault")) {
          JsonDocument doc;
          doc["c"] = gDeviceUID;
          doc["s"] = gConfig.siteName;
          doc["k"] = cfg.sensorIndex;
          doc["y"] = "sensor-fault";
          doc["rd"] = reading;
          doc["t"] = noteEpochMinute(currentEpoch());
          publishNote(ALARM_FILE, doc, true);
        }
      }
    }
    return false;
  }

  // Check for stuck sensor (same reading multiple times)
  // BugFix v1.6.2 (M-12): Exempt monitors actively tracking an unload — a slowly
  // emptying tank legitimately produces near-identical readings that would
  // otherwise trip the stuck detector.
  // Not a pulse monitor's reading from before a charger programming run once it no longer stands
  // in (sampleBeforeRun, see readPulseSensor()): a count after the run timed out, and the reading
  // is the old one again, not a level that changes slowly. Such a reading is not taken for an
  // unload either, so an unload tracked from before the run would never end, and a sensor that
  // gives no pulses any more would never be found stuck.
  bool exemptFromStuck = cfg.trackUnloads && state.unloadTracking && !state.sampleBeforeRun;
  if (cfg.stuckDetectionEnabled && !exemptFromStuck && state.hasLastValidReading && fabs(reading - state.lastValidReading) < 0.05f) {
    state.stuckReadingCount++;
    if (state.stuckReadingCount >= SENSOR_STUCK_THRESHOLD) {
      if (!state.sensorFailed) {
        state.sensorFailed = true;
        Serial.print(F("Stuck sensor detected for monitor "));
        Serial.println(cfg.name);
        // Send stuck sensor alert with rate limiting
        if (checkAlarmRateLimit(idx, "sensor-stuck")) {
          JsonDocument doc;
          doc["c"] = gDeviceUID;
          doc["s"] = gConfig.siteName;
          doc["k"] = cfg.sensorIndex;
          doc["y"] = "sensor-stuck";
          doc["rd"] = reading;
          doc["t"] = noteEpochMinute(currentEpoch());
          publishNote(ALARM_FILE, doc, true);
        }
      }
      return false;
    }
  } else {
    state.stuckReadingCount = 0;
  }

  // Reading is valid - reset failure counters
  state.consecutiveFailures = 0;
  if (state.sensorFailed) {
    state.recoveryCount++;
    // Require 3 consecutive good readings before declaring recovered
    if (state.recoveryCount >= 3) {
      state.sensorFailed = false;
      state.recoveryCount = 0;
      Serial.print(F("Sensor recovered for monitor "));
      Serial.println(cfg.name);
      // Send recovery notification (rate-limited)
      if (checkAlarmRateLimit(idx, "sensor-recovered")) {
        JsonDocument doc;
        doc["c"] = gDeviceUID;
        doc["s"] = gConfig.siteName;
        doc["k"] = cfg.sensorIndex;
        doc["y"] = "sensor-recovered";
        doc["rd"] = reading;
        doc["t"] = noteEpochMinute(currentEpoch());
        publishNote(ALARM_FILE, doc, true);
      }
      // C-T01 (NEW-B): the server treats sensor-recovered as a clear and has already replaced
      // the alarm type with sensor-fault, but the level latch was held through the failure.
      // Queue a publish-only re-assertion of the latched edge; this pass's evaluateAlarms()
      // sends it after its gates (Phase B on current-loop devices). No I/O here. Like any
      // pending edge (including one already pending from before the failure), it is sent
      // only while the sample is in alarm: a reading in the latch's release zone (level moved
      // during the outage, or a stuck float recovered by changing state) holds it, so no
      // false alarm, and the normal debounce's clear then supersedes it; if the level returns
      // to alarm before the latch clears, it is sent then. A config publishes sensor-recovered
      // too: one that turns stuck detection off (applyConfigUpdate()), and reinitializeHardware()
      // for a monitor that had failed. reinitializeHardware() then clears the latches of most
      // monitors, a pending edge with them, and sends a clear (NEW-A), so client and server
      // agree and the level re-latches from fresh samples. A pulse monitor that reads as before
      // a charger programming run keeps its latches (C-A02: there is no reading to judge them
      // by), and there the edge is re-asserted as here. The I2C sensor-only recovery in loop()
      // clears sensorFailed silently; the server's fresh-telemetry sensor-fault self-clear still
      // drops the level alarm on that path (C-A04).
      queueLatchedAlarmReassertion(idx, reading);
    }
  }
  state.lastValidReading = reading;
  state.hasLastValidReading = true;
  return true;
}

// C-T01 (NEW-B): a sensor-recovered note went out, which the server takes as a clear, while the
// monitor keeps its latch: the latched edge is queued as the pending one, a publish-only
// re-assertion that evaluateAlarms() sends from a later sample in alarm (retryPendingAlarm()).
// Nothing when the monitor's alarms are off, an edge is pending already, or no latch is set.
// `reading` resolves the alarm type of a digital monitor, and only that.
static void queueLatchedAlarmReassertion(uint8_t idx, float reading) {
  if (idx >= gConfig.monitorCount) {
    return;
  }
  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];
  if (!cfg.alarmsEnabled || state.pendingAlarm != ALARM_PENDING_NONE) {
    return;
  }
  if (cfg.sensorInterface == SENSOR_DIGITAL) {
    if (state.highAlarmLatched) {
      bool triggerOnActivated = true;
      (void)digitalAlarmCondition(cfg, reading, triggerOnActivated);  // resolves the type only
      state.pendingAlarm = triggerOnActivated ? ALARM_PENDING_TRIGGERED : ALARM_PENDING_NOT_TRIGGERED;
    }
  } else if (state.highAlarmLatched) {
    state.pendingAlarm = ALARM_PENDING_HIGH;
  } else if (state.lowAlarmLatched) {
    state.pendingAlarm = ALARM_PENDING_LOW;
  }
  if (state.pendingAlarm != ALARM_PENDING_NONE) {
    Serial.print(F("Re-asserting latched alarm after sensor recovery: "));
    Serial.println(cfg.name);
  }
}

// ============================================================================
// Sensor Type Helper Functions (extracted from readMonitorSensor for clarity)
// ============================================================================

/**
 * Read a digital (float switch) sensor.
 * The digitalSwitchMode field controls how the hardware is interpreted:
 * - "NO" (normally-open): Switch is open by default, closes when fluid is present
 *   - With INPUT_PULLUP: HIGH = switch open (no fluid), LOW = switch closed (fluid present)
 *   - activated when pin is LOW
 * - "NC" (normally-closed): Switch is closed by default, opens when fluid is present
 *   - With INPUT_PULLUP: LOW = switch closed (no fluid), HIGH = switch open (fluid present)
 *   - activated when pin is HIGH
 * Returns DIGITAL_SENSOR_ACTIVATED_VALUE or DIGITAL_SENSOR_NOT_ACTIVATED_VALUE.
 */
static float readDigitalSensor(const MonitorConfig &cfg, uint8_t idx) {
  int pin = (cfg.primaryPin >= 0 && cfg.primaryPin < 255) ? cfg.primaryPin : (2 + idx);
  pinMode(pin, INPUT_PULLUP);
  int level = digitalRead(pin);

  bool isNormallyClosed = (strcmp(cfg.digitalSwitchMode, "NC") == 0);

  // For NO switches: LOW = activated (switch closed, fluid present)
  // For NC switches: HIGH = activated (switch opened, fluid present)
  bool isActivated;
  if (isNormallyClosed) {
    isActivated = (level == HIGH); // NC switch opens (goes HIGH) when activated
  } else {
    isActivated = (level == LOW);  // NO switch closes (goes LOW) when activated
  }

  return isActivated ? DIGITAL_SENSOR_ACTIVATED_VALUE : DIGITAL_SENSOR_NOT_ACTIVATED_VALUE;
}

/**
 * Read an analog voltage sensor (e.g., Dwyer 626 with 0-10V, 1-5V, 0-5V output).
 * Uses pressure-to-height conversion based on sensor native range.
 *
 * Configuration:
 * - analogVoltageMin/Max: Voltage output range (e.g., 0-10V, 1-5V)
 * - sensorRangeMin/Max: Pressure range in sensorRangeUnit (e.g., 0-5 PSI)
 * - sensorMountHeight: Height of sensor above tank bottom (inches)
 *
 * Returns liquid height in inches.
 */
static float readAnalogSensor(const MonitorConfig &cfg, uint8_t idx) {
  // Use explicit bounds check for channel (A0602 has channels 0-7)
  int channel = (cfg.primaryPin >= 0 && cfg.primaryPin < 8) ? cfg.primaryPin : 0;

  // Validate that we have a valid sensor range configured
  if (cfg.sensorRangeMax <= cfg.sensorRangeMin || cfg.analogVoltageMax <= cfg.analogVoltageMin) {
    return NAN; // Invalid configuration — fault rather than report a plausible-but-fake 0
  }

  // Read voltage (Opta A0602 analog inputs: 0-10V mapped to 0-4095)
  float total = 0.0f;
  const uint8_t samples = 8;
  for (uint8_t s = 0; s < samples; ++s) {
    int raw = analogRead(channel);
    total += (float)raw / 4095.0f * 10.0f; // Convert to 0-10V
    delay(2);
  }
  float voltage = total / samples;

  // Store raw voltage reading for telemetry
  gMonitorState[idx].currentSensorVoltage = voltage;

  // Live-zero fault guard (Fix 2): a sensor with an elevated minimum output voltage
  // (e.g. a 1-5V transducer) reading far below that minimum is unpowered or disconnected.
  // Return NAN so validateSensorReading() escalates a sensor-fault instead of letting
  // linearMap() produce a negative value that is then silently clamped to a fabricated 0.0.
  if (cfg.analogVoltageMin >= 0.5f && voltage < cfg.analogVoltageMin * 0.2f) {
    return NAN;
  }

  // Map voltage to sensor's native pressure units
  float pressure = linearMap(voltage, cfg.analogVoltageMin, cfg.analogVoltageMax,
                             cfg.sensorRangeMin, cfg.sensorRangeMax);

  // Gas pressure monitors: report the raw pressure in its native unit (no level conversion).
  if (cfg.objectType == OBJECT_GAS) {
    if (pressure < 0.0f) pressure = 0.0f;
    return pressure;
  }

  // Convert pressure to liquid height in inches using fluid SG (defaults to water=1.0).
  // inches_of_fluid = (pressure * 27.68 in_H2O/PSI) / SG
  float conversionFactor = getPressureConversionFactorByName(cfg.sensorRangeUnit);
  float sg = getEffectiveSpecificGravity(cfg);
  float liquidAboveSensor = (pressure * conversionFactor) / sg;

  // Total height from tank bottom = liquid above sensor + sensor mount height
  float levelInches = liquidAboveSensor + cfg.sensorMountHeight;

  // Clamp: minimum is 0 (empty tank)
  if (levelInches < 0.0f) levelInches = 0.0f;

  return levelInches;
}

/**
 * v2.1.3: 4-20mA signal-clipping detector (the "silent failure" guard).
 *
 * A starved transmitter does NOT fail to 0mA — it plateaus. The loop passes through the
 * A0602's internal 100R sense resistor, so the maximum current the supply can push before
 * the transmitter drops below its datasheet minimum voltage is:
 *     clipMa = (Vsupply - sensorMinVoltage) / 100R  =  (Vsupply - Vmin) * 10  [mA per volt]
 * e.g. an 11.5V battery with a 10V-minimum sensor clips at 15mA: a 90%-full tank that
 * needs 18.4mA reads 15mA and silently charts as 68%. The reading is VALID at low
 * currents and only lies near the ceiling — so we flag, never fault.
 *
 * Supply voltage source by mode:
 *   DAC mode:  fixed 11.0V (AD74412R full-scale output). Note the sobering corollary: a
 *              strict-10V transmitter on DAC power clips at ~10mA (mid-scale).
 *   PWM mode:  getEffectiveBatteryVoltage() — SunSaver MPPT via Modbus preferred, analog
 *              Vin divider fallback (strict priority, cache-only, no bus I/O here). If
 *              neither source has data (e.g. RS-485 down and no divider), the assessment
 *              is skipped and `vsup` is simply absent from telemetry — the operator then
 *              relies on the existing stuck-reading detection.
 *   Disabled:  skipped — the external supply (e.g. a 24V PSU) is not monitored by us.
 *
 * Outputs (MonitorRuntime): clipSuspected + lastSupplyVoltage, emitted in telemetry as
 * `clip:1` / `vsup`. A separate low-headroom advisory (`lv:1`) is emitted when the supply
 * cannot guarantee FULL-SCALE 20mA (Vsupply < Vmin + 2.0V + 0.2V buffer), i.e. "this
 * reading may be fine, but high readings from this sensor cannot be trusted right now".
 */
static void assessLoopClipping(const MonitorConfig &cfg, uint8_t idx, float milliamps, bool pwmMode) {
  MonitorRuntime &st = gMonitorState[idx];
  st.clipSuspected = false;
  st.lastSupplyVoltage = 0.0f;
  if (!cfg.loopPowerEnabled) {
    return; // externally powered full-time: supply unknown/unmonitored
  }
  float vsup;
  if (pwmMode) {
    vsup = getEffectiveBatteryVoltage();
    if (vsup <= 0.1f) {
      return; // no voltage source available — cannot compute a ceiling
    }
  } else {
    vsup = 11.0f; // DAC mode drives the AD74412R full-scale output
  }
  st.lastSupplyVoltage = vsup;
  float minV = (cfg.sensorMinVoltage >= 0.5f && cfg.sensorMinVoltage <= 30.0f)
                   ? cfg.sensorMinVoltage : 10.0f;
  float clipMa = (vsup - minV) * 10.0f; // 100R sense resistor: 10mA per volt of headroom
  if (clipMa < 0.0f) clipMa = 0.0f;
  // Quarter-mA margin: a reading at/above the ceiling is indistinguishable from a plateau.
  if (milliamps >= clipMa - 0.25f) {
    st.clipSuspected = true;
    Serial.print(F("WARNING: CL ch"));
    Serial.print(cfg.currentLoopChannel);
    Serial.print(F(" possible mA clipping: reading "));
    Serial.print(milliamps, 2);
    Serial.print(F(" mA >= ceiling "));
    Serial.print(clipMa, 2);
    Serial.print(F(" mA (vsup="));
    Serial.print(vsup, 2);
    Serial.print(F("V, sensorMin="));
    Serial.print(minV, 1);
    Serial.println(F("V) - treat high readings as suspect"));
  }
}

/**
 * Read a 4-20mA current loop sensor (pressure or ultrasonic).
 * Handles both pressure sensors (mounted near bottom) and ultrasonic sensors
 * (mounted on top) via the currentLoopType configuration.
 * Returns liquid height in inches.
 */
static float readCurrentLoopSensor(const MonitorConfig &cfg, uint8_t idx) {
  // Use explicit bounds check for current loop channel
  int16_t channel = (cfg.currentLoopChannel >= 0 && cfg.currentLoopChannel < 8) ? cfg.currentLoopChannel : 0;
  
  // Validate that we have a valid sensor range configured
  if (cfg.sensorRangeMax <= cfg.sensorRangeMin) {
    gMonitorState[idx].currentSensorMa = 0.0f;
    return NAN; // Invalid configuration — fault
  }

  // Resolve current-loop expansion module address
  uint8_t i2cAddr = gConfig.currentLoopI2cAddress;
  if (i2cAddr < 0x08 || i2cAddr > 0x77 || i2cAddr == NOTECARD_I2C_ADDRESS) {
    i2cAddr = CURRENT_LOOP_I2C_ADDRESS;
  }

  // ---- Sensor loop power (v2.1.0 DAC; v2.1.3 reinstates selectable PWM mode) ----
  // Three supported modes:
  //   DAC (default): the channel's own DAC drives ~11V out the sensor's +/- terminals and
  //     a current ADC is overlaid on the same channel (bipolar scale). 2-wire, no gate
  //     MOSFET in the path — but supply is capped at 11V minus the ~2V full-scale drop
  //     across the AD74412R's internal 100R sense resistor.
  //   PWM: a P1-P4 high-side transistor switches an external 12-24V supply (e.g. the
  //     12-13V battery-float rail) for transmitters that need more headroom than the DAC
  //     can give. The gate is SOFT-RAMPED up/down (~1s) — the retired pre-2.1.0 code's
  //     hard 0->100% step is the inrush/flyback stress profile implicated in the P1
  //     MOSFET failure. The sensor channel is a plain externally-powered current ADC
  //     (unipolar scale).
  //   Disabled: loop is powered externally full-time; channel is a plain current ADC.
  // Channel config is re-applied on every duty cycle because the AD74412R returns to an
  // unconfigured state whenever the expansion loses power.
  const bool pwmMode = (cfg.loopPowerMode == LOOP_POWER_MODE_PWM);
  const int16_t pwmCh = (cfg.loopPowerPwmChannel >= 0 && cfg.loopPowerPwmChannel < 4)
                            ? cfg.loopPowerPwmChannel : 0;
  if (cfg.loopPowerEnabled && pwmMode) {
    // Soft-start the gate over ~1s to eliminate capacitive inrush.
    tankalarm_rampUpPwm((uint8_t)pwmCh, i2cAddr);
    // The ramp steps are fire-and-forget; send one final ACK-checked full-on frame as the
    // "did the expansion accept PWM" probe so a NACKing expansion still faults cleanly.
    bool pwmOk = false;
    for (uint8_t attempt = 0; attempt < 3 && !pwmOk; ++attempt) {
      if (attempt > 0) delay(5);
      pwmOk = tankalarm_setPwm((uint8_t)pwmCh, 10000, 9999, i2cAddr);
    }
    if (!pwmOk) {
      Serial.print(F("WARNING: Failed to enable PWM loop power on P"));
      Serial.print(pwmCh + 1);
      Serial.println(F(" via I2C"));
      gMonitorState[idx].lastLoopPowerOk = false;
      gMonitorState[idx].currentSensorMa = 0.0f;
      gMonitorState[idx].sampleReused = true;
      gLastClFaultReason = CL_FAULT_PWM_NACK;
      tankalarm_rampDownPwm((uint8_t)pwmCh, i2cAddr); // soft-stop even on failure paths
      (void)tankalarm_setExpansionLeds(0x00, i2cAddr);
      return NAN;
    }

    // Configure the SENSOR channel as an externally-powered current ADC. Single frame;
    // the expansion applies it during the warmup below (ACK means queued, not applied).
    bool configOk = false;
    for (uint8_t attempt = 0; attempt < 3 && !configOk; ++attempt) {
      if (attempt > 0) delay(5);
      configOk = tankalarm_configureCurrentAdcChannel((uint8_t)channel, i2cAddr);
    }
    if (!configOk) {
      Serial.print(F("WARNING: A0602 channel "));
      Serial.print(channel);
      Serial.println(F(" SET CH_ADC NACKed"));
      gMonitorState[idx].lastLoopPowerOk = false;
      gMonitorState[idx].currentSensorMa = 0.0f;
      gMonitorState[idx].sampleReused = true;
      gLastClFaultReason = CL_FAULT_CONFIG_NACK;
      tankalarm_rampDownPwm((uint8_t)pwmCh, i2cAddr);
      (void)tankalarm_setExpansionLeds(0x00, i2cAddr);
      return NAN;
    }
    gMonitorState[idx].lastLoopPowerOk = true;

    // Pilot light: the SENSOR channel's yellow face LED mirrors loop power, same as DAC
    // mode, so a technician sees each powered sampling burst regardless of mode.
    (void)tankalarm_setExpansionLeds((uint8_t)(1u << (uint8_t)channel), i2cAddr);

    // Warmup honoring the configured value, chunked with watchdog kicks (the retired
    // implementation hardcoded 3000ms and never kicked).
    uint32_t warmupRemaining = cfg.loopPowerWarmup;
    while (warmupRemaining > 0) {
      uint32_t chunk = (warmupRemaining > 500UL) ? 500UL : warmupRemaining;
      delay(chunk);
      warmupRemaining -= chunk;
#ifdef TANKALARM_WATCHDOG_AVAILABLE
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
#else
      IWatchdog.reload();
#endif
#endif
    }
    // NOTE: the retired implementation verified the applied channel function here via
    // GET 0x40 and hard-faulted on mismatch. Intentionally NOT reinstated: v2.1.2 bench
    // forensics showed the 0x40 answer buffer returns stale bytes on current A0602
    // firmware. The framed-read CRC/channel-echo + live-zero guards cover mis-config.
  } else if (cfg.loopPowerEnabled) {
    bool powerOk = false;
    for (uint8_t attempt = 0; attempt < 3 && !powerOk; ++attempt) {
      if (attempt > 0) delay(5);
      powerOk = tankalarm_configureDacLoopPowered((uint8_t)channel, i2cAddr);
    }
    if (!powerOk) {
      Serial.print(F("WARNING: A0602 channel "));
      Serial.print(channel);
      Serial.println(F(" DAC loop-power configuration failed (NACK/bad ACK)"));
      gMonitorState[idx].lastLoopPowerOk = false;
      gMonitorState[idx].currentSensorMa = 0.0f;
      gMonitorState[idx].sampleReused = true;
      gLastClFaultReason = CL_FAULT_CONFIG_NACK;
      (void)tankalarm_disableDacLoopPowered((uint8_t)channel, i2cAddr);
      (void)tankalarm_setExpansionLeds(0x00, i2cAddr);
      return NAN;
    }
    gMonitorState[idx].lastLoopPowerOk = true;

    // Pilot light: the channel's yellow face LED mirrors loop power so a technician can
    // see each powered sampling burst at the cabinet.
    (void)tankalarm_setExpansionLeds((uint8_t)(1u << (uint8_t)channel), i2cAddr);

    // Loop stabilization: let the transmitter boot and its output settle while the DAC
    // holds the loop at 11V. Kick the watchdog in chunks so a long configured warmup
    // cannot starve it.
    uint32_t warmupRemaining = cfg.loopPowerWarmup;
    while (warmupRemaining > 0) {
      uint32_t chunk = (warmupRemaining > 500UL) ? 500UL : warmupRemaining;
      delay(chunk);
      warmupRemaining -= chunk;
#ifdef TANKALARM_WATCHDOG_AVAILABLE
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
#else
      IWatchdog.reload();
#endif
#endif
    }
  } else {
    // Externally powered loop: no DAC drive — just (re)configure the channel as a plain
    // externally-powered current ADC before sampling.
    bool configOk = false;
    for (uint8_t attempt = 0; attempt < 3 && !configOk; ++attempt) {
      if (attempt > 0) delay(5);
      configOk = tankalarm_configureCurrentAdcChannel((uint8_t)channel, i2cAddr);
    }
    if (!configOk) {
      Serial.print(F("WARNING: A0602 channel "));
      Serial.print(channel);
      Serial.println(F(" SET CH_ADC NACKed"));
      gMonitorState[idx].currentSensorMa = 0.0f;
      gMonitorState[idx].sampleReused = true;
      gLastClFaultReason = CL_FAULT_CONFIG_NACK;
      return NAN;
    }
  }

  const uint8_t numSamples = 5;
  float total = 0.0f;
  uint8_t validSamples = 0;
  uint32_t burstMicros = 0;  // v2.1.4: cumulative on-the-wire framed-read time (excludes settle delays)

  for (uint8_t s = 0; s < numSamples; ++s) {
    // Framed Blueprint GET protocol with CRC + channel-echo validation. Rejects
    // corrupted / cross-talked frames instead of accepting them as plausible 4-20mA.
    // v2.1.2: the loop-power modes use DIFFERENT ADC scales on the expansion —
    // internally-powered DAC loop = bipolar +/-25mA (zero current at mid-scale);
    // PWM-switched and externally-powered loops = plain current ADC, unipolar 0-25mA.
    // Using the unipolar formula on a DAC-loop channel shifted every reading by the
    // +25mA offset/2 (e.g. a real 4.51mA loop transmitted as 10.245mA).
    uint32_t readStartUs = micros();
    float sample = (cfg.loopPowerEnabled && !pwmMode)
                       ? tankalarm_readLoopPoweredCurrentAdcFramed((uint8_t)channel, i2cAddr)
                       : tankalarm_readCurrentAdcFramed((uint8_t)channel, i2cAddr);
    burstMicros += micros() - readStartUs;
    if (sample >= 0.0f) {
      total += sample;
      validSamples++;
    }
    if (s < numSamples - 1) {
      delay(cfg.loopPowerSampleDelay);
#ifdef TANKALARM_WATCHDOG_AVAILABLE
      if (cfg.loopPowerEnabled) {
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();
#else
        IWatchdog.reload();
#endif
      }
#endif
    }
  }
  // v2.1.4: this global was declared for the diag.qo cl_dur_us field but never assigned —
  // every diagnostic carried cl_dur_us:0. Record the accumulated framed-read time here.
  gLastClBurstMicros = burstMicros;

  // Power the loop back down between duty cycles and clear the pilot LED.
  // DAC mode: channel returns to high-impedance. PWM mode: soft ramp-down (~1s) so the
  // gate MOSFET absorbs inductive flyback gradually instead of snapping off.
  if (cfg.loopPowerEnabled) {
    if (pwmMode) {
      tankalarm_rampDownPwm((uint8_t)pwmCh, i2cAddr);
    } else {
      bool offOk = false;
      for (uint8_t attempt = 0; attempt < 3 && !offOk; ++attempt) {
        if (attempt > 0) delay(5);
        offOk = tankalarm_disableDacLoopPowered((uint8_t)channel, i2cAddr);
      }
      if (!offOk) {
        Serial.print(F("WARNING: Failed to disable DAC loop power on channel "));
        Serial.print(channel);
        Serial.println(F(" via I2C"));
        gCurrentLoopI2cErrors++;
      }
    }
    (void)tankalarm_setExpansionLeds(0x00, i2cAddr);
  }

  // Validate we got at least one good reading
  float milliamps;
  if (validSamples == 0) {
    gCurrentLoopI2cErrors++;
    gLastClFaultReason = CL_FAULT_READ_FAIL;
    gMonitorState[idx].currentSensorMa = 0.0f;
    gMonitorState[idx].sampleReused = true;
    return NAN;
  }
  milliamps = total / validSamples;

  // v2.1.3: assess supply-voltage clipping BEFORE the guards so the diagnostic line and
  // telemetry can carry the flag alongside an otherwise-valid reading.
  assessLoopClipping(cfg, idx, milliamps, pwmMode);

  // v2.1.2 diagnosis aid: one line per sampling burst with the averaged loop reading, so a
  // mis-scaled/mis-wired sensor is visible on the serial console without a Notehub round trip.
  Serial.print(F("CL ch"));
  Serial.print(channel);
  Serial.print(F(": "));
  Serial.print(milliamps, 3);
  Serial.print(F(" mA (n="));
  Serial.print(validSamples);
  Serial.print(F("/"));
  Serial.print(numSamples);
  Serial.print(F(", power="));
  if (!cfg.loopPowerEnabled) Serial.print(F("ext"));
  else if (pwmMode) { Serial.print(F("pwm@P")); Serial.print((int)(pwmCh + 1)); }
  else Serial.print(F("dac"));
  if (gMonitorState[idx].lastSupplyVoltage > 0.1f) {
    Serial.print(F(", vsup="));
    Serial.print(gMonitorState[idx].lastSupplyVoltage, 2);
  }
  if (gMonitorState[idx].clipSuspected) Serial.print(F(", CLIP?"));
  Serial.println(F(")"));

  gMonitorState[idx].currentSensorMa = milliamps;

  // Over-range and Fault guards
  if (milliamps > CURRENT_LOOP_OVER_RANGE_MA) {
    gCurrentLoopI2cErrors++;
    gCurrentLoopOverRange++;
    gLastClFaultReason = CL_FAULT_OVER_RANGE;
    gMonitorState[idx].currentSensorMa = 0.0f;
    gMonitorState[idx].sampleReused = true;
    return NAN;
  }

  if (milliamps < CURRENT_LOOP_FAULT_MA) {
    // Live-zero threshold breach. This is a real, valid A0602 read (framed + CRC-validated)
    // that came back below 4mA — which conventionally means the current loop is open, the
    // sensor is unpowered, or the sensor is genuinely reporting a below-live-zero fault.
    // Preserve the raw reading in currentSensorMa (already set at line ~5709) so telemetry
    // can surface it for diagnosis, and flag the fault explicitly instead of returning NAN
    // with a stale fault reason.
    gLastClFaultReason = CL_FAULT_UNDER_RANGE;
    gMonitorState[idx].sampleReused = true;
    return NAN;
  }

  gCurrentLoopReadsOk++;
  gLastClFaultReason = CL_FAULT_NONE;

  if (cfg.hasLearnedCalibration && cfg.objectType != OBJECT_GAS) {
    float level = cfg.calSlope * milliamps + cfg.calOffset;
    if (cfg.calTempCoef != 0.0f) {
      level += cfg.calTempCoef * (cfg.calTempF - 70.0f);
    }
    if (level < 0.0f) level = 0.0f;
    return level;
  }

  float levelInches;
  if (cfg.currentLoopType == CURRENT_LOOP_ULTRASONIC) {
    float distanceNative = linearMap(milliamps, 4.0f, 20.0f,
                                     cfg.sensorRangeMin, cfg.sensorRangeMax);
    float distanceInches = distanceNative * getDistanceConversionFactorByName(cfg.sensorRangeUnit);
    levelInches = cfg.sensorMountHeight - distanceInches;
    if (levelInches < 0.0f) levelInches = 0.0f;
  } else {
    float pressure = linearMap(milliamps, 4.0f, 20.0f,
                               cfg.sensorRangeMin, cfg.sensorRangeMax);
    if (cfg.objectType == OBJECT_GAS) {
      if (pressure < 0.0f) pressure = 0.0f;
      return pressure;
    }
    float conversionFactor = getPressureConversionFactorByName(cfg.sensorRangeUnit);
    float sg = getEffectiveSpecificGravity(cfg);
    float liquidAboveSensor = (pressure * conversionFactor) / sg;
    levelInches = liquidAboveSensor + cfg.sensorMountHeight;
    if (levelInches < 0.0f) levelInches = 0.0f;
  }
  return levelInches;
}

/**
 * Read a pulse/RPM sensor via cooperative state machine.
 * Each call does a short polling burst then returns.
 * When the configured sample duration elapses, the result is finalized.
 * Between samples, the last computed reading is returned immediately.
 */
static float readPulseSensor(const MonitorConfig &cfg, uint8_t idx) {
  initPulseSamplers();

  PulseSamplerContext &pctx = gPulseSampler[idx];

  // Start a new sample if idle
  if (pctx.state == PULSE_STATE_IDLE) {
    startPulseSample(idx, cfg);
  }

  // Poll the sampler (non-blocking burst)
  pollPulseSampler(idx);

  // A charger programming run cut into this monitor's count: until a count that started after the
  // run measures something, the reading is the one from before the run, and is not a new
  // measurement (restartPulseCountsAfterChargerRun()). Nor is a result that only stands in for one
  // (resultStandsIn): that of the count the run cut into, and that of a count of the time between
  // two pulses that saw no second one, which is the reading from before the run again.
  // sampleMonitors() does not take such a reading for an unload (sampleBeforeRun), nor validate it
  // (sampleStandsIn) until a count that started after the run has ended. Every count of the time
  // between two pulses that ends while the mark holds started after the run (the run's count was
  // started again), and from the first that saw no second pulse on, the reading is validated, as a
  // time-out's reading is without a run: a sensor that gives no pulses any more is found stuck as
  // it would be without the run, also while an unload is tracked (validateSensorReading()), and
  // does not hide behind the mark for good.
  if (gRpmReadingBeforeRun[idx]) {
    if (pctx.resultReady && !pctx.resultStandsIn) {
      gRpmReadingBeforeRun[idx] = false;
      gRpmTimedOutAfterRun[idx] = false;
    } else {
      if (pctx.resultReady && pctx.useTimeBased) {
        gRpmTimedOutAfterRun[idx] = true;
      }
      gMonitorState[idx].sampleReused = true;
      gMonitorState[idx].sampleBeforeRun = true;
      gMonitorState[idx].sampleStandsIn = !gRpmTimedOutAfterRun[idx];
    }
  }

  // Until a count of this monitor has ended, since boot or since a config started its count again
  // (resetPulseMonitor()), the reading is the placeholder that the sampler gives meanwhile (0), not
  // a measurement: with samples a few seconds apart and a count of a minute, a dozen of them would
  // raise a low alarm or switch its relay before anything was measured. It is taken as a reading
  // from before a run is: marked reused, so evaluateAlarms() neither latches nor clears an alarm
  // with it, nor restores a relay after boot on it; not taken for an unload (sampleBeforeRun); and
  // standing in, so sampleMonitors() does not validate it: it counts towards no stuck sensor, the
  // last valid value stands (0 as at boot, also after a config: resetPulseMonitor()), and it gets
  // no time. A count ends with its result, a measurement or that of a count of the time between
  // two pulses that saw no second one in its time (the last reading, the placeholder at first),
  // which is a reading from then on, as before. The first reading that is a measurement goes out
  // whatever its change (gPulseMeasured, sampleMonitors()).
  if (pctx.resultReady) {
    gPulseCountEnded[idx] = true;
  } else if (!gPulseCountEnded[idx]) {
    gMonitorState[idx].sampleReused = true;
    gMonitorState[idx].sampleBeforeRun = true;
    gMonitorState[idx].sampleStandsIn = true;
  }

  // Return the best available reading
  return readPulseSensorResult(idx);
}

// ============================================================================
// readMonitorSensor — dispatches to sensor-type-specific helpers
// ============================================================================

static float readMonitorSensor(uint8_t idx) {
  if (idx >= gConfig.monitorCount) {
    return 0.0f;
  }

  // Default to fresh each cycle; specific sensor paths mark reuse when needed.
  gMonitorState[idx].sampleReused = false;
  gMonitorState[idx].sampleBeforeRun = false;
  gMonitorState[idx].sampleStandsIn = false;

  const MonitorConfig &cfg = gConfig.monitors[idx];

  switch (cfg.sensorInterface) {
    case SENSOR_DIGITAL:      return readDigitalSensor(cfg, idx);
    case SENSOR_ANALOG:       return readAnalogSensor(cfg, idx);
    case SENSOR_CURRENT_LOOP: return readCurrentLoopSensor(cfg, idx);
    case SENSOR_PULSE:        return readPulseSensor(cfg, idx);
    default:                  return NAN;  // Unknown/invalid interface — treat as a fault, not a 0 reading
  }
}

// True if any configured monitor uses the 4-20mA current-loop interface (A0602). Used to
// decide whether to defer Notecard outbox trimming until AFTER sampling, so the heavy Notecard
// I2C traffic in trimTelemetryOutbox() does not share the bus with the timing-sensitive A0602
// transactions (the Blueprint protocol assumes a sole bus master).
static bool hasCurrentLoopMonitor() {
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (gConfig.monitors[i].sensorInterface == SENSOR_CURRENT_LOOP) {
      return true;
    }
  }
  return false;
}

static void sampleMonitors() {
  // Solar-only sensor voltage gating: skip sampling if power is insufficient
  if (isSolarOnlyActive() && !isSensorVoltageGateOpen()) {
    return;  // Voltage too low for reliable sensor readings
  }

  // v2.0.46: TWO-PHASE sampling pass to guarantee single-owner bus access for the timing-
  // sensitive A0602 (current-loop) reads. The Notecard is an I2C slave, but every
  // publishNote()/trim is a HOST-initiated transaction that can hold the shared Wire bus for up
  // to ~30s; running one between two A0602 frames corrupts the framed read. So on current-loop
  // devices we (A) acquire + validate ALL sensors with NO Notecard I/O, then (B) evaluate
  // alarms/unloads and publish telemetry AFTER every A0602 read is complete. Devices with no
  // current-loop monitor keep the original interleaved behaviour (no isolation needed).
  const bool deferPublishes = hasCurrentLoopMonitor();
  if (!deferPublishes) {
    trimTelemetryOutbox();
  } else {
    // Drain any stale bytes a prior Notecard transaction may have left in the Wire RX buffer
    // so they cannot be misread as the first bytes of an A0602 answer frame.
    while (Wire.available()) { (void)Wire.read(); }
  }

  // ---- Phase A: acquire + validate every sensor (NO Notecard publishes when deferring) ----
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    const double sampleEpoch = currentEpoch();
    float inches = readMonitorSensor(i);

    // Validate sensor reading
    if (gMonitorState[i].sampleStandsIn) {
      // A pulse monitor's reading from before a charger programming run, or its placeholder before
      // a count of it has ended (readPulseSensor()): no new measurement, and no failed read
      // either. It is not validated, so it counts towards no stuck sensor, no failure and no
      // recovery, and the last valid value stands. Marked reused, it keeps its time and
      // evaluateAlarms() holds its counters; the unload is not evaluated (sampleBeforeRun). Once a
      // count that started after the run has timed out, such a reading is validated below as any
      // other, still marked reused and not taken for an unload, and with no exemption from the
      // stuck check for an unload that is tracked.
      inches = gMonitorState[i].currentValue;
    } else if (!validateSensorReading(i, inches)) {
      // Keep previous valid reading if sensor failed
      inches = gMonitorState[i].currentValue;
      gMonitorState[i].sampleReused = true;
    } else {
      gMonitorState[i].currentValue = inches;
      if (!gMonitorState[i].sampleReused) {
        gMonitorState[i].lastReadingEpoch = sampleEpoch;
        // A pulse monitor's first measurement since boot, or since a config started its count
        // again (resetPulseMonitor()). What telemetry sent of it until now, if anything, was a
        // placeholder (readPulseSensor()), marked reused and with no time, which the server keeps
        // out of its history. That placeholder may be the value a change is measured from (a
        // sample's baseline, or an on-demand request's), and a first measurement at 0 like it, or
        // within the threshold of it, would not go out: so it goes out whatever its change.
        if (gConfig.monitors[i].sensorInterface == SENSOR_PULSE && !gPulseMeasured[i]) {
          gPulseMeasured[i] = true;
          gMonitorState[i].lastReportedValue = -9999.0f;
        }
      }
    }

    if (!deferPublishes) {
      // No current-loop monitor present: keep the original interleaved evaluate + publish.
      evaluateAlarms(i);
      if (gConfig.monitors[i].trackUnloads && !gMonitorState[i].sensorFailed && !gMonitorState[i].sampleBeforeRun) {
        evaluateUnload(i);
      }
      if (gConfig.monitors[i].enableServerUpload && !gMonitorState[i].sensorFailed) {
        const float threshold = gConfig.monitors[i].reportThreshold;
        const bool needBaseline = (gMonitorState[i].lastReportedValue < 0.0f);
        const bool thresholdEnabled = (threshold > 0.0f);
        const bool changeExceeded = thresholdEnabled && (fabs(inches - gMonitorState[i].lastReportedValue) >= threshold);
        if (needBaseline || changeExceeded) {
          sendTelemetry(i, "sample", false);
          gMonitorState[i].lastReportedValue = inches;
        }
      }
    }
  }

  // Non-current-loop devices are fully handled in Phase A above.
  if (!deferPublishes) {
    return;
  }

  // ---- Between phases: all A0602 reads are done. Drain any RX residue before Notecard I/O. ----
  while (Wire.available()) { (void)Wire.read(); }

  // ---- Phase B: evaluate alarms/unloads and publish telemetry (the deferred Notecard I/O) ----
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    const float inches = gMonitorState[i].currentValue;
    evaluateAlarms(i);

    // Evaluate tank unload if tracking is enabled for this tank (not for a pulse monitor's reading
    // from before a charger programming run, see Phase A)
    if (gConfig.monitors[i].trackUnloads && !gMonitorState[i].sensorFailed && !gMonitorState[i].sampleBeforeRun) {
      evaluateUnload(i);
    }

    if (gConfig.monitors[i].enableServerUpload && !gMonitorState[i].sensorFailed) {
      const float threshold = gConfig.monitors[i].reportThreshold;
      const bool needBaseline = (gMonitorState[i].lastReportedValue < 0.0f);
      const bool thresholdEnabled = (threshold > 0.0f);
      const bool changeExceeded = thresholdEnabled && (fabs(inches - gMonitorState[i].lastReportedValue) >= threshold);
      if (needBaseline || changeExceeded) {
        sendTelemetry(i, "sample", false);
        gMonitorState[i].lastReportedValue = inches;
      }
    }
  }

  // Deferred outbox trim for current-loop devices: now that all A0602 reads AND the Phase-B
  // publishes are done, trim the outbox once.
  trimTelemetryOutbox();
}

static bool restorePersistentRelayAfterBoot(uint8_t idx, bool highAlarmActive, bool lowAlarmActive, unsigned long sampleNow) {
  if (idx >= gConfig.monitorCount) {
    return false;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];
  if (cfg.relayTargetClient[0] == '\0' || cfg.relayMask == 0) {
    return false;
  }
  if (cfg.relayMode != RELAY_MODE_UNTIL_CLEAR && cfg.relayMode != RELAY_MODE_MANUAL_RESET) {
    return false;
  }
  if (!highAlarmActive && !lowAlarmActive) {
    return false;
  }

  state.highAlarmLatched = highAlarmActive;
  state.lowAlarmLatched = !highAlarmActive && lowAlarmActive;
  state.highAlarmDebounceCount = 0;
  state.lowAlarmDebounceCount = 0;
  state.highClearDebounceCount = 0;
  state.lowClearDebounceCount = 0;
  activateLocalAlarm(idx, true);
  triggerRemoteRelays(cfg.relayTargetClient, cfg.relayMask, true);
  activateRelayForMonitor(idx, cfg.relayMask, RELAY_SRC_ALARM, sampleNow);
  Serial.print(F("Persistent relay restored after reboot for monitor "));
  Serial.println(cfg.name);
  return true;
}

// C-T01: digital (float switch) trigger resolution, moved verbatim out of evaluateAlarms() so
// the sensor-recovered re-assertion resolves the alarm type the same way. Returns true when
// `value` is the alarm state; triggerOnActivated tells "triggered" from "not_triggered".
static bool digitalAlarmCondition(const MonitorConfig &cfg, float value, bool &triggerOnActivated) {
  // For digital sensors, value is either DIGITAL_SENSOR_ACTIVATED_VALUE (1.0) or DIGITAL_SENSOR_NOT_ACTIVATED_VALUE (0.0)
  bool isActivated = (value > DIGITAL_SWITCH_THRESHOLD);
  bool shouldAlarm = false;
  triggerOnActivated = true;  // Track what condition triggers the alarm

  // Determine if we should alarm based on trigger configuration
  if (cfg.digitalTrigger[0] != '\0') {
    if (strcmp(cfg.digitalTrigger, "activated") == 0) {
      shouldAlarm = isActivated;  // Alarm when switch is activated
      triggerOnActivated = true;
    } else if (strcmp(cfg.digitalTrigger, "not_activated") == 0) {
      shouldAlarm = !isActivated;  // Alarm when switch is NOT activated
      triggerOnActivated = false;
    }
  } else {
    // Legacy behavior: use highAlarm/lowAlarm thresholds
    // Only one of these should be configured for a digital sensor
    // highAlarm = 1 means trigger when reading is 1.0 (switch activated)
    // lowAlarm = 0 means trigger when reading is 0.0 (switch not activated)
    bool hasHighAlarm = (cfg.highAlarmThreshold >= DIGITAL_SENSOR_ACTIVATED_VALUE);
    bool hasLowAlarm = (cfg.lowAlarmThreshold == DIGITAL_SENSOR_NOT_ACTIVATED_VALUE);

    if (hasHighAlarm && !hasLowAlarm) {
      shouldAlarm = isActivated;
      triggerOnActivated = true;
    } else if (hasLowAlarm && !hasHighAlarm) {
      shouldAlarm = !isActivated;
      triggerOnActivated = false;
    } else if (hasHighAlarm) {
      // Default to high alarm behavior if both are set
      shouldAlarm = isActivated;
      triggerOnActivated = true;
    }
  }
  return shouldAlarm;
}

static void evaluateAlarms(uint8_t idx) {
  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  // Skip alarm evaluation if alarms were never configured
  if (!cfg.alarmsEnabled) {
    return;
  }

  // Skip alarm evaluation if sensor has failed.
  // C-T01: also discard the debounce evidence, so samples from before a failure never combine
  // with samples after recovery. The latches and the pending edge are kept.
  if (state.sensorFailed) {
    state.highAlarmDebounceCount = 0;
    state.lowAlarmDebounceCount = 0;
    state.highClearDebounceCount = 0;
    state.lowClearDebounceCount = 0;
    return;
  }

  // C-T01: an invalid sample (validation failed, so sampleMonitors() reused the previous
  // value) is not evidence. Previously it counted towards latching and clearing. HOLD the
  // counters (neither count nor reset them) and do not consume the first-sample relay
  // restore, so the boot placeholder currentValue = 0.0 is never evaluated (an open loop at
  // boot gave a false LOW, or a LOW relay restore on its first failed read).
  if (state.sampleReused) {
    return;
  }

  unsigned long sampleNow = millis();
  bool firstAlarmSample = (state.lastSampleMillis == 0);
  state.lastSampleMillis = sampleNow;
  // C-T01: edge left pending by an earlier sample; retried after this sample's own edges
  const uint8_t pendingAtEntry = state.pendingAlarm;

  // Handle digital sensors (float switches) differently
  if (cfg.sensorInterface == SENSOR_DIGITAL) {
    bool triggerOnActivated = true;  // Track what condition triggers the alarm
    const bool shouldAlarm = digitalAlarmCondition(cfg, state.currentValue, triggerOnActivated);
    // Send alarm with descriptive type based on configured trigger condition
    const char *alarmType = triggerOnActivated ? "triggered" : "not_triggered";

    if (firstAlarmSample && shouldAlarm && restorePersistentRelayAfterBoot(idx, true, false, sampleNow)) {
      // C-T01: the restore has already actuated; also tell the server (publish-only)
      notifyAlarmEdge(idx, alarmType, state.currentValue, false);
      return;
    }

    // Handle alarm state with debouncing. C-T01: same step as the analog channels; the edges
    // are identical to v2.2.15 for every on/off sequence (host test).
    const uint8_t edge = alarmDebounceStep(state.highAlarmLatched, shouldAlarm, !shouldAlarm,
                                           ALARM_DEBOUNCE_COUNT, state.highAlarmDebounceCount,
                                           state.highClearDebounceCount);
    if (edge == ALARM_EDGE_ENTER) {
      state.highAlarmLatched = true;
      sendAlarm(idx, alarmType, state.currentValue);
    } else if (edge == ALARM_EDGE_EXIT) {
      state.highAlarmLatched = false;
      sendAlarm(idx, "clear", state.currentValue);
    }
    retryPendingAlarm(idx, pendingAtEntry, shouldAlarm, false);
    return;  // Skip the standard analog threshold evaluation
  }

  // Standard analog/current loop sensor alarm evaluation with hysteresis. The comparisons are
  // unchanged (hysteresis clamped to >= 0; each alarm clears on its own side of its own
  // threshold, see alarmAnalogConditions in TankAlarm_AlarmDebounce.h).
  const AlarmAnalogConditions c = alarmAnalogConditions(state.currentValue, cfg.highAlarmThreshold,
                                                        cfg.lowAlarmThreshold, cfg.hysteresisValue);

  if (firstAlarmSample && restorePersistentRelayAfterBoot(idx, c.high, !c.high && c.low, sampleNow)) {
    // C-T01: the restore has already actuated; also tell the server (publish-only)
    notifyAlarmEdge(idx, c.high ? "high" : "low", state.currentValue, false);
    return;
  }

  // C-T01: strictly consecutive debounce (F-04/R-03/H-06). Previously a trigger counter was
  // reset only by a hysteresis-band sample and a clear counter never, so alternating samples
  // ([90,50,90,50,90] with high=80) latched or cleared. Now any sample that does not qualify
  // resets the evidence. A sample inside both trigger zones (low >= high, a misconfiguration)
  // counts toward neither alarm: it never latches one and it holds an existing latch. In
  // v2.2.15 the result there depended on the order of the samples: it could latch HIGH or flip
  // a latch between HIGH and LOW (host test T13). Entering one side unlatches the other, as
  // before.
  uint8_t highEdge = ALARM_EDGE_NONE;
  uint8_t lowEdge = ALARM_EDGE_NONE;
  alarmAnalogEvaluate(c, ALARM_DEBOUNCE_COUNT, state.highAlarmLatched, state.lowAlarmLatched,
                      state.highAlarmDebounceCount, state.highClearDebounceCount,
                      state.lowAlarmDebounceCount, state.lowClearDebounceCount, highEdge, lowEdge);

  // Notes and actuation in v2.2.15 order: high edge, then low edge. sendAlarm() reads neither
  // the latches nor the counters, so acting after both channels are updated is equivalent.
  if (highEdge == ALARM_EDGE_ENTER) {
    sendAlarm(idx, "high", state.currentValue);
  } else if (highEdge == ALARM_EDGE_EXIT) {
    sendAlarm(idx, "clear", state.currentValue);
  }
  if (lowEdge == ALARM_EDGE_ENTER) {
    sendAlarm(idx, "low", state.currentValue);
  } else if (lowEdge == ALARM_EDGE_EXIT) {
    sendAlarm(idx, "clear", state.currentValue);
  }
  // In alarm = not in that latch's release zone, the test that holds the latch
  retryPendingAlarm(idx, pendingAtEntry, !c.highRelease, !c.lowRelease);
}

// ---- Registration note for unconfigured clients ----
// Sends a minimal telemetry payload (no sensor data) so the server
// discovers this device and can push a configuration to it.
static void sendRegistration(const char *reason) {
  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["r"] = reason;
  doc["t"] = noteEpochMinute(currentEpoch());
  doc["mc"] = 0;  // Signals server: no monitors configured
  doc["fv"] = FIRMWARE_VERSION;

  publishNote(TELEMETRY_FILE, doc, true);  // sync immediately so server sees us fast
  Serial.println(F("Registration note sent"));
}

// Writes the unified, self-describing sensor payload shared by telemetry, alarm, and daily
// notes. Emits object type (ot), measurement unit (mu), sensor interface (st), the raw
// reading (ma/vt/fl/rm) for the server's learned-calibration input, the client-computed
// level (lvl), the capacity/full-scale (cap), and the calibration version (cv) the client
// applied. The server trusts lvl when cv matches its own calibration; raw is kept so the
// server can re-derive the level when the client's cv is stale.
static void buildSensorObject(JsonObject o, uint8_t idx) {
  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  switch (cfg.objectType) {
    case OBJECT_ENGINE: o["ot"] = "engine"; break;
    case OBJECT_PUMP:   o["ot"] = "pump";   break;
    case OBJECT_GAS:    o["ot"] = "gas";    break;
    case OBJECT_FLOW:   o["ot"] = "flow";   break;
    default:            o["ot"] = "tank";   break;
  }
  if (cfg.measurementUnit[0] != '\0') {
    o["mu"] = cfg.measurementUnit;
  }

  switch (cfg.sensorInterface) {
    case SENSOR_DIGITAL:
      o["st"] = "digital";
      o["fl"] = roundTo(state.currentValue, 1);  // 1.0 or 0.0 (float switch state)
      break;
    case SENSOR_CURRENT_LOOP:
      // Fix 12 (v2.0.51): current-loop sensors are RAW-mA-only on the wire. The server
      // converts mA -> engineering units using the sensor config it gave us; the client
      // deliberately does NOT emit a computed `lvl`/`cap` for current-loop so a failed
      // read or stale-reused value cannot silently masquerade as a real measurement.
      //   - Successful read  -> emit `ma` (always, even at live-zero ~4 mA).
      //   - Failed read (ru) -> emit `fault: "<short_string>"` AND emit the raw `ma`
      //     the framed read returned so the operator can distinguish "loop open" (~0 mA)
      //     from "just below 4 mA" (3.5 mA) from "stuck stale value" (~18 mA). The `fault`
      //     tag is authoritative — server/dashboard must treat `ma` as diagnostic-only
      //     whenever `fault` is present, and never chart it as a real sensor reading.
      // `pg` (loop power enable result) is kept for diagnostics on either path.
      o["st"] = "currentLoop";
      if (cfg.loopPowerEnabled) o["pg"] = state.lastLoopPowerOk ? 1 : 0;
      if (state.sampleReused) {
        o["fault"] = clFaultReasonString(gLastClFaultReason);
        // Emit the raw last-observed mA as a diagnostic field (distinct from a valid `ma`
        // reading, which is only emitted when there is no `fault`).
        o["ma_raw"] = roundTo(state.currentSensorMa, 2);
      } else {
        o["ma"] = roundTo(state.currentSensorMa, 2);
        // v2.1.3 clipping telemetry: `vsup` = loop supply voltage used for the clip
        // assessment (absent when unknown, e.g. PWM mode with RS-485 down and no Vin
        // divider); `clip:1` = reading at/above the computed ceiling, treat as suspect;
        // `lv:1` = supply too low to guarantee an un-clipped FULL-SCALE reading (the
        // reading itself may still be accurate at low currents).
        if (cfg.loopPowerEnabled && state.lastSupplyVoltage > 0.1f) {
          o["vsup"] = roundTo(state.lastSupplyVoltage, 1);
          if (state.clipSuspected) o["clip"] = 1;
          float smv = (cfg.sensorMinVoltage >= 0.5f && cfg.sensorMinVoltage <= 30.0f)
                          ? cfg.sensorMinVoltage : 10.0f;
          if (state.lastSupplyVoltage < smv + 2.2f) o["lv"] = 1;
        }
      }
      break;
    case SENSOR_ANALOG:
      o["st"] = "analog";
      if (state.currentSensorVoltage > 0.0f) o["vt"] = roundTo(state.currentSensorVoltage, 3);
      break;
    case SENSOR_PULSE:
    default:
      o["st"] = "pulse";
      o["rm"] = roundTo(state.currentValue, 1);
      break;
  }

  // Self-describing level + capacity so every note decodes with zero registry state.
  // Fix 12 (v2.0.51): current-loop sensors are excluded — the raw `ma` (or `fault` string)
  // emitted above is authoritative; emitting `lvl`/`cap` here would create the ambiguous
  // "lvl:0 could be a real 0 PSI or a faulted/reused default" condition that motivated
  // this change. Other sensor types still emit lvl + cap so existing dashboards keep working.
  if (cfg.sensorInterface != SENSOR_CURRENT_LOOP) {
    o["lvl"] = roundTo(state.currentValue, 1);
    o["cap"] = roundTo(getMonitorHeight(cfg), 1);
  }
  if (cfg.hasLearnedCalibration) {
    o["cv"] = cfg.calVersion;
  }

  // Data-quality flags (Fix 8): mark when lvl is NOT a fresh valid acquisition so the server
  // and dashboard do not treat a reused or faulted reading as an authoritative measurement.
  if (state.sensorFailed) o["sf"] = 1;   // sensor currently in a failed/fault state
  if (state.sampleReused) o["ru"] = 1;   // this value was reused from a previous cycle
}

static void sendTelemetry(uint8_t idx, const char *reason, bool syncNow) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["k"] = cfg.sensorIndex;
  doc["n"] = cfg.name;
  if (cfg.userNumber > 0) doc["un"] = cfg.userNumber;

  // Object type, measurement unit, sensor type, raw reading, lvl, cap, cv
  buildSensorObject(doc.as<JsonObject>(), idx);

  doc["r"] = reason;
  // Use acquisition time so stale/reused values do not get a fresh timestamp. Whole minutes,
  // truncated (noteEpochMinute()), like the alarm note's t and the daily report's per-sensor t,
  // so every copy of a reading carries the same t and stays on the day it was measured. No
  // valid reading since boot (e.g. an on-demand request before the first sample): send no t
  // rather than a guessed one.
  if (state.lastReadingEpoch > 0.0) {
    doc["t"] = noteEpochMinute(state.lastReadingEpoch);
  }

  // TEMPORARY (2026-06-15): include system voltage in every telemetry note so the dashboard
  // VIN reflects the live battery/MPPT reading instead of waiting for the once-daily report.
  // This duplicates the voltage already sent in the daily report and may be REMOVED later once
  // we are satisfied with daily-only reporting (or replaced by a dedicated power note).
  float telemetryVoltage = getEffectiveBatteryVoltage();
  if (telemetryVoltage > 0.0f) {
    doc["v"] = roundTo(telemetryVoltage, 2);
    // Fix 7: tag the measurement source so the server only displays voltage that came from
    // the MPPT charge controller or the analog Vin divider (never a Notecard ~5V rail).
    if (gEffectiveVoltageSource) doc["vs"] = gEffectiveVoltageSource;
  }

  // MPPT/RS-485 observability: when the SunSaver charger is configured, report whether the
  // Modbus link is currently healthy (scOk=1) or failing (scOk=0). Without this an
  // enabled-but-not-communicating charger is indistinguishable from a disabled one -- it sends
  // no voltage, and the comm-failure alarm defaults off, so the failure is otherwise silent.
  //
  // Fix R1-R6 (v2.0.53): expanded telemetry surface to disambiguate the six possible meanings
  // of scOk:0. R3 specifically drops the _initialized AND from the emit guard so a client with
  // solarCharger.enabled=true but ModbusRTUClient.begin() failure still emits a solar block
  // (scInit:0) instead of going silent and looking like "solar disabled in config".
  if (gConfig.solarCharger.enabled) {
    const bool initOk = gSolarManager.isInitialized();
    doc["scInit"] = initOk ? 1 : 0;  // R3: library initialized state
    if (initOk) {
      const SolarData &sd = gSolarManager.getData();
      doc["scOk"]     = sd.communicationOk ? 1 : 0;  // 5-poll smoothed (drives SMS escalation)
      doc["scLast"]   = sd.lastPollOk ? 1 : 0;       // R6: single-poll truth (no smoothing)
      doc["scSpv"]    = gSolarManager.chargerSettingsRead() ? 1 : 0;  // the charger check has read a stored setting since boot
      doc["scOkEver"] = (sd.firstReadMillis > 0) ? 1 : 0;  // R2: link has succeeded since boot
      if (!sd.communicationOk) {
        // v2.0.45: when the link READS but the values are rejected by the plausibility clamp
        // (scOk:0 yet a CRC-valid Modbus read happened), flag scImpl:1 so the dashboard can
        // tell "no link" (timeout) apart from "values rejected" (data). Omitted on a healthy link.
        if (gSolarManager.wasLastReadImplausible()) {
          doc["scImpl"] = 1;
        }
        // R1: classified short tag of the last library error ("to"/"crc"/"ida"/"ifu"/"?"),
        // last response ms, and last failing register address. ~30 B in the failed path.
        const char *errTag = gSolarManager.getLastModbusErrorTag();
        if (errTag && errTag[0]) doc["scErr"] = errTag;
        uint16_t resMs = gSolarManager.getLastModbusResponseMs();
        if (resMs > 0) doc["scResMs"] = resMs;
        uint16_t maddr = gSolarManager.getLastModbusFailAddress();
        if (maddr > 0) doc["scMaddr"] = maddr;
        // R2: seconds since the last successful read (omitted if never succeeded). Lets
        // the dashboard show "RS-485 down 47 s" vs just "RS-485 down".
        if (sd.lastReadMillis > 0) {
          uint32_t agoMs = (uint32_t)millis() - sd.lastReadMillis;
          doc["scLastOkS"] = agoMs / 1000U;
        }
      }
    }
  }

  publishNote(TELEMETRY_FILE, doc, syncNow);
}

static bool checkAlarmRateLimit(uint8_t idx, const char *alarmType) {
  if (idx >= gConfig.monitorCount) {
    return false;
  }

  MonitorRuntime &state = gMonitorState[idx];
  unsigned long now = millis();

  // Check minimum interval between same alarm type
  unsigned long minInterval = MIN_ALARM_INTERVAL_SECONDS * 1000UL;
  
  if (strcmp(alarmType, "high") == 0) {
    if (now - state.lastHighAlarmMillis < minInterval) {
      Serial.print(F("Rate limit: High alarm suppressed for monitor "));
      Serial.println(idx);
      return false;
    }
  } else if (strcmp(alarmType, "low") == 0) {
    if (now - state.lastLowAlarmMillis < minInterval) {
      Serial.print(F("Rate limit: Low alarm suppressed for monitor "));
      Serial.println(idx);
      return false;
    }
  } else if (strcmp(alarmType, "clear") == 0 || strcmp(alarmType, "sensor-recovered") == 0) {
    // Never rate-limit clear/recovery notes — the server needs them to resolve alarms
    state.lastClearAlarmMillis = now;
    return true;
  } else if (strcmp(alarmType, "relay_timeout") == 0) {
    // BugFix v1.6.2 (I-13): Relay safety timeouts must never be rate-limited —
    // these are critical safety notifications that the operator must receive.
    return true;
  } else if (strcmp(alarmType, "sensor-fault") == 0 || strcmp(alarmType, "sensor-stuck") == 0) {
    if (now - state.lastSensorFaultMillis < minInterval) {
      Serial.print(F("Rate limit: Sensor fault suppressed for monitor "));
      Serial.println(idx);
      return false;
    }
  }

  // Check hourly rate limit - remove timestamps older than 1 hour
  // C-T01: wrap-safe; the old ts > now-3600000 test (and its skip in the first hour of
  // uptime) never pruned stamps taken in the last hour before the 49.7-day wrap (M-12d).
  // Before the wrap this keeps exactly the entries the old test kept.
  {
    uint8_t validCount = 0;
    for (uint8_t i = 0; i < state.alarmCount; ++i) {
      if (alarmWithinWindow(now, state.alarmTimestamps[i], 3600000UL)) {
        state.alarmTimestamps[validCount++] = state.alarmTimestamps[i];
      }
    }
    state.alarmCount = validCount;
  }

  // Check if we've exceeded the hourly limit
  if (state.alarmCount >= MAX_ALARMS_PER_HOUR) {
    Serial.print(F("Rate limit: Hourly limit exceeded for monitor "));
    Serial.print(idx);
    Serial.print(F(" ("));
    Serial.print(state.alarmCount);
    Serial.print(F("/"));
    Serial.print(MAX_ALARMS_PER_HOUR);
    Serial.println(F(")"));
    return false;
  }

  // Global alarm rate limit — cap total alarms across ALL sensors per hour
  // BugFix 04022026 (MED-12): Check global cap BEFORE committing per-monitor timestamp.
  // Previously, per-monitor timestamp was added first, so global rejection still consumed
  // the per-monitor budget — accelerating per-monitor rate exhaustion.
  {
    // C-T01: wrap-safe; the old ts > now-3600000 test never pruned stamps taken in the last
    // hour before the 49.7-day wrap (M-12d)
    uint8_t gValid = 0;
    for (uint8_t g = 0; g < gGlobalAlarmCount; ++g) {
      if (alarmWithinWindow(now, gGlobalAlarmTimestamps[g], 3600000UL)) {
        gGlobalAlarmTimestamps[gValid++] = gGlobalAlarmTimestamps[g];
      }
    }
    gGlobalAlarmCount = gValid;

    if (gGlobalAlarmCount >= MAX_GLOBAL_ALARMS_PER_HOUR) {
      Serial.print(F("Rate limit: Global hourly cap reached ("));
      Serial.print(gGlobalAlarmCount);
      Serial.print(F("/"));
      Serial.print(MAX_GLOBAL_ALARMS_PER_HOUR);
      Serial.println(F(")"));
      return false;
    }
  }

  // Both per-monitor and global checks passed — commit timestamps to both budgets
  if (state.alarmCount < MAX_ALARMS_PER_HOUR) {
    state.alarmTimestamps[state.alarmCount++] = now;
  }
  if (gGlobalAlarmCount < MAX_GLOBAL_ALARMS_PER_HOUR) {
    gGlobalAlarmTimestamps[gGlobalAlarmCount++] = now;
  }

  // Update last alarm time for this type
  if (strcmp(alarmType, "high") == 0) {
    state.lastHighAlarmMillis = now;
  } else if (strcmp(alarmType, "low") == 0) {
    state.lastLowAlarmMillis = now;
  } else if (strcmp(alarmType, "clear") == 0) {
    state.lastClearAlarmMillis = now;
  } else if (strcmp(alarmType, "sensor-fault") == 0 || strcmp(alarmType, "sensor-stuck") == 0) {
    state.lastSensorFaultMillis = now;
  }

  return true;
}

static void activateLocalAlarm(uint8_t idx, bool active) {
  // Use Opta's built-in relay outputs for local alarm indication.
  // If the monitor has a configured relayMask, use that; otherwise fall back
  // to mapping monitor index directly to a relay (monitor 0 -> relay 0, etc.)
  uint8_t mask = 0;
  if (idx < gConfig.monitorCount) {
    mask = gConfig.monitors[idx].relayMask;
  }

  if (mask != 0) {
    // Activate all relays specified in the bitmask
    for (uint8_t r = 0; r < 4; ++r) {
      if (mask & (1 << r)) {
        int relayPin = getRelayPin(r);
        if (relayPin >= 0) {
          pinMode(relayPin, OUTPUT);
          digitalWrite(relayPin, active ? HIGH : LOW);
        }
      }
    }
  } else {
    // Legacy fallback: map monitor index directly to relay (only works for sensors 0-3)
    int relayPin = getRelayPin(idx);
    if (relayPin >= 0) {
      pinMode(relayPin, OUTPUT);
      digitalWrite(relayPin, active ? HIGH : LOW);
    }
  }
  
  if (active) {
    Serial.print(F("LOCAL ALARM ACTIVE - Sensor "));
    Serial.println(idx);
  } else {
    Serial.print(F("LOCAL ALARM CLEARED - Sensor "));
    Serial.println(idx);
  }
}

static void sendAlarm(uint8_t idx, const char *alarmType, float inches) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];

  // Always activate local alarm regardless of rate limits
  // relay_timeout is an operational notification, not an alarm condition
  bool isRelayTimeout = (strcmp(alarmType, "relay_timeout") == 0);
  bool isAlarm = (strcmp(alarmType, "clear") != 0) && !isRelayTimeout;
  activateLocalAlarm(idx, isAlarm);

  // BugFix 04022026 (CRITICAL-2): Relay control must execute BEFORE rate limiting.
  // Previously, relay logic was inside the Notecard transmission block, so rate-limited
  // alarms never actuated remote relays — a safety-critical gap for pump/valve control.
  // BugFix v1.6.0: relay_timeout must NOT re-activate relays (would defeat safety timeout).
  if (cfg.relayTargetClient[0] != '\0' && cfg.relayMask != 0) {
    bool shouldActivateRelay = false;
    bool shouldDeactivateRelay = false;
    
    // Check if this alarm type matches the relay trigger condition
    // relay_timeout is excluded — it is a notification, not an alarm trigger
    if (isAlarm) {
      shouldActivateRelay = alarmTriggersRelay(cfg, alarmType);
    } else if (!isRelayTimeout) {
      // BugFix 04022026 (CRITICAL-3): UNTIL_CLEAR relay clearing was broken.
      // When alarmType is "clear", comparing it against "high"/"low" always fails.
      // Fix: When the relay is active for this monitor and mode is UNTIL_CLEAR,
      // unconditionally clear — the alarm condition has been resolved regardless
      // of which specific threshold originally triggered it.
      if (cfg.relayMode == RELAY_MODE_UNTIL_CLEAR && isMonitorRelayActive(idx)) {
        shouldDeactivateRelay = true;
      }
    }
    
    if (shouldActivateRelay && !isMonitorRelayActive(idx)) {
      triggerRemoteRelays(cfg.relayTargetClient, cfg.relayMask, true);
      activateRelayForMonitor(idx, cfg.relayMask, RELAY_SRC_ALARM, millis());
      Serial.print(F("Relay activated for "));
      Serial.print(alarmType);
      Serial.print(F(" alarm (mode: "));
      switch (cfg.relayMode) {
        case RELAY_MODE_MOMENTARY: Serial.print(F("momentary 30min")); break;
        case RELAY_MODE_UNTIL_CLEAR: Serial.print(F("until clear")); break;
        case RELAY_MODE_MANUAL_RESET: Serial.print(F("manual reset")); break;
      }
      Serial.println(F(")"));
    } else if (shouldDeactivateRelay) {
      uint8_t activeMask = getMonitorActiveRelayMask(idx);
      triggerRemoteRelays(cfg.relayTargetClient, activeMask, false);
      deactivateRelayForMonitor(idx, activeMask);
      Serial.println(F("Relay deactivated on alarm clear"));
    }
  }

  // Rate limiting only gates the Notecard note, NOT relay actuation above.
  // C-T01: a rate-limited latch edge is kept pending and re-sent publish-only.
  notifyAlarmEdge(idx, alarmType, inches, false);
}

static uint8_t alarmPendingCodeFor(const char *alarmType) {
  if (strcmp(alarmType, "high") == 0) return ALARM_PENDING_HIGH;
  if (strcmp(alarmType, "low") == 0) return ALARM_PENDING_LOW;
  if (strcmp(alarmType, "triggered") == 0) return ALARM_PENDING_TRIGGERED;
  if (strcmp(alarmType, "not_triggered") == 0) return ALARM_PENDING_NOT_TRIGGERED;
  return ALARM_PENDING_NONE;
}

static const char *alarmPendingName(uint8_t code) {
  switch (code) {
    case ALARM_PENDING_HIGH: return "high";
    case ALARM_PENDING_LOW: return "low";
    case ALARM_PENDING_TRIGGERED: return "triggered";
    case ALARM_PENDING_NOT_TRIGGERED: return "not_triggered";
    default: return "";
  }
}

// C-T01: builds and publishes one alarm.qo note. Publish-only: never actuates, so a retry
// never re-drives local outputs or remote relays. Note content is unchanged from v2.2.15.
static void publishAlarmNote(uint8_t idx, const char *alarmType, float inches) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  bool allowSmsEscalation = cfg.enableAlarmSms;
  MonitorRuntime &state = gMonitorState[idx];
  state.lastAlarmSendMillis = millis();

  // SMS-1 fix (07062026): publish unconditionally. publishNote() buffers the note to flash
  // via bufferNoteForRetry() when the Notecard is unavailable and flushBufferedNotes()
  // re-sends it on recovery. The previous `if (gNotecardAvailable)` gate silently DISCARDED
  // edge-triggered alarms raised during a Notecard outage (never re-sent, no SMS, no server
  // record).
  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["k"] = cfg.sensorIndex;
  if (cfg.userNumber > 0) doc["un"] = cfg.userNumber;
  doc["y"] = alarmType;
  // Object type, measurement unit, sensor type, raw reading, lvl, cap, cv
  buildSensorObject(doc.as<JsonObject>(), idx);

  doc["th"] = roundTo(cfg.highAlarmThreshold, 1);
  doc["tl"] = roundTo(cfg.lowAlarmThreshold, 1);
  if (allowSmsEscalation) {
    doc["se"] = true;  // Only include when true (false is default)
  }
  // Acquisition time of the reading this note carries, as sendTelemetry() does, so the server
  // files the level under the day it was measured (a relay_timeout or config-push note can go
  // out hours after the last sample). Every latch edge and retry is sent on a fresh sample.
  // Whole minutes, truncated, as in sendTelemetry().
  doc["t"] = noteEpochMinute((state.lastReadingEpoch > 0.0) ? state.lastReadingEpoch : currentEpoch());

  publishNote(ALARM_FILE, doc, true);
  Serial.print(F("Alarm sent for monitor "));
  Serial.print(cfg.name);
  Serial.print(F(" type "));
  Serial.println(alarmType);

  char logMsg[128];
  // Universal (not liquid-level-specific): label the reading with the monitor's own unit
  // (psi/rpm/gpm/inches) rather than a hardcoded "in" suffix. Falls back to "in" only when
  // no unit is configured (legacy/bootstrap default).
  const char *logUnit = (cfg.measurementUnit[0] != '\0') ? cfg.measurementUnit : "in";
  snprintf(logMsg, sizeof(logMsg), "Alarm: %s - %s - %.1f %s", cfg.name, alarmType, inches, logUnit);
  addSerialLog(logMsg);
}

// C-T01: rate-limit gate plus pending bookkeeping for one alarm note. Never actuates.
// Previously a denied note was simply dropped, so a latch edge caught by the 300 s per-type
// interval or the hourly caps (boot window, config-push re-latch, flapping) never reached the
// server. Now the monitor's single pending slot keeps the newest denied latch edge and
// retryPendingAlarm() re-sends it, under the same limits, from a later valid sample that is
// still in alarm.
static void notifyAlarmEdge(uint8_t idx, const char *alarmType, float inches, bool isRetry) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  MonitorRuntime &state = gMonitorState[idx];
  const uint8_t code = alarmPendingCodeFor(alarmType);
  char logMsg[96];
  if (!checkAlarmRateLimit(idx, alarmType)) {
    // Only latch edges are kept; clear, sensor-recovered and relay_timeout are never limited.
    if (code != ALARM_PENDING_NONE && state.pendingAlarm != code) {
      state.pendingAlarm = code;  // newest unsent edge wins; logged once, not on each denied retry
      snprintf(logMsg, sizeof(logMsg), "Alarm deferred (rate limit): %s - %s", gConfig.monitors[idx].name, alarmType);
      Serial.println(logMsg);
      addSerialLog(logMsg);
    }
    return;
  }

  // A published latch edge or clear supersedes the pending edge; relay_timeout leaves it. A
  // clear that supersedes an edge that was never sent is logged: the server never gets it.
  const bool isClear = (strcmp(alarmType, "clear") == 0);
  if (isClear && state.pendingAlarm != ALARM_PENDING_NONE) {
    snprintf(logMsg, sizeof(logMsg), "Pending alarm dropped (cleared before it was sent): %s - %s",
             gConfig.monitors[idx].name, alarmPendingName(state.pendingAlarm));
    Serial.println(logMsg);
    addSerialLog(logMsg);
  }
  if (code != ALARM_PENDING_NONE || isClear) {
    state.pendingAlarm = ALARM_PENDING_NONE;
  }
  publishAlarmNote(idx, alarmType, inches);
  if (isRetry) {
    snprintf(logMsg, sizeof(logMsg), "Pending alarm sent: %s - %s", gConfig.monitors[idx].name, alarmType);
    Serial.println(logMsg);
    addSerialLog(logMsg);
  }
}

// C-T01: re-sends the edge that was pending when this sample's evaluation began, unless this
// sample replaced it (newer denied edge) or cleared it (clear / latch edge sent). Called only
// from evaluateAlarms(), so retries follow the Phase-B rule on current-loop devices. The note
// carries the current reading and send time, a consistent snapshot for the server.
// highInAlarm / lowInAlarm: this valid sample still supports a high / low edge (digital: the
// alarm state in highInAlarm). A latched edge is re-sent only while its side is in alarm;
// otherwise it is held (alarmPendingRetryAction in TankAlarm_AlarmDebounce.h).
static void retryPendingAlarm(uint8_t idx, uint8_t pendingAtEntry, bool highInAlarm, bool lowInAlarm) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  MonitorRuntime &state = gMonitorState[idx];
  if (pendingAtEntry == ALARM_PENDING_NONE || state.pendingAlarm != pendingAtEntry) {
    return;
  }

  const bool digital = (gConfig.monitors[idx].sensorInterface == SENSOR_DIGITAL);
  bool stillLatched = false;
  bool inAlarm = false;
  uint8_t releaseCount = 0;  // consecutive release samples counted against that latch
  switch (pendingAtEntry) {
    case ALARM_PENDING_HIGH:
      stillLatched = !digital && state.highAlarmLatched;
      inAlarm = highInAlarm;
      releaseCount = state.highClearDebounceCount;
      break;
    case ALARM_PENDING_LOW:
      stillLatched = !digital && state.lowAlarmLatched;
      inAlarm = lowInAlarm;
      releaseCount = state.lowClearDebounceCount;
      break;
    case ALARM_PENDING_TRIGGERED:
    case ALARM_PENDING_NOT_TRIGGERED:
      stillLatched = digital && state.highAlarmLatched;
      inAlarm = highInAlarm;
      releaseCount = state.highClearDebounceCount;
      break;
    default: break;
  }
  const uint8_t action = alarmPendingRetryAction(stillLatched, inAlarm);
  if (action == ALARM_RETRY_HOLD) {
    // Logged on the first release sample of a run only (that latch's clear count is then 1)
    if (releaseCount == 1) {
      char logMsg[96];
      snprintf(logMsg, sizeof(logMsg), "Pending alarm held (reading not in alarm): %s - %s",
               gConfig.monitors[idx].name, alarmPendingName(pendingAtEntry));
      Serial.println(logMsg);
      addSerialLog(logMsg);
    }
    return;
  }
  if (action == ALARM_RETRY_DROP) {
    char logMsg[96];
    snprintf(logMsg, sizeof(logMsg), "Pending alarm dropped (latch released): %s - %s",
             gConfig.monitors[idx].name, alarmPendingName(pendingAtEntry));
    Serial.println(logMsg);
    addSerialLog(logMsg);
    state.pendingAlarm = ALARM_PENDING_NONE;
    return;
  }
  notifyAlarmEdge(idx, alarmPendingName(pendingAtEntry), state.currentValue, true);
}

// ============================================================================
// Tank Unload Detection
// ============================================================================
// Detects when a tank has been emptied/unloaded and logs the event.
// 
// Algorithm:
// 1. Track the peak (highest) level seen since the last unload event
// 2. When level drops significantly (configurable %) from peak, trigger unload event
// 3. If level drops to/below sensor height, use default empty height
// 4. Log: peak height, new low height, timestamps
// 5. Optionally send SMS/email notification
//
// Use cases:
// - Fill-and-empty sensors (fuel delivery sensors, milk sensors, etc.)
// - NOT for sensors that fluctuate through in/out ports
// ============================================================================

static uint8_t gUnloadDebounceCount[MAX_MONITORS] = {0};

static void evaluateUnload(uint8_t idx) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  // Skip if not tracking unloads or sensor failed
  if (!cfg.trackUnloads || state.sensorFailed) {
    return;
  }

  float currentValue = state.currentValue;
  
  // Determine the unload threshold (use percentage or absolute, whichever is configured)
  float dropPercent = (cfg.unloadDropPercent > 0.0f) ? cfg.unloadDropPercent : UNLOAD_DEFAULT_DROP_PERCENT;
  float minPeakHeight = UNLOAD_MIN_PEAK_HEIGHT;
  
  // If we haven't started tracking yet, wait for tank to reach minimum peak
  if (!state.unloadTracking) {
    if (currentValue >= minPeakHeight) {
      // Start tracking - tank has reached minimum fill level
      state.unloadTracking = true;
      state.unloadPeakInches = currentValue;
      state.unloadPeakSensorMa = state.currentSensorMa;
      state.unloadPeakEpoch = currentEpoch();
      Serial.print(F("Unload tracking started for "));
      Serial.print(cfg.name);
      Serial.print(F(" at "));
      Serial.print(currentValue);
      Serial.println(F(" inches"));
    }
    return;
  }

  // Update peak if current level is higher
  if (currentValue > state.unloadPeakInches) {
    state.unloadPeakInches = currentValue;
    state.unloadPeakSensorMa = state.currentSensorMa;
    state.unloadPeakEpoch = currentEpoch();
    gUnloadDebounceCount[idx] = 0;  // Reset debounce on new peak
    return;
  }

  // Calculate threshold for unload detection
  float dropThreshold = state.unloadPeakInches * (dropPercent / 100.0f);
  float unloadTriggerLevel = state.unloadPeakInches - dropThreshold;
  
  // Use configured absolute threshold if set and lower than percentage-based
  if (cfg.unloadDropThreshold > 0.0f) {
    float absoluteTrigger = state.unloadPeakInches - cfg.unloadDropThreshold;
    if (absoluteTrigger < unloadTriggerLevel) {
      unloadTriggerLevel = absoluteTrigger;
    }
  }
  
  // Check if level has dropped enough to be considered an unload
  if (currentValue <= unloadTriggerLevel) {
    // Debounce: require consecutive low readings
    gUnloadDebounceCount[idx]++;
    
    if (gUnloadDebounceCount[idx] >= UNLOAD_DEBOUNCE_COUNT) {
      // Determine the "empty" level to report
      float emptyHeight = currentValue;
      
      // If level is at or below sensor mount height, use default empty height
      if (currentValue <= cfg.sensorMountHeight) {
        emptyHeight = (cfg.unloadEmptyHeight > 0.0f) ? cfg.unloadEmptyHeight : UNLOAD_DEFAULT_EMPTY_HEIGHT;
      }
      
      // Send unload event
      sendUnloadEvent(idx, state.unloadPeakInches, emptyHeight, state.unloadPeakEpoch);
      
      // Reset tracking for next fill cycle - tank must refill above minimum before next unload
      state.unloadTracking = false;
      gUnloadDebounceCount[idx] = 0;
    }
  } else {
    // Level not low enough - reset debounce counter
    gUnloadDebounceCount[idx] = 0;
  }
}

static void sendUnloadEvent(uint8_t idx, float peakInches, float currentValue, double peakEpoch) {
  if (idx >= gConfig.monitorCount) {
    return;
  }

  const MonitorConfig &cfg = gConfig.monitors[idx];
  MonitorRuntime &state = gMonitorState[idx];

  Serial.print(F("Tank unload detected: "));
  Serial.print(cfg.name);
  Serial.print(F(" peak="));
  Serial.print(peakInches);
  Serial.print(F("in, current="));
  Serial.print(currentValue);
  Serial.println(F("in"));

  // Log to serial
  char logMsg[128];
  snprintf(logMsg, sizeof(logMsg), "Unload: %s peak=%.1fin, empty=%.1fin", 
           cfg.name, peakInches, currentValue);
  addSerialLog(logMsg);

  // Send unload event (SMS-1 fix: publishNote buffers to flash if the Notecard is down,
  // so unload SMS/email requests survive a Notecard outage)
  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["k"] = cfg.sensorIndex;
  // Note: "type" = "unload" omitted — routing is by file (unload.qi)
  doc["pk"] = roundTo(peakInches, 1);      // Peak height
  doc["em"] = roundTo(currentValue, 1);   // Empty/low height
  doc["pt"] = noteEpochMinute(peakEpoch);         // Peak timestamp
  doc["t"] = noteEpochMinute(currentEpoch());     // Event timestamp

  // Include raw sensor readings only if available
  if (state.unloadPeakSensorMa >= 4.0f) {
    doc["pma"] = roundTo(state.unloadPeakSensorMa, 2);
  }
  if (state.currentSensorMa >= 4.0f) {
    doc["ema"] = roundTo(state.currentSensorMa, 2);
  }
  // Include measurement unit so server can display correct units
  if (cfg.measurementUnit[0] != '\0') {
    doc["mu"] = cfg.measurementUnit;
  }

  // BugFix 04022026 (HIGH-8): Include notification preferences so server can
  // trigger SMS/email for unload events. Previously these fields were missing,
  // causing handleUnload() on the server to read undefined values.
  if (cfg.unloadAlarmSms) {
    doc["sms"] = true;
  }
  if (cfg.unloadAlarmEmail) {
    doc["email"] = true;
  }

  publishNote(UNLOAD_FILE, doc, true);
  Serial.println(F("Unload event sent to server"));
}

// ============================================================================
// Solar/Battery Charger Alarm Functions (SunSaver MPPT via RS-485)
// ============================================================================

static void logSolarHardwareTestHeartbeat(unsigned long now) {
#ifdef SOLAR_HW_TEST_SERIAL
  static unsigned long lastHeartbeatMillis = 0;
  if (now - lastHeartbeatMillis < 10000UL) {
    return;
  }

  lastHeartbeatMillis = now;

  SOLAR_TEST_PRINT(F("SolarTest ms="));
  SOLAR_TEST_PRINT(now);
  SOLAR_TEST_PRINT(F(" solarEnabled="));
  SOLAR_TEST_PRINT(gSolarManager.isEnabled() ? 1 : 0);
  SOLAR_TEST_PRINT(F(" battEnabled="));
  SOLAR_TEST_PRINT(gConfig.batteryMonitor.enabled ? 1 : 0);
  SOLAR_TEST_PRINT(F(" notecard="));
  SOLAR_TEST_PRINT(gNotecardAvailable ? F("OK") : F("FAIL"));
  SOLAR_TEST_PRINT(F(" power="));
  SOLAR_TEST_PRINT(getPowerStateDescription(gPowerState));

  if (gSolarManager.isEnabled()) {
    const SolarData &data = gSolarManager.getData();
    SOLAR_TEST_PRINT(F(" comm="));
    SOLAR_TEST_PRINT(data.communicationOk ? F("OK") : F("FAIL"));
    SOLAR_TEST_PRINT(F(" err="));
    SOLAR_TEST_PRINT(data.consecutiveErrors);
  }

  SOLAR_TEST_PRINTLN("");
#else
  (void)now;
#endif
}

static void logSolarPollSnapshot(unsigned long now, SolarAlertType alertType) {
#ifdef SOLAR_HW_TEST_SERIAL
  const SolarData &data = gSolarManager.getData();

  SOLAR_TEST_PRINT(F("SolarPoll ms="));
  SOLAR_TEST_PRINT(now);
  SOLAR_TEST_PRINT(F(" comm="));
  SOLAR_TEST_PRINT(data.communicationOk ? F("OK") : F("FAIL"));
  SOLAR_TEST_PRINT(F(" err="));
  SOLAR_TEST_PRINT(data.consecutiveErrors);
  SOLAR_TEST_PRINT(F(" bv="));
  SOLAR_TEST_PRINT(roundTo(data.batteryVoltage, 2));
  SOLAR_TEST_PRINT(F(" av="));
  SOLAR_TEST_PRINT(roundTo(data.arrayVoltage, 2));
  SOLAR_TEST_PRINT(F(" ic="));
  SOLAR_TEST_PRINT(roundTo(data.chargeCurrent, 2));
  SOLAR_TEST_PRINT(F(" lc="));
  SOLAR_TEST_PRINT(roundTo(data.loadCurrent, 2));
  SOLAR_TEST_PRINT(F(" cs="));
  SOLAR_TEST_PRINT(gSolarManager.getChargeStateDescription());
  SOLAR_TEST_PRINT(F(" faults=0x"));
  if (data.faults < 0x1000) SOLAR_TEST_PRINT('0');
  if (data.faults < 0x0100) SOLAR_TEST_PRINT('0');
  if (data.faults < 0x0010) SOLAR_TEST_PRINT('0');
  SOLAR_TEST_PRINT(data.faults);
  SOLAR_TEST_PRINT(F(" alarms=0x"));
  if (data.alarms < 0x1000) SOLAR_TEST_PRINT('0');
  if (data.alarms < 0x0100) SOLAR_TEST_PRINT('0');
  if (data.alarms < 0x0010) SOLAR_TEST_PRINT('0');
  SOLAR_TEST_PRINT(data.alarms);

  if (alertType != SOLAR_ALERT_NONE) {
    SOLAR_TEST_PRINT(F(" alert="));
    SOLAR_TEST_PRINT(gSolarManager.getAlertDescription(alertType));
  }

  SOLAR_TEST_PRINTLN("");
#else
  (void)now;
  (void)alertType;
#endif
}

static void sendSolarAlarm(SolarAlertType alertType) {
  if (!gSolarManager.isEnabled() || alertType == SOLAR_ALERT_NONE) {
    return;
  }
  
  const SolarData &data = gSolarManager.getData();
  const char *alertDesc = gSolarManager.getAlertDescription(alertType);
  
  Serial.print(F("Solar alert: "));
  Serial.println(alertDesc);
  
  char logMsg[128];
  snprintf(logMsg, sizeof(logMsg), "Solar: %s (%.2fV)", alertDesc, data.batteryVoltage);
  addSerialLog(logMsg);

  // SMS-1 fix: no gNotecardAvailable gate — publishNote buffers to flash when the card is down.

  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["y"] = "solar";
  doc["t"] = noteEpochMinute(currentEpoch());
  
  // Alert type ("desc" omitted — derivable from alert enum on server)
  switch (alertType) {
    case SOLAR_ALERT_BATTERY_LOW:     doc["alert"] = "battery_low"; break;
    case SOLAR_ALERT_BATTERY_CRITICAL: doc["alert"] = "battery_critical"; break;
    case SOLAR_ALERT_BATTERY_HIGH:    doc["alert"] = "battery_high"; break;
    case SOLAR_ALERT_FAULT:           doc["alert"] = "fault"; break;
    case SOLAR_ALERT_ALARM:           doc["alert"] = "alarm"; break;
    case SOLAR_ALERT_COMM_FAILURE:    doc["alert"] = "comm_fail"; break;
    case SOLAR_ALERT_HEATSINK_TEMP:   doc["alert"] = "heatsink_temp"; break;
    case SOLAR_ALERT_NO_CHARGE:       doc["alert"] = "no_charge"; break;
    default:                          doc["alert"] = "unknown"; break;
  }
  
  // Battery and solar data (essential only)
  doc["bv"] = roundTo(data.batteryVoltage, 2);       // Battery voltage
  doc["av"] = roundTo(data.arrayVoltage, 2);         // Array (solar) voltage
  doc["ic"] = roundTo(data.chargeCurrent, 2);        // Charge current
  
  // Include faults/alarms descriptions only if present
  if (data.hasFault) {
    doc["faults"] = gSolarManager.getFaultDescription();
  }
  if (data.hasAlarm) {
    doc["alarms"] = gSolarManager.getAlarmDescription();
  }
  
  // SMS escalation follows the corresponding alert policy.
  bool escalateSms = false;
  if (alertType == SOLAR_ALERT_BATTERY_CRITICAL) {
    escalateSms = gConfig.solarCharger.alertOnLowBattery;
  } else if (alertType == SOLAR_ALERT_FAULT || alertType == SOLAR_ALERT_ALARM) {
    escalateSms = gConfig.solarCharger.alertOnFault;
  }
  if (escalateSms) {
    doc["se"] = true;
  }
  
  publishNote(ALARM_FILE, doc, true);
  Serial.println(F("Solar alarm sent to server"));
}

// ============================================================================
// Charger check (SunSaver MPPT)
// ============================================================================
// What the controller has stored, judged against the configured battery and reported to the
// server. The registers and the rules are in TankAlarm_SunSaverSettings.h (Common library),
// which tests/host/sunsaver_settings runs on a PC; SolarManager does the reading.

// The battery the charger's settings are judged against. None while battery monitoring is off:
// the 12 V AGM that a config without a batteryConfig block starts with, or one that switches the
// monitoring off, is a placeholder that nobody chose, and an OK or WRONG verdict on it would be
// about a battery that may not be there. The no-charge alert takes a full battery's voltage from
// the same chemistry while the charger's float voltage is not known (SolarManager::setPackChemistry()).
static uint8_t chargerCheckChemistry() {
  // The server maps the battery of the config it holds the same way, to tell whether the report
  // it keeps is about the battery that config names.
  if (!gConfig.batteryMonitor.enabled) {
    return sunsaver::CHEMISTRY_NOT_JUDGED;
  }
  return sunsaver::chemistryForBatteryType(gConfig.batteryMonitor.batteryType);
}

// Asks for a pass now, and for its report to reach the server at once: the battery or the
// charger config changed.
static void requestChargerCheck() {
  gChargerCheckWanted = true;
  gChargerReportSyncNow = true;
  gChargerCheckFailures = 0;
  gSolarManager.cancelChargerCheck();  // a pass under way would be judged against the old config
  gChargerReportDue = false;           // so was a report that still waits to go out
  // And so was the float voltage the no-charge alert takes from the last pass: the charger may
  // have been set up for the new battery. The alert goes back to its default until a pass
  // completes again.
  gSolarManager.setFloatReference(0.0f);
}

// Not while a firmware update is being staged, and not in hibernation: the check can wait.
static bool chargerCheckHeldBack() {
  return gDfuInProgress || gPowerState == POWER_STATE_CRITICAL_HIBERNATE;
}

// How long after the end of the last pass the next one is due: a day after one that completed,
// 10 minutes after one that the link did not carry, and a day again from the third of those in a
// row.
static unsigned long chargerCheckWaitMs() {
  if (gChargerCheckFailures >= CHARGER_CHECK_MAX_FAILURES) {
    return CHARGER_CHECK_INTERVAL_MS;
  }
  return gChargerCheckFailures > 0 ? CHARGER_CHECK_RETRY_MS : CHARGER_CHECK_INTERVAL_MS;
}

// Call from every pass of loop() while the charger is enabled. Starts a pass when one is due and
// reads a few registers of it per call, so that loop() is never held for longer than a poll holds
// it. `lineFree` is false in a pass in which a poll talked to the charger: then nothing is read,
// and a report that waits is still sent.
static void serviceChargerCheck(unsigned long now, bool lineFree) {
  // Noted in every pass, held back or not: once millis() has come round, a report that went out
  // more than 49.7 days ago would look new again, and an unchanged one would wait another week.
  if (gChargerReportSent && (now - gChargerReportMillis) >= CHARGER_REPORT_REFRESH_MS) {
    gChargerReportStale = true;
  }
  // The same for the end of the wait for the next pass: after 50 days of hibernation, or of polls
  // that fail so that a due pass cannot start, the last pass would look a few hours old, and the
  // daily pass would wait most of another day. It stays due until a pass ends: one that is
  // cancelled part way (held back, or by a config change) leaves it due.
  if ((now - gChargerCheckEndMillis) >= chargerCheckWaitMs()) {
    gChargerCheckOverdue = true;
  }
  ageChargerReport();  // the same for the age of a report that waits for a time
  if (chargerCheckHeldBack()) {
    gSolarManager.cancelChargerCheck();
    return;
  }

  sendDueChargerReport(now);  // one that had to wait

  if (!gSolarManager.chargerCheckActive()) {
    // Due once the wait is over, and, while no pass in a row has failed, when none has completed
    // since the link was set up or a config change asked for one. A pass that completed with
    // every stored setting refused counts as completed: the next waits for its time.
    const bool due = gChargerCheckOverdue ||
                     (gChargerCheckFailures == 0 && (gChargerCheckWanted || !gSolarManager.chargerCheckCompleted()));
    if (due) {
      // False until a poll has succeeded: the check waits for a working link. False too while a
      // poll that was asked for has yet to run, as after a turn of charger programming: the
      // check that turn asks for starts once that poll has found the charger.
      gSolarManager.startChargerCheck();
    }
    return;
  }

  if (!lineFree || !gSolarManager.serviceChargerCheck(now)) {
    return;  // a poll had this pass, it is not time for the next registers yet, or the pass goes on
  }

  // The pass ended. `now` is when this loop() began, before the requests that ended it.
  gChargerCheckEndMillis = now;
  gChargerCheckOverdue = false;
  if (gSolarManager.chargerCheckDone()) {
    gChargerCheckFailures = 0;
    gChargerCheckWanted = false;
    finishChargerCheck(millis());
    sendDueChargerReport(now);
  } else {
    // From the third pass in a row that the link did not carry, one try a day, until a pass
    // completes or a config change asks for one (requestChargerCheck()).
    const bool again = gChargerCheckFailures >= CHARGER_CHECK_MAX_FAILURES;
    if (!again) {
      ++gChargerCheckFailures;
    }
    // The charger's settings may have changed since the last pass that completed, and the polls
    // may go on working while its settings cannot be read: the no-charge alert goes back to its
    // default until a pass completes again.
    gSolarManager.setFloatReference(0.0f);
    Serial.print(F("Charger check: the charger stopped answering part way ("));
    if (again) {
      Serial.print(F("again"));
    } else {
      Serial.print(gChargerCheckFailures);
      Serial.print(F(" of "));
      Serial.print(CHARGER_CHECK_MAX_FAILURES);
    }
    Serial.println(gChargerCheckFailures >= CHARGER_CHECK_MAX_FAILURES ? F("), next try in a day")
                                                                      : F("), next try in 10 minutes"));
  }
}

// A pass is complete: judge it, tell the no-charge alert where the charger holds a full battery,
// and make its report due when the result is new (sendDueChargerReport() sends it). `endedAt`
// is the millis() of the moment the pass ended.
static void finishChargerCheck(unsigned long endedAt) {
  const sunsaver::Snapshot &snapshot = gSolarManager.chargerSnapshot();
  // The pack as the no-charge alert takes it (configuredPackVolts()): none while battery
  // monitoring is off, whose 12 V default is no pack that anyone chose.
  const sunsaver::Expectation want = {chargerCheckChemistry(), configuredPackVolts(), (uint8_t)SS_VOLTAGE_SCALE_ID};
  sunsaver::Evaluation evaluation;
  sunsaver::evaluate(snapshot, want, &evaluation);

  gSolarManager.setFloatReference(
      (float)sunsaver::floatReferenceVolts(snapshot, evaluation, (uint8_t)SS_VOLTAGE_SCALE_ID), evaluation.liveScale);

  const uint32_t fingerprint = sunsaver::settingsFingerprint(snapshot, evaluation);
  const bool changed = !gChargerReportSent || fingerprint != gChargerReportFingerprint;

  char line[160];
  {
    sunsaver::Text text(line, sizeof(line));
    text.add("Charger check: ").add(sunsaver::verdictName(evaluation.verdict));
    text.add(", battery ").add(sunsaver::chemistryName(evaluation.chemistry));
    text.add(", findings 0x").addHex16((uint16_t)(evaluation.findings & 0xFFFFu));
    if (!changed) {
      text.add(" (unchanged)");
    }
  }
  Serial.println(line);
  if (changed) {
    // The findings and the two scale lines say why the verdict is what it is. They go to the log
    // the server can ask for too, each an entry of its own: the longest is 141 characters, within
    // the 160 bytes of one (the settings suite checks that).
    addSerialLog(line);
    for (uint8_t bit = 0; bit < sunsaver::FINDING_BITS; ++bit) {
      const uint32_t finding = (uint32_t)1 << bit;
      if ((evaluation.findings & finding) != 0) {
        sunsaver::Text text(line, sizeof(line));
        text.add("  - ").add(sunsaver::findingText(finding));
        Serial.println(line);
        addSerialLog(line);
      }
    }
    {
      sunsaver::Text text(line, sizeof(line));
      text.add("  Stored voltages: ");
      sunsaver::describeSettingsScale(evaluation.settingsScale, &text);
    }
    Serial.println(line);
    addSerialLog(line);
    {
      sunsaver::Text text(line, sizeof(line));
      text.add("  Live readings: ");
      sunsaver::describeLiveScale(evaluation.liveScale, evaluation.liveSource, evaluation.systemVolts, &text);
    }
    Serial.println(line);
    addSerialLog(line);
  }

  // A pass that finds what the last report that went out held drops a report that still waits:
  // the server has that one. Not once a try has failed since then: publishNoteToNotecard() does
  // not tell a note.add whose answer was lost, which the Notecard may have taken and sent on,
  // from one that never reached it, and the server may then hold the report that was tried. This
  // pass then reports again, numbered after that one (see numberChargerReport()).
  const bool stale = gChargerReportStale || (endedAt - gChargerReportMillis) >= CHARGER_REPORT_REFRESH_MS;
  if (!changed && !gChargerReportSyncNow && !stale && !gChargerReportUnsure) {
    gChargerReportDue = false;  // the server has this report
    return;
  }
  gChargerReportSnapshot = snapshot;
  gChargerReportEvaluation = evaluation;
  gChargerReportDueFingerprint = fingerprint;
  gChargerReportEpoch = 0;
  gChargerReportAgeSeconds = 0;
  gChargerReportAgedMillis = endedAt;
  gChargerReportWaited = false;
  gChargerReportTried = false;
  gChargerReportDue = true;
  if (currentEpoch() <= 0.0) {
    Serial.println(F("Charger check: the report goes out once the clock is set"));
  }
  if (!deviceUidKnown()) {
    Serial.println(F("Charger check: the report goes out once the Notecard has given this client its device UID"));
  }
}

// The client's id is the Notecard's device UID ("dev:..."), once the Notecard has given it at this
// start: the config then holds the same. Until then gDeviceUID holds the UID an earlier start kept
// in the config, or the device label. The kept UID may not be this Notecard's: after a Notecard is
// swapped it is the old one's, and a report sent under it goes to the client that Notecard was
// (an earlier firmware may also have cut a longer UID to 31 characters, the start of another).
// The server takes no note under the label (its isValidClientUid()), or keeps a report under it
// when the label starts with "dev:" too. Either way the client would count the report as sent,
// and the server would not see it under the client's id for a week. loop() asks the Notecard
// again every 10 minutes until it answers (lookUpDeviceUid()), and so does checkNotecardHealth()
// once the Notecard is back.
static bool deviceUidKnown() {
  return gDeviceUidFromNotecard && strncmp(gDeviceUID, "dev:", 4) == 0 &&
         strcmp(gDeviceUID, gConfig.deviceUid) == 0;
}

// The age of a report that is due and has no time yet, brought up to date: the whole seconds of
// the millis() difference go into gChargerReportAgeSeconds. Called in every pass of
// serviceChargerCheck(), held back or not, so that the difference never comes near a turn of
// millis() (49.7 days): taken once, it would date a report that waited longer, in hibernation
// for one, as hours old.
static void ageChargerReport() {
  if (!gChargerReportDue || gChargerReportEpoch != 0) {
    return;
  }
  const unsigned long seconds = (millis() - gChargerReportAgedMillis) / 1000UL;
  gChargerReportAgeSeconds += (uint32_t)seconds;
  gChargerReportAgedMillis += seconds * 1000UL;
}

// The battery's nominal voltage as the config names it, for the solar manager's no-charge alert
// (SolarManager::setPackVolts()): 0 while battery monitoring is off, as it is in a config without
// a batteryConfig block, whose 12 V default could be wrong for the pack. The alert then goes by
// the voltage it reads.
static uint8_t configuredPackVolts() {
  return gConfig.batteryMonitor.enabled ? gConfig.batteryMonitor.nominalVoltage : 0;
}

// Hands the report that is due to the Notecard, and keeps it due until that has worked. Not to
// the note buffer: other notes push its oldest records out once it is full, and the report would
// then count as sent while the server never sees it. A report kept here is lost at a restart,
// but the first pass after it reports again, whatever it finds.
static void sendDueChargerReport(unsigned long now) {
  if (!gChargerReportDue) {
    return;
  }
  // Sent under the device label, or under a kept UID that may be another Notecard's, the report
  // would count as sent while the server drops it or keeps it for another client, and an
  // unchanged one would not go again for a week: it waits for the client's id.
  if (!deviceUidKnown()) {
    gChargerReportWaited = true;
    return;
  }
  // The report goes with the time of its check, which the server shows with it. Waiting for the
  // clock costs nothing: the report cannot reach the server before the Notecard has been online,
  // and that is what sets the clock. The time is worked out once, from a clock reading and
  // millis() taken together, and every try sends the same, with the same number
  // (numberChargerReport()). The server orders the reports by their numbers, not by their times:
  // a time from a clock that was set back, or that ran ahead, is shown as it was.
  if (gChargerReportEpoch == 0) {
    const double nowEpoch = currentEpoch();
    if (nowEpoch <= 0.0) {
      gChargerReportWaited = true;
      return;
    }
    ageChargerReport();
    const double checkedAt =
        nowEpoch - (double)gChargerReportAgeSeconds - (double)(millis() - gChargerReportAgedMillis) / 1000.0;
    gChargerReportEpoch = checkedAt >= 1.0 ? (uint32_t)checkedAt : 1u;  // whole seconds: see below
    numberChargerReport();
  }
  if (gChargerReportTried && (now - gChargerReportTryMillis) < CHARGER_REPORT_RETRY_MS) {
    return;
  }

  // The report travels on the config-ack notefile, which is already routed to the server. The
  // server tells it from an ack by the "chg-" status, as it tells the "ota-" reports.
  JsonDocument doc;
  JsonObject body = doc.to<JsonObject>();
  body["c"] = gDeviceUID;
  body["st"] = "chg-check";
  body["epoch"] = gChargerReportEpoch;  // whole seconds: ArduinoJson writes some doubles with 7 digits
  body["s"] = gChargerReportChain;
  body["n"] = gChargerReportNumber;
  sunsaver::encodeReport(gChargerReportSnapshot, gChargerReportEvaluation, body);
  if (!publishNoteToNotecard(CONFIG_ACK_OUTBOX_FILE, doc, gChargerReportSyncNow)) {
    // The Notecard did not take it, or took it and its answer was lost. It stays due, with
    // everything that keeps a report from being sent twice left as it was, and until a report
    // goes out a pass reports even what the last one that went out held (see finishChargerCheck()).
    if (!gChargerReportTried) {
      Serial.println(F("Charger check: the Notecard did not take the report, trying again every 10 minutes"));
    }
    gChargerReportTried = true;
    gChargerReportTryMillis = now;
    gChargerReportUnsure = true;
    return;
  }
  if (gChargerReportWaited || gChargerReportTried) {
    Serial.println(F("Charger check: the report that waited has gone out"));
  }
  gChargerReportDue = false;
  gChargerReportSent = true;
  gChargerReportFingerprint = gChargerReportDueFingerprint;
  gChargerReportMillis = now;
  gChargerReportStale = false;
  gChargerReportSyncNow = false;
  gChargerReportUnsure = false;  // the newest report the server can hold is this one
}

// Gives the report that is due its place among this client's reports, once, before its first
// try: the next number (gChargerReportNumber) in the chain this client numbers them in
// (gChargerReportChain). The server keeps the report with the highest number of a chain, and of
// two chains the one that arrived last (sunsaver::reportReplaces()). So a report that arrives
// late, from the Notecard or from a route, never takes the place of one the client made after
// it, whatever the client's clock read when it made either: neither the numbers nor the names of
// the chains go by a clock (startChargerReportChain()).
//
// The number is in flash before the try (keepChargerReportOrder()): one that fails may still get
// through, and after a restart the chain goes on from the number flash holds. A chain goes on
// only as flash holds it. When flash does not take the next number of the chain it holds, this
// report starts a chain of its own: the chain flash holds would go on after a restart from a
// number the server may hold already, and the server would drop every report until the numbers
// passed it, while the client counts them as sent. The new chain is one flash does not hold, as
// when flash cannot be written at all: a restart starts another, which the server keeps.
static void numberChargerReport() {
  if (gChargerReportChain == 0 || gChargerReportNumber == 0xFFFFFFFFu) {
    startChargerReportChain();
  }
  ++gChargerReportNumber;
  if (keepChargerReportOrder(gChargerReportChain, gChargerReportNumber)) {
    gChargerReportChainKept = true;
    return;
  }
  if (gChargerReportChainKept) {
    Serial.println(F("Charger check: flash did not take the report's number, so the report starts a chain of its own"));
    startChargerReportChain();
    ++gChargerReportNumber;
    gChargerReportChainKept = keepChargerReportOrder(gChargerReportChain, gChargerReportNumber);
  }
}

// A chain for the reports from the one that is due on, under a name the processor's random number
// generator gives it, and never the name of the chain before it. The name only has to differ from
// that of the chain the server holds, which after a restart this client may not know: flash may
// hold no chain, or one the server no longer holds. A name taken from the clock would not do: a
// clock that was set back gives a check the time of an earlier one, the new chain would then have
// the name of a chain the server holds at a higher number, and the server would drop every report
// until the numbers passed it, while the client counts them as sent. When the generator fails, the
// name comes from the time of the check and the microsecond count.
static void startChargerReportChain() {
  uint32_t chain = 0;
  if (!randomChargerReportChain(&chain)) {
    chain = (gChargerReportEpoch != 0 ? gChargerReportEpoch : 1u) ^ (uint32_t)micros();
  }
  while (chain == 0 || chain == gChargerReportChain) {
    ++chain;
  }
  gChargerReportChain = chain;
  gChargerReportNumber = 0;
  gChargerReportChainKept = false;
}

#if defined(ARDUINO_OPTA)
// The processor's random number generator, as the core's TLS library reaches it.
extern "C" int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);
#endif

// Four bytes from the processor's random number generator, as the name of a new chain of charger
// reports (startChargerReportChain()). False when it fails or falls short, and in a build without
// one.
static bool randomChargerReportChain(uint32_t *chain) {
#if defined(ARDUINO_OPTA)
  unsigned char bytes[4];
  size_t got = 0;
  if (mbedtls_hardware_poll(nullptr, bytes, sizeof(bytes), &got) != 0 || got != sizeof(bytes)) {
    return false;
  }
  *chain = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
  return true;
#else
  (void)chain;
  return false;
#endif
}

// The chain of the charger reports and its last number, as an earlier start kept them in flash,
// read once in setup(). Without them (no file, one that does not read, one with a chain or a
// number of 0, which this client never writes, or one an earlier build wrote with the time of its
// last report) the first report after this start starts a chain.
static void loadChargerReportOrder() {
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    return;
  }
  char buf[48];
  size_t len = 0;
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    FILE *file = fopen(CHARGER_REPORT_ORDER_FILE, "r");
    if (!file) {
      return;
    }
    len = fread(buf, 1, sizeof(buf) - 1, file);
    fclose(file);
  #else
    if (!LittleFS.exists(CHARGER_REPORT_ORDER_FILE)) {
      return;
    }
    File file = LittleFS.open(CHARGER_REPORT_ORDER_FILE, "r");
    if (!file) {
      return;
    }
    len = file.readBytes(buf, sizeof(buf) - 1);
    file.close();
  #endif
  buf[len] = '\0';
  JsonDocument doc;
  if (deserializeJson(doc, buf) == DeserializationError::Ok && doc["s"].is<uint32_t>() &&
      doc["n"].is<uint32_t>() && doc["s"].as<uint32_t>() != 0 && doc["n"].as<uint32_t>() != 0) {
    gChargerReportChain = doc["s"].as<uint32_t>();
    gChargerReportNumber = doc["n"].as<uint32_t>();
    gChargerReportChainKept = true;
  }
#endif
}

// Keeps the chain and the number of the report about to be tried in flash, before its first try.
// True once flash holds them.
static bool keepChargerReportOrder(uint32_t chain, uint32_t number) {
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    return false;
  }
  char buf[40];
  const int len = snprintf(buf, sizeof(buf), "{\"s\":%lu,\"n\":%lu}", (unsigned long)chain, (unsigned long)number);
  if (len <= 0 || (size_t)len >= sizeof(buf)) {
    return false;
  }
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    return tankalarm_posix_write_file_atomic(CHARGER_REPORT_ORDER_FILE, buf, (size_t)len);
  #else
    return tankalarm_littlefs_write_file_atomic(CHARGER_REPORT_ORDER_FILE, (const uint8_t *)buf, (size_t)len);
  #endif
#else
  (void)chain;
  (void)number;
  return false;
#endif
}

// ============================================================================
// Charger programming (SunSaver MPPT)
// ============================================================================
// A config asks for a LiFePO4 charging profile, the LVD and the LVR to be written into the
// controller. What may be asked for, the order of the writes, the restarts and the journal are
// in TankAlarm_SunSaverProgram.h (Common library), which tests/host/sunsaver_program runs on a
// PC against a simulated SunSaver; SolarManager talks to the controller. This sketch reads the
// request, keeps the journal in flash and sends the results to the server.

// A start whose flash lost its files (initializeStorage(), before anything else writes to it):
// the journal went with them, and may have said that a run was cut short. The format leaves
// nothing that says so, and Supervisor::begin() keeps the cautious journal only in memory while
// the look waits for the charger, so it goes into the new file system now: a restart before the
// look still owes it. Flash that cannot take it is not used at this start, so that it stays empty
// and the next start reads it the same way. It is unmounted too: some writers check only mbedFS
// (the firmware marker, the solar state, the note buffer), and any file they left would make the
// next start read a file system with files and no journal as one that was never asked anything.
static void keepChargerLookAfterLostFiles() {
#if defined(POSIX_FILE_IO_AVAILABLE)
  if (!gStorageLostFiles || !isStorageAvailable()) {
    return;
  }
  if (saveChargerJournal(sunsaver::cautiousJournal())) {
    return;
  }
  gStorageAvailable = false;
  mbedFS->unmount();
  delete mbedFS;  // takes "/cfg" away, so that no fopen() reaches the partition either
  mbedFS = nullptr;
  Serial.println(F("The charger journal could not be written to the flash that lost its files: running without persistence"));
#endif
}

// The journal in flash (sunsaver::Journal): the requests answered, a request that waits, how far
// the last run came that reached the charger, and the results that have yet to go out. No file,
// and no .tmp of one: nothing was ever asked. Only its .tmp: a save whose rename failed, which is
// read as the journal that rename would have made it (saveChargerJournal() puts it in place
// before it writes another). A journal, or such a .tmp, that is there and does not open or does
// not read (readChargerJournalFile() tries three times), or runs out of memory as it is read, is
// kept aside (keepUnreadChargerJournal()), and the charger gets a look. So it does for a file that
// holds no journal (which is not kept: it never reads as more than that; the look goes to the
// controller the config names, also when a journal kept aside owes another one), when there is no flash
// to read it from, and when the flash lost its files at this start (keepChargerLookAfterLostFiles()
// writes the cautious journal for it). The cautious journal also says that the record of the
// requests answered was lost at this start, so that a request asked for before it is refused,
// now and at later starts (sunsaver::cautiousJournal()). A journal kept aside at an earlier start
// gives what it says is owed once it reads (takeKeptChargerJournal()), also at a start whose own
// journal does not read. Firmware without
// programming keeps what is owed for firmware that has it (see beginChargerProgramming()), and
// says nothing of a look.
static sunsaver::Journal loadChargerJournal() {
  const sunsaver::Journal none = sunsaver::emptyJournal();
#if defined(POSIX_FILE_IO_AVAILABLE)
  gChargerJournalInTmp = false;
  gChargerJournalHeld = false;
  gChargerKeptToRemove = false;
  gChargerKeptDutyWaits = false;
  if (!isStorageAvailable()) {
    // The journal may say that a run was cut short, and nothing can show otherwise. Without flash
    // nothing can be kept either, so saveChargerJournal() fails and no request is taken on: the
    // look writes nothing, and only sends the restart a pending edit waits for.
#if TANKALARM_SUNSAVER_PROGRAMMING
    Serial.println(F("Charger programming: no flash to read its journal from, so the charger gets a look"));
    addSerialLog("Charger programming: no flash at start, so the charger gets a look");
#endif
    return sunsaver::cautiousJournal();
  }
  static char buf[sunsaver::JOURNAL_JSON_MAX + 1];
  const char *path = CHARGER_JOURNAL_FILE;
  uint8_t read = readChargerJournalFile(path, buf, sizeof(buf));
  if (read == CHARGER_JOURNAL_ABSENT) {
    // Its .tmp alone is the journal, not a sign that none was ever written: reading none would
    // drop what it says, such as the look owed after a run cut short or a flash that lost its
    // files. A .tmp beside the journal is a save that never took its place, and is not read.
    path = CHARGER_JOURNAL_TMP_FILE;
    read = readChargerJournalFile(path, buf, sizeof(buf));
    if (read == CHARGER_JOURNAL_READ) {
      gChargerJournalInTmp = true;
      Serial.println(F("Charger programming: the journal is only in its .tmp, which could not be renamed, and is read from there"));
    }
  }
  if (read == CHARGER_JOURNAL_ABSENT) {
    if (!gStorageLostFiles) {
      return takeKeptChargerJournal(none, true);
    }
    // None on a flash that lost its files at this start: keepChargerLookAfterLostFiles() wrote
    // one there, so that is not to be expected.
#if TANKALARM_SUNSAVER_PROGRAMMING
    Serial.println(F("Charger programming: the journal could not be opened, so the charger gets a look"));
#endif
    return sunsaver::cautiousJournal();
  }
  JsonDocument doc;
  DeserializationError parsed = DeserializationError::Ok;
  if (read == CHARGER_JOURNAL_READ) {
    parsed = deserializeJson(doc, buf);
    if (parsed == DeserializationError::NoMemory) {
      read = CHARGER_JOURNAL_UNREAD;  // it may read at the next start: no file that holds no journal
    }
  }
  if (read == CHARGER_JOURNAL_UNREAD) {
#if TANKALARM_SUNSAVER_PROGRAMMING
    Serial.println(F("Charger programming: the journal could not be read, so the charger gets a look"));
    addSerialLog("Charger programming: the journal could not be read, so the charger gets a look");
#endif
    doc.clear();  // the memory it took goes to the save of the cautious journal
    if (!keepUnreadChargerJournal(path)) {
      return sunsaver::cautiousJournal();
    }
    // A journal kept aside at an earlier start holds the place, and may read now: it may say
    // that a controller other than the one the config names waits for its restart. It is taken
    // in as at a start whose journal reads. The cautious look stands for the journal that did not
    // read now, so it is owed to the controller the config names: a duty the kept journal owes
    // another controller follows it (sunsaver::keptDutyLeftOut(), takeKeptChargerDuty()). Nothing
    // is written at this start, so the kept file stays, and the next start takes it in again.
    sunsaver::Journal cautious = sunsaver::cautiousJournal();
    cautious.controller = gConfig.solarCharger.modbusSlaveId;
    return takeKeptChargerJournal(cautious, false);
  }
  sunsaver::Journal journal = sunsaver::cautiousJournal();
  const bool readable = parsed == DeserializationError::Ok && sunsaver::holdsJournal(doc.as<JsonObjectConst>());
  if (readable) {
    journal = sunsaver::decodeJournal(doc.as<JsonObjectConst>());
  } else {
    // A file that holds no journal (text that does not parse, or one that is not a journal) is
    // not kept aside: it never reads as more than that. The cautious look stands for it, and so is
    // owed to the controller the config names, as for a journal that does not read beside one kept
    // aside (above). A look that a journal kept aside at an earlier start owes another controller
    // then follows this one (sunsaver::keptDutyLeftOut(), takeKeptChargerDuty()), and does not take
    // its place, which would leave the controller the config names waiting for its restart. The
    // cautious journal that keepUnreadChargerJournal() writes names no controller, and reads as
    // such: it stands for the journal it kept aside, whose look takes its place once that one reads.
    journal.controller = gConfig.solarCharger.modbusSlaveId;
  }
#if TANKALARM_SUNSAVER_PROGRAMMING
  if (journal.phase != sunsaver::JOURNAL_IDLE) {
    if (gStorageLostFiles) {
      Serial.println(F("Charger programming: the flash lost its files at this start, so the charger gets a look"));
      addSerialLog("Charger programming: the flash lost its files at start, so the charger gets a look");
    } else if (!readable) {
      Serial.println(F("Charger programming: the journal could not be read, so the charger gets a look"));
      addSerialLog("Charger programming: the journal could not be read, so the charger gets a look");
    } else {
      // A run that a restart cut short, or a start before this one whose flash lost its files.
      Serial.println(F("Charger programming: the journal says a run may have been cut short, so the charger gets a look"));
      addSerialLog("Charger programming: the journal says a run may have been cut short");
    }
  }
#endif
  if (journal.waitingId != 0) {
    Serial.println(F("Charger programming: a request waited at this restart, and is answered as interrupted"));
  }
  if (journal.reportDue || journal.lookDue) {
    Serial.println(F("Charger programming: a result had yet to go out at this restart, and is due again"));
  }
  return takeKeptChargerJournal(journal, false);
#else
  return none;
#endif
}

#if defined(POSIX_FILE_IO_AVAILABLE)
// Reads a journal file into `buf` (`size` bytes: its text and the zero that ends it). Returns
// CHARGER_JOURNAL_READ, CHARGER_JOURNAL_ABSENT when there is no such file, or
// CHARGER_JOURNAL_UNREAD when it did not open for another reason or did not read. That is tried
// CHARGER_JOURNAL_READ_TRIES times in all, CHARGER_JOURNAL_RETRY_PAUSE_MS apart: it can pass.
static uint8_t readChargerJournalFile(const char *path, char *buf, size_t size) {
  for (uint8_t attempt = 1;; ++attempt) {
    errno = 0;
    FILE *file = fopen(path, "r");
    if (file == nullptr && errno == ENOENT) {
      return CHARGER_JOURNAL_ABSENT;
    }
    if (file != nullptr) {
      const size_t len = fread(buf, 1, size - 1, file);
      const bool failed = ferror(file) != 0;
      fclose(file);
      if (!failed) {
        buf[len] = '\0';
        return CHARGER_JOURNAL_READ;
      }
    }
    if (attempt >= CHARGER_JOURNAL_READ_TRIES) {
      return CHARGER_JOURNAL_UNREAD;
    }
    delay(CHARGER_JOURNAL_RETRY_PAUSE_MS);
  }
}

// A journal, or the .tmp that is its only copy, that is there and does not read at this start, or
// runs out of memory as it is read. It is kept aside, so that the journal this start writes does
// not take its place: it may say that a controller other than the one the config names now waits
// for its restart, which the cautious look does not reach, and a later start takes that up once
// it reads (takeKeptChargerJournal()). The cautious journal goes to flash at once, so that a
// restart before the look still owes it. A file that cannot be moved, or a journal kept aside
// before that is still there, is not written over at this start: no journal is
// (saveChargerJournal()). Returns true when a journal kept aside at an earlier start holds the
// place (or a file there that does not open): the caller takes it in (takeKeptChargerJournal()).
static bool keepUnreadChargerJournal(const char *path) {
  errno = 0;
  FILE *kept = fopen(CHARGER_JOURNAL_KEPT_FILE, "r");
  const bool keptFree = kept == nullptr && errno == ENOENT;
  if (kept != nullptr) {
    fclose(kept);
  }
  // One kept aside at an earlier start and not taken up since is not put out of the way for it.
  errno = 0;
  if (keptFree && rename(path, CHARGER_JOURNAL_KEPT_FILE) == 0) {
    gChargerJournalInTmp = false;  // a .tmp that was read is the kept file now
    Serial.print(F("Charger programming: the journal that could not be read is kept as "));
    Serial.println(CHARGER_JOURNAL_KEPT_FILE);
    saveChargerJournal(sunsaver::cautiousJournal());
    return false;
  }
  if (keptFree && errno == ENOENT) {
    return false;  // nothing is there after all, to be kept or written over
  }
  gChargerJournalHeld = true;
  Serial.println(F("Charger programming: the journal could not be read or kept aside, so no journal is written at this start"));
  addSerialLog("Charger programming: the journal could not be read or kept aside");
  return !keptFree;
}

// A journal kept aside at an earlier start because it could not be read then
// (keepUnreadChargerJournal()). Once it reads, what it holds that `journal`, the journal read now,
// does not comes into it (sunsaver::mergeKeptJournal()): above all the look owed to the controller
// its run talked to, which the cautious look of that start did not reach when the config names
// another one now, and the requests it answered. Where no journal was found (`absent`) it is the
// journal. The journal says that it took this one in, by the check value of its text
// (sunsaver::Journal::keptTaken), and goes to flash; the kept file is removed once a journal that
// says so is there (saveChargerJournal()). A start whose journal says so already, because that
// removal did not go through, removes the file and takes nothing in again: it may have settled
// the look since. One that still does not read, or runs out of memory as it is read, stays, and
// owes a look while no journal speaks for this client.
static sunsaver::Journal takeKeptChargerJournal(sunsaver::Journal journal, bool absent) {
  static char buf[sunsaver::JOURNAL_JSON_MAX + 1];
  const uint8_t read = readChargerJournalFile(CHARGER_JOURNAL_KEPT_FILE, buf, sizeof(buf));
  if (read == CHARGER_JOURNAL_ABSENT) {
    return journal;
  }
  const uint32_t check = read == CHARGER_JOURNAL_READ ? keptChargerJournalCheck(buf) : 0;
  if (!absent && check != 0 && journal.keptTaken == check) {
    Serial.println(F("Charger programming: a journal kept aside was taken in at an earlier start, and is removed now"));
    removeKeptChargerJournal();
    return journal;
  }
  JsonDocument doc;
  DeserializationError parsed = DeserializationError::Ok;
  if (read == CHARGER_JOURNAL_READ) {
    parsed = deserializeJson(doc, buf);
  }
  if (read == CHARGER_JOURNAL_UNREAD || parsed == DeserializationError::NoMemory) {
    Serial.println(F("Charger programming: a journal kept aside at an earlier start still cannot be read"));
    // The journal says from when its record of the requests answered is whole: from the start that
    // kept this one aside (sunsaver::cautiousJournal()).
    return absent ? sunsaver::cautiousJournal() : journal;
  }
  // One that holds no journal says no more than the cautious journal.
  const sunsaver::Journal kept =
      parsed == DeserializationError::Ok ? sunsaver::decodeJournal(doc.as<JsonObjectConst>()) : sunsaver::cautiousJournal();
  // A duty it owes a controller that the journal does not owe one to, while the journal owes one
  // to another controller, does not fit in: the file stays until that one is settled, and
  // everything else comes in now.
  const bool dutyLeftOut = !absent && sunsaver::keptDutyLeftOut(journal, kept);
  journal = absent ? kept : sunsaver::mergeKeptJournal(journal, kept);
  if (dutyLeftOut) {
    char line[128];
    snprintf(line, sizeof(line),
             "Charger programming: a journal kept aside owes charger %u a look, which follows the one owed to charger %u",
             (unsigned)kept.controller, (unsigned)journal.controller);
    Serial.println(line);
    addSerialLog(line);
    gChargerKeptDutyWaits = true;
    gChargerKeptJournal = kept;
    gChargerKeptCheck = check;
    saveChargerJournal(journal);  // the kept file stays
    return journal;
  }
  journal.keptTaken = check;
  Serial.println(F("Charger programming: a journal kept aside at an earlier start reads now, and what it says is owed is taken up"));
  addSerialLog("Charger programming: a journal kept aside at an earlier start reads now");
  gChargerKeptToRemove = true;
  saveChargerJournal(journal);  // which removes the kept file once flash has the journal
  return journal;
}

// The duty of the journal kept aside that this start left out, because the journal owed a duty
// to another controller (gChargerKeptDutyWaits): taken up in the first pass in which none is owed
// any more, before serviceChargerProgramming() lets a request run, from the journal this start
// read from the kept file (gChargerKeptJournal), and the file removed once flash holds a journal
// that says so. Nothing is read again: the handing over cannot fail.
static void takeKeptChargerDuty() {
  if (!gChargerKeptDutyWaits || gSolarManager.chargerProgramming().dutyOwed()) {
    return;
  }
  gChargerKeptDutyWaits = false;
  if (!gSolarManager.takeKeptChargerDuty(gChargerKeptJournal, gChargerKeptCheck)) {
    return;  // cannot happen: no duty is owed, and the kept journal owes one (keptDutyLeftOut())
  }
  char line[96];
  snprintf(line, sizeof(line), "Charger programming: the look a journal kept aside owes charger %u is taken up now",
           (unsigned)gChargerKeptJournal.controller);
  Serial.println(line);
  addSerialLog(line);
  gChargerKeptToRemove = true;
  if (!gSolarManager.chargerProgramming().journalUnsaved()) {
    removeKeptChargerJournal();
  }
}

// The check value of a kept journal's text (32-bit FNV-1a), never 0: 0 stands for none.
static uint32_t keptChargerJournalCheck(const char *text) {
  uint32_t hash = 2166136261u;
  for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
    hash = (hash ^ *p) * 16777619u;
  }
  return hash != 0 ? hash : 1u;
}

// Removes the kept journal that was taken in. Tried again after each journal that flash takes
// while it stays (gChargerKeptToRemove).
static void removeKeptChargerJournal() {
  errno = 0;
  if (remove(CHARGER_JOURNAL_KEPT_FILE) == 0 || errno == ENOENT) {
    gChargerKeptToRemove = false;
    return;
  }
  gChargerKeptToRemove = true;
}
#endif

// The journal's writer (SolarManager::ChargerJournalWriter): true only once the file holds it.
// A journal that was read from its .tmp is renamed into place first, or nothing is written: the
// write goes to that .tmp, and would take its only copy away before it took the journal's place.
// Nothing is written over a journal that could not be read or kept aside at this start
// (keepUnreadChargerJournal()).
static bool saveChargerJournal(const sunsaver::Journal &journal) {
#if defined(POSIX_FILE_IO_AVAILABLE)
  if (!isStorageAvailable() || gChargerJournalHeld) {
    return false;
  }
  JsonDocument doc;
  sunsaver::encodeJournal(journal, doc.to<JsonObject>());
  if (doc.overflowed()) {
    return false;  // out of memory: it would still serialize, without what did not fit
  }
  static char buf[sunsaver::JOURNAL_JSON_MAX + 2];
  const size_t len = serializeJson(doc, buf, sizeof(buf));
  if (len == 0 || len > sunsaver::JOURNAL_JSON_MAX) {
    return false;
  }
  if (gChargerJournalInTmp) {
    errno = 0;
    if (rename(CHARGER_JOURNAL_TMP_FILE, CHARGER_JOURNAL_FILE) != 0 && errno != ENOENT) {
      return false;  // the .tmp stays as it is, and the next start reads it again
    }
    gChargerJournalInTmp = false;
  }
  if (!tankalarm_posix_write_file_atomic(CHARGER_JOURNAL_FILE, buf, len)) {
    return false;
  }
  if (gChargerKeptToRemove && journal.keptTaken != 0) {
    removeKeptChargerJournal();  // flash holds a journal that took it in
  }
  return true;
#else
  (void)journal;
  return false;
#endif
}

// What keeps this client from taking a request on, as far as it can tell without the
// controller: Refusal bits, 0 when nothing does. The battery counts as the server's
// configSuitsChargerProgram() counts it: on, LiFePO4, 12 V. A config may switch the battery off
// and leave its type as it was.
static uint32_t chargerProgramClientRefusals() {
  uint32_t refusals = 0;
  if (!gConfig.batteryMonitor.enabled || chargerCheckChemistry() != sunsaver::CHEMISTRY_LIFEPO4 ||
      gConfig.batteryMonitor.nominalVoltage != 12) {
    refusals |= sunsaver::REFUSE_NOT_LIFEPO4;
  }
  if (!gConfig.solarCharger.enabled || !gSolarManager.isInitialized()) {
    refusals |= sunsaver::REFUSE_NO_CHARGER;
  }
  return refusals;
}

static void logChargerProgramWithdrawn(uint32_t requestId) {
  char line[96];
  snprintf(line, sizeof(line), "Charger programming: request %lu withdrawn after a config change",
           (unsigned long)requestId);
  Serial.println(line);
  addSerialLog(line);
}

// A config's "solarCharger.program", or a null object for a config without one (with or without
// a "solarCharger" block): applyConfigUpdate() calls this for every config. Only a request with
// an id is acted on: the server adds one when a person asks
// for the values to be written, and the client answers each id once. The server also puts the
// id of a request that has no result yet into each later config that asks for the same values
// and still suits programming, so a config without that id (other values, a config that no
// longer suits programming, or no values at all) withdraws a request that waits. The client
// refuses by itself what it can tell without the controller.
static void handleChargerProgramRequest(JsonObjectConst program) {
  const uint32_t requestId = program.isNull() ? 0 : sunsaver::readRequestId(program);
  const uint32_t waitingId = gSolarManager.chargerProgramming().waitingRequestId();
  if (waitingId != 0 && requestId < waitingId) {
    if (gSolarManager.withdrawChargerProgram(sunsaver::REFUSE_WITHDRAWN | chargerProgramClientRefusals(),
                                             currentEpoch())) {
      logChargerProgramWithdrawn(waitingId);
    }
    return;
  }
  if (requestId == 0) {
    return;  // the values only travel with the config: nothing is to be written
  }
  takeChargerProgramRequest(program, requestId);
}

// The request of a config, with its id: taken on, or refused by the client itself.
static void takeChargerProgramRequest(JsonObjectConst program, uint32_t requestId) {
  sunsaver::Profile profile;
  const uint16_t profileErrors = sunsaver::readProfile(program, &profile);
  const uint32_t refusals = chargerProgramClientRefusals();
  if (!gSolarManager.requestChargerProgram(requestId, profile, profileErrors, refusals,
                                           sunsaver::readLoadAllowed(program), currentEpoch(),
                                           sunsaver::readRequestAt(program))) {
    return;  // the config again: this request has had its answer, or waits already
  }
  Serial.print(F("Charger programming: request "));
  Serial.print(requestId);
  Serial.println(gSolarManager.chargerProgramming().requestWaiting()
                     ? F(" waits for the clock and the charger")
                     : F(" refused"));
}

// After each config: a request that waits is withdrawn once the client could no longer take it
// on (the battery is off, or no longer 12 V LiFePO4, or the charger is off). A config that
// carries the request again does not change that.
static void withdrawUnsuitedChargerProgram() {
  const uint32_t refusals = chargerProgramClientRefusals();
  const uint32_t waitingId = gSolarManager.chargerProgramming().waitingRequestId();
  if (refusals != 0 && gSolarManager.withdrawChargerProgram(refusals, currentEpoch())) {
    logChargerProgramWithdrawn(waitingId);
  }
}

// Before a config's request is looked at: a request that waits was asked for the charger the
// config named then (`before`, its Modbus id), and its run would talk to the one the config names
// now (SolarManager::serviceChargerProgramming()). A config that names another charger withdraws
// it, also when it carries the request again: the server carries a request on with each config
// that asks for the same values and still suits programming, whatever charger it names (the
// config page sends no Modbus id, so such a config was made another way). The request is then
// answered, so the same id does not wait again, and a new request, asked for with the new charger
// in the config, can write to that one. A duty that is owed stays with the charger its run talked
// to.
static void withdrawChargerProgramForOtherCharger(uint8_t before) {
  if (gConfig.solarCharger.modbusSlaveId == before) {
    return;
  }
  const uint32_t waitingId = gSolarManager.chargerProgramming().waitingRequestId();
  if (gSolarManager.withdrawChargerProgram(sunsaver::REFUSE_WITHDRAWN | chargerProgramClientRefusals(),
                                           currentEpoch())) {
    char line[128];
    snprintf(line, sizeof(line), "Charger programming: request %lu withdrawn, the config names charger %u in place of %u",
             (unsigned long)waitingId, (unsigned)gConfig.solarCharger.modbusSlaveId, (unsigned)before);
    Serial.println(line);
    addSerialLog(line);
  }
}

// A config that names another charger (another Modbus id) than `before`, the one the config named
// until now with the charger on (`wasOn`), or that turns the charger off. A look that the journal
// owes to no charger it names (sunsaver::cautiousJournal(): a start could not tell what its
// journal held) goes to the one the config names at each try, and stands for a run that talked to
// the one the config named then: a look at another one would settle it without asking the
// charger that may wait for its restart. So it stays with `before` (sunsaver::Supervisor::
// bindDuty()). With the charger off, the config may be the default one (a start without flash,
// or with flash that lost its files), whose Modbus id names no charger in particular: the look
// then goes to the one the config names, as before. That is why the look is bound as the charger
// goes off, too, whatever Modbus id the config gives: a later config would name the next charger
// with the charger off, and the look would go to that one. The new config waits for the journal
// that binds the look: persistConfigIfDirty() saves no config until flash has taken it, so that a
// restart never finds the new config beside a journal that names no charger, which would send the
// look to the one the new config names.
static void bindChargerDutyBeforeOtherCharger(uint8_t before, bool wasOn) {
  const bool sameCharger = gConfig.solarCharger.enabled && gConfig.solarCharger.modbusSlaveId == before;
  if (!wasOn || sameCharger || !gSolarManager.bindChargerDuty(before)) {
    return;
  }
  gChargerDutyBindingUnsaved = gSolarManager.chargerProgramming().journalUnsaved();
  char line[128];
  if (gConfig.solarCharger.enabled) {
    snprintf(line, sizeof(line), "Charger programming: the look owed stays with charger %u, which the config named before charger %u",
             (unsigned)before, (unsigned)gConfig.solarCharger.modbusSlaveId);
  } else {
    snprintf(line, sizeof(line), "Charger programming: the look owed stays with charger %u, which the config named before it turned the charger off",
             (unsigned)before);
  }
  Serial.println(line);
  addSerialLog(line);
}

// The time between two samples of the monitors, in the power state the client is in.
static unsigned long sampleIntervalMs() {
  unsigned long interval = (unsigned long)gConfig.sampleSeconds * 1000UL;
  if (gPowerState == POWER_STATE_ECO) {
    interval *= POWER_ECO_SAMPLE_MULTIPLIER;
  } else if (gPowerState == POWER_STATE_LOW_POWER) {
    interval *= POWER_LOW_SAMPLE_MULTIPLIER;
  }
  return interval;
}

// A run holds loop() for about 11 seconds on a line that answers, and for the minute that its
// requests may take on one that does not (sunsaver::RUN_LIMIT_MS), or longer by what the writes
// of its journal to flash take: that minute is no deadline for the run
// (SolarManager::serviceChargerProgramming()). With loop() it holds the sampling of the monitors,
// which also decides their alarms. So the run of a request does not start while the next sample
// is due within that minute: it starts once that sample has been taken. A sample that comes due
// later than that, during a run that takes longer than the minute, waits for the rest of the run.
// And samples two minutes apart or less leave no such minute, so then a run may hold one up for
// as long as it takes. Either way the sample is taken as the run returns
// (takeSampleDueAfterChargerRun()). A look that a run left owed is not held (the charger may wait
// for its restart), and nothing is held where no sample is due: in hibernation, or without
// monitors.
static bool chargerRunWouldHoldSample() {
  const sunsaver::Supervisor &programming = gSolarManager.chargerProgramming();
  if (!programming.requestWaiting() || programming.dutyOwed() || gConfig.monitorCount == 0 ||
      gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
    return false;
  }
  const unsigned long interval = sampleIntervalMs();
  if (interval <= 2UL * sunsaver::RUN_LIMIT_MS) {
    return false;
  }
  const unsigned long since = millis() - gLastTelemetryMillis;
  return since >= interval || interval - since <= sunsaver::RUN_LIMIT_MS;
}

// A pulse monitor counts pulses only while a sample is taken: each sample polls its count for a
// moment (pollPulseSampler()). A charger programming run that held up a sample took such moments
// from a count under way. A count of pulses then has fewer of them than its time asks for, a
// count of the time between two pulses can measure it across the run, and an accumulated count,
// whose time runs from one result to the next, has the run's time without its pulses. Each would
// read low, which could raise a low alarm. So a count of pulses or of the time between them that
// is under way is started again by the sample that follows, and an accumulated count gives no
// result this once: the last reading stands, and the next count starts as after any result.
// Until a count that started after the run measures something (a count of the time between two
// pulses that sees no second one gives the last reading again), the monitor reads as before the
// run, and that reading is marked reused, as one that is not a new measurement: it neither latches
// nor clears an alarm, counts towards no unload, and does not count as a reading taken now. Until
// a count that started after the run has ended, it counts towards no stuck sensor, failure or
// recovery either; from a count of the time between two pulses that saw no second one on, it does,
// as without the run (readPulseSensor(), sampleMonitors()).
// takeSampleDueAfterChargerRun() calls this only after a run that held up a sample: one that held
// up none took no such moment.
static void restartPulseCountsAfterChargerRun() {
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (gConfig.monitors[i].sensorInterface != SENSOR_PULSE) {
      continue;
    }
    PulseSamplerContext &ctx = gPulseSampler[i];
    if (ctx.useAccumulatedMode) {
      gRpmAccumulatedCutByRun[i] = true;
    } else if (ctx.state == PULSE_STATE_SAMPLING) {
      ctx.state = PULSE_STATE_IDLE;  // readPulseSensor() starts it again
    } else {
      continue;  // the run cut into no count
    }
    gRpmReadingBeforeRun[i] = true;
    gRpmTimedOutAfterRun[i] = false;  // it stands in again until a count after this run has ended
  }
}

// A sample of the monitors that came due while a charger programming run held loop(), taken as
// soon as the run returns, with the time it returned: so a run holds a sample up by its own time
// alone, and not by what the rest of that pass does as well. Not in
// hibernation, and not without monitors, as at the top of loop(). The pulse counts that the run
// cut into start again first (restartPulseCountsAfterChargerRun()). A look at the charger whose
// RS-485 link did not start counts as a run here: it sent nothing, but its journal went to flash,
// which holds loop() too, for as long as flash takes.
static void takeSampleDueAfterChargerRun() {
  if (gPowerState == POWER_STATE_CRITICAL_HIBERNATE || gConfig.monitorCount == 0) {
    return;
  }
  const unsigned long at = millis();
  if (at - gLastTelemetryMillis >= sampleIntervalMs()) {
    restartPulseCountsAfterChargerRun();
    gLastTelemetryMillis = at;
    sampleMonitors();
  }
}

// Call from every pass of loop(). `allowed` is false in a pass in which a poll talked to the
// charger, and while the run of a request would hold up a sample (chargerRunWouldHoldSample()).
// A firmware update that is being staged holds programming back too, hibernation does
// not: a run reads the battery first and refuses one below the new LVR, and a charger that
// waits for its restart after a run that was cut short should not wait any longer. Returns true
// when a run or a look had its turn (SolarManager::serviceChargerProgramming()): it talked to the
// charger, or, when the RS-485 link for a look did not start, to nobody. Either way it held
// loop(), and what came due meanwhile is done here before it returns.
//
// A request runs only once the config is in flash: the config that carried it may have come in
// this pass, and is saved at its end (persistConfigIfDirty()). A restart during the run, or a
// config that flash does not take, would leave the charger on values that the config this client
// starts with next does not ask for. So the config is saved first, and a request whose config
// flash does not take is refused (REFUSE_CONFIG_UNSAVED). A look that a run cut short left owed
// does not wait for the config: it writes nothing, and goes first anyway.
//
// The config is saved first too while a result is in RAM alone (Supervisor::resultOnlyInRam()),
// before that result goes out below (sendDueChargerProgramReport()). A request refused at once
// because flash did not take the journal (REFUSE_JOURNAL) is answered in RAM alone, and the
// config file is then where its answer is kept (gChargerAnsweredKept). Sent first, the answer
// could reach the server while flash had it in neither file, and a restart before the save at
// the end of this pass would take the request on again from the config the server sends again.
// When flash does not take the config either, the result still goes out: nothing can keep it.
static bool serviceChargerProgramming(unsigned long now, bool allowed) {
#if defined(POSIX_FILE_IO_AVAILABLE)
  takeKeptChargerDuty();
#endif
  const sunsaver::Supervisor &programming = gSolarManager.chargerProgramming();
  if (gConfigDirty && (programming.requestWaiting() || programming.resultOnlyInRam())) {
    persistConfigIfDirty();
    const uint32_t waitingId = programming.waitingRequestId();
    if (gConfigDirty &&
        gSolarManager.withdrawChargerProgram(sunsaver::REFUSE_CONFIG_UNSAVED | chargerProgramClientRefusals(),
                                             currentEpoch())) {
      char line[112];
      snprintf(line, sizeof(line), "Charger programming: request %lu refused: flash did not take the config that carried it",
               (unsigned long)waitingId);
      Serial.println(line);
      addSerialLog(line);
    }
  }
  const bool turn = gSolarManager.serviceChargerProgramming(
      currentEpoch(),
      allowed && !gDfuInProgress && !chargerRunWouldHoldSample() && !relayTimeRunsOutDuringChargerRun());
  if (turn) {
    // The run held loop() for as long as it took, and its hook (switchOffRelaysTimeUp()) runs
    // neither after its last request nor while its journal goes to flash. A look whose link did
    // not start sends no request and calls no hook at all: it held loop() for what its journal
    // took to go to flash. Before anything is reported, a relay whose time ran out goes off, and
    // what waits for checkRelayMomentaryTimeout() goes out too: the command that switches a
    // remote relay off and the alarm of a safety timeout. Not in hibernation, where loop() does
    // not call it either. Neither a run nor a look starts while a relay's time would run out in
    // the longest a run can hold loop() (relayTimeRunsOutDuringChargerRun()), so this finds no
    // output to switch off where the watchdog runs: it is for a client whose watchdog did not
    // start, where nothing limits a write to flash. A request does not take longer than the bus
    // says one may (sunsaver::modbusRequestLimitMs()): the RS-485 port cuts it short.
    switchOffRelaysTimeUp();
    if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
      checkRelayMomentaryTimeout(millis());
    }
    // A sample of the monitors that came due during the run is taken now, before what is left of
    // this pass: a firmware check, the daily report and the rest of the Notecard's work could
    // hold it up for some seconds more.
    takeSampleDueAfterChargerRun();
    // The charger may hold other settings now: check them again, and send that report at once.
    // That check does not start in this pass, on what the poll before the turn found: the
    // manager lets none start until the poll the turn asked for has run and found the charger
    // (SolarManager::startChargerCheck()). Started here, it would go on to read after a poll
    // that found no charger. A look whose link did not start reached no charger: the check
    // asked for then waits for a poll that answers, as every check does.
    requestChargerCheck();
    // Its result goes out in the next pass, which loop() begins without a sleep.
    return true;
  }
  sendDueChargerProgramReport(now);
  return turn;
}

// A result on the serial console, once, as it comes about: what describeProgramResult() gives
// the server's charger page.
static void printChargerProgramResult(uint32_t requestId, const sunsaver::ProgramResult &result) {
  JsonDocument doc;
  JsonObject out = doc.to<JsonObject>();
  sunsaver::describeProgramResult(result, out);
  if (doc.overflowed()) {
    Serial.print(F("Charger programming, request "));
    Serial.print((unsigned long)requestId);
    Serial.println(F(": not enough memory to print the result"));
    return;
  }
  char line[128];
  snprintf(line, sizeof(line), "Charger programming, request %lu: %s", (unsigned long)requestId,
           out["summary"].as<const char *>());
  Serial.println(line);
  addSerialLog(line);
  Serial.print(F("  "));
  Serial.println(out["text"].as<const char *>());
  if (out["restart"].is<const char *>()) {
    Serial.print(F("  Restart: "));
    Serial.println(out["restart"].as<const char *>());
  }
  if (out["battery"].is<const char *>()) {
    Serial.print(F("  Battery when it began: "));
    Serial.println(out["battery"].as<const char *>());
  }
  if (out["load"].is<const char *>()) {
    Serial.print(F("  "));
    Serial.println(out["load"].as<const char *>());
  }
  for (JsonVariantConst reason : out["reasons"].as<JsonArrayConst>()) {
    Serial.print(F("  - "));
    Serial.println(reason.as<const char *>());
  }
  for (JsonVariantConst note : out["notes"].as<JsonArrayConst>()) {
    Serial.print(F("  Note: "));
    Serial.println(note.as<const char *>());
  }
  for (JsonArrayConst row : out["registers"].as<JsonArrayConst>()) {
    // [name, label, before, wanted, how it went]
    Serial.print(F("    "));
    Serial.print(row[0].as<const char *>());
    Serial.print(F(": "));
    Serial.print(row[2].as<const char *>());
    Serial.print(F(" -> "));
    Serial.print(row[3].as<const char *>());
    Serial.print(F(", "));
    Serial.println(row[4].as<const char *>());
  }
  if (result.followUp) {
    Serial.println(F("  The charger gets another look once it answers, and the server another result."));
  }
}

// Counts the age of one result that waits without a time of its own (ChargerResultAge), from the
// supervisor's millis() of it: a new one starts at 0.
static void ageChargerProgramResult(ChargerResultAge &age, bool waits, uint32_t requestId, uint32_t at) {
  if (!waits) {
    age.counted = false;
    return;
  }
  if (!age.counted || age.requestId != requestId || age.at != at) {
    age.counted = true;
    age.requestId = requestId;
    age.at = at;
    age.seconds = 0;
    age.agedMillis = at;
  }
  const uint32_t seconds = ((uint32_t)millis() - age.agedMillis) / 1000u;
  age.seconds += seconds;
  age.agedMillis += seconds * 1000u;
}

// The age of both results that may wait, in every pass, before anything that makes one wait, so
// that no millis() difference comes near a turn of millis() (49.7 days). Taken once, after the
// device UID or the clock took that long, or after the other result went out first, it would date
// a result as hours old, and the server could keep an older result of the same request over it.
// A result with a time of its own needs none (sunsaver::Journal::reportEpoch).
static void ageChargerProgramResults() {
  const sunsaver::Supervisor &programming = gSolarManager.chargerProgramming();
  const sunsaver::Journal &journal = programming.journal();
  ageChargerProgramResult(gChargerResultAges[0], journal.reportDue && journal.reportEpoch == 0, journal.reportId,
                          programming.resultMillis());
  ageChargerProgramResult(gChargerResultAges[1], journal.lookDue && journal.lookEpoch == 0, 0,
                          programming.lookMillis());
}

// Hands the result that is due to the Notecard, and keeps it due until the Notecard has it:
// until then it is in the journal in flash too. A newer result takes the place of one that has
// not gone out yet, unless it answers an older request; a look for no request has a place of its
// own, and when both wait the one that came about first goes first (sunsaver::Supervisor).
static void sendDueChargerProgramReport(unsigned long now) {
  const sunsaver::Supervisor &programming = gSolarManager.chargerProgramming();
  ageChargerProgramResults();
  if (!programming.reportDue()) {
    return;
  }
  const uint32_t requestId = programming.reportRequestId();
  const uint32_t resultAt = programming.reportMillis();
  if (!gChargerProgramReportSeen || requestId != gChargerProgramReportId || resultAt != gChargerProgramReportAt) {
    gChargerProgramReportSeen = true;
    gChargerProgramReportId = requestId;
    gChargerProgramReportAt = resultAt;
    gChargerProgramReportEpoch = 0;
    gChargerProgramReportTried = false;
    printChargerProgramResult(requestId, programming.report());
    if (!deviceUidKnown()) {
      Serial.println(F("Charger programming: the result goes out once the Notecard has given this client its device UID"));
    }
  }
  // Under the device label the server takes no note, and under a kept UID that may be another
  // Notecard's it keeps the result for another client. Either way the result would count as taken
  // (see sendDueChargerReport()): it waits in the journal for the client's id.
  if (!deviceUidKnown()) {
    return;
  }
  // The server keeps the newest result of a request by its time, as it keeps charger reports
  // (see sendDueChargerReport()). The supervisor knows the time when the clock was set as the
  // result came about. Otherwise it is worked out once, when the clock has one: from the millis()
  // of the result, which for a result kept across a restart is the moment of that restart. It
  // goes out later than the last result of the same request did, whatever the clock did since,
  // and from then on it is the result's own (Supervisor::reportSending()): a restart that brings
  // the result back sends it with that time again, not with the time of the restart.
  if (gChargerProgramReportEpoch == 0) {
    uint32_t epoch = programming.reportEpoch();
    if (epoch == 0) {
      const double nowEpoch = currentEpoch();
      if (nowEpoch <= 0.0) {
        return;
      }
      const ChargerResultAge &age = gChargerResultAges[requestId == 0 ? 1 : 0];
      const double at =
          nowEpoch - (double)age.seconds - (double)(uint32_t)((uint32_t)millis() - age.agedMillis) / 1000.0;
      epoch = at >= 1.0 ? (uint32_t)at : 1u;
    }
    gChargerProgramReportEpoch = programming.sendEpoch(epoch);
  }
  if (gChargerProgramReportTried && (now - gChargerProgramReportTryMillis) < CHARGER_PROGRAM_REPORT_RETRY_MS) {
    return;
  }
  // The time goes into the journal before the result goes out: the Notecard may take it, and this
  // client restart before the journal says so, and a later result of the same request (a later
  // look) must go out later still. When flash does not take it, the result goes out all the
  // same, as it would without flash: it is all a person learns of the run, and may be the
  // refusal that says flash failed. A restart would lose that result anyway.
  if (!gSolarManager.chargerProgramReportSending(gChargerProgramReportEpoch) && !gChargerProgramReportTried) {
    Serial.println(F("Charger programming: flash did not take the time the result goes out with"));
  }

  // On the config-ack notefile, as the charger report: the server tells it by the "chg-" status.
  JsonDocument doc;
  JsonObject body = doc.to<JsonObject>();
  body["c"] = gDeviceUID;
  body["st"] = "chg-prog";
  body["req"] = requestId;
  body["epoch"] = gChargerProgramReportEpoch;  // whole seconds: ArduinoJson writes some doubles with 7 digits
  sunsaver::encodeProgramResult(programming.report(), body);
  // To the Notecard, and not into the note buffer: the journal keeps the result until the
  // Notecard has it, and the buffer drops its oldest records when it grows too large.
  if (!publishNoteToNotecard(CONFIG_ACK_OUTBOX_FILE, doc, true)) {  // a person waits for it at the charger page
    if (!gChargerProgramReportTried) {
      Serial.println(F("Charger programming: the Notecard did not take the result, which waits in the journal: trying again every 10 minutes"));
    }
    gChargerProgramReportTried = true;
    gChargerProgramReportTryMillis = now;
    return;
  }
  if (gChargerProgramReportTried) {
    Serial.println(F("Charger programming: the result that waited has gone out"));
  }
  gSolarManager.chargerProgramReportTaken(gChargerProgramReportEpoch);
}

// Append solar charger data to daily report (called from sendDailyReport)
static bool appendSolarDataToDaily(JsonDocument &doc) {
  // Fix R3 (v2.0.53): predicate on the CONFIG flag, not the OR'd isEnabled(). When the
  // operator has solar configured but ModbusRTUClient.begin() failed, we still want a
  // daily solar block (scInit:0) so the dashboard reflects "configured but library failed"
  // instead of going silent and looking identical to "user disabled solar".
  if (!gConfig.solarCharger.enabled || !gConfig.solarCharger.includeInDailyReport) {
    return false;
  }

  // R3: emit a degraded block when the library never came up.
  if (!gSolarManager.isInitialized()) {
    JsonObject solarFail = doc["solar"].to<JsonObject>();
    solarFail["commOk"] = 0;
    solarFail["scInit"] = 0;
    return true;
  }
  
  const SolarData &data = gSolarManager.getData();
  
  // When the Modbus link is down, surface a minimal failure status instead of silently
  // omitting the solar block -- otherwise an enabled-but-not-communicating MPPT looks
  // identical to a disabled one on the dashboard / event log.
  if (!data.communicationOk) {
    JsonObject solarFail = doc["solar"].to<JsonObject>();
    solarFail["commOk"] = 0;
    solarFail["scInit"] = 1;  // R3: distinguish library-init failure from runtime failure
    solarFail["errs"] = data.consecutiveErrors;
    // v2.0.45 taxonomy: surface WHY the link failed so a field scOk:0 can be classified
    // remotely (timeout = physical; illegal data address = register/slave; invalid CRC = noise),
    // and tell a transport failure apart from a CRC-valid-but-rejected read (scImpl).
    solarFail["merr"]  = gSolarManager.getModbusErrorCount();
    solarFail["maddr"] = gSolarManager.getLastModbusFailAddress();
    solarFail["mms"]   = gSolarManager.getLastModbusResponseMs();
    if (gSolarManager.wasLastReadImplausible()) solarFail["scImpl"] = 1;
    const char *lastErr = gSolarManager.getLastModbusError();
    if (lastErr && lastErr[0]) solarFail["merrTxt"] = lastErr;
    // R5 (v2.0.53): per-error-type buckets. Sums to merr in steady state. Lets the
    // dashboard separate "all timeouts" (wire/power) from "all illegal address" (register
    // map / firmware revision) from a mix. ~50 B daily-only overhead.
    solarFail["merrTo"]  = gSolarManager.getModbusErrTimeout();
    solarFail["merrCrc"] = gSolarManager.getModbusErrCrc();
    solarFail["merrIda"] = gSolarManager.getModbusErrIllegalAddr();
    solarFail["merrIfu"] = gSolarManager.getModbusErrIllegalFunc();
    solarFail["merrOth"] = gSolarManager.getModbusErrOther();
    // R2 (v2.0.53): has the link ever succeeded since boot? Lets the dashboard
    // distinguish "never worked since reboot" (likely wiring/baud/slave problem) from
    // "was working then degraded".
    solarFail["scOkEver"] = (data.firstReadMillis > 0) ? 1 : 0;
    return true;
  }
  
  JsonObject solar = doc["solar"].to<JsonObject>();
  solar["commOk"] = 1;
  solar["scInit"] = 1;
  // R5 (v2.0.53): per-error-type buckets also emitted on the healthy path so the daily
  // captures residual errors that recovered (e.g. 3 timeouts at sunrise that self-cleared).
  // Only emit non-zero buckets to keep the happy-path payload tight.
  uint32_t merrTotal = gSolarManager.getModbusErrorCount();
  if (merrTotal > 0) {
    solar["merr"] = merrTotal;
    uint32_t b;
    if ((b = gSolarManager.getModbusErrTimeout())     > 0) solar["merrTo"]  = b;
    if ((b = gSolarManager.getModbusErrCrc())         > 0) solar["merrCrc"] = b;
    if ((b = gSolarManager.getModbusErrIllegalAddr()) > 0) solar["merrIda"] = b;
    if ((b = gSolarManager.getModbusErrIllegalFunc()) > 0) solar["merrIfu"] = b;
    if ((b = gSolarManager.getModbusErrOther())       > 0) solar["merrOth"] = b;
  }
  
  // Current readings
  solar["bv"] = roundTo(data.batteryVoltage, 2);       // Battery voltage
  solar["av"] = roundTo(data.arrayVoltage, 2);         // Array voltage
  solar["ic"] = roundTo(data.chargeCurrent, 2);        // Charge current
  
  // Daily statistics (Task 1.2 & 2.1)
#ifdef SOLAR_ENABLE_UNVERIFIED_REGISTERS
  solar["bvMin"] = roundTo(data.batteryVoltageMinDaily, 2);
  solar["bvMax"] = roundTo(data.batteryVoltageMaxDaily, 2);
  if (data.ampHoursDaily > 0.0f) {
    solar["ah"] = roundTo(data.ampHoursDaily, 1);      // Amp-hours today (only if non-zero)
  }
  solar["ht"] = data.heatsinkTemp;  // Heatsink temp °C
#else
  // Software daily min/max (omitted if unseeded)
  if (data.batteryVoltageMinDaily > 0.1f) {
    solar["bvMin"] = roundTo(data.batteryVoltageMinDaily, 2);
  }
  if (data.batteryVoltageMaxDaily > 0.1f) {
    solar["bvMax"] = roundTo(data.batteryVoltageMaxDaily, 2);
  }
#endif

  // Omitted: healthy, battOk (derivable from bv thresholds); cs (charge state string)
  // commOk is implicit (if this data exists, comm is OK)
  
  // Include any active faults/alarms (only when present)
  if (data.hasFault) {
    solar["faults"] = gSolarManager.getFaultDescription();
  }
  if (data.hasAlarm) {
    solar["alarms"] = gSolarManager.getAlarmDescription();
  }
  
  return true;
}

// ============================================================================
// Battery Voltage Monitoring Functions
// Source-agnostic: reads voltage from getEffectiveBatteryVoltage() (SunSaver MPPT preferred,
// analog Vin divider as fallback). Notecard card.voltage is never used (Fix 11).
// ============================================================================

/**
 * Poll battery voltage from the active source (MPPT or Vin divider) and update BatteryData.
 * Returns true if a valid voltage was sampled, false otherwise.
 *
 * Fix 11: previously read Notecard card.voltage; on the Blues "Wireless for Opta" carrier
 * card.voltage is the regulated ~5V DC-DC rail (not the 12V battery) and so was unusable.
 * This function now reads getEffectiveBatteryVoltage(), which honors strict priority
 * MPPT > Vin divider (Fix 9). Trend statistics (weekly/monthly/SOC) that the Notecard used
 * to provide are not reconstructed in firmware; running min/max are tracked across this boot.
 */
static bool pollBatteryVoltage(BatteryData &data, const BatteryConfig &cfg) {
  float v = getEffectiveBatteryVoltage();
  const char *src = gEffectiveVoltageSource;

  if (v <= 0.0f || src == nullptr) {
    data.valid = false;
    return false;
  }

  data.voltage = v;

  // Repurposed: data.mode now holds the source identifier ("mppt" | "vin-divider"), not the
  // Notecard's voltage-mode classification. Used by checkBatteryAlerts() to defer to
  // solarCharger's own alert pipeline when MPPT is the active source.
  strlcpy(data.mode, src, sizeof(data.mode));

  // Notecard-specific fields are not applicable to MPPT/Vin sources
  data.usbPowered = false;
  data.uptimeMinutes = (uint32_t)(millis() / 60000UL);

  // Running min/max across this boot. voltageMin starts at 0 (memset) which would otherwise
  // permanently win the min comparison — seed it on first valid sample.
  if (data.voltageMin <= 0.0f || data.voltage < data.voltageMin) {
    data.voltageMin = data.voltage;
  }
  if (data.voltage > data.voltageMax) {
    data.voltageMax = data.voltage;
  }
  // No firmware-side trend tracking yet — leave dailyChange/weeklyChange/monthlyChange at 0,
  // which the alarm/daily emitters already skip via `if (... != 0.0f)` gates.

  data.isHealthy = (data.voltage >= cfg.normalVoltage && data.voltage <= cfg.highVoltage);
  data.isCharging = false;
  data.isDeclining = false;
  data.valid = true;
  data.lastReadMillis = millis();

  // Log voltage reading
  Serial.print(F("Battery: "));
  Serial.print(data.voltage, 2);
  Serial.print(F("V ["));
  Serial.print(src);
  Serial.print(F("] ("));
  Serial.print(getBatteryStateDescription(data.voltage, &cfg));
  Serial.println(F(")"));

  return true;
}

/**
 * Check battery data against thresholds and trigger alerts if needed.
 *
 * Fix 11: when the active source is "mppt", suppress alerting from this pipeline because
 * gSolarManager already publishes its own low/critical/high alerts via
 * solarCharger.alertOnLowBattery (avoids double-alerting on the same MPPT reading). When the
 * active source is "vin-divider" (or anything else), this pipeline owns the alerts.
 */
static void checkBatteryAlerts(const BatteryData &data, const BatteryConfig &cfg) {
  if (!data.valid) return;

  // Fix 11: defer to solarCharger when MPPT is the active source.
  if (data.mode[0] != '\0' && strcmp(data.mode, "mppt") == 0) {
    return;
  }
  
  unsigned long now = millis();
  BatteryAlertType alert = BATTERY_ALERT_NONE;
  
  // Check voltage thresholds (most critical first)
  if (data.voltage <= cfg.criticalVoltage) {
    if (cfg.alertOnCritical) {
      alert = BATTERY_ALERT_CRITICAL;
    }
  } else if (data.voltage <= cfg.lowVoltage) {
    if (cfg.alertOnLow) {
      alert = BATTERY_ALERT_LOW;
    }
  } else if (data.voltage >= cfg.highVoltage) {
    // High voltage (overcharge) alert
    alert = BATTERY_ALERT_HIGH;
  } else if (data.isDeclining && cfg.alertOnDeclining) {
    // Significant declining trend
    alert = BATTERY_ALERT_DECLINING;
  } else if (data.voltage >= cfg.normalVoltage && gLastBatteryAlert != BATTERY_ALERT_NONE) {
    // Battery recovered to normal
    if (cfg.alertOnRecovery) {
      alert = BATTERY_ALERT_RECOVERED;
    }
  }
  
  // Send alert if needed (with rate limiting)
  if (alert != BATTERY_ALERT_NONE) {
    bool shouldSend = false;
    
    // Always send critical alerts immediately
    if (alert == BATTERY_ALERT_CRITICAL) {
      shouldSend = true;
    }
    // For other alerts, check rate limiting
    else if (alert != gLastBatteryAlert || 
             now - gLastBatteryAlarmMillis >= BATTERY_ALARM_MIN_INTERVAL_MS) {
      shouldSend = true;
    }
    
    if (shouldSend) {
      // SMS-1 fix: no gNotecardAvailable gate — sendBatteryAlarm buffers via publishNote.
      sendBatteryAlarm(alert, data.voltage);
      gLastBatteryAlert = alert;
      gLastBatteryAlarmMillis = now;
      gLastBatteryAlertVoltage = data.voltage;
    }
  } else if (gLastBatteryAlert != BATTERY_ALERT_NONE && data.voltage >= cfg.normalVoltage) {
    // Clear alert state when voltage returns to normal
    gLastBatteryAlert = BATTERY_ALERT_NONE;
  }
}

/**
 * Send battery voltage alert to server.
 */
static void sendBatteryAlarm(BatteryAlertType alertType, float voltage) {
  const char *alertDesc;
  switch (alertType) {
    case BATTERY_ALERT_LOW:       alertDesc = "Battery voltage low"; break;
    case BATTERY_ALERT_CRITICAL:  alertDesc = "Battery voltage CRITICAL"; break;
    case BATTERY_ALERT_HIGH:      alertDesc = "Battery overvoltage"; break;
    case BATTERY_ALERT_DECLINING: alertDesc = "Battery voltage declining"; break;
    case BATTERY_ALERT_RECOVERED: alertDesc = "Battery voltage recovered"; break;
    default:                      alertDesc = "Battery alert"; break;
  }
  
  Serial.print(F("Battery alert: "));
  Serial.print(alertDesc);
  Serial.print(F(" ("));
  Serial.print(voltage, 2);
  Serial.println(F("V)"));
  
  char logMsg[128];
  snprintf(logMsg, sizeof(logMsg), "Battery: %s (%.2fV)", alertDesc, voltage);
  addSerialLog(logMsg);

  // SMS-1 fix: no gNotecardAvailable gate — publishNote buffers to flash when the card is down.

  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["y"] = "battery";
  doc["t"] = noteEpochMinute(currentEpoch());
  
  // Alert type ("desc" and "state" omitted — derivable from alert + voltage on server)
  switch (alertType) {
    case BATTERY_ALERT_LOW:       doc["alert"] = "low"; break;
    case BATTERY_ALERT_CRITICAL:  doc["alert"] = "critical"; break;
    case BATTERY_ALERT_HIGH:      doc["alert"] = "high"; break;
    case BATTERY_ALERT_DECLINING: doc["alert"] = "declining"; break;
    case BATTERY_ALERT_RECOVERED: doc["alert"] = "recovered"; break;
    default:                      doc["alert"] = "unknown"; break;
  }
  
  // Voltage only — server can derive state description and SOC
  doc["v"] = roundTo(voltage, 2);
  
  // Include weekly trend only if meaningful
  if (gBatteryData.valid && gBatteryData.weeklyChange != 0.0f) {
    doc["weekly"] = roundTo(gBatteryData.weeklyChange, 2);
  }
  
  // SMS escalation for critical alerts only
  if (alertType == BATTERY_ALERT_CRITICAL) {
    doc["se"] = true;
  }
  
  publishNote(ALARM_FILE, doc, true);
  Serial.println(F("Battery alarm sent to server"));
}

/**
 * Append battery voltage data to daily report.
 */
static bool appendBatteryDataToDaily(JsonDocument &doc) {
  if (!gConfig.batteryMonitor.enabled || !gConfig.batteryMonitor.includeInDailyReport) {
    return false;
  }
  
  if (!gBatteryData.valid) {
    // Try to get fresh data
    pollBatteryVoltage(gBatteryData, gConfig.batteryMonitor);
  }
  
  if (!gBatteryData.valid) {
    return false;
  }
  
  JsonObject battery = doc["battery"].to<JsonObject>();
  
  // Current voltage (state/healthy derivable from voltage + config thresholds on server)
  battery["v"] = roundTo(gBatteryData.voltage, 2);

  // Fix 11: tag the active source ("mppt" | "vin-divider") so the server can distinguish
  // batteryMonitor readings from the legacy Notecard card.voltage readings in historical data.
  if (gBatteryData.mode[0] != '\0') {
    battery["src"] = (const char *)gBatteryData.mode;
  }
  
  // Stats over analysis period
  if (gBatteryData.voltageMin > 0.0f) {
    battery["vMin"] = roundTo(gBatteryData.voltageMin, 2);
    battery["vMax"] = roundTo(gBatteryData.voltageMax, 2);
    // vAvg omitted — derivable from vMin/vMax approximation on server
  }
  
  // Trend data (only include non-zero trends)
  if (gBatteryData.weeklyChange != 0.0f) {
    battery["weekly"] = roundTo(gBatteryData.weeklyChange, 2);
  }
  
  // Omitted: state (string), healthy (bool), daily/monthly trends, soc, uptime
  // Server derives these from voltage + configured thresholds
  
  return true;
}

// ============================================================================
// Power Conservation State Machine
// Progressive duty-cycle reduction with hysteresis-based recovery.
// Driven by getEffectiveBatteryVoltage() (SunSaver MPPT > Vin divider; Fix 9/11) — the
// Notecard card.voltage rail is never considered.
// ============================================================================

/**
 * Get human-readable description of a power state.
 */
static const char* getPowerStateDescription(PowerState state) {
  switch (state) {
    case POWER_STATE_NORMAL:             return "NORMAL";
    case POWER_STATE_ECO:                return "ECO";
    case POWER_STATE_LOW_POWER:          return "LOW_POWER";
    case POWER_STATE_CRITICAL_HIBERNATE: return "CRITICAL_HIBERNATE";
    default:                             return "UNKNOWN";
  }
}

/**
 * Get the loop sleep duration (ms) for a given power state.
 */
static unsigned long getPowerStateSleepMs(PowerState state) {
  switch (state) {
    case POWER_STATE_ECO:                return POWER_ECO_SLEEP_MS;
    case POWER_STATE_LOW_POWER:          return POWER_LOW_SLEEP_MS;
    case POWER_STATE_CRITICAL_HIBERNATE: return POWER_CRITICAL_SLEEP_MS;
    case POWER_STATE_NORMAL:
    default:                             return POWER_NORMAL_SLEEP_MS;
  }
}

/**
 * Send a server notification when the power state changes.
 * Logs the transition so the server has a clear record of hibernation
 * entry and exit times. Sends a "returning to normal" message on recovery.
 */
static void sendPowerStateChange(PowerState oldState, PowerState newState, float voltage) {
  const char *oldDesc = getPowerStateDescription(oldState);
  const char *newDesc = getPowerStateDescription(newState);
  
  // Determine if this is an improvement (recovering) or degradation
  bool recovering = (newState < oldState);
  
  // Build alert description
  char alertDesc[96];
  if (recovering) {
    snprintf(alertDesc, sizeof(alertDesc), "Power recovered: %s -> %s (%.2fV)", oldDesc, newDesc, voltage);
  } else {
    snprintf(alertDesc, sizeof(alertDesc), "Power reduced: %s -> %s (%.2fV)", oldDesc, newDesc, voltage);
  }
  
  Serial.print(F("Power state change: "));
  Serial.println(alertDesc);
  addSerialLog(alertDesc);

  // SMS-1 fix: no gNotecardAvailable gate — publishNote buffers to flash when the card is
  // down, so hibernation entry/exit alarms survive a Notecard outage.

  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["y"] = "power";
  doc["t"] = noteEpochMinute(currentEpoch());
  
  // State transition (compact: "from"/"to" encode direction, no need for "recovering" or "desc")
  doc["from"] = oldDesc;
  doc["to"] = newDesc;
  doc["v"] = roundTo(voltage, 2);
  
  // Duration in previous state (seconds) — only if meaningful
  if (gPowerStateChangeMillis > 0) {
    doc["dur"] = (millis() - gPowerStateChangeMillis) / 1000UL;
  }
  
  // SMS escalation for critical hibernation entry only
  if (newState == POWER_STATE_CRITICAL_HIBERNATE && !recovering) {
    doc["se"] = true;
  }
  
  publishNote(ALARM_FILE, doc, true);
  Serial.println(F("Power state change sent to server"));
}

// ============================================================================
// Solar-Only (No Battery) Mode Implementation
// ============================================================================

/**
 * Load persisted solar-only state from flash.
 * Restores last report epoch and boot count across power cycles.
 */
static void loadSolarStateFromFlash() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) return;
    FILE *file = fopen(SOLAR_STATE_FILE, "r");
    if (!file) {
      Serial.println(F("No solar state file found - first boot"));
      return;
    }
    char buf[256];
    size_t len = fread(buf, 1, sizeof(buf) - 1, file);
    fclose(file);
    buf[len] = '\0';
    
    JsonDocument doc;
    if (deserializeJson(doc, buf) == DeserializationError::Ok) {
      gSolarOnlyLastReportEpoch = doc["lastReportEpoch"].is<double>() ? doc["lastReportEpoch"].as<double>() : 0.0;
      gSolarOnlyBootCount = doc["bootCount"].is<unsigned long>() ? doc["bootCount"].as<unsigned long>() : 0;
      gSolarOnlyBatteryFailed = doc["batteryFailed"].is<bool>() ? doc["batteryFailed"].as<bool>() : false;
      gSolarOnlySunsetActive = doc["sunsetActive"].is<bool>() ? doc["sunsetActive"].as<bool>() : false;
      Serial.println(F("Solar state loaded from flash"));
    }
  #else
    // STM32 LittleFS path
    if (!LittleFS.exists(SOLAR_STATE_FILE)) {
      Serial.println(F("No solar state file found - first boot"));
      return;
    }
    File file = LittleFS.open(SOLAR_STATE_FILE, "r");
    if (!file) {
      Serial.println(F("No solar state file found - first boot"));
      return;
    }
    char buf[256];
    size_t len = file.readBytes(buf, sizeof(buf) - 1);
    file.close();
    buf[len] = '\0';
    
    JsonDocument doc;
    if (deserializeJson(doc, buf) == DeserializationError::Ok) {
      gSolarOnlyLastReportEpoch = doc["lastReportEpoch"].is<double>() ? doc["lastReportEpoch"].as<double>() : 0.0;
      gSolarOnlyBootCount = doc["bootCount"].is<unsigned long>() ? doc["bootCount"].as<unsigned long>() : 0;
      gSolarOnlyBatteryFailed = doc["batteryFailed"].is<bool>() ? doc["batteryFailed"].as<bool>() : false;
      gSolarOnlySunsetActive = doc["sunsetActive"].is<bool>() ? doc["sunsetActive"].as<bool>() : false;
      Serial.println(F("Solar state loaded from flash (LittleFS)"));
    }
  #endif
#endif
}

/**
 * Save solar-only state to flash for persistence across power cycles.
 */
static void saveSolarStateToFlash() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) return;
    JsonDocument doc;
    doc["lastReportEpoch"] = gSolarOnlyLastReportEpoch;
    doc["bootCount"] = gSolarOnlyBootCount;
    doc["batteryFailed"] = gSolarOnlyBatteryFailed;
    doc["sunsetActive"] = gSolarOnlySunsetActive;
    
    char buf[256];
    size_t len = serializeJson(doc, buf, sizeof(buf));
    
    // Use atomic write to prevent corruption on power loss/brownout
    if (!tankalarm_posix_write_file_atomic(SOLAR_STATE_FILE, buf, len)) {
      Serial.println(F("Warning: Failed to save solar state"));
    }
  #else
    // STM32 LittleFS path
    JsonDocument doc;
    doc["lastReportEpoch"] = gSolarOnlyLastReportEpoch;
    doc["bootCount"] = gSolarOnlyBootCount;
    doc["batteryFailed"] = gSolarOnlyBatteryFailed;
    doc["sunsetActive"] = gSolarOnlySunsetActive;
    
    char buf[256];
    size_t len = serializeJson(doc, buf, sizeof(buf));
    
    if (!tankalarm_littlefs_write_file_atomic(SOLAR_STATE_FILE,
            (const uint8_t *)buf, len)) {
      Serial.println(F("Warning: Failed to save solar state (LittleFS)"));
    }
  #endif
#endif
}

/**
 * Detect whether the firmware was just installed (version changed since the last boot).
 *
 * Compares the running FIRMWARE_BUILD_SEQ against a small marker file persisted on the app
 * data partition. On a mismatch (a fresh OTA or USB flash, or the very first boot of this
 * firmware) it sets gFirmwareJustUpdated and records the new sequence so the check fires
 * only once per update. setup() uses the flag to force an immediate confirmation telemetry
 * sync, so an operator can verify two-way communication right after an update instead of
 * waiting for the next periodic/daily sync window (up to 6 h on solar clients).
 */
static void checkFirmwareUpdateMarker() {
#ifdef FILESYSTEM_AVAILABLE
  uint16_t storedSeq = 0;
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) return;
    FILE *file = fopen(FIRMWARE_MARKER_FILE, "r");
    if (file) {
      char buf[96];
      size_t len = fread(buf, 1, sizeof(buf) - 1, file);
      fclose(file);
      buf[len] = '\0';
      JsonDocument doc;
      if (deserializeJson(doc, buf) == DeserializationError::Ok) {
        storedSeq = doc["seq"].is<uint16_t>() ? doc["seq"].as<uint16_t>() : 0;
      }
    }
  #else
    if (LittleFS.exists(FIRMWARE_MARKER_FILE)) {
      File file = LittleFS.open(FIRMWARE_MARKER_FILE, "r");
      if (file) {
        char buf[96];
        size_t len = file.readBytes(buf, sizeof(buf) - 1);
        file.close();
        buf[len] = '\0';
        JsonDocument doc;
        if (deserializeJson(doc, buf) == DeserializationError::Ok) {
          storedSeq = doc["seq"].is<uint16_t>() ? doc["seq"].as<uint16_t>() : 0;
        }
      }
    }
  #endif

  if (storedSeq == (uint16_t)FIRMWARE_BUILD_SEQ) {
    return;  // Same firmware as the last boot — no confirmation needed.
  }

  gFirmwareJustUpdated = true;
  Serial.print(F("Firmware change detected (stored seq "));
  Serial.print(storedSeq);
  Serial.print(F(" -> running seq "));
  Serial.print(FIRMWARE_BUILD_SEQ);
  Serial.println(F("); will send immediate confirmation telemetry"));

  // Record the running build sequence so this only fires once per update.
  JsonDocument out;
  out["seq"] = (uint16_t)FIRMWARE_BUILD_SEQ;
  out["v"] = FIRMWARE_VERSION;
  char obuf[96];
  size_t olen = serializeJson(out, obuf, sizeof(obuf));
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!tankalarm_posix_write_file_atomic(FIRMWARE_MARKER_FILE, obuf, olen)) {
      Serial.println(F("Warning: failed to write firmware marker"));
    }
  #else
    if (!tankalarm_littlefs_write_file_atomic(FIRMWARE_MARKER_FILE,
            (const uint8_t *)obuf, olen)) {
      Serial.println(F("Warning: failed to write firmware marker (LittleFS)"));
    }
  #endif
#endif
}

/**
 * Perform startup debounce for solar-only mode.
 * Blocks in setup() until power is deemed stable enough to operate.
 *
 * With Vin divider: waits until Vin >= startupDebounceVoltage for startupDebounceSec continuously.
 *   Safety timeout: aborts after STARTUP_DEBOUNCE_MAX_WAIT_MS (default 5 minutes) if voltage
 *   never stabilizes, to prevent infinite blocking on brownout/bad-wiring conditions.
 * Without Vin divider: waits startupWarmupSec as a fixed timer.
 */
// Maximum time to wait for voltage-based startup debounce before giving up (5 minutes)
#ifndef STARTUP_DEBOUNCE_MAX_WAIT_MS
#define STARTUP_DEBOUNCE_MAX_WAIT_MS (5UL * 60UL * 1000UL)
#endif

static void performStartupDebounce() {
  Serial.println(F("Solar-only: startup debounce..."));
  
  if (gConfig.vinMonitor.enabled) {
    // Voltage-based debounce: wait for stable voltage above threshold
    float debounceV = gConfig.solarOnlyConfig.startupDebounceVoltage;
    uint16_t debounceSec = gConfig.solarOnlyConfig.startupDebounceSec;
    unsigned long debounceMs = (unsigned long)debounceSec * 1000UL;
    unsigned long stableStart = 0;
    bool stable = false;
    unsigned long debounceLoopStart = millis();
    
    Serial.print(F("  Waiting for Vin >= "));
    Serial.print(debounceV, 1);
    Serial.print(F("V for "));
    Serial.print(debounceSec);
    Serial.print(F("s (max wait: "));
    Serial.print(STARTUP_DEBOUNCE_MAX_WAIT_MS / 60000UL);
    Serial.println(F(" min)"));
    
    while (!stable) {
      // Safety timeout: prevent infinite blocking if voltage never stabilizes
      if (millis() - debounceLoopStart >= STARTUP_DEBOUNCE_MAX_WAIT_MS) {
        Serial.print(F("  WARNING: Startup debounce timeout after "));
        Serial.print(STARTUP_DEBOUNCE_MAX_WAIT_MS / 60000UL);
        Serial.print(F(" min (Vin="));
        Serial.print(gVinVoltage, 2);
        Serial.println(F("V) — proceeding with degraded power"));
        addSerialLog("Startup debounce timeout - proceeding anyway");
        break;
      }
      
      gVinVoltage = readVinDividerVoltage();
      
      if (gVinVoltage >= debounceV) {
        if (stableStart == 0) {
          stableStart = millis();
        } else if (millis() - stableStart >= debounceMs) {
          stable = true;
        }
      } else {
        stableStart = 0;  // Reset — voltage dropped
      }
      
      if (!stable) {
        safeSleep(2000);
      }
    }
    
    if (stable) {
      Serial.print(F("  Stable at "));
      Serial.print(gVinVoltage, 2);
      Serial.println(F("V"));
    }
    gSolarOnlyStartupComplete = true;
    
    // Check if voltage is high enough for sensors
    gSolarOnlySensorsReady = (gVinVoltage >= gConfig.solarOnlyConfig.sensorGateVoltage);
  } else {
    // Timer-based warmup: wait fixed duration without voltage feedback
    uint16_t warmupSec = gConfig.solarOnlyConfig.startupWarmupSec;
    Serial.print(F("  Timer warmup: "));
    Serial.print(warmupSec);
    Serial.println(F("s"));
    
    unsigned long warmupMs = (unsigned long)warmupSec * 1000UL;
    unsigned long warmupStart = millis();
    
    while (millis() - warmupStart < warmupMs) {
      safeSleep(2000);
    }
    
    Serial.println(F("  Warmup complete"));
    gSolarOnlyStartupComplete = true;
    gSolarOnlySensorsReady = true;  // Assume OK without voltage info
  }
  
  addSerialLog("Solar-only startup debounce complete");
}

/**
 * Check if the sensor voltage gate is open (sufficient power for sensors).
 * With Vin divider: checks Vin against sensorGateVoltage.
 * Without Vin divider: returns true after startup debounce is complete.
 */
static bool isSensorVoltageGateOpen() {
  if (!isSolarOnlyActive()) return true;
  if (!gSolarOnlyStartupComplete) return false;
  
  if (gConfig.vinMonitor.enabled && gVinVoltage > 0.5f) {
    bool gateOpen = (gVinVoltage >= gConfig.solarOnlyConfig.sensorGateVoltage);
    if (gateOpen != gSolarOnlySensorsReady) {
      gSolarOnlySensorsReady = gateOpen;
      if (gateOpen) {
        Serial.println(F("Solar-only: sensors ready (voltage gate open)"));
      } else {
        Serial.println(F("Solar-only: sensors gated (voltage too low)"));
      }
    }
    return gateOpen;
  }
  
  // Without Vin divider, assume sensors are ready after warmup
  return gSolarOnlySensorsReady;
}

/**
 * Sunset protocol: detect declining voltage and save state before power loss.
 * Called every loop iteration when solar-only mode is active.
 *
 * With Vin divider: detects voltage dropping below sunsetVoltage with declining trend.
 * Without Vin divider: no sunset detection possible (relies on graceful power loss handling).
 */
static void checkSolarOnlySunsetProtocol(unsigned long now) {
  // Only works with Vin divider — without it, we can't detect sunset
  if (!gConfig.vinMonitor.enabled || gVinVoltage <= 0.5f) return;
  
  float sunsetV = gConfig.solarOnlyConfig.sunsetVoltage;
  uint16_t confirmSec = gConfig.solarOnlyConfig.sunsetConfirmSec;
  
  if (gVinVoltage < sunsetV && gVinVoltage <= gSolarOnlyLastVin) {
    // Voltage is below sunset threshold AND declining
    if (!gSolarOnlySunsetActive) {
      gSolarOnlySunsetActive = true;
      gSolarOnlySunsetStart = now;
      saveSolarStateToFlash();  // Persist sunset-active flag for reboot recovery
      Serial.print(F("Solar-only: sunset protocol started (Vin="));
      Serial.print(gVinVoltage, 2);
      Serial.println(F("V)"));
    } else if (now - gSolarOnlySunsetStart >= (unsigned long)confirmSec * 1000UL) {
      // Confirmed declining — save state and prepare for shutdown
      if (!gSolarOnlyStateSaved) {
        gSolarOnlyStateSaved = true;
        Serial.println(F("Solar-only: sunset confirmed — saving state"));
        addSerialLog("Sunset protocol: saving state");
        
        // Save state to flash
        saveSolarStateToFlash();
        
        // Flush any pending telemetry — verify sync accepted before shutdown
        if (gNotecardAvailable) {
          J *req = notecard.newRequest("hub.sync");
          if (req) {
            J *syncRsp = notecard.requestAndResponse(req);
            if (syncRsp) {
              const char *syncErr = JGetString(syncRsp, "err");
              if (syncErr && syncErr[0] != '\0') {
                Serial.print(F("  WARNING: hub.sync failed: "));
                Serial.println(syncErr);
              } else {
                Serial.println(F("  Flushed pending data"));
              }
              notecard.deleteResponse(syncRsp);
            } else {
              Serial.println(F("  WARNING: hub.sync no response"));
            }
          }
        }
        
        // Send a sunset notification to the server (SMS-1 fix: unconditional —
        // publishNote buffers to flash if the Notecard is down)
        {
          JsonDocument doc;
          doc["c"] = gDeviceUID;
          doc["s"] = gConfig.siteName;
          doc["y"] = "solar_sunset";
          doc["t"] = noteEpochMinute(currentEpoch());
          doc["v"] = roundTo(gVinVoltage, 2);
          doc["bootCount"] = gSolarOnlyBootCount;
          doc["uptime"] = millis() / 1000UL;
          publishNote(ALARM_FILE, doc, true);
        }
      }
    }
  } else if (gVinVoltage >= sunsetV) {
    // Voltage recovered above sunset threshold — cancel protocol
    if (gSolarOnlySunsetActive) {
      gSolarOnlySunsetActive = false;
      gSolarOnlyStateSaved = false;
      gSolarOnlySunsetStart = 0;
      Serial.println(F("Solar-only: sunset protocol cancelled (voltage recovered)"));
    }
  }
  
  gSolarOnlyLastVin = gVinVoltage;
}

/**
 * Determine the best available battery voltage from all monitoring sources.
 * Uses STRICT PRIORITY (Fix 9): the highest-priority source that has valid recent data
 * wins; lower-priority sources are NEVER allowed to override it, even if they read lower.
 * The previous "lower of" logic let a noisy ADC divider drag a clean MPPT reading down
 * and trip a bogus CRITICAL_HIBERNATE. Records the winning source in
 * gEffectiveVoltageSource (Fix 7) so telemetry/daily can tag it.
 *
 * Sources (in strict priority order):
 *   1. SunSaver MPPT via Modbus RS-485 (most accurate, digital charge-controller reading)
 *   2. Analog Vin voltage divider (direct ADC of battery via resistor divider, less accurate)
 *
 * NOTE (Fix 9 update): the Notecard card.voltage is NEVER used as a battery source on ANY
 * platform. On the Blues "Wireless for Opta" carrier the Notecard V+ is the regulated ~5V
 * DC-DC rail and physically cannot read the 12V battery (would misreport and trip a bogus
 * CRITICAL_HIBERNATE). Even on hypothetical hardware where the Notecard V+ would be the
 * battery, the SunSaver MPPT and the analog Vin divider are the only sanctioned battery
 * sources — the Notecard path is deliberately removed from this function so no future
 * configuration or wiring change can resurrect it as a power-state input.
 */
static float getEffectiveBatteryVoltage() {
  float voltage = 0.0f;
  bool hasVoltage = false;
  const char *source = nullptr;
  
  // Source 1 (HIGHEST PRIORITY): SunSaver MPPT via Modbus RS-485.
  // The MPPT is an industrial digital charge controller that measures the battery terminal
  // directly and reports over RS-485. It is the most accurate source available, so when it is
  // present and healthy NOTHING is allowed to override it (Fix 9). The previous "use the
  // lower of" logic let a noisy/uncalibrated Vin divider drag a clean 12.3V MPPT reading
  // down to e.g. 11.9V and trip a bogus CRITICAL_HIBERNATE.
  if (gSolarManager.isEnabled() && gSolarManager.isCommunicationOk()) {
    const SolarData &solar = gSolarManager.getData();
    if (solar.batteryVoltage > 0.1f) {
      voltage = solar.batteryVoltage;
      hasVoltage = true;
      source = "mppt";
    }
  }
  
  // Source 2 (FALLBACK): analog Vin voltage divider.
  // Only consulted when MPPT did not provide a valid reading. ADC dividers are subject to
  // component tolerance, supply noise, and temperature drift, so they are a fallback — never
  // an override (Fix 9).
  if (!hasVoltage && gConfig.vinMonitor.enabled && gVinVoltage > 0.5f) {
    voltage = gVinVoltage;
    hasVoltage = true;
    source = "vin-divider";
  }
  
  // Notecard card.voltage is intentionally NOT considered here on any platform (Fix 9
  // update). The Notecard battery monitor (pollBatteryVoltage / gBatteryData) now sources
  // from this same function via Fix 11, so all voltage paths agree on which physical sensor
  // is the truth — there is no longer a separate Notecard-derived reading anywhere.
  
  gEffectiveVoltageSource = hasVoltage ? source : nullptr;
  return hasVoltage ? voltage : 0.0f;
}

/**
 * Evaluate battery voltage and update the power conservation state.
 * Uses hysteresis thresholds to prevent rapid oscillation:
 *   - Enter a worse state at the ENTER threshold (falling voltage)
 *   - Exit back to a better state at the EXIT threshold (rising voltage, higher than enter)
 * Requires POWER_STATE_DEBOUNCE_COUNT consecutive readings at the new state before transitioning.
 *
 * Called once per loop iteration, after battery/solar polling.
 */
static void updatePowerState() {
  float voltage = getEffectiveBatteryVoltage();
  
  // If no battery monitoring is active, stay in NORMAL
  if (voltage <= 0.0f) {
    gPowerState = POWER_STATE_NORMAL;
    return;
  }
  
  gEffectiveBatteryVoltage = voltage;
  
  // Use remote-tunable thresholds if configured, otherwise compile-time defaults
  const float ecoEnter      = (gConfig.powerEcoEnterV > 0.0f) ? gConfig.powerEcoEnterV : POWER_ECO_ENTER_VOLTAGE;
  const float lowEnter      = (gConfig.powerLowEnterV > 0.0f) ? gConfig.powerLowEnterV : POWER_LOW_ENTER_VOLTAGE;
  const float criticalEnter = (gConfig.powerCriticalEnterV > 0.0f) ? gConfig.powerCriticalEnterV : POWER_CRITICAL_ENTER_VOLTAGE;
  const float ecoExit       = (gConfig.powerEcoExitV > 0.0f) ? gConfig.powerEcoExitV : POWER_ECO_EXIT_VOLTAGE;
  const float lowExit       = (gConfig.powerLowExitV > 0.0f) ? gConfig.powerLowExitV : POWER_LOW_EXIT_VOLTAGE;
  const float criticalExit  = (gConfig.powerCriticalExitV > 0.0f) ? gConfig.powerCriticalExitV : POWER_CRITICAL_EXIT_VOLTAGE;
  
  // Determine the proposed state based on current voltage and hysteresis direction
  PowerState proposed;
  
  if (gPowerState == POWER_STATE_NORMAL) {
    // Currently NORMAL — check if we should degrade
    if (voltage < criticalEnter) {
      proposed = POWER_STATE_CRITICAL_HIBERNATE;
    } else if (voltage < lowEnter) {
      proposed = POWER_STATE_LOW_POWER;
    } else if (voltage < ecoEnter) {
      proposed = POWER_STATE_ECO;
    } else {
      proposed = POWER_STATE_NORMAL;
    }
  } else if (gPowerState == POWER_STATE_ECO) {
    // Currently ECO — can degrade further or recover
    if (voltage < criticalEnter) {
      proposed = POWER_STATE_CRITICAL_HIBERNATE;
    } else if (voltage < lowEnter) {
      proposed = POWER_STATE_LOW_POWER;
    } else if (voltage >= ecoExit) {
      proposed = POWER_STATE_NORMAL;  // Recovered
    } else {
      proposed = POWER_STATE_ECO;     // Stay in ECO
    }
  } else if (gPowerState == POWER_STATE_LOW_POWER) {
    // Currently LOW_POWER — can degrade to CRITICAL or recover
    if (voltage < criticalEnter) {
      proposed = POWER_STATE_CRITICAL_HIBERNATE;
    } else if (voltage >= lowExit) {
      proposed = POWER_STATE_ECO;     // Step up one level (not straight to NORMAL)
    } else {
      proposed = POWER_STATE_LOW_POWER;
    }
  } else {
    // Currently CRITICAL_HIBERNATE — only recover if voltage is high enough
    if (voltage >= criticalExit) {
      proposed = POWER_STATE_LOW_POWER;  // Step up one level at a time
    } else {
      proposed = POWER_STATE_CRITICAL_HIBERNATE;
    }
  }
  
  // Debounce: require consecutive readings at the proposed new state
  if (proposed != gPowerState) {
    gPowerStateDebounce++;
    if (gPowerStateDebounce >= POWER_STATE_DEBOUNCE_COUNT) {
      // State transition confirmed
      PowerState oldState = gPowerState;
      gPowerState = proposed;
      gPowerStateDebounce = 0;
      bool powerChangeSent = false;
      
      // Handle relay safety on entering CRITICAL
      if (gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
        sendPowerStateChange(oldState, gPowerState, voltage);
        powerChangeSent = true;
        // De-energize all relays to eliminate coil current draw (~100mA each)
        for (uint8_t i = 0; i < MAX_RELAYS; i++) {
          setRelayState(i, false);
        }
        Serial.println(F("CRITICAL HIBERNATE: All relays de-energized for battery protection"));
        addSerialLog("Relays off - critical battery");
      }
      
      // BugFix 04022026 (MED-15): Restore relay state when recovering FROM critical hibernate.
      // Relays forced OFF during hibernate should be reactivated if the alarm condition
      // that triggered them (UNTIL_CLEAR / MANUAL_RESET) is still latched.
      if (oldState == POWER_STATE_CRITICAL_HIBERNATE && gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
        for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
          const MonitorConfig &cfg = gConfig.monitors[i];
          if (cfg.relayTargetClient[0] == '\0' || cfg.relayMask == 0) continue;
          if (cfg.relayMode == RELAY_MODE_MOMENTARY) continue;  // Momentary expired during hibernate
          
          bool alarmStillActive = gMonitorState[i].highAlarmLatched || gMonitorState[i].lowAlarmLatched;
          if (alarmStillActive && isMonitorRelayActive(i)) {
            triggerRemoteRelays(cfg.relayTargetClient, cfg.relayMask, true);
            activateRelayForMonitor(i, cfg.relayMask, RELAY_SRC_ALARM, millis());
            Serial.print(F("Relay restored after hibernate recovery for monitor "));
            Serial.println(cfg.name);
          }
        }
      }
      
      // Notify server of the state change (entry or recovery)
      if (!powerChangeSent) {
        sendPowerStateChange(oldState, gPowerState, voltage);
      }
      unsigned long transitionNow = millis();
      gPowerStateChangeMillis = transitionNow;
      gPreviousPowerState = oldState;
      gLastPowerStateLogMillis = transitionNow;
      
      // Log transition with rate limiting to prevent serial/log flooding near thresholds
      if (gLastPowerStateTransitionLogMillis == 0 ||
          (transitionNow - gLastPowerStateTransitionLogMillis) >= POWER_STATE_TRANSITION_LOG_MIN_MS) {
        gLastPowerStateTransitionLogMillis = transitionNow;
        Serial.print(F("Power state: "));
        Serial.print(getPowerStateDescription(oldState));
        Serial.print(F(" -> "));
        Serial.print(getPowerStateDescription(gPowerState));
        Serial.print(F(" ("));
        Serial.print(voltage, 2);
        Serial.println(F("V)"));
      }
    }
  } else {
    gPowerStateDebounce = 0;  // Reset debounce if proposed matches current
  }
  
  // Periodic power state log (every 30 minutes, only when not NORMAL)
  if (gPowerState != POWER_STATE_NORMAL) {
    unsigned long now = millis();
    if (now - gLastPowerStateLogMillis >= POWER_STATE_PERIODIC_LOG_MS) {
      gLastPowerStateLogMillis = now;
      char logMsg[96];
      snprintf(logMsg, sizeof(logMsg), "Power: %s (%.2fV, sleep=%lums)", 
               getPowerStateDescription(gPowerState), voltage, getPowerStateSleepMs(gPowerState));
      Serial.println(logMsg);
      addSerialLog(logMsg);
    }
  }
  
  // Battery failure fallback: for solar+battery setups, detect persistent critical voltage
  // and auto-enable solar-only behaviors (opportunistic reporting, sunset protocol)
  if (gConfig.solarOnlyConfig.batteryFailureFallback && !gConfig.solarOnlyConfig.enabled) {
    if (gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
      gSolarOnlyBatFailCount++;
      gSolarOnlyBatFailLastIncrMillis = millis();
      if (gSolarOnlyBatFailCount >= gConfig.solarOnlyConfig.batteryFailureThreshold && !gSolarOnlyBatteryFailed) {
        gSolarOnlyBatteryFailed = true;
        gSolarOnlyStartupComplete = true;  // Already running, no debounce needed
        gSolarOnlySensorsReady = true;
        Serial.println(F("BATTERY FAILURE DETECTED — enabling solar-only fallback behaviors"));
        addSerialLog("Battery failure: solar-only fallback active");
        
        // Notify server (SMS-1 fix: unconditional — publishNote buffers to flash if the
        // Notecard is down, so the se:true SMS escalation survives a Notecard outage)
        {
          JsonDocument doc;
          doc["c"] = gDeviceUID;
          doc["s"] = gConfig.siteName;
          doc["y"] = "battery_failure";
          doc["t"] = noteEpochMinute(currentEpoch());
          doc["v"] = roundTo(voltage, 2);
          doc["failCount"] = gSolarOnlyBatFailCount;
          doc["se"] = true;  // Escalate via SMS
          publishNote(ALARM_FILE, doc, true);
        }
        
        // Load solar state if not already loaded
        loadSolarStateFromFlash();
        saveSolarStateToFlash();
      }
    } else if (gPowerState < POWER_STATE_CRITICAL_HIBERNATE) {
      // Battery exited CRITICAL — apply time-based decay instead of immediate reset.
      // A battery oscillating between CRITICAL and LOW_POWER within 24 hours will
      // correctly accumulate counts toward the failure threshold. Only decay the
      // counter after 24 hours without a CRITICAL reading, preventing slow
      // accumulation over days/weeks of borderline voltage from triggering a false
      // state transition.
      if (gSolarOnlyBatFailCount > 0 && 
          (millis() - gSolarOnlyBatFailLastIncrMillis >= SOLAR_BAT_FAIL_DECAY_MS)) {
        Serial.println(F("Solar bat-fail counter decayed (24h without increment)"));
        gSolarOnlyBatFailCount = 0;
      }
      if (gSolarOnlyBatteryFailed && gPowerState <= POWER_STATE_ECO) {
        // Full recovery to ECO or better — deactivate fallback
        gSolarOnlyBatteryFailed = false;
        Serial.println(F("Battery recovered — solar-only fallback deactivated"));
        addSerialLog("Battery recovered: normal mode restored");
        saveSolarStateToFlash();
      }
    }
  }
}

static void sendDailyReport() {
  uint8_t eligibleIndices[MAX_MONITORS];
  uint8_t eligibleCount = 0;
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (gConfig.monitors[i].enableDailyReport) {
      eligibleIndices[eligibleCount++] = i;
    }
  }

  if (eligibleCount == 0) {
    return;
  }

  const uint32_t reportEpoch = noteEpochMinute(currentEpoch());
  size_t monitorCursor = 0;
  uint8_t part = 0;
  bool queuedAny = false;

  // Best available voltage for daily report:
  // Sourced strictly from getEffectiveBatteryVoltage() which maps to active Vin loop,
  // RS-485 Modbus, and batteryMonitor offsets. If none of these are configured,
  // we do not include a dummy/LDO Notecard reading (which reads 5V system LDO).
  float vinVoltage = getEffectiveBatteryVoltage();

  while (monitorCursor < eligibleCount) {
    JsonDocument doc;
    doc["c"] = gDeviceUID;
    doc["s"] = gConfig.siteName;
    doc["t"] = reportEpoch;
    doc["p"] = part;  // 0-based part number

    // Include VIN voltage in the first part of the daily report
    if (part == 0 && vinVoltage > 0.0f) {
      doc["v"] = vinVoltage;
      // Fix 7: tag the voltage source (MPPT or Vin divider) so the server can trust it.
      if (gEffectiveVoltageSource) doc["vs"] = gEffectiveVoltageSource;
    }
    
    // Include solar charger data in the first part of the daily report
    if (part == 0) {
      appendSolarDataToDaily(doc);
      // Fix 11: appendBatteryDataToDaily now sources from MPPT/Vin via
      // getEffectiveBatteryVoltage() and never touches the Notecard, so it is safe to run
      // on all platforms (the previous Fix 10 Opta compile guard is no longer needed).
      appendBatteryDataToDaily(doc);
      // Include power conservation state in daily report
      if (gPowerState != POWER_STATE_NORMAL) {
        JsonObject powerObj = doc["power"].to<JsonObject>();
        powerObj["state"] = getPowerStateDescription(gPowerState);
        powerObj["v"] = roundTo(gEffectiveBatteryVoltage, 2);
        powerObj["sleepMs"] = (long)getPowerStateSleepMs(gPowerState);
        if (gPowerStateChangeMillis > 0) {
          powerObj["stateDurSec"] = (millis() - gPowerStateChangeMillis) / 1000UL;
        }
      }
      // Include cellular signal strength (from last card.wireless check)
      if (gSignalBars >= 0) {
        JsonObject sigObj = doc["sig"].to<JsonObject>();
        sigObj["bars"] = gSignalBars;
        if (gSignalRssi != 0) sigObj["rssi"] = gSignalRssi;
        if (gSignalRsrp != 0) sigObj["rsrp"] = gSignalRsrp;
        if (gSignalRsrq != 0) sigObj["rsrq"] = gSignalRsrq;
        if (gSignalRat[0] != '\0') sigObj["rat"] = gSignalRat;
      }
      // Include active alarm summary as backup notification path.
      // If the original alarm note was lost due to weak signal, the server
      // can detect active alarms from this daily report instead.
      // BugFix 04022026: Only report alarms for monitors with alarmsEnabled.
      // Previously, stale latched state from before alarmsEnabled was disabled
      // would be reported, causing phantom alarms on the server dashboard.
      {
        // Always emit the alarms array in part 0 (schema 2+), even when empty. An empty
        // array is an explicit "no active alarms" signal the server uses to reconcile and
        // clear orphaned alarms whose clear note was lost. Omitting it entirely leaves the
        // server unable to distinguish "no active alarms" from "no alarm data in this report".
        JsonArray alarmsArr = doc["alarms"].to<JsonArray>();
        for (uint8_t ai = 0; ai < gConfig.monitorCount; ++ai) {
          if (gConfig.monitors[ai].alarmsEnabled &&
              (gMonitorState[ai].highAlarmLatched || gMonitorState[ai].lowAlarmLatched)) {
            JsonObject a = alarmsArr.add<JsonObject>();
            a["k"] = gConfig.monitors[ai].sensorIndex;
            a["hi"] = gMonitorState[ai].highAlarmLatched;
            a["lo"] = gMonitorState[ai].lowAlarmLatched;
          }
        }
      }
    }

    JsonArray sensors = doc["sensors"].to<JsonArray>();
    bool addedMonitor = false;
    bool partHasMetadata = (part == 0);  // part 0 carries the bulky VIN/solar/signal/alarm block

    while (monitorCursor < eligibleCount) {
      uint8_t monitorIdx = eligibleIndices[monitorCursor];
      if (appendDailyMonitor(doc, sensors, monitorIdx, DAILY_NOTE_PAYLOAD_LIMIT)) {
        ++monitorCursor;
        addedMonitor = true;
      } else {
        // This monitor does not fit in the current part.
        if (addedMonitor || partHasMetadata) {
          // The part already has content (a prior monitor and/or part-0 metadata). Publish it
          // as-is and retry THIS monitor in a fresh, metadata-free part. Crucially we do NOT
          // advance monitorCursor, so the monitor is never silently dropped — fixing the case
          // where bulky part-0 metadata could push the first monitor out of the report.
          break;
        }
        // Empty, metadata-free part: this single monitor is too large on its own. Try once
        // more with minimal headroom; if it still does not fit, skip it to avoid an infinite
        // loop (a pathological oversized monitor that cannot fit any part).
        if (appendDailyMonitor(doc, sensors, monitorIdx, DAILY_NOTE_PAYLOAD_LIMIT + 48U)) {
          ++monitorCursor;
          addedMonitor = true;
        } else {
          Serial.println(F("Daily report entry skipped; single monitor exceeds payload limit"));
          ++monitorCursor;
        }
        break;
      }
    }

    // Publish if the part carries any content: a monitor, or the part-0 metadata block.
    // A metadata-only part 0 is valid and lets a deferred monitor move to a clean part.
    if (!addedMonitor && !partHasMetadata) {
      continue;
    }

    doc["m"] = (monitorCursor < eligibleCount);  // more parts follow
    bool syncNow = (monitorCursor >= eligibleCount);
    publishNote(DAILY_FILE, doc, syncNow);
    queuedAny = true;
    ++part;
  }

  if (queuedAny) {
    Serial.println(F("Daily report queued"));
  }

  // I2C error rate alerting — notify operators of degrading connections
  // before they cause measurement gaps.
  if (gCurrentLoopI2cErrors >= I2C_ERROR_ALERT_THRESHOLD) {
    Serial.print(F("I2C: 24h error count "));
    Serial.print(gCurrentLoopI2cErrors);
    Serial.println(F(" exceeds alert threshold — publishing alarm"));
    JsonDocument doc;
    doc["c"] = gDeviceUID;
    doc["s"] = gConfig.siteName;
    doc["y"] = "i2c-error-rate";
    doc["errs"] = gCurrentLoopI2cErrors;
    doc["recs"] = gI2cBusRecoveryCount;
    doc["ok"] = gCurrentLoopReadsOk;
    doc["or"] = gCurrentLoopOverRange;
    doc["t"] = noteEpochMinute(currentEpoch());
    publishNote(ALARM_FILE, doc, true);
  }

  // Reset I2C error counters after daily report so telemetry reflects
  // the recent 24-hour window rather than lifetime totals.
  gCurrentLoopI2cErrors = 0;
  gI2cBusRecoveryCount = 0;
  gCurrentLoopReadsOk = 0;
  gCurrentLoopOverRange = 0;
  // Fix S2 (v2.0.49): reset Modbus error counters too so "merr" in the next solar
  // block is a windowed 24-hour total instead of lifetime-since-boot. Matches the
  // adjacent I2C error reset pattern.
  gSolarManager.resetModbusErrorStats();
}

static bool appendDailyMonitor(JsonDocument &doc, JsonArray &array, uint8_t monitorIndex, size_t payloadLimit) {
  if (monitorIndex >= gConfig.monitorCount) {
    return false;
  }

  const MonitorConfig &cfg = gConfig.monitors[monitorIndex];
  MonitorRuntime &state = gMonitorState[monitorIndex];

  JsonObject t = array.add<JsonObject>();
  t["n"] = cfg.name;                              // label/name
  t["k"] = cfg.sensorIndex;                     // monitor number
  if (cfg.userNumber > 0) t["un"] = cfg.userNumber;

  // Object type, measurement unit, sensor type, raw reading, lvl, cap, cv.
  // Every daily monitor is now self-describing so the server can decode it with
  // zero registry state after a restart.
  buildSensorObject(t, monitorIndex);

  // Per-sensor acquisition epoch. Mirrors telemetry.qo's top-level `t` so the
  // server can distinguish report transmission time from the time the reading
  // was actually acquired — critical when `ru`/`sf` indicate the daily is
  // republishing a stale cached value (orphaned-epoch fix). Whole minutes,
  // truncated, as in sendTelemetry().
  if (state.lastReadingEpoch > 0.0) {
    t["t"] = noteEpochMinute(state.lastReadingEpoch);
  }

  if (measureJson(doc) > payloadLimit) {
    size_t currentSize = array.size();
    if (currentSize > 0) {
      array.remove(currentSize - 1);
    }
    return false;
  }

  state.lastDailySentValue = state.currentValue;
  return true;
}

// Trim the telemetry.qo outbox so at most TELEMETRY_OUTBOX_MAX_PENDING notes are queued.
// If more are pending, the oldest notes are deleted to make room for the new one.
// This prevents unbounded queue growth when the Notecard cannot sync for an extended period.
// The loop retries if the initial collection window was exceeded (large backlog recovery).
// A hard pass limit and zero-deletion guard ensure the function exits gracefully if the
// Notecard returns errors so the main loop is never blocked indefinitely.
#ifndef TELEMETRY_TRIM_MAX_PASSES
#define TELEMETRY_TRIM_MAX_PASSES 10  // Max retry iterations when draining a large backlog
#endif
static void trimTelemetryOutbox() {
  if (!gNotecardAvailable) {
    return;
  }

  // Static buffer to avoid a stack allocation on every call.
  static const uint8_t MAX_IDS = TELEMETRY_OUTBOX_MAX_PENDING + TELEMETRY_TRIM_COLLECTION_HEADROOM;
  static char noteIds[MAX_IDS][TELEMETRY_NOTE_ID_LEN];

  uint8_t totalDeleted = 0;
  bool overflowed = true;  // start true to enter the loop at least once
  uint8_t passes = 0;

  // Retry if the queue exceeded MAX_IDS on the previous pass so that a large
  // backlog (e.g., after a long outage) is fully drained to the target limit.
  // TELEMETRY_TRIM_MAX_PASSES caps iterations so a persistent Notecard error
  // (e.g., I2C failure) cannot block the main loop indefinitely.
  while (overflowed && passes < TELEMETRY_TRIM_MAX_PASSES) {
    // Kick watchdog at top of each trim pass — each pass performs multiple
    // blocking I2C transactions (note.changes + N × note.delete).
    #ifdef TANKALARM_WATCHDOG_AVAILABLE
      #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();
      #endif
    #endif
    overflowed = false;
    passes++;

    J *req = notecard.newRequest("note.changes");
    if (!req) {
      break;
    }
    JAddStringToObject(req, "file", TELEMETRY_FILE);

    J *rsp = notecard.requestAndResponse(req);
    if (!rsp) {
      break;
    }

    const char *err = JGetString(rsp, "err");
    if (err && err[0] != '\0') {
      notecard.deleteResponse(rsp);
      break;
    }

    J *notes = JGetObject(rsp, "notes");
    if (!notes) {
      notecard.deleteResponse(rsp);
      break;
    }

    // Collect IDs oldest-first; detect if the queue extends beyond our window.
    uint8_t count = 0;
    J *note = notes->child;
    while (note && count < MAX_IDS) {
      if (note->string) {
        strlcpy(noteIds[count], note->string, TELEMETRY_NOTE_ID_LEN);
        count++;
      }
      note = note->next;
    }
    if (note) {
      overflowed = true;  // more notes exist beyond MAX_IDS — loop again after deleting
    }
    notecard.deleteResponse(rsp);

    if (count < TELEMETRY_OUTBOX_MAX_PENDING) {
      break;  // Under the limit — nothing to do
    }

    // Delete the oldest notes, leaving TELEMETRY_OUTBOX_MAX_PENDING - 1 pending so that
    // the note about to be added brings the total exactly to TELEMETRY_OUTBOX_MAX_PENDING.
    // count == 15: toDelete = 1 → 14 pending → after add = 15 ✓
    // count == 17: toDelete = 3 → 14 pending → after add = 15 ✓
    uint8_t toDelete = count - TELEMETRY_OUTBOX_MAX_PENDING + 1;
    uint8_t deletedThisPass = 0;
    for (uint8_t i = 0; i < toDelete; i++) {
      #ifdef TANKALARM_WATCHDOG_AVAILABLE
        #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
          mbedWatchdog.kick();
        #endif
      #endif
      J *delReq = notecard.newRequest("note.delete");
      if (!delReq) {
        overflowed = false;  // stop retrying if allocations fail
        break;
      }
      JAddStringToObject(delReq, "file", TELEMETRY_FILE);
      JAddStringToObject(delReq, "note", noteIds[i]);
      J *delRsp = notecard.requestAndResponse(delReq);
      if (delRsp) {
        const char *delErr = JGetString(delRsp, "err");
        if (!delErr || delErr[0] == '\0') {
          totalDeleted++;
          deletedThisPass++;
        }
        notecard.deleteResponse(delRsp);
      }
    }
    // If no deletions succeeded this pass, the Notecard is not accepting deletes;
    // stop retrying to avoid spinning until TELEMETRY_TRIM_MAX_PASSES is exhausted.
    if (deletedThisPass == 0) {
      Serial.println(F("trimTelemetryOutbox: note.delete failed, aborting trim"));
      break;
    }
  }

  if (totalDeleted > 0) {
    Serial.print(F("trimTelemetryOutbox: dropped "));
    Serial.print(totalDeleted);
    Serial.println(F(" old telemetry note(s) to stay under limit"));
  }
}

// Returns true when the note is with the Notecard or in the note buffer (bufferNoteForRetry),
// from where flushBufferedNotes() sends it later. False means the note is lost: a caller that
// must not lose it has to keep it and try again.
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow) {
  return sendNote(fileName, doc, syncNow, true);
}

// Returns true only when the Notecard has the note, for a caller that keeps the note itself
// until then (a programming result in its journal in flash, a charger report in RAM): the note
// buffer drops its oldest records once it outgrows NOTE_BUFFER_MAX_BYTES
// (pruneNoteBufferIfNeeded()), and a note it dropped would count as sent.
static bool publishNoteToNotecard(const char *fileName, JsonDocument &doc, bool syncNow) {
  return sendNote(fileName, doc, syncNow, false);
}

// publishNote() with `mayBuffer`, and publishNoteToNotecard() without: whether a note that the
// Notecard does not take goes into the note buffer. Without it the caller keeps the note and tries
// again, and so gets false for a document that ran out of memory (see below).
static bool sendNote(const char *fileName, JsonDocument &doc, bool syncNow, bool mayBuffer) {
  // Build serialized payload once for both live send and buffering
  // fileName is already a plain .qo notefile name (e.g., "telemetry.qo")
  // Cross-device routing is handled by Notehub Routes — no fleet: prefix needed

  // Stamp the schema version and firmware version INTO the document before serialization so it is native to the
  // payload. This guarantees _sv and fv survive the offline flash buffer and flushBufferedNotes()
  // (which re-send the serialized string verbatim) — previously _sv was added to the CJSON
  // body only on the live path and was lost for any buffered/flushed note.
  doc["_sv"] = NOTEFILE_SCHEMA_VERSION;
  doc["fv"] = FIRMWARE_VERSION;

  // A document that ran out of memory while it was filled in still serializes, without the members
  // that did not fit. A caller that keeps its note and tries again (publishNoteToNotecard(): the
  // charger report and the programming result) gets false: as sent, such a note would say less
  // than it seems to and would not go again. Every other note goes out with what fit, as it did
  // before: its caller keeps no copy to try again with, and ignores the result (publishAlarmNote()
  // among them, which has already cleared the alarm's pending edge), so an alarm that is not sent
  // here is lost.
  if (doc.overflowed()) {
    if (!mayBuffer) {
      Serial.println(F("publishNote: out of memory while the note was filled in, kept for a new try"));
      return false;
    }
    Serial.println(F("publishNote: out of memory while the note was filled in, sending what fit"));
  }

  // Measure JSON first to handle oversized payloads via dynamic allocation
  size_t needed = measureJson(doc);
  if (needed == 0) {
    Serial.println(F("publishNote: empty JSON document"));
    return false;
  }

  // Static buffer for typical payloads; heap fallback for oversized ones
  static char staticBuf[2048];
  char *dynamicBuf = nullptr;
  char *buffer = staticBuf;
  size_t bufSize = sizeof(staticBuf);

  if (needed >= sizeof(staticBuf)) {
    dynamicBuf = (char *)malloc(needed + 1);
    if (dynamicBuf) {
      buffer = dynamicBuf;
      bufSize = needed + 1;
    } else {
      Serial.print(F("publishNote: payload needs "));
      Serial.print(needed);
      Serial.println(F(" bytes, heap alloc failed — dropping"));
      return false;
    }
  }

  size_t len = serializeJson(doc, buffer, bufSize);
  if (len == 0 || len >= bufSize) {
    Serial.println(F("publishNote: JSON serialization failed"));
    if (dynamicBuf) free(dynamicBuf);
    return false;
  }
  buffer[len] = '\0';

  if (!gNotecardAvailable) {
    Serial.println(mayBuffer ? F("publishNote: Notecard unavailable — buffering") : F("publishNote: Notecard unavailable"));
    const bool kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
    if (dynamicBuf) free(dynamicBuf);
    return kept;
  }

  J *req = notecard.newRequest("note.add");
  if (!req) {
    Serial.println(F("publishNote: newRequest(note.add) returned null"));
    gNotecardFailureCount++;
    const bool kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
    if (dynamicBuf) free(dynamicBuf);
    return kept;
  }

  // note-c leaves out a member it has no memory for, and says so only in what it returns. A
  // note.add without "file" goes to data.qo, which nothing reads, and one without "body" carries
  // nothing, while the Notecard takes either: such a request is not sent.
  bool whole = JAddStringToObject(req, "file", fileName) != nullptr;
  if (syncNow) {
    whole = JAddBoolToObject(req, "sync", true) != nullptr && whole;
  }

  J *body = JParse(buffer);
  if (!body) {
    Serial.println(F("publishNote: JParse failed on serialized JSON"));
    JDelete(req);
    const bool kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
    if (dynamicBuf) free(dynamicBuf);
    return kept;
  }

  // _sv is already present in the serialized payload (stamped into doc above), so no
  // post-serialization stamp is needed here.

  JAddItemToObject(req, "body", body);  // which frees the body when it cannot be added
  if (!whole || JGetObject(req, "body") == nullptr) {
    Serial.println(F("publishNote: out of memory while the request was made"));
    JDelete(req);
    const bool kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
    if (dynamicBuf) free(dynamicBuf);
    return kept;
  }

#ifdef TANKALARM_WATCHDOG_AVAILABLE
  // Kick watchdog before the potentially long-blocking I2C transaction
  // with the Notecard (can take up to 30 s if the modem is busy).
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    mbedWatchdog.kick();
  #else
    IWatchdog.reload();
  #endif
#endif

  // Use requestAndResponse to capture the Notecard's error message (if any)
  bool kept;
  J *rsp = notecard.requestAndResponse(req);
  if (rsp) {
    const char *err = JGetString(rsp, "err");
    if (err && err[0] != '\0') {
      Serial.print(F("publishNote: Notecard error: "));
      Serial.println(err);
      notecard.deleteResponse(rsp);
      gNotecardFailureCount++;
      kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
    } else {
      notecard.deleteResponse(rsp);
      gLastSuccessfulNotecardComm = millis();
      gLastSuccessfulNoteSend = millis();
      gNotecardFailureCount = 0;
      flushBufferedNotes();
      kept = true;
    }
  } else {
    Serial.println(F("publishNote: requestAndResponse returned null (I2C failure?)"));
    gNotecardFailureCount++;
    kept = mayBuffer && bufferNoteForRetry(fileName, buffer, syncNow);
  }
  if (dynamicBuf) free(dynamicBuf);
  return kept;
}

// A write to the note buffer that failed part way can leave a record without its newline at the
// end of the file. The next record would run on in the same line, and the replay would drop the
// two as one line it cannot read. So a record goes in after a newline unless the file is known to
// end with one, to be empty, or not to be there: a last byte that cannot be read may be such a
// record's, and a newline too many only makes an empty line, which the replay skips.
static bool noteBufferEndsInsideRecord() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    errno = 0;
    FILE *file = fopen("/cfg/pending_notes.log", "r");
    if (!file) {
      return errno != ENOENT;  // not there: no buffer yet
    }
    bool inside = true;
    if (fseek(file, 0, SEEK_END) == 0) {
      const long size = ftell(file);
      if (size == 0) {
        inside = false;
      } else if (size > 0 && fseek(file, -1, SEEK_END) == 0) {
        inside = fgetc(file) != '\n';
      }
    }
    fclose(file);
    return inside;
  #else
    if (!LittleFS.exists(NOTE_BUFFER_PATH)) {
      return false;  // no buffer yet
    }
    File file = LittleFS.open(NOTE_BUFFER_PATH, "r");
    if (!file) {
      return true;
    }
    bool inside = true;
    const size_t size = file.size();
    if (size == 0) {
      inside = false;
    } else if (file.seek(size - 1)) {
      inside = file.read() != '\n';
    }
    file.close();
    return inside;
  #endif
#else
  return false;
#endif
}

// Returns true when the note was written to the buffer, false when it is lost.
static bool bufferNoteForRetry(const char *fileName, const char *payload, bool syncNow) {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      Serial.println(F("Warning: Filesystem not available; note dropped"));
      return false;
    }
    // The record counts as buffered only when every byte of it was taken, its newline too: a
    // record without one runs on into the next.
    const char *lead = noteBufferEndsInsideRecord() ? "\n" : "";
    const size_t recordLength = strlen(lead) + strlen(fileName) + 3 + strlen(payload) + 1;
    FILE *file = fopen("/cfg/pending_notes.log", "a");
    if (!file) {
      Serial.println(F("Failed to open note buffer; dropping payload"));
      return false;
    }
    const int printed = fprintf(file, "%s%s\t%c\t%s\n", lead, fileName, syncNow ? '1' : '0', payload);
    const bool written = printed >= 0 && (size_t)printed == recordLength;
    const bool closed = fclose(file) == 0;  // the write reaches the flash here at the latest
    if (!written || !closed) {
      Serial.println(F("Failed to write note buffer; dropping payload"));
      return false;
    }
  #else
    // As above. The record ends in '\n' alone, as on mbed, which noteBufferEndsInsideRecord()
    // looks for.
    const bool lead = noteBufferEndsInsideRecord();
    const size_t recordLength = (lead ? 1 : 0) + strlen(fileName) + 3 + strlen(payload) + 1;
    File file = LittleFS.open(NOTE_BUFFER_PATH, "a");
    if (!file) {
      Serial.println(F("Failed to open note buffer; dropping payload"));
      return false;
    }
    size_t written = lead ? file.print('\n') : 0;
    written += file.print(fileName);
    written += file.print('\t');
    written += file.print(syncNow ? '1' : '0');
    written += file.print('\t');
    written += file.print(payload);
    written += file.print('\n');
    file.close();
    if (written != recordLength) {
      Serial.println(F("Failed to write note buffer; dropping payload"));
      return false;
    }
  #endif
  Serial.println(F("Note buffered for retry"));
  pruneNoteBufferIfNeeded();
  return true;
#else
  Serial.println(F("Warning: Filesystem not available; note dropped"));
  return false;
#endif
}

// Replay line buffer must hold a full buffered note line:
//   fileName + '\t' + syncFlag + '\t' + payload + newline
// publishNote() serializes through a 2048-byte static buffer, so size this to cover those
// payloads. The previous 1024-byte buffer silently skipped larger buffered notes (e.g. daily
// reports) on replay, losing exactly the backup data weak-signal recovery depends on.
#define NOTE_REPLAY_LINE_MAX 2304
static void flushBufferedNotes() {
#ifdef FILESYSTEM_AVAILABLE
  if (!gNotecardAvailable) {
    return;
  }
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      return;
    }
    
    FILE *src = fopen("/cfg/pending_notes.log", "r");
    if (!src) {
      return;
    }
    
    FILE *tmp = fopen("/cfg/pending_notes.tmp", "w");
    if (!tmp) {
      fclose(src);
      return;
    }
    
    bool wroteFailures = false;
    uint8_t flushCount = 0;
    char lineBuffer[NOTE_REPLAY_LINE_MAX];  // sized to the max publishable payload (see define)
    while (fgets(lineBuffer, sizeof(lineBuffer), src) != nullptr) {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
      // Each note.add is a blocking I2C transaction; kick watchdog per iteration
      // to prevent starvation when many notes are buffered.
      #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();
      #else
        IWatchdog.reload();
      #endif
#endif
      // Cap per-call flushes to avoid monopolizing the loop
      if (++flushCount > 20) {
        // Re-write remaining unprocessed lines to the tmp file
        fprintf(tmp, "%s", lineBuffer); // current line (still has newline)
        while (fgets(lineBuffer, sizeof(lineBuffer), src) != nullptr) {
          fprintf(tmp, "%s", lineBuffer);
        }
        wroteFailures = true;
        break;
      }
      // Check if line was truncated (no newline at end of non-empty buffer)
      size_t len = strlen(lineBuffer);
      if (len == sizeof(lineBuffer) - 1 && lineBuffer[len - 1] != '\n') {
        #ifdef DEBUG_MODE
        Serial.println(F("Warning: truncated line in note buffer, skipping"));
        #endif
        // Skip rest of the truncated line
        int ch;
        while ((ch = fgetc(src)) != EOF && ch != '\n') {}
        continue;
      }
      // Trim trailing whitespace (newline, CR, spaces) in-place
      size_t lineLen = strlen(lineBuffer);
      while (lineLen > 0 && (lineBuffer[lineLen - 1] == '\n' || lineBuffer[lineLen - 1] == '\r' || lineBuffer[lineLen - 1] == ' ')) {
        lineBuffer[--lineLen] = '\0';
      }
      if (lineLen == 0) continue;

      // Parse tab-delimited fields: fileName\tsyncFlag\tpayload
      char *tab1 = strchr(lineBuffer, '\t');
      if (!tab1) continue;
      char *tab2 = strchr(tab1 + 1, '\t');
      if (!tab2) continue;

      *tab1 = '\0';  // null-terminate fileName
      *tab2 = '\0';  // null-terminate syncToken

      const char *fileName = lineBuffer;
      bool syncNow = (*(tab1 + 1) == '1');
      const char *payload = tab2 + 1;

      J *req = notecard.newRequest("note.add");
      if (!req) {
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        fprintf(tmp, "%s\n", lineBuffer);
        continue;
      }
      // A request that is not whole (see sendNote()) is not sent, and the note stays. Checked
      // before the body is parsed: note-c is then short of memory, the parse may fail as well,
      // and a body that does not parse drops its line (below).
      bool whole = JAddStringToObject(req, "file", fileName) != nullptr;
      if (syncNow) {
        whole = JAddBoolToObject(req, "sync", true) != nullptr && whole;
      }
      if (!whole) {
        JDelete(req);
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        fprintf(tmp, "%s\n", lineBuffer);
        continue;
      }

      // JParse() gives nullptr both for a body that is not JSON and for one it has no memory
      // for. The line is dropped, as it always was: kept, a line that is not JSON would stay in
      // the buffer for ever.
      J *body = JParse(payload);
      if (!body) {
        JDelete(req);
        continue;
      }
      JAddItemToObject(req, "body", body);
      if (JGetObject(req, "body") == nullptr) {
        JDelete(req);
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        fprintf(tmp, "%s\n", lineBuffer);
        continue;
      }

      J *addRsp = notecard.requestAndResponse(req);
      if (!addRsp) {
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        fprintf(tmp, "%s\n", lineBuffer);
      } else {
        const char *addErr = JGetString(addRsp, "err");
        if (addErr && addErr[0] != '\0') {
          wroteFailures = true;
          *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
          fprintf(tmp, "%s\n", lineBuffer);
        }
        notecard.deleteResponse(addRsp);
      }
    }
    
    fclose(src);
    fclose(tmp);
    
    if (wroteFailures) {
      // Atomic rename — LittleFS handles overwrite; do NOT remove() first
      if (rename("/cfg/pending_notes.tmp", "/cfg/pending_notes.log") != 0) {
        Serial.println(F("WARNING: note buffer rename failed"));
        // tmp file preserved for recovery; original .log may still exist
      }
    } else {
      // All notes sent successfully — remove both files
      remove("/cfg/pending_notes.log");
      remove("/cfg/pending_notes.tmp");
    }
  #else
    if (!LittleFS.exists(NOTE_BUFFER_PATH)) {
      return;
    }

    File src = LittleFS.open(NOTE_BUFFER_PATH, "r");
    if (!src) {
      return;
    }

    File tmp = LittleFS.open(NOTE_BUFFER_TEMP_PATH, "w");
    if (!tmp) {
      src.close();
      return;
    }

    bool wroteFailures = false;
    uint8_t flushCount = 0;
    while (src.available()) {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
      // Each note.add is a blocking I2C transaction; kick watchdog per iteration
      #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
        mbedWatchdog.kick();
      #else
        IWatchdog.reload();
      #endif
#endif
      // Cap per-call flushes to avoid monopolizing the loop
      if (++flushCount > 20) {
        // Copy remaining data to tmp
        while (src.available()) {
          tmp.write(src.read());
        }
        wroteFailures = true;
        break;
      }
      // Read line into fixed buffer instead of Arduino String
      char lineBuffer[1024];
      size_t lineLen = 0;
      while (src.available() && lineLen < sizeof(lineBuffer) - 1) {
        char c = src.read();
        if (c == '\n') break;
        lineBuffer[lineLen++] = c;
      }
      lineBuffer[lineLen] = '\0';

      // Trim trailing whitespace (CR, spaces) in-place
      while (lineLen > 0 && (lineBuffer[lineLen - 1] == '\r' || lineBuffer[lineLen - 1] == ' ')) {
        lineBuffer[--lineLen] = '\0';
      }
      if (lineLen == 0) continue;

      // Parse tab-delimited fields: fileName\tsyncFlag\tpayload
      char *tab1 = strchr(lineBuffer, '\t');
      if (!tab1) continue;
      char *tab2 = strchr(tab1 + 1, '\t');
      if (!tab2) continue;

      *tab1 = '\0';  // null-terminate fileName
      *tab2 = '\0';  // null-terminate syncToken

      const char *fileName = lineBuffer;
      bool syncNow = (*(tab1 + 1) == '1');
      const char *payload = tab2 + 1;

      J *req = notecard.newRequest("note.add");
      if (!req) {
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        tmp.println(lineBuffer);
        continue;
      }
      // A request that is not whole (see sendNote()) is not sent, and the note stays. Checked
      // before the body is parsed: note-c is then short of memory, the parse may fail as well,
      // and a body that does not parse drops its line (below).
      bool whole = JAddStringToObject(req, "file", fileName) != nullptr;
      if (syncNow) {
        whole = JAddBoolToObject(req, "sync", true) != nullptr && whole;
      }
      if (!whole) {
        JDelete(req);
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        tmp.println(lineBuffer);
        continue;
      }

      // JParse() gives nullptr both for a body that is not JSON and for one it has no memory
      // for. The line is dropped, as it always was: kept, a line that is not JSON would stay in
      // the buffer for ever.
      J *body = JParse(payload);
      if (!body) {
        JDelete(req);
        continue;
      }
      JAddItemToObject(req, "body", body);
      if (JGetObject(req, "body") == nullptr) {
        JDelete(req);
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        tmp.println(lineBuffer);
        continue;
      }

      J *addRsp = notecard.requestAndResponse(req);
      if (!addRsp) {
        wroteFailures = true;
        *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
        tmp.println(lineBuffer);
      } else {
        const char *addErr = JGetString(addRsp, "err");
        if (addErr && addErr[0] != '\0') {
          wroteFailures = true;
          *tab1 = '\t'; *tab2 = '\t';  // restore tabs for re-serialization
          tmp.println(lineBuffer);
        }
        notecard.deleteResponse(addRsp);
      }
    }

    src.close();
    tmp.close();

    if (wroteFailures) {
      // Atomic rename — LittleFS handles overwrite; do NOT remove() first
      if (!LittleFS.rename(NOTE_BUFFER_TEMP_PATH, NOTE_BUFFER_PATH)) {
        Serial.println(F("WARNING: note buffer rename failed"));
      }
    } else {
      LittleFS.remove(NOTE_BUFFER_PATH);
      LittleFS.remove(NOTE_BUFFER_TEMP_PATH);
    }
  #endif
#endif
}

static void pruneNoteBufferIfNeeded() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      return;
    }
    
    FILE *file = fopen("/cfg/pending_notes.log", "r");
    if (!file) {
      return;
    }
    
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    if (size <= NOTE_BUFFER_MAX_BYTES) {
      fclose(file);
      return;
    }
    
    size_t targetSize = NOTE_BUFFER_MAX_BYTES > NOTE_BUFFER_MIN_HEADROOM ? (NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM) : (NOTE_BUFFER_MAX_BYTES / 2);
    if (targetSize == 0) {
      targetSize = NOTE_BUFFER_MAX_BYTES / 2;
    }
    long startOffset = (size > (long)targetSize) ? (size - (long)targetSize) : 0;

    if (fseek(file, startOffset, SEEK_SET) != 0) {
      fclose(file);
      remove("/cfg/pending_notes.log");
      return;
    }

    // Skip partial line if we seeked into the middle
    if (startOffset > 0) {
      char ch;
      while (fread(&ch, 1, 1, file) == 1 && ch != '\n') {
        // consume until newline
      }
    }

    FILE *tmp = fopen("/cfg/pending_notes.tmp", "w");
    if (!tmp) {
      fclose(file);
      return;
    }

    // Use buffered copy for better performance
    char copyBuffer[256];
    size_t bytesRead;
    bool writeError = false;
    while ((bytesRead = fread(copyBuffer, 1, sizeof(copyBuffer), file)) > 0) {
      if (fwrite(copyBuffer, 1, bytesRead, tmp) != bytesRead) {
        writeError = true;
        break;
      }
    }

    fclose(file);
    fclose(tmp);
    
    if (writeError) {
      remove("/cfg/pending_notes.tmp");
      Serial.println(F("Failed to copy note buffer"));
      return;
    }
    // Atomic rename — LittleFS handles overwrite; do NOT remove() first
    if (rename("/cfg/pending_notes.tmp", "/cfg/pending_notes.log") != 0) {
      Serial.println(F("WARNING: note prune rename failed"));
      // tmp preserved for recovery; original was not removed
    } else {
      Serial.println(F("Note buffer pruned"));
    }
  #else
    if (!LittleFS.exists(NOTE_BUFFER_PATH)) {
      return;
    }

    File file = LittleFS.open(NOTE_BUFFER_PATH, "r");
    if (!file) {
      return;
    }

    size_t size = file.size();
    if (size <= NOTE_BUFFER_MAX_BYTES) {
      file.close();
      return;
    }

    size_t targetSize = NOTE_BUFFER_MAX_BYTES > NOTE_BUFFER_MIN_HEADROOM ? (NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM) : (NOTE_BUFFER_MAX_BYTES / 2);
    if (targetSize == 0) {
      targetSize = NOTE_BUFFER_MAX_BYTES / 2;
    }
    size_t startOffset = (size > targetSize) ? (size - targetSize) : 0;

    if (!file.seek(startOffset)) {
      file.close();
      LittleFS.remove(NOTE_BUFFER_PATH);
      return;
    }

    if (startOffset > 0) {
      file.readStringUntil('\n');
    }

    File tmp = LittleFS.open(NOTE_BUFFER_TEMP_PATH, "w");
    if (!tmp) {
      file.close();
      return;
    }

    while (file.available()) {
      tmp.write(file.read());
    }

    file.close();
    tmp.close();
    // Atomic rename — LittleFS handles overwrite; do NOT remove() first
    if (!LittleFS.rename(NOTE_BUFFER_TEMP_PATH, NOTE_BUFFER_PATH)) {
      Serial.println(F("WARNING: note prune rename failed"));
    } else {
      Serial.println(F("Note buffer pruned"));
    }
  #endif
#endif
}

// ============================================================================
// Relay Control Functions
// ============================================================================

// Get the Arduino pin number for a relay (0-based index: 0=D0, 1=D1, 2=D2, 3=D3)
// Note: On Arduino Opta, LED_D0-LED_D3 constants are used for relay control
static int getRelayPin(uint8_t relayIndex) {
#if defined(ARDUINO_OPTA)
  if (relayIndex < 4) {
    return LED_D0 + relayIndex;
  }
#endif
  return -1;
}

static void initializeRelays() {
  // Initialize Opta relay outputs (D0-D3)
  for (uint8_t i = 0; i < MAX_RELAYS; ++i) {
    int relayPin = getRelayPin(i);
    if (relayPin >= 0) {
      pinMode(relayPin, OUTPUT);
      digitalWrite(relayPin, LOW);
      gRelayState[i] = false;
    }
  }
#if defined(ARDUINO_OPTA)
  Serial.println(F("Relay control initialized: 4 relays (D0-D3)"));
#else
  Serial.println(F("Warning: Relay control not available on this platform"));
#endif
}

// Set relay state (relayNum is 0-based: 0=relay1, 1=relay2, etc.)
static void setRelayState(uint8_t relayNum, bool state) {
  if (relayNum >= MAX_RELAYS) {
    Serial.print(F("Invalid relay number: "));
    Serial.println(relayNum);
    return;
  }

  int relayPin = getRelayPin(relayNum);
  if (relayPin >= 0) {
    digitalWrite(relayPin, state ? HIGH : LOW);
    gRelayState[relayNum] = state;
    
    Serial.print(F("Relay "));
    Serial.print(relayNum + 1);
    Serial.print(F(" (D"));
    Serial.print(relayNum);
    Serial.print(F(") set to "));
    Serial.println(state ? "ON" : "OFF");
  } else {
    Serial.println(F("Warning: Relay control not available on this platform"));
  }
}

// Find which monitor owns a given relay bit (first match wins)
static uint8_t findMonitorForRelay(uint8_t relayNum) {
  for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
    if (gConfig.monitors[i].relayMask & (1 << relayNum)) return i;
  }
  return MAX_MONITORS;  // Sentinel: no owner
}

// Activate relays with full runtime bookkeeping (used by alarm and manual paths)
static void activateRelayForMonitor(uint8_t monitorIdx, uint8_t relayMask,
                                     RelaySource source, unsigned long now,
                                     uint32_t customDurationSec) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (relayMask & (1 << r)) {
      setRelayState(r, true);
      gRelayRuntime[r].active = true;
      gRelayRuntime[r].ownerMonitor = monitorIdx;
      gRelayRuntime[r].source = source;
      gRelayRuntime[r].activatedAt = now;
      gRelayRuntime[r].customDurationSec = customDurationSec;
    }
  }
}

// Deactivate relays with full runtime bookkeeping
static void deactivateRelayForMonitor(uint8_t monitorIdx, uint8_t relayMask) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (relayMask & (1 << r)) {
      setRelayState(r, false);
      gRelayRuntime[r] = {};  // Zero-init all fields
    }
  }
}

// Check if a monitor has any active relays in gRelayRuntime
static bool isMonitorRelayActive(uint8_t monitorIdx) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (gRelayRuntime[r].active && gRelayRuntime[r].ownerMonitor == monitorIdx) {
      return true;
    }
  }
  return false;
}

// Get the bitmask of relays currently active for a monitor
static uint8_t getMonitorActiveRelayMask(uint8_t monitorIdx) {
  uint8_t mask = 0;
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (gRelayRuntime[r].active && gRelayRuntime[r].ownerMonitor == monitorIdx) {
      mask |= (1 << r);
    }
  }
  return mask;
}

static void pollForRelayCommands() {
  // Skip if notecard is known to be offline
  if (!gNotecardAvailable) {
    unsigned long now = millis();
    if (now - gLastSuccessfulNotecardComm > NOTECARD_RETRY_INTERVAL) {
      checkNotecardHealth();
    }
    return;
  }

  J *req = notecard.newRequest("note.get");
  if (!req) {
    gNotecardFailureCount++;
    return;
  }

  JAddStringToObject(req, "file", RELAY_CONTROL_FILE);
  // Peek without deleting — delete only after the command is validated and executed so a
  // transient parse/handler failure or a reboot mid-processing cannot silently drop it.

  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    gNotecardFailureCount++;
    if (gNotecardFailureCount >= NOTECARD_FAILURE_THRESHOLD) {
      checkNotecardHealth();
    }
    return;
  }

  gLastSuccessfulNotecardComm = millis();
  gNotecardFailureCount = 0;

  bool consume = false;
  J *body = JGetObject(rsp, "body");
  if (body) {
    char *json = JConvertToJSONString(body);
    if (json) {
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, json);
      NoteFree(json);
      if (!err) {
        int noteSchema = doc["_sv"] | 0;
        if (noteSchema > NOTEFILE_SCHEMA_VERSION) {
          // Future schema we cannot interpret — consume our inbox copy without acting.
          Serial.println(F("Relay command from newer schema — ignoring"));
          consume = true;
        } else {
          // processRelayCommand() validates the target UID and enforces the cooldown.
          processRelayCommand(doc);
          consume = true;
        }
      } else {
        Serial.println(F("Relay command invalid JSON — discarding"));
        consume = true;  // malformed note will never parse; discard to avoid blocking the queue
      }
    }
  } else {
    consume = true;  // no body to process — consume the empty/placeholder note
  }

  notecard.deleteResponse(rsp);

  if (consume) {
    J *delReq = notecard.newRequest("note.get");
    if (delReq) {
      JAddStringToObject(delReq, "file", RELAY_CONTROL_FILE);
      JAddBoolToObject(delReq, "delete", true);
      J *delRsp = notecard.requestAndResponse(delReq);
      if (delRsp) notecard.deleteResponse(delRsp);
    }
  }
}

static void processRelayCommand(const JsonDocument &doc) {
  // Verify this command is targeted to this client (if target field present)
  if (!doc["target"].isNull()) {
    const char *targetUid = doc["target"].as<const char*>();
    if (targetUid && targetUid[0] != '\0' && strcmp(targetUid, gDeviceUID) != 0) {
      Serial.print(F("Relay command not for this device (target: "));
      Serial.print(targetUid);
      Serial.println(F(") — ignored"));
      return;
    }
  }

  // Rate limit: reject commands arriving faster than the minimum cooldown
  // to prevent rapid toggling from stale queued Notes or route replays
  {
    static unsigned long lastRelayCommandMillis = 0;
    unsigned long now = millis();
    if (lastRelayCommandMillis != 0 && (now - lastRelayCommandMillis) < RELAY_COMMAND_COOLDOWN_MS) {
      Serial.println(F("Relay command rate-limited — too soon after last command"));
      return;
    }
    lastRelayCommandMillis = now;
  }

  // Handle monitor relay reset command from server first
  // Command format: { "relay_reset_sensor": 0-7 }
  // This is a standalone command that doesn't require relay/state fields
  if (!doc["relay_reset_sensor"].isNull()) {
    uint8_t sensorIdx = doc["relay_reset_sensor"].as<uint8_t>();
    if (sensorIdx < MAX_MONITORS) {
      resetRelayForMonitor(sensorIdx);
    }
    return;  // This is a complete command
  }
  
  // Command format for standard relay control:
  // {
  //   "relay": 1-4,           // Relay number (1-based)
  //   "state": true/false,    // ON/OFF
  //   "duration": 0,          // Optional: auto-off duration in seconds (0 = manual)
  //   "source": "server"      // Optional: source of command (server, client, alarm)
  // }

  if (doc["relay"].isNull() || doc["state"].isNull()) {
    Serial.println(F("Invalid relay command: missing relay or state"));
    return;
  }

  uint8_t relayNum = doc["relay"].as<uint8_t>();
  if (relayNum < 1 || relayNum > MAX_RELAYS) {
    Serial.print(F("Invalid relay number in command: "));
    Serial.println(relayNum);
    return;
  }

  // Convert from 1-based to 0-based
  relayNum = relayNum - 1;

  bool state = doc["state"].as<bool>();
  const char *source = doc["source"] | "unknown";
  
  Serial.print(F("Relay command received from "));
  Serial.print(source);
  Serial.print(F(": Relay "));
  Serial.print(relayNum + 1);
  Serial.print(F(" -> "));
  Serial.println(state ? "ON" : "OFF");

  // Activate/deactivate through unified helpers (which handle GPIO + bookkeeping)
  if (state) {
    uint8_t mask = 1 << relayNum;
    uint8_t monIdx = findMonitorForRelay(relayNum);
    uint32_t dur = doc["duration"] | (uint32_t)0;
    activateRelayForMonitor(monIdx, mask, RELAY_SRC_MANUAL, millis(), dur);
  } else {
    uint8_t mask = 1 << relayNum;
    uint8_t monIdx = findMonitorForRelay(relayNum);
    deactivateRelayForMonitor(monIdx, mask);
  }
}

static void triggerRemoteRelays(const char *targetClient, uint8_t relayMask, bool activate) {
  if (!targetClient || targetClient[0] == '\0' || relayMask == 0) {
    return;
  }

  if (!gNotecardAvailable) {
    Serial.println(F("Cannot trigger remote relays - notecard offline"));
    return;
  }

  // Send commands for each relay bit set in the mask
  for (uint8_t relayNum = 1; relayNum <= 4; ++relayNum) {
    uint8_t bit = relayNum - 1;
    if (relayMask & (1 << bit)) {
      J *req = notecard.newRequest("note.add");
      if (!req) {
        continue;
      }

      // Use relay_forward.qo — Route #1 delivers to server as relay_forward.qi,
      // then server re-issues via command.qo → Route #2 → target client relay.qi
      JAddStringToObject(req, "file", RELAY_FORWARD_OUTBOX_FILE);
      JAddBoolToObject(req, "sync", true);

      J *body = JCreateObject();
      if (!body) {
        JDelete(req);
        continue;
      }

      // Relay forwarding payload: server reads these fields and re-issues the command
      JAddStringToObject(body, "target", targetClient);
      JAddStringToObject(body, "client", gDeviceUID);
      JAddNumberToObject(body, "relay", relayNum);
      JAddBoolToObject(body, "state", activate);
      JAddStringToObject(body, "source", "client-alarm");
      
      JAddItemToObject(req, "body", body);
      
      bool queued = notecard.sendRequest(req);
      if (queued) {
        Serial.print(F("Queued relay command for client "));
        Serial.print(targetClient);
        Serial.print(F(": Relay "));
        Serial.print(relayNum);
        Serial.print(F(" -> "));
        Serial.println(activate ? "ON" : "OFF");
      } else {
        Serial.print(F("Failed to queue relay command for relay "));
        Serial.println(relayNum);
      }
    }
  }
}

// Check and deactivate relays that have exceeded their individual momentary timeout
// or the safety max-on timeout for MANUAL_RESET mode.
// Each relay is tracked independently via gRelayRuntime[].
// Why relay `r` is to go off now, or nullptr while it stays on: the time of a momentary relay
// is up, or the safety limit of one that stays on until it is reset, or the duration a manual
// command gave a relay that no monitor owns.
static const char *relayTimeUp(uint8_t r, unsigned long now) {
  if (!gRelayRuntime[r].active) {
    return nullptr;
  }
  const uint8_t monIdx = gRelayRuntime[r].ownerMonitor;
  const uint32_t elapsedMs = now - gRelayRuntime[r].activatedAt;
  if (monIdx < gConfig.monitorCount) {
    const MonitorConfig &cfg = gConfig.monitors[monIdx];

    // Check momentary mode timeout
    if (cfg.relayMode == RELAY_MODE_MOMENTARY) {
      uint16_t seconds = cfg.relayMomentarySeconds[r];
      if (seconds == 0) {
        seconds = DEFAULT_RELAY_MOMENTARY_SECONDS;
      }
      uint32_t durationMs = (uint32_t)seconds * 1000UL;
      if (elapsedMs >= durationMs) {
        return "momentary timeout";
      }
    }

    // Check manual-reset safety timeout (relayMaxOnSeconds or custom duration)
    if (cfg.relayMode == RELAY_MODE_MANUAL_RESET || gRelayRuntime[r].source == RELAY_SRC_MANUAL) {
      uint32_t limit = gRelayRuntime[r].customDurationSec;
      if (limit == 0) limit = cfg.relayMaxOnSeconds;
      if (limit > 0) {
        uint32_t elapsedSec = elapsedMs / 1000UL;
        if (elapsedSec >= limit) {
          return "safety max-on timeout";
        }
      }
    }
  } else if (gRelayRuntime[r].source == RELAY_SRC_MANUAL && gRelayRuntime[r].customDurationSec > 0) {
    // Ownerless manual relay with explicit duration — still honor the timeout
    uint32_t elapsedSec = elapsedMs / 1000UL;
    if (elapsedSec >= gRelayRuntime[r].customDurationSec) {
      return "manual duration timeout";
    }
  }
  return nullptr;
}

static void checkRelayMomentaryTimeout(unsigned long now) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    const char *reason = relayTimeUp(r, now);
    if (reason == nullptr) continue;

    uint8_t monIdx = gRelayRuntime[r].ownerMonitor;
    uint32_t elapsedMs = now - gRelayRuntime[r].activatedAt;
    bool hasOwner = (monIdx < gConfig.monitorCount);

    Serial.print(F("Relay "));
    Serial.print(r + 1);
    Serial.print(F(": "));
    Serial.print(reason);
    Serial.print(F(" after "));
    Serial.print(elapsedMs / 1000UL);
    Serial.print(F("s for monitor "));
    Serial.println(monIdx);

    // Deactivate the single relay
    if (hasOwner && gConfig.monitors[monIdx].relayTargetClient[0] != '\0') {
      triggerRemoteRelays(gConfig.monitors[monIdx].relayTargetClient, 1 << r, false);
    }
    deactivateRelayForMonitor(monIdx, 1 << r);

    // Send timeout notification through alarm pipeline for safety timeouts
    // (only when we have an owning monitor to route the alarm through)
    if (hasOwner && strcmp(reason, "safety max-on timeout") == 0) {
      sendAlarm(monIdx, "relay_timeout", gMonitorState[monIdx].currentValue);
    }
  }
}

// While a charger programming run holds loop() (up to a minute for its requests, and longer by
// what the writes of its journal to flash take: SolarManager::serviceChargerProgramming()),
// checkRelayMomentaryTimeout() does not run. The run calls this before each of its requests and
// while it rests (SolarManager::setChargerRunHook()): the output of a relay whose time is up
// goes off then. It is not called during a request, nor while the journal goes to flash, so it
// is the second line only: no run starts while a relay's time would run out before the run
// returns (relayTimeRunsOutDuringChargerRun()). The rest waits for checkRelayMomentaryTimeout(),
// which finds the relay still due and which serviceChargerProgramming() calls as soon as the
// run returns, with this once more: the command that switches a remote relay off and the alarm
// of a safety timeout, which go through the Notecard, and the relay's bookkeeping.
static void switchOffRelaysTimeUp() {
  const unsigned long now = millis();
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (gRelayState[r] && relayTimeUp(r, now) != nullptr) {
      setRelayState(r, false);
    }
  }
}

// How long a charger programming run can hold loop() at the longest, from the moment it is let
// start (sunsaver::runHoldLimitMs()): the limit on its requests, and what its journal takes to
// go to flash before the first of them and after the last. A write to flash has no limit of its
// own, and the run's hook is not called during one. The watchdog is the limit: the run feeds it
// before each request and in each rest and nowhere else, so flash that holds loop() for the
// watchdog's time ends in a restart of the client. A reset lets go of the relay outputs, and
// the client switches every relay off as it starts (initializeRelays()). The watchdog counts on
// an oscillator of its own, which may run slow by some percent: an eighth is allowed for that
// (CHARGER_RUN_WATCHDOG_MS). Where no watchdog runs (it did not start, or the board has none),
// this is an allowance and no limit, and a run that takes longer is dealt with as it returns
// (serviceChargerProgramming()).
#define CHARGER_RUN_WATCHDOG_MS (WATCHDOG_TIMEOUT_SECONDS * 1125UL)
#define CHARGER_RUN_HOLD_MS (sunsaver::runHoldLimitMs(CHARGER_RUN_WATCHDOG_MS))

// Whether the time of a relay runs out before a charger programming run that starts now can have
// returned (CHARGER_RUN_HOLD_MS, relayTimeUp()). The run then waits until
// checkRelayMomentaryTimeout() has switched that relay off, for two minutes or so: within a run,
// the hook (switchOffRelaysTimeUp()) runs between requests only. One request can hold loop() for
// twice the Modbus timeout and more (sunsaver::modbusRequestLimitMs()), 8.1 seconds at the
// longest timeout, and a write of the run's journal to flash for as long as the watchdog lets
// it. Relays go on in loop() alone, never while a run holds it. So where the watchdog runs, the
// time of no relay runs out while a run holds loop(): the run has returned by then, or the
// watchdog has restarted the client, which switches every relay off.
//
// That counts a relay whose output is off while its time still runs, too: hibernation switches
// the outputs off and leaves the rest to checkRelayMomentaryTimeout(), which sends the command
// that switches a remote relay off when the time is up. After hibernation, that command would
// otherwise wait for the run. In hibernation itself, where loop() does not call
// checkRelayMomentaryTimeout() and the outputs are off, only an output that is on holds the run,
// as a charger that waits for its restart should not wait any longer
// (serviceChargerProgramming()).
static bool relayTimeRunsOutDuringChargerRun() {
  const unsigned long now = millis();
  const bool hibernating = gPowerState == POWER_STATE_CRITICAL_HIBERNATE;
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if ((gRelayState[r] || !hibernating) && relayTimeUp(r, now + CHARGER_RUN_HOLD_MS) != nullptr) {
      return true;
    }
  }
  return false;
}

// Reset relay for a specific monitor (called from server manual reset command)
static void resetRelayForMonitor(uint8_t idx) {
  if (idx >= gConfig.monitorCount) {
    return;
  }
  
  const MonitorConfig &cfg = gConfig.monitors[idx];
  uint8_t activeMask = getMonitorActiveRelayMask(idx);
  
  if (activeMask != 0 && cfg.relayTargetClient[0] != '\0') {
    triggerRemoteRelays(cfg.relayTargetClient, activeMask, false);
    Serial.print(F("Manual relay reset for monitor "));
    Serial.println(idx);
  }
  deactivateRelayForMonitor(idx, activeMask);
}

// ============================================================================
// Clear Button Support (Physical Button to Clear All Relay Alarms)
// ============================================================================

// Initialize the clear button pin if configured
static void initializeClearButton() {
  if (gConfig.clearButtonPin < 0) {
    // Clear button disabled
    gClearButtonInitialized = false;
    return;
  }
  
  // Configure the button pin
  if (gConfig.clearButtonActiveHigh) {
    // Button is active HIGH - use INPUT (external pull-down required)
    pinMode(gConfig.clearButtonPin, INPUT);
  } else {
    // Button is active LOW - use INPUT_PULLUP (button connects to GND)
    pinMode(gConfig.clearButtonPin, INPUT_PULLUP);
  }
  
  gClearButtonInitialized = true;
  gClearButtonLastState = false;
  gClearButtonLastPressTime = 0;
  
  Serial.print(F("Clear button initialized on pin "));
  Serial.print(gConfig.clearButtonPin);
  Serial.println(gConfig.clearButtonActiveHigh ? F(" (active HIGH)") : F(" (active LOW with pullup)"));
}

// Check for clear button press (with debouncing)
static void checkClearButton(unsigned long now) {
  if (!gClearButtonInitialized || gConfig.clearButtonPin < 0) {
    return;
  }
  
  // Read the button state
  bool buttonPhysical = digitalRead(gConfig.clearButtonPin);
  bool buttonPressed = gConfig.clearButtonActiveHigh ? buttonPhysical : !buttonPhysical;
  
  // Debounce: only register state change after stable for CLEAR_BUTTON_DEBOUNCE_MS
  if (buttonPressed != gClearButtonLastState) {
    // State changed - reset the timer
    gClearButtonLastPressTime = now;
    gClearButtonLastState = buttonPressed;
    return;
  }
  
  // Button state is stable
  if (buttonPressed && (now - gClearButtonLastPressTime >= CLEAR_BUTTON_MIN_PRESS_MS)) {
    // Button has been held for minimum press time - trigger clear
    Serial.println(F("Clear button pressed - clearing all relay alarms"));
    addSerialLog("Clear button pressed - clearing all relay alarms");
    clearAllRelayAlarms();
    
    // Reset the timer to require release before next trigger
    gClearButtonLastPressTime = now;
    gClearButtonLastState = false;  // Require button release before next action
    
    // Wait for button release to prevent repeated triggers
    unsigned long releaseWaitStart = millis();
    while (millis() - releaseWaitStart < 2000) {  // Wait up to 2 seconds
      bool stillPressed = gConfig.clearButtonActiveHigh ? 
                          digitalRead(gConfig.clearButtonPin) : 
                          !digitalRead(gConfig.clearButtonPin);
      if (!stillPressed) {
        break;
      }
      delay(50);
    }
  }
}

// ============================================================================
// Front-Panel USER Button (BTN_USER) — manual hub.sync trigger
// ============================================================================
// On Arduino Opta the BTN_USER pin is the front-panel pushbutton (active LOW
// with internal pullup). A short press forces an immediate Notecard hub.sync
// so a field tech can pull pending config / relay commands from Notehub
// without waiting for the next inbound polling interval (which can be
// minutes-to-hours on solar/cellular). Throttled by USER_BUTTON_SYNC_COOLDOWN_MS
// to prevent button-mashing from spamming Notehub.

static void initializeUserButton() {
#ifdef BTN_USER
  pinMode(BTN_USER, INPUT_PULLUP);
  gUserButtonInitialized = true;
  gUserButtonLastState = false;
  gUserButtonChangeTime = 0;
  gUserButtonLastSyncTime = 0;
  Serial.println(F("USER button enabled (press to force hub.sync)"));
#endif
}

static void checkUserButton(unsigned long now) {
#ifdef BTN_USER
  if (!gUserButtonInitialized) return;

  // BTN_USER is active LOW with pullup
  bool pressedNow = (digitalRead(BTN_USER) == LOW);

  // Debounce: state must be stable for USER_BUTTON_DEBOUNCE_MS
  if (pressedNow != gUserButtonLastState) {
    if (gUserButtonChangeTime == 0) {
      gUserButtonChangeTime = now;
      return;
    }
    if (now - gUserButtonChangeTime < USER_BUTTON_DEBOUNCE_MS) {
      return;
    }
    // Stable transition
    gUserButtonLastState = pressedNow;
    gUserButtonChangeTime = 0;

    // Trigger on press (LOW edge), not on release
    if (pressedNow) {
      if (gUserButtonLastSyncTime != 0 &&
          (now - gUserButtonLastSyncTime) < USER_BUTTON_SYNC_COOLDOWN_MS) {
        unsigned long remaining =
            (USER_BUTTON_SYNC_COOLDOWN_MS - (now - gUserButtonLastSyncTime)) / 1000UL;
        Serial.print(F("USER button: hub.sync throttled ("));
        Serial.print(remaining);
        Serial.println(F("s remaining)"));
        return;
      }

      Serial.println(F("USER button pressed - forcing hub.sync"));
      addSerialLog("USER button hub.sync triggered");
      gUserButtonLastSyncTime = now;

      if (!gNotecardAvailable) {
        Serial.println(F("  (Notecard unavailable - sync deferred)"));
        return;
      }
      J *syncReq = notecard.newRequest("hub.sync");
      if (syncReq) {
        if (notecard.sendRequest(syncReq)) {
          Serial.println(F("  hub.sync command sent"));
        } else {
          Serial.println(F("  hub.sync command failed"));
        }
      }

      // Open a temporary continuous-mode service window so any inbound
      // notes that arrive during the next SERVICE_WINDOW_DURATION_MS are
      // delivered immediately (instead of waiting for the next periodic
      // inbound interval). Skipped on grid clients (already continuous)
      // and in low-power states (don't burn battery).
      openServiceWindow(now);
    }
  } else {
    gUserButtonChangeTime = 0;
  }
#else
  (void)now;
#endif
}

// ----------------------------------------------------------------------------
// Service window: temporarily switch the Notecard to continuous mode so any
// inbound notes that arrive during the window are delivered immediately.
// Used by the USER button to give a field tech a ~2 minute service window
// to push config changes from the server without waiting on the periodic
// inbound interval. No-op on grid clients (already continuous) and in
// low-power states (don't burn battery for convenience).
// ----------------------------------------------------------------------------
static void openServiceWindow(unsigned long now) {
  if (!gNotecardAvailable) return;
  // Grid clients are already continuous — nothing to do.
  if (!gConfig.solarPowered) return;
  // Don't burn battery in degraded power states.
  if (gPowerState >= POWER_STATE_ECO) {
    Serial.println(F("  Service window: skipped (power state degraded)"));
    return;
  }

  // If a window is already open, just extend it.
  if (gServiceWindowActive) {
    gServiceWindowUntil = now + SERVICE_WINDOW_DURATION_MS;
    Serial.print(F("  Service window extended to "));
    Serial.print(SERVICE_WINDOW_DURATION_MS / 60000UL);
    Serial.println(F(" min"));
    return;
  }

  J *req = notecard.newRequest("hub.set");
  if (!req) return;
  JAddStringToObject(req, "mode", "continuous");
  if (!notecard.sendRequest(req)) {
    Serial.println(F("  Service window: hub.set continuous failed"));
    return;
  }

  gServiceWindowActive = true;
  gServiceWindowUntil = now + SERVICE_WINDOW_DURATION_MS;
  Serial.print(F("  Service window opened: continuous mode for "));
  Serial.print(SERVICE_WINDOW_DURATION_MS / 60000UL);
  Serial.println(F(" min"));
  addSerialLog("Service window opened (continuous mode)");
}

static void checkServiceWindowExpiry(unsigned long now) {
  if (!gServiceWindowActive) return;
  if ((long)(now - gServiceWindowUntil) < 0) return;  // not yet expired

  // Restore periodic mode (matching configureNotecardHubMode logic for solar).
  if (gNotecardAvailable) {
    J *req = notecard.newRequest("hub.set");
    if (req) {
      int inboundMinutes = (gConfig.monitorCount == 0)
          ? AWAITING_CONFIG_SOLAR_INBOUND_MINUTES
          : SOLAR_INBOUND_INTERVAL_MINUTES;
      JAddStringToObject(req, "mode", "periodic");
      JAddIntToObject(req, "outbound", SOLAR_OUTBOUND_INTERVAL_MINUTES);
      JAddIntToObject(req, "inbound", inboundMinutes);
      notecard.sendRequest(req);
    }
  }
  gServiceWindowActive = false;
  gServiceWindowUntil = 0;
  Serial.println(F("Service window closed - restored periodic mode"));
  addSerialLog("Service window closed");
}

// Clear all relay alarms for all sensors (turn off all relays and reset state)
static void clearAllRelayAlarms() {
  bool anyCleared = false;
  
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (isMonitorRelayActive(i)) {
      resetRelayForMonitor(i);
      anyCleared = true;
    }
  }
  
  // Also turn off any locally controlled relays (including ownerless manual relays)
  for (uint8_t r = 0; r < MAX_RELAYS; ++r) {
    if (gRelayState[r] || gRelayRuntime[r].active) {
      setRelayState(r, false);
      gRelayRuntime[r] = {};  // Clear stale bookkeeping
      anyCleared = true;
    }
  }
  
  if (anyCleared) {
    Serial.println(F("All relay alarms cleared"));
  } else {
    Serial.println(F("No active relay alarms to clear"));
  }
}

// ============================================================================
// Serial Logging for Remote Debugging
// ============================================================================

static void addSerialLog(const char *message) {
  if (!message || strlen(message) == 0) {
    return;
  }

  SerialLogEntry &entry = gSerialLog.entries[gSerialLog.writeIndex];
  entry.timestamp = currentEpoch();
  
  // Truncate if necessary
  size_t len = strlen(message);
  if (len >= sizeof(entry.message)) {
    len = sizeof(entry.message) - 1;
  }
  memcpy(entry.message, message, len);
  entry.message[len] = '\0';

  gSerialLog.writeIndex = (gSerialLog.writeIndex + 1) % CLIENT_SERIAL_BUFFER_SIZE;
  if (gSerialLog.count < CLIENT_SERIAL_BUFFER_SIZE) {
    gSerialLog.count++;
  }
}

static void pollForSerialRequests() {
  // Check for serial log requests from server
  uint8_t processed = 0;
  while (processed < 5) {  // Cap iterations to avoid watchdog starvation
#ifdef TANKALARM_WATCHDOG_AVAILABLE
    #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
    #else
      IWatchdog.reload();
    #endif
#endif
    J *req = notecard.newRequest("note.get");
    if (!req) {
      return;
    }
    
    JAddStringToObject(req, "file", SERIAL_REQUEST_FILE);
    // Peek without deleting — delete only after the request is handled (crash safety).
    
    J *rsp = notecard.requestAndResponse(req);
    if (!rsp) {
      return;
    }

    J *body = JGetObject(rsp, "body");
    if (!body) {
      notecard.deleteResponse(rsp);
      break;
    }

    const char *request = JGetString(body, "request");
    if (request && strcmp(request, "send_logs") == 0) {
      DEBUG_PRINTLN(F("Serial log request received from server"));
      addSerialLog("Serial log request received");
      sendSerialAck("processing");
      sendSerialLogs();
      sendSerialAck("complete");
    }

    notecard.deleteResponse(rsp);
    // Consume the note now that it has been handled (or was an unrecognized/empty request).
    J *delReq = notecard.newRequest("note.get");
    if (delReq) {
      JAddStringToObject(delReq, "file", SERIAL_REQUEST_FILE);
      JAddBoolToObject(delReq, "delete", true);
      J *delRsp = notecard.requestAndResponse(delReq);
      if (delRsp) notecard.deleteResponse(delRsp);
    }
    processed++;
  }
}

static void sendSerialAck(const char *status) {
  J *req = notecard.newRequest("note.add");
  if (!req) {
    return;
  }

  JAddStringToObject(req, "file", SERIAL_ACK_OUTBOX_FILE);
  JAddBoolToObject(req, "sync", true);

  J *body = JCreateObject();
  if (!body) {
    JDelete(req);
    return;
  }

  JAddStringToObject(body, "client", gDeviceUID);
  JAddStringToObject(body, "status", status);
  JAddItemToObject(req, "body", body);

  bool queued = notecard.sendRequest(req);
  if (queued) {
    DEBUG_PRINT(F("Sent serial ack: "));
    DEBUG_PRINTLN(status);
  }
}

static void sendSerialLogs() {
  if (gSerialLog.count == 0) {
    DEBUG_PRINTLN(F("No serial logs to send"));
    return;
  }

  // Create a note with an array of log entries
  J *req = notecard.newRequest("note.add");
  if (!req) {
    return;
  }

  // Send serial logs as plain .qo — Notehub Route delivers to server
  JAddStringToObject(req, "file", SERIAL_LOG_FILE);
  JAddBoolToObject(req, "sync", true);

  J *body = JCreateObject();
  if (!body) {
    JDelete(req);
    return;
  }

  JAddStringToObject(body, "client", gDeviceUID);

  J *logsArray = JCreateArray();
  if (!logsArray) {
    JDelete(body);
    JDelete(req);
    return;
  }

  // Add most recent logs from circular buffer (limit to 20)
  uint8_t startIdx = (gSerialLog.count < CLIENT_SERIAL_BUFFER_SIZE) ? 0 : gSerialLog.writeIndex;
  uint8_t sentCount = 0;
  uint8_t startOffset = (gSerialLog.count > 20) ? (gSerialLog.count - 20) : 0;
  
  for (uint8_t i = startOffset; i < gSerialLog.count && sentCount < 20; ++i) {  // Limit to 20 most recent logs
    uint8_t idx = (startIdx + i) % CLIENT_SERIAL_BUFFER_SIZE;
    SerialLogEntry &entry = gSerialLog.entries[idx];
    
    if (entry.message[0] == '\0') {
      continue;
    }

    J *logEntry = JCreateObject();
    if (!logEntry) {
      break;
    }

    JAddNumberToObject(logEntry, "timestamp", entry.timestamp);
    JAddStringToObject(logEntry, "message", entry.message);
    JAddItemToArray(logsArray, logEntry);
    sentCount++;
  }

  JAddItemToObject(body, "logs", logsArray);
  JAddItemToObject(req, "body", body);

  bool queued = notecard.sendRequest(req);
  if (queued) {
    DEBUG_PRINT(F("Sent "));
    DEBUG_PRINT(sentCount);
    DEBUG_PRINTLN(F(" serial logs to server"));
  } else {
    DEBUG_PRINTLN(F("Failed to queue serial logs"));
  }
}

// ============================================================================
// Location Request Handling
// ============================================================================
// Server can request the client's GPS location (e.g., for NWS weather lookup during calibration)
// Client responds with location via cell tower triangulation (low power)

static void pollForLocationRequests() {
  // Check for location requests from server
  J *req = notecard.newRequest("note.get");
  if (!req) {
    return;
  }
  
  JAddStringToObject(req, "file", LOCATION_REQUEST_FILE);
  // Peek without deleting — delete only after the location response has been sent (crash safety).
  
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    return;
  }

  J *body = JGetObject(rsp, "body");
  if (!body) {
    notecard.deleteResponse(rsp);
    return;
  }

  const char *request = JGetString(body, "request");
  if (request && strcmp(request, "get_location") == 0) {
    Serial.println(F("Location request received from server"));
    
    // Fetch location and send response
    float latitude = 0.0f, longitude = 0.0f;
    bool hasLocation = fetchNotecardLocation(latitude, longitude);
    
    // Send location response — plain .qo, Notehub Route delivers to server
    J *respReq = notecard.newRequest("note.add");
    if (respReq) {
      JAddStringToObject(respReq, "file", LOCATION_RESPONSE_FILE);
      JAddBoolToObject(respReq, "sync", true);
      
      J *respBody = JCreateObject();
      if (respBody) {
        JAddStringToObject(respBody, "client", gDeviceUID);
        if (hasLocation) {
          JAddNumberToObject(respBody, "lat", latitude);
          JAddNumberToObject(respBody, "lon", longitude);
          JAddBoolToObject(respBody, "valid", true);
        } else {
          JAddBoolToObject(respBody, "valid", false);
          JAddStringToObject(respBody, "error", "Location unavailable");
        }
        JAddItemToObject(respReq, "body", respBody);
        
        if (notecard.sendRequest(respReq)) {
          Serial.println(F("Location response sent to server"));
        } else {
          Serial.println(F("Failed to send location response"));
        }
      }
    }
  }

  notecard.deleteResponse(rsp);
  // Consume the note now that the request has been handled (or was unrecognized/empty).
  J *delReq = notecard.newRequest("note.get");
  if (delReq) {
    JAddStringToObject(delReq, "file", LOCATION_REQUEST_FILE);
    JAddBoolToObject(delReq, "delete", true);
    J *delRsp = notecard.requestAndResponse(delReq);
    if (delRsp) notecard.deleteResponse(delRsp);
  }
}

// ============================================================================
// Server-Requested Sync (Phase 3: Sync-on-Demand)
// ============================================================================
// The server can send a "sync" command via command.qo → sync_request.qi to
// force this client to perform an immediate Notecard sync (hub.sync).
// This is critical for low-signal clients where inbound notes are stuck
// "Pending sync to Notecard" — the forced sync increases the chance of
// pulling pending config/relay notes through a marginal cellular link.

static void pollForSyncRequests() {
  J *req = notecard.newRequest("note.get");
  if (!req) return;

  JAddStringToObject(req, "file", SYNC_REQUEST_FILE);
  // Peek without deleting — delete only after the sync has been initiated (crash safety).

  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) return;

  J *body = JGetObject(rsp, "body");
  if (!body) {
    notecard.deleteResponse(rsp);
    return;
  }

  const char *request = JGetString(body, "request");
  bool handled = (request && strcmp(request, "sync") == 0);
  notecard.deleteResponse(rsp);

  if (handled) {
    Serial.println(F("Sync request received from server — forcing hub.sync"));
    addSerialLog("Server-requested hub.sync initiated");

    // Execute hub.sync to force immediate Notecard sync with Notehub
    J *syncReq = notecard.newRequest("hub.sync");
    if (syncReq) {
      if (notecard.sendRequest(syncReq)) {
        Serial.println(F("hub.sync command sent to Notecard"));
      } else {
        Serial.println(F("hub.sync command failed"));
      }
    }
  }

  // Consume the note now that the sync has been initiated (or it was an unrecognized note).
  J *delReq = notecard.newRequest("note.get");
  if (delReq) {
    JAddStringToObject(delReq, "file", SYNC_REQUEST_FILE);
    JAddBoolToObject(delReq, "delete", true);
    J *delRsp = notecard.requestAndResponse(delReq);
    if (delRsp) notecard.deleteResponse(delRsp);
  }
}

// ============================================================================
// Server-Requested Telemetry Update (dashboard "Update" button)
// ============================================================================
// The server can send a "telemetry" command via command.qo → telemetry_request.qi
// to ask this client for a fresh sensor reading right now. The client takes a
// new reading via sampleMonitors(), force-publishes each enabled monitor (so the
// note is sent even if the value has not crossed the change threshold), then
// forces hub.sync so the fresh reading reaches Notehub immediately instead of
// waiting for the next outbound sync window (up to 6 hours on solar/periodic).
#define TELEMETRY_REQUEST_COOLDOWN_MS 30000UL  // ignore duplicate requests within 30s

static void pollForTelemetryRequests() {
  J *req = notecard.newRequest("note.get");
  if (!req) return;

  JAddStringToObject(req, "file", TELEMETRY_REQUEST_FILE);
  // Peek without deleting — delete only after the request has been honored.

  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) return;

  J *body = JGetObject(rsp, "body");
  if (!body) {
    notecard.deleteResponse(rsp);
    return;
  }

  const char *request = JGetString(body, "request");
  bool handled = (request && strcmp(request, "telemetry") == 0);
  notecard.deleteResponse(rsp);

  if (handled) {
    unsigned long now = millis();
    if (gLastTelemetryRequestHandledMillis != 0 &&
        (now - gLastTelemetryRequestHandledMillis) < TELEMETRY_REQUEST_COOLDOWN_MS) {
      Serial.println(F("Telemetry request received but within cooldown — skipping fresh read"));
      addSerialLog("Telemetry request throttled by cooldown");
    } else {
      gLastTelemetryRequestHandledMillis = now;
      Serial.println(F("Telemetry request received from server — taking fresh reading"));
      addSerialLog("Server-requested telemetry update initiated");

      // Phase 1: take fresh sensor readings (also publishes any change-driven notes).
      sampleMonitors();

      // Phase 2: force-publish each enabled monitor regardless of change threshold so
      // the dashboard always sees current values within seconds. The last call passes
      // syncNow=true to trigger an immediate hub.sync via publishNote().
      uint8_t lastIdx = 0xFF;
      for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
        if (gConfig.monitors[i].enableServerUpload && !gMonitorState[i].sensorFailed) {
          lastIdx = i;
        }
      }
      if (lastIdx != 0xFF) {
        for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
          if (!gConfig.monitors[i].enableServerUpload || gMonitorState[i].sensorFailed) continue;
          sendTelemetry(i, "ondemand", (i == lastIdx));
          // Update lastReportedValue so the next change-driven publish doesn't
          // fire immediately for the same value.
          gMonitorState[i].lastReportedValue = gMonitorState[i].currentValue;
        }
      } else {
        // No enabled monitors — still force a hub.sync so the request log goes out.
        J *syncReq = notecard.newRequest("hub.sync");
        if (syncReq) notecard.sendRequest(syncReq);
      }
    }
  }

  // Consume the note now that the request has been honored (or was unrecognized).
  J *delReq = notecard.newRequest("note.get");
  if (delReq) {
    JAddStringToObject(delReq, "file", TELEMETRY_REQUEST_FILE);
    JAddBoolToObject(delReq, "delete", true);
    J *delRsp = notecard.requestAndResponse(delReq);
    if (delRsp) notecard.deleteResponse(delRsp);
  }
}

// ============================================================================
// Analog Vin Voltage Divider Reading
// ============================================================================

/**
 * Read actual battery voltage via an external voltage divider on an Opta analog input.
 *
 * Wiring: Battery+ --> R1 --> Analog Pin --> R2 --> GND
 * The ADC reads the divided voltage; we reverse the ratio to get battery voltage.
 *
 * Takes 8 samples with 2ms settling delay between each (same pattern as readMonitorSensor).
 * Total time: ~16ms — negligible power cost.
 *
 * @return Battery voltage in volts, or 0.0 if Vin monitor is disabled or ratio is invalid.
 */
static float readVinDividerVoltage() {
  if (!gConfig.vinMonitor.enabled) return 0.0f;

  float ratio = vinDividerRatio(&gConfig.vinMonitor);
  if (ratio <= 0.0f) return 0.0f;

  uint8_t pin = gConfig.vinMonitor.analogPin;
  if (pin > 7) return 0.0f;

  // Multi-sample averaging: 8 samples with 2ms settling delay
  float total = 0.0f;
  const uint8_t samples = 8;
  for (uint8_t i = 0; i < samples; ++i) {
    int raw = analogRead(pin);
    float pinVoltage = (float)raw / VIN_MONITOR_ADC_MAX * VIN_MONITOR_ADC_REF_VOLTAGE;
    total += pinVoltage;
    delay(2);
  }
  float avgPinVoltage = total / samples;

  // Reverse the divider ratio to get actual battery voltage
  float batteryVoltage = avgPinVoltage / ratio;

  if (batteryVoltage > 0.5f) {  // Filter out noise when nothing is connected
    Serial.print(F("Vin divider: pin="));
    Serial.print(avgPinVoltage, 2);
    Serial.print(F("V -> battery="));
    Serial.print(batteryVoltage, 2);
    Serial.println(F("V"));
  }

  return batteryVoltage;
}

// ============================================================================
// Notecard Location Fetching (Cell Tower Triangulation)
// ============================================================================
// Fetches the device's location from the Notecard using cell tower triangulation
// This is much lower power than GPS and provides approximate location for weather lookups

static bool fetchNotecardLocation(float &latitude, float &longitude) {
  // First, request a location fix using cell tower triangulation
  J *req = notecard.newRequest("card.location");
  if (!req) {
    Serial.println(F("Failed to create card.location request"));
    return false;
  }
  
  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) {
    Serial.println(F("No response from card.location"));
    return false;
  }
  
  // Check for error response
  const char *err = JGetString(rsp, "err");
  if (err && strlen(err) > 0) {
    // Location may not be available yet (device just powered on, no cell signal, etc.)
    Serial.print(F("card.location: "));
    Serial.println(err);
    notecard.deleteResponse(rsp);
    return false;
  }
  
  // Extract latitude and longitude
  // Response format: { "lat": 38.8894, "lon": -77.0352, "status": "GPS,WiFi,Triangulated", ... }
  double lat = JGetNumber(rsp, "lat");
  double lon = JGetNumber(rsp, "lon");
  const char *status = JGetString(rsp, "status");
  
  notecard.deleteResponse(rsp);
  
  // Validate coordinates (must be non-zero and in valid range)
  if (lat == 0.0 && lon == 0.0) {
    Serial.println(F("card.location: No valid coordinates"));
    return false;
  }
  
  if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) {
    Serial.println(F("card.location: Coordinates out of range"));
    return false;
  }
  
  latitude = (float)lat;
  longitude = (float)lon;
  
  Serial.print(F("Location: "));
  Serial.print(latitude, 4);
  Serial.print(F(", "));
  Serial.print(longitude, 4);
  if (status) {
    Serial.print(F(" ("));
    Serial.print(status);
    Serial.print(F(")"));
  }
  Serial.println();

  return true;
}

// ============================================================================
// Diagnostics
// ============================================================================

/**
 * Sleep for the given duration in milliseconds, kicking the watchdog in
 * safe-sized chunks so a long sleep cannot trigger a hardware reset.
 *
 * On Mbed/Opta: uses rtos::ThisThread::sleep_for() in chunks of at most
 * half the watchdog timeout (15 s default).
 * On other platforms: falls back to delay().
 */
static void safeSleep(unsigned long ms) {
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
  const unsigned long maxChunk = (WATCHDOG_TIMEOUT_SECONDS * 1000UL) / 2;
  unsigned long remaining = ms;
  while (remaining > 0) {
    unsigned long chunk = (remaining > maxChunk) ? maxChunk : remaining;
    rtos::ThisThread::sleep_for(std::chrono::milliseconds(chunk));
    #ifdef TANKALARM_WATCHDOG_AVAILABLE
      mbedWatchdog.kick();
    #endif
    remaining -= chunk;
  }
#else
  // Non-Mbed fallback: chunked sleep with watchdog kick to avoid WDT reset
  if (ms == 0) return;
  #ifdef TANKALARM_WATCHDOG_AVAILABLE
    const unsigned long maxChunk = (WATCHDOG_TIMEOUT_SECONDS * 1000UL) / 2;
  #else
    const unsigned long maxChunk = ms;
  #endif
  unsigned long remaining = ms;
  while (remaining > 0) {
    unsigned long chunk = (remaining > maxChunk) ? maxChunk : remaining;
    delay(chunk);
    #ifdef TANKALARM_WATCHDOG_AVAILABLE
      IWatchdog.reload();
    #endif
    remaining -= chunk;
  }
#endif
}

/**
 * Get current free heap bytes for field diagnostics.
 * Delegates to the shared tankalarm_freeRam() implementation.
 */
static uint32_t freeRam() { return tankalarm_freeRam(); }

// ============================================================================
// Health Telemetry (optional, behind TANKALARM_HEALTH_TELEMETRY_ENABLED flag)
// ============================================================================
#ifdef TANKALARM_HEALTH_TELEMETRY_ENABLED
/**
 * Send a lightweight health status note to Notehub for field diagnosis.
 * Includes: heap stats, uptime, power state, notecard comm health,
 * storage availability, and firmware version.
 *
 * Bandwidth footprint: ~200 bytes per note, sent at HEALTH_TELEMETRY_INTERVAL_MS.
 * No impact on normal operation when TANKALARM_HEALTH_TELEMETRY_ENABLED is not defined.
 */
static void sendHealthTelemetry() {
  if (!gNotecardAvailable) return;

  TankAlarmHealthSnapshot snap = tankalarm_collectHealthSnapshot();
  snap.heapMinFreeBytes = gHeapMinFreeBytes;
  snap.notecardCommErrors = gNotecardCommErrorCount;
  snap.storageWriteErrors = gStorageWriteErrorCount;
  snap.storageAvailable = isStorageAvailable();

  JsonDocument doc;
  doc["heap_free"] = snap.heapFreeBytes;
  doc["heap_min_free"] = (snap.heapMinFreeBytes == UINT32_MAX) ? 0 : snap.heapMinFreeBytes;
  doc["uptime_s"] = snap.uptimeSeconds;
  doc["power_state"] = (uint8_t)gPowerState;
  doc["power_state_name"] = getPowerStateDescription(gPowerState);
  doc["battery_v"] = roundTo(gEffectiveBatteryVoltage, 2);
  doc["notecard_errors"] = snap.notecardCommErrors;
  doc["storage_errors"] = snap.storageWriteErrors;
  doc["storage_ok"] = snap.storageAvailable;
  doc["fw_version"] = FIRMWARE_VERSION;

  // I2C bus health counters
  doc["i2c_cl_err"] = gCurrentLoopI2cErrors;
  doc["i2c_bus_recover"] = gI2cBusRecoveryCount;
  // v2.0.46 A0602 current-loop diagnostics (daily window): valid-read count, over-range/garbage
  // rejections, last fault code (see ClFaultReason), and last read-burst duration (us) so the
  // shared-bus health and the per-op 400kHz window's effect are observable in Notehub.
  doc["cl_ok"] = gCurrentLoopReadsOk;
  doc["cl_or"] = gCurrentLoopOverRange;
  doc["cl_fault"] = gLastClFaultReason;
  doc["cl_dur_us"] = gLastClBurstMicros;

  // Include solar data if available
  if (gSolarManager.isEnabled()) {
    doc["solar_enabled"] = true;
  }

  // Include monitor count for fleet visibility
  uint8_t activeMonitors = 0;
  for (uint8_t i = 0; i < gConfig.monitorCount; i++) {
    if (gConfig.monitors[i].sensorInterface != SENSOR_DIGITAL ||
        gConfig.monitors[i].primaryPin >= 0) {
      activeMonitors++;
    }
  }
  doc["monitors"] = activeMonitors;

  // Include startup I2C scan results (first report only) — 3.2.5
  if (!gStartupScanReported) {
    doc["scan_nc"] = gStartupNotecardFound;           // Notecard found at boot?
    doc["scan_cl"] = gStartupCurrentLoopFound;        // Current loop (A0602) found?
    doc["scan_retries"] = gStartupScanRetries;        // Retry attempts used
    doc["scan_unexpected"] = gStartupUnexpectedDevices; // Unexpected I2C devices
    gStartupScanReported = true;
  }

  publishNote(HEALTH_FILE, doc, false);

  DEBUG_PRINTLN(F("Health telemetry sent"));
}
#endif // TANKALARM_HEALTH_TELEMETRY_ENABLED
