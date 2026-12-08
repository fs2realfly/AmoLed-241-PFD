#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/*
 * MicroSD slot (fix12): SDMMC 1-bit (CLK GPIO4, CMD GPIO5,
 * D0 GPIO6), FATFS mounted at SD_MOUNT_POINT ("/sdcard"), with the
 * flight-log directory created at mount time.
 *
 * A missing or unreadable card is NOT fatal: sdcard_init() returns
 * an error, sd_mounted() stays false, the PFD runs normally and the
 * on-screen indicator shows [NO SD].
 */
esp_err_t sdcard_init(void);

bool sd_mounted(void);

/* Free space on the card, in MiB (0 when not mounted / unknown). */
uint32_t sd_free_mb(void);
uint32_t sd_total_mb(void);
