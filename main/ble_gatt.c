/***************************************************************************//**
 * @file
 * @brief uLogger GATT service and advertising on the NimBLE host.
 *
 * Service and characteristic UUIDs are the ones bluetooth.py looks for.
 * Callbacks here run on the NimBLE host task, so they only post events to the
 * application task and never call uLogger directly.
 ******************************************************************************/
#include <string.h>

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "app.h"

// Advertised name. bluetooth.py finds the device by this name.
#define DEVICE_NAME "uLogger ESP32"

// NimBLE stores 128-bit UUIDs least-significant byte first. This takes the
// bytes in the order the UUID is written so they can be checked by eye.
#define UUID128(b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15) \
  BLE_UUID128_INIT(b15, b14, b13, b12, b11, b10, b9, b8, b7, b6, b5, b4, b3, b2, b1, b0)

// 691fe31f-1a06-4c7c-88c7-0993ec53f40c
static const ble_uuid128_t ulogger_service_uuid =
    UUID128(0x69, 0x1f, 0xe3, 0x1f, 0x1a, 0x06, 0x4c, 0x7c, 0x88, 0xc7, 0x09, 0x93, 0xec, 0x53, 0xf4, 0x0c);
// 1828e769-1420-4363-ab28-04037d9ff755
static const ble_uuid128_t log_data_uuid =
    UUID128(0x18, 0x28, 0xe7, 0x69, 0x14, 0x20, 0x43, 0x63, 0xab, 0x28, 0x04, 0x03, 0x7d, 0x9f, 0xf7, 0x55);
// 3828e769-1420-4363-ab28-04037d9ff755
static const ble_uuid128_t log_ack_uuid =
    UUID128(0x38, 0x28, 0xe7, 0x69, 0x14, 0x20, 0x43, 0x63, 0xab, 0x28, 0x04, 0x03, 0x7d, 0x9f, 0xf7, 0x55);
// 15b0fba5-59f9-4f25-bbd4-dd70ba04c6da
static const ble_uuid128_t core_dump_data_uuid =
    UUID128(0x15, 0xb0, 0xfb, 0xa5, 0x59, 0xf9, 0x4f, 0x25, 0xbb, 0xd4, 0xdd, 0x70, 0xba, 0x04, 0xc6, 0xda);
// 3ad8119d-8f9d-4297-9302-aa56f2283a72
static const ble_uuid128_t config_uuid =
    UUID128(0x3a, 0xd8, 0x11, 0x9d, 0x8f, 0x9d, 0x42, 0x97, 0x93, 0x02, 0xaa, 0x56, 0xf2, 0x28, 0x3a, 0x72);
// 5828e769-1420-4363-ab28-04037d9ff755
static const ble_uuid128_t log_config_uuid =
    UUID128(0x58, 0x28, 0xe7, 0x69, 0x14, 0x20, 0x43, 0x63, 0xab, 0x28, 0x04, 0x03, 0x7d, 0x9f, 0xf7, 0x55);
// 7828e769-1420-4363-ab28-04037d9ff755
static const ble_uuid128_t rssi_uuid =
    UUID128(0x78, 0x28, 0xe7, 0x69, 0x14, 0x20, 0x43, 0x63, 0xab, 0x28, 0x04, 0x03, 0x7d, 0x9f, 0xf7, 0x55);

static uint16_t log_data_handle;
static uint16_t log_ack_handle;
static uint16_t core_dump_data_handle;
static uint16_t config_handle;
static uint16_t log_config_handle;
static uint16_t rssi_handle;

// Device identification served from the config characteristic.
static uint8_t config_value[128];
static size_t  config_value_len;

static uint8_t own_addr_type;

static void start_advertising(void);

// ---------------------------------------------------------------------------
// GATT access
// ---------------------------------------------------------------------------

static int ulogger_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
  (void)arg;

  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr_handle == config_handle) {
    int rc = os_mbuf_append(ctxt->om, config_value, config_value_len);
    return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  }

  // RSSI of this connection as the device sees it: 1 signed byte, in dBm.
  // The Python host reads it once a minute and publishes it as a metric.
  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr_handle == rssi_handle) {
    int8_t rssi = 0;
    if (ble_gap_conn_rssi(conn_handle, &rssi) != 0) {
      return BLE_ATT_ERR_UNLIKELY;
    }
    int rc = os_mbuf_append(ctxt->om, &rssi, sizeof(rssi));
    return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  }

  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
    return BLE_ATT_ERR_UNLIKELY;
  }

  uint8_t  buf[9];
  uint16_t len = 0;
  if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len) != 0) {
    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  }

  // ACK from the Python host: next expected offset (uint16 little-endian)
  if (attr_handle == log_ack_handle && len >= 2) {
    app_event_t evt = {
        .type = APP_EVT_BLE_ACK,
        .ack_offset = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8),
    };
    app_post_event(&evt);
  }

  // Log config pushed from the Python host (9-byte binary header)
  // Byte 0:   log_level     (uint8)  0=DEBUG 1=INFO 2=WARNING 3=ERROR 4=CRITICAL
  // Bytes 1-4: module_flags (uint32 little-endian)
  // Bytes 5-8: timeout_secs (uint32 little-endian)
  if (attr_handle == log_config_handle && len >= 9) {
    app_event_t evt = {
        .type = APP_EVT_BLE_LOG_CONFIG,
        .log_config = {
            .level = buf[0],
            .flags = (uint32_t)buf[1] | ((uint32_t)buf[2] << 8) |
                     ((uint32_t)buf[3] << 16) | ((uint32_t)buf[4] << 24),
            .timeout_seconds = (uint32_t)buf[5] | ((uint32_t)buf[6] << 8) |
                               ((uint32_t)buf[7] << 16) | ((uint32_t)buf[8] << 24),
        },
    };
    app_post_event(&evt);
  }
  return 0;
}

static const struct ble_gatt_svc_def gatt_services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &ulogger_service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &log_data_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &log_data_handle,
            },
            {
                .uuid = &log_ack_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                .val_handle = &log_ack_handle,
            },
            {
                .uuid = &core_dump_data_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &core_dump_data_handle,
            },
            {
                .uuid = &config_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &config_handle,
            },
            {
                .uuid = &log_config_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                .val_handle = &log_config_handle,
            },
            {
                .uuid = &rssi_uuid.u,
                .access_cb = ulogger_chr_access,
                .flags = BLE_GATT_CHR_F_READ,
                .val_handle = &rssi_handle,
            },
            {0},
        },
    },
    {0},
};

// ---------------------------------------------------------------------------
// Notifications (called from the application task)
// ---------------------------------------------------------------------------

uint16_t ble_gatt_max_notify_len(uint16_t conn_handle)
{
  uint16_t mtu = ble_att_mtu(conn_handle);
  return (mtu > 3) ? (uint16_t)(mtu - 3) : 0;   // 3 bytes of ATT notification header
}

static bool notify(uint16_t conn_handle, uint16_t attr_handle, const uint8_t *data, uint16_t len)
{
  struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
  if (om == NULL) {
    return false;
  }
  return ble_gatts_notify_custom(conn_handle, attr_handle, om) == 0;
}

bool ble_gatt_notify_log_data(uint16_t conn_handle, const uint8_t *data, uint16_t len)
{
  return notify(conn_handle, log_data_handle, data, len);
}

bool ble_gatt_notify_core_dump_data(uint16_t conn_handle, const uint8_t *data, uint16_t len)
{
  return notify(conn_handle, core_dump_data_handle, data, len);
}

// ---------------------------------------------------------------------------
// GAP: advertising and connection events
// ---------------------------------------------------------------------------

static int gap_event_handler(struct ble_gap_event *event, void *arg)
{
  (void)arg;
  app_event_t evt;

  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status == 0) {
        evt = (app_event_t){.type = APP_EVT_BLE_CONNECTED,
                            .conn_handle = event->connect.conn_handle};
        app_post_event(&evt);
      } else {
        start_advertising();
      }
      break;

    case BLE_GAP_EVENT_DISCONNECT:
      evt = (app_event_t){.type = APP_EVT_BLE_DISCONNECTED};
      app_post_event(&evt);
      // Restart advertising after client has disconnected.
      start_advertising();
      break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
      start_advertising();
      break;

    default:
      break;
  }
  return 0;
}

static void start_advertising(void)
{
  struct ble_hs_adv_fields fields = {0};
  fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  fields.name = (const uint8_t *)DEVICE_NAME;
  fields.name_len = strlen(DEVICE_NAME);
  fields.name_is_complete = 1;
  if (ble_gap_adv_set_fields(&fields) != 0) {
    return;
  }

  // Connectable, general discoverable, 100 ms interval.
  struct ble_gap_adv_params params = {0};
  params.conn_mode = BLE_GAP_CONN_MODE_UND;
  params.disc_mode = BLE_GAP_DISC_MODE_GEN;
  params.itvl_min = BLE_GAP_ADV_ITVL_MS(100);
  params.itvl_max = BLE_GAP_ADV_ITVL_MS(100);
  ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, gap_event_handler, NULL);
}

// The host and controller are in sync: the radio is ready.
static void on_sync(void)
{
  if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &own_addr_type) != 0) {
    return;
  }
  start_advertising();
}

static void nimble_host_task(void *param)
{
  (void)param;
  nimble_port_run();
  nimble_port_freertos_deinit();
}

bool ble_gatt_init(const uint8_t *config_payload, size_t config_len)
{
  if (config_len > sizeof(config_value)) {
    return false;
  }
  memcpy(config_value, config_payload, config_len);
  config_value_len = config_len;

  if (nimble_port_init() != ESP_OK) {
    return false;
  }

  ble_svc_gap_init();
  ble_svc_gatt_init();
  if (ble_svc_gap_device_name_set(DEVICE_NAME) != 0 ||
      ble_gatts_count_cfg(gatt_services) != 0 ||
      ble_gatts_add_svcs(gatt_services) != 0) {
    return false;
  }

  ble_hs_cfg.sync_cb = on_sync;
  nimble_port_freertos_init(nimble_host_task);
  return true;
}
