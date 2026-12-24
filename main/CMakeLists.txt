idf_component_register(
    SRCS "app_main.c"
         "ble_gatt.c"
         "ble_transfer.c"
         "button_led.c"
         "core_dump.c"
         "flash_driver.c"
         "logging.c"
         "ulogger_modules_def.c"
         "ulogger_port.c"
    INCLUDE_DIRS "." "../include"
    PRIV_REQUIRES bt nvs_flash esp_driver_gpio esp_partition esp_timer espcoredump esp_app_format)

# The uLogger embedded agent is a prebuilt static library, one per CPU family.
if(CONFIG_IDF_TARGET_ARCH_RISCV)
    set(ulogger_lib "libULogger_riscv32_esp.a")
elseif(CONFIG_IDF_TARGET_ESP32)
    set(ulogger_lib "libULogger_xtensa_esp32.a")
elseif(CONFIG_IDF_TARGET_ESP32S3)
    set(ulogger_lib "libULogger_xtensa_esp32s3.a")
else()
    message(FATAL_ERROR "No uLogger library for target ${IDF_TARGET}")
endif()

add_prebuilt_library(ulogger "${CMAKE_CURRENT_LIST_DIR}/../lib/${ulogger_lib}")
# The library calls back into this component (module table, critical section),
# so the two reference each other.
target_link_libraries(ulogger INTERFACE ${COMPONENT_LIB})
target_link_libraries(${COMPONENT_LIB} PRIVATE ulogger)

# Keeps the debug module table in the ELF section uLogger Cloud looks for.
target_linker_script(${COMPONENT_LIB} INTERFACE "ulogger_sections.ld")
