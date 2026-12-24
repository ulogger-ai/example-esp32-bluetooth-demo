#ifndef ULOGGER_CONFIG_H
#define ULOGGER_CONFIG_H

/**
 * @file ulogger_config.h
 * @brief User configuration settings for uLogger
 *
 * This file contains all user-configurable settings for the uLogger library.
 * Modify these definitions to match your application requirements and hardware.
 */

// ============================================================================
// Debug Module Definitions (USER-DEFINED)
// ============================================================================

/**
 * Define your debug modules using the X-macro pattern.
 * Each entry: X(NAME, bit_position)
 * - NAME: Module identifier (will generate NAME_MODULE enum value)
 * - bit_position: Bit position (0-31) for the module flag
 */
#define ULOGGER_DEBUG_MODULE_LIST(X) \
  X(MAIN,   0) \
  X(SYSTEM, 1) \
  X(COMM,   2) \
  X(SENSOR, 3) \
  X(POWER,  4)

// ULOGGER TODO:
// Application ID from your uLogger cloud account.
#define APPLICATION_ID        12345
#define ULOGGER_DEVICE_TYPE   "uLogger_esp32_bt_example"  // This must match in bt_example.json

// ============================================================================
// Non-Volatile Memory Configuration (USER-DEFINED)
// ============================================================================

/**
 * Label of the flash partition that holds the binary logs. It must exist in
 * partitions.csv; the whole partition is given to uLogger.
 *
 * Core dumps are not stored by uLogger on ESP32: ESP-IDF writes them to the
 * "coredump" partition and the firmware hands them over after the reboot.
 */
#define ULOGGER_LOG_PARTITION_LABEL   "ulog"

#endif // ULOGGER_CONFIG_H
