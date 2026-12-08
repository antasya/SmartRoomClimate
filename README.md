# SmartRoomClimate

An ESP32-C3 room climate and mold-guard controller built with ESP-IDF and FreeRTOS, integrated with ESP RainMaker, Espressif Insights, Google Assistant, and Over-the-Air (OTA) updates.

**Live Project Report:** [https://antasya.github.io/SmartRoomClimate/](https://antasya.github.io/SmartRoomClimate/)

---

## Overview
Tropical indoor environments frequently experience high relative humidity (>75% RH) alongside fluctuating temperatures, leading to mold growth or wasted air-conditioning energy when rooms are unoccupied. **SmartRoomClimate** monitors temperature, relative humidity, and calculated heat index in real time, applying hysteresis-based automation and Home/Away occupancy logic while keeping cloud telemetry, local OLED status, and push alerts decoupled across FreeRTOS tasks.

## Key Features
* **Hysteresis Climate & Mold-Guard Control:** Automatically triggers Air Con cooling (configurable threshold via app slider) and Dehumidifier control (`>75%` ON / `<65%` OFF), while enforcing energy-saving AC lockout in `AWAY` mode without disabling mold protection.
* **Event-Driven FreeRTOS Architecture:** Separates periodic sensor sampling, control evaluation, cloud telemetry, push notifications, OLED rendering, Wi-Fi auto-recovery, and GPIO button interrupts using queues, mutexes, and event groups (zero blocking `vTaskDelay` calls).
* **ESP RainMaker & Voice Control:** Remote monitoring, switches, threshold slider, and local flash schedules via the RainMaker mobile app, plus hands-free voice commands through Google Assistant.
* **Push Alerts & Espressif Insights:** Sustained high-humidity (`>80% RH`) and abnormal-temperature alerts with latch/cooldown anti-spam protection, paired with live cloud diagnostics and heap/telemetry analytics on Espressif Insights.
* **Wireless OTA Updates:** Remote firmware upgrades pushed directly from the RainMaker dashboard over HTTPS using the mbedTLS certificate bundle.

## Hardware Pinout (ESP32-C3 SuperMini)

| Component | Pin / Interface | ESP32-C3 GPIO | Notes |
| :--- | :--- | :--- | :--- |
| **DHT11 Temp & Humidity Sensor** | DATA | `GPIO4` | 10 kΩ pull-up resistor, 2 s sampling interval |
| **0.91" SSD1306 OLED (128×32)** | I2C SDA / SCL | `GPIO6` / `GPIO7` | Address `0x3C`, LVGL with `lv_font_unscii_8` |
| **Air Con Status LED (Green)** | Digital Out | `GPIO0` | 220 Ω current-limiting resistor |
| **Dehumidifier Status LED (Yellow)** | Digital Out | `GPIO1` | 220 Ω current-limiting resistor |
| **Critical Alert LED (Red)** | Digital Out | `GPIO3` | 220 Ω current-limiting resistor |
| **Wi-Fi Reset / Re-Handshake Button** | Digital In (ISR) | `GPIO10` | Short press: reconnect; Long press (≥3 s): Wi-Fi reset |
| **Home / Away Mode Button** | Digital In (ISR) | `GPIO5` | Toggles `HOME` and `AWAY` operating modes |

## Repository Structure

```text
SmartRoomClimate/
├── docs/                  # GitHub Pages web report (index.html + assets/)
├── main/
│   ├── app_main.c         # FreeRTOS tasks, LVGL OLED driver, RainMaker & OTA setup
│   ├── climate_logic.c    # Heat index formula, hysteresis & Home/Away state machine
│   ├── climate_logic.h
│   ├── config.h           # GPIO pin definitions, thresholds, and timing constants
│   ├── CMakeLists.txt
│   └── idf_component.yml  # Managed components (esp_rainmaker, esp_insights, lvgl, dht)
├── CMakeLists.txt
├── partitions.csv
└── sdkconfig.defaults     # Flash layout, LVGL font, Insights & OTA TLS settings
```

## Build & Flash Instructions

1. Install **ESP-IDF v5.x / v6.x** and clone this repository:
   ```bash
   git clone [https://github.com/antasya/SmartRoomClimate.git](https://github.com/antasya/SmartRoomClimate.git)
   cd SmartRoomClimate
   ```
2. Set the target chip and build:
   ```bash
   idf.py set-target esp32c3
   idf.py build
   ```
3. Flash and open the serial monitor:
   ```bash
   idf.py -p COMx flash monitor
   ```
4. Scan the SoftAP QR code printed in the serial monitor using the **ESP RainMaker** mobile app to provision Wi-Fi credentials.

---

**Course:** EGB 4143 – Real-Time Embedded Systems (September 2026 Semester)  
**Institution:** Universiti Teknologi PETRONAS (UTP)