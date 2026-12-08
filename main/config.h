#pragma once

// ESP32-C3 SuperMini GPIO pinout
#define PIN_DHT        4
#define PIN_SDA        6
#define PIN_SCL        7
#define PIN_LED_AC     0   // Green LED: Air-con
#define PIN_LED_DEHUM  1   // Yellow LED: Dehumidifier
#define PIN_LED_ALERT  3   // Red LED: Critical alert
#define PIN_BTN_WIFI   10  // Wi-Fi reset / re-handshake
#define PIN_BTN_MODE   5   // Home / Away toggle

// Climate control thresholds
#define T_AC_DEFAULT   30.0f
#define T_AC_MIN       24.0f
#define T_AC_MAX       35.0f
#define T_AC_HYST      1.0f    // Turns OFF at (ac_thresh - 1.0C)
#define RH_DEH_ON      75.0f
#define RH_DEH_OFF     72.0f
#define RH_CRIT        80.0f
#define RH_CRIT_CLEAR  78.0f
#define T_ABNORMAL     38.0f
#define T_ABNORMAL_CLR 36.0f
#define SUSTAIN_MS     15000UL // 15s for demo (real life: 2h = 7200000UL)

// Task intervals (ms)
#define SAMPLE_PERIOD_MS   2000
#define REPORT_PERIOD_MS   30000 // Cloud telemetry rate
#define ALERT_MIN_GAP_MS   30000
#define LONG_PRESS_MS      3000
