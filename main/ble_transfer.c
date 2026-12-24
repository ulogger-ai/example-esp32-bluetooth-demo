/***************************************************************************//**
 * @file
 * @brief BLE chunked transfer protocol for logs and core dumps.
 *
 * Transfers uLogger binary logs and core dumps to the Python host over BLE
 * using a simple ACK-based chunked protocol.  See ble_transfer.h for the
 * packet layout description.
 ******************************************************************************/
#include "ble_transfer.h"
#include "app.h"
#include "ulogger.h"
#include <stdbool.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// Protocol constants
// ---------------------------------------------------------------------------
#define BLE_CHUNK_HEADER        4u    // [offset_lo, offset_hi, total_lo, total_hi]
#define BLE_CHUNK_PAYLOAD_MAX 240u    // max data bytes per notification
#define BLE_CHUNK_PAYLOAD_MIN  16u    // what fits in the default 23-byte ATT MTU

#define NO_CONNECTION 0xffffu

// ---------------------------------------------------------------------------
// Transfer state.  Logs and the core dump use the same protocol on different
// characteristics; logs go first.
// ---------------------------------------------------------------------------
typedef struct {
  bool     in_progress;
  uint32_t offset;
  uint32_t total_len;
} transfer_t;

static uint16_t   active_connection_handle = NO_CONNECTION;
static transfer_t log_transfer;
static transfer_t cd_transfer;

// Set by every ACK and cleared by the timer tick, so the tick can tell a
// transfer that is moving from one whose last chunk went missing.
static bool ack_since_last_tick;

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------
static void send_next_chunk(void);
static void send_next_cd_chunk(void);
static void start_log_transfer(void);
static void start_cd_transfer(void);

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void ble_transfer_on_connection_opened(uint16_t connection_handle) {
  active_connection_handle = connection_handle;
  // Reset any in-progress transfer so the next timer tick starts fresh.
  log_transfer = (transfer_t){0};
  cd_transfer  = (transfer_t){0};
}

void ble_transfer_on_connection_closed(void) {
  active_connection_handle = NO_CONNECTION;
  log_transfer = (transfer_t){0};
  cd_transfer  = (transfer_t){0};
}

void ble_transfer_handle_ack(uint16_t ack_offset) {
  ack_since_last_tick = true;

  if (!log_transfer.in_progress && !cd_transfer.in_progress && ack_offset == 0) {
    // Host is ready — send logs first, then core dump.
    start_log_transfer();
    if (!log_transfer.in_progress) {
      start_cd_transfer();
    }
  } else if (log_transfer.in_progress) {
    log_transfer.offset = ack_offset;
    send_next_chunk();
  } else if (cd_transfer.in_progress) {
    cd_transfer.offset = ack_offset;
    send_next_cd_chunk();
  }
}

void ble_transfer_timer_tick(void) {
  if (active_connection_handle == NO_CONNECTION) {
    return;
  }

  bool stalled = !ack_since_last_tick;
  ack_since_last_tick = false;

  if (log_transfer.in_progress) {
    // Driven by ACKs; only resend if the last chunk was never answered.
    if (stalled) {
      send_next_chunk();
    }
    return;
  }

  if (cd_transfer.in_progress) {
    if (stalled) {
      send_next_cd_chunk();
    }
    return;
  }

  // Neither transfer is active — check for new data.
  start_log_transfer();
}

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

// Largest payload that fits one notification on this connection.
static uint16_t chunk_payload_size(void) {
  uint16_t max_len = ble_gatt_max_notify_len(active_connection_handle);
  if (max_len < BLE_CHUNK_HEADER + BLE_CHUNK_PAYLOAD_MIN) {
    return BLE_CHUNK_PAYLOAD_MIN;
  }
  uint16_t payload = max_len - BLE_CHUNK_HEADER;
  return (payload > BLE_CHUNK_PAYLOAD_MAX) ? BLE_CHUNK_PAYLOAD_MAX : payload;
}

static void write_chunk_header(uint8_t *pkt, const transfer_t *transfer) {
  pkt[0] = (uint8_t)(transfer->offset & 0xFFu);
  pkt[1] = (uint8_t)(transfer->offset >> 8u);
  pkt[2] = (uint8_t)(transfer->total_len & 0xFFu);
  pkt[3] = (uint8_t)(transfer->total_len >> 8u);
}

static void start_log_transfer(void) {
  ulogger_flush_pretrigger_to_nv();
  // Freeze what is in the log store now; anything logged while the transfer
  // is in flight stays behind for the next one.
  log_transfer.total_len   = ulogger_seal_nv_logs_for_transfer();
  log_transfer.in_progress = (log_transfer.total_len > 0);
  log_transfer.offset      = 0;
  if (log_transfer.in_progress) {
    send_next_chunk();
  }
}

static void start_cd_transfer(void) {
  cd_transfer.total_len   = ulogger_get_core_dump_size();
  cd_transfer.in_progress = (cd_transfer.total_len > 0);
  cd_transfer.offset      = 0;
  if (cd_transfer.in_progress) {
    send_next_cd_chunk();
  }
}

// ---------------------------------------------------------------------------
// Send the next log chunk at `log_transfer.offset`.
// ---------------------------------------------------------------------------
static void send_next_chunk(void) {
  if (!log_transfer.in_progress || active_connection_handle == NO_CONNECTION) {
    return;
  }

  if (log_transfer.offset >= log_transfer.total_len) {
    // All data has been ACKed — transfer complete.
    log_transfer.in_progress = false;
    log_transfer.offset      = 0;
    ulogger_consume_nv_logs();
    log_local("log xfer done, cd size=%lu", (unsigned long)ulogger_get_core_dump_size());
    start_cd_transfer();
    return;
  }

  uint8_t pkt[BLE_CHUNK_HEADER + BLE_CHUNK_PAYLOAD_MAX];
  write_chunk_header(pkt, &log_transfer);

  uint32_t bytes_read = ulogger_read_nv_logs_with_header(
      pkt + BLE_CHUNK_HEADER,
      chunk_payload_size(),
      0u,
      log_transfer.offset);

  if (bytes_read == 0) {
    log_transfer.in_progress = false;
    log_transfer.offset      = 0;
    return;
  }

  ble_gatt_notify_log_data(active_connection_handle, pkt,
                           (uint16_t)(BLE_CHUNK_HEADER + bytes_read));
}

// ---------------------------------------------------------------------------
// Send the next core-dump chunk at `cd_transfer.offset`.
// ---------------------------------------------------------------------------
static void send_next_cd_chunk(void) {
  if (!cd_transfer.in_progress || active_connection_handle == NO_CONNECTION) {
    return;
  }

  if (cd_transfer.offset >= cd_transfer.total_len) {
    // Core dump transfer complete — erase it so it is not sent again.
    cd_transfer.in_progress = false;
    cd_transfer.offset      = 0;
    core_dump_delivered();
    log_local("cd xfer done, core dump erased");
    return;
  }

  uint8_t pkt[BLE_CHUNK_HEADER + BLE_CHUNK_PAYLOAD_MAX];
  write_chunk_header(pkt, &cd_transfer);

  uint32_t bytes_read = ulogger_read_core_dump(
      pkt + BLE_CHUNK_HEADER,
      chunk_payload_size(),
      cd_transfer.offset);

  if (bytes_read == 0) {
    cd_transfer.in_progress = false;
    cd_transfer.offset      = 0;
    return;
  }

  ble_gatt_notify_core_dump_data(active_connection_handle, pkt,
                                 (uint16_t)(BLE_CHUNK_HEADER + bytes_read));
}
