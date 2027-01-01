# uLogger ESP32 Bluetooth Example

This example demonstrates how to integrate uLogger into a Bluetooth Low Energy (BLE) application running on an Espressif ESP32 device with ESP-IDF. The embedded firmware logs binary debug data over BLE, and a companion Python script (`bluetooth.py`) receives the log, then publishes it to the uLogger cloud platform. When the firmware crashes, the core dump ESP-IDF saves to flash is sent the same way after the reboot.

## Prerequisites

- [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/index.html) v6.1 (tested with v6.1.1)
- Python 3.9 or greater
- An ESP32, ESP32-S3, ESP32-C3 or ESP32-C6 development board with at least 4 MB of flash
- A computer with Bluetooth LE
- A [uLogger](https://www.ulogger.ai) account

---

## 1. Create Your uLogger Account

1. Go to [ulogger.ai](https://www.ulogger.ai) and create an account.
2. Log in and follow the setup instructions to create a test application.
3. After creating the application, copy the **Application ID** displayed in the web application.

---

## 2. Configure the Firmware

All locations that require your credentials are marked with the comment pattern `ULOGGER TODO`. Search for this pattern in the project to find every location you need to update.

### Set the Application ID

Open `include/ulogger_config.h` and update the `APPLICATION_ID` define with the Application ID from your uLogger cloud account:

```c
// ULOGGER TODO
#define APPLICATION_ID <your_application_id>
```

### Select Your Chip

```bash
idf.py set-target esp32c3    # or esp32, esp32s3, esp32c6
```

The demo button defaults to the BOOT button of the Espressif DevKit boards (GPIO0 on ESP32 and ESP32-S3, GPIO9 on ESP32-C3 and ESP32-C6). If your board differs, change the button and LED pins under **uLogger example** in `idf.py menuconfig`.

---

## 3. Configure the Python Script

### Download Your MQTT Certificates

1. Log in to the uLogger web application.
2. Click **Settings** in the navigation panel.
3. Click **Download MQTT Certificate**.
4. Extract the downloaded zip file and copy the following two files into the same directory as `bluetooth.py`:
   - `certificate.pem.crt`
   - `private.pem.key`

### Set Your Customer ID

Open `bt_example.json` and update the `customer_id` and `application_id` to match the values from your uLogger cloud account. If your account uses groups, also set `group_id` to the group your device belongs to (use `0` if you are not using groups) — `bluetooth.py` reads this value to build the MQTT topics.

---

## 4. Install Python Dependencies

```bash
pip install -r requirements.txt
```

---

## 5. Build and Flash

```bash
idf.py build
idf.py -p <serial_port> flash monitor
```

The serial monitor shows the same log messages the firmware sends to uLogger.

If the board has run other firmware before, erase it once before the first flash. Otherwise whatever the old firmware left in the log partition is uploaded as if it were log data:

```bash
idf.py -p <serial_port> erase-flash
```

---

## 6. Publish the ELF File to uLogger Cloud

The `.elf` file contains the debug symbols needed to decompress binary logs and decode core dumps on the cloud. This file must be uploaded after each firmware build.

1. Download the uLogger upload client from [https://ulogger.ai/downloads.html](https://ulogger.ai/downloads.html).
2. Run it from the project directory. It reads `bt_example.json`, which points at `build/example-esp32-bluetooth-demo.elf`:

```bash
./ulogger-upload-<your_platform> --json bt_example.json --project_dir .
```

---

## 7. Transfer Logs

Once the device is running, execute the Python script which will connect over BLE, download the binary log, and upload it to the uLogger cloud:

```bash
python bluetooth.py
```

The device advertises as `uLogger ESP32`.

The script then stays connected and keeps running until you stop it with Ctrl-C. Once a minute it publishes a `heartbeat` metric for the device, which tells uLogger Cloud the device is alive, and an `rssi` metric with the signal strength in dBm that the device measures on the connection. When the device disconnects, the script scans for it and connects again.

## 8. Generate Logs

Follow the log instructions that are displayed in the serial monitor. You can generate logs and a crash by pressing the BOOT button. The board reboots after the crash and the core dump is transferred the next time `bluetooth.py` connects, which it does by itself if it is still running.

## Exploring the web platform
Now that you have successfully published logs into uLogger Cloud, lets review how to view those.

1. Click on the Hard Faults on the left navigation panel. You should see at least one crash in the list.
2. Click on the error summary text to expand entry. You should see the full stack trace and the registers.

Let's move on to see more detailed logging.
1. Click on the Debug Logs on the left navigation. You should see at least one error message in the list. Click error text to expand the log message.
2. Click on the device address in the expanded entry. This opens the Device page for your device.
3. Click **Device Logs** on that page to open the log history for that specific device. You should now see several logs captured prior to the error message and the crash.

---

## How the ESP32 integration works

- **Library** — `lib/` holds the prebuilt uLogger library for each CPU family; `main/CMakeLists.txt` links the one that matches the selected chip.
- **Log storage** — binary logs are stored in the `ulog` partition declared in `partitions.csv` (`main/flash_driver.c`).
- **Pre-trigger buffer** — declared with `__NOINIT_ATTR` (`main/app_main.c`), so it keeps its contents across the reboot that follows a panic. On the next boot uLogger writes the most recent `pretrigger_log_count` lines still in it to the `ulog` partition, whatever their level, as it does for the lines before an error-level log. It does that only after a crash: `ulogger_port_restart_was_fault()` (`main/ulogger_port.c`) reads the reset reason, and after a plain `esp_restart()` only lines that meet the stored level are written. The button crash logs an error first, which writes the lines before it straight away, so this demo leaves nothing in the buffer to recover; log a line after the error in `main/app_main.c` to see it survive the crash. The lines are not kept through a power loss, and uLogger takes the first 36 bytes of the buffer for its own record. Recovered lines are tied to `GIT_HASH`, which a real project makes unique for every build (`include/git_config.h`).
- **Core dumps** — ESP-IDF writes the core dump to the `coredump` partition when the firmware panics. On the next boot `main/core_dump.c` hands it to uLogger, which adds the device and firmware identification the cloud needs.
- **Threading** — every uLogger call is made from one task (`main/app_main.c`); the Bluetooth stack, timers and the button interrupt post events to it.
- **Metrics** — the `rssi` characteristic (`main/ble_gatt.c`) returns the signal strength of the connection, read from the Bluetooth controller when `bluetooth.py` asks for it. The script publishes it with the heartbeat.
- **Module table** — `main/ulogger_sections.ld` keeps the debug module table in the ELF file, where uLogger Cloud reads it.

## License

The uLogger libraries, headers, and example code in this repository are proprietary and provided under the [uLogger Embedded Software License](LICENSE). They may be used only to build firmware that sends data to the uLogger service. Files that carry another party's copyright notice remain under that party's terms.
