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
