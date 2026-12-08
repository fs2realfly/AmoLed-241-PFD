#include "espnow_rx.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"

static const char *TAG = "espnow";

static SemaphoreHandle_t s_lock;
static pfd_telemetry_t s_latest;
static bool s_have;
static uint32_t s_frames;
static int64_t s_last_ms = -1;

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    (void)info;
    if (len != (int)sizeof(pfd_telemetry_t)) return;
    pfd_telemetry_t f;
    memcpy(&f, data, sizeof(f));
    if (f.magic != PFD_TELEM_MAGIC || f.version != 1) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_latest = f;
    s_have = true;
    s_frames++;
    s_last_ms = esp_timer_get_time() / 1000;
    xSemaphoreGive(s_lock);
}

esp_err_t espnow_rx_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));
    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    ESP_LOGI(TAG, "ESP-NOW receiver up, STA MAC %02x:%02x:%02x:%02x:%02x:%02x, channel 1",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return ESP_OK;
}

static bool s_paused;

void espnow_rx_pause(void)
{
    if (s_paused) return;
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    s_paused = true;
    ESP_LOGI(TAG, "ESP-NOW receiver paused (Wi-Fi file manager active)");
}

void espnow_rx_resume(void)
{
    if (!s_paused) return;
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(recv_cb));
    s_paused = false;
    ESP_LOGI(TAG, "ESP-NOW receiver resumed");
}

bool espnow_rx_is_paused(void)
{
    return s_paused;
}

bool espnow_get_latest(pfd_telemetry_t *out, uint32_t *frame_count, int64_t *last_rx_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_have && out) *out = s_latest;
    if (frame_count) *frame_count = s_frames;
    if (last_rx_ms) *last_rx_ms = s_last_ms;
    bool have = s_have;
    xSemaphoreGive(s_lock);
    return have;
}
