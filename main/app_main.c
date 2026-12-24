/***************************************************************************//**
 * @file
 * @brief Core application logic.
 *
 * Sets up uLogger on top of ESP-IDF and runs the application task: the single
 * task that logs, moves logs and core dumps to the BLE host, and applies log
 * configuration pushed from uLogger Cloud.
 ******************************************************************************/
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "app.h"
#include "ble_transfer.h"
#include "git_config.h"
#include "ulogger.h"

#if APPLICATION_ID == 12345
#error "APPLICATION_ID has not been configured"
#endif

#define APP_TASK_STACK_SIZE   4096
#define APP_EVENT_QUEUE_LEN   16
#define TRANSFER_TICK_MS      2000

static QueueHandle_t app_event_queue;

// ---------------------------------------------------------------------------
// Log config: saved defaults and revert timer
// ---------------------------------------------------------------------------
static ulogger_flags_level_t saved_default_flags_level;
static esp_timer_handle_t config_revert_timer;

// ============================================================================
// ULogger Configuration
// ============================================================================

#define PRETRIG_BUF_SIZE 300
// Not zeroed at startup, so it survives the reboot that follows a panic. On the
// next boot uLogger writes the most recent lines still in it to flash, whatever
// their level, as its fault handler does on other chips.
static __NOINIT_ATTR uint8_t pretrigger_buf[PRETRIG_BUF_SIZE];

static char device_serial[13]; // "AABBCCDDEEFF" + null

static uint32_t get_tick_ms(void)
{
  return (uint32_t)(esp_timer_get_time() / 1000);
}

// fault_reboot_cb and stack_top_address_cb stay unset: on ESP32 the crash is
// captured and the reboot performed by ESP-IDF's panic handler (see core_dump.c).
static ulogger_config_t config = {
    .flags_level = {
        .flags = 0xFFFFFFFF,  // Enable all modules initially
        .level = ULOG_ERROR,  // Store errors, plus the pretrigger logs before them
    },
    .pretrigger_log_count = 5,
    .pretrigger_buffer = pretrigger_buf,
    .pretrigger_buffer_size = PRETRIG_BUF_SIZE,

    .get_tick = get_tick_ms,
    .tick_rate_hz = 1000,

    // Crash dump header metadata
    .application_id = APPLICATION_ID,
    .git_hash = GIT_HASH,
    .device_type = ULOGGER_DEVICE_TYPE,
    .device_serial = device_serial,
    .version_string = GIT_VERSION,
};

// ---------------------------------------------------------------------------
// Event posting (any task / ISR -> application task)
// ---------------------------------------------------------------------------

bool app_post_event(const app_event_t *evt)
{
  return xQueueSend(app_event_queue, evt, 0) == pdTRUE;
}

bool app_post_event_from_isr(const app_event_t *evt)
{
  BaseType_t woken = pdFALSE;
  bool sent = xQueueSendFromISR(app_event_queue, evt, &woken) == pdTRUE;
  portYIELD_FROM_ISR(woken);
  return sent;
}

static void post_event_timer_callback(void *arg)
{
  const app_event_t evt = {.type = (app_event_type_t)(uintptr_t)arg};
  app_post_event(&evt);
}

static esp_timer_handle_t create_event_timer(app_event_type_t type, const char *name)
{
  const esp_timer_create_args_t args = {
      .callback = post_event_timer_callback,
      .arg = (void *)(uintptr_t)type,
      .name = name,
  };
  esp_timer_handle_t timer = NULL;
  ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
  return timer;
}

// ---------------------------------------------------------------------------
// Build the config characteristic payload.
//
// Payload layout (mirrors what bluetooth.py expects):
//   Bytes 0-3 : APP_ID (uint32_t little-endian)
//   Bytes 4+  : null-terminated strings in order:
//               device_serial, device_type, git_version, git_hash
// ---------------------------------------------------------------------------
static size_t build_config_payload(uint8_t *buf, size_t buf_size)
{
  size_t pos = 0;

  buf[pos++] = (uint8_t)( APPLICATION_ID        & 0xFFu);
  buf[pos++] = (uint8_t)((APPLICATION_ID >>  8) & 0xFFu);
  buf[pos++] = (uint8_t)((APPLICATION_ID >> 16) & 0xFFu);
  buf[pos++] = (uint8_t)((APPLICATION_ID >> 24) & 0xFFu);

  const char *strings[] = {device_serial, ULOGGER_DEVICE_TYPE, GIT_VERSION, GIT_HASH};
  for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) {
    size_t n = strlen(strings[i]) + 1;  // including the null byte
    if (pos + n <= buf_size) {
      memcpy(buf + pos, strings[i], n);
      pos += n;
    }
  }
  return pos;
}

// ---------------------------------------------------------------------------
// Log config pushed from uLogger Cloud through the Python host
// ---------------------------------------------------------------------------
static void apply_log_config(uint8_t level, uint32_t flags, uint32_t timeout_seconds)
{
  log_local("Log config received: level=%u flags=0x%08lX timeout=%lus",
            level, (unsigned long)flags, (unsigned long)timeout_seconds);
  ulogger_flags_level_t new_cfg = {.flags = flags, .level = level};
  ulogger_set_flags_level(&new_cfg);
  esp_timer_stop(config_revert_timer);
  esp_timer_start_once(config_revert_timer, (uint64_t)timeout_seconds * 1000000ULL);
}

// ---------------------------------------------------------------------------
// Application task: the only task that calls into uLogger
// ---------------------------------------------------------------------------
static void app_task(void *param)
{
  (void)param;
  app_event_t evt;

  generate_init_logs_local();

  while (1) {
    xQueueReceive(app_event_queue, &evt, portMAX_DELAY);

    switch (evt.type) {
      case APP_EVT_BLE_CONNECTED:
        ble_transfer_on_connection_opened(evt.conn_handle);
        break;

      case APP_EVT_BLE_DISCONNECTED:
        ble_transfer_on_connection_closed();
        break;

      // ACK received from the Python host — delegate to the transfer module.
      case APP_EVT_BLE_ACK:
        ble_transfer_handle_ack(evt.ack_offset);
        break;

      case APP_EVT_BLE_LOG_CONFIG:
        apply_log_config(evt.log_config.level, evt.log_config.flags,
                         evt.log_config.timeout_seconds);
        break;

      case APP_EVT_TRANSFER_TICK:
        ble_transfer_timer_tick();
        break;

      case APP_EVT_LOG_CONFIG_REVERT:
        log_local("Log config timeout expired -- reverting to default");
        ulogger_set_flags_level(&saved_default_flags_level);
        break;

      case APP_EVT_BUTTON:
        handle_button_event();
        break;
    }
  }
}

/**************************************************************************//**
 * Application entry point.
 *****************************************************************************/
void app_main(void)
{
  // The Bluetooth controller keeps its calibration data in NVS.
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

  app_event_queue = xQueueCreate(APP_EVENT_QUEUE_LEN, sizeof(app_event_t));
  configASSERT(app_event_queue);

  init_local_logging();

  // The Bluetooth address doubles as the device serial number.
  uint8_t address[6];
  ESP_ERROR_CHECK(esp_read_mac(address, ESP_MAC_BT));
  log_local("Bluetooth Address: %02X:%02X:%02X:%02X:%02X:%02X",
            address[0], address[1], address[2], address[3], address[4], address[5]);
  snprintf(device_serial, sizeof(device_serial), "%02X%02X%02X%02X%02X%02X",
           address[0], address[1], address[2], address[3], address[4], address[5]);

  if (!init_flash(&config)) {
    log_local("Log partition \"%s\" not found -- logs will not be stored", ULOGGER_LOG_PARTITION_LABEL);
  }
  ulogger_init(&config);

  // Snapshot defaults before any cloud config can override them
  saved_default_flags_level = config.flags_level;

  // Pick up the core dump ESP-IDF saved if the previous run crashed.
  core_dump_offer();

  // Populate the config characteristic with device identification
  // so the Python host can read app_id, serial, type and firmware version.
  uint8_t config_payload[128];
  size_t config_len = build_config_payload(config_payload, sizeof(config_payload));
  if (!ble_gatt_init(config_payload, config_len)) {
    log_local("Bluetooth failed to start");
  }

  init_button_led();

  config_revert_timer = create_event_timer(APP_EVT_LOG_CONFIG_REVERT, "log_cfg_revert");
  // Timer for periodic transfer polling
  esp_timer_start_periodic(create_event_timer(APP_EVT_TRANSFER_TICK, "transfer_tick"),
                           TRANSFER_TICK_MS * 1000ULL);

  xTaskCreate(app_task, "ulogger_app", APP_TASK_STACK_SIZE, NULL, 5, NULL);
}
