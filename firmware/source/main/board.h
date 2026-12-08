#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

/* Power, I2C bus, IO expander, display reset/touch reset sequencing,
 * RM690B0 panel bring-up and the LVGL port (display + touch indev).
 * Call once from app_main before anything else touches the hardware. */
esp_err_t board_init(void);

/* Shared I2C bus handle (touch/IMU/RTC/expander all live on it). */
i2c_master_bus_handle_t board_i2c_bus(void);

/* Poll the FT6336. Returns true while a finger is down; x/y are already
 * transformed into landscape screen coordinates (600x450). */
bool board_touch_read(int *x, int *y);

/* Run the LVGL timer loop forever (never returns). Spawn as a task. */
void board_lvgl_task(void *arg);

/* Flush/loop instrumentation (fix10). Averages are over the most
 * recent ~1 s window, rolled inside the flush callback and the LVGL
 * task; safe to read from any task. */
typedef struct {
    float flush_ms;      /* avg lvgl_flush_cb duration per call */
    float copy_ms;       /*   of which: PSRAM -> bounce memcpy */
    float xfer_ms;       /*   of which: issue + DMA completion waits */
    float strips;        /* avg full-width strips pushed per flush */
    float flush_fps;     /* flush completions per second */
    float handler_busy;  /* % of wall time inside lv_timer_handler */
} board_perf_t;

void board_get_perf(board_perf_t *out);
