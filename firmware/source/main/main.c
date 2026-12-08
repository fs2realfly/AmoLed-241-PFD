#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "board.h"
#include "sensors.h"
#include "gps.h"
#include "espnow_rx.h"
#include "flight_data.h"
#include "pfd_ui.h"
#include "console.h"
#include "battery.h"
#include "sdcard.h"
#include "recorder.h"
#include "webmgr.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_LOGI(TAG, "app_main start: SHADOW PRISM 241 fix12.6, IDF %s, reset reason %d",
             esp_get_idf_version(), (int)esp_reset_reason());

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    err = board_init();
    bool ui_ok = (err == ESP_OK);
    if (!ui_ok) {
        ESP_LOGE(TAG, "board init failed (%s) - running headless, console only",
                 esp_err_to_name(err));
    }

    flight_data_init();
    ESP_ERROR_CHECK(sensors_init());
    ESP_ERROR_CHECK(gps_init());
    ESP_ERROR_CHECK(espnow_rx_init());

    /* fix12: battery sense, SD card, flight recorder, Wi-Fi file
     * manager.  None of these are fatal: a missing card or a failed
     * ADC leaves the PFD running, with [NO SD] on the indicator. */
    if (battery_init() != ESP_OK) {
        ESP_LOGW(TAG, "battery sense unavailable");
    }
    if (sdcard_init() != ESP_OK) {
        ESP_LOGW(TAG, "SD card unavailable - recorder disabled");
    }
    ESP_ERROR_CHECK(recorder_init());
    ESP_ERROR_CHECK(webmgr_init());

    if (ui_ok) {
        pfd_ui_init();
        xTaskCreate(board_lvgl_task, "lvgl", 8192, NULL, 6, NULL);
    }
    xTaskCreate(sensors_task, "imu", 4096, NULL, 5, NULL);
    xTaskCreate(flight_data_task, "fdata", 4096, NULL, 4, NULL);

    console_start();
    ESP_LOGI(TAG, "Shadow Prism 241 phase 1 up. Type 'status' on the console.");
}
