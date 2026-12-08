#include "sdcard.h"
#include "board_pins.h"

#include <sys/stat.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"

static const char *TAG = "sdcard";

static sdmmc_card_t *s_card;

esp_err_t sdcard_init(void)
{
    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;                    /* 1-bit: only D0 is wired */
    slot.clk = PIN_SD_CLK;
    slot.cmd = PIN_SD_CMD;
    slot.d0 = PIN_SD_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host,
                                            &slot, &mount_cfg, &s_card);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SD mount failed (%s) - recorder unavailable, "
                      "PFD continues without it", esp_err_to_name(err));
        s_card = NULL;
        return err;
    }
    mkdir(FLIGHT_LOG_DIR, 0775);       /* fine if it already exists */
    struct stat st;
    if (stat(FLIGHT_LOG_DIR, &st) != 0) {
        ESP_LOGW(TAG, "cannot create %s - recorder unavailable",
                 FLIGHT_LOG_DIR);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "SD mounted at %s: %llu MB total, %u MB free",
             SD_MOUNT_POINT,
             (unsigned long long)((uint64_t)s_card->csd.capacity *
                                  s_card->csd.sector_size / (1024 * 1024)),
             (unsigned)sd_free_mb());
    return ESP_OK;
}

bool sd_mounted(void)
{
    return s_card != NULL;
}

static bool vfs_stat(uint64_t *free_b, uint64_t *total_b)
{
    /* fix12.1: the IDF FATFS VFS layer does not implement statvfs at
     * all (no statvfs op in components/fatfs/vfs/vfs_fat.c), so the
     * old statvfs() call always failed and free/total read as 0 MB.
     * esp_vfs_fat_info() is the supported path: it wraps FatFs
     * f_getfree() and computes free = free_clusters * csize sectors,
     * total = (n_fatent - 2) * csize sectors. */
    if (!s_card) return false;
    return esp_vfs_fat_info(SD_MOUNT_POINT, total_b, free_b) == ESP_OK;
}

uint32_t sd_free_mb(void)
{
    uint64_t f = 0, t = 0;
    return vfs_stat(&f, &t) ? (uint32_t)(f / (1024 * 1024)) : 0;
}

uint32_t sd_total_mb(void)
{
    uint64_t f = 0, t = 0;
    return vfs_stat(&f, &t) ? (uint32_t)(t / (1024 * 1024)) : 0;
}
