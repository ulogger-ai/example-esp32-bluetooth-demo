#ifndef APP_H
#define APP_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "ulogger.h"

// ---------------------------------------------------------------------------
// Application events
//
// uLogger's non-volatile log store is not re-entrant, so every call into the
// logging and transfer API is made from one task. Everything else -- the BLE
// host task, timers, the button interrupt -- posts an event to that task.
// ---------------------------------------------------------------------------
typedef enum {
  APP_EVT_BLE_CONNECTED,
  APP_EVT_BLE_DISCONNECTED,
  APP_EVT_BLE_ACK,
  APP_EVT_BLE_LOG_CONFIG,
  APP_EVT_TRANSFER_TICK,
  APP_EVT_LOG_CONFIG_REVERT,
  APP_EVT_BUTTON,
} app_event_type_t;

typedef struct {
  app_event_type_t type;
  union {
    uint16_t conn_handle;   // APP_EVT_BLE_CONNECTED
    uint16_t ack_offset;    // APP_EVT_BLE_ACK
    struct {                // APP_EVT_BLE_LOG_CONFIG
      uint8_t  level;
      uint32_t flags;
      uint32_t timeout_seconds;
    } log_config;
  };
} app_event_t;

bool app_post_event(const app_event_t *evt);
bool app_post_event_from_isr(const app_event_t *evt);

// flash_driver.c: points the uLogger config at the log partition
bool init_flash(ulogger_config_t *config);

// core_dump.c: hands a core dump saved by ESP-IDF to uLogger for transfer
void core_dump_offer(void);
void core_dump_delivered(void);

// ble_gatt.c
bool ble_gatt_init(const uint8_t *config_payload, size_t config_len);
uint16_t ble_gatt_max_notify_len(uint16_t conn_handle);
bool ble_gatt_notify_log_data(uint16_t conn_handle, const uint8_t *data, uint16_t len);
bool ble_gatt_notify_core_dump_data(uint16_t conn_handle, const uint8_t *data, uint16_t len);

// logging.c
void init_local_logging(void);
void log_local(const char *format, ...);
void generate_init_logs_local(void);
void generate_test_logs(void);

// button_led.c
void init_button_led(void);
void handle_button_event(void);

#endif // APP_H
