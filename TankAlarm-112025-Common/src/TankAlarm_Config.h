/**
 * TankAlarm_Config.h
 * 
 * Fleet-wide default configuration for TankAlarm 112025.
 * These values are used when no JSON config is available or as fallbacks.
 * 
 * IMPORTANT: All clients in your fleet should use the SAME Product UID.
 * Site-specific settings (site name, sensors, etc.) are configured via JSON.
 * 
 * Copyright (c) 2025 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_CONFIG_H
#define TANKALARM_CONFIG_H

// ============================================================================
// Blues Notehub Configuration (Fleet-Wide)
// ============================================================================

// Product UID - SAME for all TankAlarm clients in your deployment
// Each project (.ino) must define DEFAULT_PRODUCT_UID before including this header.
// Format: com.company.product:project
// Example: #define DEFAULT_PRODUCT_UID "com.senax.tankalarm112025"

// ============================================================================
// Default Sampling Configuration
// ============================================================================

// Default sampling interval in seconds (30 minutes)
// Used when no JSON config is loaded yet
#ifndef DEFAULT_SAMPLE_INTERVAL_SEC
#define DEFAULT_SAMPLE_INTERVAL_SEC 1800
#endif

// Minimum change threshold (in each monitor's own measurement unit) required
// before a non-baseline telemetry.qo note is published. Applies universally to
// every sensor interface and object type — inches for liquid level, psi for
// pressure, rpm for engines, gpm for flow, etc.
//
// 0 = change-based telemetry DISABLED for that monitor. The client publishes
// only the boot baseline note and then the scheduled daily.qo report; alarms
// still publish to alarm.qo unconditionally.
#ifndef DEFAULT_LEVEL_CHANGE_THRESHOLD
#define DEFAULT_LEVEL_CHANGE_THRESHOLD 0.0f
#endif

// ============================================================================
// Default Daily Report Configuration
// ============================================================================

// Default daily report time (5:00 AM local time)
#ifndef DEFAULT_REPORT_HOUR
#define DEFAULT_REPORT_HOUR 5
#endif

#ifndef DEFAULT_REPORT_MINUTE
#define DEFAULT_REPORT_MINUTE 0
#endif

// ============================================================================
// Inbound Polling Intervals
// ============================================================================

// Solar-powered devices check for updates less frequently to save power
#ifndef SOLAR_INBOUND_INTERVAL_MINUTES
#define SOLAR_INBOUND_INTERVAL_MINUTES 60  // 1 hour for solar
#endif

// Solar-powered devices sync outbound less frequently to save power
#ifndef SOLAR_OUTBOUND_INTERVAL_MINUTES
#define SOLAR_OUTBOUND_INTERVAL_MINUTES 360  // 6 hours for solar
#endif

// ============================================================================
// I2C Recovery Configuration
// ============================================================================

// Number of consecutive Notecard failures before attempting I2C bus recovery
#ifndef I2C_NOTECARD_RECOVERY_THRESHOLD
#define I2C_NOTECARD_RECOVERY_THRESHOLD 10
#endif

// Number of consecutive Notecard request failures before entering offline mode
#ifndef NOTECARD_FAILURE_THRESHOLD
#define NOTECARD_FAILURE_THRESHOLD 5
#endif

// Number of consecutive loop iterations (dual failure) before attempting bus recovery
#ifndef I2C_DUAL_FAIL_RECOVERY_LOOPS
#define I2C_DUAL_FAIL_RECOVERY_LOOPS 30
#endif

// Number of consecutive loop iterations (dual failure) before forcing watchdog reset
#ifndef I2C_DUAL_FAIL_RESET_LOOPS
#define I2C_DUAL_FAIL_RESET_LOOPS 120
#endif

// Number of consecutive current-loop-only failures (all sensors) before bus recovery
#ifndef I2C_SENSOR_ONLY_RECOVERY_THRESHOLD
#define I2C_SENSOR_ONLY_RECOVERY_THRESHOLD 10
#endif

// Maximum number of I2C read retries per channel in readCurrentLoopMilliamps()
#ifndef I2C_CURRENT_LOOP_MAX_RETRIES
#define I2C_CURRENT_LOOP_MAX_RETRIES 3
#endif

// Number of startup I2C bus scan attempts when expected devices are missing
#ifndef I2C_STARTUP_SCAN_RETRIES
#define I2C_STARTUP_SCAN_RETRIES 3
#endif

// Delay (ms) between startup scan retry attempts
#ifndef I2C_STARTUP_SCAN_RETRY_DELAY_MS
#define I2C_STARTUP_SCAN_RETRY_DELAY_MS 2000
#endif

// Maximum backoff multiplier for sensor-only I2C recovery (powers of 2)
#ifndef I2C_SENSOR_RECOVERY_MAX_BACKOFF
#define I2C_SENSOR_RECOVERY_MAX_BACKOFF 8
#endif

// Maximum total sensor-only recovery attempts before circuit breaker trips.
// With exponential backoff (1×, 2×, 4×, 8×, 8×), 5 attempts spans ~310 loops.
// Resets to 0 when sensors recover. Prevents infinite recovery on dead hardware.
#ifndef I2C_SENSOR_RECOVERY_MAX_ATTEMPTS
#define I2C_SENSOR_RECOVERY_MAX_ATTEMPTS 5
#endif

// Minimum cooldown between relay commands (ms).
// Prevents rapid toggling from stale queued Notes or route replays.
#ifndef RELAY_COMMAND_COOLDOWN_MS
#define RELAY_COMMAND_COOLDOWN_MS 5000UL
#endif

// Maximum backoff interval for Notecard health checks (ms)
// Health check interval starts at 5 min, doubles after each failure,
// and caps at this value. Resets to 5 min on successful recovery.
#ifndef NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS
#define NOTECARD_HEALTH_CHECK_MAX_INTERVAL_MS 4800000UL  // 80 minutes
#endif

// Base interval for Notecard health checks (ms)
#ifndef NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS
#define NOTECARD_HEALTH_CHECK_BASE_INTERVAL_MS 300000UL  // 5 minutes
#endif

// Wire library timeout (ms) for I2C transactions.
// Prevents indefinite blocking if SDA/SCL lines are physically disconnected
// mid-transaction.  Applied via Wire.setTimeout() after every Wire.begin().
// v2.0.46: raised 25->50ms. This is the NOTECARD/global timeout; the Notecard clock-stretches
// SCL up to ~25ms during sync (FUTURE_3.3.3), so 25ms was marginal. The A0602 (which does NOT
// clock-stretch) uses its own shorter A0602_WIRE_TIMEOUT_MS scoped around its transactions.
#ifndef I2C_WIRE_TIMEOUT_MS
#define I2C_WIRE_TIMEOUT_MS 50
#endif

// 24-hour I2C error count threshold that triggers an alarm note
#ifndef I2C_ERROR_ALERT_THRESHOLD
#define I2C_ERROR_ALERT_THRESHOLD 50
#endif

// ============================================================================
// 4-20 mA Current Loops
// ============================================================================

// The currents that count as a reading. The client takes a current outside them for a fault, and
// the server works a level out from every current inside them.

// Below this current the loop is treated as broken or disconnected (live-zero fault). A healthy
// transmitter never drives below ~3.8 mA; 3.6 mA leaves margin for sampling noise.
#ifndef CURRENT_LOOP_FAULT_MA
#define CURRENT_LOOP_FAULT_MA 3.6f
#endif

// Above this current a reading is rejected as a fault. A healthy transmitter goes little past its
// 20 mA full scale; a value above ~21 mA (e.g. a raw 0xFFFF read that scales to 25 mA, or a
// near-full-scale garbage frame) is an I2C or loop fault, not a real reading.
#ifndef CURRENT_LOOP_OVER_RANGE_MA
#define CURRENT_LOOP_OVER_RANGE_MA 21.0f
#endif

// ============================================================================
// Opta Inputs I1 to I8 as Analog Inputs
// ============================================================================

// The voltage at the terminal that the highest reading stands for. The board divides the input
// by 0.3034 and measures that against 3.3 V (Arduino's own figures for the Opta), so it is
// 3.3 V / 0.3034 = 10.88 V, not the 10 V that the input is made for. The datasheet gives the
// inputs an accuracy of 5 %: for a board that was measured, its own figure can be set here.
#ifndef OPTA_ANALOG_FULL_SCALE_VOLTS
#define OPTA_ANALOG_FULL_SCALE_VOLTS 10.877f
#endif

// The resistance of an input to minus in kOhm (datasheet). It matters as soon as a resistor
// stands in front of the input: it is then in parallel with the lower resistor of a divider.
#ifndef OPTA_ANALOG_INPUT_KOHM
#define OPTA_ANALOG_INPUT_KOHM 8.9f
#endif

#endif // TANKALARM_CONFIG_H
