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

// The solar-only state kept on flash: its fields, its JSON text, and what a running client takes
// from a stored copy (no Arduino deps; host-tested in tests/host/solar_state)
#include "TankAlarm_SolarState.h"

// Whether the Notecard still gets through to Notehub, and what to ask of it when it does not (no
// Arduino deps; host-tested in tests/host/notecard_link)
#include "TankAlarm_NotecardLink.h"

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
// S-T01/CL-4: Clear Relay by stable sensor number; pure decisions, host-tested in tests/host/relay_command
#include "TankAlarm_RelayCommand.h"
#include <memory>
#include <math.h>
#include <string.h>
// The solar panel's watch: the day's panel figures and the time without sun (host-tested in
// tests/host/panel_day). It needs ArduinoJson, so the Common header does not include it.
#include <TankAlarm_PanelDay.h>
// The solar charger's own faults, the cut-off of its LOAD output and its counters (host-tested in
// tests/host/charger_watch). It needs ArduinoJson too.
#include <TankAlarm_ChargerWatch.h>
// The SunSaver's own log of its last 30 days or so (host-tested in tests/host/charger_log).
#include <TankAlarm_ChargerLog.h>

// POSIX-compliant standard library headers
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>

// Forward-declare FluidType so Arduino's auto-generated function prototypes
// (inserted near the top of the .ino) can reference it before its definition below.
enum FluidType : uint8_t;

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

// A "ClientConfig.h" file in this sketch folder sets compile-time defaults
// (e.g. #define DEFAULT_PRODUCT_UID "com.company.product:project").
// A new client needs the product UID from here: without one its Notecard belongs to no Notehub
// project, so the client reaches no server that could send it one. A configuration from the
// server's page can name another later.
#if __has_include("ClientConfig.h")
  #include "ClientConfig.h"
#endif

#ifndef DEFAULT_PRODUCT_UID
#define DEFAULT_PRODUCT_UID ""  // Set in ClientConfig.h
#endif

// CL-4: grid-powered inbound poll interval (config.qi, relay.qi, serial/location requests). A bench
// build may shorten it from ClientConfig.h, e.g. #define GRID_INBOUND_INTERVAL_MS 60000UL, to test
// Clear Relay without 10-minute waits; field builds keep 10 minutes.
#ifndef GRID_INBOUND_INTERVAL_MS
#define GRID_INBOUND_INTERVAL_MS 600000UL
#endif
// Each poll reads one relay.qi note, and a command within RELAY_COMMAND_COOLDOWN_MS of the last one
// is dropped, so a faster poll would lose the second OFF of a multi-relay clear.
#if GRID_INBOUND_INTERVAL_MS < (2UL * RELAY_COMMAND_COOLDOWN_MS)
#error "GRID_INBOUND_INTERVAL_MS must be at least 2 x RELAY_COMMAND_COOLDOWN_MS"
#endif

// SOLAR_OUTBOUND_INTERVAL_MINUTES and SOLAR_INBOUND_INTERVAL_MINUTES
// are defined in TankAlarm_Config.h (via TankAlarm_Common.h)

#ifndef CLIENT_CONFIG_PATH
#define CLIENT_CONFIG_PATH "/client_config.json"
#endif
// The largest config file a start loads (loadConfigFromFlash()), and so the largest one
// saveConfigToFlash() writes. When this was set, a monitor took 1.0 to 1.2 KB of the file as a
// site is set up, MAX_MONITORS of them with the rest 9 to 11 KB, and with every text and number
// at its longest the file had 15.8 KB. The rest of the limit is room for keys added later.
// tests/host/client_config prints the sizes as they are now, and fails when the longest config
// is no longer saved and loaded.
#ifndef CLIENT_CONFIG_MAX_BYTES
#define CLIENT_CONFIG_MAX_BYTES 32768
#endif

// Persisted record of the firmware build sequence that last booted on this device.
// Compared on boot to FIRMWARE_BUILD_SEQ to detect a just-installed firmware (OTA or USB)
// and trigger an immediate confirmation telemetry sync. Lives on the app data partition.
#ifndef FIRMWARE_MARKER_FILE
#define FIRMWARE_MARKER_FILE "/cfg/fw_marker.json"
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

// A note that its sender asks to keep (publishNote()'s `keep`: one that is told once, and counts
// as told as soon as the buffer has it) carries this mark after its sync flag in the buffer. Where
// the buffer is full, pruneNoteBufferIfNeeded() keeps such notes before it keeps the newest of the
// others: the newest NOTE_BUFFER_KEPT_BYTES of them, NOTE_BUFFER_KEPT_NOTES notes at most. So the
// readings that a client goes on buffering, while its Notecard stays away, do not push out the one
// alarm that tells of a fault. More of them than that go as other notes do, the oldest first.
#ifndef NOTE_BUFFER_KEEP_MARK
#define NOTE_BUFFER_KEEP_MARK 'k'
#endif

#ifndef NOTE_BUFFER_KEPT_BYTES
#define NOTE_BUFFER_KEPT_BYTES 4096
#endif

#ifndef NOTE_BUFFER_KEPT_NOTES
#define NOTE_BUFFER_KEPT_NOTES 16
#endif

// A pass of flushBufferedNotes() that could not take the notes it sent out of the buffer leaves
// them to be sent again by the next pass. So that a fault that stays does not send them again at
// every publish, the flush then waits: NOTE_FLUSH_RETRY_MS after the first such pass, twice as long
// after each one that follows, NOTE_FLUSH_RETRY_MAX_MS at most. Once a wait is over, loop() makes
// the next pass (flushBufferedNotesAfterWait()).
// Notes also wait in the buffer where no pass failed: a note was buffered, a pass left some (more
// than one pass sends, or notes the Notecard refused), a flush could not make its pass (a buffer
// left only in its .tmp could not be put back in place, a look at the buffer failed, or it or its
// rewrite did not open), or the client has started. loop() then makes the next pass as well
// (scheduleNoteFlushRetry()): NOTE_FLUSH_RETRY_START_MS after a start, and otherwise twice as long
// as the time before, NOTE_FLUSH_RETRY_MAX_MS at most. A pass that sent notes and stopped at its
// limit brings the next to NOTE_FLUSH_RETRY_MS from then, and a note that is buffered brings it
// there at the latest; neither makes the time the next doubles from shorter. A note does not bring
// it forward after a start, nor where the next pass after a note brought it forward sent none (the
// Notecard refuses notes as they come), until a pass sends one or no note waits. Every rewrite
// wears the folder's blocks on the flash: for a note the Notecard keeps refusing, buffered where no
// pass was due, these passes rewrite the buffer 17 times in the ten days after it where no other
// note comes (13 where the pass a start makes is due then, more where the client starts again in
// those days, once an hour at most where it keeps restarting), as often (once more at most) where
// the Notecard refuses every note as it comes, and once more at most for each pass that other notes
// bring. The flushes that a publish that goes through and the Notecard's return make, and the prune
// of a full buffer, rewrite it as well, as they did before these passes. That retry holds no flush
// back, and is held back by the wait above, which it leaves as it is.
#ifndef NOTE_FLUSH_RETRY_MS
#define NOTE_FLUSH_RETRY_MS 300000UL  // 5 minutes
#endif
#ifndef NOTE_FLUSH_RETRY_MAX_MS
#define NOTE_FLUSH_RETRY_MAX_MS 86400000UL  // 24 hours
#endif
#ifndef NOTE_FLUSH_RETRY_START_MS
#define NOTE_FLUSH_RETRY_START_MS 3600000UL  // 1 hour
#endif

// How often the start reads a saved configuration that is there and does not read, and how long
// it waits in between, before it runs on the defaults (which are then not saved).
#ifndef CONFIG_LOAD_ATTEMPTS
#define CONFIG_LOAD_ATTEMPTS 3
#endif
#ifndef CONFIG_LOAD_RETRY_MS
#define CONFIG_LOAD_RETRY_MS 100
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

#ifndef CURRENT_LOOP_GATED_SETTLE_MS
// Minimum inter-sample settle (ms) for power-gated 4-20mA reads. The A0602 current-loop ADC
// needs time to deliver a fresh conversion after the channel is selected; the validated
// standalone gating test (P1_Transistor_Gating_Test) sampled at 300ms and read correctly,
// while a too-small configured delay returns stale/constant values that look like a pegged
// reading. When gating is on, the effective settle is floored to this value.
#define CURRENT_LOOP_GATED_SETTLE_MS 300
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
// Volts at the battery, as the SunSaver measures them or the Vin divider does. (Up to v2.7.1 the
// SunSaver's voltages were read 3.3 % too low, SS_SCALE_VOLTAGE_12V, so that with it the states
// began 0.4 V above these numbers and ended as much above the ones below.)
// A SunSaver switches its LOAD output off at 11.5 V as it leaves the factory, and on again at
// 12.6 V. A client that runs from LOAD is switched off with it, at the voltage at which
// CRITICAL_HIBERNATE would begin: it goes on reading its tanks until then, as LOW_POWER does, and
// what tells of the battery before that are the charger's alarms (BATTERY_VOLTAGE_CRITICAL,
// TankAlarm_ChargerWatch.h). CRITICAL_HIBERNATE is for a client that runs from the battery itself.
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

// The Notecard's own intervals on solar power in the power states that save energy
// (notecardInboundMinutes(), notecardOutboundMinutes(); CRITICAL_HIBERNATE has LOW_POWER's).
// Outbound: how far apart its syncs of notes that were sent without a sync of their own come
// (hub.set "outbound", SOLAR_OUTBOUND_INTERVAL_MINUTES).
#ifndef POWER_ECO_OUTBOUND_MULTIPLIER
#define POWER_ECO_OUTBOUND_MULTIPLIER      2    // 2x slower (e.g., 12h instead of 6h)
#endif
#ifndef POWER_LOW_OUTBOUND_MULTIPLIER
#define POWER_LOW_OUTBOUND_MULTIPLIER      4    // 4x slower (e.g., 24h instead of 6h)
#endif

// Inbound: how far apart its check-ins with Notehub for notes from the server come (hub.set
// "inbound", SOLAR_INBOUND_INTERVAL_MINUTES). Each check-in is a session of the modem, which costs
// energy. The client's own reads of what the Notecard holds cost no radio time, so loop() makes
// them at the same pace in every power state but CRITICAL_HIBERNATE, which reads its configuration
// and nothing else: a note from the server is acted on within one Notecard interval and one read
// interval of reaching Notehub, as long as when the reads were slowed instead.
#ifndef POWER_ECO_INBOUND_MULTIPLIER
#define POWER_ECO_INBOUND_MULTIPLIER       4    // 4x slower (4h instead of 1h)
#endif
#ifndef POWER_LOW_INBOUND_MULTIPLIER
#define POWER_LOW_INBOUND_MULTIPLIER       12   // 12x slower (12h instead of 1h)
#endif

// How long the power state has to ask for other intervals before the Notecard is given them
// (followPowerStateWithNotecard()): a state that comes and goes sooner changes nothing on the
// Notecard.
#ifndef NOTECARD_INTERVAL_HOLD_MS
#define NOTECARD_INTERVAL_HOLD_MS          1800000UL  // 30 minutes
#endif

// Awaiting-config inbound poll interval (grid mode, software poll only)
// Used while awaitingConfiguration() (no monitors and no solar charger): the device is
// unconfigured and needs to receive its first config from the server as quickly as possible.
#ifndef AWAITING_CONFIG_INBOUND_INTERVAL_MS
#define AWAITING_CONFIG_INBOUND_INTERVAL_MS  60000UL  // 1 minute
#endif

// Awaiting-config Notecard inbound interval (solar/periodic mode only)
// Overrides SOLAR_INBOUND_INTERVAL_MINUTES while awaitingConfiguration() so the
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

// Readings of the battery in a row that have to ask for a change of the power state before it is
// made (updatePowerState()). Readings, not passes of loop(): one reading is looked at many times.
#ifndef POWER_STATE_DEBOUNCE_COUNT
#define POWER_STATE_DEBOUNCE_COUNT         3
#endif

// Readings of the battery that are judged as those of a client in NORMAL are, by the limits below
// which the states begin alone, after a configuration that changed a setting by which the client
// came into the power state that it is in (startBatteryWatchOver()), or fewer: a change to a
// worse state ends them, and so does NORMAL (changePowerState()). Three rows of readings: one or
// two that are wrong still leave a row.
#ifndef POWER_STATE_AFRESH_READINGS
#define POWER_STATE_AFRESH_READINGS        (3 * POWER_STATE_DEBOUNCE_COUNT)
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
                              // (without effect for a digital sensor)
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
  char deviceUid[32];   // Device UID (e.g., dev:...)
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
  bool lastLoopPowerOk;         // result of the last loop power-up (v2.1.0: DAC loop-power config)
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
  uint8_t clFault;               // 4-20 mA: what is wrong with this sensor's last reading (ClFaultReason)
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
#define SOLAR_ALARM_MIN_INTERVAL_MS 3600000UL  // Min 1 hour between same solar alarm
// The alarms of SolarManager::checkAlerts() as they went out (noteSolarAlert()): which kinds did
// within the last hour, a bit for each by its number, and when. And whether a text was asked for a
// critical battery since the battery was last at its low limit or above.
#define SOLAR_ALERT_KINDS 16  // every kind's number (SolarAlertType) is below this
static uint16_t gSolarAlarmSent = 0;
static uint32_t gSolarAlarmMillis[SOLAR_ALERT_KINDS];
static bool gSolarCriticalTold = false;

// What the charger knows beside the four values of a poll (TankAlarm_ChargerWatch.h): which of its
// registers are read next, and what they say of LOAD's cut-off, its faults, the amp hours, the
// panel's sweep and its temperatures. In RAM only: the charger itself keeps the day's faults through
// a restart of the client, and the report names the hours that its amp hours are of.
static charger::Rounds gChargerRounds;
static charger::Watch gChargerWatch;
// The last reading of the charger that went to them, by the time it was taken. A good one that the
// solar reader holds and that is not this one is of the reader's start: see noteChargerStartRead().
static uint32_t gChargerReadMillis = 0;
// The mark of this run of the client in the charger's alarms and in its part of the daily report
// (chargerRun()): 0 until the first of them is made. And the run's number in the client's count of its
// runs, which is made with the mark and goes with it (chargerRunNumber()): 0 where there is none.
static uint32_t gChargerRun = 0;
static uint32_t gChargerRunNumber = 0;
// The charger's own log of its days (TankAlarm_ChargerLog.h): the client's copy of it, in RAM only, as
// the charger has it. All of it is owed to the server once after a start, which can be the end of a
// time from which the server has heard nothing, once the charger may be another one, and once records
// of it are gone (sendChargerLogNews()).
static chargerlog::Reader gChargerLog;
// The time of its last note, 0 before the first: the next one has a later one (sendChargerLog()).
static uint32_t gChargerLogNoteTime = 0;
// The server asks for all of it, since when ("Read charger log" on its page: answerChargerLogRequest()).
static bool gChargerLogAsked = false;
static unsigned long gChargerLogAskedMillis = 0;
// The server has an answer after this long at the latest, and the client's next look at its requests,
// where no pass through the log comes to its end: the first one takes about 40 minutes with polls a
// minute apart, and none is made of a charger that does not answer.
#define CHARGER_LOG_ANSWER_MS (2UL * 60UL * 60UL * 1000UL)
// Where the client counts its runs (chargerRunNumber()): one of the STM32's RTC backup registers, as
// the server's restart mark is in its DR20. They keep their value through a restart, and without
// power for as long as the Opta's backup supply keeps its clock (about ten days, by its datasheet),
// and writing one wears no flash. DR0 to DR8 are taken, by the bootloader, the OTA code, MCUboot and
// the reset reason (STM32H747_System.h in the core). Nothing else in the core or in these sketches
// uses DR21.
#ifndef CHARGER_RUN_COUNT_REGISTER
#define CHARGER_RUN_COUNT_REGISTER RTC_BKP_DR21
#endif

// Battery voltage monitoring via Notecard (when wired directly to battery)
static BatteryData gBatteryData;
static unsigned long gLastBatteryPollMillis = 0;
static unsigned long gLastBatteryAlarmMillis = 0;
static BatteryAlertType gLastBatteryAlert = BATTERY_ALERT_NONE;
static float gLastBatteryAlertVoltage = 0.0f;
// The battery's lowest and highest voltage of the day (gBatteryData's voltageMin and voltageMax,
// the daily report's battery vMin and vMax) are those that its samples took of readings made
// after the last daily report, and, until the first such sample, of the last reading before it.
// pollBatteryVoltage() samples its source's last reading (getEffectiveBatteryVoltage()) every few
// minutes and at each daily report, and that reading can be older than the report: the charger's
// last good poll can be an hour old (its pollIntervalSec), older after polls that failed, and so
// can the Vin divider's last reading. So these hold each source's last reading when the day began
// (the charger's by the time of its read, the divider's by the count of its readings), and
// whether a sample of a newer one has come. Until one has, samples of the older readings stand
// in, so that a report that comes first still has figures when its source answers, as the solar
// block's bvMin and bvMax keep the last voltage (SolarManager::resetDailyStats()).
static uint32_t gBatteryDayMpptRead = 0;  // SolarData::lastReadMillis (0: no read yet)
static uint32_t gBatteryDayVinRead = 0;   // gVinReadCount
static bool gBatteryDayFresh = false;

// The solar panel's watch (TankAlarm_PanelDay.h), fed every solar poll that succeeded. It keeps
// the day's panel figures for the daily report, the last 24 hours by the half hour for the
// report's profile of them (once the clock is set), and the time without steady sun, which
// becomes the "panel_dark" solar alarm after 26 hours. Its flash copy lets all three outlast a
// restart, and an alarm that was not sent yet.
#ifndef PANEL_DAY_FILE
#define PANEL_DAY_FILE "/cfg/panel_day.json"
#endif
// The flash copy is written 6 hours after its last write, when the watch has something to say,
// when the day ends, and when steady sun ends a time without it of two hours or more that the
// copy still holds (each morning, as a rule): five or six writes a day as a rule. A day with
// one daily report has ten at the very most, in weather made for it: four 6-hourly writes and
// the day's end, each with one write for the sun's return after it. Beside those: two each
// time the alarm has something to say, one at each try at a firmware update, before the
// restart (which the sun's return can follow with one more), and one when a copy is given up
// unread or is read, with a day in it, only after a daily report (panelDayReady()). No more
// often, to spare the flash. The file system (LittleFS version 1) erases one of a
// directory's two blocks at every change to the directory, and a write by .tmp and rename
// changes it five times, whatever the file's size.
// Once an hour would take those two blocks to the 100,000 erases the chip is rated for in
// under five years. So a restart loses up to 6 hours of the day's figures, of the half hours
// (which the profile then shows as not known) and of the time without sun. An alarm is written
// at once, and is not lost. Neither is the morning's sun:
// without that write a restart later in the day would bring back the night before it from a
// copy made at night, and the night after would add to it, up to the alarm of a panel that
// is well. (What the copy holds of a time without steady sun that the sun has since ended
// does come back with a restart. Where no write was made for it that is under two hours,
// unless the last write failed: the alarm of a panel that then stays dark comes that much
// early.)
#define PANEL_DAY_SAVE_INTERVAL_MS 21600000UL
// A flash copy that could not be read for a reason that may pass (it did not open though it is
// there, a read error, no memory) is tried this many times, the first at the start and then
// before each solar poll goes to the watch, or at each daily report while the charger is not
// polled (solar monitoring off, or its library not started). See panelDayReady().
#define PANEL_DAY_LOAD_TRIES 5
// The time without steady sun that the flash copy holds, as far as this run knows: as the copy
// was read at the start, or as the last write that succeeded left it. 0 when there is no copy,
// or one that this version does not read: those bring nothing back at a restart.
// PANEL_DAY_COPY_UNKNOWN when it is not known: a write that failed leaves the copy from before
// it, or the new one. A copy that was given up unread is written over at once
// (panelDayReady()); when that write fails it is still there, and may read at a later start.
// (A write counts as failed when the shared writer says so, tankalarm_posix_write_file_atomic().
// It goes by what fwrite() returns and not by the close of its temporary file: a write that
// fails only at that close, as it may on a full flash, counts as one that succeeded here, and
// can leave a copy that is short or empty, which reads as none at the next start.)
// notePanelPoll() and finishPanelDay() go by it: while the copy is not known, every end of two
// hours or more without steady sun is a write to try, and so is every daily report of a
// charger that is not polled. (The counts above are of writes that succeed.)
#define PANEL_DAY_COPY_UNKNOWN 0xFFFFFFFFUL
static panelday::Watch gPanelWatch;
static unsigned long gPanelDaySavedMillis = 0;  // when the flash copy was last written, or tried
static bool gPanelDayReady = false;             // the watch is the one to feed, to report and to save
static uint8_t gPanelDayLoadTries = 0;          // tries so far that could not read the flash copy
static bool gPanelDayReportPassed = false;      // a daily report went by in this run
static bool gPanelDayHeldOver = false;          // the report did not carry the day: see finishPanelDay()
static uint32_t gPanelDayCopyDarkSec = 0;       // see PANEL_DAY_COPY_UNKNOWN
// How far apart the client's tries at a solar poll really came: the last SOLAR_TRY_GAPS times
// from one try to the next, the newest first, whether the try succeeded or failed
// (timeSolarPoll()); 0 where there has been none yet in this run. The watch is told a third of
// what they add up to, where that is more than the settings give (panelPollSpacingMs()). Three,
// as the watch leaves room for two polls that fail between two that succeed, which are three
// such times (panelday::STEP_CAP_MS). What it is told of them is never more than
// SOLAR_TRY_SPACING_MAX_MS, an hour, which is the furthest apart that polls can be set: so no
// reading stands for more than three and a half hours, as none did before the tries were timed.
#define SOLAR_TRY_GAPS 3
#define SOLAR_TRY_SPACING_MAX_MS 3600000UL
static bool gSolarTryTimed = false;          // a try has been timed in this run
static unsigned long gSolarTryAtMillis = 0;  // ... and when the last one was
static uint32_t gSolarTryGapsMs[SOLAR_TRY_GAPS] = {0, 0, 0};
// The last reading of the charger that has been dealt with, by the time it was taken: given to
// notePanelPoll(), or a start's reading that was only timed while the flash copy was still to be
// read, or let go at a new poll interval (dropPanelStartRead()). A good reading that the solar
// reader holds and that is not this one was not taken by a poll: see notePanelStartRead().
static bool gPanelReadNoted = false;
static unsigned long gPanelNotedReadMillis = 0;
// A daily report whose first part had no memory is not sent (sendDailyReport()). It stays due,
// and loop() tries it again this long after, and again, until it has been tried
// DAILY_REPORT_TRIES times: a shortage that passes then costs the report a quarter of an hour,
// and not a day. After the last try that day's report is given up, and the next one comes at
// its own time. A report that went out many hours late would carry a day that much longer than
// a day and be followed by the next one that much sooner, which the server would read as a day
// with too little sun and a day too short to judge.
// The last try comes a little over two hours after the first: each is made at the first pass
// of loop() that comes this long after the one before was made, and the time that the tries
// and the passes take adds up. Two cases aside. No try is made in CRITICAL_HIBERNATE, in which
// loop() makes no report at all: the tries go on when that state ends, however long it lasted.
// And in solar-only mode, whose reports come when they can, the tries do not end while the
// mode lasts: they are made while its conditions for a report hold, and wait while they do
// not. When the mode ends, a report that has been tried DAILY_REPORT_TRIES times or more is
// given up at its next try that fails. In both cases a report can go out many hours late, as a
// report can whose hour passes in CRITICAL_HIBERNATE.
// Nothing is written to flash for a report that was not sent, so the tries wear nothing; and
// nothing of them is kept over a restart, after which the next report is the one that loop()'s
// rules next find due: the schedule's, or in solar-only mode that mode's own.
#define DAILY_REPORT_RETRY_MS 900000UL
#define DAILY_REPORT_TRIES 9
static bool gDailyReportGivenUp = false;             // the last daily report was not sent, for lack of memory
static unsigned long gDailyReportGivenUpMillis = 0;  // ... and when loop() last tried it
static uint8_t gDailyReportTries = 0;                // ... and how many tries in a row were not sent

// Analog Vin voltage divider monitoring
static float gVinVoltage = 0.0f;          // Last reading from voltage divider (actual battery V)
static uint32_t gVinReadCount = 0;        // Readings of the divider since the start (readVinDividerVoltage())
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

// The solar-only state file. It is named here, beside the mount it is on, and the build stops if
// it is anywhere else: it used to be "/fs/solar_state.json" (TankAlarm_Battery.h), which on this
// client is the update partition's FAT volume, mounted by the MCUboot core. FAT's rename() does
// not replace a file, so only the first save took the file's place and every later one failed.
// The old file and its .tmp are left where they are: taking them away would mean more writes to
// the update partition, and they never held more than the first save and the last attempt.
#if defined(POSIX_FILE_IO_AVAILABLE)
  #define SOLAR_STATE_FILE POSIX_FS_PREFIX "/solar_state.json"
  static_assert(solarstate::pathIsUnder(SOLAR_STATE_FILE, POSIX_FS_PREFIX),
                "SOLAR_STATE_FILE must be on the client's own file system");
#else
  #define SOLAR_STATE_FILE "/solar_state.json"
#endif

// What the solar state file holds (or its .tmp, while that is the state's only copy), when this
// run knows it: set by a read or a save that worked, so that a state that has not changed is not
// written again (a save wears the flash, whatever its size). Not known after a save that failed
// or a file that could not be read.
static solarstate::State gSolarStateOnFlash = solarstate::none();
static bool gSolarStateOnFlashKnown = false;

// 24-hour decay period for battery failure counter (prevents long-term false accumulation)
#ifndef SOLAR_BAT_FAIL_DECAY_MS
#define SOLAR_BAT_FAIL_DECAY_MS (24UL * 60UL * 60UL * 1000UL)  // 24 hours
#endif

// Is solar-only behavior active (either configured or battery failure fallback)?
static bool isSolarOnlyActive() {
  return gConfig.solarOnlyConfig.enabled || gSolarOnlyBatteryFailed;
}

// Whether the client awaits its configuration: it has nothing to watch, no monitor and no solar
// charger. Only then does it register itself at its start and every 6 hours, and ask for its
// configuration as often as AWAITING_CONFIG_INBOUND_INTERVAL_MS and
// AWAITING_CONFIG_SOLAR_INBOUND_MINUTES say, not slowed in ECO or LOW_POWER. A client with a
// solar charger and no monitor is configured: it polls the charger, watches its panel, sends its
// daily report with the solar block, and asks for notes as a configured client does.
static bool awaitingConfiguration() {
  return gConfig.monitorCount == 0 && !gConfig.solarCharger.enabled;
}

// The settings that the battery's readings are judged by for the power states: the limits below
// which the states begin, those from which they are left, and the battery, which is its nominal
// voltage and what its voltage is read with (the divider, its pin and its resistors, the charger
// and its address on the line). applyConfigUpdate() tells by them whether a configuration changed
// one of them at all, and whether it changed one by which the client came into the state that it
// is in: the limit below which that state begins, or the battery (powerSettingsNow(),
// startBatteryWatchOver()). No client is in a state by a limit to leave one. Volts and kilohms
// are kept in thousandths (inThousandths()), so that a value which comes back from the flash in
// other bits than the server sent it in is the same value.
struct PowerSettings {
  int32_t limits[3];  // below which ECO, LOW_POWER and CRITICAL_HIBERNATE begin, in the order of the states
  int32_t exits[3];   // ... and from which each of them is left
  struct Battery {
    int32_t dividerKohm[2];
    uint32_t choices[6];
  } battery;
};

// Power conservation state machine
static PowerState gPowerState = POWER_STATE_NORMAL;
static PowerState gPreviousPowerState = POWER_STATE_NORMAL;
static float gEffectiveBatteryVoltage = 0.0f;  // Best voltage from either source
static const char *gEffectiveVoltageSource = nullptr;  // Fix 7: source of the last effective voltage ("mppt" | "vin-divider"); nullptr when none
static uint8_t gPowerStateDebounce = 0;        // Readings in a row that asked for a change of state, all for a worse one or all for a better one
static PowerState gPowerStateAskedFor = POWER_STATE_NORMAL; // ... the state among those asked for that is nearest to the present one
static uint32_t gPowerStateLastRead[2];        // ... and which reading of each reader was judged last (batteryReadAnew())
static uint8_t gPowerStateAfresh = 0;          // Readings still to be judged as those of a client in NORMAL are (startBatteryWatchOver()); 0 in NORMAL, and after a change to a worse state
static bool gSensorSetupOwed = false;          // A configuration taken in CRITICAL_HIBERNATE asked for the sensors' set-up: it is done after that state (changePowerState())
static uint8_t gBattery24VReads = 0;           // Readings in a row like those of a 24 V battery (batteryIs24V())
static uint32_t gBattery24VLastRead[2];        // ... and which reading of each reader was the last one of them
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
// The clock (currentEpoch()): the Notecard's time at the last sync, and the time since that sync,
// which keepClock() adds up from millis() at every look. millis() wraps every 49.7 days, and a
// client in CRITICAL_HIBERNATE does not sync (loop() skips ensureTimeSync() there), so the time
// since the sync is kept in 64 bits: loop() looks at the start of every pass, far more often than
// once in 49.7 days, so no wrap is lost. (The time since the sync taken as millis() less its
// value at the sync, in 32 bits, lost 49.7 days at each wrap: a panel_ok sent after one was dated
// before the panel_dark that it ends.)
static unsigned long gClockLookMillis = 0;
static uint64_t gSinceSyncMs = 0;
// How long the client has run (runMillis()): millis() counted on in 64 bits by the same looks.
static uint32_t gRunLookMillis = 0;
static uint64_t gRunMs = 0;
static double gLastSyncedEpoch = 0.0;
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
// The saved configuration is there and could not be read at the start, so the defaults run and
// are not saved over it. Lifted by a whole configuration from the server (applyConfigUpdate());
// a part of one is refused while it is up (pollForConfigUpdates()).
static bool gConfigUnread = false;
// BugFix v1.6.2 (I-11): Deferred ACK state — ACK is sent only after persistence succeeds.
static bool gPendingConfigAck = false;
static char gPendingConfigAckVersion[16] = {0};
static bool gPendingConfigAckSuccess = true;
static char gPendingConfigAckMessage[48] = "Config applied and persisted";
static unsigned long gPendingConfigAckRetryAt = 0;
static unsigned long gPendingConfigAckRetryDelayMs = 5000UL;
static bool gHardwareSummaryPrinted = false;

// Network failure handling
static unsigned long gLastSuccessfulNotecardComm = 0;
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
// The wait after a pass of flushBufferedNotes() that left the notes it sent in the buffer (see
// NOTE_FLUSH_RETRY_MS). In memory only: after a restart no wait holds a flush back.
static unsigned long gNoteFlushFailedMillis = 0;
static unsigned long gNoteFlushHoldMs = 0;  // 0: no wait
// The next pass of loop()'s for notes that wait in the buffer where no pass failed (see
// NOTE_FLUSH_RETRY_MS): so long after gNoteFlushRetryFromMillis, 0 where none is due. A start
// makes one NOTE_FLUSH_RETRY_START_MS after it, for notes buffered before it.
static unsigned long gNoteFlushRetryFromMillis = 0;
static unsigned long gNoteFlushRetryMs = NOTE_FLUSH_RETRY_START_MS;
// Whether a note brought that pass forward (noteFlushRetrySoon()) since it was set. And whether
// notes bring it forward no more: so after a start, and where the next pass after a note brought it
// forward sent none, until a pass sends a note or no note waits. Only a pass that takes its notes
// out counts: one that fails changes neither, and the pass after its wait is the next.
static bool gNoteFlushRetryMovedByNote = false;
static bool gNoteFlushRetrySoonPaused = true;
#endif
// Whether the note buffer is known to end with a whole line: a note was added since the start, and
// nothing went wrong or rewrote the buffer since. Where it is not known, a write that failed may
// have left the first part of a line at its end, and a note written right behind that would be lost
// with it: the note then begins on a new line (bufferNoteForRetry()). A flush passes over empty lines.
static bool gNoteBufferEndsWhole = false;
static uint8_t gNotecardFailureCount = 0;
static bool gNotecardAvailable = true;
#define NOTECARD_RETRY_INTERVAL 60000UL  // Retry after 60 seconds

// Whether the Notecard gets through to Notehub: checkNotecardLink() looks this often.
#define NOTECARD_LINK_CHECK_MS (60UL * 60UL * 1000UL)
static notecardlink::Watch gNotecardLink;
static unsigned long gNotecardLinkMillis = 0;  // the last look

// The cellular signal as the Notecard last measured it (readWeakSignal())
struct SignalReading {
  int bars;     // 1 to 4, the Notecard's own judgement; 0: no reading
  int rssi;     // RSSI in dBm
  int rsrp;     // RSRP in dBm (LTE reference signal power)
  int rsrq;     // RSRQ in dB (LTE reference signal quality)
  char rat[8];  // radio access technology ("lte", "emtc")
};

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
  CL_FAULT_UNDER_RANGE = 6, // reading valid but below 4-20mA live-zero threshold (loop open?)
  CL_FAULT_BAD_RANGE = 7,   // no level comes out of the range and mount height that were entered
  CL_FAULT_STUCK = 8        // the same reading again and again (stuck sensor detection)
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
    case CL_FAULT_BAD_RANGE:   return "bad_range";
    case CL_FAULT_STUCK:       return "stuck";
    default:                   return "unknown";
  }
}
uint32_t gCurrentLoopReadsOk = 0;            // valid A0602 reads this window
uint32_t gCurrentLoopOverRange = 0;          // reads rejected as over-range/garbage this window
uint8_t  gLastClFaultReason = CL_FAULT_NONE; // last A0602 fault code (see ClFaultReason), of any sensor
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

// Firmware update watch, started by a press of the USER button (startUpdateWatch()): loop() looks
// for a firmware update at once, then once a minute for UPDATE_WATCH_MS and once more when that
// is up, in any power state (runUpdateWatch(); in CRITICAL_HIBERNATE, where the client wakes every
// 5 minutes, once at each wake), so an update assigned to the client in Notehub is applied as soon
// as the Notecard has the image, which the press's hub.sync has it fetch, and not at the next
// hourly check (daily in LOW_POWER and CRITICAL_HIBERNATE). The watch ends at the first update it
// finds, whether that is applied or not, and at its last look. While it is on, loop()'s hourly and
// daily checks wait. (Outside BTN_USER, for loop().)
static bool gUpdateWatchOn = false;
static unsigned long gUpdateWatchStart = 0;     // millis() of the press
static unsigned long gUpdateWatchLastLook = 0;  // millis() of the last look
#define UPDATE_WATCH_MS 1800000UL               // 30 minutes, as long as the service window
#define UPDATE_WATCH_LOOK_MS 60000UL            // a look a minute

// The intervals that the Notecard was last given on solar power, in minutes (hub.set "inbound"
// and "outbound"), by a request that it answered without an error; 0 where that is not known: no
// such answer since the start, the last request to set them (or to open a service window) failed,
// a firmware update's staging failed, or the client is on the grid (configureNotecardHubMode(),
// checkServiceWindowExpiry(), followPowerStateWithNotecard(), openServiceWindow(), enableDfuMode()).
static int gNotecardInboundMinutes = 0;
static int gNotecardOutboundMinutes = 0;
// The intervals that the power state asks for and the Notecard does not have yet, and the time
// from which the state has asked for them (followPowerStateWithNotecard()).
static bool gNotecardIntervalsWaiting = false;
static int gNotecardWaitingInbound = 0;
static int gNotecardWaitingOutbound = 0;
static unsigned long gNotecardWaitingSinceMillis = 0;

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
static bool loadConfigFromFlash(ClientConfig &cfg, bool *unread);
static void initMonitorDefaults(MonitorConfig &mon, uint8_t index);
static void resetMonitorForUpdate(MonitorConfig &mon, uint8_t index, bool added);
static void parseMonitorFromJson(MonitorConfig &mon, JsonObjectConst t, uint8_t index);
static bool saveConfigToFlash(const ClientConfig &cfg);
static void printHardwareRequirements(const ClientConfig &cfg);
static bool i2cAck(uint8_t address);
static uint8_t resolveCurrentLoopI2cAddress(uint8_t preferredAddress);
static void initializeNotecard();
static bool lookUpDeviceUid();
static bool haveDeviceUid();
static void configureNotecardHubMode(bool kickWatchdog);
static void dfuKickWatchdog();
static void syncTimeFromNotecard();
static void keepClock();
static double currentEpoch();
static void scheduleNextDailyReport();
static void checkForFirmwareUpdate();
static void enableDfuMode();
static void pollForConfigUpdates();
static void takeConfigText(JsonVariantConst value, char *out, size_t outSize);
static void applyConfigUpdate(const JsonDocument &doc);
static bool sendConfigAck(bool success, const char *message, const char *configVersion);
static bool sendOtaReportNote(const char *st, const char *targetV, const char *reason);
static void reportOtaOutcome();
static void persistConfigIfDirty();
static void retryPendingConfigAckIfDue();
static void sampleMonitors();
static float readDigitalSensor(const MonitorConfig &cfg, uint8_t idx);
static float readAnalogSensor(const MonitorConfig &cfg, uint8_t idx);
static float readCurrentLoopSensor(const MonitorConfig &cfg, uint8_t idx);
static float loopCurrentToReading(const MonitorConfig &cfg, float milliamps);
static void assessLoopClipping(const MonitorConfig &cfg, uint8_t idx, float milliamps, bool pwmMode);
static float readPulseSensor(const MonitorConfig &cfg, uint8_t idx);
static float readMonitorSensor(uint8_t idx);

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

  // For accumulated mode, use the global accumulated counter
  if (useAccumulatedMode && !gRpmAccumulatedInitialized[idx]) {
    atomicResetPulses(idx);
    gRpmAccumulatedStartMillis[idx] = millis();
    gRpmLastPinState[idx] = ctx.lastPinState;
    gRpmAccumulatedInitialized[idx] = true;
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
      if (accumElapsed > 1000 && pulseCount > 0) {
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

    // Early exit if we got both pulses, or time is up
    if (ctx.secondPulseDetected || timeUp) {
      if (ctx.secondPulseDetected) {
        unsigned long period = ctx.secondPulseTime - ctx.firstPulseTime;
        if (period > 0) {
          ctx.resultRpm = MS_PER_MINUTE / ((float)period * (float)ctx.pulsesPerRev);
        } else {
          ctx.resultRpm = gRpmLastReading[idx];
        }
      } else {
        ctx.resultRpm = gRpmLastReading[idx]; // Keep last reading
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
static bool checkAlarmRateLimit(uint8_t idx, const char *alarmType);
static void sendDailyReport();
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow, bool *sent = nullptr, bool keep = false);
static bool bufferNoteForRetry(const char *fileName, const char *payload, bool syncNow, bool keep);
static void flushBufferedNotes();
static void pruneNoteBufferIfNeeded();
static void flushBufferedNotesAfterWait();
static void trimTelemetryOutbox();
static void ensureTimeSync();
static void updateDailyScheduleIfNeeded();
static bool checkNotecardHealth();
static J *askNotecard(const char *request, const char *flag = nullptr);
static void checkNotecardLink(unsigned long now);
static bool readWeakSignal(SignalReading &signal);
static bool appendDailyMonitor(JsonDocument &doc, JsonArray &array, uint8_t monitorIndex, size_t payloadLimit);
static void pollForRelayCommands();
static void processRelayCommand(const JsonDocument &doc);
static void setRelayState(uint8_t relayNum, bool state);
static void initializeRelays();
static void triggerRemoteRelays(const char *targetClient, uint8_t relayMask, bool activate);
static int getRelayPin(uint8_t relayIndex);
static float readVinDividerVoltage();
static void checkRelayMomentaryTimeout(unsigned long now);
static bool fetchNotecardLocation(float &latitude, float &longitude);
static void resetRelayForMonitor(uint8_t idx);
static RelayClearResult clearRelaysForSensorNumber(uint8_t sensorNumber);
static void logRelayClearLine(const char *line);
static void initializeClearButton();
static void checkClearButton(unsigned long now);
static void initializeUserButton();
static void checkUserButton(unsigned long now);
#ifdef BTN_USER
static void startUpdateWatch(unsigned long now);
#endif
static void runUpdateWatch(unsigned long now);
static void openServiceWindow(unsigned long now);
static void checkServiceWindowExpiry(unsigned long now);
static void clearAllRelayAlarms();
static void addSerialLog(const char *message);
static void pollForSerialRequests();
static void pollForLocationRequests();
static void pollForSyncRequests();
static void pollForTelemetryRequests();
static bool takeTelemetryRequest();
static void sendSerialLogs();
static void sendSerialAck(const char *status);
static void evaluateUnload(uint8_t idx);
static void sendUnloadEvent(uint8_t idx, float peakInches, float currentValue, double peakEpoch);
static void noteSolarAlert(SolarAlertType alert, unsigned long now);
static bool sendSolarAlarm(SolarAlertType alertType);
static void timeSolarPoll();
static void notePanelStartRead();
static void dropPanelStartRead();
static uint32_t panelEpochAgo(uint32_t agoMs);
static void notePanelPoll();
static bool sendPanelAlarm(const panelday::Change &change);
static bool solarBlockInDailyReport();
static void appendPanelDayToDaily(JsonDocument &doc, uint32_t reportEpoch);
static void finishPanelDay();
static bool loadPanelDay();
static bool panelDayReady();
static bool savePanelDay();
static void logSolarHardwareTestHeartbeat(unsigned long now);
static void logSolarPollSnapshot(unsigned long now, SolarAlertType alertType);
static bool appendSolarDataToDaily(JsonDocument &doc);
static charger::Chemistry chargerBattery();
static void noteChargerPoll();
static void noteChargerStartRead();
static bool sendOwedChargerAlarms();
static bool sendChargerAlarm(charger::Event event);
static void printChargerLog();
static bool sendChargerLog(bool all, bool syncNow);
static void sendChargerLogNews(bool beforeReport);
static void answerChargerLogRequest();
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
static void changePowerState(PowerState newState, float voltage);
static PowerSettings powerSettingsNow();
static void startBatteryWatchOver(const PowerSettings &before);
static void sendPowerStateChange(PowerState oldState, PowerState newState, float voltage);
static const char* getPowerStateDescription(PowerState state);
static unsigned long getPowerStateSleepMs(PowerState state);
static unsigned long loopSleepMs();
static int notecardInboundMinutes(PowerState state);
static int notecardOutboundMinutes(PowerState state);
static void followPowerStateWithNotecard(unsigned long now);
// Solar-only (no battery) mode
static bool readSolarStateFile();
static void loadSolarStateFromFlash();
static void takeStoredSolarCounters();
static void saveSolarStateToFlash();
// Firmware-update detection: compares persisted build seq to FIRMWARE_BUILD_SEQ at boot
static void checkFirmwareUpdateMarker();
static void performStartupDebounce();
static void checkSolarOnlySunsetProtocol(unsigned long now);
static bool isSensorVoltageGateOpen();
// Diagnostics
static uint32_t freeRam();
static void safeSleep(unsigned long ms);
static void startWatchdog();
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

  startWatchdog();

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
  if (gConfig.solarCharger.enabled) {
    if (gSolarManager.begin(gConfig.solarCharger)) {
      if (gSolarManager.isCommunicationOk()) {
        Serial.println(F("Solar charger monitoring enabled"));
        addSerialLog("Solar charger monitoring initialized");
      } else {
        Serial.println(F("Solar charger transport initialized, initial Modbus read failed"));
        addSerialLog("Solar charger initial Modbus read failed");
      }
      // Before the rest of the start, which can take minutes where sensors warm up.
      noteChargerStartRead();
    } else {
      Serial.println(F("Warning: Solar charger initialization failed"));
      addSerialLog("Solar charger init failed");
    }
  }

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

  // The solar panel's day so far, its half hours and its time without sun, as they were before
  // the restart.
  panelDayReady();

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
  // However, unconfigured solar-only clients (awaitingConfiguration()) DO send
  // a registration note at boot because there is no other way for the
  // server to discover them and push an initial configuration. A client with a
  // solar charger and no monitors sends neither: it is configured, and its daily
  // report and alarms come from the charger.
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
  } else if (awaitingConfiguration()) {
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
  // The clock counts every wrap of millis(), in CRITICAL_HIBERNATE too (gSinceSyncMs).
  keepClock();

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
  // Whether a Notecard that answers gets through to Notehub, about once an hour
  checkNotecardLink(now);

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
      const bool allCurrentLoopFailed = allCurrentLoopsFailOnBus();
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
  unsigned long sampleInterval = (unsigned long)gConfig.sampleSeconds * 1000UL;
  if (gPowerState == POWER_STATE_ECO) {
    sampleInterval *= POWER_ECO_SAMPLE_MULTIPLIER;
  } else if (gPowerState == POWER_STATE_LOW_POWER) {
    sampleInterval *= POWER_LOW_SAMPLE_MULTIPLIER;
  }
  // In CRITICAL_HIBERNATE, skip sampling entirely
  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    if (now - gLastTelemetryMillis >= sampleInterval) {
      gLastTelemetryMillis = now;
      if (gConfig.monitorCount > 0) {
        sampleMonitors();
      } else if (awaitingConfiguration() && now - gLastHeartbeatMillis >= HEALTH_TELEMETRY_INTERVAL_MS) {
        // No monitors configured — send infrequent heartbeat (every 6h)
        // so the server knows this device is still online and awaiting configuration.
        gLastHeartbeatMillis = now;
        sendRegistration("heartbeat");
      }
    }
  }

  // ---- Polling interval for inbound notes ----
  // Determine base polling interval based on power source.
  // When unconfigured (awaitingConfiguration()) use an aggressive interval regardless
  // of power source — the device is idle and needs config as fast as possible.
  unsigned long baseInboundInterval;
  if (awaitingConfiguration()) {
    baseInboundInterval = AWAITING_CONFIG_INBOUND_INTERVAL_MS;  // 1 min — awaiting first config
  } else if (gConfig.solarPowered) {
    baseInboundInterval = (unsigned long)SOLAR_INBOUND_INTERVAL_MINUTES * 60000UL;
  } else {
    baseInboundInterval = GRID_INBOUND_INTERVAL_MS; // 10 minutes for grid power (bench builds may override)
  }

  // The same in ECO and LOW_POWER: these polls read what the Notecard holds, which costs no radio
  // time. Those states space out the Notecard's own check-ins with Notehub instead, each a session
  // of the modem (notecardInboundMinutes()), and the polls take up what a check-in brought within
  // one interval, as in NORMAL.
  unsigned long inboundInterval = baseInboundInterval;

  // The configuration is looked for in every power state, CRITICAL_HIBERNATE too: a client that
  // sleeps by a wrong power setting has to take the configuration that puts it right. The look
  // reads what the Notecard holds and costs no radio time; the answer to a configuration that was
  // taken is one sync. On solar power the Notecard itself checks in for one twice a day in that
  // state (notecardInboundMinutes()). Up to v2.6.0 a client in CRITICAL_HIBERNATE read none, so
  // only a battery that recovered by itself, or a visit, got it out of a wrong setting.
  if (now - gLastConfigCheckMillis >= inboundInterval) {
    gLastConfigCheckMillis = now;
    pollForConfigUpdates();
  }

  // In CRITICAL_HIBERNATE, skip the other inbound polls: the client reads no sensor and switches
  // no relay there
  if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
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
    // Piggybacks on the same inbound cadence (a poll reads the Notecard and opens
    // no session with Notehub). When triggered, takes a fresh sensor reading,
    // force-publishes each enabled monitor, then forces hub.sync so the new
    // reading reaches Notehub immediately instead of waiting for the next
    // outbound window (6 hours on solar/periodic clients, longer in ECO and LOW_POWER).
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
  
  // While the charger is not polled (solar monitoring is switched off, or its reader did not
  // start) the solar panel's watch is told so in every pass: the time until the next poll is
  // then not time that polls covered, however short it is (panelday::Watch::pollsStopped()).
  // While it is polled, a reading that the solar reader took as it started goes to the watch
  // here, ahead of the poll that the pass may make (notePanelStartRead()); one that a pass of
  // the daily report took after this point goes as the report ends the panel's day
  // (finishPanelDay()), or here in the next pass where the report holds the day over.
  // The charger's own watch gets that reading as well, and first: its alarm can be the last that a
  // client running from LOAD sends.
  if (!gSolarManager.isEnabled()) {
    gPanelWatch.pollsStopped();
  } else {
    noteChargerStartRead();
    notePanelStartRead();
  }

  // Poll solar charger for battery health data (SunSaver MPPT via RS-485)
  // In CRITICAL_HIBERNATE we still poll the solar charger (if enabled) to detect
  // battery recovery, but at reduced frequency (controlled by sleep duration).
  if (gSolarManager.isEnabled()) {
    if (gSolarManager.poll(now)) {
      // The charger's other registers, a few after each poll, and the alarms that come of them:
      // LOAD about to be switched off, and the charger's own faults. Ahead of the other solar
      // alarms: a note can hold the loop, and a client that runs from LOAD may have little time
      // left to say that it is about to go.
      noteChargerPoll();

      // A poll was attempted - check alerts using the refreshed communication state
      // (suppress alarm sending in CRITICAL to save power).
      SolarAlertType alert = gSolarManager.checkAlerts();
      noteSolarAlert(alert, now);

      // The panel's watch times every try at a poll, takes every poll that succeeded, and
      // sends its own alarm.
      notePanelPoll();

      // Optional serial output for hardware bring-up.
      logSolarPollSnapshot(now, alert);
    }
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
  // ... and the Notecard's check-ins with it, on solar power.
  followPowerStateWithNotecard(now);

  // The firmware update watch that a press of the USER button starts, in any power state. While
  // it is on, it alone looks: the hourly and the daily check below wait (a change of power state
  // between two of its looks would otherwise let the other state's check stage an update, and
  // the watch try it again at its next look). A look that it makes counts for the check below
  // that this power state makes (runUpdateWatch()).
  runUpdateWatch(now);

  // Periodic firmware update check via Notecard host-pull MCUboot DFU
  // Interval matches inbound poll: 10 min (grid) / 1 hour (solar)
  // Skip in LOW_POWER and CRITICAL — firmware updates are not urgent
  if (gPowerState <= POWER_STATE_ECO && !gUpdateWatchOn) {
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
  // It waits while the USER button's update watch is on, which looks in this state too.
  if (gPowerState > POWER_STATE_ECO && !gUpdateWatchOn) {  // only LOW_POWER / CRITICAL_HIBERNATE (ECO/NORMAL handled above)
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
  flushBufferedNotesAfterWait();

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
        // "Long ago" when no report time is known, and when the stored one is more than a day
        // ahead of the clock (see solarstate::hoursSinceReport()).
        const double hoursSinceLastReport =
            solarstate::hoursSinceReport(nowEpoch, gSolarOnlyLastReportEpoch);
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

    // A report that was not sent for lack of memory (gDailyReportGivenUp) stays due until one
    // goes out, or until it is given up for the day (below). Nothing is moved on for it, but
    // the rules above can stop saying so all the same: a client that never had the time counts
    // its 24 hours from the try, and a config update schedules the next report anew. So the
    // mark itself makes the report due, every DAILY_REPORT_RETRY_MS and not at every pass, and
    // in solar-only mode under that mode's conditions (as above). Like all of this block it
    // waits while the client is in CRITICAL_HIBERNATE.
    if (gDailyReportGivenUp) {
      reportDue = (unsigned long)(millis() - gDailyReportGivenUpMillis) >= DAILY_REPORT_RETRY_MS &&
                  (!isSolarOnlyActive() ||
                   (currentEpoch() > 0.0 && gSolarOnlyStartupComplete && isSensorVoltageGateOpen()));
    }

    if (reportDue) {
      sendChargerLogNews(true);
      sendDailyReport();
      // The panel's day ends with the report, whose solar block carried its figures.
      finishPanelDay();
      if (gDailyReportGivenUp) {
        if (gDailyReportTries < 0xFF) {
          ++gDailyReportTries;
        }
        if (gDailyReportTries >= DAILY_REPORT_TRIES && !isSolarOnlyActive()) {
          // The last try, a little over two hours after the first as a rule
          // (DAILY_REPORT_TRIES has the cases in which it is later): this day's report is
          // given up, and all goes on as after a report (below). The day's counts and the
          // solar panel's day are still there, and go with the next day's report. In
          // solar-only mode nothing is given up; a report that the mode leaves behind with
          // this many tries or more is given up here at its next try that fails.
          gDailyReportGivenUp = false;
          Serial.println(F("Daily report given up for today: out of memory"));
          addSerialLog("Daily report given up for today: out of memory");
        }
      }
      if (gDailyReportGivenUp) {
        // Not sent, and to be tried again: the time of the last report and the schedule stay
        // as they are, and nothing is written to flash.
        gDailyReportGivenUpMillis = millis();
      } else {
        gDailyReportTries = 0;
        gSolarOnlyLastReportEpoch = currentEpoch();
        if (isSolarOnlyActive()) {
          saveSolarStateToFlash();  // Persist last report epoch across power cycles
        }
        scheduleNextDailyReport();
      }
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
  safeSleep(loopSleepMs());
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
 * after a write completed — complete the rename now. (An empty .tmp was
 * made and never written: it is removed, not put in the file's place.)
 * If BOTH exist, the original is still valid — delete stale .tmp.
 * A .tmp whose rename fails here too is the file's only copy, and stays:
 * the configuration, the firmware marker and the solar state are read from
 * it (tankalarm_posix_fopen_saved()), the note buffer waits in it, unread,
 * until the rename works, and each is put in place before anything writes
 * there (tankalarm_posix_put_tmp_in_place(), which
 * tankalarm_posix_write_file_atomic() and the note buffer call first).
 * Both paths are looked at with stat(), and nothing is done while either
 * cannot be told (tankalarm_posix_recover_tmp()): a note buffer that fails
 * to open would otherwise pass for none, and the .tmp of an older flush
 * would be renamed over the notes queued since.
 *
 * A pending_notes.tmp beside the note buffer is removed like the others,
 * without being read. Firmware before this could start a new buffer beside
 * a .tmp that held the only copy of older notes, and such notes go with it
 * here (that firmware's own next flush wrote over them). They are not taken
 * into the buffer, on purpose: telling such a .tmp from a rewrite that never
 * took the buffer's place means reading a file that a failed write left, and
 * LittleFS stops in an assert when it reads a file whose block list is
 * damaged. The device then restarts at every read of it, where this recovery,
 * which reads no note buffer file, gets out of that state.
 *
 * (tests/host/note_buffer lifts this function from this file by name, and runs it.)
 */
#ifdef POSIX_FILE_IO_AVAILABLE
static void recoverOrphanedTmpFiles() {
  static const struct {
    const char *file;
    const char *tmp;
  } criticalFiles[] = {
    // Written by tankalarm_posix_write_file_atomic(): beside its file, the .tmp is a save that
    // never took the file's place, and whoever saved was told so.
    { "/cfg/client_config.json", "/cfg/client_config.json.tmp" },
    { FIRMWARE_MARKER_FILE, FIRMWARE_MARKER_FILE ".tmp" },
    // The solar-only state (saveSolarStateToFlash()), which is on this file system like the
    // others. What older firmware left at "/fs/solar_state.json", on the update partition's FAT
    // volume, is not looked at (see SOLAR_STATE_FILE).
    { SOLAR_STATE_FILE, SOLAR_STATE_FILE ".tmp" },
    // The note buffer's own rewrites (flushBufferedNotes(), pruneNoteBufferIfNeeded()).
    { "/cfg/pending_notes.log", "/cfg/pending_notes.tmp" },
  };

  for (size_t i = 0; i < sizeof(criticalFiles) / sizeof(criticalFiles[0]); ++i) {
    tankalarm_posix_recover_tmp(criticalFiles[i].file, criticalFiles[i].tmp);
  }
}
#endif // POSIX_FILE_IO_AVAILABLE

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
    // A mount can fail while the configuration is still there (the flash did not answer, a
    // read failed, no memory). Only a partition that holds no file system is formatted, and
    // ONLY partition 4 (never the whole device): see tankalarm_mount_or_format(). After any
    // other failure the client runs without persistence until the next start, and the
    // partition is left as it is.
    int err = 0;
    const TankAlarmMount mounted = tankalarm_mount_or_format(*mbedFS, mbedAppPart, &err);
    if (mounted == TANKALARM_MOUNT_FORMATTED) {
      Serial.println(F("No file system found on app partition (p4): a new one was formatted"));
    } else if (mounted != TANKALARM_MOUNT_MOUNTED) {
      Serial.print(mounted == TANKALARM_MOUNT_FORMAT_FAILED
                       ? F("LittleFS format failed (error ")
                       : F("Filesystem mount failed, app partition (p4) left as it is (error "));
      Serial.print(err);
      Serial.println(F("); running without persistence"));
      delete mbedFS;
      mbedFS = nullptr;
      return;
    }
    gStorageAvailable = true;
    Serial.println(F("Mbed OS LittleFileSystem initialized (QSPI partition 4)"));
    // Recover from any interrupted atomic writes (power loss during rename)
    recoverOrphanedTmpFiles();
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

// (tests/host/config_start lifts this function from this file by name, and runs it.)
static void ensureConfigLoaded() {
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    // Degraded mode: run with defaults in RAM only.
    createDefaultConfig(gConfig);
    Serial.println(F("Warning: Using default config (filesystem unavailable)"));
    return;
  }
  // A configuration that is there and did not read is tried again: the next read may go through.
  // Once a try has found one that it could not read, a later try that finds none is not believed
  // (after a read that failed, the file system may not find what is there).
  bool unread = false;
  bool loaded = loadConfigFromFlash(gConfig, &unread);
  const bool sawUnread = unread;  // the first try's answer: only after it are there more tries
  for (uint8_t attempt = 1; !loaded && unread && attempt < CONFIG_LOAD_ATTEMPTS; ++attempt) {
    delay(CONFIG_LOAD_RETRY_MS);
    loaded = loadConfigFromFlash(gConfig, &unread);
  }
  if (!loaded) {
    createDefaultConfig(gConfig);
    if (sawUnread) {
      // Saving the defaults would put them in the place of a configuration that is still there
      // (in the file, or in its .tmp once that can be renamed). They run for this session only.
      gConfigUnread = true;
      Serial.println(F("Saved configuration could not be read: running on defaults, which are not saved"));
      addSerialLog("Saved config unreadable: on defaults, not saved");
    } else {
      gConfigDirty = true;
      persistConfigIfDirty();
      Serial.println(gConfigDirty ? F("Default configuration could not be written to flash")
                                  : F("Default configuration written to flash"));
    }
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
  cfg.solarCharger.batteryLowVoltage = BATTERY_VOLTAGE_LOW;  // Default: 12.0V
  cfg.solarCharger.batteryCriticalVoltage = BATTERY_VOLTAGE_CRITICAL; // Default: 11.8V
  cfg.solarCharger.batteryHighVoltage = BATTERY_VOLTAGE_HIGH; // Default: 15.2V
  cfg.solarCharger.alertOnLowBattery = true;                 // Send alerts for low battery
  cfg.solarCharger.alertOnFault = true;                      // Send alerts for the charger's own faults
  cfg.solarCharger.alertOnCommFailure = false;               // Don't alert on comm failures (too noisy)
  cfg.solarCharger.includeInDailyReport = true;              // Include in daily report
  
  // Battery voltage monitoring defaults
  // Requires: the SunSaver MPPT over RS-485, or a Vin divider (the Notecard cannot measure it)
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
//   loadConfigFromFlash:  initMonitorDefaults(mon, i);           parseMonitorFromJson(mon, t, i);
//   applyConfigUpdate:    resetMonitorForUpdate(mon, i, added);  parseMonitorFromJson(mon, t, i);
// ============================================================================

/**
 * Initialize a MonitorConfig with sensible defaults before JSON parsing.
 * Called during loadConfigFromFlash, and by resetMonitorForUpdate() for a
 * configuration from the server.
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
  mon.relayMaxOnSeconds = 0;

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

  // Unit: none named, which stands for inches (parseMonitorFromJson() sets the others)
  mon.measurementUnit[0] = '\0';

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
 * Make a monitor ready for its entry in a configuration from the server.
 *
 * The configuration page leaves a key out when its setting is switched off: an alarm limit, the
 * relay, the contents. So the monitor starts from the defaults here; taken over the live values,
 * the entry would leave the old limit or the old relay in force. Kept from the live values is
 * what no page has a field for: an entry without such a key says nothing about it. A monitor
 * that was not there before has nothing to keep.
 */
static void resetMonitorForUpdate(MonitorConfig &mon, uint8_t index, bool added) {
  const MonitorConfig was = mon;
  initMonitorDefaults(mon, index);
  if (added) {
    return;
  }
  mon.hallEffectType = was.hallEffectType;
  mon.hallEffectDetection = was.hallEffectDetection;
  mon.pulseSampleDurationMs = was.pulseSampleDurationMs;
  mon.pulseAccumulatedMode = was.pulseAccumulatedMode;
  mon.expectedPulseRate = was.expectedPulseRate;
  mon.trackUnloads = was.trackUnloads;
  mon.unloadEmptyHeight = was.unloadEmptyHeight;
  mon.unloadDropThreshold = was.unloadDropThreshold;
  mon.unloadDropPercent = was.unloadDropPercent;
  mon.unloadAlarmSms = was.unloadAlarmSms;
  mon.unloadAlarmEmail = was.unloadAlarmEmail;
}

/**
 * Parse monitor configuration fields from a JSON object into a MonitorConfig.
 * Fields absent from the JSON are left as the caller set them: initMonitorDefaults() for a
 * configuration from flash, resetMonitorForUpdate() for one from the server.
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
      // The field holds up to 65535 s (18.2 h): a longer time is cut to that. Read as a uint16_t it
      // would come out as 0, which stands for the default of 30 minutes.
      const uint32_t dur = durations[r].as<uint32_t>();
      mon.relayMomentarySeconds[r] = (dur > 65535UL) ? (uint16_t)65535 : (uint16_t)dur;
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
  // Explicit field takes priority; otherwise derived from the object type
  const char *muStr = t["measurementUnit"].as<const char *>();
  if (muStr && muStr[0] != '\0') {
    strlcpy(mon.measurementUnit, muStr, sizeof(mon.measurementUnit));
  } else {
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
        // A level is worked out in inches, whatever unit the sensor's range is given in (m, bar,
        // PSI): no unit is named, and the server shows inches.
        mon.measurementUnit[0] = '\0';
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
  // ...and a ceiling of 4000 ms. A try at a poll ends at its first request without an answer, so
  // on a dead bus it holds the loop for one time-out (SolarManager::poll()); the ceiling keeps that
  // well under WATCHDOG_TIMEOUT_SECONDS (30 s). A legitimate SunSaver/MRC-1 reply is sub-second, so
  // 4 s is a generous ceiling.
  if (sc.modbusTimeoutMs > 4000) sc.modbusTimeoutMs = 4000;
}

// false when no configuration was loaded. *unread (when given) then tells the two reasons apart:
// false, there is none (a first start: neither the file nor its .tmp is there, or nothing was
// ever saved in it), and the defaults are saved in its place; true, one is there and could not be
// read or understood just now, and must not be written over with the defaults. (The build that is
// not for Mbed has no .tmp to read and tells less: false only when the file is not there.)
static bool loadConfigFromFlash(ClientConfig &cfg, bool *unread) {
  if (unread) *unread = false;
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS file operations
    if (!mbedFS) return false;
    
    // The saved file whole, or nothing: its .tmp when only that is there (loading none would
    // write the defaults over it), and *unread set when a config is there and was not read.
    char *buffer = tankalarm_posix_read_whole("/cfg/client_config.json", (long)CLIENT_CONFIG_MAX_BYTES, unread);
    if (!buffer) {
      return false;
    }
    
    std::unique_ptr<JsonDocument> docPtr(new JsonDocument());
    if (!docPtr) {
      // (Not reached on the Opta: without memory Mbed's operator new stops the device, and does
      // not come back with nothing. Were it reached, a config is there and was not parsed.)
      free(buffer);
      if (unread) *unread = true;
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
    if (unread) *unread = true;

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
    if (unread) *unread = true;  // a config that is there, and is not understood
    Serial.println(F("Config deserialization failed"));
    return false;
  }
  if (unread) *unread = false;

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
  strlcpy(cfg.deviceUid, doc["deviceUid"].as<const char *>() ? doc["deviceUid"].as<const char *>() : "", sizeof(cfg.deviceUid));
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
    // Not "batteryLowV", "batteryCriticalV" and "batteryHighV", as a config update calls them:
    // under those names every client's file has the defaults of up to 2.7.1 (11.8, 11.5 and
    // 14.8 V), which were set for voltages that the charger was read 3.3 % too low in
    // (BATTERY_VOLTAGE_CRITICAL). They are not read, so a client takes the defaults of now.
    cfg.solarCharger.batteryLowVoltage = solarCfg["lowV"].is<float>() ? solarCfg["lowV"].as<float>() : BATTERY_VOLTAGE_LOW;
    cfg.solarCharger.batteryCriticalVoltage = solarCfg["criticalV"].is<float>() ? solarCfg["criticalV"].as<float>() : BATTERY_VOLTAGE_CRITICAL;
    cfg.solarCharger.batteryHighVoltage = solarCfg["highV"].is<float>() ? solarCfg["highV"].as<float>() : BATTERY_VOLTAGE_HIGH;
    cfg.solarCharger.alertOnLowBattery = solarCfg["alertOnLow"].is<bool>() ? solarCfg["alertOnLow"].as<bool>() : true;
    // Not "alertOnFault", as a config update calls it: under that name every client's file has the
    // false that was the default up to 2.4.0, from when the faults' registers were not known.
    cfg.solarCharger.alertOnFault = solarCfg["alertOnChargerFault"].is<bool>() ? solarCfg["alertOnChargerFault"].as<bool>() : true;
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
    cfg.solarCharger.alertOnFault = true;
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
  // Saved as a uint32_t (saveConfigToFlash()). is<int>() would load 0 for a time from 2038 on
  // (2^31), and a negative number as a time past every config's.
  cfg.configEpoch = doc["configEpoch"] | (uint32_t)0;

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
  solarCfg["lowV"] = cfg.solarCharger.batteryLowVoltage;            // these three: see loadConfigFromFlash()
  solarCfg["criticalV"] = cfg.solarCharger.batteryCriticalVoltage;
  solarCfg["highV"] = cfg.solarCharger.batteryHighVoltage;
  solarCfg["alertOnLow"] = cfg.solarCharger.alertOnLowBattery;
  solarCfg["alertOnChargerFault"] = cfg.solarCharger.alertOnFault;  // see loadConfigFromFlash()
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
    // Save the unit, or one the config named itself would be lost at the next start
    if (cfg.monitors[i].measurementUnit[0] != '\0') {
      t["measurementUnit"] = cfg.monitors[i].measurementUnit;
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

  // Nothing is written from a document that ran out of memory: it lacks what did not fit, and
  // the next start would take that for the config. Nor a text longer than a start loads
  // (CLIENT_CONFIG_MAX_BYTES): a start that cannot load the file runs on the defaults until the
  // server sends the whole config again (ensureConfigLoaded()). The text goes into a buffer of
  // its own size. The 4 KB buffer this had cut off a config of three monitors or more, which the
  // next start could not load. A save that fails leaves the file as it was, and
  // persistConfigIfDirty() tries again.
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
    Serial.println(F("Battery Voltage Monitoring:"));
    Serial.println(F("  - Read from the SunSaver MPPT over RS-485, or over a Vin divider"));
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

// The Notecard's hub settings by the power source, then its location and motion tracking turned
// off and its power-loss alert on: four requests, for each of which the Notecard library waits up
// to 30 seconds a try for an answer. Called from loop() (`kickWatchdog`: a config update, the
// hardware set up again, a Notecard that answers again), the watchdog is kicked before each request
// and after the last, as two requests answered that late would outlast its 30 seconds and restart
// the client before a config update is saved and its note deleted. (A Notecard that does not answer
// at all is tried up to six times within one request: the watchdog then restarts the client inside
// it, whatever is kicked outside the library.) initializeNotecard() kicks nothing, as setup() calls
// it before the watchdog is started.
static void configureNotecardHubMode(bool kickWatchdog) {
  // Configure Notecard hub mode based on power source
  if (kickWatchdog) {
    dfuKickWatchdog();
  }
  // The intervals that the Notecard has once it answers without an error, for
  // followPowerStateWithNotecard(): 0, not known, otherwise.
  int inboundSet = 0;
  int outboundSet = 0;
  J *req = notecard.newRequest("hub.set");
  if (req) {
    // Use configurable product UID - allows fleet-specific deployments without recompilation
    const char *productUid = (gConfig.productUid[0] != '\0') ? gConfig.productUid : DEFAULT_PRODUCT_UID;
    if (productUid[0] == '\0') {
      Serial.println(F("WARNING: No Product UID configured!"));
      Serial.println(F("  Set DEFAULT_PRODUCT_UID in ClientConfig.h and build again."));
      addSerialLog("No Product UID - Notecard will not sync");
    } else {
      // No fleet beside it: hub.set takes none. A device's fleet is set in Notehub.
      JAddStringToObject(req, "product", productUid);
    }
    Serial.print(F("Product UID: "));
    Serial.println(productUid);
    
    // Power saving configuration based on power source
    int inboundMinutes = 0;
    int outboundMinutes = 0;
    if (gConfig.solarPowered) {
      // Solar powered: Use periodic mode with extended inbound check to save power,
      // at the power state's intervals (an hour and 6 hours in NORMAL, further apart in
      // ECO and LOW_POWER: notecardInboundMinutes(), notecardOutboundMinutes()).
      // When unconfigured, use a short inbound interval so the Notecard wakes
      // frequently to receive the first config push from the server.
      // configureNotecardHubMode() is called again by applyConfigUpdate(), which
      // restores SOLAR_INBOUND_INTERVAL_MINUTES once a monitor or the solar charger is
      // configured (awaitingConfiguration()).
      inboundMinutes = notecardInboundMinutes(gPowerState);
      outboundMinutes = notecardOutboundMinutes(gPowerState);
      JAddStringToObject(req, "mode", "periodic");
      JAddIntToObject(req, "outbound", outboundMinutes);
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
      } else {
        inboundSet = inboundMinutes;
        outboundSet = outboundMinutes;
      }
      notecard.deleteResponse(rsp);
    } else {
      Serial.println(F("WARNING: hub.set no response (Notecard not ready?)"));
    }
  }
  gNotecardInboundMinutes = inboundSet;
  gNotecardOutboundMinutes = outboundSet;
  
  // Disable GPS location tracking for power savings
  // GPS is one of the most power-hungry components on the Notecard and is not used by this application
  if (kickWatchdog) {
    dfuKickWatchdog();
  }
  req = notecard.newRequest("card.location.mode");
  if (req) {
    JAddStringToObject(req, "mode", "off");
    notecard.sendRequest(req);
  }
  
  // Disable accelerometer motion tracking for power savings
  // The accelerometer is not used by this sensor monitoring application
  // card.motion.sync controls motion-triggered syncing; stop prevents
  // the Notecard from syncing on motion detection.
  if (kickWatchdog) {
    dfuKickWatchdog();
  }
  req = notecard.newRequest("card.motion.sync");
  if (req) {
    JAddBoolToObject(req, "stop", true);
    notecard.sendRequest(req);
  }

  // Have the Notecard tell when the 12 V supply goes, and when it is back. The expansion's
  // capacitor keeps the Notecard going for a while after the Opta is off: it writes a note of its
  // own to _health.qo then ("alert") and syncs at once ("sync"), and Notehub's route
  // PowerToServerRelay brings it to the server, which emails the admin (POWER_INBOX_FILE). Blues
  // sets this at the factory without "usb", which its reference says the other two need. The
  // Notecard keeps the setting across restarts: it is sent each time for one that was set back to
  // new, or replaced.
  if (kickWatchdog) {
    dfuKickWatchdog();
  }
  req = notecard.newRequest("card.voltage");
  if (req) {
    JAddBoolToObject(req, "usb", true);
    JAddBoolToObject(req, "alert", true);
    JAddBoolToObject(req, "sync", true);
    if (!notecard.sendRequest(req)) {
      Serial.println(F("WARNING: the Notecard's power-loss alert was not set (card.voltage)"));
      addSerialLog("Power-loss alert not set (card.voltage)");
    }
  }
  if (kickWatchdog) {
    dfuKickWatchdog();
  }
}

// The Notecard's intervals on solar power in a power state, in minutes: how long it waits at most
// between its check-ins with Notehub for notes from the server (hub.set "inbound"), and between
// its syncs of notes that were sent without a sync of their own (hub.set "outbound"). An hour and
// 6 hours in NORMAL; POWER_ECO_INBOUND_MULTIPLIER and POWER_ECO_OUTBOUND_MULTIPLIER times as long
// in ECO, and POWER_LOW_*_MULTIPLIER times in LOW_POWER and CRITICAL_HIBERNATE (where the client
// reads its configuration alone of the inbound notes, and the day's firmware check makes a sync of
// its own). A note sent with a sync of its own (an alarm, the daily report, a reading the server
// asked for) goes at once in every state. While the client awaits its configuration the Notecard
// looks for it every AWAITING_CONFIG_SOLAR_INBOUND_MINUTES in every state, and its outbound
// interval is NORMAL's.
static int notecardInboundMinutes(PowerState state) {
  if (awaitingConfiguration()) {
    return AWAITING_CONFIG_SOLAR_INBOUND_MINUTES;
  }
  if (state == POWER_STATE_ECO) {
    return SOLAR_INBOUND_INTERVAL_MINUTES * POWER_ECO_INBOUND_MULTIPLIER;
  }
  if (state == POWER_STATE_LOW_POWER || state == POWER_STATE_CRITICAL_HIBERNATE) {
    return SOLAR_INBOUND_INTERVAL_MINUTES * POWER_LOW_INBOUND_MULTIPLIER;
  }
  return SOLAR_INBOUND_INTERVAL_MINUTES;
}

static int notecardOutboundMinutes(PowerState state) {
  if (awaitingConfiguration()) {
    return SOLAR_OUTBOUND_INTERVAL_MINUTES;
  }
  if (state == POWER_STATE_ECO) {
    return SOLAR_OUTBOUND_INTERVAL_MINUTES * POWER_ECO_OUTBOUND_MULTIPLIER;
  }
  if (state == POWER_STATE_LOW_POWER || state == POWER_STATE_CRITICAL_HIBERNATE) {
    return SOLAR_OUTBOUND_INTERVAL_MINUTES * POWER_LOW_OUTBOUND_MULTIPLIER;
  }
  return SOLAR_OUTBOUND_INTERVAL_MINUTES;
}

// Gives the Notecard the intervals of the power state (above) once the state has asked for them
// for NOTECARD_INTERVAL_HOLD_MS; loop() calls it after updatePowerState(). A state that comes and
// goes sooner changes nothing on the Notecard: NORMAL, for one, comes back for as long as the
// charger's link is down (updatePowerState() has no voltage then). A hub.set that fails is tried
// again a hold later, and what the Notecard has is then not known (it may have taken a request
// whose answer was lost), so a state that goes back to the one before still has its intervals
// sent. Only on solar power (the grid's Notecard is continuous), while the Notecard answers
// (checkNotecardHealth() sets the hub settings again when it answers again), and outside a service
// window, whose end puts the state's intervals back (checkServiceWindowExpiry()).
static void followPowerStateWithNotecard(unsigned long now) {
  if (!gConfig.solarPowered || !gNotecardAvailable || gServiceWindowActive) {
    gNotecardIntervalsWaiting = false;
    return;
  }
  const int inbound = notecardInboundMinutes(gPowerState);
  const int outbound = notecardOutboundMinutes(gPowerState);
  if (inbound == gNotecardInboundMinutes && outbound == gNotecardOutboundMinutes) {
    gNotecardIntervalsWaiting = false;
    return;
  }
  if (!gNotecardIntervalsWaiting || inbound != gNotecardWaitingInbound || outbound != gNotecardWaitingOutbound) {
    gNotecardIntervalsWaiting = true;
    gNotecardWaitingInbound = inbound;
    gNotecardWaitingOutbound = outbound;
    gNotecardWaitingSinceMillis = now;
    return;
  }
  if (now - gNotecardWaitingSinceMillis < NOTECARD_INTERVAL_HOLD_MS) {
    return;
  }
  gNotecardWaitingSinceMillis = now;  // where the request fails, the next try is a hold later
  J *req = notecard.newRequest("hub.set");
  if (req == nullptr) {
    return;
  }
  JAddStringToObject(req, "mode", "periodic");
  JAddIntToObject(req, "outbound", outbound);
  JAddIntToObject(req, "inbound", inbound);
  if (!notecard.sendRequest(req)) {
    // The Notecard may have taken it and its answer been lost: what it has is not known, as after
    // the other setters' failures, so the state's intervals go again also where the state goes
    // back to the one it had before.
    gNotecardInboundMinutes = 0;
    gNotecardOutboundMinutes = 0;
    Serial.println(F("Notecard intervals: hub.set failed, tried again later"));
    return;
  }
  gNotecardInboundMinutes = inbound;
  gNotecardOutboundMinutes = outbound;
  gNotecardIntervalsWaiting = false;
  char msg[64];
  snprintf(msg, sizeof(msg), "Notecard sync: inbound %d min, outbound %d min", inbound, outbound);
  Serial.println(msg);
  addSerialLog(msg);
}

static void initializeNotecard() {
#ifdef DEBUG_MODE
  notecard.setDebugOutputStream(Serial);
#endif
  tankalarm_ensureNotecardBinding(notecard);

  // Configure hub mode (fire-and-forget — if the Notecard isn't ready yet,
  // these will silently fail; checkNotecardHealth() reconfigures hub mode
  // when the Notecard next responds, ensuring inbound sync is established).
  configureNotecardHubMode(false);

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

// Asks the Notecard for its device UID, the client's id, and keeps it in gDeviceUID. True when it
// gave one.
// (tests/host/charger_watch lifts this function and the next from this file by name, and runs them.)
static bool lookUpDeviceUid() {
  J *req = notecard.newRequest("hub.get");
  J *rsp = req ? notecard.requestAndResponse(req) : nullptr;
  if (!rsp) {
    return false;
  }
  const char *uid = JGetString(rsp, "device");
  const bool given = uid && uid[0] != '\0';
  if (given) {
    strlcpy(gDeviceUID, uid, sizeof(gDeviceUID));
    // Persist UID in config so it survives reboot even if the Notecard
    // hasn't synced yet on next startup (avoids phantom client IDs).
    if (strcmp(gConfig.deviceUid, uid) != 0) {
      strlcpy(gConfig.deviceUid, uid, sizeof(gConfig.deviceUid));
      gConfigDirty = true;
    }
  }
  notecard.deleteResponse(rsp);
  return given;
}

// Whether gDeviceUID is a Notecard's UID, and not the device label, which stands in for it until a
// Notecard has given one (initializeNotecard()). The config has it from then on, through a restart
// too, and nothing else is ever written there. Not by how gDeviceUID begins: a label can begin with
// "dev:" as well. The server takes no note under a label (isValidClientUid()), or files it as another
// client's where it looks like a UID.
static bool haveDeviceUid() {
  return gConfig.deviceUid[0] != '\0';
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
      configureNotecardHubMode(true);
    }
    gNotecardAvailable = true;
    gNotecardFailureCount = 0;
    gLastSuccessfulNotecardComm = millis();
    return true;  // Notecard is responding (I2C OK), just wireless issue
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
    configureNotecardHubMode(true);
  }
  gNotecardAvailable = true;
  gNotecardFailureCount = 0;
  gLastSuccessfulNotecardComm = millis();

  // Deferred UID resolution: if the Notecard wasn't ready at boot, the device
  // UID may still be a fallback (deviceLabel).  Now that the Notecard is
  // healthy, retry hub.get to obtain the real UID and persist it.
  if (gConfig.deviceUid[0] == '\0' && lookUpDeviceUid()) {
    Serial.print(F("Device UID resolved: "));
    Serial.println(gDeviceUID);
  }

  flushBufferedNotes();
  return true;
}

// Sends the Notecard a request with one argument at most, a flag that is set, and returns its answer,
// which the caller deletes: null when none came, or there was no memory for the request. (For an
// answer that does not come the Notecard library makes one of its own, an error with "{io}".) The
// library can wait up to 30 seconds for an answer while the modem is busy, so the watchdog is kicked
// before and after.
// (tests/host/notecard_link lifts this function from this file by name, and runs it.)
static J *askNotecard(const char *request, const char *flag) {
  J *req = notecard.newRequest(request);
  if (req == nullptr) {
    return nullptr;
  }
  if (flag != nullptr) {
    JAddBoolToObject(req, flag, true);
  }
  dfuKickWatchdog();
  J *rsp = notecard.requestAndResponse(req);
  dfuKickWatchdog();
  if (rsp != nullptr && strstr(JGetString(rsp, "err"), "{io}") != nullptr) {
    notecard.deleteResponse(rsp);
    return nullptr;
  }
  return rsp;
}

// Whether a Notecard that answers also gets through to Notehub, looked at about once an hour. A note
// that it takes is only in its queue: checkNotecardHealth() cannot tell. TankAlarm_NotecardLink.h
// has the rules: what shows a session, after how long without one the Notecard is late, and what is
// then asked of it, a sync that also takes it out of a penalty box and, after a day, a restart. A
// look costs no radio time. None is made while the Notecard does not answer (which is
// checkNotecardHealth()'s matter), while an update is staged, and in CRITICAL_HIBERNATE, where the
// battery has nothing to spare for a try: the first look after it counts that time too.
// (tests/host/notecard_link lifts this function from this file by name, and runs it.)
static void checkNotecardLink(unsigned long now) {
  if (now - gNotecardLinkMillis < NOTECARD_LINK_CHECK_MS || !gNotecardAvailable || gDfuInProgress ||
      gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
    return;
  }
  gNotecardLinkMillis = now;

  J *usage = askNotecard("card.usage.get");
  if (usage == nullptr) {
    gNotecardFailureCount++;
    return;  // the next look counts the time since the last one that had an answer
  }
  const bool counted = JGetString(usage, "err")[0] == '\0';
  const uint32_t received = (uint32_t)JGetInt(usage, "bytes_received");
  notecard.deleteResponse(usage);

  // hub.status can tell that a session is open. Whatever else comes of it leaves the count to decide:
  // a connection that failed is an error there ("unable to connect to notehub
  // {notehub-open-failure}"), and a Notecard that gives the count and no answer to this may well have
  // a modem that hangs.
  char why[256] = "";
  bool connected = false;
  J *hub = askNotecard("hub.status");
  if (hub != nullptr) {
    connected = JGetBool(hub, "connected");
    strlcpy(why, JGetString(hub, "err"), sizeof(why));
    notecard.deleteResponse(hub);
  } else {
    gNotecardFailureCount++;
  }
  if (!connected && !counted) {
    return;  // there may have been a session since the last look, and the next makes up for this one too
  }

  // The Notecard's own check-ins: what it was given, or what its power state asks for where that is
  // longer or it is not known what it has. On grid power it keeps a session open.
  int checkIn = 0;
  if (gConfig.solarPowered) {
    checkIn = notecardInboundMinutes(gPowerState);
    if (gNotecardInboundMinutes > checkIn) {
      checkIn = gNotecardInboundMinutes;
    }
  }

  const bool wasLate = gNotecardLink.wasLate();
  unsigned int hours = (unsigned int)(gNotecardLink.silentMinutes() / 60U);
  const notecardlink::Step step = gNotecardLink.look(now, connected, received, (uint32_t)checkIn);
  char msg[160];
  if (wasLate && !gNotecardLink.wasLate()) {
    snprintf(msg, sizeof(msg), "Notehub reached again after %u h or more", hours);
    Serial.println(msg);
    addSerialLog(msg);
  }
  if (step == notecardlink::STEP_NONE) {
    return;
  }

  hours = (unsigned int)(gNotecardLink.silentMinutes() / 60U);
  J *rsp = nullptr;
  if (step == notecardlink::STEP_SYNC) {
    // Why, in the Notecard's words: the error of hub.status, that of the last sync, and how things
    // stand now. Where they have no code in them, the last reason stays.
    J *status = askNotecard("hub.sync.status");
    if (status != nullptr) {
      const size_t used = strlen(why);
      snprintf(why + used, sizeof(why) - used, "%s%s", JGetString(status, "err"), JGetString(status, "status"));
      notecard.deleteResponse(status);
    }
    gNotecardLink.heardWhy(why);
    snprintf(msg, sizeof(msg), "Notehub not reached for %u h: asking for a sync %s", hours, gNotecardLink.why());
    rsp = askNotecard("hub.sync", "allow");
  } else {
    snprintf(msg, sizeof(msg), "Notehub not reached for %u h: restarting the Notecard", hours);
    rsp = askNotecard("card.restart");
    // Until it is back: the health check finds it, and gives it its settings and the notes that
    // were buffered meanwhile.
    gNotecardAvailable = false;
  }
  Serial.println(msg);
  addSerialLog(msg);
  const char *err = JGetString(rsp, "err");
  if (rsp == nullptr || (err != nullptr && err[0] != '\0')) {
    Serial.print(F("WARNING: the Notecard did not take it: "));
    Serial.println((rsp == nullptr) ? "no answer" : err);
  }
  if (rsp != nullptr) {
    notecard.deleteResponse(rsp);
  }
}

// Reads the cellular signal, as the Notecard measured it at its last session (the modem stays off),
// and returns whether it is especially weak: the daily report carries it only then. Blues puts all
// of it into "net". What is not there reads as 0, and 0 bars is no reading, in Blues' words too.
// False while the Notecard does not answer.
// (tests/host/notecard_link lifts this function from this file by name, and runs it.)
static bool readWeakSignal(SignalReading &signal) {
  memset(&signal, 0, sizeof(signal));
  J *rsp = gNotecardAvailable ? askNotecard("card.wireless") : nullptr;
  if (rsp == nullptr) {
    return false;
  }
  J *net = JGetObject(rsp, "net");
  if (net != nullptr) {
    signal.bars = (int)JGetInt(net, "bars");
    signal.rssi = (int)JGetInt(net, "rssi");
    signal.rsrp = (int)JGetInt(net, "rsrp");
    signal.rsrq = (int)JGetInt(net, "rsrq");
    const char *rat = JGetString(net, "rat");
    if (rat != nullptr) {
      strlcpy(signal.rat, rat, sizeof(signal.rat));
    }
  }
  notecard.deleteResponse(rsp);
  return tankalarm_signalIsWeak(signal.bars);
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
    gClockLookMillis = millis();
    gSinceSyncMs = 0;
    gLastSuccessfulNotecardComm = millis();
    gNotecardFailureCount = 0;
  }
  notecard.deleteResponse(rsp);
}

// How long the client has run, in milliseconds: millis(), which starts over every 49.7 days, counted
// on. Two looks less than 49.7 days apart count the time between them right, and the clock's looks
// are looks at this as well (keepClock()). The solar charger's alarms and its part of the daily
// report say it in seconds, as "up" (sendChargerAlarm(), appendChargerDayToDaily()): the server
// puts what one run of the client says of its charger in the order of that figure
// (charger::runTime()), and a figure that started over with millis() would make what the client
// found after that the older word.
static uint64_t runMillis() {
  const uint32_t now = (uint32_t)millis();
  gRunMs += (uint32_t)(now - gRunLookMillis);
  gRunLookMillis = now;
  return gRunMs;
}

// Adds the time since the last look to the time since the sync (gSinceSyncMs). Two looks less
// than 49.7 days apart count the time between them right, across a wrap of millis() too.
static void keepClock() {
  const unsigned long now = millis();
  gSinceSyncMs += (unsigned long)(now - gClockLookMillis);
  gClockLookMillis = now;
  runMillis();
}

static double currentEpoch() {
  if (gLastSyncedEpoch <= 0.0) {
    return 0.0;
  }
  keepClock();
  return gLastSyncedEpoch + (double)gSinceSyncMs / 1000.0;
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
  keepClock();
  if (gSinceSyncMs > 6ULL * 60ULL * 60ULL * 1000ULL || gLastSyncedEpoch <= 0.0) {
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

// Starts the watchdog (setup()), and once it runs, has the Notecard library kick it before and
// right after each of its transactions with the Notecard, answered or not: every request of this
// sketch's and of the Common library's (the firmware update's dfu.get reads too), and those of
// code still to come. The library waits up to 30 seconds for an answer to begin (29 plus 1, in
// note-c's _noteTransaction_calculateTimeoutMs()), and a pass of loop() can go on from a request
// to its safeSleep(), whose first kick comes only after the first piece of its sleep (5 s in ECO,
// 15 s in LOW_POWER and CRITICAL_HIBERNATE): kicked only before the request, the watchdog could
// restart the client between the two. Kicked at both ends, a request has the watchdog's 30
// seconds to itself, and what follows it has them again.
// The kick goes in as note-c's Notecard lock and unlock (NoteSetFnNoteMutex(), which note-c calls
// around each transaction on every path out of it, and around its own hook setters). The sketch
// uses the Notecard from loop() alone, so no lock is wanted there; Notecard::begin() and end()
// leave the two as they are. They are set only once the watchdog has started: on the Opta a kick
// before the start refreshes a watchdog handle that only the start fills in. A Notecard that does
// not answer at all is tried again by note-c up to five more times inside the one call (after an
// I/O error or a try with no answer), and the watchdog restarts the client during that call, as
// it did before: no kick reaches it there.
// (tests/host/notecard_kick lifts this function from this file by name, and runs it.)
static void startWatchdog() {
#ifdef TANKALARM_WATCHDOG_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Mbed OS Watchdog
    uint32_t timeoutMs = WATCHDOG_TIMEOUT_SECONDS * 1000;
    if (mbedWatchdog.start(timeoutMs)) {
      Serial.print(F("Mbed Watchdog enabled: "));
      Serial.print(WATCHDOG_TIMEOUT_SECONDS);
      Serial.println(F(" seconds"));
      notecard.setFnNoteMutex(dfuKickWatchdog, dfuKickWatchdog);
    } else {
      Serial.println(F("Warning: Watchdog initialization failed"));
    }
  #else
    // STM32duino Watchdog
    IWatchdog.begin(WATCHDOG_TIMEOUT_SECONDS * 1000000UL);
    Serial.print(F("Watchdog timer enabled: "));
    Serial.print(WATCHDOG_TIMEOUT_SECONDS);
    Serial.println(F(" seconds"));
    notecard.setFnNoteMutex(dfuKickWatchdog, dfuKickWatchdog);
  #endif
#else
  Serial.println(F("Warning: Watchdog timer not available on this platform"));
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

// The Notecard hub mode that a staging of a firmware update puts back when it fails
// (enableDfuMode(), tankalarm_performMcubootUpdate()): continuous on grid power, and on solar
// power while a service window is open, so that the window keeps its continuous mode until
// checkServiceWindowExpiry() ends it at its time (a press of the USER button opens one in the
// pass in which its update watch can stage an update); periodic otherwise.
static const char *dfuRestoreHubMode() {
  return (!gConfig.solarPowered || gServiceWindowActive) ? "continuous" : "periodic";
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
  // The solar panel's day and its time without sun as they are now: the restart into the new
  // firmware would otherwise take them back to a flash copy up to 6 hours old. Only with solar
  // monitoring on: without it the watch is not fed, and a client that never had it on has no
  // flash copy and is to get none.
  if (gConfig.solarCharger.enabled) {
    savePanelDay();
  }
  // The solar reader is stopped below, and started again when the update fails: the first poll
  // after that stands for no time, and starts a run of sun over.
  gPanelWatch.pollsStopped();

  const char *restoreMode = dfuRestoreHubMode();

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
    // The staging's own hub.set gave the Notecard its hub mode back alone, and where that failed
    // it can still be in DFU mode: what it has is not known, so followPowerStateWithNotecard()
    // gives it periodic mode at the power state's intervals a hold later (on solar power, outside
    // a service window).
    gNotecardInboundMinutes = 0;
    gNotecardOutboundMinutes = 0;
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

// Whether a configuration from the server is whole, as the server's client config page always
// sends one: the monitors (an array, an empty one too) and the settings that every client has
// (site, label, sample interval, time of the daily report). While the saved configuration could
// not be read, only such a one is taken (pollForConfigUpdates()). What a whole one does not name
// then keeps what the defaults gave it, not what the unread file holds: the page sends only a part
// of the settings (not, for example, the power thresholds, the health check's interval, the
// charger's alerts and Modbus settings, or a monitor's unload tracking), and applyConfigUpdate()
// merges into what runs, where a monitor after the first starts from 0.
// (tests/host/config_start lifts this function from this file by name, and runs it, and reads
// what the page sends from the server sketch.)
static bool isWholeClientConfig(const JsonDocument &doc) {
  return doc["sensors"].is<JsonArrayConst>() && !doc["site"].isNull() && !doc["deviceLabel"].isNull() &&
         !doc["sampleSeconds"].isNull() && !doc["reportHour"].isNull() && !doc["reportMinute"].isNull();
}

// (tests/host/config_start lifts this function from this file by name, and runs it.)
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
          // The time the server sent this config at ("_ts"), in whole seconds. A server sends it
          // whole since S-T03; before, it sent its clock with a fraction of a second, which
          // `doc["_ts"] | (uint32_t)0` read as 0 (ArduinoJson gives the default for a number
          // with a fraction), so no config was ever set aside as older than the one held (H-01).
          // Any number is taken here and cut to its second. None, or one below 1 or past what
          // configEpoch holds, is no time: the config is applied, and configEpoch stays.
          uint32_t inboundTs = 0;
          if (doc["_ts"].is<double>()) {
            const double ts = doc["_ts"].as<double>();
            if (ts >= 1.0 && ts < 4294967296.0) {
              inboundTs = (uint32_t)ts;
            }
          }
          
          if (gConfigUnread && !isWholeClientConfig(doc)) {
            // The saved configuration is there and could not be read at the start: the defaults
            // run. A part of a configuration would be merged into them and then saved in the place
            // of the one that is still there, and every setting it does not name would be lost.
            // Neither its contents nor its time can be compared with it. So it is refused, and the
            // server is told; a whole one is taken. The note stays in config.qi until the Notecard
            // has taken the answer: the next poll refuses it again and sends the answer again (the
            // serial port prints the refusal at each poll, the log that the server can ask for
            // keeps it only when its answer is taken), and a start that reads the saved
            // configuration merges it, unless its time is read and is not later than the saved
            // configuration's. While the answer fails, the notes after it wait, the server's
            // hourly resends of this part among them; once answers are taken, the notes are taken
            // one a poll, and each part is refused and answered.
            Serial.println(F("Partial config refused: the saved configuration could not be read"));
            ackSent = sendConfigAck(false, "Not applied: saved config unreadable; send the whole config", cv);
            if (ackSent) {
              addSerialLog("Partial config refused: saved config unreadable");
            }
          } else if (inboundTs > 0 && inboundTs <= gConfig.configEpoch) {
            Serial.print(F("Ignoring obsolete queued config (newer version already active). Inbound TS: "));
            Serial.print(inboundTs);
            Serial.print(F(" Active TS: "));
            Serial.println(gConfig.configEpoch);
            if (gConfigDirty) {
              // The config held is not in flash yet (persistConfigIfDirty()): an "applied" answer
              // would end the server's sending of a config that a restart would lose. The ACK owed
              // for the config held goes once it is saved, and the server sends again what has no
              // answer. The note goes all the same, so that a newer one behind it is taken.
              Serial.println(F("Not answered: the config held is not saved yet"));
              ackSent = true;
            } else {
              // Send config ACK indicating that we took it but bypassed it to prevent overwriting.
              // The note stays in config.qi until the ACK is queued: the next poll takes it again.
              ackSent = sendConfigAck(true, "Config bypassed: newer version already exists", cv);
            }
          } else {
            if (inboundTs > 0) {
              gConfig.configEpoch = inboundTs;  // saved with the config (persistConfigIfDirty())
            }
            applyConfigUpdate(doc);
            // BugFix v1.6.2 (I-11): Defer ACK until persistence succeeds.
            // Store the config version and mark pending — persistConfigIfDirty()
            // will send the ACK after saveConfigToFlash() completes.
            strlcpy(gPendingConfigAckVersion, cv, sizeof(gPendingConfigAckVersion));
            gPendingConfigAck = true;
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

    // If alarm was latched, send clear to server before resetting
    if (gMonitorState[i].highAlarmLatched || gMonitorState[i].lowAlarmLatched) {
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
    gMonitorState[i].highAlarmLatched = false;
    gMonitorState[i].lowAlarmLatched = false;
    gMonitorState[i].pendingAlarm = ALARM_PENDING_NONE;  // C-T01: latches reset; drop any unsent edge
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
  configureNotecardHubMode(true);
  
  Serial.println(F("Hardware reinitialized after config update"));
}

static void resetTelemetryBaselines() {
  for (uint8_t i = 0; i < MAX_MONITORS; ++i) {
    gMonitorState[i].lastReportedValue = -9999.0f;
  }
}

static void clearPendingConfigAckState() {
  gPendingConfigAck = false;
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
  if (sendConfigAck(gPendingConfigAckSuccess, gPendingConfigAckMessage, gPendingConfigAckVersion)) {
    clearPendingConfigAckState();
  } else {
    schedulePendingConfigAckRetry();
  }
}

// Takes a text of a configuration over. A value that is missing or no text leaves what is there.
static void takeConfigText(JsonVariantConst value, char *out, size_t outSize) {
  const char *text = value.as<const char *>();
  if (text) {
    strlcpy(out, text, outSize);
  }
}

static void applyConfigUpdate(const JsonDocument &doc) {
  bool hardwareChanged = false;
  const bool wasAwaiting = awaitingConfiguration();
  // The settings by which a client comes into a power state, as they are before this configuration
  const PowerSettings powerSettingsBefore = powerSettingsNow();
  
  takeConfigText(doc["site"], gConfig.siteName, sizeof(gConfig.siteName));
  takeConfigText(doc["deviceLabel"], gConfig.deviceLabel, sizeof(gConfig.deviceLabel));
  takeConfigText(doc["serverFleet"], gConfig.serverFleet, sizeof(gConfig.serverFleet));
  takeConfigText(doc["clientFleet"], gConfig.clientFleet, sizeof(gConfig.clientFleet));
  // Product UID: allow server to push a Notehub product UID to unconfigured devices
  if (!doc["productUid"].isNull()) {
    const char *newPuid = doc["productUid"].as<const char *>();
    if (newPuid && strcmp(gConfig.productUid, newPuid) != 0) {
      strlcpy(gConfig.productUid, newPuid, sizeof(gConfig.productUid));
      hardwareChanged = true;  // Product UID change requires Notecard hub.set reconfiguration
    }
  }
  // Figures outside their range leave what is there: 0 seconds would sample in every pass of
  // loop(), and an hour past 23 would put the daily report days ahead.
  if (doc["sampleSeconds"].is<uint16_t>() && doc["sampleSeconds"].as<uint16_t>() > 0) {
    gConfig.sampleSeconds = doc["sampleSeconds"].as<uint16_t>();
  }
  if (doc["reportHour"].is<uint8_t>() && doc["reportHour"].as<uint8_t>() < 24) {
    gConfig.reportHour = doc["reportHour"].as<uint8_t>();
  }
  if (doc["reportMinute"].is<uint8_t>() && doc["reportMinute"].as<uint8_t>() < 60) {
    gConfig.reportMinute = doc["reportMinute"].as<uint8_t>();
  }
  takeConfigText(doc["dailyEmail"], gConfig.dailyEmail, sizeof(gConfig.dailyEmail));
  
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
    if (prevType != bt || prevNominal != nominalV || prevEnabled != gConfig.batteryMonitor.enabled) {
      Serial.print(F("Battery config updated: type="));
      Serial.print(batteryTypeLabel(bt));
      Serial.print(F(" nominalV="));
      Serial.print(nominalV);
      Serial.print(F(" enabled="));
      Serial.println(gConfig.batteryMonitor.enabled ? F("yes") : F("no"));
    }
  }

  // Handle solar charger (SunSaver MPPT via RS-485) configuration update.
  // I-24 fix (v1.6.13): mirror the loadConfigFromFlash()/saveConfigToFlash()
  // schema so server-pushed solarCharger changes actually take effect at
  // runtime instead of being silently dropped and overwritten on next save.
  // If the enabled flag or transport parameters change, restart the
  // SolarManager so the RS-485 transport picks up the new settings.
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

    bool transportChanged = (prevSlave != gConfig.solarCharger.modbusSlaveId) ||
                            (prevBaud  != gConfig.solarCharger.modbusBaudRate) ||
                            (prevTo    != gConfig.solarCharger.modbusTimeoutMs);

    // Sanitize and clamp configuration parameters (Task 1.3)
    sanitizeSolarConfig(gConfig.solarCharger);

    if (gConfig.solarCharger.enabled && (!prevEnabled || transportChanged)) {
      // The charger may be another one, or nobody read it for a while: what its watch knows of LOAD
      // and of the faults, and which of them it told, is not of this one now. (A new time-out alone
      // changes nothing about who answers.)
      if (!prevEnabled || prevSlave != gConfig.solarCharger.modbusSlaveId ||
          prevBaud != gConfig.solarCharger.modbusBaudRate) {
        gChargerWatch = charger::Watch();
        gChargerRounds = charger::Rounds();
        gChargerLog.reset();
        // Nor are the battery's alarms that went out by its readings, and the text of a critical
        // battery (noteSolarAlert()).
        gSolarAlarmSent = 0;
        gSolarCriticalTold = false;
      }
      // (Re)initialize transport with the new config.
      gSolarManager.end();
      // The polls start over, on a line that may be another one: for the solar panel's watch
      // the first of them stands for no time (panelday::Watch::pollsStopped()).
      gPanelWatch.pollsStopped();
      if (gSolarManager.begin(gConfig.solarCharger)) {
        Serial.println(F("Solar charger reinitialized via config update"));
        addSerialLog("Solar charger reinitialized via config update");
      } else {
        Serial.println(F("Solar charger reinit FAILED via config update"));
        addSerialLog("Solar charger reinit failed via config update");
      }
    } else if (!gConfig.solarCharger.enabled && prevEnabled) {
      gSolarManager.end();
      Serial.println(F("Solar charger disabled via config update"));
      addSerialLog("Solar charger disabled via config update");
    } else if (gConfig.solarCharger.enabled && prevEnabled && !transportChanged) {
      // Non-transport change: refresh thresholds/flags directly (Task 1.1)
      uint16_t prevPoll = gSolarManager.getConfig().pollIntervalSec;
      gSolarManager.setConfig(gConfig.solarCharger);
      if (prevPoll != gConfig.solarCharger.pollIntervalSec) {
        gSolarManager.forcePollSoon();
        // The watch judges the time since the poll before by how far apart the polls come now:
        // the first one at the new interval stands for no time (panelday::Watch::pollsStopped()).
        // A reading of the reader's start that is still to go to the watch was taken before
        // this, and is let go (dropPanelStartRead()).
        gPanelWatch.pollsStopped();
        dropPanelStartRead();
      }
      Serial.println(F("Solar: runtime config refreshed (no transport restart)"));
    }
  }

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
    if (vinCfg["includeInDaily"].is<bool>()) {
      gConfig.vinMonitor.includeInDailyReport = vinCfg["includeInDaily"].as<bool>();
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
      // The stored boot count and report time only. A full load here put the stored sunset
      // flag back over the one cleared two lines up, and an older report time over this run's.
      takeStoredSolarCounters();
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
    }

    const uint8_t oldCount = gConfig.monitorCount;
    gConfig.monitorCount = newCount;
    for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
      // Capture previous state before config update
      bool wasAlarmsEnabled = gConfig.monitors[i].alarmsEnabled;
      bool wasStuckEnabled = gConfig.monitors[i].stuckDetectionEnabled;
      char wasRelayTarget[48];
      strlcpy(wasRelayTarget, gConfig.monitors[i].relayTargetClient, sizeof(wasRelayTarget));
      uint8_t wasRelayMask = gConfig.monitors[i].relayMask;

      JsonObjectConst t = sensors[i];
      resetMonitorForUpdate(gConfig.monitors[i], i, i >= oldCount);
      parseMonitorFromJson(gConfig.monitors[i], t, i);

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
          // C-T01: no NEW-B re-assertion here; reinitializeHardware() below clears the latch
          // and sends a clear (see validateSensorReading())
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
          // Deactivate relays using the OLD config (where the target/mask was)
          if (wasRelayTarget[0] != '\0' && wasRelayMask != 0) {
            triggerRemoteRelays(wasRelayTarget, wasRelayMask, false);
          }
          uint8_t activeMask = getMonitorActiveRelayMask(i);
          deactivateRelayForMonitor(i, activeMask);
          Serial.print(F("Relay deactivated: config removed/changed for monitor "));
          Serial.println(i);
        }
      }

      // Side effect: reset accumulated state when pulse mode config changes
      if (!t["pulseAccumulatedMode"].isNull() || !t["rpmAccumulatedMode"].isNull()) {
        atomicResetPulses(i);
        gRpmAccumulatedStartMillis[i] = millis();
        gRpmAccumulatedInitialized[i] = false;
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

  // Where this configuration changed a setting that the battery's readings are judged by, the
  // row of readings that ask for another power state starts over, and where it changed one by
  // which the client came into the state that it is in, the next readings decide the state anew.
  // Called for every configuration, whatever it names: it tells which of them this one is.
  startBatteryWatchOver(powerSettingsBefore);

  // A configuration from the server is saved, also over a saved one that could not be read (only a
  // whole one comes here then: pollForConfigUpdates()).
  gConfigUnread = false;
  gConfigDirty = true;
  
  // The power state stays: the readings that follow decide (startBatteryWatchOver()), and a
  // change goes the way of every other one (changePowerState()). Up to v2.6.0 the state was set
  // to NORMAL here without a word for every configuration that names its sensors. A client whose
  // battery still read low then said that it had just left NORMAL. Now that a client in
  // CRITICAL_HIBERNATE takes a configuration too (loop()), it would wake with its relays left off
  // and send its text again a few readings later, once for each copy of a configuration that the
  // server sends again.
  if (hardwareChanged && gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
    // The client sleeps: it reads no sensor and says nothing of them. What a configuration does
    // to the sensors waits until it is awake again (changePowerState()), as it did up to v2.6.0,
    // when the configuration itself waited. Setting the sensors up again takes back every alarm
    // that stands, at the server too, and only the readings after it raise an alarm again: in
    // CRITICAL_HIBERNATE none follow, so the server would show a tank in alarm as in order for
    // as long as the client sleeps. The relays that come back after the sleep go by the alarms
    // too. The Notecard's settings do not wait (reinitializeHardware() sets them otherwise).
    gSensorSetupOwed = true;
    configureNotecardHubMode(true);
  } else if (hardwareChanged) {
    reinitializeHardware();
    // Hardware change invalidates old sensor baselines — force fresh readings
    resetTelemetryBaselines();
  } else if (awaitingConfiguration() != wasAwaiting) {
    // The solar charger alone was turned on or off on a client without monitors: the Notecard's
    // inbound interval follows (reinitializeHardware() sets it whenever the hardware changed).
    configureNotecardHubMode(true);
  }
  
  printHardwareRequirements(gConfig);
  printConfigSummary();
  scheduleNextDailyReport();
  Serial.println(F("Configuration updated from server"));
  addSerialLog("Config updated from server");
}

// (tests/host/config_start lifts this function from this file by name, and runs it.)
static void persistConfigIfDirty() {
  // While gConfigUnread is up, what is in memory is the defaults, with at most what the device
  // found out by itself set in them (its UID, the address of its current loop module): not saved
  // over a configuration that could not be read. A whole configuration from the server lifts this
  // (applyConfigUpdate(); a part of one is refused), and the flag that asks for the save stays up.
  if (!gConfigDirty || gConfigUnread) {
    return;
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
      strlcpy(gPendingConfigAckMessage, "Config applied and persisted", sizeof(gPendingConfigAckMessage));
      attemptPendingConfigAckSend();
    }
  } else {
    // Persistence failed — notify server so it can flag the issue.
    if (gPendingConfigAck) {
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
  const uint32_t epoch = noteEpochMinute(currentEpoch());
  if (epoch > 0) {
    doc["t"] = epoch;
  }

  publishNote(DIAG_FILE, doc, false);  // false = don't force immediate sync
  Serial.print(F("I2C recovery event published (trigger="));
  Serial.print((uint8_t)trigger);
  Serial.println(F(")"));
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
    nfState.recoveryCount = 0;  // the good readings of a recovery have to be in a row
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
    if (isCurrentLoop && cfg.hasLearnedCalibration) {
      // A learned line can run past the range that was entered: that is what it is for, where the
      // fluid or the range was entered wrong. A full tank must not count as a failed sensor.
      const float lineEnd = fmaxf(loopCurrentToReading(cfg, CURRENT_LOOP_FAULT_MA),
                                  loopCurrentToReading(cfg, CURRENT_LOOP_OVER_RANGE_MA));
      maxValid = fmaxf(maxValid, lineEnd * 1.1f);
    }
    minValid = -maxValid * 0.1f;
  } else if (cfg.sensorInterface == SENSOR_DIGITAL) {
    // Digital sensors have simple 0/1 values
    minValid = -0.5f;
    maxValid = 1.5f;
  } else {
    // RPM and other sensors without native range: nothing says how high they can go. A reading
    // far above the high limit is what the alarm is for, not a failed sensor.
    minValid = -0.5f;
    maxValid = 1e9f;
  }
  
  if (reading < minValid || reading > maxValid) {
    state.clFault = CL_FAULT_BAD_RANGE;
    state.recoveryCount = 0;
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
  // And a switch: it reads 0 or 1 and stays there for months. Taken for stuck, it would raise a
  // false alarm, and its own alarm would come only after the "recovery".
  bool exemptFromStuck = (cfg.trackUnloads && state.unloadTracking) || cfg.sensorInterface == SENSOR_DIGITAL;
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
      state.clFault = CL_FAULT_STUCK;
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
      // to alarm before the latch clears, it is sent then. Two other recoveries are not
      // hooked. A config update that turns stuck detection off publishes sensor-recovered,
      // but reinitializeHardware() then clears every latch, this pending edge with it, and
      // sends a clear (NEW-A), so client and server agree and the level re-latches from fresh
      // samples; C-A02 must re-assert there if it keeps latches across a config save. The I2C
      // sensor-only recovery in loop() clears sensorFailed silently; the server's
      // fresh-telemetry sensor-fault self-clear still drops the level alarm on that path (C-A04).
      if (cfg.alarmsEnabled && state.pendingAlarm == ALARM_PENDING_NONE) {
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
    }
  }
  state.lastValidReading = reading;
  state.hasLastValidReading = true;
  return true;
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
  // Use explicit bounds check for channel (0-7 are the Opta's own inputs I1-I8)
  int channel = (cfg.primaryPin >= 0 && cfg.primaryPin < 8) ? cfg.primaryPin : 0;

  // Validate that we have a valid sensor range configured
  if (cfg.sensorRangeMax <= cfg.sensorRangeMin || cfg.analogVoltageMax <= cfg.analogVoltageMin) {
    return NAN; // Invalid configuration — fault rather than report a plausible-but-fake 0
  }

  // Read voltage (12 bits; 4095 stands for OPTA_ANALOG_FULL_SCALE_VOLTS at the terminal)
  float total = 0.0f;
  const uint8_t samples = 8;
  for (uint8_t s = 0; s < samples; ++s) {
    int raw = analogRead(channel);
    total += (float)raw / 4095.0f * OPTA_ANALOG_FULL_SCALE_VOLTS;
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
    gLastClFaultReason = CL_FAULT_BAD_RANGE;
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
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
      mbedWatchdog.kick();
#else
      IWatchdog.reload();
#endif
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
    // Preserve the raw reading in currentSensorMa (already set above) so telemetry
    // can surface it for diagnosis, and flag the fault explicitly instead of returning NAN
    // with a stale fault reason.
    gLastClFaultReason = CL_FAULT_UNDER_RANGE;
    gMonitorState[idx].sampleReused = true;
    return NAN;
  }

  gCurrentLoopReadsOk++;
  gLastClFaultReason = CL_FAULT_NONE;
  return loopCurrentToReading(cfg, milliamps);
}

/**
 * What a loop current stands for: inches for a level, the range's own unit for a gas pressure.
 * The server works the same figure out from the current that it is sent
 * (convertMaToLevelWithTemp()): a change here belongs there too. tests/host/loop_levels holds the
 * two together.
 */
static float loopCurrentToReading(const MonitorConfig &cfg, float milliamps) {
  if (cfg.hasLearnedCalibration) {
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

  const MonitorConfig &cfg = gConfig.monitors[idx];

  switch (cfg.sensorInterface) {
    case SENSOR_DIGITAL:      return readDigitalSensor(cfg, idx);
    case SENSOR_ANALOG:       return readAnalogSensor(cfg, idx);
    case SENSOR_CURRENT_LOOP: {
      const float reading = readCurrentLoopSensor(cfg, idx);
      gMonitorState[idx].clFault = gLastClFaultReason;  // the next sensor's read changes it
      return reading;
    }
    case SENSOR_PULSE:        return readPulseSensor(cfg, idx);
    default:                  return NAN;  // Unknown/invalid interface — treat as a fault, not a 0 reading
  }
}

// True when every 4-20 mA sensor fails, and each of them on the bus: no answer from the A0602, or
// none that is whole. It may have locked up then, and recovering the bus can help.
// A current that came through (UNDER_RANGE, OVER_RANGE: the frame passed the CRC and channel-echo
// checks) shows that the I2C path is healthy: the loop itself is open, unpowered or out of range.
// SCL toggling cannot fix that, and every attempt publishes a diag.qo (7-event burst observed
// 2026-07-02 with i2c_errs:0 + cl_fault:6 while the stored config drove PWM on an unused terminal).
// The sensor-fault alarm and the note's fault and ma_raw tell the operator of it.
static bool allCurrentLoopsFailOnBus() {
  uint8_t loops = 0;
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (gConfig.monitors[i].sensorInterface != SENSOR_CURRENT_LOOP) continue;
    const MonitorRuntime &state = gMonitorState[i];
    if (state.consecutiveFailures < SENSOR_FAILURE_THRESHOLD) return false;
    if (state.clFault != CL_FAULT_PWM_NACK && state.clFault != CL_FAULT_CONFIG_NACK &&
        state.clFault != CL_FAULT_READ_FAIL) {
      return false;
    }
    ++loops;
  }
  return loops > 0;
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
    if (!validateSensorReading(i, inches)) {
      // Keep previous valid reading if sensor failed
      inches = gMonitorState[i].currentValue;
      gMonitorState[i].sampleReused = true;
    } else {
      gMonitorState[i].currentValue = inches;
      if (!gMonitorState[i].sampleReused) {
        gMonitorState[i].lastReadingEpoch = sampleEpoch;
      }
    }

    if (!deferPublishes) {
      // No current-loop monitor present: keep the original interleaved evaluate + publish.
      evaluateAlarms(i);
      if (gConfig.monitors[i].trackUnloads && !gMonitorState[i].sensorFailed) {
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

    // Evaluate tank unload if tracking is enabled for this tank
    if (gConfig.monitors[i].trackUnloads && !gMonitorState[i].sensorFailed) {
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
        o["fault"] = clFaultReasonString(state.clFault);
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
      doc["scOkEver"] = (sd.firstReadMillis > 0) ? 1 : 0;  // R2: link has succeeded since boot
      // How long the line rests before each request to the charger, in ms, where requests that
      // followed an answer went unheard and it is longer than the reader is built with
      // (SOLAR_REQUEST_GAP_MS): fewer of the charger's other registers are read after a poll then.
      if (gSolarManager.getRequestGapMs() > SOLAR_REQUEST_GAP_MS) {
        doc["scGap"] = gSolarManager.getRequestGapMs();
      }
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
      if (cfg.relayTrigger == RELAY_TRIGGER_ANY) {
        shouldActivateRelay = true;
      } else if (cfg.relayTrigger == RELAY_TRIGGER_HIGH && strcmp(alarmType, "high") == 0) {
        shouldActivateRelay = true;
      } else if (cfg.relayTrigger == RELAY_TRIGGER_LOW && strcmp(alarmType, "low") == 0) {
        shouldActivateRelay = true;
      }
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
  
  // A configured absolute threshold counts where it asks for a larger drop than the percentage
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
      
      // A sensor at the bottom sees nothing below its own height: at or under it, the configured
      // empty height is reported. An ultrasonic sensor hangs above the tank and measures the rest:
      // its mount height is the distance to the bottom, above every level.
      const bool looksDown = cfg.sensorInterface == SENSOR_CURRENT_LOOP &&
                             cfg.currentLoopType == CURRENT_LOOP_ULTRASONIC;
      if (!looksDown && currentValue <= cfg.sensorMountHeight) {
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
  SOLAR_TEST_PRINT(F(" load="));
  SOLAR_TEST_PRINT(gChargerWatch.stateKnown() ? (int)gChargerWatch.state() : -1);
  SOLAR_TEST_PRINT(F(" cutoff="));
  SOLAR_TEST_PRINT(roundTo(gChargerWatch.cutoffVolts(), 2));
  char faults[48];
  const charger::Words on = gChargerWatch.faultsNow();
  snprintf(faults, sizeof(faults), " array=0x%04X load=0x%04X alarms=0x%08lX", (unsigned)on.array,
           (unsigned)on.load, (unsigned long)on.alarms);
  SOLAR_TEST_PRINT(faults);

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

// The records of the charger's own log as they are held, once a pass through it is over, for hardware
// bring-up: a line for each with its place in the log, its hours and its words (chargerlog::Record).
static void printChargerLog() {
#ifdef SOLAR_HW_TEST_SERIAL
  char line[chargerlog::HEX_LENGTH + 48];
  snprintf(line, sizeof(line), "ChargerLog records=%u unsent=%u whole=%d",
           (unsigned)chargerlog::countOf(gChargerLog.held()), (unsigned)chargerlog::countOf(gChargerLog.unsent()),
           gChargerLog.whole() ? 1 : 0);
  SOLAR_TEST_PRINTLN(line);
  for (uint8_t place = 0; place < chargerlog::RECORDS; ++place) {
    const chargerlog::Record *record = gChargerLog.at(place);
    if (record != nullptr) {
      char words[chargerlog::HEX_LENGTH + 1];
      chargerlog::hexOf(*record, words);
      snprintf(line, sizeof(line), "ChargerLog place=%u hours=%lu words=%s", (unsigned)place,
               (unsigned long)chargerlog::hoursOf(*record), words);
      SOLAR_TEST_PRINTLN(line);
    }
  }
#endif
}

// What a poll of the charger asks an alarm for (SolarManager::checkAlerts()), sent or not; after
// every poll that was tried.
// Each kind of alarm goes out when it appears, and again an hour later while it lasts, and no kind
// more often than once an hour: the limits have no margin, so a battery that stands at one of them
// is under it at one poll and over it at the next, for as long as it stands there. None goes out in
// CRITICAL_HIBERNATE (to save power), and none counts as sent there. Nor does one whose note is
// lost (sendSolarAlarm()): it is tried again after the next poll.
// SMS-1 fix: no gNotecardAvailable gate — sendSolarAlarm buffers via publishNote.
static void noteSolarAlert(SolarAlertType alert, unsigned long now) {
  static_assert(SOLAR_ALERT_BATTERY_LOW < SOLAR_ALERT_KINDS && SOLAR_ALERT_BATTERY_CRITICAL < SOLAR_ALERT_KINDS &&
                SOLAR_ALERT_BATTERY_HIGH < SOLAR_ALERT_KINDS && SOLAR_ALERT_COMM_FAILURE < SOLAR_ALERT_KINDS &&
                SOLAR_ALERT_NO_CHARGE < SOLAR_ALERT_KINDS && SOLAR_ALERT_KINDS <= 8 * sizeof(gSolarAlarmSent),
                "every kind of alarm has a bit in gSolarAlarmSent and a time in gSolarAlarmMillis");
  // A text for a critical battery is asked for anew (sendSolarAlarm()) once a poll has read the
  // battery at its low limit or above: the limit and the reading that checkAlerts() goes by, which
  // is the last one that a poll got (a poll that fails leaves it).
  if (gSolarManager.getData().batteryVoltage >= gSolarManager.getConfig().batteryLowVoltage) {
    gSolarCriticalTold = false;
  }
  // An hour after it went out, a kind can go out again. Looked at for every kind at every poll, so
  // that no time of long ago is held against a later alarm once millis() has gone round.
  for (uint8_t kind = 0; kind < SOLAR_ALERT_KINDS; ++kind) {
    if ((gSolarAlarmSent & (1u << kind)) != 0 &&
        (uint32_t)((uint32_t)now - gSolarAlarmMillis[kind]) >= SOLAR_ALARM_MIN_INTERVAL_MS) {
      gSolarAlarmSent &= (uint16_t)~(1u << kind);
    }
  }
  if (alert == SOLAR_ALERT_NONE || (uint8_t)alert >= SOLAR_ALERT_KINDS ||
      gPowerState == POWER_STATE_CRITICAL_HIBERNATE || (gSolarAlarmSent & (1u << alert)) != 0) {
    return;
  }
  if (!sendSolarAlarm(alert)) {
    return;
  }
  gSolarAlarmSent |= (uint16_t)(1u << alert);
  gSolarAlarmMillis[alert] = (uint32_t)now;
}

// False when no note went out, or the note is lost: it could not be built whole, for lack of
// memory, or neither the Notecard nor the note buffer took it (publishNote()).
static bool sendSolarAlarm(SolarAlertType alertType) {
  if (!gSolarManager.isEnabled() || alertType == SOLAR_ALERT_NONE) {
    return false;
  }
  
  const SolarData &data = gSolarManager.getData();
  const char *alertDesc = gSolarManager.getAlertDescription(alertType);
  
  Serial.print(F("Solar alert: "));
  Serial.println(alertDesc);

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
    case SOLAR_ALERT_COMM_FAILURE:    doc["alert"] = "comm_fail"; break;
    case SOLAR_ALERT_NO_CHARGE:       doc["alert"] = "no_charge"; break;
    default:                          doc["alert"] = "unknown"; break;
  }
  
  // Battery and solar data (essential only)
  doc["bv"] = roundTo(data.batteryVoltage, 2);       // Battery voltage
  doc["av"] = roundTo(data.arrayVoltage, 2);         // Array (solar) voltage
  doc["ic"] = roundTo(data.chargeCurrent, 2);        // Charge current
  
  // SMS escalation follows the corresponding alert policy: a critical battery asks for a text and
  // an email. Once, with the first note that tells of it, and not again until the battery has been
  // back at its low limit or above (noteSolarAlert()): the notes of the hours after it would each
  // bring another, and the limit is above the voltage at which the client stops, at which the
  // charger switches its LOAD output off or CRITICAL_HIBERNATE begins, by a day or more of running.
  bool escalateSms = false;
  if (alertType == SOLAR_ALERT_BATTERY_CRITICAL) {
    escalateSms = gConfig.solarCharger.alertOnLowBattery && !gSolarCriticalTold;
  }
  if (escalateSms) {
    doc["se"] = true;
  }
  // A note that lacks a part would say something else, and one that lacks its "se" would pass for
  // the note that asked for the text (sendChargerAlarm() does the same).
  if (doc.overflowed()) {
    Serial.println(F("Solar alarm lost for lack of memory: to be made again after the next poll"));
    return false;
  }

  // The note with the text is told once, so the note buffer is asked to keep it where readings
  // that come after it fill the buffer, as the charger's own alarms are (sendChargerAlarm()).
  if (!publishNote(ALARM_FILE, doc, true, nullptr, escalateSms)) {
    Serial.println(F("Solar alarm lost: to be sent again after the next poll"));
    return false;
  }
  // The text is told once the note is safe, and went out under the client's UID: the server takes
  // no note under the device label, which stands in for the UID until a Notecard has given it
  // (haveDeviceUid()).
  if (escalateSms && haveDeviceUid()) {
    gSolarCriticalTold = true;
  }
  // The log has the alarm once its note is safe: one that is lost is made again after every poll,
  // and would fill the log with the same line.
  char logMsg[128];
  snprintf(logMsg, sizeof(logMsg), "Solar: %s (%.2fV)", alertDesc, data.batteryVoltage);
  addSerialLog(logMsg);
  Serial.println(F("Solar alarm sent to server"));
  return true;
}

// This run's number among the runs of this client that made a mark (chargerRun()), as far as the
// count's register remembers (CHARGER_RUN_COUNT_REGISTER): the number after the one that the run
// before had, and the first of a new counting after the register lost its value
// (charger::nextRunNumber(), which has what the number is made of). Asked once in a run, with the
// microseconds and the clock's second that the mark is made of. A board without such a register keeps
// no count: 0.
static uint32_t chargerRunNumber(uint32_t ranMicros, uint32_t clockSecond) {
#if defined(ARDUINO_OPTA)
  RTC_HandleTypeDef rtc = {};
  rtc.Instance = RTC;
  const uint32_t number =
      charger::nextRunNumber(HAL_RTCEx_BKUPRead(&rtc, CHARGER_RUN_COUNT_REGISTER), ranMicros, clockSecond);
  HAL_PWR_EnableBkUpAccess();  // the backup registers take no write while their protection is on
  HAL_RTCEx_BKUPWrite(&rtc, CHARGER_RUN_COUNT_REGISTER, number);
  return number;
#else
  (void)ranMicros;
  (void)clockSecond;
  return 0;
#endif
}

// The mark of this run of the client, which all that it says of its charger has beside "up"
// (charger::runMark()): made with the first of those notes, of the microseconds that the client had
// run by then, of the clock's second where the clock is set, and of this run's number in the client's
// count of its runs (never 0, which says that there is none yet). "up" starts at nothing with the
// client, and a client that runs from LOAD starts again after each cut-off: the mark tells one run's
// figures from another's.
// A client that starts again can come to a note of its start at the same microsecond as the run
// before did. Its number is another then, and where its clock is set, as it is from setup() on while
// the Notecard has the time, so is the clock's second. A client that was without power for longer
// than the count's register keeps its value counts anew. Where its clock is not set either, as after
// such a start until the Notecard has the time, a run of the same number has the same mark where it
// made its first note in the same two microseconds of its own time, which micros() counts anew every
// 71.6 minutes.
// The number goes with the mark, as "rn" (noteChargerRun()): the mark does not say which of two runs
// came first, and a note of the run before that waited in the note buffer goes out after this run's
// first one. Where that note has no time of its own, as the server never heard of its run, it would be
// the newer word there.
static uint32_t chargerRun() {
  if (gChargerRun == 0) {
    const double epoch = currentEpoch();
    const uint32_t ranMicros = (uint32_t)micros();
    const uint32_t clockSecond = epoch > 0.0 ? (uint32_t)epoch : 0UL;
    gChargerRunNumber = chargerRunNumber(ranMicros, clockSecond);
    gChargerRun = charger::runMark(ranMicros, clockSecond, gChargerRunNumber);
  }
  return gChargerRun;
}

// Which run of the client an alarm of the charger or a daily report's part on it is of: the run's mark,
// "run", and where the client counts its runs, the run's number, "rn". The server puts what the runs
// say in their order by it (charger::runTime()).
static void noteChargerRun(JsonObject out) {
  out["run"] = chargerRun();
  if (gChargerRunNumber != 0) {
    out["rn"] = gChargerRunNumber;
  }
}

// The charger's day so far, into the daily report's solar block as "chg" (charger::Watch::writeDay()):
// LOAD's state and cut-off, the day's faults and alarms, the amp hours, the panel's best sweep and the
// temperatures. Of now only while the charger answers: after a link that went down, or a library that
// did not come up again (new settings, a firmware update that was not taken), it is what the day had
// brought before that. With it goes the time to the second, "at": the server goes by it where one of
// the charger's alarms is of the same minute, as those have their time to the second
// (sendChargerAlarm()) and the report's `t` is cut to the minute.
// Not into a report that goes out under the device label: the server takes none of those, or files it
// as another client's where the label looks like a UID (haveDeviceUid()), and that client's charger
// would then be told of this one's faults and LOAD. The charger's alarms wait for the UID as well
// (sendChargerAlarm()), and the day goes on until a report has gone out under it, or one that has no
// solar block for the day (sendDailyReport()).
//
// And how long the client had run at that time, in seconds, "up", with the mark of this run, "run",
// as the charger's alarms have them: the server puts what one run says of its charger in the order
// of "up", a report among the alarms (charger::runTime()). An alarm's note that waited in the note
// buffer can be from before the clock was set, and comes after a report that is newer: by its note's
// time it would be the newer word.
//
// All of them go into the report whole or not at all, as the panel's day does and after it
// (appendPanelDayToDaily()): a document that has no memory for them goes out without them, and so
// does one that had run out before. The report is not held back for them, and the server takes a solar
// block without "chg" as no word of the charger, where an empty one says that nothing of it could be
// read. False then: the charger's day does not end with this report, the next one has it, and what
// this one would have said of LOAD was said to nobody (charger::Watch::holdDayOver()).
static bool appendChargerDayToDaily(JsonDocument &doc, uint32_t second, uint32_t up) {
  JsonObject solar = doc["solar"].as<JsonObject>();
  if (solar.isNull() || !haveDeviceUid()) {
    return true;
  }
  if (!doc.overflowed()) {
    gChargerWatch.writeDay(solar, gSolarManager.isInitialized() && gSolarManager.getData().communicationOk);
    if (second > 0) {
      solar["at"] = second;
    }
    solar["up"] = up;
    noteChargerRun(solar);
    if (!doc.overflowed()) {
      return true;
    }
    solar.remove("rn");
    solar.remove("run");
    solar.remove("up");
    solar.remove("at");
    solar.remove("chg");
  }
  gChargerWatch.holdDayOver();
  Serial.println(F("Solar charger: no memory for the day's figures in the daily report; they go with the next one"));
  addSerialLog("Solar charger: day's figures held over, out of memory");
  return false;
}

// Append solar charger data to daily report (called from sendDailyReport)
static bool appendSolarDataToDaily(JsonDocument &doc) {
  // Fix R3 (v2.0.53): predicate on the CONFIG flag, not the OR'd isEnabled(). When the
  // operator has solar configured but ModbusRTUClient.begin() failed, we still want a
  // daily solar block (scInit:0) so the dashboard reflects "configured but library failed"
  // instead of going silent and looking identical to "user disabled solar".
  if (!solarBlockInDailyReport()) {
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
  
  // Daily statistics (Task 1.2 & 2.1): the day's min/max (omitted if unseeded)
  if (data.batteryVoltageMinDaily > 0.1f) {
    solar["bvMin"] = roundTo(data.batteryVoltageMinDaily, 2);
  }
  if (data.batteryVoltageMaxDaily > 0.1f) {
    solar["bvMax"] = roundTo(data.batteryVoltageMaxDaily, 2);
  }

  // Omitted: healthy, battOk (derivable from bv thresholds); cs (charge state string)
  // commOk is implicit (if this data exists, comm is OK)

  // The charger's other registers ("chg", TankAlarm_ChargerWatch.h) join the block later, once all
  // that the server acts on is in the report: appendChargerDayToDaily().
  return true;
}

// ============================================================================
// The charger's other registers (TankAlarm_ChargerWatch.h)
// ============================================================================

// What the settings say of the battery, for the watch's margins (charger::Watch::addLoad()). They
// say AGM where nobody entered a type, so AGM tells nothing, and no more does a type that is no 12 V
// or 24 V bank at a SunSaver: the cut-off's height decides then (charger::LITHIUM_CUTOFF_V). The
// other lead-acid types are in the settings only where a person chose them, and are taken at their
// word.
static charger::Chemistry chargerBattery() {
  const BatteryType type = gConfig.batteryMonitor.batteryType;
  if (batteryIsLithium(type)) {
    return charger::CHEMISTRY_LITHIUM;
  }
  if (type == BATTERY_TYPE_FLOODED || type == BATTERY_TYPE_GEL || type == BATTERY_TYPE_SLA) {
    return charger::CHEMISTRY_LEAD_ACID;
  }
  return charger::CHEMISTRY_UNKNOWN;
}

// Called after every poll. After one that succeeded, a few more of the charger's registers are read
// (SolarManager::lastPollClean()), LOAD's first, and what the watch owes the server is sent before
// the others are read: any request can go without an answer for up to 4 seconds, and a client that
// runs from LOAD may not have them. The first request that gets no answer is the last one after its
// poll.
static void noteChargerPoll() {
  const SolarData &data = gSolarManager.getData();
  gChargerReadMillis = data.lastReadMillis;
  if (gSolarManager.lastPollClean()) {
    // The time that the watch goes by, taken as the reading comes to it and before LOAD's own
    // registers are read: an answer of theirs can take seconds, and those are none between two
    // readings of the battery (charger::NEAR_SEC). For a poll it is the poll's own time. A reading
    // of the reader's start can come here a pass after it was taken (noteChargerStartRead()), and
    // has the time at which it comes: an alarm of it is then dated after a daily report that was
    // written in between and without it, which the server would else take for the newer word.
    const uint32_t polledMs = (uint32_t)millis();
    const charger::Reads load = gChargerRounds.readLoad(gSolarManager);
    gChargerWatch.addLoad(data.batteryVoltage, data.loadCurrentRead ? data.loadCurrent : NAN, load,
                          chargerBattery(), polledMs);
  } else {
    gChargerWatch.missed();
  }
  // Asked before the sending, which can take so long that the charger may be asked again.
  const bool readOn = gSolarManager.lastPollClean();
  const bool sent = sendOwedChargerAlarms();
  if (readOn) {
    gChargerWatch.addGroup(gChargerRounds.readGroup(gSolarManager));
    if (sent) {
      sendOwedChargerAlarms();
    }
    // Last a few registers of the charger's own log of its days: nothing waits for them. When a pass
    // through the log is over, the server gets what it is owed of it. In CRITICAL_HIBERNATE the log is
    // read as well, but none of it is sent: that waits for the next daily report.
    if (gChargerLog.read(gSolarManager, (uint32_t)(runMillis() / 1000ULL))) {
      printChargerLog();
      if (gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
        if (gChargerLogAsked) {
          answerChargerLogRequest();
        } else {
          sendChargerLogNews(false);
        }
      }
    }
  }
}

// The reading that the solar reader takes as it starts (SolarManager::begin()), which no poll
// follows up (see notePanelStartRead()), goes to the watch as a poll's does, once. The first poll
// comes a whole interval after the start, and a client that runs from LOAD can start on a battery
// that is about to be cut off.
static void noteChargerStartRead() {
  if (gSolarManager.lastPollClean() && gChargerReadMillis != gSolarManager.getData().lastReadMillis) {
    noteChargerPoll();
  }
}

// Sends what the watch owes the server. False when an alarm's note is lost: it stays owed, with what
// comes after it, and is tried again after the next poll.
static bool sendOwedChargerAlarms() {
  for (charger::Event event = gChargerWatch.owed(); event != charger::EVENT_NONE; event = gChargerWatch.owed()) {
    if (!sendChargerAlarm(event)) {
      return false;
    }
    gChargerWatch.told(event);
  }
  return true;
}

// An alarm of the charger's own, as a solar alarm note: the battery is close to LOAD's cut-off,
// LOAD went off at it, or that is over; or the charger has a fault. The server sends a text and an
// email for it when "se" is set, which follows the setting for a low battery, or the one for
// faults. Each is sent once, so they go out in CRITICAL_HIBERNATE too: there the warning can be the
// last that is heard of a client that runs from LOAD.
// False when the note is lost: it could not be built whole, for lack of memory, or neither the
// Notecard nor the note buffer took it (publishNote()). And when none was made, as the server would
// not take it: until the client has its UID. The health check asks for that only after the Notecard
// did not answer for a while, so it is asked for here too.
static bool sendChargerAlarm(charger::Event event) {
  if (!haveDeviceUid() && gNotecardAvailable) {
    lookUpDeviceUid();
  }
  if (!haveDeviceUid()) {
    return false;
  }

  JsonDocument doc;
  JsonObject note = doc.to<JsonObject>();
  note["c"] = gDeviceUID;
  note["s"] = gConfig.siteName;
  note["y"] = "solar";
  // To the second, unlike the other notes' (noteEpochMinute()): one of these alarms can follow another
  // within a minute, and the server goes by these times where the notes arrive in another order.
  // The time of the poll that showed it last, as the voltages are, and not of a note that is late.
  // An integer all the same, 0 while the clock is not set.
  const uint32_t shownMs = gChargerWatch.sightOf(event).ms;
  const uint32_t shown = panelEpochAgo((uint32_t)millis() - shownMs);
  note["t"] = shown;
  // How long the client had run at that poll, in seconds, and the mark of this run (chargerRun()).
  // Without a time, two alarms that say the same of the same voltages would be one note, word for
  // word: a warning, its all-clear and the warning again. The server takes a note that it has had, in
  // the twelve hours before, for that one brought a second time (charger::Undated), and would leave
  // the second warning out. With `up` it is another note for an alarm that another poll showed. That
  // figure starts at nothing with the client, so the note also has the mark, which all of a run's
  // notes share, also a note that is made again.
  // An alarm with a time has both as well: the server puts a run's alarms in the order of `up`
  // (charger::runTime()). A note that the Notecard does not take waits in the note buffer and goes out
  // after a newer one, and the one that waits can be from before the clock was set: by its note's time
  // it would be the newer word, after an all-clear that has a time of its own. So `up` counts on where
  // millis() starts over, 49.7 days into the run (runMillis(), charger::upSeconds()): the alarm after
  // that would else be the older one of the two.
  note["up"] = charger::upSeconds(runMillis(), shownMs);
  noteChargerRun(note);
  charger::writeAlert(event, gChargerWatch, note);
  if (event == charger::EVENT_FAULT ? gConfig.solarCharger.alertOnFault : gConfig.solarCharger.alertOnLowBattery) {
    note["se"] = true;
  }
  if (doc.overflowed()) {
    return false;  // a note that lacks a part would say something else
  }

  // publishNote() can hold the loop for most of the watchdog's time (see sendPanelAlarm()).
  // The alarm counts as told once the note buffer has it, and is not made again: it asks the buffer
  // to keep it where readings that come after it fill the buffer (NOTE_BUFFER_KEEP_MARK).
  const bool safe = publishNote(ALARM_FILE, doc, true, nullptr, true);
  dfuKickWatchdog();
  if (!safe) {
    return false;
  }

  // The log has it in the server's words.
  charger::Alert alert;
  charger::readAlert(note, &alert);
  char logMsg[160];
  charger::describeAlert(alert, gConfig.siteName, logMsg, sizeof(logMsg));
  Serial.println(logMsg);
  addSerialLog(logMsg);
  return true;
}

// ============================================================================
// The charger's own log of its days (TankAlarm_ChargerLog.h)
// ============================================================================

// Sends records of the log, all that the client holds or those that the server has not had, in a note
// of their own: a daily report has no room for them, and is not held up by them. Where none is held
// because the charger gives none, the note says that (chargerlog::Reader::write()). False when no note
// was made, or it is lost: the records then go with a later one.
// Not under the device label, for which the server has no client (haveDeviceUid()).
// Nor before the clock is set: the server puts these notes in the order of their times. One without a
// time would go by when it reached Notehub, and where it had to wait in the note buffer, that is after
// newer ones (publishNote()): the log as it was at the start would take the place of the days since. The
// Notecard has the time from its first session after it was switched on, and no note goes out before that.
static bool sendChargerLog(bool all, bool syncNow) {
  if (!panelday::isTime(currentEpoch())) {
    return false;
  }
  if (!haveDeviceUid() && gNotecardAvailable) {
    lookUpDeviceUid();
  }
  if (!haveDeviceUid()) {
    return false;
  }

  const uint32_t records = all ? gChargerLog.held() : gChargerLog.unsent();
  JsonDocument doc;
  doc["c"] = gDeviceUID;
  doc["s"] = gConfig.siteName;
  doc["y"] = chargerlog::NOTE_TYPE;
  // To the second, unlike the daily report's, and later than that of every one before: the server puts
  // these notes in the order of their times, and the next one names this one by it
  // (chargerlog::Reader::sent()). Two can be made within a second, the answer to a request and what is new
  // for a daily report, and the clock can be set back a little in between. A time that is still ten minutes
  // ahead is another matter: the clock was wrong then, and the server went by Notehub's time of that note
  // (panelday::noteTime()).
  uint32_t at = panelEpochAgo(0);
  if (at <= gChargerLogNoteTime && gChargerLogNoteTime - at < (uint32_t)panelday::CLOCK_AHEAD_SEC) {
    at = gChargerLogNoteTime + 1;
  }
  doc["t"] = at;
  // The note is in the daily reports' file, which every installation's route carries, and a server up to
  // v2.4.0 takes it for a part of a daily report. As a late part, with more to follow, it changes
  // nothing there: such a server looks for alarms and voltages in the first part alone, and counts the
  // parts that it had when the last one comes.
  doc["p"] = 8;
  doc["m"] = true;
  gChargerLog.write(doc["log"].to<JsonObject>(), records, (uint32_t)(runMillis() / 1000ULL));
  if (doc.overflowed()) {
    return false;  // a note that lacks records would say that the log has none there
  }

  // publishNote() can hold the loop for most of the watchdog's time (see sendPanelAlarm()).
  gChargerLogNoteTime = at;  // also of one that is not safe: the Notecard can have it all the same
  const bool safe = publishNote(DAILY_FILE, doc, syncNow);
  dfuKickWatchdog();
  if (!safe) {
    return false;
  }
  gChargerLog.sent(records, at);
  if (all && gChargerLog.whole()) {
    gChargerLogAsked = false;
  }

  char logMsg[64];
  snprintf(logMsg, sizeof(logMsg), "Charger log: %u of the %u records read were sent",
           (unsigned)chargerlog::countOf(records), (unsigned)chargerlog::countOf(gChargerLog.held()));
  Serial.println(logMsg);
  addSerialLog(logMsg);
  return true;
}

// What the server gets of the log without asking for it: all of it once after a start, when the first
// pass through it is over, and then with each daily report the records that are new or have changed,
// as a rule one or two. Their note goes just before the report, and out in the report's session. Where
// a pass finds that the log was cleared, all that is left of it goes when that pass is over.
// With the solar block of the daily report alone: a client that is set to leave that out leaves these
// out too. And only while the Notecard answers: the charger keeps the records, and the note buffer in
// flash has its room for notes that nobody else has.
static void sendChargerLogNews(bool beforeReport) {
  if (!solarBlockInDailyReport() || !gNotecardAvailable) {
    return;
  }
  if (gChargerLog.wholeOwed()) {
    if (gChargerLog.whole()) {
      sendChargerLog(true, false);
    }
  } else if (beforeReport && gChargerLog.unsent() != 0) {
    sendChargerLog(false, false);
  }
}

// The server's request for the log gets one answer, with a sync: all of the log, or that there is none.
// At once, unless the first pass after a start is still under way: then with the poll that ends it, or
// after CHARGER_LOG_ANSWER_MS with what there is by then. Where the note is lost, the end of the next
// pass or the next look at the requests tries again.
static void answerChargerLogRequest() {
  if (!gChargerLogAsked) {
    return;
  }
  const bool reading = gSolarManager.isEnabled() && !gChargerLog.passed();
  if (reading && (unsigned long)(millis() - gChargerLogAskedMillis) < CHARGER_LOG_ANSWER_MS) {
    return;
  }
  if (sendChargerLog(true, true)) {
    gChargerLogAsked = false;
  }
}

// ============================================================================
// The solar panel's watch (TankAlarm_PanelDay.h)
// ============================================================================

// The watch lets the last poll go at a try that failed long enough after it, before millis()
// can start over (panelday::WRAP_GUARD_MS). It takes no time that a poll could stand for while
// none can stand for that long: polls set to 65,535 seconds apart, in the power state that
// sleeps longest, stand for three and a half times that at the most (solarPollSpacingMs(),
// panelPollSpacingMs(), panelday::Watch::setPollInterval()). The sum of the sleeps is more than
// the longest of them.
static_assert(((uint64_t)UINT16_MAX * 1000ULL + POWER_NORMAL_SLEEP_MS + POWER_ECO_SLEEP_MS + POWER_LOW_SLEEP_MS +
               POWER_CRITICAL_SLEEP_MS) * 7ULL / 2ULL < (uint64_t)panelday::WRAP_GUARD_MS,
              "a solar poll could stand for longer than the watch keeps it after polls that failed");

// How far apart the solar polls come by the settings, in milliseconds. A poll is taken at the
// first pass of loop() that is at least the poll interval after the last one
// (SolarManager::poll()), and a pass takes the sleep of the power state the client is in, and
// a little more. So in NORMAL the polls come an interval apart, and in CRITICAL_HIBERNATE, which
// sleeps 5 minutes, polls set to a minute come 5 minutes apart and polls set to 7 minutes come
// 10 apart. That is while the state stays as it is, and while a pass takes little more than its
// sleep. The first poll after a change of state can come up to one pass of the slower state
// later, and the polls before a change came as the state before it had them. And a pass in
// which tank sensors warm up takes as long as they do, which is minutes where they are set so
// (sampleMonitors()): polls set to a minute then come as far apart as the passes. So this is the
// least that the watch is told, and what it is told beside it is measured: see
// panelPollSpacingMs().
static uint32_t solarPollSpacingMs() {
  const uint32_t pollMs = (uint32_t)gConfig.solarCharger.pollIntervalSec * 1000UL;
  const uint32_t passMs = (uint32_t)getPowerStateSleepMs(gPowerState);
  if (passMs == 0) {
    return pollMs;
  }
  const uint32_t passes = (pollMs + passMs - 1UL) / passMs;
  return (passes > 0 ? passes : 1UL) * passMs;
}

// For every try at a solar poll, whether it succeeded or failed: how long after the try before
// it this one came. A poll that succeeded is timed when its read ended, which is the time that
// the watch is given for it (SolarData::lastReadMillis), and one that failed at this call, which
// notePanelPoll() makes in the pass of the try. So the times between the tries from one good
// poll to the next add up to the time that the watch has between the two.
static void timeSolarPoll() {
  const SolarData &data = gSolarManager.getData();
  const unsigned long at = data.lastPollOk ? (unsigned long)data.lastReadMillis : millis();
  if (gSolarTryTimed) {
    for (uint8_t i = SOLAR_TRY_GAPS - 1; i > 0; --i) {
      gSolarTryGapsMs[i] = gSolarTryGapsMs[i - 1];
    }
    gSolarTryGapsMs[0] = (uint32_t)(at - gSolarTryAtMillis);
  }
  gSolarTryTimed = true;
  gSolarTryAtMillis = at;
}

// How far apart the polls come, as the watch is told at each poll that it is given
// (panelday::Watch::setPollInterval()): what the settings give (solarPollSpacingMs()), or how
// far apart the last tries really came where that is more, which is a third of what the last
// three times from one try to the next add up to, and an hour at the most
// (SOLAR_TRY_SPACING_MAX_MS). A poll stands for the time since the poll before it when that is
// no more than three and a half times what the watch is told (panelday::STEP_CAP_MS). So:
//  - A client whose passes take long is judged by its passes. Polls that come 16 minutes apart,
//    because four tank sensors warm up for 4 minutes each, stand for their 16 minutes. By the
//    settings alone (polls set to a minute: 15 minutes at the most) every one of them came
//    after a gap, and the watch counted no time at all: the daily report then says nothing of
//    the panel, and no alarm comes for one that is dead.
//  - Two polls that fail between two that succeed do not pass for a gap, in any power state
//    and around any change of it. The three times between those four tries are the three that
//    are kept here, and the time between the two good polls is their sum: the watch is told a
//    third of that, and allows three and a half times as much. (By the settings alone this was
//    open around CRITICAL_HIBERNATE, where polls come no closer than 5 minutes apart whatever
//    they are set to, and the watch was told the spacing of the state at the poll alone.) A
//    poll that the watch passes over for want of a reading counts as one that failed here. The
//    same holds with one such poll between, and with none.
//  - Three polls that fail in a row can still pass for a gap, as they did: they make four such
//    times, of which the oldest is not kept, and of the tries the watch allows the other three
//    and a sixth of them more. Where the polls come evenly that is less than the four. (What
//    the settings give and the 15 minutes are allowed as they were.)
// The hour is the limit to it: a poll never stands for more than three and a half hours. So
// two polls that fail in a row pass for a gap after all once the three times add up to more
// than that, which is with tries more than 70 minutes apart on average. That takes passes of
// loop() that last minutes: a poll is due by the time its pass began and is timed when its read
// ended, so the three times can add up to three poll intervals and four passes. With polls set
// to an hour that is over seven and a half minutes a pass, and with polls set to a minute, over
// fifty-one and three quarters.
// A time that is kept from before the polls stopped or started over changes nothing. The first
// poll after that stands for no time whatever the watch is told (pollsStopped()). At a later
// poll such a time is still kept only while fewer than three tries came since that first poll:
// the times since are then one or two, and the watch allows those whatever is kept beside
// them, up to the three and a half hours.
static uint32_t panelPollSpacingMs() {
  uint32_t spacingMs = solarPollSpacingMs();
  uint64_t tookMs = 0;
  for (uint8_t i = 0; i < SOLAR_TRY_GAPS; ++i) {
    tookMs += gSolarTryGapsMs[i];
  }
  uint64_t cameMs = tookMs / SOLAR_TRY_GAPS;
  if (cameMs > SOLAR_TRY_SPACING_MAX_MS) {
    cameMs = SOLAR_TRY_SPACING_MAX_MS;
  }
  if (cameMs > spacingMs) {
    spacingMs = (uint32_t)cameMs;
  }
  return spacingMs;
}

// The solar reader takes a reading of the charger as it starts (SolarManager::begin()): at the
// client's start, when a config update switches solar monitoring on or starts the reader again
// for new line settings, and after a firmware update that failed. No poll follows it up, so
// loop() looks for it here in every pass in which the charger is polled, before it asks for a
// poll: a good reading that the reader holds and that notePanelPoll() has not been given is that
// one. It is timed as the try it was, and goes to the watch as a poll of the time it was taken
// (notePanelPoll() does both). It stands for no time, as the first poll after a start or after
// pollsStopped() does, and the first poll that is due after it then stands for the time since
// it. Before, the watch had nothing until that poll and counted from the one after it: with
// polls set to an hour, the first hour after every start of the client was not counted (after a
// start of the reader alone, up to an hour), and the alarm of a panel that stays dark came that
// much later for each restart in its 26 hours. In all else it is a poll too, and brings what a
// poll of that time would: an alarm that is owed from before a restart is told at it unless it
// shows sun (it used to wait for the first poll), and so is an alarm or a repeat that fell due
// at polls with sun that did not last; with sun, it can begin the 10 minutes that end an alarm;
// the 6-hourly write of the flash copy can fall on it; and the day holds it, so where solar
// monitoring is switched off before the day ends, that end writes the copy even when every poll
// between failed (finishPanelDay()). Each of these can be a note or a write that the polls
// alone would not have made. (An owed alarm told at a dark start's reading, with the sun back
// after it, is one note and one write more than the polls alone, which would have sent the
// sun's return in the alarm's place.)
// While the flash copy is still to be read the reading is not given, as no poll is
// (panelDayReady()), and no try at the copy is made for it: those stay with the polls, a poll
// interval apart. It is timed and marked all the same.
// A config update that sets the polls to another interval before the reading is given lets it
// go (dropPanelStartRead()): it was taken before that stop. Where a daily report ends the
// panel's day before the next pass (a firmware update that failed in the report's pass took the
// reading, after the solar block), it is given as the day ends, as a poll of that day
// (finishPanelDay()). A start of the reader before it is given takes a reading in its place
// (none where that read fails), and while solar monitoring is off it is not looked for.
static void notePanelStartRead() {
  const SolarData &data = gSolarManager.getData();
  if (!data.lastPollOk || (gPanelReadNoted && gPanelNotedReadMillis == (unsigned long)data.lastReadMillis)) {
    return;
  }
  if (!gPanelDayReady) {
    timeSolarPoll();
    gPanelReadNoted = true;
    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;
    return;
  }
  notePanelPoll();
}

// A reading of a start that is still to go to the watch is let go. The polls start over while
// the reader runs on (a config update sets another poll interval, pollsStopped()), and the
// reading was taken before that: given afterwards, it would pass for the first poll after the
// stop, and the poll after it would stand for the time since it, across the stop. Without it
// that poll is the first, and stands for no time. (Where the reader itself stops, its next
// start takes a new reading in this one's place, or none.)
static void dropPanelStartRead() {
  const SolarData &data = gSolarManager.getData();
  if (data.lastPollOk) {
    gPanelReadNoted = true;
    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;
  }
}

// The clock `agoMs` before now, in whole UTC seconds, for the panel's half hours: 0 while the
// clock is not set, and the watch then puts nothing into a half hour (panelday::isTime()).
// By millis() and the time of the last sync, as currentEpoch() goes, so a time from before that
// sync comes out right as well: the reading of a start, taken before the clock was first set,
// goes to the half hour it was taken in. The charger's own alarms have their time from here too
// (sendChargerAlarm()).
static uint32_t panelEpochAgo(uint32_t agoMs) {
  const double now = currentEpoch();
  if (!(now > 0.0)) {
    return 0;
  }
  const double at = now - (double)agoMs / 1000.0;
  return (at > 0.0 && at < 4294967295.0) ? (uint32_t)at : 0UL;
}

// After each solar poll: one that succeeded goes to the panel's watch, which says when the panel
// has shown no steady sun for 26 hours of polls, every 24 hours while that lasts, and when the
// sun is back. What it says is owed until its alarm note is made. The watch goes to flash at
// once, with the alarm still owed, then the note is made, then the watch goes to flash again,
// without it. A restart between the two writes therefore sends the alarm after it: a second
// time, if the note was already made, which is better than not at all. A note that could not
// be built for lack of memory is tried again at the polls that follow, and an alarm that is
// told late in this way tells of all the time until its telling: the hours that the time
// without steady sun has reached by then, with the highest voltage and the sun in bursts of all
// of them (panelday::Watch::owedNow()). The repeat after it tells of the time since
// (panelday::Watch::said()).
// The sun's return is told as it was, however late: with its hours, and with what the poll that
// brought it back read (panelday::readingsToTell()), which the flash copy keeps with it. Told
// at a later poll, which may have no sun, it would otherwise give that poll's dark panel. (A
// return that a flash copy of the version before owed has none of them kept, and gives the
// battery's voltage of the poll at which it is told.)
// An alarm or a repeat that is owed from before this poll (its note could not be built, or a
// restart found it in the flash copy) is not told at a poll that shows sun: the watch gives
// nothing to tell then, and nothing is said or written for it. The sun may be coming back, and
// then its return is the one note, in the alarm's place; when it does not last, the next poll
// without sun tells the alarm, with that sun as a burst. Nor is it told at a poll that the
// watch passes over, which read neither the panel's voltage nor the charge current: nothing is
// known of the panel then (after a restart, nothing at all yet). The next poll that reads
// either tells it, unless it shows sun.
// Nothing is written for a try at the note, or a client that is short of memory would write
// its flash at every poll. So until the write that follows the telling, the flash copy is one
// that still owes the alarm: the one made when it fell due, or a later one, as the watch goes
// to flash every 6 hours (PANEL_DAY_SAVE_INTERVAL_MS) and when a daily report ends the panel's
// day (finishPanelDay()), whatever is owed. A restart before that write, or after it failed,
// tells the alarm a second time from what that copy has and what the polls since the restart
// add to it until it is told, so its hours and its figures can differ from those of the first
// telling. They can be fewer hours where that telling came later than the copy (the time
// without steady sun comes back as the copy had it, as after any restart). And what the polls
// since the restart show counts with the copy: the panel voltage of each of them where it is
// the highest, the first poll's too, at which the alarm is told unless it shows sun; and,
// where the alarm waits (for a poll without sun, as said above, or for memory), the time and
// the sun of the polls until it is told. The watch also goes to flash when steady sun ends a
// time without it of two hours or more that the flash copy still holds: each morning, as a
// rule.
//
// Nothing goes to the watch while its flash copy is still to be read (panelDayReady()): a watch
// that started from nothing would be written over a copy that is good.
//
// Every call is a try at a poll, good or failed, and is timed first (timeSolarPoll()): loop()
// calls after each poll, and notePanelStartRead() for the reading of a start.
static void notePanelPoll() {
  // A try at a poll, good or failed: the watch goes by how far apart they come.
  timeSolarPoll();
  const SolarData &data = gSolarManager.getData();
  if (data.lastPollOk) {
    // This reading has been here, whether or not the watch can take it now (notePanelStartRead()).
    gPanelReadNoted = true;
    gPanelNotedReadMillis = (unsigned long)data.lastReadMillis;
  }
  if (!panelDayReady()) {
    return;
  }
  if (!data.lastPollOk) {
    // A try that failed: once the last poll that counted is so far back that millis() may start
    // over before the next one, the watch lets it go (panelday::WRAP_GUARD_MS).
    gPanelWatch.tried((uint32_t)millis());
    return;
  }
  // A poll stands for the time since the one before, unless that is longer than a few polls
  // that failed between the two leave it (panelday::STEP_CAP_MS). How long that is goes by how
  // far apart the polls come now, which the watch is told here.
  gPanelWatch.setPollInterval(panelPollSpacingMs());
  // A poll that succeeded may still lack a reading: an array voltage or a charge current out
  // of range is not taken, and the value of an earlier poll stays in its place. That is no
  // reading of this poll, and the watch does not get it: taken for one, the sun of an earlier
  // poll would count again at each poll like it, would keep the alarm from coming, or would end
  // it. The poll counts with what it did read (panelday::Sample).
  panelday::Sample sample;
  sample.batteryVolts = data.batteryVoltage;
  sample.panelVolts = data.arrayVoltageRead ? data.arrayVoltage : NAN;
  sample.chargeAmps = data.chargeCurrentRead ? data.chargeCurrent : NAN;
  // The same goes for the current out of the charger's LOAD output, of which the watch sums the
  // site's use over the day's time: kept from an earlier poll, it would count for this poll's
  // time. A day with a second that had no reading goes out without its use
  // (panelday::writeDay()).
  const float loadAmps = data.loadCurrentRead ? data.loadCurrent : NAN;
  // The poll also goes to the half hour in which its read ended, by the clock: by now that read
  // can be minutes old (an alarm note and a first read of the flash copy can come before this,
  // and the reading of a start waits for the next pass, notePanelStartRead()). To none while the
  // clock is not set.
  const uint32_t readEpoch = panelEpochAgo((uint32_t)millis() - (uint32_t)data.lastReadMillis);
  const uint32_t darkBefore = gPanelWatch.darkSec();
  const panelday::Change change = gPanelWatch.addPoll((uint32_t)data.lastReadMillis, sample, readEpoch, loadAmps);
  // An event goes to flash at once. So does the end of a long time without steady sun, which is
  // no event while the alarm is off, when the flash copy still holds such a time: a restart
  // would bring it back with the sun that ended it forgotten (panelday::endedLongDark()). A
  // copy that holds less than two hours of it needs no write, as a time that short needs none.
  // So in broken weather not every break in the cloud is a write: the copy written at the
  // first of them holds none of the time since, until another write falls into that.
  if (change.event != panelday::EVENT_NONE ||
      (panelday::endedLongDark(darkBefore, gPanelWatch.darkSec()) &&
       gPanelDayCopyDarkSec >= panelday::DARK_SETTLE_SEC)) {
    savePanelDay();
  }
  // What is owed: this poll's event, or one from before (also from before a restart) whose note
  // is not made yet, as it is told now. Nothing, while the watch holds an alarm back for the
  // sun, which the last poll that it counted showed, or for a reading: this poll was passed
  // over. By value, as said() clears it.
  const panelday::Change owed = gPanelWatch.owedNow();
  if (owed.event != panelday::EVENT_NONE && sendPanelAlarm(owed)) {
    gPanelWatch.said();
    savePanelDay();
  }
  if ((unsigned long)(millis() - gPanelDaySavedMillis) >= PANEL_DAY_SAVE_INTERVAL_MS) {
    savePanelDay();
  }
}

// The panel's alarm, as a solar alarm note: "panel_dark" after 26 hours without steady sun and
// every 24 hours while that lasts, "panel_ok" when the sun is back. The server sends a text and an
// email for it when "se" is set, which follows the low-battery setting: whoever is told of a flat
// battery is told of the dead panel that comes weeks before it. In CRITICAL_HIBERNATE the first
// alarm and "panel_ok" still go out, as each is sent once; the daily repeats are left out, as the
// other solar alarms are, to save power. A first alarm that is still owed when its repeat falls due
// stays the first alarm (panelday::Watch::owed()), so it is not left out with them.
// True when the alarm needs no more telling: its note went to publishNote(), or it is a repeat
// that is left out. False when the note could not be built whole, for lack of memory: the watch
// then keeps owing the alarm, and notePanelPoll() tries again.
static bool sendPanelAlarm(const panelday::Change &change) {
  if (change.event == panelday::EVENT_STILL_DARK && gPowerState == POWER_STATE_CRITICAL_HIBERNATE) {
    return true;
  }
  const SolarData &data = gSolarManager.getData();

  JsonDocument doc;
  JsonObject note = doc.to<JsonObject>();
  note["c"] = gDeviceUID;
  note["s"] = gConfig.siteName;
  note["y"] = "solar";
  note["t"] = noteEpochMinute(currentEpoch());
  if (!panelday::writeAlert(change, note)) {
    return true;  // no event: nothing to tell
  }
  // The battery's voltage, the panel's and the charge current: for an alarm as the last poll
  // read them, and for the sun's return as the poll that brought it back did, also where its note
  // comes polls later (panelday::readingsToTell()). One that the poll did not read is left out:
  // what the solar reader holds then is the value of an earlier poll (notePanelPoll()), and the
  // server's text goes without it. A return that a flash copy of the version before owed, which
  // kept none of the three, gives the battery's voltage of the last poll and neither of the
  // other two.
  panelday::Sample lastPoll;
  lastPoll.batteryVolts = data.batteryVoltage;
  lastPoll.panelVolts = data.arrayVoltageRead ? data.arrayVoltage : NAN;
  lastPoll.chargeAmps = data.chargeCurrentRead ? data.chargeCurrent : NAN;
  const panelday::Sample told = panelday::readingsToTell(change, lastPoll);
  note["bv"] = roundTo(told.batteryVolts, 2);
  if (isfinite(told.panelVolts)) {
    note["av"] = roundTo(told.panelVolts, 2);
  }
  if (isfinite(told.chargeAmps)) {
    note["ic"] = roundTo(told.chargeAmps, 2);
  }
  if (gConfig.solarCharger.alertOnLowBattery) {
    note["se"] = true;
  }
  if (doc.overflowed()) {
    return false;  // out of memory: a note that lacks a part would say something else
  }

  char logMsg[128];
  if (change.event == panelday::EVENT_BACK && !isfinite(told.panelVolts)) {
    snprintf(logMsg, sizeof(logMsg), "Solar panel: sun again after %lu h",
             (unsigned long)(change.darkSec / 3600UL));
  } else if (change.event == panelday::EVENT_BACK) {
    snprintf(logMsg, sizeof(logMsg), "Solar panel: sun again after %lu h (panel %.2fV)",
             (unsigned long)(change.darkSec / 3600UL), told.panelVolts);
  } else if (change.voltsRead) {
    snprintf(logMsg, sizeof(logMsg), "Solar panel: no steady sun for %lu h (panel %.2fV at most, battery %.2fV)",
             (unsigned long)(change.darkSec / 3600UL), change.panelMaxV, told.batteryVolts);
  } else {
    // No poll of the alarm's time read the panel's voltage: its highest is no reading, and the
    // note goes without it (panelday::writeAlert()).
    snprintf(logMsg, sizeof(logMsg), "Solar panel: no steady sun for %lu h (panel voltage not read, battery %.2fV)",
             (unsigned long)(change.darkSec / 3600UL), told.batteryVolts);
  }
  Serial.println(logMsg);
  addSerialLog(logMsg);

  // The note is the Notecard's from here, or the note buffer's in flash when the Notecard does
  // not take it. One that neither takes is lost: the next day's repeat tells of a panel that is
  // still dark.
  publishNote(ALARM_FILE, doc, true);
  // publishNote() kicks the watchdog before its request, which can hold the loop for up to 29
  // seconds (the Notecard library's time limit for a request) while the modem is busy. The pass
  // can then go on to safeSleep() with no other kick, and safeSleep() kicks first after its first
  // piece of sleep (5 seconds in ECO, 15 in LOW_POWER and CRITICAL_HIBERNATE), with the flash
  // copy written before that (notePanelPoll()): the watchdog's 30 seconds would run out, and the
  // client restart. Kicked here, they start again once the note has gone or been buffered.
  dfuKickWatchdog();
  return true;
}

// Whether the daily report carries a solar block, and with it the panel's day: the charger is
// configured and is in the daily report. By the configuration, not by whether its library came
// up (see appendSolarDataToDaily(), which makes the block and asks here). sendDailyReport() asks
// here too, before it gives a report up for want of monitors: asked in two places in two ways,
// a report could go out without the block it was made for.
static bool solarBlockInDailyReport() {
  return gConfig.solarCharger.enabled && gConfig.solarCharger.includeInDailyReport;
}

// The panel's day so far, into the daily report's solar block as "panel": the minutes covered
// by polls, the minutes of them with sun, the highest voltage and the best power, and what the
// charger's LOAD output gave where the polls read its current for all of the day's time
// (panelday::writeDay()).
// sendDailyReport() calls this once appendSolarDataToDaily() has made that block, and after
// all else that the server acts on is in the report. A link that is down has its block too, and
// the figures then cover the part of the day it was up. Left out of a report without a solar
// block, and until polls have covered some of the day: figures of nothing would read as a day
// without sun. That leaves it out too while the flash copy is still to be read
// (panelDayReady()): the day's figures are in the copy, and the watch holds nothing until then.
// They are not sent later either: that day ends with this report (finishPanelDay()).
//
// With them goes the profile of the last 24 hours by the half hour: the energy into the
// battery, the best half hour's power, and a character for each half hour
// (panelday::writeProfile()), from which the server tells shade at the same hour on several
// days. The watch's half hours are turned to the report's time first (reportEpoch, the report's
// "t": panelday::Watch::turnTo()): where the polls stopped hours before the report, with the
// charger's link down, the hours since then are not known, and are not the day before told a
// second time. To the report's own time, by which the server places the half hours
// (panelday::heldHalf()), and not to what the clock reads here: sendDailyReport() took that
// time before it made the report's first part, and the clock may have passed into the next half
// hour since. The half hour just ended would then be in the profile at its place in the day,
// where the server reads the same half hour of the day before. Left out while the clock is not
// set (the report's time is then 0), when what the half hours hold may be of any age, while
// polls with a clock have covered none of them, and while the report's time is behind the half
// hour that is on, after the clock was set back by less than a day: the half hours held then
// reach past the report, and the server would take the ones past it for the same hours of the
// day before. The profile is of the 24 hours before the report, whenever it goes out, and the
// half hours are not ended with the day: a report tried again a quarter of an hour later has
// the profile of then, and one that carries a day held over (below) the profile of its last 24
// hours alone. So a report that goes out sooner after the one before (the hour of the report
// moved earlier, or the one before went out late) carries some of that one's sun again: of two
// days less than 20 hours apart the server reads only the newer one's profile
// (panelday::daysRead()), and of two 20 to 24 hours apart, which share up to 4 hours, it counts
// a half hour of those once for shade (panelday::shadeSlots()).
//
// The figures and the profile go into the report whole or not at all. A document that has no
// memory for all of them would carry a part, which the server reads as another day or not at
// all: they are taken out again, and the day is held over (gPanelDayHeldOver): it does not end
// with this report, and the next one carries it as one longer day, its use with it. A document
// that had run out of memory before gets none of it, for the same reason: what it lacks cannot
// be told from here.
static void appendPanelDayToDaily(JsonDocument &doc, uint32_t reportEpoch) {
  const panelday::Day &day = gPanelWatch.today();
  JsonObject solar = doc["solar"].as<JsonObject>();
  if (day.seenSec == 0 || solar.isNull()) {
    return;
  }
  if (!doc.overflowed()) {
    JsonObject panel = solar["panel"].to<JsonObject>();
    panelday::writeDay(day, gPanelWatch.alert(), gPanelWatch.darkSec(), panel);
    if (gPanelWatch.turnTo(reportEpoch)) {
      panelday::writeProfile(gPanelWatch.slots(), panel);
    }
    if (!doc.overflowed()) {
      return;
    }
    solar.remove("panel");
  }
  gPanelDayHeldOver = true;
  Serial.println(F("Solar panel: no memory for the day's figures in the daily report; they go with the next one"));
  addSerialLog("Solar panel: day's figures held over, out of memory");
}

// The panel's day ends with the daily report, whose solar block carried it: also the report of
// a client without a monitor in it, which is then that block's part alone (sendDailyReport()).
// It ends as well when the report has no solar block (includeInDaily is off): the day is then
// not sent, and the next one starts from nothing all the same. The time without steady sun runs
// on. The next day begins at the report: the first poll after it stands in that day only for
// the time since the report, and the time from the day's last poll to the report is in neither
// day (panelday::Watch::finishDay()).
// While the flash copy is still to be read this ends nothing and writes nothing
// (savePanelDay()), unless the try that it makes for a charger that is not polled settles the
// copy (below). The copy's day was not in the report, and ends with it all the same: it is
// dropped when the copy reads (gPanelDayReportPassed, panelDayReady()). Kept as the day under
// way, it would go out with a later report, among the figures of a day that it is not part of.
//
// Not so when the report could not carry the day for lack of memory (gPanelDayHeldOver): the
// report was not sent at all (sendDailyReport(), which loop() then tries again a quarter of an
// hour later, for a little over two hours as a rule), or it went without the day's figures
// (appendPanelDayToDaily()). Then nothing ends here, nothing is marked and nothing is written.
// The day runs on, and the next report that has room carries it as one longer day, of which
// the server takes the sun per 24 hours that polls covered. After a report that went without
// the figures, or that was given up for the day, that is a day of two (of more, when the next
// report cannot carry it either), in which the server no longer sees one of them that had too
// little sun. After a report that went out late it is a day that much longer, and the day
// after it is that much shorter: the sun of the late hours counts to the longer one, which
// after two late hours shows about a thirteenth less per 24 hours when they were dark. A
// report can be later than that (DAILY_REPORT_TRIES has the cases): the day after one
// that was more than four hours late, when the next report comes at its hour, has under
// panelday::JUDGED_SEEN_MIN, and the server does not judge it (with polls set to an hour, so
// can the day after one that was more than three hours late, as a day lacks the time from its
// last poll to the report that ends it). (A restart before that report brings the day back from
// the flash copy as it was last written, as it does on any day.)
//
// While the charger is not polled (solar monitoring is switched off, or its library did not
// start: SolarManager::isEnabled()) there is nothing to end or to write: but the day that was
// under way when the polls stopped ends with the first report after that, so that its figures
// are not those of the first report once the charger is polled again, which may be weeks
// later. With monitoring switched off that report has no solar block, and the day is not
// sent. That is one write, and none after it while no poll is made, but for what follows
// here and for the write at each try at a firmware update, which enableDfuMode() asks for
// wherever monitoring is switched on. A day is under way from its first poll on, also one
// that stood for no time: its readings are in the day.
// No poll then tries a flash copy that is still to be read either (panelDayReady()), so each
// daily report does, at its end: a copy that reads so has its day ended there, unsent, with
// one write (none for a day that holds nothing), and a copy that is given up so is written
// over. And a copy that is not known to hold the watch (PANEL_DAY_COPY_UNKNOWN: a write that
// failed) is written over with the day ended, at each report until that write succeeds: left
// as it is, it could read at a later start, and its day would then be the one under way.
static void finishPanelDay() {
  if (gPanelDayHeldOver) {
    gPanelDayHeldOver = false;
    return;
  }
  gPanelDayReportPassed = true;
  if (!gSolarManager.isEnabled()) {
    panelDayReady();
    if (panelday::empty(gPanelWatch.today()) && gPanelDayCopyDarkSec != PANEL_DAY_COPY_UNKNOWN) {
      return;
    }
  } else {
    // A reading that the solar reader took as it started and that is still to go to the watch
    // was taken in the day that ends here: a firmware update that failed in this pass took it,
    // after the solar block (enableDfuMode()). It goes to the watch now, as a poll of this day
    // (notePanelStartRead()), so that the first poll of the next day stands for the time since
    // it. Given in the next pass, it would count in the next day, with its panel voltage and
    // power among that day's figures. The report has gone without it. (There is none to give at
    // almost every report: then this does nothing.)
    notePanelStartRead();
  }
  gPanelWatch.finishDay((uint32_t)millis());
  savePanelDay();
}

// The watch as it was before the restart, from flash. True when that is settled: the watch is
// the copy's; or there is no copy (a first start, a flash that lost its files, no storage); or
// the copy is not one this version reads, so that the day and the time without sun start from
// nothing and the next write takes the copy's place. False when the copy could not be read for a
// reason that may pass: its open failed and did not say that there is no copy (it is there and
// did not open, or nothing tells), the folder could not be looked at, reading it failed, or there
// was no memory to read it with. The copy may then be a good one, with a day's figures, its half
// hours, the time without sun and an alarm still to send in it, so nothing is written over it;
// see panelDayReady().
// The copy is opened with tankalarm_posix_fopen_stored(), which looks at the folder before it
// opens anything. What is read here is written back, and on LittleFS the first call into a folder
// after a file call that failed can be answered from the folder as it was one change earlier: with
// the copy as it was one save earlier (an older time without sun, an alarm sent since or not yet
// owed then), or with no copy (see TankAlarm_StoredFile.h). Such a call can be this loader's own
// open, at a start or at the try after one whose read failed. An open that does not say "no such
// file" leaves the copy unread, with no look after it: that look would be the first call after
// the one that failed, and a "not there" from it could be the earlier folder's.
// The copy is not on the list of recoverOrphanedTmpFiles(): only its very first write, cut short
// before the rename, leaves it in its .tmp alone, and that .tmp is read here as the copy
// (tankalarm_posix_fopen_stored() opens it where the copy is not there), and put in the copy's
// place by the next write (tankalarm_posix_write_file_atomic()).
static bool loadPanelDay() {
#if defined(POSIX_FILE_IO_AVAILABLE)
  if (!isStorageAvailable()) {
    return true;  // nothing is kept, and savePanelDay() writes nothing
  }
  errno = 0;
  FILE *file = tankalarm_posix_fopen_stored(PANEL_DAY_FILE, "r");
  if (file == nullptr) {
    // "No such file" only where neither the copy nor its .tmp is there (an empty .tmp is no copy
    // either): then there is no copy. Anything else leaves the copy unread, to be tried again.
    return errno == ENOENT;
  }
  char buf[panelday::STATE_JSON_MAX + 1];
  const size_t len = fread(buf, 1, sizeof(buf) - 1, file);
  const bool failed = ferror(file) != 0;
  fclose(file);
  if (failed) {
    return false;
  }
  buf[len] = '\0';
  bool noMemory = false;
  if (!panelday::readStateText(buf, &gPanelWatch, &noMemory)) {
    if (noMemory) {
      return false;
    }
    Serial.println(F("Solar panel: the flash copy is not one this version reads, so its day starts from nothing"));
    addSerialLog("Solar panel: flash copy not readable, day starts from nothing");
    return true;
  }
  gPanelDayCopyDarkSec = gPanelWatch.darkSec();
  Serial.print(F("Solar panel: restored, "));
  Serial.print(gPanelWatch.today().seenSec / 60UL);
  Serial.print(F(" min of the day so far, "));
  Serial.print(gPanelWatch.darkSec() / 3600UL);
  Serial.println(gPanelWatch.alert() ? F(" h without steady sun (alarm on)") : F(" h without steady sun"));
  if (gPanelWatch.owed().event != panelday::EVENT_NONE) {
    Serial.println(F("Solar panel: an alarm from before the restart is still to send"));
    addSerialLog("Solar panel: alarm from before the restart still to send");
  }
#endif
  return true;
}

// True once the watch is the one to feed, to report and to save: its flash copy is read, or is
// settled as not there or not readable (loadPanelDay()). Until then each call tries the copy
// again: setup() makes the first try, and notePanelPoll() one at every solar poll after it, so
// a poll interval apart (a minute, as it is set at first). The polls of that time do not count,
// like those of a link that is down. While the charger is not polled (solar monitoring off, or
// its library not started) finishPanelDay() makes a try at every daily report. After
// PANEL_DAY_LOAD_TRIES tries the copy is given up, or a copy that never reads would stop the
// panel's alarm for good: the day and the time without sun then start from nothing, and the
// watch is written over the copy at once. Left there until the next write that is due, up to
// 6 hours later, the copy could read at a start in that time, and bring back its time without
// sun after sun that this run saw: up to the alarm of a panel that is well. (Should that
// write fail, the copy stays until the next write that succeeds.)
//
// A copy that reads only after a daily report of this run (gPanelDayReportPassed) has its day
// ended here, unsent, and is written so at once (a day that holds nothing needs neither):
// the report ended that day, and could not carry it. What the copy holds beside the day is
// kept: the half hours, the time without sun, an alarm that is on, and one that is still to
// send. (Only this
// run knows of that report: after a restart that comes while the copy is still to be read,
// or after that write failed and before one that succeeds, the copy's day is the one under
// way again.)
static bool panelDayReady() {
  if (gPanelDayReady) {
    return true;
  }
  if (loadPanelDay()) {
    gPanelDayReady = true;
    if (gPanelDayReportPassed && !panelday::empty(gPanelWatch.today())) {
      Serial.println(F("Solar panel: a daily report went by before the flash copy was read, so its day ends unsent"));
      addSerialLog("Solar panel: flash copy read after a report, its day ends unsent");
      gPanelWatch.finishDay((uint32_t)millis());
      savePanelDay();
    }
    return true;
  }
  ++gPanelDayLoadTries;
  if (gPanelDayLoadTries >= PANEL_DAY_LOAD_TRIES) {
    Serial.println(F("Solar panel: the flash copy could not be read, so its day starts from nothing"));
    addSerialLog("Solar panel: flash copy unreadable, day starts from nothing");
    gPanelDayReady = true;
    savePanelDay();  // until this write has succeeded, what the copy holds is not known
    return true;
  }
  if (gPanelDayLoadTries == 1) {
    Serial.println(F("Solar panel: the flash copy could not be read just now; it is kept and tried again"));
    addSerialLog("Solar panel: flash copy not read yet, trying again");
  }
  return false;
}

// The watch, to flash. A write that fails is not tried again by itself: the next write is the
// next one that is due, 6 hours later at the most while polls succeed, and at the next daily
// report otherwise (finishPanelDay()). Nothing is written while the flash copy is still to be
// read (panelDayReady()): the watch then holds nothing, and that would go over a copy that may
// be a good one. What the copy holds is known again once a write has succeeded
// (gPanelDayCopyDarkSec).
static bool savePanelDay() {
  gPanelDaySavedMillis = millis();
#if defined(POSIX_FILE_IO_AVAILABLE)
  if (!isStorageAvailable() || !gPanelDayReady) {
    return false;
  }
  // From here a write is tried, and until it has succeeded the copy is not known.
  gPanelDayCopyDarkSec = PANEL_DAY_COPY_UNKNOWN;
  JsonDocument doc;
  panelday::writeState(gPanelWatch, doc.to<JsonObject>());
  if (doc.overflowed()) {
    return false;  // out of memory: it would still serialize, without what did not fit
  }
  char buf[panelday::STATE_JSON_MAX + 2];
  const size_t len = serializeJson(doc, buf, sizeof(buf));
  if (len == 0 || len > panelday::STATE_JSON_MAX) {
    return false;
  }
  if (!tankalarm_posix_write_file_atomic(PANEL_DAY_FILE, buf, len)) {
    return false;
  }
  gPanelDayCopyDarkSec = gPanelWatch.darkSec();
  return true;
#else
  return false;
#endif
}

// ============================================================================
// Battery Voltage Monitoring Functions
// Source-agnostic: reads voltage from getEffectiveBatteryVoltage() (SunSaver MPPT preferred,
// analog Vin divider as fallback). Notecard card.voltage is never used (Fix 11).
// ============================================================================

// The battery's day begins again (see gBatteryDayFresh). sendDailyReport() calls this once a
// report has gone out.
static void startBatteryDay() {
  gBatteryData.voltageMin = 0.0f;
  gBatteryData.voltageMax = 0.0f;
  gBatteryDayMpptRead = gSolarManager.getData().lastReadMillis;
  gBatteryDayVinRead = gVinReadCount;
  gBatteryDayFresh = false;
}

// Whether the reading that pollBatteryVoltage() got from `src` (gEffectiveVoltageSource) was made
// after the battery's day began: a read of the charger at another time than the one noted then,
// or a later reading of the Vin divider. (Only a read of the charger exactly 2^32 ms, 49.7 days,
// after the one noted, millis() having gone round, would pass for it, and the next would not.)
static bool batteryReadSinceDayStart(const char *src) {
  if (strcmp(src, "mppt") == 0) {
    return gSolarManager.getData().lastReadMillis != gBatteryDayMpptRead;
  }
  return gVinReadCount != gBatteryDayVinRead;
}

/**
 * Poll battery voltage from the active source (MPPT or Vin divider) and update BatteryData.
 * Returns true if a valid voltage was sampled, false otherwise.
 *
 * Fix 11: previously read Notecard card.voltage; on the Blues "Wireless for Opta" carrier
 * card.voltage is the regulated ~5V DC-DC rail (not the 12V battery) and so was unusable.
 * This function now reads getEffectiveBatteryVoltage(), which honors strict priority
 * MPPT > Vin divider (Fix 9). Trend statistics (weekly/monthly/SOC) that the Notecard used
 * to provide are not reconstructed in firmware; the lowest and highest voltage are kept of the
 * readings made since the last daily report (see gBatteryDayFresh).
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

  // The day's lowest and highest voltage (see gBatteryDayFresh): of the readings made since the
  // last daily report, the first of which starts them over, and until one comes, of the older
  // ones. voltageMin starts at 0 (memset, startBatteryDay()), which would otherwise always be the
  // lowest: the day's first sample sets it.
  const bool madeSinceDayStart = batteryReadSinceDayStart(src);
  if (madeSinceDayStart && !gBatteryDayFresh) {
    data.voltageMin = data.voltage;
    data.voltageMax = data.voltage;
    gBatteryDayFresh = true;
  } else if (madeSinceDayStart || !gBatteryDayFresh) {
    if (data.voltageMin <= 0.0f || data.voltage < data.voltageMin) {
      data.voltageMin = data.voltage;
    }
    if (data.voltage > data.voltageMax) {
      data.voltageMax = data.voltage;
    }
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
  
  // What is new is sent at once, the same again once an hour. A battery that comes up from
  // critical to low is still the same: at the limit it would go to and fro with every poll.
  if (alert != BATTERY_ALERT_NONE) {
    const bool isNew = (alert != gLastBatteryAlert) &&
                       !(alert == BATTERY_ALERT_LOW && gLastBatteryAlert == BATTERY_ALERT_CRITICAL);
    if (isNew || now - gLastBatteryAlarmMillis >= BATTERY_ALARM_MIN_INTERVAL_MS) {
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
  
  // A sample now, when the battery's source answers, so that the report gives its last reading,
  // and the day's lowest and highest take it in: loop() samples every few minutes, and a poll of
  // the charger or a reading of the divider can come after its last sample. startBatteryDay()
  // then leaves the reading out of the next day's, but for standing in. When no source answers,
  // none is made and loop()'s last sample stands. If that one found no source either, the report
  // has no battery block (below), and the day's lowest and highest go unreported.
  if (getEffectiveBatteryVoltage() > 0.0f) {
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
  
  // The day's lowest and highest voltage (see gBatteryDayFresh)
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

// The sleep at the end of a pass of loop(): the power state's, but no longer than
// SOLAR_LATE_REPLY_MS while a poll of the solar charger is still without its answer. Its next try is
// made after that time, and not only after the 5 minutes of CRITICAL_HIBERNATE: a battery that
// recovers, or that is close to LOAD's cut-off, is seen by it.
// (tests/host/charger_watch lifts this function from this file by name, and runs it, as it does
// updatePowerState() below.)
static unsigned long loopSleepMs() {
  const unsigned long sleepMs = getPowerStateSleepMs(gPowerState);
  return gSolarManager.pollUnderWay() && sleepMs > SOLAR_LATE_REPLY_MS ? SOLAR_LATE_REPLY_MS : sleepMs;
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
  if (voltage <= 0.0f) {
    // No reading decided: the battery is read no more, or its reading is lost (updatePowerState())
    snprintf(alertDesc, sizeof(alertDesc), "Power state: %s -> %s (no battery reading)", oldDesc, newDesc);
  } else if (recovering) {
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
  if (voltage > 0.0f) {
    doc["v"] = roundTo(voltage, 2);  // left out where no reading decided
  }
  
  // Duration in previous state (seconds) — only if meaningful
  if (gPowerStateChangeMillis > 0) {
    doc["dur"] = (millis() - gPowerStateChangeMillis) / 1000UL;
  }
  
  // SMS escalation for critical hibernation entry only
  if (newState == POWER_STATE_CRITICAL_HIBERNATE && !recovering) {
    doc["se"] = true;
  }
  
  // A change that a reading decided goes out at once. One for want of a reading goes with the
  // client's next session: a charger's link that comes and goes makes one each time, and the
  // way back into the state, which the next readings bring, is told at once in any case.
  publishNote(ALARM_FILE, doc, voltage > 0.0f);
  Serial.println(F("Power state change sent to server"));
}

// ============================================================================
// Solar-Only (No Battery) Mode Implementation
// ============================================================================

/**
 * Read the solar state file into gSolarStateOnFlash. Returns false when there is no state to
 * take: no file, a file that cannot be read, text that is not a state, or no memory to read it.
 *
 * A state that is only in its .tmp is read from there: a save whose rename failed while the file
 * was not there (the state's first save, as a rule) left the only copy in it. A start puts such
 * a .tmp in the file's place (recoverOrphanedTmpFiles()), and so does the next save before it
 * writes (tankalarm_posix_write_file_atomic()); the state is read where it is until one of them
 * could. A .tmp beside the file is a save that never took the file's place, and is not read.
 *
 * A file that cannot be read is treated like no file, and the next save writes over it: it is
 * not kept back or moved aside, as the files that TankAlarm_StoredFile.h was written for are.
 * Nothing waits for such a file to come back: every field is written again within a day (the
 * report time at the next daily report, the flags at the next sunset or battery event), so what
 * a lost file costs is one early daily report and a boot count that starts again. Holding the
 * saves back until the file reads again would leave the state stuck instead.
 */
static bool readSolarStateFile() {
  gSolarStateOnFlashKnown = false;
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    return false;
  }
  char buf[solarstate::kTextSize];
  size_t len = 0;
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // tankalarm_posix_fopen_stored() looks at the folder before it opens anything. What is read
    // here goes into the next save (the boot count, the report time), and on LittleFS the first
    // look into a folder after a file call that failed can be answered from the folder as it
    // was one change earlier: with an older state, or with none (see TankAlarm_StoredFile.h).
    // Where the file is not there, it opens the file's .tmp.
    errno = 0;
    FILE *file = tankalarm_posix_fopen_stored(SOLAR_STATE_FILE, "r");
    if (!file) {
      if (errno == ENOENT) {
        // Neither the file nor a .tmp that holds anything.
        Serial.println(F("No solar state file found"));
      } else {
        // The look or the open failed: whether a state is saved is not known.
        Serial.print(F("Warning: solar state file did not open, errno "));
        Serial.println(errno);
      }
      return false;
    }
    len = fread(buf, 1, sizeof(buf) - 1, file);
    const bool readFailed = (ferror(file) != 0);
    fclose(file);
    if (readFailed) {
      Serial.println(F("Warning: solar state file could not be read"));
      return false;
    }
  #else
    // STM32 LittleFS path
    if (!LittleFS.exists(SOLAR_STATE_FILE)) {
      Serial.println(F("No solar state file found"));
      return false;
    }
    File file = LittleFS.open(SOLAR_STATE_FILE, "r");
    if (!file) {
      Serial.println(F("Warning: solar state file did not open"));
      return false;
    }
    len = file.readBytes(buf, sizeof(buf) - 1);
    file.close();
  #endif
  buf[len] = '\0';

  solarstate::State stored;
  if (!solarstate::decode(buf, &stored)) {
    // Not a state, or no memory to read it as one.
    Serial.println(F("Warning: solar state file did not read as a solar state - starting a new one"));
    return false;
  }
  gSolarStateOnFlash = stored;
  gSolarStateOnFlashKnown = true;
  return true;
#else
  return false;
#endif
}

/**
 * A start in solar-only mode: take the whole stored state (last report time, boot count and
 * both flags) across the power cycle. Only setup() calls this, before this run has set anything
 * of its own. A client that is already running calls takeStoredSolarCounters() instead.
 */
static void loadSolarStateFromFlash() {
  if (!readSolarStateFile()) {
    return;
  }
  gSolarOnlyLastReportEpoch = gSolarStateOnFlash.lastReportEpoch;
  gSolarOnlyBootCount = gSolarStateOnFlash.bootCount;
  gSolarOnlyBatteryFailed = gSolarStateOnFlash.batteryFailed;
  gSolarOnlySunsetActive = gSolarStateOnFlash.sunsetActive;
  Serial.println(F("Solar state loaded from flash"));
}

/**
 * Solar-only behaviour begins while the client runs (the battery-failure fallback, or solar-only
 * switched on by a new configuration): take the stored boot count and last report time where
 * they are ahead of this run's, and leave both flags as this run has them. See
 * solarstate::takeStoredCounters().
 */
static void takeStoredSolarCounters() {
  if (!readSolarStateFile()) {
    return;
  }
  solarstate::takeStoredCounters(gSolarStateOnFlash, &gSolarOnlyLastReportEpoch,
                                 &gSolarOnlyBootCount);
}

/**
 * Save solar-only state to flash for persistence across power cycles.
 * Nothing is written when the file is known to hold this state already.
 */
static void saveSolarStateToFlash() {
#ifdef FILESYSTEM_AVAILABLE
  if (!isStorageAvailable()) {
    return;
  }
  const solarstate::State state = {gSolarOnlyLastReportEpoch, gSolarOnlyBootCount,
                                   gSolarOnlyBatteryFailed, gSolarOnlySunsetActive};
  if (gSolarStateOnFlashKnown && solarstate::same(state, gSolarStateOnFlash)) {
    return;
  }

  char buf[solarstate::kTextSize];
  const size_t len = solarstate::encode(state, buf, sizeof(buf));
  if (len == 0) {
    // Out of memory for the JSON document: what there is of it must not replace the file.
    Serial.println(F("Warning: Failed to save solar state (no memory)"));
    return;
  }

  // Not known again until this write is known to have taken the file's place.
  gSolarStateOnFlashKnown = false;
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    // Use atomic write to prevent corruption on power loss/brownout
    const bool saved = tankalarm_posix_write_file_atomic(SOLAR_STATE_FILE, buf, len);
  #else
    // STM32 LittleFS path
    const bool saved = tankalarm_littlefs_write_file_atomic(SOLAR_STATE_FILE,
            (const uint8_t *)buf, len);
  #endif
  if (!saved) {
    Serial.println(F("Warning: Failed to save solar state"));
    return;
  }
  gSolarStateOnFlash = state;
  gSolarStateOnFlashKnown = true;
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
    // A marker left only in its .tmp is the marker: reading none would report an update at
    // every start until the .tmp could be renamed.
    FILE *file = tankalarm_posix_fopen_saved(FIRMWARE_MARKER_FILE, "r");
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

// A voltage or a resistance of the configuration in thousandths (PowerSettings). A figure that is
// no number, or beyond any voltage or resistance, counts as 0.
static int32_t inThousandths(float figure) {
  const bool sound = figure > -1.0e6f && figure < 1.0e6f;
  return sound ? (int32_t)lroundf(figure * 1000.0f) : 0;
}

// The settings that the battery's readings are judged by, as the configuration has them now
// (PowerSettings).
static PowerSettings powerSettingsNow() {
  const PowerSettings now = {
      {inThousandths(gConfig.powerEcoEnterV), inThousandths(gConfig.powerLowEnterV),
       inThousandths(gConfig.powerCriticalEnterV)},
      {inThousandths(gConfig.powerEcoExitV), inThousandths(gConfig.powerLowExitV),
       inThousandths(gConfig.powerCriticalExitV)},
      {{inThousandths(gConfig.vinMonitor.r1Kohm), inThousandths(gConfig.vinMonitor.r2Kohm)},
       {gConfig.batteryMonitor.nominalVoltage, gConfig.vinMonitor.enabled,
        gConfig.vinMonitor.analogPin,          gConfig.solarCharger.enabled,
        gConfig.solarCharger.modbusSlaveId,    gConfig.solarCharger.modbusBaudRate}}};
  return now;
}

// What a configuration from the server does to the watch on the battery. applyConfigUpdate() ends
// with it for every configuration, and hands it the settings as they were before
// (powerSettingsNow()). The power state itself stays: only readings change it
// (updatePowerState()).
//
// A configuration that changes none of these settings changes nothing here: the readings are
// judged as they were, and a row of them that asks for another power state goes on. Nearly every
// configuration is such a one, and each copy that the server sends again of one is: it sends one
// each hour until it has the client's answer, and the client takes them one a poll. A row takes
// three readings, up to half an hour with a divider. A row that started over with each of these
// would hold a client in its state for as long as configurations come as often as readings, and
// the copies would use up the nine readings below before three of them stood in a row: a client
// that sleeps by a wrong setting would sleep on with the setting put right.
//
// Where the configuration changed one of them, a limit or the battery, the row starts over: its
// readings were judged by settings that hold no more.
//
// Where the configuration changed a setting by which the client came into the state that it is
// in (the limit below which that state begins, or the battery), the state was reached by settings
// that hold no more: wrong ones, it may be, which the configuration puts right. The next
// POWER_STATE_AFRESH_READINGS readings are then judged as those of a client in NORMAL are, by the
// limits below which the states begin alone. A client that the new settings would not have put
// where it is so leaves that state by three readings in a row, as ever, without the wait for the
// higher voltage that the way back asks for otherwise. Without this a client that slept by a
// divider described wrong would sleep on with the divider put right, while its battery reads
// between the two limits of CRITICAL_HIBERNATE. A change to a worse state ends these readings
// (changePowerState()): the client is then in a state by the limit below which that state
// begins, as the settings are now, and its readings are judged as ever from there on. A battery
// that stands at a limit would otherwise take the client to and fro across it, without the wait
// in between, for as long as the nine readings last. A client in NORMAL is in no state by a
// setting, and has nothing to be judged afresh.
//
// The limit of another state says nothing about the one that the client is in. The readings go by
// it from the next one on, as they go by a new limit to leave a state, and are judged as ever: a
// battery that sank below the limit of its state stays there until it reads what the way back
// asks for, as that wait is there for.
//
// Where it changed the battery among these settings, what was read before says nothing about the
// battery now: another voltage can be chosen, or a divider be described anew. Whether the battery
// reads as a 24 V one is then counted anew as well (batteryIs24V()). A new limit alone leaves that
// count: the battery is read as before, and a 24 V battery that has sunk to
// SOLAR_24V_SYSTEM_MIN_V or less would be taken for a 12 V one that is charged.
static void startBatteryWatchOver(const PowerSettings &before) {
  const PowerSettings now = powerSettingsNow();
  static_assert(sizeof(PowerSettings) == 14 * sizeof(uint32_t) &&
                    sizeof(PowerSettings::Battery) == 8 * sizeof(uint32_t),
                "PowerSettings and its battery are compared byte by byte");
  if (memcmp(&now, &before, sizeof(now)) == 0) {
    return;
  }
  gPowerStateDebounce = 0;
  const bool otherBattery = memcmp(&now.battery, &before.battery, sizeof(now.battery)) != 0;
  if (otherBattery) {
    gBattery24VReads = 0;
  }
  if (gPowerState == POWER_STATE_NORMAL) {
    return;
  }
  static_assert(POWER_STATE_ECO == 1 && POWER_STATE_LOW_POWER == 2 && POWER_STATE_CRITICAL_HIBERNATE == 3,
                "PowerSettings::limits is in the order of the power states");
  const bool otherLimit = now.limits[gPowerState - 1] != before.limits[gPowerState - 1];
  if (otherBattery || otherLimit) {
    gPowerStateAfresh = POWER_STATE_AFRESH_READINGS;
  }
}

// Whether the battery voltage in use is a reading that `lastRead` has not had yet
// (getEffectiveBatteryVoltage() names its reader): the charger's is told by its time, the
// divider's by its number (as in batteryReadSinceDayStart()). loop() comes by far more often than
// the battery is read, so whoever counts readings asks here, with a memory of its own that keeps
// the last reading of each reader. A client that has both goes by the divider while the charger's
// link is down, and the reading that it finds there when it comes back to the divider is one that
// it has counted, until the divider is read again. (One memory for both readers took it for a new
// one: a link that came and went had one reading of the divider counted each time.)
static bool batteryReadAnew(uint32_t lastRead[2]) {
  const bool fromCharger = gEffectiveVoltageSource != nullptr && strcmp(gEffectiveVoltageSource, "mppt") == 0;
  const uint32_t reading = fromCharger ? gSolarManager.getData().lastReadMillis : gVinReadCount;
  uint32_t &last = lastRead[fromCharger ? 1 : 0];
  const bool anew = reading != last;
  last = reading;
  return anew;
}

// Whether the power states take the battery for a 24 V one: 24 V is chosen, and the battery has
// read like it (above SOLAR_24V_SYSTEM_MIN_V). With a 12 V battery and 24 V chosen by mistake the
// client would go to sleep, and asleep it hears of the configuration that puts it right only with
// the Notecard's next check-in, which can be half a day away (notecardInboundMinutes()).
// Each reading decides for itself until POWER_STATE_DEBOUNCE_COUNT of them in a row were those of
// a 24 V battery. From then on it is one however far it sinks: by the limits of a 12 V battery the
// client would wake up while the battery gets worse. A configuration that changes the battery's
// voltage, or what the battery is read with, starts the count over (startBatteryWatchOver()), and
// so does a restart: a client that starts at SOLAR_24V_SYSTEM_MIN_V or less cannot tell the two
// batteries apart, and stays awake.
static bool batteryIs24V(float voltage) {
  if (gConfig.batteryMonitor.nominalVoltage != 24) return false;
  if (gBattery24VReads >= POWER_STATE_DEBOUNCE_COUNT) return true;
  if (voltage <= SOLAR_24V_SYSTEM_MIN_V) {
    gBattery24VReads = 0;
    return false;
  }
  // loop() comes here more often than the battery is read
  if (batteryReadAnew(gBattery24VLastRead)) {
    ++gBattery24VReads;
  }
  return true;
}

// A limit of the power states: the configuration's own, or the default, which is for a 12 V
// battery and counts twice for a 24 V one.
static float powerStateLimit(float configured, float for12V, bool is24V) {
  if (configured > 0.0f) return configured;
  return is24V ? 2.0f * for12V : for12V;
}

/**
 * Takes the client to another power state. gPowerState changes here and nowhere else, so that
 * every change does all of this: the server is told (sendPowerStateChange()), the relays go off
 * for CRITICAL_HIBERNATE, those that an alarm holds come back after it, the sensors are set up
 * again where a configuration that came in that state left it owed, and the row of readings
 * starts over. `voltage` is the reading that decided, or 0 where there is none: the
 * client has lost its battery reading, or its battery is watched no more (updatePowerState()).
 */
static void changePowerState(PowerState newState, float voltage) {
  const PowerState oldState = gPowerState;
  if (newState == oldState) {
    return;
  }
  gPowerState = newState;
  gPowerStateDebounce = 0;
  // The readings that are judged afresh after a configuration (startBatteryWatchOver()) end
  // with a change to a worse state: the client is in the new state by the limit below which it
  // begins, and leaves it by the limit that the way back asks for. They end in NORMAL, where
  // there is nothing to judge afresh. After a change to a better state short of NORMAL they go
  // on: three readings that did not agree took the client to the lowest state among those that
  // they asked for, and a single one that dipped among them, while the modem sent the answer to
  // the configuration, would otherwise leave a client with a good battery in LOW_POWER until it
  // reads what the way back from there asks for.
  if (newState > oldState || newState == POWER_STATE_NORMAL) {
    gPowerStateAfresh = 0;
  }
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
  // that triggered them (UNTIL_CLEAR / MANUAL_RESET) is still latched. Asleep the client reads no
  // sensor, so no alarm ends or is raised there, and a configuration that it took in its sleep
  // has not set the sensors up again yet (gSensorSetupOwed, at the end): the alarms are those
  // that stood when the client went to sleep.
  //
  // Not where the client leaves that state because its battery reading is lost (`voltage` is 0)
  // while the configuration still has something to read the battery with: the battery was too low
  // for the relays when it was last read, and nothing says that it is better. They stay off then,
  // as they did up to v2.6.0, until their alarms end and come again, or are taken back and raised
  // again: by the set-up that a configuration left owed, at the end, as up to v2.6.0 by a
  // configuration that had waited through the sleep. (Which is right for a site is its owner's
  // to say: CODE REVIEW/TODO.md, C-P03.) A client whose configuration reads the battery no more
  // has no power states to keep, and has its relays back.
  if (oldState == POWER_STATE_CRITICAL_HIBERNATE && gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    const bool batteryWatched = gConfig.solarCharger.enabled || gConfig.vinMonitor.enabled;
    for (uint8_t i = 0; (voltage > 0.0f || !batteryWatched) && i < gConfig.monitorCount; i++) {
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

  // The sensors' part of a configuration that the client took in CRITICAL_HIBERNATE
  // (applyConfigUpdate()), now that it reads its sensors again: they are set up anew, which takes
  // back the alarms that stand, and the readings that follow raise them again where they still
  // hold. After the relays above, which go by those alarms: the order that these two had when the
  // configuration itself waited for the end of the sleep.
  if (gSensorSetupOwed && gPowerState != POWER_STATE_CRITICAL_HIBERNATE) {
    gSensorSetupOwed = false;
    reinitializeHardware();
    resetTelemetryBaselines();
  }
}

/**
 * Evaluate battery voltage and update the power conservation state.
 * Uses hysteresis thresholds to prevent rapid oscillation:
 *   - Enter a worse state at the ENTER threshold (falling voltage)
 *   - Exit back to a better state at the EXIT threshold (rising voltage, higher than enter)
 * Requires POWER_STATE_DEBOUNCE_COUNT readings in a row that ask for a change before it is made.
 *
 * Called once per loop iteration, after battery/solar polling.
 */
static void updatePowerState() {
  // Passes are counted here, and stand for time: those in CRITICAL_HIBERNATE toward a failed
  // battery. One that ends with a shorter sleep than the state's (loopSleepMs()) is not one of
  // them. The pass that ends the charger's poll is. (What asks for another state is counted by
  // readings, further down; a reading that such a pass leaves out is judged by the next whole one.)
  if (loopSleepMs() < getPowerStateSleepMs(gPowerState)) {
    return;
  }

  float voltage = getEffectiveBatteryVoltage();
  
  // If no battery monitoring is active, stay in NORMAL. A client in another state goes there at
  // once, as it always did: its battery is read no more, or the reading is lost (the charger's
  // link is down and there is no divider), and a client that waited in CRITICAL_HIBERNATE for a
  // reading that never comes could not be woken from afar. It goes as by every other change: the
  // server is told, where up to v2.6.0 it went without a word. What becomes of the relays that
  // CRITICAL_HIBERNATE switched off is changePowerState()'s to say.
  if (voltage <= 0.0f) {
    // A charger whose reader was started anew and has not answered yet is not one whose link is
    // down: that takes SOLAR_COMM_FAILURE_THRESHOLD polls in a row without an answer, as while
    // the reader runs. Until then the state stays. The reader is started anew by a configuration
    // that changes its line settings (applyConfigUpdate()) and after a firmware update that
    // failed, also for a client in CRITICAL_HIBERNATE: one answer that is missed would otherwise
    // wake it, until the next readings put it back to sleep and it tells the server once more.
    // (The reader's count starts over after 255 such polls. A client that goes by its divider
    // through a link down for that long, and then loses the divider's reading too, can so keep
    // its state for five polls at the most.)
    const SolarData &charger = gSolarManager.getData();
    if (gSolarManager.isEnabled() && !charger.communicationOk &&
        charger.consecutiveErrors < SOLAR_COMM_FAILURE_THRESHOLD) {
      return;
    }
    gPowerStateDebounce = 0;
    changePowerState(POWER_STATE_NORMAL, 0.0f);
    return;
  }
  
  gEffectiveBatteryVoltage = voltage;

  // Each reading is judged once, however often loop() comes by before the next one: in NORMAL
  // some hundred times for one reading of the charger.
  const bool readAnew = batteryReadAnew(gPowerStateLastRead);
  
  // Use remote-tunable thresholds if configured, otherwise compile-time defaults
  const bool is24V          = batteryIs24V(voltage);
  const float ecoEnter      = powerStateLimit(gConfig.powerEcoEnterV, POWER_ECO_ENTER_VOLTAGE, is24V);
  const float lowEnter      = powerStateLimit(gConfig.powerLowEnterV, POWER_LOW_ENTER_VOLTAGE, is24V);
  const float criticalEnter = powerStateLimit(gConfig.powerCriticalEnterV, POWER_CRITICAL_ENTER_VOLTAGE, is24V);
  const float ecoExit       = powerStateLimit(gConfig.powerEcoExitV, POWER_ECO_EXIT_VOLTAGE, is24V);
  const float lowExit       = powerStateLimit(gConfig.powerLowExitV, POWER_LOW_EXIT_VOLTAGE, is24V);
  const float criticalExit  = powerStateLimit(gConfig.powerCriticalExitV, POWER_CRITICAL_EXIT_VOLTAGE, is24V);
  
  // Determine the proposed state based on current voltage and hysteresis direction. After a
  // configuration that changed a setting by which the client came into its power state, the
  // readings are judged as those of a client in NORMAL are, whatever state the client is in
  // (startBatteryWatchOver()).
  const PowerState judgedFrom = gPowerStateAfresh > 0 ? POWER_STATE_NORMAL : gPowerState;
  if (readAnew && gPowerStateAfresh > 0) {
    --gPowerStateAfresh;  // this reading is one of them
  }
  PowerState proposed;
  
  if (judgedFrom == POWER_STATE_NORMAL) {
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
  } else if (judgedFrom == POWER_STATE_ECO) {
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
  } else if (judgedFrom == POWER_STATE_LOW_POWER) {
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
  
  // A change needs POWER_STATE_DEBOUNCE_COUNT readings in a row that ask for one, all for a worse
  // state or all for a better one, and goes to the state among those asked for that is nearest to
  // the present one. So one reading that is wrong (the sag while the modem sends, a bad read)
  // neither changes the state nor takes a change further: after two readings that ask for ECO and
  // one below the limit of CRITICAL_HIBERNATE the client is in ECO.
  // Up to v2.6.0 the passes of loop() were counted, and the third decided alone: in NORMAL a
  // single reading, looked at three times within a second, put a client into CRITICAL_HIBERNATE.
  if (proposed == gPowerState) {
    gPowerStateDebounce = 0;  // the battery reads as the present state has it
  } else if (readAnew) {
    const bool worse = proposed > gPowerState;
    if (gPowerStateDebounce == 0 || worse != (gPowerStateAskedFor > gPowerState)) {
      gPowerStateDebounce = 0;  // the first of a row, or the first that asks for the other direction
      gPowerStateAskedFor = proposed;
    } else if (worse ? proposed < gPowerStateAskedFor : proposed > gPowerStateAskedFor) {
      // The nearest to the present state of those asked for. (A better state is the next one up,
      // with nothing to choose, but for readings that are judged as those of a client in NORMAL.)
      gPowerStateAskedFor = proposed;
    }
    if (++gPowerStateDebounce >= POWER_STATE_DEBOUNCE_COUNT) {
      changePowerState(gPowerStateAskedFor, voltage);
    }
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
        
        // Take the boot count and report time that an earlier solar-only spell left on flash,
        // never its flags. A full load here put the stored batteryFailed (false) back over the
        // flag raised above, so every pass in CRITICAL raised it and sent this alarm again.
        takeStoredSolarCounters();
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
  // Set again below by a report that is not sent for lack of memory. Whether the try before
  // this one was not sent either is kept for the serial log, which is told of the first alone:
  // its 30 lines would hold nothing else after a few hours of tries.
  const bool givenUpBefore = gDailyReportGivenUp;
  gDailyReportGivenUp = false;

  uint8_t eligibleIndices[MAX_MONITORS];
  uint8_t eligibleCount = 0;
  for (uint8_t i = 0; i < gConfig.monitorCount; ++i) {
    if (gConfig.monitors[i].enableDailyReport) {
      eligibleIndices[eligibleCount++] = i;
    }
  }

  // A client without a monitor in the daily report still has its solar block to send, with the
  // panel's day in it: its report is then the first part alone, without sensors. Without the
  // block there is nothing to report. With it, all that follows runs for such a client as for
  // any other: the first part's list of latched alarms (of every monitor with alarms on, in the
  // report or not), the I2C error-rate alarm, and the day's counts starting over at the end.
  if (eligibleCount == 0 && !solarBlockInDailyReport()) {
    // The charger's day ends all the same, as the panel's does (finishPanelDay()): otherwise the first
    // report after the block is switched on would tell of the faults of weeks.
    gChargerWatch.finishDay();
    return;
  }

  // The charger's day goes only into a report that goes out under the Notecard's UID, and not under the
  // label that stands in for it (appendChargerDayToDaily()): a report with a solar block asks the
  // Notecard for the UID first. One without that block has nothing that waits for it, and is sent as it
  // was before these readings, without that question.
  if (solarBlockInDailyReport() && !haveDeviceUid() && gNotecardAvailable) {
    lookUpDeviceUid();
  }

  const uint32_t reportEpoch = noteEpochMinute(currentEpoch());
  size_t monitorCursor = 0;
  uint8_t part = 0;
  bool queuedAny = false;        // a part is with the Notecard, or buffered
  bool firstPartSafe = false;    // the one with the solar block is
  bool sentAny = false;          // a part is with the Notecard
  bool lastPartSynced = false;   // the last one is, and asked it for a sync
  bool chargerDayHeldOver = false;  // the first part had no memory for the charger's day
  uint8_t leftOutForMemory = 0;  // monitors that were left out for lack of memory

  // Best available voltage for daily report:
  // Sourced strictly from getEffectiveBatteryVoltage() which maps to active Vin loop,
  // RS-485 Modbus, and batteryMonitor offsets. If none of these are configured,
  // we do not include a dummy/LDO Notecard reading (which reads 5V system LDO).
  float vinVoltage = getEffectiveBatteryVoltage();

  // The first part is always made: it holds the report's block, with or without monitors.
  while (monitorCursor < eligibleCount || part == 0) {
    JsonDocument doc;
    doc["c"] = gDeviceUID;
    doc["s"] = gConfig.siteName;
    doc["t"] = reportEpoch;
    doc["p"] = part;  // 0-based part number
    // Whether more parts follow, which is set as the part goes out: its place is taken here. The
    // server takes a part without it for the report's last, and then does not miss a part after
    // it that never came. Setting a value in place asks for no memory, and a document that had no
    // memory for it ran out: a first part is then not sent (below), and a later one takes no
    // monitor (appendDailyMonitor()). False, the longer of the two values, so that the size an
    // entry is measured by (appendDailyMonitor()) is never short of the part's.
    doc["m"] = false;

    // Include VIN voltage in the first part of the daily report
    if (part == 0 && vinVoltage > 0.0f) {
      doc["v"] = vinVoltage;
      // Fix 7: tag the voltage source (MPPT or Vin divider) so the server can trust it.
      if (gEffectiveVoltageSource) doc["vs"] = gEffectiveVoltageSource;
    }
    
    // Include solar charger data in the first part of the daily report
    if (part == 0) {
      // The time to the second, for the charger's part of the solar block (appendChargerDayToDaily()),
      // and how long the client had run by then.
      const uint32_t second = panelEpochAgo(0);
      const uint32_t up = (uint32_t)(runMillis() / 1000ULL);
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
      // The cellular signal, only when it is especially weak: a good one is not worth its bytes, and
      // a first part without it says to the server that the signal is not weak, or not known.
      SignalReading signal;
      if (readWeakSignal(signal)) {
        JsonObject sigObj = doc["sig"].to<JsonObject>();
        sigObj["bars"] = signal.bars;
        if (signal.rssi != 0) sigObj["rssi"] = signal.rssi;
        if (signal.rsrp != 0) sigObj["rsrp"] = signal.rsrp;
        if (signal.rsrq != 0) sigObj["rsrq"] = signal.rsrq;
        if (signal.rat[0] != '\0') sigObj["rat"] = (const char *)signal.rat;  // copied
      }
      // The longest time since the last report in which the Notecard did not get through to Notehub
      // although it was due, once that is over (checkNotecardLink()): minutes, the restarts of the
      // Notecard that it took, and the Notecard's own codes for why. Not there when there was none.
      if (gNotecardLink.gapMinutes() > 0) {
        JsonObject linkObj = doc["link"].to<JsonObject>();
        linkObj["gap"] = gNotecardLink.gapMinutes();
        if (gNotecardLink.gapRestarts() > 0) linkObj["rst"] = gNotecardLink.gapRestarts();
        if (gNotecardLink.gapWhy()[0] != '\0') linkObj["why"] = gNotecardLink.gapWhy();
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
      // The server acts on what this block holds, on the list of latched alarms most of all: it
      // clears every tank alarm of this client that the list of a first part does not name. A
      // document that ran out of memory holds a part of what it was given and still
      // serializes, so a report made of one could clear alarms that are on. It is not sent:
      // nothing of it is published, no later part goes out without it, and nothing of the day
      // starts over. The report stays due, and loop() tries it again DAILY_REPORT_RETRY_MS
      // later, until it has been tried DAILY_REPORT_TRIES times. The one that goes out then, or
      // the next day's, has the day's counts in it, and the solar panel's day
      // (finishPanelDay()).
      if (doc.overflowed()) {
        Serial.println(F("Daily report not sent: out of memory for its first part"));
        if (!givenUpBefore) {
          addSerialLog("Daily report not sent: out of memory, trying again");
        }
        gDailyReportGivenUp = true;
        gPanelDayHeldOver = true;
        return;
      }
      // The solar panel's day, into the solar block that appendSolarDataToDaily() made, and after
      // it the charger's. They are the last of the first part's block: all of the block that the
      // server acts on is whole by now, and so is the mark of more parts, and each of the two is
      // taken out again when it does not fit. The document then stays marked as out of memory, and
      // each monitor's entry, which comes after, goes into a later part (appendDailyMonitor()). The
      // panel's day comes first: held over, it would be told as one longer day with the next, and
      // the charger's day loses nothing by that but a day's delay.
      appendPanelDayToDaily(doc, reportEpoch);
      chargerDayHeldOver = !appendChargerDayToDaily(doc, second, up);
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
        } else if (doc.overflowed()) {
          // Out of memory as the first entry of its part (appendDailyMonitor()). The second
          // call above cannot help it: the document is the same one, and stays marked. This
          // report goes without the monitor, whose reading the next one has.
          Serial.println(F("Daily report entry skipped; out of memory"));
          ++leftOutForMemory;
          ++monitorCursor;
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

    doc["m"] = (monitorCursor < eligibleCount);  // more parts follow (its place taken above)
    bool syncNow = (monitorCursor >= eligibleCount);
    bool sent = false;
    const bool safe = publishNote(DAILY_FILE, doc, syncNow, &sent);
    if (part == 0) {
      firstPartSafe = safe;
    }
    queuedAny = queuedAny || safe;
    sentAny = sentAny || sent;
    lastPartSynced = syncNow && sent;
    ++part;
  }

  if (queuedAny) {
    Serial.println(F("Daily report queued"));
  }
  if (leftOutForMemory > 0) {
    char logMsg[64];
    snprintf(logMsg, sizeof(logMsg), "Daily report: %u monitor(s) left out, out of memory", (unsigned)leftOutForMemory);
    addSerialLog(logMsg);
  }
  // The report's last part asks the Notecard for the sync that sends the report at once. A part
  // that expected more to follow did not ask, and when every monitor after it was then left
  // out, or the Notecard did not take the last part, it was the last all the same: the report would
  // wait for the Notecard's next sync of its own, which can be 6 hours away on a solar client. So
  // the sync is asked for here. (Not where the Notecard has no part of it. What waits in the note
  // buffer goes to it later, the last part with a sync. Only where every monitor after those parts
  // was left out as well, for lack of memory, none of them asks: that report goes with the
  // Notecard's next sync of its own, or with the next note that asks for one.)
  if (sentAny && !lastPartSynced) {
    // As before each note above: a request to the Notecard can hold the loop for up to 29
    // seconds (the Notecard library's time limit for a request) while the modem is busy. So the
    // watchdog is kicked after the request too, answered or not. Where no I2C alarm follows
    // (below), the pass can go on to safeSleep() at the end of loop() with no other kick, and
    // safeSleep() kicks first after its first piece of sleep (5 seconds in ECO, 15 in LOW_POWER),
    // with the panel's day written to flash before that as a rule (finishPanelDay()): the
    // watchdog's 30 seconds would run out, and the client restart.
    dfuKickWatchdog();
    J *syncReq = notecard.newRequest("hub.sync");
    if (syncReq == nullptr || !notecard.sendRequest(syncReq)) {
      Serial.println(F("Daily report: sync request failed; it goes with the Notecard's next sync"));
    }
    dfuKickWatchdog();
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
  // The battery's lowest and highest voltage (solar bvMin/bvMax, battery vMin/vMax) start over
  // too, so that each report covers its own day and not the time since boot: with the first
  // reading made after this report, and until it comes, what was read before stands in. For the
  // battery's vMin/vMax that is the first sample of such a reading, which can come some samples
  // after the report, as those before it can be of an older reading (startBatteryDay()).
  gSolarManager.resetDailyStats();
  startBatteryDay();
  // ... and what the charger's other registers brought, and the longest time without contact with
  // Notehub, unless the part that had them is lost, or went out under the device label, which the server
  // does not take and which has no "chg" (appendChargerDayToDaily()): the faults, the amp hours, the
  // panel's best sweep, the temperatures and "link" then go with the next report. So does the
  // charger's day of a part that had no memory for it.
  const bool taken = firstPartSafe && haveDeviceUid();
  if (taken) {
    gNotecardLink.gapTold();
  }
  // A report without a solar block had nothing of the charger's day that could be lost: that day ends
  // with it whatever became of the part, as it does where no report is made (above).
  if (!solarBlockInDailyReport() || (taken && !chargerDayHeldOver)) {
    gChargerWatch.finishDay();
  } else if (!taken) {
    // What the lost part said of LOAD was said to nobody (charger::Watch::holdDayOver()).
    gChargerWatch.holdDayOver();
  }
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

  // An entry that the document had no memory for is short, or not there at all, and the
  // document serializes all the same: the server would take an entry with its number and no
  // level for an empty tank. It is not counted as sent. Like an entry that does not fit the
  // part it is taken out again. Where the part already holds something (an entry, or the first
  // part's block), sendDailyReport() sends that and tries this monitor once more as the first
  // of the next part, in a new document. An entry that finds no memory as the first of its
  // part is left out of the report: one allocation that fails there is enough. A document that
  // ran out of memory keeps saying so, and takes no entry after that: every monitor from there
  // on goes the same way.
  if (doc.overflowed() || measureJson(doc) > payloadLimit) {
    // The entry that was made here, and not the one before it when none could be made.
    if (!t.isNull()) {
      array.remove(array.size() - 1);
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

// Puts a note into a new note.add request, and gives the request back. Without the memory for all of
// it, or where `payload` does not parse (noteTextBroken()), the request is deleted and nullptr comes
// back, as it does for a `req` that is nullptr: the Notecard may take a request that lacks its file
// or its body all the same, and the note would count as sent.
// (tests/host/note_buffer and tests/host/charger_watch lift this function from this file by name,
// and run it.)
static J *fillNoteRequest(J *req, const char *fileName, const char *payload, bool syncNow) {
  if (!req) {
    return nullptr;
  }
  J *body = nullptr;
  if (JAddStringToObject(req, "file", fileName) && (!syncNow || JAddBoolToObject(req, "sync", true))) {
    body = JParse(payload);
  }
  if (body) {
    JAddItemToObject(req, "body", body);  // frees the body where there is no memory to put it in
  }
  if (!JGetObjectItem(req, "body")) {
    JDelete(req);
    return nullptr;
  }
  return req;
}

// Whether the text of a buffered note is known to be broken, as one is that a failed write cut
// short. JParse() gives nullptr for it, and also where there was no memory for a whole one, which
// can go through at the next try. Where there is no memory for this look either, it is not known.
// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static bool noteTextBroken(const char *payload) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload);
  return error == DeserializationError::EmptyInput || error == DeserializationError::IncompleteInput ||
         error == DeserializationError::InvalidInput;
}

// True once the note is safe: the Notecard took it, or the note buffer in flash did, and
// flushBufferedNotes() sends it later. False when it is lost: there was no memory for it, or
// neither of the two took it. Most callers do not ask, as their next note says the same or more; an
// alarm that is told only once does (sendChargerAlarm()), and the daily report, which ends the
// charger's day (sendDailyReport()). `sent`, when given, says whether the Notecard took it, with
// `syncNow` for a sync at once: a note in the buffer asks for that when it goes out. `keep` asks
// the buffer to keep the note before others where newer notes fill it (NOTE_BUFFER_KEEP_MARK):
// for a note that is told once, and counts as told as soon as the buffer has it.
// (tests/host/charger_watch lifts this function from this file by name, and runs it.)
static bool publishNote(const char *fileName, JsonDocument &doc, bool syncNow, bool *sent, bool keep) {
  if (sent) {
    *sent = false;
  }
  // Build serialized payload once for both live send and buffering
  // fileName is already a plain .qo notefile name (e.g., "telemetry.qo")
  // Cross-device routing is handled by Notehub Routes — no fleet: prefix needed

  // Stamp the schema version and firmware version INTO the document before serialization so it is native to the
  // payload. This guarantees _sv and fv survive the offline flash buffer and flushBufferedNotes()
  // (which re-send the serialized string verbatim) — previously _sv was added to the CJSON
  // body only on the live path and was lost for any buffered/flushed note.
  doc["_sv"] = NOTEFILE_SCHEMA_VERSION;
  doc["fv"] = FIRMWARE_VERSION;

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
    Serial.println(F("publishNote: Notecard unavailable — buffering"));
    const bool buffered = bufferNoteForRetry(fileName, buffer, syncNow, keep);
    if (dynamicBuf) free(dynamicBuf);
    return buffered;
  }

  J *req = notecard.newRequest("note.add");
  if (!req) {
    Serial.println(F("publishNote: newRequest(note.add) returned null"));
    gNotecardFailureCount++;
    const bool buffered = bufferNoteForRetry(fileName, buffer, syncNow, keep);
    if (dynamicBuf) free(dynamicBuf);
    return buffered;
  }

  // _sv is already present in the serialized payload (stamped into doc above), so no
  // post-serialization stamp is needed here.
  req = fillNoteRequest(req, fileName, buffer, syncNow);
  if (!req) {
    Serial.println(F("publishNote: no memory for the whole note.add request — buffering"));
    const bool buffered = bufferNoteForRetry(fileName, buffer, syncNow, keep);
    if (dynamicBuf) free(dynamicBuf);
    return buffered;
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
  bool safe = true;
  J *rsp = notecard.requestAndResponse(req);
  if (rsp) {
    const char *err = JGetString(rsp, "err");
    if (err && err[0] != '\0') {
      Serial.print(F("publishNote: Notecard error: "));
      Serial.println(err);
      notecard.deleteResponse(rsp);
      gNotecardFailureCount++;
      safe = bufferNoteForRetry(fileName, buffer, syncNow, keep);
    } else {
      notecard.deleteResponse(rsp);
      gLastSuccessfulNotecardComm = millis();
      gNotecardFailureCount = 0;
      if (sent) {
        *sent = true;
      }
      flushBufferedNotes();
    }
  } else {
    Serial.println(F("publishNote: requestAndResponse returned null (I2C failure?)"));
    gNotecardFailureCount++;
    safe = bufferNoteForRetry(fileName, buffer, syncNow, keep);
  }
  if (dynamicBuf) free(dynamicBuf);
  return safe;
}

#if defined(FILESYSTEM_AVAILABLE) && (defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED))
// Notes wait in the buffer where no pass failed: loop() makes the next pass (see
// NOTE_FLUSH_RETRY_MS). Where the pass that left them sent notes and stopped at its limit (more can
// go), it is due NOTE_FLUSH_RETRY_MS from now, and the time the next doubles from stays as it is.
// Otherwise it is due twice as long from now as the time before (NOTE_FLUSH_RETRY_MS where none was
// due), NOTE_FLUSH_RETRY_MAX_MS at most.
// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void scheduleNoteFlushRetry(bool moreCanGo) {
  gNoteFlushRetryMovedByNote = false;
  if (moreCanGo && gNoteFlushRetryMs > NOTE_FLUSH_RETRY_MS) {
    gNoteFlushRetryFromMillis = millis() - (gNoteFlushRetryMs - NOTE_FLUSH_RETRY_MS);
    return;
  }
  if (moreCanGo || gNoteFlushRetryMs == 0) {
    gNoteFlushRetryMs = NOTE_FLUSH_RETRY_MS;
  } else if (gNoteFlushRetryMs <= NOTE_FLUSH_RETRY_MAX_MS / 2) {
    gNoteFlushRetryMs *= 2;
  } else {
    gNoteFlushRetryMs = NOTE_FLUSH_RETRY_MAX_MS;
  }
  gNoteFlushRetryFromMillis = millis();
}

// A note was buffered: the next pass is due NOTE_FLUSH_RETRY_MS from now at the latest, unless
// notes bring it forward no more (gNoteFlushRetrySoonPaused), or the wait after a pass that failed
// runs (that wait holds it back until it is over). One that is due sooner stays as it is (notes
// that come often would otherwise put it off for ever), and so does the time the next pass doubles
// from: a note costs one pass at most, and with it one rewrite of the notes the Notecard refuses.
// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void noteFlushRetrySoon() {
  const unsigned long now = millis();
  if (gNoteFlushRetryMs == 0) {
    gNoteFlushRetryMs = NOTE_FLUSH_RETRY_MS;
    gNoteFlushRetryFromMillis = now;
    return;
  }
  if (gNoteFlushRetrySoonPaused) {
    return;
  }
  const unsigned long waited = now - gNoteFlushRetryFromMillis;
  if (waited < gNoteFlushRetryMs && gNoteFlushRetryMs - waited > NOTE_FLUSH_RETRY_MS) {
    gNoteFlushRetryFromMillis = now - (gNoteFlushRetryMs - NOTE_FLUSH_RETRY_MS);
    gNoteFlushRetryMovedByNote = true;
  }
}

// A flush that could not make its pass (a buffer left only in its .tmp could not be put back in
// place, a look at the buffer failed, or the buffer or its rewrite did not open): the notes wait
// where they are. After a pass that failed, its wait starts again, as long as before; otherwise the
// next pass is due twice as long from now as the time before (NOTE_FLUSH_RETRY_MS where none was).
// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void noteFlushNotMade() {
  if (gNoteFlushHoldMs != 0) {
    gNoteFlushFailedMillis = millis();
  } else {
    scheduleNoteFlushRetry(false);
  }
}
#endif

// True when the note is in the buffer. After a write or a close that failed it counts as lost,
// though it can be there all the same: a caller that asks then sends it twice, not never.
// `keep` marks the note as one that the prune keeps before others (NOTE_BUFFER_KEEP_MARK). The
// mark follows the sync flag, which is all that flushBufferedNotes() reads of that field, in this
// firmware and in the releases before it.
static bool bufferNoteForRetry(const char *fileName, const char *payload, bool syncNow, bool keep) {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      Serial.println(F("Warning: Filesystem not available; note dropped"));
      return false;
    }
    // A note waits, and with it any the buffer holds (also where this one cannot be added): loop()
    // makes a pass for them, soon where notes bring it forward.
    noteFlushRetrySoon();
    // A buffer left only in its .tmp goes back in place first: a new buffer beside it would leave
    // the .tmp to be written over by the next flush, or removed at the next start.
    if (!tankalarm_posix_put_tmp_in_place("/cfg/pending_notes.log", "/cfg/pending_notes.tmp")) {
      Serial.println(F("Note buffer cannot be written now; dropping payload"));
      return false;
    }
    FILE *file = fopen("/cfg/pending_notes.log", "a");
    if (!file) {
      Serial.println(F("Failed to open note buffer; dropping payload"));
      return false;
    }
    const char mark[2] = {keep ? NOTE_BUFFER_KEEP_MARK : '\0', '\0'};
    const bool written = fprintf(file, "%s%s\t%c%s\t%s\n", gNoteBufferEndsWhole ? "" : "\n", fileName,
                                 syncNow ? '1' : '0', mark, payload) >= 0;
    const bool closed = fclose(file) == 0;
    const bool buffered = written && closed;
  #else
    File file = LittleFS.open(NOTE_BUFFER_PATH, "a");
    if (!file) {
      Serial.println(F("Failed to open note buffer; dropping payload"));
      return false;
    }
    const size_t before = gNoteBufferEndsWhole ? 0 : 1;  // the end of the last line, which is a broken one
    size_t written = before == 0 ? 0 : file.print('\n');
    written += file.print(fileName);
    written += file.print('\t');
    written += file.print(syncNow ? '1' : '0');
    if (keep) {
      written += file.print((char)NOTE_BUFFER_KEEP_MARK);
    }
    written += file.print('\t');
    written += file.print(payload);
    written += file.print('\n');
    file.close();
    const bool buffered = written == before + strlen(fileName) + strlen(payload) + (keep ? 5 : 4);
  #endif
  Serial.println(buffered ? F("Note buffered for retry") : F("Note buffer failed to take the payload"));
  gNoteBufferEndsWhole = buffered;
  pruneNoteBufferIfNeeded();
  return buffered;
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

// A line of the note buffer, as fgets() reads it, or nullptr: at the buffer's end, and once a read
// of the buffer has failed. What a failed read left is no whole note (the C library hands on the
// part of the line it had), and the file is not read again after it: LittleFS keeps what that read
// left in the file's cache as if it were the block's bytes, and its next read can return them, or
// stop the device. The caller asks ferror() what ended its reading.
// (tests/host/note_buffer lifts this function from this file by name, and runs it, as it does
// bufferNoteForRetry() above.)
#if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
static char *readNoteBufferLine(char *line, size_t lineSize, FILE *src) {
  if (ferror(src) || fgets(line, (int)lineSize, src) == nullptr || ferror(src)) {
    return nullptr;
  }
  return line;
}
#endif

// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void flushBufferedNotes() {
#ifdef FILESYSTEM_AVAILABLE
  if (!gNotecardAvailable) {
    return;
  }
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      gNoteFlushRetryMs = 0;  // no file system (its mount failed at the start): no note waits
      return;
    }
    if (gNoteFlushHoldMs != 0 && (unsigned long)(millis() - gNoteFlushFailedMillis) < gNoteFlushHoldMs) {
      return;  // the last pass left the notes it sent in the buffer: see NOTE_FLUSH_RETRY_MS
    }
    
    // A buffer left only in its .tmp goes back in place first, as the rewrite below writes there.
    if (!tankalarm_posix_put_tmp_in_place("/cfg/pending_notes.log", "/cfg/pending_notes.tmp")) {
      noteFlushNotMade();  // the notes wait where they are
      return;
    }
    errno = 0;
    FILE *src = fopen("/cfg/pending_notes.log", "r");
    if (!src) {
      if (errno == ENOENT) {
        // No buffer (the looks before this open went through, so that is believed): no note
        // waits, and none that is buffered from now on is held back by a wait, nor kept from
        // bringing a pass forward.
        gNoteFlushHoldMs = 0;
        gNoteFlushRetryMs = 0;
        gNoteFlushRetryMovedByNote = false;
        gNoteFlushRetrySoonPaused = false;
      } else {
        noteFlushNotMade();
      }
      return;
    }
    
    FILE *tmp = fopen("/cfg/pending_notes.tmp", "w");
    if (!tmp) {
      fclose(src);
      noteFlushNotMade();
      return;
    }
    gNoteBufferEndsWhole = false;
    
    bool wroteFailures = false;
    bool sentNote = false;
    bool stoppedAtCap = false;
    uint8_t flushCount = 0;
    char lineBuffer[NOTE_REPLAY_LINE_MAX];  // sized to the max publishable payload (see define)
    while (readNoteBufferLine(lineBuffer, sizeof(lineBuffer), src) != nullptr) {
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
        while (readNoteBufferLine(lineBuffer, sizeof(lineBuffer), src) != nullptr) {
          fprintf(tmp, "%s", lineBuffer);
        }
        wroteFailures = true;
        stoppedAtCap = true;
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

      // Without the memory for the whole request the note waits for the next pass, as it does when
      // the Notecard does not take it. One whose text is broken would wait for ever, and is dropped.
      J *req = fillNoteRequest(notecard.newRequest("note.add"), fileName, payload, syncNow);
      if (!req && noteTextBroken(payload)) {
        continue;
      }

      J *addRsp = req ? notecard.requestAndResponse(req) : nullptr;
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
        } else {
          sentNote = true;
        }
        notecard.deleteResponse(addRsp);
      }
    }
    
    // The notes that were not sent are all in the rewrite only when the buffer was read to its
    // end (a read that fails also ends the loop above, at once: see readNoteBufferLine()), every
    // write of them went through, and the close did, which is when they reach the flash.
    const bool readAll = (ferror(src) == 0);
    fclose(src);
    const bool tmpWritten = (ferror(tmp) == 0);
    // A call that failed on a read of the folder is not followed at once by one that changes the
    // folder (see "A file left only in its .tmp" in TankAlarm_Platform.h), and the close of the
    // rewrite is such a call: it writes the file's entry there. A write can fail on a read of the
    // folder (LittleFS reads the folders when it looks for a free block), so after a write that
    // failed the folder is looked at before the close. A read of the buffer that failed is no
    // such call (LittleFS reads a file's bytes through the file's own buffer, and its view of the
    // folder stays as it was). What follows it depends on the rewrite:
    //  - Nothing was written to it in this pass: it is closed first. Its close then writes no
    //    data, and at most the file's entry: where a .tmp with bytes was there before this pass
    //    (one that is new, or was empty, is closed without a write). That entry goes into the
    //    folder as the call before left LittleFS's view of it, so a look that failed before the
    //    close would be the very call that close must not follow.
    //  - Notes were written to it: the folder is looked at first. The close then begins by
    //    writing them out, for which LittleFS drops what it holds of the folder and reads it
    //    anew, so a look that failed does not harm it. And reads of the flash that fail tend to
    //    come together: the look takes the next one, which would otherwise fall into that write's
    //    search for a free block (after a search that failed LittleFS can hand out a block that
    //    is in use).
    // After a read or a close that failed the folder is looked at before anything is removed or
    // renamed, unless a look before the close and the close itself both went through. Where the
    // last of these looks fails too, this pass changes nothing more: the buffer stays, and the
    // next pass writes over the .tmp. (After a look that failed the rewrite is closed all the
    // same: its stream has to be freed.)
    const bool lookCalledFor = !tmpWritten || (!readAll && wroteFailures);
    const bool lookedBeforeClose = !lookCalledFor || tankalarm_posix_path_state("/cfg/pending_notes.log") != -1;
    const bool tmpClosed = (fclose(tmp) == 0);
    const bool tmpWhole = tmpClosed && tmpWritten;
    // In the buffer's place a rewrite that lacks notes would lose them.
    const bool lacksNotes = !readAll || (wroteFailures && !tmpWhole);
    const bool mayChange = ((readAll || lookCalledFor) && lookedBeforeClose && tmpClosed) || tankalarm_posix_path_state("/cfg/pending_notes.log") != -1;
    // Once the wait between the passes has grown to its longest it takes that place all the same,
    // as every rewrite did before, and the notes that it lacks go with it: a read or a write that
    // keeps failing holds none for ever. (A rename or a removal that keeps failing is not given up:
    // the buffer then stays, and the notes a pass sends go out again with the next, until a start.)
    // The wait tells how long the passes have left their notes in the buffer, not why: after
    // renames that failed for that long, the first rewrite that lacks notes is taken as well.
    const bool givenUp = lacksNotes && mayChange && gNoteFlushHoldMs >= NOTE_FLUSH_RETRY_MAX_MS;
    
    bool taken = false;  // the buffer no longer holds the notes this pass sent
    if (!mayChange || (lacksNotes && !givenUp)) {
      // The buffer stays as it is, and the notes this pass sent go out again with the next one:
      // twice rather than not at all.
      if (mayChange) {
        remove("/cfg/pending_notes.tmp");
      }
      Serial.println(F("WARNING: note buffer rewrite failed; buffer kept"));
    } else if (wroteFailures) {
      // Atomic rename — LittleFS handles overwrite; do NOT remove() first
      if (rename("/cfg/pending_notes.tmp", "/cfg/pending_notes.log") != 0) {
        Serial.println(F("WARNING: note buffer rename failed"));
        // tmp file preserved for recovery; original .log may still exist
      } else {
        taken = true;
      }
    } else {
      // All notes sent successfully — remove both files. (The .tmp only once the buffer is gone:
      // a call that failed is not followed by one that changes the folder, and beside a buffer
      // that stays the .tmp is written over by the next pass, or removed at the next start.)
      taken = (remove("/cfg/pending_notes.log") == 0);
      if (taken) {
        remove("/cfg/pending_notes.tmp");
      }
    }
    if (givenUp && taken) {
      // Said once it is done: where the rename or the removal failed, the buffer still holds them.
      Serial.println(F("WARNING: note buffer rewrite failed at the longest wait; the notes it lacks are given up"));
    }
    if (taken) {
      gNoteFlushHoldMs = 0;
      if (sentNote) {
        gNoteFlushRetrySoonPaused = false;
      } else if (gNoteFlushRetryMovedByNote) {
        // A note brought the pass forward since it was set, and this pass, the next after that
        // note, sent none: the Notecard refuses notes as they come. Each would bring a pass that
        // rewrites the buffer, so notes bring passes forward no more until a pass sends one, or no
        // note waits.
        gNoteFlushRetrySoonPaused = true;
      }
      if (wroteFailures) {
        // Notes are left in the buffer: more than one pass sends, or notes the Notecard refused.
        scheduleNoteFlushRetry(sentNote && stoppedAtCap);
      } else {
        gNoteFlushRetryMs = 0;  // none
        gNoteFlushRetryMovedByNote = false;
        gNoteFlushRetrySoonPaused = false;
      }
    } else {
      gNoteFlushFailedMillis = millis();
      if (gNoteFlushHoldMs == 0) {
        gNoteFlushHoldMs = NOTE_FLUSH_RETRY_MS;
      } else if (gNoteFlushHoldMs <= NOTE_FLUSH_RETRY_MAX_MS / 2) {
        gNoteFlushHoldMs *= 2;
      } else {
        gNoteFlushHoldMs = NOTE_FLUSH_RETRY_MAX_MS;
      }
      Serial.print(F("Note buffer flush did not complete; next flush in "));
      Serial.print(gNoteFlushHoldMs / 60000UL);
      Serial.println(F(" min"));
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
    gNoteBufferEndsWhole = false;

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

      // As above: kept where there was no memory for the whole request, dropped where its text is
      // broken.
      J *req = fillNoteRequest(notecard.newRequest("note.add"), fileName, payload, syncNow);
      if (!req && noteTextBroken(payload)) {
        continue;
      }

      J *addRsp = req ? notecard.requestAndResponse(req) : nullptr;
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

// The flush that loop() makes by itself, for notes that wait in the buffer (NOTE_FLUSH_RETRY_MS):
// a client that publishes nothing for a long time would otherwise keep them until it next does.
// While the wait after a pass that left the notes it sent in the buffer runs, none is made (that
// wait also holds back the flushes that a publish and the Notecard's return make); once it is over,
// one is. Where no pass failed, one is made when the retry for the notes that wait is due. Without
// the Notecard none is made, and the pass stays due until it is back: millis() starts again from 0
// after 49.7 days, and a pass due for longer would seem to wait again. A flush that could not make
// its pass sets when the next is due (noteFlushNotMade()); one that finds no buffer ends the wait
// and the retry, and one with no file system the retry.
// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void flushBufferedNotesAfterWait() {
#if defined(FILESYSTEM_AVAILABLE) && (defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED))
  if (gNoteFlushHoldMs != 0) {
    if ((unsigned long)(millis() - gNoteFlushFailedMillis) < gNoteFlushHoldMs) {
      return;  // the wait is not over
    }
  } else if (gNoteFlushRetryMs == 0 || (unsigned long)(millis() - gNoteFlushRetryFromMillis) < gNoteFlushRetryMs) {
    return;  // no retry is due
  }
  if (!gNotecardAvailable) {
    if (gNoteFlushHoldMs != 0) {
      gNoteFlushFailedMillis = millis() - gNoteFlushHoldMs;
    } else {
      gNoteFlushRetryFromMillis = millis() - gNoteFlushRetryMs;
    }
    return;
  }
  flushBufferedNotes();
#endif
}

// (tests/host/note_buffer lifts this function from this file by name, and runs it.)
static void pruneNoteBufferIfNeeded() {
#ifdef FILESYSTEM_AVAILABLE
  #if defined(ARDUINO_OPTA) || defined(ARDUINO_ARCH_MBED)
    if (!mbedFS) {
      return;
    }
    
    // The buffer is read here to be written back, so the folder is looked at before the buffer is
    // opened. The call before this one is the write or the close of the note that was added (see
    // bufferNoteForRetry()), and right after a call that failed LittleFS can show the next one the
    // folder as it was one change earlier (see "A file left only in its .tmp" in
    // TankAlarm_Platform.h): the open would then read the buffer as it was before its last note,
    // with no error, and a rewrite made from it would put that older buffer in the buffer's
    // place. The look uses that up, whatever it answers. Where the look fails too, nothing is
    // opened: the buffer is left for the next note's prune.
    if (tankalarm_posix_path_state("/cfg/pending_notes.log") == -1) {
      return;
    }
    FILE *file = fopen("/cfg/pending_notes.log", "r");
    if (!file) {
      return;
    }
    
    // -1 when the size cannot be told, also after a read that failed (the C library reads the file
    // to make a seek): the buffer is then left for the next note's prune.
    long size = tankalarm_posix_file_size(file);
    
    if (size <= NOTE_BUFFER_MAX_BYTES) {
      fclose(file);
      return;
    }
    
    size_t targetSize = NOTE_BUFFER_MAX_BYTES > NOTE_BUFFER_MIN_HEADROOM ? (NOTE_BUFFER_MAX_BYTES - NOTE_BUFFER_MIN_HEADROOM) : (NOTE_BUFFER_MAX_BYTES / 2);
    if (targetSize == 0) {
      targetSize = NOTE_BUFFER_MAX_BYTES / 2;
    }
    // What stays: the newest notes, from the first one with which the buffer is down to
    // targetSize (a note that begins exactly where that is reached stays), and before them the
    // notes that their senders asked to keep (NOTE_BUFFER_KEEP_MARK): the newest
    // NOTE_BUFFER_KEPT_BYTES of those that would else go, NOTE_BUFFER_KEPT_NOTES of them at most.
    // The room that these take, the newest notes give up, so that the buffer is down to
    // targetSize after every prune and the next one comes no sooner than without them.
    // The buffer is read from its start for it, note by note, as far as the first of the newest
    // that stay (keepFrom): the file was opened just now, and the look at its size left its place
    // at the start.
    static_assert((long)NOTE_BUFFER_KEPT_BYTES * 2 <=
                      (NOTE_BUFFER_MAX_BYTES > NOTE_BUFFER_MIN_HEADROOM
                           ? (long)NOTE_BUFFER_MAX_BYTES - (long)NOTE_BUFFER_MIN_HEADROOM
                           : (long)NOTE_BUFFER_MAX_BYTES / 2),
                  "NOTE_BUFFER_KEPT_BYTES: at most half of what a prune of the note buffer leaves");
    static_assert(NOTE_BUFFER_KEPT_BYTES >= NOTE_REPLAY_LINE_MAX,
                  "NOTE_BUFFER_KEPT_BYTES: room for the longest note that the buffer can hold");
    struct KeptNote {
      long at;      // where the note's line begins
      long length;  // with the line's end
    };
    KeptNote kept[NOTE_BUFFER_KEPT_NOTES + 1];
    size_t keptCount = 0;
    long keptBytes = 0;
    long keepFrom = -1;
    long pos = 0;
    long lineStart = 0;
    long tabAt = -1;      // the line's first tab: the sync flag follows it, and then the mark
    bool marked = false;  // the line has the mark, and its field has nothing after it
    for (;;) {
      if (pos == lineStart && (size - pos) + keptBytes <= (long)targetSize) {
        keepFrom = pos;
        break;
      }
      char ch;
      if (fread(&ch, 1, 1, file) != 1) {
        break;  // the buffer's end, or a read that failed
      }
      if (tabAt < 0) {
        if (ch == '\t') {
          tabAt = pos;
        }
      } else if (pos == tabAt + 2) {
        marked = (ch == NOTE_BUFFER_KEEP_MARK);
      } else if (pos == tabAt + 3 && ch != '\t') {
        marked = false;
      }
      ++pos;
      if (ch == '\n') {
        // (A line that is longer than all the room for kept notes is none of them: it would push
        // out every one before it, and then go itself. No note is that long.)
        if (marked && pos - lineStart <= NOTE_BUFFER_KEPT_BYTES) {
          kept[keptCount].at = lineStart;
          kept[keptCount].length = pos - lineStart;
          keptBytes += kept[keptCount].length;
          ++keptCount;
          // The oldest give way to it: more notes than are kept, or more than their room.
          while (keptCount > NOTE_BUFFER_KEPT_NOTES || keptBytes > NOTE_BUFFER_KEPT_BYTES) {
            keptBytes -= kept[0].length;
            --keptCount;
            for (size_t i = 0; i < keptCount; ++i) {
              kept[i] = kept[i + 1];
            }
          }
        }
        lineStart = pos;
        tabAt = -1;
        marked = false;
      }
    }
    // The buffer's end with no note at which it is down to targetSize: its last line alone is
    // longer than what can stay, and goes. (Reads that end before the size that was told of the
    // buffer are no such end.)
    if (keepFrom < 0 && pos == size) {
      keepFrom = size;
    }
    // Back to the first of the kept notes. With none of them the place is keepFrom already, and
    // nothing is sought.
    bool placed = keepFrom >= 0 && !ferror(file);
    if (placed && keptCount > 0) {
      placed = fseek(file, kept[0].at, SEEK_SET) == 0;
      pos = kept[0].at;
    }
    // A read of the buffer that failed, in looking for the notes that stay or in the seek, or a
    // seek that says no: the file is not read again after it (see readNoteBufferLine()). The buffer
    // stays as it is, and the next note's prune trims it. It is not removed: none of its notes is
    // sent yet, and the newest is the one that bufferNoteForRetry() has just called safe, so that
    // its sender does not try it again (an alarm of the solar charger, see sendChargerAlarm()).
    if (!placed || ferror(file)) {
      fclose(file);
      Serial.println(F("Failed to copy note buffer"));
      return;
    }

    FILE *tmp = fopen("/cfg/pending_notes.tmp", "w");
    if (!tmp) {
      fclose(file);
      return;
    }
    gNoteBufferEndsWhole = false;

    bool writeError = false;
    bool copied = false;  // something was written to the rewrite
    // The kept notes first, in their order: what lies between them, as far as keepFrom, is left
    // out. (With no kept note the place is keepFrom, and this loop reads nothing.)
    size_t next = 0;
    while (pos < keepFrom) {
      char ch;
      if (fread(&ch, 1, 1, file) != 1) {
        break;  // a read that failed, or the buffer ends before its size said so
      }
      if (next < keptCount && pos >= kept[next].at) {
        if (fwrite(&ch, 1, 1, tmp) != 1) {
          writeError = true;
          break;
        }
        copied = true;
        if (pos + 1 == kept[next].at + kept[next].length) {
          ++next;
        }
      }
      ++pos;
    }

    // Then the newest notes, where the kept ones are whole before them (short of keepFrom, a read
    // or a write of those failed: nothing more is read or written then). Use buffered copy for
    // better performance
    char copyBuffer[256];
    size_t bytesRead;
    long newestBytes = 0;  // what was copied of them
    while (pos == keepFrom && !ferror(file) && (bytesRead = fread(copyBuffer, 1, sizeof(copyBuffer), file)) > 0) {
      if (fwrite(copyBuffer, 1, bytesRead, tmp) != bytesRead) {
        writeError = true;
        break;
      }
      copied = true;
      newestBytes += (long)bytesRead;
    }

    // A read that fails ends the copy like the end of the buffer does, and what was copied
    // reaches the flash in fclose(): the rewrite holds the notes only when neither went wrong.
    // Nor does it where the reads ended, with no error, before the size that was told of the
    // buffer, among the kept notes or among the newest: what such a rewrite lacks is the
    // buffer's end, and with it the note that bufferNoteForRetry() has just called safe.
    const bool readAll = (ferror(file) == 0) && pos + newestBytes >= size;
    fclose(file);
    // As in flushBufferedNotes(): after a write that failed the folder is looked at before the
    // close of the rewrite. After a read of the buffer that failed it is looked at before that
    // close where something was copied to the rewrite, and the rewrite is closed first where
    // nothing was. After a read or a close that failed the folder is looked at before the .tmp
    // is removed, unless a look before the close and the close itself both went through.
    // A .tmp that stays is written over by the next rewrite.
    const bool lookCalledFor = writeError || (!readAll && copied);
    const bool lookedBeforeClose = !lookCalledFor || tankalarm_posix_path_state("/cfg/pending_notes.log") != -1;
    const bool tmpClosed = (fclose(tmp) == 0);

    if (writeError || !readAll || !tmpClosed) {
      if (((readAll || lookCalledFor) && lookedBeforeClose && tmpClosed) || tankalarm_posix_path_state("/cfg/pending_notes.log") != -1) {
        remove("/cfg/pending_notes.tmp");
      }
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

    // As above: the notes that begin at startOffset or after it stay, and a buffer that cannot be
    // trimmed now stays as it is. (The notes that their senders asked to keep have no place
    // before the others here: this branch is for boards without the mbed file calls, which no
    // check of this repository builds, and it trims by age alone.)
    if (!file.seek(startOffset > 0 ? startOffset - 1 : 0)) {
      file.close();
      Serial.println(F("Failed to copy note buffer"));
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
    gNoteBufferEndsWhole = false;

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
  // CL-4: server commands carry the routing field "_target". Route #2 delivers to that device and
  // normally strips it; if it survives, it must still name this device (a sensor number means
  // nothing on another client).
  if (!doc["_target"].isNull()) {
    const char *routedUid = doc["_target"].as<const char*>();
    if (routedUid && routedUid[0] != '\0' && strcmp(routedUid, gDeviceUID) != 0) {
      Serial.print(F("Relay command not for this device (_target: "));
      Serial.print(routedUid);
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

  // Clear Relay (S-T01/CL-4): { "relay_reset_sensor_number": k } names the sensor by its stable number
  // (the config "number", the "k" in every note). It is a complete command and wins over
  // relay/state in the same note. The legacy "relay_reset_sensor" carried the dashboard's list
  // position, which is not a monitor slot, so it is logged and never acted on.
  {
    RelayCommand cmd;
    switch (relayClassifyCommand(doc.as<JsonObjectConst>(), cmd)) {
      case RELAY_CMD_RESET_BY_NUMBER:
        clearRelaysForSensorNumber(cmd.sensorNumber);
        return;
      case RELAY_CMD_RESET_INVALID:
        logRelayClearLine("Clear Relay: relay_reset_sensor_number is not a whole number 1-255 - ignored");
        return;
      case RELAY_CMD_RESET_LEGACY_IGNORED:
        logRelayClearLine("Clear Relay by list position (relay_reset_sensor) ignored - update the server");
        return;
      case RELAY_CMD_NONE:
        break;  // relay/state command: unchanged path below
    }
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
static void checkRelayMomentaryTimeout(unsigned long now) {
  for (uint8_t r = 0; r < MAX_RELAYS; r++) {
    if (!gRelayRuntime[r].active) continue;
    
    uint8_t monIdx = gRelayRuntime[r].ownerMonitor;
    uint32_t elapsedMs = now - gRelayRuntime[r].activatedAt;
    
    bool expired = false;
    const char *reason = nullptr;
    bool hasOwner = (monIdx < gConfig.monitorCount);
    
    if (hasOwner) {
      const MonitorConfig &cfg = gConfig.monitors[monIdx];
      
      // Check momentary mode timeout
      if (cfg.relayMode == RELAY_MODE_MOMENTARY) {
        uint16_t seconds = cfg.relayMomentarySeconds[r];
        if (seconds == 0) {
          seconds = DEFAULT_RELAY_MOMENTARY_SECONDS;
        }
        uint32_t durationMs = (uint32_t)seconds * 1000UL;
        if (elapsedMs >= durationMs) {
          expired = true;
          reason = "momentary timeout";
        }
      }
      
      // Check manual-reset safety timeout (relayMaxOnSeconds or custom duration)
      if (!expired && (cfg.relayMode == RELAY_MODE_MANUAL_RESET || gRelayRuntime[r].source == RELAY_SRC_MANUAL)) {
        uint32_t limit = gRelayRuntime[r].customDurationSec;
        if (limit == 0) limit = cfg.relayMaxOnSeconds;
        if (limit > 0) {
          uint32_t elapsedSec = elapsedMs / 1000UL;
          if (elapsedSec >= limit) {
            expired = true;
            reason = "safety max-on timeout";
          }
        }
      }
    } else if (gRelayRuntime[r].source == RELAY_SRC_MANUAL && gRelayRuntime[r].customDurationSec > 0) {
      // Ownerless manual relay with explicit duration — still honor the timeout
      uint32_t elapsedSec = elapsedMs / 1000UL;
      if (elapsedSec >= gRelayRuntime[r].customDurationSec) {
        expired = true;
        reason = "manual duration timeout";
      }
    }
    
    if (expired) {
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

static void logRelayClearLine(const char *line) {
  Serial.println(line);
  addSerialLog(line);  // server-visible serial log; 160-byte entries, every line here is shorter
}

// Clear Relay for sensor number k (S-T01/CL-4). Numbers belong to this client, so k is resolved here and
// never forwarded; a monitor bound to another client's relays is released by resetRelayForMonitor,
// which asks the server to forward relay/state OFF to that client (queued only: not confirmed and not
// retried; C-A02 retries, C-T02 confirms). Local tracking is cleared either way, so the log line says
// "off-requested" rather than "released" for a remote binding (relayClearLogWord). Nothing is
// actuated unless exactly one monitor has number k. C-A02 replaces resetRelayForMonitor's body behind
// this function; C-T02 reports the returned result to the server.
static void logRelayClearOutcome(uint8_t sensorNumber, const RelayClearOutcome &o) {
  char line[160];
  if (o.resolve == RELAY_RESOLVE_OK) {
    const MonitorConfig &cfg = gConfig.monitors[o.slot];
    const RelayScope scope = relayScopeOf(cfg.relayMask, cfg.relayTargetClient, gDeviceUID);
    snprintf(line, sizeof(line), "Clear Relay sensor #%u -> monitor %u (%s): %s, active 0x%X, binding %s%s",
             (unsigned)sensorNumber, (unsigned)o.slot, cfg.name, relayClearLogWord(o.result, scope),
             (unsigned)o.activeMask,
             scope == RELAY_SCOPE_NONE ? "none" : (scope == RELAY_SCOPE_LOCAL ? "local" : "remote "),
             scope == RELAY_SCOPE_REMOTE ? cfg.relayTargetClient : "");
  } else {
    snprintf(line, sizeof(line), "Clear Relay sensor #%u: %s - nothing changed",
             (unsigned)sensorNumber, relayClearResultName(o.result));
  }
  logRelayClearLine(line);
}

static RelayClearResult clearRelaysForSensorNumber(uint8_t sensorNumber) {
  uint8_t numbers[MAX_MONITORS];
  const uint8_t count = (gConfig.monitorCount < MAX_MONITORS) ? gConfig.monitorCount : MAX_MONITORS;
  for (uint8_t i = 0; i < count; ++i) {
    numbers[i] = gConfig.monitors[i].sensorIndex;
  }
  // relayClearSensorNumber (TankAlarm_RelayCommand.h) is the host-tested step; this supplies the side
  // effects. resetRelayForMonitor's body is unchanged (C-A02 replaces it).
  const RelayClearOutcome o = relayClearSensorNumber(
      numbers, count, sensorNumber,
      [](uint8_t slot) { return getMonitorActiveRelayMask(slot); },
      [sensorNumber](const RelayClearOutcome &out) { logRelayClearOutcome(sensorNumber, out); },
      [](uint8_t slot) { resetRelayForMonitor(slot); });
  return o.result;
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
// to prevent button-mashing from spamming Notehub. The press also starts the
// firmware update watch (startUpdateWatch()), so a firmware update that the
// sync brings is applied within about a minute of the Notecard having it.

static void initializeUserButton() {
#ifdef BTN_USER
  pinMode(BTN_USER, INPUT_PULLUP);
  gUserButtonInitialized = true;
  gUserButtonLastState = false;
  gUserButtonChangeTime = 0;
  gUserButtonLastSyncTime = 0;
  Serial.println(F("USER button enabled (press to force hub.sync and look for a firmware update)"));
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
      // Started before the Notecard is asked for anything: one that does not answer now can
      // answer at a later look, and may already hold an update.
      startUpdateWatch(now);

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

#ifdef BTN_USER
// Starts the firmware update watch (see gUpdateWatchOn), or starts it over when it is on, with
// its first look due at once.
static void startUpdateWatch(unsigned long now) {
  gUpdateWatchOn = true;
  gUpdateWatchStart = now;
  gUpdateWatchLastLook = now - UPDATE_WATCH_LOOK_MS;  // as if the last look were a minute ago
  Serial.print(F("  Looking for a firmware update now and each minute for "));
  Serial.print(UPDATE_WATCH_MS / 60000UL);
  Serial.println(F(" min"));
}
#endif

// The firmware update watch, called by loop() in each pass, in any power state, ahead of the
// hourly and the daily check. When a look is due, the Notecard answers and no update is being
// staged, it looks, and applies an update that it finds (enableDfuMode(), which restarts the
// client once the update is staged and comes back when that fails). The watch ends there either
// way: a staging that fails is not tried again each minute. (It has told the Notecard to stop the
// update, so as a rule Notehub has to send it again before another press or check finds it.)
// A look is due a minute after the last one, and once more in the first pass after the watch's
// time is up, its last look: that one finds an update that the Notecard got ready after the look
// before, which in CRITICAL_HIBERNATE can be close to 5 minutes before it (the client wakes only
// that often there, and the watch does not wake it more). The watch ends at its last look, and
// without it when the Notecard does not answer in that pass.
static void runUpdateWatch(unsigned long now) {
  if (!gUpdateWatchOn) {
    return;
  }
  const bool timeUp = (now - gUpdateWatchStart >= UPDATE_WATCH_MS);
  if (!timeUp && now - gUpdateWatchLastLook < UPDATE_WATCH_LOOK_MS) {
    return;
  }
  if (gDfuInProgress || !gNotecardAvailable) {
    if (timeUp) {
      gUpdateWatchOn = false;
      Serial.println(F("USER button: update watch ended, no last look (Notecard unavailable)"));
    }
    return;  // tried again in the next pass
  }
  gUpdateWatchLastLook = now;
  // The look stands for the check that loop() makes in this power state, which counts its time
  // from it once the watch has ended: the hourly one in NORMAL and ECO, the daily one in LOW_POWER
  // and CRITICAL_HIBERNATE. So that check does not look again in the pass in which the watch ends
  // (after a staging that failed it would find the same update and try it a second time). While
  // the watch is on, loop() holds both checks.
  if (gPowerState <= POWER_STATE_ECO) {
    gLastDfuCheckMillis = now;
  } else {
    gLastDailyDfuCheckMillis = now;
  }
  dfuKickWatchdog();  // QSPI blacklist mount + dfu.status query can be slow
  checkForFirmwareUpdate();
  if (gDfuUpdateAvailable) {
    gUpdateWatchOn = false;
    Serial.println(F("USER button: applying available firmware update (MCUboot)..."));
    addSerialLog("USER button: applying firmware update");
    enableDfuMode();
  } else if (timeUp) {
    gUpdateWatchOn = false;
    Serial.println(F("USER button: no firmware update found, update watch ended"));
  }
}

// ----------------------------------------------------------------------------
// Service window: temporarily switch the Notecard to continuous mode so any
// inbound notes that arrive during the window are delivered immediately.
// Used by the USER button to give a field tech a service window of
// SERVICE_WINDOW_DURATION_MS to push config changes from the server without
// waiting on the periodic inbound interval. No-op on grid clients (already
// continuous) and in low-power states (don't burn battery for convenience).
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
    // The Notecard may have taken it and its answer been lost, and with no window open nothing
    // would end its continuous mode: its intervals are not known, so followPowerStateWithNotecard()
    // sets periodic mode at them a hold later.
    gNotecardInboundMinutes = 0;
    gNotecardOutboundMinutes = 0;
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

  // Restore periodic mode (matching configureNotecardHubMode logic for solar), at the intervals
  // of the power state as it is now. Where this request fails, followPowerStateWithNotecard() sets
  // periodic mode a hold later, as the Notecard's intervals are then not known.
  int inboundSet = 0;
  int outboundSet = 0;
  if (gNotecardAvailable) {
    J *req = notecard.newRequest("hub.set");
    if (req) {
      const int inboundMinutes = notecardInboundMinutes(gPowerState);
      const int outboundMinutes = notecardOutboundMinutes(gPowerState);
      JAddStringToObject(req, "mode", "periodic");
      JAddIntToObject(req, "outbound", outboundMinutes);
      JAddIntToObject(req, "inbound", inboundMinutes);
      if (notecard.sendRequest(req)) {
        inboundSet = inboundMinutes;
        outboundSet = outboundMinutes;
      }
    }
  }
  gNotecardInboundMinutes = inboundSet;
  gNotecardOutboundMinutes = outboundSet;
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
//
// The same file brings the server's requests for the solar charger's own log ("Read charger log"
// on its page, and by itself after a restart of its own): answerChargerLogRequest().
#define TELEMETRY_REQUEST_COOLDOWN_MS 30000UL  // ignore duplicate requests within 30s
#define TELEMETRY_REQUESTS_PER_POLL 4          // how many that wait are taken at one look

// All that wait, not one: the next look is an hour away on a solar client, and a request for the log
// would hold up one for a reading by that long. A second one for a reading is let go by the cooldown.
static void pollForTelemetryRequests() {
  for (uint8_t n = 0; n < TELEMETRY_REQUESTS_PER_POLL && takeTelemetryRequest(); ++n) {
    dfuKickWatchdog();  // each took two requests to the Notecard, and up to a whole round of notes
  }
  answerChargerLogRequest();
}

// Takes the next request that waits. False where there is none.
static bool takeTelemetryRequest() {
  J *req = notecard.newRequest("note.get");
  if (!req) return false;

  JAddStringToObject(req, "file", TELEMETRY_REQUEST_FILE);
  // Peek without deleting — delete only after the request has been honored.

  J *rsp = notecard.requestAndResponse(req);
  if (!rsp) return false;

  J *body = JGetObject(rsp, "body");
  if (!body) {
    notecard.deleteResponse(rsp);
    return false;
  }

  const char *request = JGetString(body, "request");
  bool handled = (request && strcmp(request, "telemetry") == 0);
  if (request && strcmp(request, chargerlog::REQUEST) == 0) {
    Serial.println(F("Charger log request received from server"));
    addSerialLog("Server requested the charger log");
    // One answer for all that ask, by the time of the first: a request an hour would else put it off for ever.
    if (!gChargerLogAsked) {
      gChargerLogAsked = true;
      gChargerLogAskedMillis = millis();
    }
  }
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
  return true;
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
static float measureVinDividerVoltage() {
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

// Reads the divider (measureVinDividerVoltage()) and keeps what it read in gVinVoltage, its last
// reading, which getEffectiveBatteryVoltage() takes. Each call is a reading (gVinReadCount): the
// battery's day tells by the count whether gVinVoltage was read since the last daily report
// (batteryReadSinceDayStart()).
static float readVinDividerVoltage() {
  gVinVoltage = measureVinDividerVoltage();
  ++gVinReadCount;
  return gVinVoltage;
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
