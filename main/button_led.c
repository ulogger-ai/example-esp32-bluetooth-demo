#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "app.h"
#include "ulogger.h"
#include "ulogger_debug_modules.h"

// Set in menuconfig under "uLogger example". The defaults are the BOOT button
// of the Espressif DevKit boards.
#define BUTTON_GPIO  CONFIG_ULOGGER_EXAMPLE_BUTTON_GPIO
#define LED_GPIO     CONFIG_ULOGGER_EXAMPLE_LED_GPIO   // -1: no LED

#define DEBOUNCE_MS  20

static void test_func_1(void);

static void led_timer_callback(void *arg)
{
  (void)arg;
  static bool on;
  on = !on;
  gpio_set_level(LED_GPIO, on);
}

// GPIO ISR -- hand the press to the application task
static void IRAM_ATTR button_isr(void *arg)
{
  (void)arg;
  const app_event_t evt = {.type = APP_EVT_BUTTON};
  app_post_event_from_isr(&evt);
}

void init_button_led(void)
{
  if (LED_GPIO >= 0) {
    // Initialize LED GPIO pin as push-pull output and blink it at 1 Hz
    gpio_reset_pin(LED_GPIO);
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);

    const esp_timer_create_args_t led_timer_args = {.callback = led_timer_callback, .name = "led"};
    esp_timer_handle_t led_timer;
    esp_timer_create(&led_timer_args, &led_timer);
    esp_timer_start_periodic(led_timer, 1000 * 1000);
  }

  // Initialize button pin as input with pull-up (button pulls low when pressed)
  // and interrupt on the falling edge
  const gpio_config_t button_config = {
      .pin_bit_mask = 1ULL << BUTTON_GPIO,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .intr_type = GPIO_INTR_NEGEDGE,
  };
  gpio_config(&button_config);
  gpio_install_isr_service(0);
  gpio_isr_handler_add(BUTTON_GPIO, button_isr, NULL);
}

// Called on the application task for every falling edge -- confirm the pin is
// still low once the contacts have settled
void handle_button_event(void)
{
  vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
  if (gpio_get_level(BUTTON_GPIO) == 0) {
    ulogger_log(MAIN_MODULE, ULOG_INFO, "button event");
    generate_test_logs();
    test_func_1();
  }
}

// ---------------------------------------------------------------------------
// Deliberately crash the firmware to demonstrate uLogger's crash monitoring.
//
// This function recursively calls itself a few times to build up a non-trivial
// call stack, then writes to an invalid memory address (0x00000000) to raise a
// CPU exception.  ESP-IDF's panic handler saves a core dump (registers, the
// stack of every task, etc.) to flash and reboots; after the reboot the dump is
// transferred over BLE and published to the uLogger cloud for analysis.
//
// In a real application you would never do this intentionally — this exists
// solely to exercise and showcase the crash monitoring pipeline.
// ---------------------------------------------------------------------------
static unsigned int g_index = 0;
// Read at run time so the compiler cannot see that the write below is invalid.
static volatile uintptr_t g_invalid_address = 0x00000000;

static void test_func_1(void)
{
  unsigned int i = g_index++;
  while (i++ < 3) {
    test_func_1();
  }
  // Trigger the crash by writing to address 0x0
  *(volatile uint32_t *)g_invalid_address = 0xDEADBEEF;
}
