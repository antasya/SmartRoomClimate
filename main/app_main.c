/*
 * SmartRoomClimate - Smart Room Climate & Mold-Guard Controller
 * ESP32-C3 + ESP-IDF + FreeRTOS + ESP RainMaker (+ Insights, OTA, Schedules, Voice, Push Alerts)
 */
#include <string.h>
#include <math.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_lvgl_port.h"
#include "dht.h"

#include <esp_rmaker_core.h>
#include <esp_rmaker_standard_types.h>
#include <esp_rmaker_standard_params.h>
#include <esp_rmaker_standard_devices.h>
#include <esp_rmaker_schedule.h>
#include <esp_rmaker_common_events.h>
#include <esp_rmaker_ota.h>
#include <esp_rmaker_utils.h>
#include <app_network.h>
#include <app_insights.h>

#include "config.h"
#include "climate_logic.h"

static const char *TAG = "smart_climate";

/* ---------- shared state ---------- */
typedef struct { sample_t s; bool have, ac, dehum, alert; room_mode_t mode; } snap_t;
typedef struct { uint8_t mask; float temp, rh; } notify_t;
typedef enum { CMD_AC, CMD_DEHUM, CMD_HOME, CMD_AC_THRESH } cmd_kind_t;
typedef struct { cmd_kind_t k; bool on; float val; } cmd_t;

static room_t g_room;
static sample_t g_last;
static bool g_have;
static SemaphoreHandle_t g_mtx;
static QueueHandle_t q_cmd, q_cloud, q_disp, q_notify, q_btn;
static EventGroupHandle_t g_ctl_ev, g_net_ev;
static TaskHandle_t h_sensor;
#define EV_EVAL   BIT0
#define EV_IP     BIT0
#define EV_CLOUD  BIT1
#define EV_LOST   BIT2
#define EV_KICK   BIT3

#define WIFI_TX_POWER_QDBM  34   /* 8.5 dBm: SuperMini antenna fix */

static esp_rmaker_param_t *p_ac, *p_deh, *p_mode, *p_temp, *p_hum, *p_hi, *p_thresh;
static lv_obj_t *g_label;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ================= Task 1: Sensor Reading ================= */
static void sample_timer_cb(void *arg) { xTaskNotifyGive(h_sensor); }

static void sensor_task(void *arg)
{
    float ema_t = NAN, ema_h = NAN;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        float h, t;
        if (dht_read_float_data(DHT_TYPE_DHT11, PIN_DHT, &h, &t) != ESP_OK) {
            ESP_LOGW(TAG, "DHT11 read failed");
            continue;
        }
        ema_t = isnan(ema_t) ? t : 0.5f * ema_t + 0.5f * t;
        ema_h = isnan(ema_h) ? h : 0.5f * ema_h + 0.5f * h;
        xSemaphoreTake(g_mtx, portMAX_DELAY);
        g_last = (sample_t){ ema_t, ema_h, climate_heat_index_c(ema_t, ema_h) };
        g_have = true;
        xSemaphoreGive(g_mtx);
        xEventGroupSetBits(g_ctl_ev, EV_EVAL);
    }
}

/* ================= Task 2: Cloud Communication ================= */
static void report_bool(esp_rmaker_param_t *p, bool v) { esp_rmaker_param_update_and_report(p, esp_rmaker_bool(v)); }
static void report_f(esp_rmaker_param_t *p, float v) { esp_rmaker_param_update_and_report(p, esp_rmaker_float(roundf(v * 10) / 10)); }

static void cloud_task(void *arg)
{
    snap_t s, last = {0};
    bool first = true;
    uint32_t last_rep = 0;
    for (;;) {
        xQueueReceive(q_cloud, &s, portMAX_DELAY);
        if (!(xEventGroupGetBits(g_net_ev) & EV_CLOUD)) continue;
        if (first || s.ac != last.ac || s.dehum != last.dehum || s.mode != last.mode) {
            report_bool(p_ac, s.ac); report_bool(p_deh, s.dehum); report_bool(p_mode, s.mode == MODE_HOME);
            last = s; first = false;
        }
        if (s.have && (now_ms() - last_rep >= REPORT_PERIOD_MS || last_rep == 0)) {
            report_f(p_temp, s.s.temp); report_f(p_hum, s.s.rh); report_f(p_hi, s.s.hi);
            last_rep = now_ms();
        }
    }
}

/* ================= Task 3: Push Notifications ================= */
static void notify_task(void *arg)
{
    notify_t n;
    uint32_t last_ms[3] = {0};
    char msg[128];
    for (;;) {
        xQueueReceive(q_notify, &n, portMAX_DELAY);
        for (int bit = 1; bit <= 2; bit++) {
            if (!(n.mask & bit)) continue;
            if (last_ms[bit] && now_ms() - last_ms[bit] < ALERT_MIN_GAP_MS) continue;
            if (bit == ALERT_HUMIDITY)
                snprintf(msg, sizeof msg, "Warning: Humidity still high (%.0f%%) - check if window is open or dehumidifier tank is full.", n.rh);
            else
                snprintf(msg, sizeof msg, "Alert: Abnormal Room Temp (%.1fC) detected!", n.temp);
            ESP_LOGW(TAG, "%s", msg);
            if (xEventGroupGetBits(g_net_ev) & EV_CLOUD) { esp_rmaker_raise_alert(msg); last_ms[bit] = now_ms(); }
        }
    }
}

/* ================= Task 4: App / Voice / Schedule Commands ================= */
static void command_task(void *arg)
{
    cmd_t c;
    for (;;) {
        xQueueReceive(q_cmd, &c, portMAX_DELAY);
        xSemaphoreTake(g_mtx, portMAX_DELAY);
        if (c.k == CMD_AC)             climate_set_manual_ac(&g_room, c.on);
        else if (c.k == CMD_DEHUM)     climate_set_manual_dehum(&g_room, c.on);
        else if (c.k == CMD_AC_THRESH) climate_set_ac_thresh(&g_room, c.val);
        else                           climate_set_mode(&g_room, c.on ? MODE_HOME : MODE_AWAY);
        xSemaphoreGive(g_mtx);
        xEventGroupSetBits(g_ctl_ev, EV_EVAL);
    }
}

/* ================= Control & Actuators ================= */
static void control_task(void *arg)
{
    for (;;) {
        xEventGroupWaitBits(g_ctl_ev, EV_EVAL, pdTRUE, pdFALSE, portMAX_DELAY);
        uint8_t alerts = 0;
        snap_t sn;
        xSemaphoreTake(g_mtx, portMAX_DELAY);
        if (g_have) alerts = climate_eval(&g_room, &g_last, now_ms());
        sn = (snap_t){ g_last, g_have, g_room.ac, g_room.dehum, g_room.alert_led, g_room.mode };
        xSemaphoreGive(g_mtx);

        gpio_set_level(PIN_LED_AC, sn.ac);
        gpio_set_level(PIN_LED_DEHUM, sn.dehum);
        gpio_set_level(PIN_LED_ALERT, sn.alert);
        xQueueOverwrite(q_cloud, &sn);
        xQueueOverwrite(q_disp, &sn);
        if (alerts) {
            notify_t n = { alerts, sn.s.temp, sn.s.rh };
            xQueueSend(q_notify, &n, 0);
        }
    }
}

/* ================= OLED Display ================= */
static void display_task(void *arg)
{
    snap_t s;
    char buf[64];
    for (;;) {
        xQueueReceive(q_disp, &s, portMAX_DELAY);
        EventBits_t b = xEventGroupGetBits(g_net_ev);
        if (!g_label || !s.have) continue;
        snprintf(buf, sizeof(buf), "%.1fC %.0f%% HI:%.0f\nAC:%-3s DEH:%-3s\n%s %s%s",
            s.s.temp, s.s.rh, s.s.hi,
            s.ac ? "ON" : "OFF", s.dehum ? "ON" : "OFF",
            s.mode == MODE_HOME ? "HOME" : "AWAY",
            (b & EV_CLOUD) ? "CLOUD" : (b & EV_IP) ? "WIFI " : "OFFLN",
            s.alert ? " !ALRT" : "");
        if (lvgl_port_lock(100)) {
            lv_label_set_text(g_label, buf);
            lvgl_port_unlock();
        }
    }
}

static void display_init(void)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t bc = { .i2c_port = I2C_NUM_0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &bus));
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_i2c_config_t ic = { .dev_addr = 0x3C, .scl_speed_hz = 400000, .control_phase_bytes = 1,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8, .dc_bit_offset = 6 };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bus, &ic, &io));
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_ssd1306_config_t sc = { .height = 32 };
    esp_lcd_panel_dev_config_t pc = { .bits_per_pixel = 1, .reset_gpio_num = -1, .vendor_config = &sc };
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(io, &pc, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    const lvgl_port_cfg_t lc = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lc));
    const lvgl_port_display_cfg_t dc = { .io_handle = io, .panel_handle = panel, .buffer_size = 128 * 32,
        .double_buffer = true, .hres = 128, .vres = 32, .monochrome = true,
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = false } };
    lv_display_t *disp = lvgl_port_add_disp(&dc);
    if (disp && lvgl_port_lock(0)) {
        lv_obj_t *scr = lv_screen_active();
        lv_obj_set_style_pad_all(scr, 0, 0);
        g_label = lv_label_create(scr);
        lv_obj_set_style_text_font(g_label, &lv_font_unscii_8, 0);
        lv_obj_set_style_text_line_space(g_label, 1, 0);
        lv_obj_set_style_pad_all(g_label, 0, 0);
        lv_obj_set_width(g_label, 128);
        lv_label_set_text(g_label, "SmartRoomClimate\nStarting...");
        lv_obj_align(g_label, LV_ALIGN_TOP_LEFT, 0, 0);
        lvgl_port_unlock();
    }
}

/* ================= Connectivity Recovery ================= */
static bool has_credentials(void)
{
    wifi_config_t c;
    return esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0] != 0;
}

static bool provisioning_active(void)
{
    wifi_mode_t m;
    if (esp_wifi_get_mode(&m) != ESP_OK) return true;
    return (m == WIFI_MODE_AP || m == WIFI_MODE_APSTA);
}

static void net_evt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_AP_START)) {
        esp_wifi_set_max_tx_power(WIFI_TX_POWER_QDBM);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(g_net_ev, EV_IP | EV_CLOUD);
        xEventGroupSetBits(g_net_ev, EV_LOST);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupClearBits(g_net_ev, EV_LOST);
        xEventGroupSetBits(g_net_ev, EV_IP);
    } else if (base == RMAKER_COMMON_EVENT) {
        if (id == RMAKER_MQTT_EVENT_CONNECTED)         xEventGroupSetBits(g_net_ev, EV_CLOUD);
        else if (id == RMAKER_MQTT_EVENT_DISCONNECTED) xEventGroupClearBits(g_net_ev, EV_CLOUD);
    }
}

static void connectivity_task(void *arg)
{
    uint32_t backoff = 1000;
    for (;;) {
        EventBits_t b = xEventGroupWaitBits(g_net_ev, EV_LOST | EV_KICK, pdTRUE, pdFALSE, portMAX_DELAY);
        if (provisioning_active() || !has_credentials()) continue;
        if (b & EV_KICK) { backoff = 1000; esp_wifi_disconnect(); }
        EventBits_t g = xEventGroupWaitBits(g_net_ev, EV_IP, pdFALSE, pdFALSE, pdMS_TO_TICKS(backoff));
        if (g & EV_IP) { backoff = 1000; continue; }
        if (provisioning_active()) continue;
        ESP_LOGW(TAG, "Wi-Fi retry (backoff %lu ms)", (unsigned long)backoff);
        esp_wifi_connect();
        if (backoff < 30000) backoff *= 2;
    }
}

/* ================= Physical Buttons ================= */
static void IRAM_ATTR btn_isr(void *arg) { uint32_t g = (uint32_t)arg; xQueueSendFromISR(q_btn, &g, NULL); }

static void button_task(void *arg)
{
    uint32_t g, down[32] = {0}, last[32] = {0};
    for (;;) {
        xQueueReceive(q_btn, &g, portMAX_DELAY);
        uint32_t t = now_ms();
        if (t - last[g] < 40) continue;
        last[g] = t;
        if (gpio_get_level(g) == 0) { down[g] = t; continue; }
        uint32_t held = t - down[g];
        if (g == PIN_BTN_WIFI) {
            if (held >= LONG_PRESS_MS) { ESP_LOGW(TAG, "Long press: reset Wi-Fi & re-provision"); esp_rmaker_wifi_reset(2, 2); }
            else { ESP_LOGI(TAG, "Short press: re-handshake"); xEventGroupSetBits(g_net_ev, EV_KICK); }
        } else if (g == PIN_BTN_MODE) {
            xSemaphoreTake(g_mtx, portMAX_DELAY);
            bool is_home = (g_room.mode == MODE_HOME);
            xSemaphoreGive(g_mtx);
            cmd_t c = { CMD_HOME, !is_home, 0.0f };
            xQueueSend(q_cmd, &c, 0);
        }
    }
}

/* ================= RainMaker Write Callback ================= */
static esp_err_t write_cb(const esp_rmaker_device_t *dev, const esp_rmaker_param_t *param,
                          const esp_rmaker_param_val_t val, void *priv, esp_rmaker_write_ctx_t *ctx)
{
    const char *ptype = esp_rmaker_param_get_type(param);
    if (strcmp(ptype, ESP_RMAKER_PARAM_POWER) == 0) {
        cmd_t c = { (cmd_kind_t)(intptr_t)priv, val.val.b, 0.0f };
        xQueueSend(q_cmd, &c, 0);
        esp_rmaker_param_update(param, val);
    } else if (strcmp(ptype, "custom.param.ac_thresh") == 0) {
        cmd_t c = { CMD_AC_THRESH, false, val.val.f };
        xQueueSend(q_cmd, &c, 0);
        esp_rmaker_param_update(param, val);
    }
    return ESP_OK;
}

static esp_rmaker_param_t *add_sensor_param(esp_rmaker_device_t *d, const char *name, const char *type, float v)
{
    esp_rmaker_param_t *p = esp_rmaker_param_create(name, type, esp_rmaker_float(v), PROP_FLAG_READ | PROP_FLAG_TIME_SERIES);
    esp_rmaker_param_add_ui_type(p, ESP_RMAKER_UI_TEXT);
    esp_rmaker_device_add_param(d, p);
    return p;
}

static esp_rmaker_device_t *add_switch(esp_rmaker_node_t *node, const char *name, cmd_kind_t k, bool init, esp_rmaker_param_t **out)
{
    esp_rmaker_device_t *d = esp_rmaker_switch_device_create(name, (void *)(intptr_t)k, init);
    esp_rmaker_device_add_cb(d, write_cb, NULL);
    esp_rmaker_node_add_device(node, d);
    *out = esp_rmaker_device_get_param_by_type(d, ESP_RMAKER_PARAM_POWER);
    return d;
}

void app_main(void)
{
    /* GPIO */
    gpio_config_t out = { .pin_bit_mask = BIT(PIN_LED_AC) | BIT(PIN_LED_DEHUM) | BIT(PIN_LED_ALERT), .mode = GPIO_MODE_OUTPUT };
    gpio_config(&out);
    gpio_config_t in = { .pin_bit_mask = BIT(PIN_BTN_WIFI) | BIT(PIN_BTN_MODE), .mode = GPIO_MODE_INPUT,
                         .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_ANYEDGE };
    gpio_config(&in);

    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }

    /* RTOS objects */
    climate_init(&g_room);
    g_mtx = xSemaphoreCreateMutex();
    g_ctl_ev = xEventGroupCreate(); g_net_ev = xEventGroupCreate();
    q_cmd = xQueueCreate(8, sizeof(cmd_t));
    q_cloud = xQueueCreate(1, sizeof(snap_t)); q_disp = xQueueCreate(1, sizeof(snap_t));
    q_notify = xQueueCreate(4, sizeof(notify_t)); q_btn = xQueueCreate(8, sizeof(uint32_t));

    display_init();
    app_network_init();
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START, net_evt, NULL);
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_START, net_evt, NULL);
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, net_evt, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, net_evt, NULL);
    esp_event_handler_register(RMAKER_COMMON_EVENT, ESP_EVENT_ANY_ID, net_evt, NULL);

    gpio_install_isr_service(0);
    gpio_isr_handler_add(PIN_BTN_WIFI, btn_isr, (void *)PIN_BTN_WIFI);
    gpio_isr_handler_add(PIN_BTN_MODE, btn_isr, (void *)PIN_BTN_MODE);

    /* RainMaker node + devices */
    esp_rmaker_config_t rc = { .enable_time_sync = true };
    esp_rmaker_node_t *node = esp_rmaker_node_init(&rc, "SmartRoomClimate", "Room Climate Controller");
    esp_rmaker_device_t *ac_dev = add_switch(node, "Air Con", CMD_AC, false, &p_ac);

    /* Adjustable AC Trigger Temperature Slider */
    p_thresh = esp_rmaker_param_create(
        "AC Trigger Temp", "custom.param.ac_thresh",
        esp_rmaker_float(T_AC_DEFAULT), PROP_FLAG_READ | PROP_FLAG_WRITE | PROP_FLAG_PERSIST);
    esp_rmaker_param_add_ui_type(p_thresh, ESP_RMAKER_UI_SLIDER);
    esp_rmaker_param_add_bounds(p_thresh, esp_rmaker_float(T_AC_MIN), esp_rmaker_float(T_AC_MAX), esp_rmaker_float(0.5f));
    esp_rmaker_device_add_param(ac_dev, p_thresh);

    add_switch(node, "Dehumidifier", CMD_DEHUM, false, &p_deh);
    add_switch(node, "Home Mode", CMD_HOME, true, &p_mode);
    esp_rmaker_device_t *clim = esp_rmaker_temp_sensor_device_create("Room Climate", NULL, 0);
    esp_rmaker_node_add_device(node, clim);
    p_temp = esp_rmaker_device_get_param_by_type(clim, ESP_RMAKER_PARAM_TEMPERATURE);
    p_hum = add_sensor_param(clim, "Humidity", "custom.param.humidity", 0);
    p_hi  = add_sensor_param(clim, "Heat Index", "custom.param.heatindex", 0);

    esp_rmaker_ota_enable_default();                         /* Task 5: OTA */
    esp_rmaker_timezone_service_enable();
    esp_rmaker_schedule_enable();                            /* Enables Schedules tab in RainMaker app */
    app_insights_enable();
    esp_rmaker_start();

    /* Re-apply persisted slider value */
    const esp_rmaker_param_val_t *tv = esp_rmaker_param_get_val(p_thresh);
    if (tv) { cmd_t c = { CMD_AC_THRESH, false, tv->val.f }; xQueueSend(q_cmd, &c, 0); }

    /* Tasks */
    h_sensor = NULL;
    xTaskCreate(sensor_task, "sensor", 3072, NULL, 5, &h_sensor);
    xTaskCreate(cloud_task, "cloud", 4096, NULL, 4, NULL);
    xTaskCreate(notify_task, "notify", 4096, NULL, 4, NULL);
    xTaskCreate(command_task, "command", 3072, NULL, 6, NULL);
    xTaskCreate(control_task, "control", 3072, NULL, 6, NULL);
    xTaskCreate(display_task, "display", 3072, NULL, 3, NULL);
    xTaskCreate(connectivity_task, "conn", 3072, NULL, 5, NULL);
    xTaskCreate(button_task, "button", 2560, NULL, 7, NULL);

    esp_timer_handle_t tm;
    const esp_timer_create_args_t ta = { .callback = sample_timer_cb, .name = "sample" };
    esp_timer_create(&ta, &tm);
    esp_timer_start_periodic(tm, SAMPLE_PERIOD_MS * 1000ULL);

    app_network_start(POP_TYPE_RANDOM);
}