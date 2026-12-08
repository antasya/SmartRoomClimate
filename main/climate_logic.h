#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct { float temp, rh, hi; } sample_t;
typedef enum { MODE_HOME, MODE_AWAY } room_mode_t;
enum { ALERT_HUMIDITY = 1, ALERT_TEMP = 2 };

typedef struct {
    room_mode_t mode;
    bool ac, dehum, alert_led;          /* actual output state */
    bool ac_ovr, dehum_ovr;             /* manual override active */
    bool ac_auto, dehum_auto;           /* last automatic decision */
    float ac_thresh;                    /* user-adjustable AC trigger temp */
    uint32_t rh_high_since_ms;          /* 0 = not counting */
    bool hum_latched, temp_latched;     /* alert already raised */
} room_t;

void climate_set_ac_thresh(room_t *r, float thresh_c);

void  climate_init(room_t *r);
float climate_heat_index_c(float temp_c, float rh);
/* Pure decision logic (no RTOS/HW calls): returns bitmask of NEW alerts to send. */
uint8_t climate_eval(room_t *r, const sample_t *s, uint32_t now_ms);
void  climate_set_manual_ac(room_t *r, bool on);
void  climate_set_manual_dehum(room_t *r, bool on);
void  climate_set_mode(room_t *r, room_mode_t m);
