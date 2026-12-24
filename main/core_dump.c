#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_core_dump.h"
#include "esp_partition.h"

#include "app.h"
#include "ulogger.h"

// ---------------------------------------------------------------------------
// Core dump hand-off.
//
// On ESP32 the crash is captured by ESP-IDF, not by uLogger: the panic handler
// writes a core dump to the "coredump" partition and reboots. On the next boot
// this module offers that dump to uLogger, which wraps it in the header the
// cloud expects so it can be transferred like any other uLogger core dump.
// ---------------------------------------------------------------------------

static const esp_partition_t *core_dump_partition;
static size_t core_dump_offset;

static bool core_dump_read(uint32_t offset, uint8_t *data, uint32_t len)
{
  return esp_partition_read(core_dump_partition, core_dump_offset + offset, data, len) == ESP_OK;
}

// uLogger labels the dump with the running firmware's version, so a dump left
// by other firmware (before a reflash, an update or an OTA rollback) would be
// decoded against the wrong ELF file.
static bool core_dump_is_from_this_firmware(void)
{
  char running[APP_ELF_SHA256_SZ];
  bool match = false;
  esp_core_dump_summary_t *summary = malloc(sizeof(*summary));

  if (summary != NULL && esp_core_dump_get_summary(summary) == ESP_OK) {
    esp_app_get_elf_sha256(running, sizeof(running));
    match = strcmp((const char *)summary->app_elf_sha256, running) == 0;
  }
  free(summary);
  return match;
}

void core_dump_offer(void)
{
  size_t address;
  size_t size;

  // Checks the dump's own checksum, so a partial or stale image is never sent.
  if (esp_core_dump_image_check() != ESP_OK ||
      esp_core_dump_image_get(&address, &size) != ESP_OK) {
    return;
  }

  if (!core_dump_is_from_this_firmware()) {
    log_local("Core dump is from different firmware -- discarding");
    esp_core_dump_image_erase();
    return;
  }

  core_dump_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                 ESP_PARTITION_SUBTYPE_DATA_COREDUMP,
                                                 NULL);
  if (core_dump_partition == NULL) {
    return;
  }
  core_dump_offset = address - core_dump_partition->address;

  if (!ulogger_platform_core_dump_set((uint32_t)size, core_dump_read)) {
    log_local("Core dump found but could not be read");
    return;
  }

  // The BLE transfer protocol carries the total length in 16 bits.
  if (ulogger_get_core_dump_size() > UINT16_MAX) {
    log_local("Core dump is too large to transfer (%u bytes) -- discarding",
              (unsigned)ulogger_get_core_dump_size());
    core_dump_delivered();
    return;
  }

  log_local("Core dump from a previous crash is ready to transfer (%u bytes)",
            (unsigned)ulogger_get_core_dump_size());
}

void core_dump_delivered(void)
{
  ulogger_platform_core_dump_set(0, NULL);
  esp_core_dump_image_erase();
}
