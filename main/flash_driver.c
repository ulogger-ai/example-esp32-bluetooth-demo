#include <stdbool.h>
#include <stdint.h>

#include "esp_partition.h"

#include "app.h"
#include "ulogger.h"

// uLogger addresses the log store by offset within this partition.
static const esp_partition_t *log_partition;

bool ulogger_nv_mem_read(uint32_t address, uint8_t *data, uint32_t size)
{
  return esp_partition_read(log_partition, address, data, size) == ESP_OK;
}

bool ulogger_nv_mem_write(uint32_t address, const uint8_t *data, uint32_t size)
{
  return esp_partition_write(log_partition, address, data, size) == ESP_OK;
}

bool ulogger_nv_mem_erase(uint32_t address, uint32_t size)
{
  return esp_partition_erase_range(log_partition, address, size) == ESP_OK;
}

static const ulogger_mem_drv_t nv_log_mem_driver = {
    .read = ulogger_nv_mem_read,
    .write = ulogger_nv_mem_write,
    .erase = ulogger_nv_mem_erase,
};

static ulogger_mem_ctl_block_t ulogger_mem_ctl_blocks[1];

bool init_flash(ulogger_config_t *config)
{
  log_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                           ESP_PARTITION_SUBTYPE_ANY,
                                           ULOGGER_LOG_PARTITION_LABEL);
  if (log_partition == NULL) {
    return false;
  }

  ulogger_mem_ctl_blocks[0] = (ulogger_mem_ctl_block_t){
      .type = ULOGGER_MEM_TYPE_DEBUG_LOG,
      .start_addr = 0,
      .end_addr = log_partition->size - 1,
      .mem_drv = &nv_log_mem_driver,
      .erase_granularity = log_partition->erase_size,
  };
  config->mcb_param = ulogger_mem_ctl_blocks;
  config->mcb_len = sizeof(ulogger_mem_ctl_blocks);
  return true;
}
