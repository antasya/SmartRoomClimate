#include "climate_logic.h"
#include "config.h"
#include <math.h>
#include <string.h>

void climate_init(room_t *r) {
    memset(r, 0, sizeof(*r));
    r->mode = MODE_HOME;
    r->ac_thresh = T_AC_DEFAULT;
}

void climate_set_ac_thresh(room_t *r, float thresh_c) {
    if (thresh_c < T_AC_MIN) thresh_c = T_AC_MIN;
    if (thresh_c > T_AC_MAX) thresh_c = T_AC_MAX;
    r->ac_thresh = thresh_c;
}

/* NOAA/Rothfusz heat index, input/output in Celsius */
float climate_heat_index_c(float tc, float rh)
{
    float t = tc * 9.0f / 5.0f + 32.0f;
    float hi = 0.5f * (t + 61.0f + ((t - 68.0f) * 1.2f) + (rh * 0.094f));
    if ((hi + t) / 2.0f >= 80.0f) {
        hi = -42.379f + 2.04901523f * t + 10.14333127f * rh - 0.22475541f * t * rh
             - 0.00683783f * t * t - 0.05481717f * rh * rh + 0.00122874f * t * t * rh
             + 0.00085282f * t * rh * rh - 0.00000199f * t * t * rh * rh;
        if (rh < 13 && t >= 80 && t <= 112)      hi -= ((13 - rh) / 4) * sqrtf((17 - fabsf(t - 95)) / 17);
        else if (rh > 85 && t >= 80 && t <= 87)  hi += ((rh - 85) / 10) * ((87 - t) / 5);
    }
    return (hi - 32.0f) * 5.0f / 9.0f;
}

void climate_set_manual_ac(room_t *r, bool on)    { r->ac = on;    r->ac_ovr = true; }
void climate_set_manual_dehum(room_t *r, bool on) { r->dehum = on; r->dehum_ovr = true; }

void climate_set_mode(room_t *r, room_mode_t m)
{
    r->mode = m;
    if (m == MODE_AWAY) { r->ac = false; r->ac_ovr = false; }  /* Eco: AC locked OFF */
}

uint8_t climate_eval(room_t *r, const sample_t *s, uint32_t now)
{
    uint8_t alerts = 0;

    /* --- AC: auto on T > ac_thresh (off < ac_thresh - T_AC_HYST). Away mode locks auto-AC off. --- */
    float t_off = r->ac_thresh - T_AC_HYST;
    bool want_ac = r->ac_auto ? (s->temp > t_off) : (s->temp > r->ac_thresh);
    if (r->mode == MODE_AWAY) want_ac = false;
    if (want_ac != r->ac_auto) { r->ac_auto = want_ac; r->ac_ovr = false; r->ac = want_ac; }
    else if (!r->ac_ovr)       { r->ac = want_ac; }

    /* --- Dehumidifier: auto on RH>75 (off <72), allowed in BOTH modes --- */
    bool want_d = r->dehum_auto ? (s->rh > RH_DEH_OFF) : (s->rh > RH_DEH_ON);
    if (want_d != r->dehum_auto) { r->dehum_auto = want_d; r->dehum_ovr = false; r->dehum = want_d; }
    else if (!r->dehum_ovr)      { r->dehum = want_d; }

    /* --- Alert 1: dehumidifier running yet RH stays > 80% for SUSTAIN_MS --- */
    if (r->dehum && s->rh > RH_CRIT) {
        if (!r->rh_high_since_ms) r->rh_high_since_ms = now ? now : 1;
        if (!r->hum_latched && (now - r->rh_high_since_ms) >= SUSTAIN_MS) {
            r->hum_latched = true; alerts |= ALERT_HUMIDITY;
        }
    } else {
        r->rh_high_since_ms = 0;
    }
    if (s->rh < RH_CRIT_CLEAR) r->hum_latched = false;

    /* --- Alert 2: abnormal room temperature --- */
    if (s->temp > T_ABNORMAL && !r->temp_latched) { r->temp_latched = true; alerts |= ALERT_TEMP; }
    if (s->temp < T_ABNORMAL_CLR) r->temp_latched = false;

    r->alert_led = r->hum_latched || r->temp_latched;
    return alerts;
}