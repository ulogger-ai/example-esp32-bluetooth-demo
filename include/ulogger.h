#ifndef ULOGGER_H
#define ULOGGER_H

/**
 * @file ulogger.h
 * @brief Public API for uLogger library
 *
 * This header contains the public API, types, and function prototypes for uLogger.
 * Include this file in your application code. Do not modify this file.
 * 
 * For configuration settings, see ulogger_config.h
 */

#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include "ulogger_mem.h"
#include "ulogger_config.h"
#include "ulogger_debug_modules.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Debug Level Definitions
// ============================================================================

/**
 * Standard debug levels (ascending severity)
 */
enum ULOGGER_DEBUG_LEVEL {
    ULOG_DEBUG = 0,      // Detailed debug information
    ULOG_INFO,           // General information
    ULOG_WARNING,        // Warning conditions
    ULOG_ERROR,          // Error conditions
    ULOG_CRITICAL,       // Critical failures
    ULOG_METRIC,         // Metric data (always persisted to NV)
    ULOG_INVALID         // Invalid/unused level
};

// Module mask sentinel for "always log, regardless of configured module flags".
// Pass as the debug_module argument to ulogger_log().
#ifndef ULOG_ALWAYS
#define ULOG_ALWAYS 0x80000000u
#endif

// ============================================================================
// Public API Types
// ============================================================================

/**
 * @brief Configuration structure for flags and level
 */
typedef struct {
    uint32_t flags;   // Debug module flags (bitfield)
    uint8_t level;    // Minimum log level threshold
} ulogger_flags_level_t;

typedef enum {
    ULOGGER_STACK_TYPE_MSP = 0,
    ULOGGER_STACK_TYPE_PSP = 1
} ulogger_stack_type_t;

/**
 * @brief Configuration structure for uLogger system (for crash handler)
 */
typedef struct {
    void((*fault_reboot_cb)(uint8_t cause));  // callback to execute after a crash is captured; cause is one of ULOGGER_CRASH_CAUSE
    const void*(*stack_top_address_cb)(ulogger_stack_type_t stack_type);  // Top of stack for crash dumps
    ulogger_flags_level_t flags_level; // Flags and level configuration
    const ulogger_mem_ctl_block_t *mcb_param; // Memory control block array
    uint32_t mcb_len;           // Size of the memory control block array in BYTES -- sizeof(array), not an element count
    uint16_t pretrigger_log_count; // Number of pretrigger logs to keep in buffer. An error-level log, a
                                   // failed assert or a captured fault writes that many to NV whatever
                                   // their level or module.
    uint8_t *pretrigger_buffer;  // Pointer to pretrigger buffer (user-allocated). Platform ports
                                 // keep it across a restart: see "Platform Ports (ESP32)" below.
    uint16_t pretrigger_buffer_size; // Size of pretrigger buffer in bytes

    // Timestamp configuration
    uint32_t (*get_tick)(void);    // User-provided callback returning current tick count (raw hardware ticks)
    uint32_t tick_rate_hz;         // Tick rate in Hz (e.g. 32768 for a 32.768 kHz RTC)
    uint64_t (*get_epoch_us)(void); // Optional callback returning current Unix epoch time in microseconds (UTC), sampled at the
                                    // same instant as get_tick() at report-generation time. NULL/unregistered means the cloud
                                    // ingestion side falls back to its own receive-time approximation for absolute timestamps.

    // Crash dump header metadata
    uint32_t application_id;        // Application identifier
    const char *git_hash;           // Git commit hash (max 40 chars)
    const char *device_type;        // Device type string (max 64 chars)
    const char *device_serial;      // Device serial number (max 64 chars)
    const char *version_string;     // Firmware version string (max 64 chars)
} ulogger_config_t;

// ============================================================================
// Public API Functions
// ============================================================================

/**
 * @brief Initialize the uLogger system
 * @param config Pointer to uLogger configuration structure
 * @return true on success; false if config is NULL, or if mcb_param was supplied
 *         but the memory layer refused it (see ulogger_mem_init's note on
 *         mcb_len). In the latter case RAM logging is still initialised and
 *         usable -- only the non-volatile store is unavailable -- so a caller
 *         may choose to continue.
 *
 * This function must be called once during application initialization before
 * using any logging functions. It initializes the memory subsystem, pretrigger
 * buffer, and crash dump infrastructure.
 */
bool ulogger_init(ulogger_config_t *config);

/**
 * @brief Main logging function
 * @param debug_module Bit mask indicating the module (0x01-0x80000000)
 * @param debug_level Log level (use ULOGGER_DEBUG_LEVEL enum values)
 * @param fmt Printf-style format string
 * @param ... Variable arguments matching the format string
 */
void ulogger_log(uint32_t debug_module, uint8_t debug_level, const char *fmt, ...);

/**
 * @brief va_list form of ulogger_log()
 *
 * Identical frame, filtering and format-string handling to ulogger_log(); the
 * arguments are supplied as a va_list instead, so logging can be forwarded from
 * a wrapper or deferred to a worker thread. A va_list does not outlive the call
 * that created it, so deferral means packaging the arguments at the call site and
 * rebuilding a va_list when draining (e.g. Zephyr's cbpprintf_external()).
 *
 * fmt must still point at the original format string literal: the frame stores
 * its address, and the cloud decoder resolves it from the ELF.
 *
 * As with vprintf(), ap is consumed; the caller still owns it and must va_end() it.
 *
 * @param debug_module Bit mask indicating the module (0x01-0x80000000)
 * @param debug_level Log level (use ULOGGER_DEBUG_LEVEL enum values)
 * @param fmt Printf-style format string
 * @param ap Arguments matching the format string
 */
void ulogger_vlog(uint32_t debug_module, uint8_t debug_level, const char *fmt, va_list ap);

/**
 * @brief Set the flags and level configuration
 * @param flags_level Pointer to flags/level configuration structure
 * 
 * @note Before calling this function, you must initialize the memory subsystem
 *       by calling ulogger_mem_init() with your memory control block configuration.
 *       Example:
 *       @code
 *       ulogger_mem_init(ulogger_mem_ctl_block, sizeof(ulogger_mem_ctl_block));
 *       @endcode
 */
void ulogger_set_flags_level(ulogger_flags_level_t *flags_level);

/**
 * @brief Clear all logs in non-volatile memory
 */
void ulogger_clear_nv_logs(void);

/**
 * @brief Freeze the current NV log contents as the payload for one transfer.
 *
 * Call before ulogger_get_nv_log_usage() and
 * ulogger_read_nv_logs_with_header() so the reported size, the buffer header
 * and the trailing gap all describe the same snapshot. Frames logged after this
 * call are excluded from the transfer and survive ulogger_consume_nv_logs().
 *
 * @return Total transfer size (header + log data + trailer), or 0 if empty.
 */
uint32_t ulogger_seal_nv_logs_for_transfer(void);

/**
 * @brief Discard the sealed snapshot after it has been delivered.
 *
 * Prefer this over ulogger_clear_nv_logs() on the transfer-complete path:
 * clearing erases the whole region and destroys entries written while the
 * transfer was in flight. Flash is erased only when the region drains or runs
 * low on free space.
 *
 * @note The consume position lives in RAM, so a reset re-offers everything still
 *       physically present in the region -- which now includes data already
 *       delivered but not yet erased, since the FIFO no longer wipes on every
 *       transfer. Expect duplicate delivery of up to a region's worth of entries
 *       after a reset. That is the deliberate trade for not losing entries
 *       written during the transfer window; a consumer that cannot tolerate
 *       duplicates should de-duplicate on its own side, and cannot rely on tick
 *       values to do it because the tick counter restarts at 0 on reset.
 */
void ulogger_consume_nv_logs(void);

/**
 * @brief Report NV log-store statistics
 *
 * Diagnostics for an integration that wants to see how the log store is
 * behaving. Any pointer may be NULL.
 *
 * @param pending_bytes  Bytes not yet consumed by a completed transfer
 * @param write_offset   Current append position within the region
 * @param dropped_bytes  Cumulative bytes of log data that passed the level
 *                       filter but never reached the consumer. Counts both
 *                       causes: space reclaimed without room to relocate the
 *                       retained tail (typically a region with no usable
 *                       erase_granularity, so only a whole-region erase is
 *                       available), and frames the region had no room for -- or
 *                       the device refused to program -- at write time. Frames
 *                       discarded by the level/module filter are deliberate and
 *                       are not counted. Non-zero means log data was lost.
 *                       Resets to 0 on ulogger_init().
 */
void ulogger_get_nv_stats(uint32_t *pending_bytes, uint32_t *write_offset,
                          uint32_t *dropped_bytes);

/**
 * Size in bytes of the buffer header serialized by ulogger_read_nv_logs_with_header(),
 * i.e. the number of leading bytes in that function's output before the raw log data
 * begins. Use this to size a fixed/static header-only buffer instead of hardcoding a
 * byte count -- it's kept in sync with the header actually emitted by this build of
 * the library, so it updates automatically across wire-format version bumps.
 */
#define ULOGGER_BUFFER_HEADER_SIZE 25

/**
 * @brief Get current non-volatile log buffer usage in bytes
 * @return Total bytes needed for transmission (header + log data), or 0 if no logs
 *
 * @note This function returns the total size required for buffer allocation when using
 *       ulogger_read_nv_logs_with_header(). The returned size includes both the header
 *       (ULOGGER_BUFFER_HEADER_SIZE bytes) and the actual log data.
 */
uint32_t ulogger_get_nv_log_usage(void);

/**
 * @brief Get the size of the core dump stored in non-volatile memory
 * @return Size of the core dump in bytes, or 0 if no valid dump exists
 */
uint32_t ulogger_get_core_dump_size(void);

/**
 * @brief Why the crash dump handler was entered
 *
 * Recorded in every crash dump so that a capture taken from a non-fault context is not
 * indistinguishable from a genuine CPU fault. A watchdog early-warning interrupt that branches
 * into the fault handler, for instance, leaves the fault status registers clear, which is only
 * weak evidence of what happened; this says so outright.
 *
 * ULOGGER_CRASH_CAUSE_FAULT is the default and is what a dump reports unless
 * ulogger_crash_set_cause() is called.
 */
enum ULOGGER_CRASH_CAUSE {
    ULOGGER_CRASH_CAUSE_FAULT    = 0,  // CPU took a fault
    ULOGGER_CRASH_CAUSE_WATCHDOG = 1,  // hardware watchdog early-warning interrupt
    ULOGGER_CRASH_CAUSE_ASSERT   = 2,  // failed assertion
    ULOGGER_CRASH_CAUSE_APP_WDG  = 3,  // application-level liveness check
};

/**
 * @brief Record why the crash dump handler is about to be entered
 *
 * Call this immediately before branching to HardFault_Handler from a non-fault context, such as a
 * watchdog early-warning ISR. The value is written into the next crash dump and then reset to
 * ULOGGER_CRASH_CAUSE_FAULT, so it can never be applied to a later genuine fault. It also starts
 * at ULOGGER_CRASH_CAUSE_FAULT after every reset.
 *
 * The same value is passed to fault_reboot_cb() once the dump is written, so an application that
 * reboots differently for a watchdog than for a fault does not have to track the reason itself.
 *
 * @param cause One of ULOGGER_CRASH_CAUSE
 */
void ulogger_crash_set_cause(uint8_t cause);

/**
 * @brief Read NV logs with header prepended, with support for chunked reads
 *
 * The complete output is a logical stream composed of the buffer header
 * (ULOGGER_BUFFER_HEADER_SIZE bytes) followed by the raw NV log data. Applications
 * that cannot hold the entire stream in RAM can call this function repeatedly,
 * advancing read_offset by the number of bytes returned each time, until 0 is returned.
 *
 * @param dest         Destination buffer to write into
 * @param max_bytes    Maximum bytes to write to dest
 * @param session_token Session identifier included in the header (only relevant while
 *                     the header is still being read, i.e. read_offset < header size)
 * @param read_offset  Byte offset into the logical stream [header | log data] to start
 *                     reading from. Pass 0 on the first call.
 * @return Number of bytes written to dest, or 0 if no logs available or read_offset
 *         is at/past the end of the stream.
 * 
 * @note Call ulogger_get_nv_log_usage() to obtain the total stream length.
 */
uint32_t ulogger_read_nv_logs_with_header(void *dest, uint32_t max_bytes, uint32_t session_token, uint32_t read_offset);

/**
 * @brief Read raw NV log data, without the buffer header or trailer
 * @param dest      Destination buffer
 * @param max_bytes Capacity of dest
 * @return Bytes written to dest, or 0 if there is nothing to read
 *
 * Legacy path. Prefer ulogger_read_nv_logs_with_header(): the seal/consume
 * cycle is built around it, and only it emits the trailing-gap trailer the
 * consumer needs to place the batch in time.
 *
 * @note Bounded by the snapshot taken by ulogger_seal_nv_logs_for_transfer(),
 *       the same as the with_header variant, so mixing the two cannot read past
 *       what was sealed. With no seal outstanding it returns everything pending.
 *       It does not advance the read position -- call ulogger_consume_nv_logs()
 *       once the data is safely delivered.
 */
uint32_t ulogger_read_nv_logs(void *dest, uint32_t max_bytes);

/**
 * @brief Flush the pretrigger logs to NV memory
 * 
 * Call this function to ensure all buffered logs in the pretrigger buffer (RAM) are
 * written to non-volatile memory before reading or transmitting logs. This is typically
 * called before ulogger_get_nv_log_usage() and ulogger_read_nv_logs_with_header().
 * 
 * Only logs that pass the current level and module filter are written; the rest are
 * dropped, as they would have been when they aged out of the buffer.
 * 
 * @note This function should be called before attempting to read logs for transmission
 *       to ensure all recent logs are persisted to NV memory.
 */
void ulogger_flush_pretrigger_to_nv(void);

// ============================================================================
// Platform Ports (ESP32)
// ============================================================================
//
// Everything in this section exists only in the platform-port libraries
// (libULogger_xtensa_esp32.a, libULogger_xtensa_esp32s3.a, libULogger_riscv32_esp.a).
// There the platform's own panic handler captures the core dump -- ESP-IDF's
// espcoredump writes it to the coredump partition -- instead of the library's
// Cortex-M fault handler, so fault_reboot_cb, stack_top_address_cb and
// ulogger_crash_set_cause() are unused and the ULOGGER_MEM_TYPE_STACK_TRACE region
// is not needed.
//
// The RISC-V library is soft-float (ilp32): it links on the chips without an FPU
// (ESP32-C2/C3/C6/H2), not on those ESP-IDF builds as ilp32f such as the ESP32-P4.
//
// Nothing flushes the RAM pretrigger buffer to non-volatile memory from the
// platform's panic handler, as the Cortex-M fault handler does. The next
// ulogger_init() does it instead, if the buffer survived the restart:
//  - Place pretrigger_buffer in memory the restart does not clear (__NOINIT_ATTR
//    under ESP-IDF). Otherwise the logs still in it at a panic are lost. A power
//    loss loses them either way.
//  - The library keeps a 36-byte record at the start of the buffer, so the buffer
//    holds that much less. A buffer under 253 bytes is used whole and not recovered.
//  - ulogger_init() writes the recovered frames, so the NV driver has to be ready
//    for writes before it is called. If that write resets the device, the frames
//    are dropped rather than tried again on the next start.
//  - After a fault (ulogger_port_restart_was_fault(), below) what is written is
//    what the fault handler would have written: the newest pretrigger_log_count
//    frames whatever their level or module, and older ones that pass the level and
//    module filter last set before the restart. After any other restart only the
//    frames that pass that filter are written, as ulogger_flush_pretrigger_to_nv()
//    would have before it.
//  - Frames are discarded when application_id or git_hash differ from the build
//    that logged them, since they would decode against the wrong firmware image.
//    git_hash therefore has to change with every build.

/**
 * @brief Reads part of a platform-captured core dump
 * @param offset Byte offset into the dump
 * @param data   Destination buffer
 * @param len    Number of bytes to read
 * @return true on success, false on error
 */
typedef bool (*ulogger_platform_dump_read_t)(uint32_t offset, uint8_t *data, uint32_t len);

/**
 * @brief Offer a core dump captured by the platform for transfer
 *
 * Call after ulogger_init() when the platform reports a stored dump (on ESP-IDF,
 * esp_core_dump_image_get() succeeding). The library reads the dump once through
 * @p read to checksum it and prepares the crash dump header from the metadata in
 * ulogger_config_t; ulogger_get_core_dump_size() and ulogger_read_core_dump() then
 * describe the stream [header | dump] that is published to uLogger Cloud.
 *
 * The header carries the running firmware's git_hash and version_string, not the
 * crashed image's. Only offer a dump the running image produced: after an update
 * or an OTA rollback the stored dump belongs to other firmware and would be
 * decoded against the wrong ELF. On ESP-IDF, compare app_elf_sha256 from
 * esp_core_dump_get_summary() with esp_app_get_elf_sha256() and erase the dump
 * on a mismatch.
 *
 * Every call first withdraws whatever was on offer, so after a false return
 * nothing is. The dump itself stays in the platform's storage and can be
 * offered again.
 *
 * @param len  Dump length in bytes. Pass 0 to withdraw the dump once it has been
 *             delivered and erased.
 * @param read Reader for the dump; must stay valid until the dump is withdrawn
 * @return true if the dump is now on offer; false if len is 0, read is NULL,
 *         ulogger_init() has not run, or a read failed
 */
bool ulogger_platform_core_dump_set(uint32_t len, ulogger_platform_dump_read_t read);

/**
 * @brief Read the core dump on offer, with support for chunked reads
 *
 * The complete output is the crash dump header followed by the platform's dump.
 * Call repeatedly, advancing read_offset by the number of bytes returned, until 0
 * is returned.
 *
 * @param dest        Destination buffer to write into
 * @param max_bytes   Maximum bytes to write to dest
 * @param read_offset Byte offset into the stream to start reading from
 * @return Number of bytes written to dest, or 0 if there is no dump or read_offset
 *         is at/past the end of the stream. A short count that is not the end of
 *         the stream means the platform reader failed.
 *
 * @note Call ulogger_get_core_dump_size() to obtain the total stream length.
 */
uint32_t ulogger_read_core_dump(void *dest, uint32_t max_bytes, uint32_t read_offset);

/**
 * @brief Enter / leave the critical section that guards the RAM log buffer
 *
 * Implemented by the application. The pair must nest, and must be usable from
 * every context that logs. On ESP-IDF a portMUX spinlock does both:
 * @code
 * static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
 * void ulogger_port_enter_critical(void) { portENTER_CRITICAL_SAFE(&lock); }
 * void ulogger_port_exit_critical(void)  { portEXIT_CRITICAL_SAFE(&lock); }
 * @endcode
 *
 * @note This protects the pretrigger buffer only, as the interrupt mask does on
 *       Cortex-M. The non-volatile store is not re-entrant: call the logging and
 *       transfer API from one task, or serialize the callers.
 */
void ulogger_port_enter_critical(void);
void ulogger_port_exit_critical(void);

/**
 * @brief Whether the restart that just happened followed a fault
 *
 * Implemented by the application. ulogger_init() calls it once, when it finds
 * pretrigger logs left from before the restart, to decide whether they are the
 * lead-up to a fault (kept whatever their level) or were simply buffered at a
 * planned restart (kept only if they pass the level and module filter). On
 * ESP-IDF:
 * @code
 * bool ulogger_port_restart_was_fault(void) {
 *     switch (esp_reset_reason()) {
 *         case ESP_RST_PANIC: case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT:
 *         case ESP_RST_WDT: case ESP_RST_BROWNOUT: case ESP_RST_CPU_LOCKUP:
 *             return true;
 *         default:
 *             return false;
 *     }
 * }
 * @endcode
 */
bool ulogger_port_restart_was_fault(void);

// ============================================================================
// Application-Provided Functions
// ============================================================================

/**
 * @brief Read data from non-volatile memory
 * 
 * This function must be implemented by the user application to read data from
 * non-volatile memory (e.g., Flash, EEPROM, or persistent storage).
 * 
 * @param address Starting address in non-volatile memory to read from
 * @param data Pointer to buffer where read data will be stored
 * @param size Number of bytes to read
 * @return true on success, false on error
 */
bool ulogger_nv_mem_read(uint32_t address, uint8_t *data, uint32_t size);

/**
 * @brief Write data to non-volatile memory
 * 
 * This function must be implemented by the user application to write data to
 * non-volatile memory (e.g., Flash, EEPROM, or persistent storage).
 * 
 * @param address Starting address in non-volatile memory to write to
 * @param data Pointer to buffer containing data to write
 * @param size Number of bytes to write
 * @return true on success, false on error
 */
bool ulogger_nv_mem_write(uint32_t address, const uint8_t *data, uint32_t size);

/**
 * @brief Erase a region of non-volatile memory
 * 
 * This function must be implemented by the user application to erase a region
 * of non-volatile memory (e.g., Flash sector erase). The implementation should
 * erase all data in the specified address range, preparing it for new writes.
 * 
 * @param address Starting address of the region to erase
 * @param size Size of the region to erase in bytes
 * @return true on success, false on error
 */
bool ulogger_nv_mem_erase(uint32_t address, uint32_t size);

/**
 * @brief Register a local log callback
 * 
 * This function allows the user to register a callback function that will be
 * called whenever a log message is generated. The callback receives the format
 * string and the variable argument list, allowing the user to handle log
 * messages in a custom manner (e.g., printing to a console or storing in a
 * custom buffer).
 * 
 * @param callback Pointer to the callback function to register
 */
void register_local_log_callback(void (*callback)(uint32_t debug_module, uint8_t debug_level, const char *fmt, va_list args));

/**
 * @brief Assert failure handler — logs file/line and triggers a core dump
 *
 * This function is called by the ULOGGER_ASSERT() macro when the assertion
 * condition evaluates to false. It logs the file name and line number at
 * ULOG_CRITICAL level, then captures a full core dump.
 *
 * @param file Source file name (provided by __FILE__)
 * @param line Source line number (provided by __LINE__)
 *
 * @note This function does not return.
 */
void ulogger_assert_fail(const char *file, int line);

// ============================================================================
// Metric API
// ============================================================================

/**
 * @brief Record a named metric value.
 *
 * @param name   Metric name string (no spaces, no '=')
 * @param type   f = float/double,  i = signed integer,  u = unsigned integer
 * @param value  The metric value expression
 *
 * Example:
 * @code
 *   ULOGGER_METRIC("battery_mv", f, voltage);
 *   ULOGGER_METRIC("rssi",       i, rssi_dbm);
 *   ULOGGER_METRIC("packets_rx", u, rx_count);
 * @endcode
 */
void ulogger_metric_f(const char *name, double value);
void ulogger_metric_i(const char *name, int32_t value);
void ulogger_metric_u(const char *name, uint32_t value);

#define ULOGGER_METRIC(name, type, value)  ulogger_metric_##type((name), (value))

/**
 * @brief Emit a heartbeat metric.
 *
 * Records that the device is alive. The platform uses heartbeat presence to
 * determine which devices are currently active.
 *
 * Required: call at least once per day. Calling more often is fine.
 *
 * Expands to a single ulogger_log() call with a literal format string and
 * no runtime arguments, producing a 6-byte payload (plus frame header).
 */
#define ulogger_heartbeat() \
    ulogger_log(ULOG_ALWAYS, ULOG_METRIC, "metric_heartbeat=1")

/**
 * @brief Assert macro that logs file/line and captures a core dump on failure
 *
 * Usage:
 * @code
 * ULOGGER_ASSERT(ptr != NULL);
 * ULOGGER_ASSERT(index < MAX_SIZE);
 * @endcode
 *
 * When the condition is false, the macro logs the assertion location and
 * triggers CrashCatcher to produce a core dump for post-mortem analysis.
 */
#define ULOGGER_ASSERT(cond) \
    do { if (!(cond)) { ulogger_assert_fail(__FILE__, __LINE__); } } while (0)

#ifdef __cplusplus
}
#endif

#endif // ULOGGER_H
