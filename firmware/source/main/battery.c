#include "battery.h"
#include "board_pins.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "battery";

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static bool s_cali_ok;
static volatile float s_volts;
static volatile bool s_have;

int battery_soc_from_volts(float v)
{
    /* Li-ion terminal-voltage knots (resting cell, light load). */
    static const struct { float v; int soc; } knots[] = {
        { 4.20f, 100 }, { 4.10f, 92 }, { 4.00f, 82 }, { 3.90f, 70 },
        { 3.80f, 55 },  { 3.70f, 40 }, { 3.60f, 25 }, { 3.50f, 14 },
        { 3.40f, 7 },   { 3.30f, 3 },  { 3.20f, 0 },
    };
    if (v >= knots[0].v) return 100;
    for (unsigned i = 1; i < sizeof(knots) / sizeof(knots[0]); i++) {
        if (v >= knots[i].v) {
            float f = (v - knots[i].v) / (knots[i - 1].v - knots[i].v);
            return knots[i].soc +
                   (int)(f * (float)(knots[i - 1].soc - knots[i].soc));
        }
    }
    return 0;
}

bool battery_get(float *volts, int *soc_pct)
{
    if (!s_have) return false;
    if (volts) *volts = s_volts;
    if (soc_pct) *soc_pct = battery_soc_from_volts(s_volts);
    return true;
}

static void battery_task(void *arg)
{
    (void)arg;
    for (;;) {
        /* ADC2 is shared with Wi-Fi: a read can fail while the
         * radio is busy.  Retry a few times, then wait for the
         * next 1 Hz cycle and keep the last good value. */
        int raw = 0;
        esp_err_t err = ESP_FAIL;
        for (int i = 0; i < 5 && err != ESP_OK; i++) {
            err = adc_oneshot_read(s_adc, ADC_CHANNEL_6, &raw);
            if (err != ESP_OK) vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (err == ESP_OK) {
            float v;
            if (s_cali_ok) {
                int mv = 0;
                adc_cali_raw_to_voltage(s_cali, raw, &mv);
                v = (float)mv / 1000.0f * BAT_ADC_DIVIDER;
            } else {
                v = (float)raw * 3.3f / 4095.0f * BAT_ADC_DIVIDER;
            }
            /* Reject nonsense (USB-powered with no cell, or a
             * glitch read): a real 1S Li-ion sits in 2.5..4.4 V. */
            if (v > 2.5f && v < 4.4f) {
                s_volts = v;
                if (!s_have) {
                    s_have = true;
                    ESP_LOGI(TAG, "battery: %.2f V (%d%%)",
                             v, battery_soc_from_volts(v));
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t battery_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_2,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC unit init failed: %s", esp_err_to_name(err));
        return err;
    }
    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc, ADC_CHANNEL_6, &chan_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ADC channel config failed: %s", esp_err_to_name(err));
        return err;
    }
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_2,
        .chan = ADC_CHANNEL_6,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    s_cali_ok = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali) == ESP_OK;
    if (!s_cali_ok) {
        ESP_LOGW(TAG, "ADC calibration unavailable - using raw scale");
    }
    /* fix12.1: 1 Hz sampling task - PSRAM stack, keeps internal RAM
     * free for the console REPL task and display bounce buffers. */
    xTaskCreateWithCaps(battery_task, "battery", 3072, NULL, 3, NULL,
                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_LOGI(TAG, "battery ADC up: ADC2 ch6 (GPIO%d) x%.0f divider",
             PIN_BAT_ADC, (double)BAT_ADC_DIVIDER);
    return ESP_OK;
}
