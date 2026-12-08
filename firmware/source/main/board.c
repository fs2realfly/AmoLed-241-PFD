#include "board.h"
#include "board_pins.h"
#include "pfd_ui.h"   /* perf getter for the 15 s summary log */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_sh8601.h"
#include "lvgl.h"

static const char *TAG = "board";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_exio;      /* TCA9554 */
static i2c_master_dev_handle_t s_touch;     /* FT6336 */
static esp_lcd_panel_handle_t  s_panel;
static lv_display_t           *s_disp;

/* ------------------------------------------------------------------ */
/* Small I2C helpers                                                   */
/* ------------------------------------------------------------------ */

static esp_err_t i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg,
                               const uint8_t *data, size_t len)
{
    uint8_t buf[16];
    if (len > sizeof(buf) - 1) return ESP_ERR_INVALID_SIZE;
    buf[0] = reg;
    memcpy(buf + 1, data, len);
    return i2c_master_transmit(dev, buf, len + 1, 100);
}

static esp_err_t i2c_read_reg(i2c_master_dev_handle_t dev, uint8_t reg,
                              uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, 100);
}

static i2c_master_dev_handle_t add_dev(uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_FREQ_HZ,
    };
    i2c_master_dev_handle_t h = NULL;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_bus, &cfg, &h));
    return h;
}

/* ------------------------------------------------------------------ */
/* TCA9554 IO expander (V2: EXIO0 = OLED reset, EXIO1 = touch reset)   */
/* ------------------------------------------------------------------ */

#define TCA9554_REG_INPUT  0x00
#define TCA9554_REG_OUTPUT 0x01
#define TCA9554_REG_CONFIG 0x03

static uint8_t s_exio_out = 0xFF;

static void exio_write_outputs(void)
{
    esp_err_t err = i2c_write_reg(s_exio, TCA9554_REG_OUTPUT, &s_exio_out, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 output write failed: %s", esp_err_to_name(err));
    }
}

static void exio_set(int pin, int level)
{
    if (level) s_exio_out |= (1u << pin);
    else       s_exio_out &= ~(1u << pin);
    ESP_LOGI(TAG, "EXIO%d -> %d (latch=0x%02X)", pin, level, s_exio_out);
    exio_write_outputs();
}

static void exio_dump(const char *when)
{
    uint8_t in = 0, out = 0, cfg = 0;
    esp_err_t e1 = i2c_read_reg(s_exio, TCA9554_REG_INPUT, &in, 1);
    esp_err_t e2 = i2c_read_reg(s_exio, TCA9554_REG_OUTPUT, &out, 1);
    esp_err_t e3 = i2c_read_reg(s_exio, TCA9554_REG_CONFIG, &cfg, 1);
    if (e1 == ESP_OK && e2 == ESP_OK && e3 == ESP_OK) {
        ESP_LOGI(TAG, "TCA9554 %s: INPUT=0x%02X OUTPUT=0x%02X CONFIG=0x%02X",
                 when, in, out, cfg);
    } else {
        ESP_LOGE(TAG, "TCA9554 %s: readback failed (%s/%s/%s)", when,
                 esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3));
    }
}

static esp_err_t exio_init(void)
{
    s_exio = add_dev(ADDR_TCA9554);

    /* Probe: a bare register read proves the expander ACKs on the bus. */
    uint8_t probe = 0;
    esp_err_t err = i2c_read_reg(s_exio, TCA9554_REG_INPUT, &probe, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 probe read failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "TCA9554 probe OK (INPUT=0x%02X)", probe);

    /* Vendor V2 reset sequence (matches the official V2 example, via the
     * rsvpnano bring-up notes): outputs start released (high) 20 ms,
     * asserted (low) 20 ms, then released; panel gets 120 ms before the
     * first init command. EXIO0/EXIO1 are the only outputs; the rest of
     * the expander stays inputs. */
    s_exio_out = 0xFF;
    exio_write_outputs();
    uint8_t cfg = 0xFF & ~((1u << EXIO_OLED_RESET) | (1u << EXIO_TP_RESET));
    err = i2c_write_reg(s_exio, TCA9554_REG_CONFIG, &cfg, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 config write failed: %s", esp_err_to_name(err));
        return err;
    }
    exio_dump("after config (resets released)");
    vTaskDelay(pdMS_TO_TICKS(20));

    exio_set(EXIO_OLED_RESET, 0);
    exio_set(EXIO_TP_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(20));

    exio_set(EXIO_OLED_RESET, 1);           /* release display reset */
    vTaskDelay(pdMS_TO_TICKS(120));
    exio_set(EXIO_TP_RESET, 1);             /* release touch reset */
    vTaskDelay(pdMS_TO_TICKS(50));
    exio_dump("after reset sequence");
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* FT6336 touch (polled)                                               */
/* ------------------------------------------------------------------ */

bool board_touch_read(int *x, int *y)
{
    uint8_t buf[5] = {0};
    if (i2c_read_reg(s_touch, 0x02, buf, sizeof(buf)) != ESP_OK) return false;
    if ((buf[0] & 0x0F) == 0) return false;
    int tx = ((buf[1] & 0x0F) << 8) | buf[2];   /* native portrait 0..449 */
    int ty = ((buf[3] & 0x0F) << 8) | buf[4];   /* native portrait 0..599 */
    /* Native portrait -> landscape, matching MADCTL MX|MV (0x60) set in
     * the panel init table. If the corner test on real hardware
     * disagrees, this transform is the one place to flip. */
    *x = ty;
    *y = (LCD_H_RES_NATIVE - 1) - tx;
    if (*x < 0) *x = 0;
    if (*x > LCD_H_RES - 1) *x = LCD_H_RES - 1;
    if (*y < 0) *y = 0;
    if (*y > LCD_V_RES - 1) *y = LCD_V_RES - 1;
    return true;
}

/* ------------------------------------------------------------------ */
/* RM690B0 display via the esp_lcd_sh8601 driver + RM690B0 init table. */
/*                                                                     */
/* Landscape is done with MADCTL (0x36 = 0x60, MX|MV) inside the init  */
/* table: this driver's swap_xy op is NOT implemented (it returns      */
/* ESP_ERR_NOT_SUPPORTED - that abort was the v1 black-screen bug),    */
/* but its init loop explicitly adopts a MADCTL entry from the vendor  */
/* table. With MV set, the panel exchanges row/column addressing, so   */
/* the native 16 px column offset moves to the RASET axis: the driver  */
/* gap is set to (0, 16), keeping CASET at 0..599 and RASET at         */
/* 16..465, both inside the 482x600 GRAM.                              */
/* ------------------------------------------------------------------ */

static const sh8601_lcd_init_cmd_t s_rm690b0_init[] = {
    {0xFE, (uint8_t[]){0x20}, 1, 0},     /* page 0x20 */
    {0x26, (uint8_t[]){0x0A}, 1, 0},     /* MIPI off */
    {0x24, (uint8_t[]){0x80}, 1, 0},     /* SPI write RAM enable */
    {0x5A, (uint8_t[]){0x51}, 1, 0},     /* SWIRE for BV6804 power IC */
    {0x5B, (uint8_t[]){0x2E}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},     /* page 0 */
    {0x3A, (uint8_t[]){0x55}, 1, 0},     /* COLMOD: 16 bit/pixel */
    {0x36, (uint8_t[]){0x60}, 1, 0},     /* MADCTL: MX|MV = landscape */
    {0xC2, NULL, 0, 10},
    {0x35, (uint8_t[]){0x00}, 1, 0},     /* TE on */
    {0x53, (uint8_t[]){0x20}, 1, 0},     /* WRCTRLD: brightness reg active */
    {0x51, (uint8_t[]){0x00}, 1, 0},     /* brightness 0 while starting */
    {0x11, NULL, 0, 120},                /* SLPOUT */
    {0x29, NULL, 0, 10},                 /* DISPON */
    {0x51, (uint8_t[]){0xD0}, 1, 0},     /* brightness ~82% */
};

/* LVGL flush strategy (fix4): DIRECT mode with a single full-frame
 * buffer in PSRAM, a SYNCHRONOUS strip flush, and - the fix4 change -
 * every strip is copied through an INTERNAL-RAM bounce buffer before
 * being handed to the panel, exactly like the self-test frames.
 *
 * What actually killed fix3 on hardware (full boot log + IDF source
 * analysis; the whole chain, in order):
 *  1. The first flush's strip y=0 was DMA'd straight out of the PSRAM
 *     frame buffer. ESP32-S3 SPI DMA feeding an 80 MHz QSPI panel
 *     from PSRAM underflows: the SPI ISR's PSRAM error check
 *     (spi_trans_dma_error_check) sets SPI_TRANS_DMA_TX_FAIL on the
 *     completed transaction even though the pixels land on screen.
 *  2. draw_bitmap does not recycle that result itself; the NEXT
 *     strip's CASET (panel_io_spi_tx_param) recycles it via
 *     spi_device_get_trans_result(), which maps the DMA-fail flag to
 *     ESP_ERR_INVALID_STATE -> "recycle spi transactions failed",
 *     and panel_io_spi_tx_param returns WITHOUT decrementing
 *     num_trans_inflight, desyncing the panel IO's accounting.
 *  3. fix3 logged the y=50 error and continued to strip y=100, whose
 *     CASET recycle then blocked in get_trans_result(portMAX_DELAY)
 *     on a phantom in-flight transaction that no longer exists -
 *     inside the driver, where no watchdog of ours can fire. The
 *     flush callback never returned, flush_ready was never called,
 *     and LVGL spun in wait_for_flushing(), starving the I2C and
 *     USB tasks (the downstream timeouts seen on the console).
 * The self-tests never hit this because their buffers are internal
 * RAM: the ISR fail check is gated on the buffer being in external
 * RAM, so their transfers can never be flagged, and every recycle
 * returns ESP_OK.
 *
 * Fix4 construction, by link in that chain:
 *  - Bounce buffer (link 1+2): strips are memcpy'd from the PSRAM
 *    frame into a 60 KB internal DMA buffer (the self-tests' exact
 *    buffer strategy) and draw_bitmap is called on that. No transfer
 *    can carry DMA fail flags, so no recycle can fail with
 *    INVALID_STATE and the in-flight accounting cannot desync.
 *  - Clean completion accounting (defence in depth): the completion
 *    semaphore is created and the panel-IO callback registered only
 *    AFTER the self-tests, immediately before LVGL starts, and the
 *    count is verified zero there - no completion from any earlier
 *    transfer can exist in it. (In fix3 the semaphore was created
 *    before the panel IO and accumulated the 18 self-test gives;
 *    its start-of-flush drain happened to mask that, but the pairing
 *    no longer relies on draining.) The per-flush drain stays, to
 *    re-sync after a watchdog-abandoned strip whose give may land
 *    late.
 *  - Bounded retry (link 2, other sources): if draw_bitmap still
 *    returns ESP_ERR_INVALID_STATE (e.g. the SPI driver's transient
 *    "polling transaction not terminated" check), the same strip is
 *    retried after 2 ms, up to 100 ms per strip. A failed attempt
 *    queues no color chunk on these paths, so retrying cannot
 *    double-send or unbalance the semaphore pairing.
 *  - Exactly-once flush_ready (link 3): every path through the
 *    callback - success, strip error, retry exhaustion, watchdog -
 *    reaches a single exit point that calls lv_display_flush_ready()
 *    exactly once, from the LVGL task. No path can leave
 *    disp->flushing set, so LVGL can never wedge in
 *    wait_for_flushing() again; the worst case is one dropped frame.
 * The frame source is the stored buffer pointer - no px_map math
 * (in LVGL 9.6 DIRECT mode px_map is already the buffer base). */
static SemaphoreHandle_t s_flush_done_sem;
static uint8_t *s_frame_buf;    /* full frame, PSRAM */
/* fix12.4 flush geometry: strips are s_strip_h rows tall (50, or 25
 * if internal RAM ran short at init), pushed through ONE internal-RAM
 * bounce buffer, so the fix4 strict serialization applies. fix10 used
 * 100-row strips and tried for two buffers (pipelined memcpy/DMA),
 * but that pinned up to 240,000 B of internal DMA RAM; on real
 * hardware only one 100-row buffer (120,000 B) fit, and the internal
 * pool it left behind was too small for the Wi-Fi AP beacon buffer
 * and the KML task stack (the fix12.3 field failures). Total DMA
 * bytes per frame are unchanged by strip height and the per-strip
 * overhead is small, so 50-row strips cost <1 FPS while freeing
 * ~60 KB of internal RAM permanently for the Wi-Fi AP and stacks. */
static uint8_t *s_bounce_buf[2];   /* strip(s), internal DMA RAM */
static int s_bounce_count;
static int s_strip_h = 50;
static bool s_first_flush_logged;

/* ---- flush / LVGL-loop instrumentation (fix10) ----
 * Accumulators roll into s_perf_pub roughly once per second (flush
 * side inside the flush callback, handler side inside the LVGL
 * task). All writers run in the LVGL task; readers (console) may
 * see a half-updated struct - acceptable for diagnostics. */
static uint64_t s_perf_flush_us, s_perf_copy_us;
static uint32_t s_perf_flush_calls, s_perf_strips;
static int64_t  s_perf_window_t0_us;
static board_perf_t s_perf_pub;

void board_get_perf(board_perf_t *out) { *out = s_perf_pub; }

static void perf_roll_flush_window(int64_t now_us)
{
    if (s_perf_window_t0_us == 0) { s_perf_window_t0_us = now_us; return; }
    if (now_us - s_perf_window_t0_us < 1000000) return;
    float calls = s_perf_flush_calls ? (float)s_perf_flush_calls : 1.0f;
    float win_s = (float)(now_us - s_perf_window_t0_us) / 1000000.0f;
    s_perf_pub.flush_ms  = (float)(s_perf_flush_us / 1000.0) / calls;
    s_perf_pub.copy_ms   = (float)(s_perf_copy_us / 1000.0) / calls;
    s_perf_pub.xfer_ms   = s_perf_pub.flush_ms - s_perf_pub.copy_ms;
    if (s_perf_pub.xfer_ms < 0.0f) s_perf_pub.xfer_ms = 0.0f;
    s_perf_pub.strips    = (float)s_perf_strips / calls;
    s_perf_pub.flush_fps = (float)s_perf_flush_calls / win_s;
    s_perf_flush_us = 0;
    s_perf_copy_us = 0;
    s_perf_flush_calls = 0;
    s_perf_strips = 0;
    s_perf_window_t0_us = now_us;
}

static bool on_color_done(esp_lcd_panel_io_handle_t io,
                          esp_lcd_panel_io_event_data_t *edata,
                          void *user_ctx)
{
    SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;
    if (sem) {
        BaseType_t hpw = pdFALSE;
        xSemaphoreGiveFromISR(sem, &hpw);
        return hpw == pdTRUE;
    }
    return false;
}

static void lvgl_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)px_map;   /* DIRECT mode: push from the stored full frame */
    int64_t t0 = esp_timer_get_time();
    uint64_t copy_us = 0;

    /* fix10: push only the invalidated Y range. In DIRECT mode LVGL
     * renders each invalid area into the frame buffer and calls us
     * once per area; fix4 pushed all 450 rows on every call, so one
     * visual frame with several disjoint areas (ADI + tapes + top
     * bar) cost several full-frame pushes. Windows remain FULL WIDTH
     * - the MV addressing shears partial-width windows (fix1) - only
     * the Y window narrows, chunked from the area's first row (strip
     * windows may start at any Y; the self-tests push full-width
     * bands the same way). */
    int y0 = 0, y1 = LCD_V_RES;
    if (area) {
        y0 = area->y1;
        y1 = area->y2 + 1;
        if (y0 < 0) y0 = 0;
        if (y1 > LCD_V_RES) y1 = LCD_V_RES;
        if (y1 <= y0) { y0 = 0; y1 = LCD_V_RES; }
    }
    const int strips = (y1 - y0 + s_strip_h - 1) / s_strip_h;

    /* Re-sync the completion pairing: drop a give left over from a
     * strip a previous flush abandoned at the watchdog (its transfer
     * may have completed late). With the callback registered only
     * after the self-tests, nothing older than that can be in here. */
    int drained = 0;
    while (xSemaphoreTake(s_flush_done_sem, 0) == pdTRUE) drained++;
    if (drained > 0) {
        ESP_LOGW(TAG, "flush: drained %d stale completion(s)", drained);
    }
    esp_err_t first_err = ESP_OK;
    bool watchdog_hit = false;
    int strips_sent = 0;
    for (int k = 0; k < strips; k++) {
        const int y = y0 + k * s_strip_h;
        int rows = y1 - y;
        if (rows > s_strip_h) rows = s_strip_h;
        const int y_end = y + rows;
        const uint8_t *src = s_frame_buf + (size_t)y * LCD_H_RES * sizeof(uint16_t);
        const size_t strip_bytes = (size_t)LCD_H_RES * rows * sizeof(uint16_t);
        uint8_t *bounce = s_bounce_buf[s_bounce_count > 1 ? (k & 1) : 0];

        if (k > 0 && s_bounce_count == 1) {
            /* Single buffer: the previous strip's DMA reads this
             * very buffer, so it must complete before the memcpy
             * below overwrites it (fix4 serialization). */
            if (xSemaphoreTake(s_flush_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
                ESP_LOGE(TAG, "flush watchdog: strip y=%d did not complete "
                         "within 500 ms - forcing flush ready", y - s_strip_h);
                watchdog_hit = true;
                goto done;
            }
        }
        /* Via the internal bounce buffer - never DMA from PSRAM
         * (see the strategy comment above). With two buffers this
         * memcpy overlaps the previous strip's DMA, which reads the
         * OTHER buffer. */
        int64_t copy_t0 = esp_timer_get_time();
        memcpy(bounce, src, strip_bytes);
        copy_us += (uint64_t)(esp_timer_get_time() - copy_t0);
        if (k > 0 && s_bounce_count > 1) {
            /* Now wait out the previous strip before issuing this
             * one: at most one color transfer is ever in flight. */
            if (xSemaphoreTake(s_flush_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
                ESP_LOGE(TAG, "flush watchdog: strip y=%d did not complete "
                         "within 500 ms - forcing flush ready", y - s_strip_h);
                watchdog_hit = true;
                goto done;
            }
        }
        /* Issue the strip, retrying the transient INVALID_STATE
         * busy-queue return for up to ~100 ms. */
        esp_err_t err = ESP_OK;
        int waited_ms = 0;
        for (;;) {
            err = esp_lcd_panel_draw_bitmap(s_panel, 0, y,
                                            LCD_H_RES, y_end, bounce);
            if (err != ESP_ERR_INVALID_STATE || waited_ms >= 100) break;
            vTaskDelay(pdMS_TO_TICKS(2));
            waited_ms += 2;
        }
        if (err != ESP_OK) {
            if (first_err == ESP_OK) first_err = err;
            ESP_LOGE(TAG, "flush strip y=%d failed after %d ms of "
                     "retries: %s - abandoning this frame",
                     y, waited_ms, esp_err_to_name(err));
            goto done;   /* no completion callback will come for it */
        }
        strips_sent++;
    }
    /* Wait out the final strip before handing the frame back. */
    if (strips_sent > 0 &&
        xSemaphoreTake(s_flush_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
        ESP_LOGE(TAG, "flush watchdog: final strip did not complete "
                 "within 500 ms - forcing flush ready");
        watchdog_hit = true;
    }
done:
    ;
    int64_t elapsed_us = esp_timer_get_time() - t0;
    int64_t elapsed_ms = elapsed_us / 1000;
    /* Single exit point: exactly one flush_ready per flush_cb call,
     * on every path, so disp->flushing can never be left set. */
    lv_display_flush_ready(disp);
    s_perf_flush_us += (uint64_t)elapsed_us;
    s_perf_copy_us += copy_us;
    s_perf_flush_calls++;
    s_perf_strips += (uint32_t)strips_sent;
    perf_roll_flush_window(esp_timer_get_time());
    if (!watchdog_hit && elapsed_ms > 500) {
        ESP_LOGE(TAG, "flush watchdog: flush took %lld ms (> 500 ms)",
                 (long long)elapsed_ms);
    }
    if (!s_first_flush_logged) {
        s_first_flush_logged = true;
        ESP_LOGI(TAG, "first LVGL flush complete: area (%d,%d)-(%d,%d), "
                 "%d of %d strips sent, %lld ms, first err=%s",
                 area ? area->x1 : 0, area ? area->y1 : 0,
                 area ? area->x2 : 0, area ? area->y2 : 0, strips_sent,
                 strips, (long long)elapsed_ms, esp_err_to_name(first_err));
    }
}

static void lvgl_touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    int x = 0, y = 0;
    if (board_touch_read(&x, &y)) {
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

static uint32_t lvgl_tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Best-effort panel ID read (RDDID 0x04) over the QSPI read opcode.
 * Purely diagnostic: whatever comes back (or the error) is logged and
 * execution continues either way. */
static void panel_id_probe(esp_lcd_panel_io_handle_t io)
{
    uint8_t id[3] = {0, 0, 0};
    int cmd = (int)((0x03u << 24) | (0x04u << 8));  /* QSPI read opcode + RDDID */
    esp_err_t err = esp_lcd_panel_io_rx_param(io, cmd, id, sizeof(id));
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "panel ID probe (RDDID): %02X %02X %02X", id[0], id[1], id[2]);
    } else {
        ESP_LOGW(TAG, "panel ID probe not available: %s (continuing)",
                 esp_err_to_name(err));
    }
}

/* Paint the whole panel solid red straight through esp_lcd (no LVGL),
 * so "panel + QSPI path alive" is distinguishable from any UI problem.
 * Bytes are written MSB-first ({0xF8, 0x00} = RGB565 red on the wire),
 * independent of CPU endianness or LVGL colour-format settings. */
static void panel_red_selftest(void)
{
    const int strip_h = 50;
    const size_t strip_bytes = LCD_H_RES * strip_h * 2;
    uint8_t *buf = heap_caps_malloc(strip_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) {
        ESP_LOGE(TAG, "red selftest: no memory for strip buffer");
        return;
    }
    for (size_t i = 0; i < strip_bytes; i += 2) {
        buf[i] = 0xF8;
        buf[i + 1] = 0x00;
    }
    for (int y = 0; y < LCD_V_RES; y += strip_h) {
        int y_end = y + strip_h;
        if (y_end > LCD_V_RES) y_end = LCD_V_RES;
        esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, y, LCD_H_RES, y_end, buf);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "red selftest: draw_bitmap at y=%d failed: %s",
                     y, esp_err_to_name(err));
            break;
        }
    }
    heap_caps_free(buf);
    ESP_LOGI(TAG, "red selftest frame drawn - holding 1 s");
    vTaskDelay(pdMS_TO_TICKS(1000));
}

/* Measurement pattern, drawn through the same direct full-width strip
 * writes as the red frame: white grid lines every 60 px, a white
 * border on the very edge, a red horizontal centre line and a green
 * vertical centre line, on black. Any residual shear shows as slanted
 * grid lines, any offset as a displaced border, and the centre lines
 * pin down the frame middle - all measurable from one photo. */
static void panel_pattern_selftest(void)
{
    const int strip_h = 50;
    const size_t strip_bytes = LCD_H_RES * strip_h * 2;
    uint8_t *buf = heap_caps_malloc(strip_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) {
        ESP_LOGE(TAG, "pattern selftest: no memory for strip buffer");
        return;
    }
    for (int y0 = 0; y0 < LCD_V_RES; y0 += strip_h) {
        int y_end = y0 + strip_h;
        if (y_end > LCD_V_RES) y_end = LCD_V_RES;
        for (int y = y0; y < y_end; y++) {
            for (int x = 0; x < LCD_H_RES; x++) {
                uint8_t hi = 0x00, lo = 0x00;                    /* black */
                bool grid = (x % 60) < 3 || (y % 60) < 3;
                bool border = x < 3 || x >= LCD_H_RES - 3 ||
                              y < 3 || y >= LCD_V_RES - 3;
                if (grid || border) { hi = 0xFF; lo = 0xFF; }    /* white */
                if (y >= 223 && y <= 225) { hi = 0xF8; lo = 0x00; }  /* red H centre */
                if (x >= 299 && x <= 301) { hi = 0x07; lo = 0xE0; }  /* green V centre */
                size_t i = ((size_t)(y - y0) * LCD_H_RES + (size_t)x) * 2;
                buf[i] = hi;
                buf[i + 1] = lo;
            }
        }
        esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, y0,
                                                  LCD_H_RES, y_end, buf);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "pattern selftest: draw_bitmap at y=%d failed: %s",
                     y0, esp_err_to_name(err));
            break;
        }
    }
    heap_caps_free(buf);
    ESP_LOGI(TAG, "pattern selftest drawn (60 px grid + border + centre "
             "lines) - holding 2 s");
    vTaskDelay(pdMS_TO_TICKS(2000));
}

static esp_err_t display_init(void)
{
    ESP_LOGI(TAG, "display_init: SPI bus (CS=%d CLK=%d D0-%d=%d/%d/%d/%d)",
             PIN_LCD_CS, PIN_LCD_CLK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3);
    spi_bus_config_t bus_cfg = {
        .sclk_io_num = PIN_LCD_CLK,
        .data0_io_num = PIN_LCD_D0,
        .data1_io_num = PIN_LCD_D1,
        .data2_io_num = PIN_LCD_D2,
        .data3_io_num = PIN_LCD_D3,
        .max_transfer_sz = LCD_H_RES * 160 * sizeof(uint16_t),
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: SPI bus OK");

    /* No completion callback yet (fix4): the IO is created with a
     * NULL on_color_trans_done, so the self-test transfers below
     * cannot record completions anywhere. The flush-completion
     * semaphore is created and the callback registered only AFTER
     * the self-tests, immediately before LVGL starts - see below. */
    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_spi_config_t io_cfg =
        SH8601_PANEL_IO_QSPI_CONFIG(PIN_LCD_CS, NULL, NULL);
    io_cfg.pclk_hz = 80 * 1000 * 1000;
    err = esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_io_spi failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: panel IO created (QSPI, %d Hz)", io_cfg.pclk_hz);

    sh8601_vendor_config_t vendor = {
        .init_cmds = s_rm690b0_init,
        .init_cmds_size = sizeof(s_rm690b0_init) / sizeof(s_rm690b0_init[0]),
        .flags = { .use_qspi_interface = 1 },
    };
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = -1,   /* reset handled through the TCA9554 */
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor,
    };
    err = esp_lcd_new_panel_sh8601(io, &panel_cfg, &s_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_sh8601 failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: panel created");

    err = esp_lcd_panel_reset(s_panel);   /* software reset (no GPIO) */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_reset failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: software reset done");

    err = esp_lcd_panel_init(s_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: init commands sent (MADCTL 0x60 MX|MV landscape)");

    panel_id_probe(io);

    /* With MV set the 16 px native column offset sits on the RASET axis. */
    err = esp_lcd_panel_set_gap(s_panel, 0, LCD_X_OFFSET);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_set_gap failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: gap set to (0, %d)", LCD_X_OFFSET);

    err = esp_lcd_panel_disp_on_off(s_panel, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_panel_disp_on_off failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "display_init: DISPON sent");

    /* Boot sequence is strictly ordered: the self-tests run to
     * completion here, BEFORE LVGL exists. The UI is created by
     * pfd_ui_init() after board_init() returns, and the LVGL task -
     * the only place lv_timer_handler() runs - starts after that, so
     * no LVGL flush can ever overlap the self-test frames. */
    panel_red_selftest();
    panel_pattern_selftest();
    ESP_LOGI(TAG, "display_init: self-tests complete - starting LVGL");

    /* Arm the flush-completion channel only now (fix4): create the
     * semaphore and register the panel-IO completion callback with it
     * as context. No transfer before this point could give the
     * semaphore (the IO had no callback registered), so its count is
     * zero by construction; drain and verify anyway, and log it. */
    s_flush_done_sem = xSemaphoreCreateCounting(32, 0);
    if (!s_flush_done_sem) return ESP_ERR_NO_MEM;
    err = esp_lcd_panel_io_register_event_callbacks(io,
            &(esp_lcd_panel_io_callbacks_t){
                .on_color_trans_done = on_color_done,
            }, s_flush_done_sem);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register panel IO callbacks failed: %s",
                 esp_err_to_name(err));
        return err;
    }
    int pre_drained = 0;
    while (xSemaphoreTake(s_flush_done_sem, 0) == pdTRUE) pre_drained++;
    ESP_LOGI(TAG, "display_init: flush completion armed after "
             "self-tests (drained %d stale, count now %u)",
             pre_drained,
             (unsigned)uxSemaphoreGetCount(s_flush_done_sem));

    /* Internal-RAM strip bounce buffer for the flush (fix4): the
     * self-tests' buffer class - DMA from internal RAM can never be
     * flagged with the PSRAM underflow fail bits.
     * fix12.4 allocation ladder: ONE 50-row buffer (60,000 B), falling
     * back to ONE 25-row buffer (30,000 B). Never two buffers and
     * never 100-row strips: fix10's ladder pinned up to 240,000 B of
     * internal DMA RAM (120,000 B on Rick's board), and the internal
     * pool that remained was too small for the Wi-Fi AP beacon buffer
     * and the KML task stack (fix12.3 field failures). Total DMA bytes
     * per frame are unchanged by strip height; the per-strip overhead
     * is small, and the ~60 KB freed here is required by the Wi-Fi AP
     * and task stacks. Display init runs before WiFi starts, so
     * internal RAM is at its freest here. */
    s_strip_h = 50;
    s_bounce_buf[0] = heap_caps_malloc(LCD_H_RES * 50 * sizeof(uint16_t),
                                       MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_bounce_count = s_bounce_buf[0] ? 1 : 0;
    if (!s_bounce_buf[0]) {
        s_strip_h = 25;
        s_bounce_buf[0] = heap_caps_malloc(LCD_H_RES * 25 * sizeof(uint16_t),
                                           MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        s_bounce_count = s_bounce_buf[0] ? 1 : 0;
    }
    if (!s_bounce_buf[0]) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "display_init: flush geometry %d-row strips x %d "
             "bounce buffer(s); internal RAM free now %u B",
             s_strip_h, s_bounce_count,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    /* LVGL port. RGB565_SWAPPED: the panel takes the high byte first on
     * the wire; Arduino_GFX and ESPHome both swap for this panel, and a
     * plain little-endian buffer would swap red/blue.
     * DIRECT mode with one full-frame PSRAM buffer and the synchronous
     * strip flush via the internal bounce buffer (fix4, see the flush
     * callback): LVGL renders changed regions into the frame buffer
     * and every flush pushes the invalidated Y range in full-width
     * self-test-shaped strips, at most one transfer in flight
     * (fix10). */
    lv_init();
    lv_tick_set_cb(lvgl_tick_cb);
    s_disp = lv_display_create(LCD_H_RES, LCD_V_RES);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565_SWAPPED);
    const size_t buf_bytes = LCD_H_RES * LCD_V_RES * sizeof(uint16_t);
    s_frame_buf = heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM);
    if (!s_frame_buf) return ESP_ERR_NO_MEM;
    lv_display_set_buffers(s_disp, s_frame_buf, NULL, buf_bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, lvgl_flush_cb);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, lvgl_touch_cb);
    ESP_LOGI(TAG, "display_init: LVGL port ready (600x450 DIRECT "
             "full-frame, RGB565 swapped, synchronous strip flush "
             "via internal bounce buffer)");
    return ESP_OK;
}

/* ------------------------------------------------------------------ */

esp_err_t board_init(void)
{
    ESP_LOGI(TAG, "board_init: start (V2 pin map)");
    /* GPIO16 is the battery-path hold/latch (BAT_ON in the vendor
     * examples): drive it high so the board stays powered on battery.
     * It is NOT a panel power gate - V2 has no EXIO panel-power enable
     * (V1's PWR_EN on EXIO1 is "no longer used" per the V1/V2 table). */
    gpio_config_t pwr = {
        .pin_bit_mask = 1ULL << PIN_LCD_POWER,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&pwr));
    gpio_set_level(PIN_LCD_POWER, 1);
    ESP_LOGI(TAG, "board_init: GPIO%d (battery hold) = 1", PIN_LCD_POWER);

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_PORT_NUM,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = true },
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &s_bus));
    ESP_LOGI(TAG, "board_init: I2C bus ready (SDA=%d SCL=%d)", PIN_I2C_SDA, PIN_I2C_SCL);

    esp_err_t err = exio_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 expander not responding: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "board_init: TCA9554 ready, resets released");
    s_touch = add_dev(ADDR_FT6336);

    err = display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "board ready: RM690B0 600x450 landscape, FT6336 polled");
    return ESP_OK;
}

i2c_master_bus_handle_t board_i2c_bus(void)
{
    return s_bus;
}

void board_lvgl_task(void *arg)
{
    (void)arg;
    const int64_t task_t0 = esp_timer_get_time();
    int64_t handler_win_t0 = task_t0;
    uint64_t handler_win_us = 0;
    bool logged_15s = false;
    for (;;) {
        int64_t h0 = esp_timer_get_time();
        uint32_t wait = lv_timer_handler();
        int64_t h1 = esp_timer_get_time();
        handler_win_us += (uint64_t)(h1 - h0);
        /* Roll the handler-busy window (~1 s) into the published
         * perf struct; the flush side rolls its own window. */
        if (h1 - handler_win_t0 >= 1000000) {
            s_perf_pub.handler_busy =
                100.0f * (float)handler_win_us / (float)(h1 - handler_win_t0);
            handler_win_us = 0;
            handler_win_t0 = h1;
        }
        /* One summary line 15 s after the UI starts (fix10): the
         * frame-time breakdown in one place in the boot log. */
        if (!logged_15s && h1 - task_t0 >= 15000000) {
            logged_15s = true;
            board_perf_t bp;
            pfd_perf_t pp;
            board_get_perf(&bp);
            pfd_ui_get_perf(&pp);
            ESP_LOGI(TAG, "perf @15s: fps=%.1f | canvas att=%.1f ms "
                     "tapes=%.1f ms | flush=%.1f ms (copy %.1f + xfer "
                     "%.1f) strips=%.1f flush/s=%.1f | handler busy "
                     "%.0f%%",
                     pp.fps, pp.att_ms, pp.tapes_ms, bp.flush_ms,
                     bp.copy_ms, bp.xfer_ms, bp.strips, bp.flush_fps,
                     bp.handler_busy);
        }
        if (wait > 20) wait = 20;
        vTaskDelay(pdMS_TO_TICKS(wait < 2 ? 2 : wait));
    }
}
