#include "esp_system.h"
#include "freertos/FreeRTOS.h"

#include "ulogger.h"

// Critical section the uLogger library uses around its RAM log buffer. A
// spinlock masks interrupts on this core and keeps the other core out.
static portMUX_TYPE ulogger_lock = portMUX_INITIALIZER_UNLOCKED;

void ulogger_port_enter_critical(void)
{
  portENTER_CRITICAL_SAFE(&ulogger_lock);
}

void ulogger_port_exit_critical(void)
{
  portEXIT_CRITICAL_SAFE(&ulogger_lock);
}

// Tells uLogger whether the lines it finds in the pre-trigger buffer at startup
// led up to a crash. After a panic or watchdog reset it keeps the most recent
// ones whatever their level; after esp_restart() only those that meet the
// stored level.
bool ulogger_port_restart_was_fault(void)
{
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
    case ESP_RST_CPU_LOCKUP:
      return true;
    default:
      return false;
  }
}
