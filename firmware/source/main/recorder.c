#include "recorder.h"
#include "board_pins.h"
#include "sdcard.h"
#include "gps.h"
#include "flight_data.h"
#include "sensors.h"
#include "battery.h"
#include "kml.h"
#include "kml_clean.h"
#include "esp_heap_caps.h"
#include "webmgr.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"

static const char *TAG = "recorder";

#define REC_PERIOD_MS   100            /* 10 Hz */
#define REC_CMD_NONE    0
#define REC_CMD_START   1
#define REC_CMD_STOP    2

static SemaphoreHandle_t s_lock;
static recorder_status_t s_status;
static volatile int s_cmd = REC_CMD_NONE;

/* fix12.3: number of stop-triggered KML conversions spawned but
 * not yet finished.  Guarded by s_lock; s_status.converting mirrors
 * (count > 0) and drives the [KML...] indicator: after a stop the
 * CSV is flushed+closed first, then the indicator stays on
 * [KML...] until every queued conversion has run to its end.
 * A counter (not a plain bool) so back-to-back stops cannot clear
 * the flag while an earlier conversion is still queued behind the
 * kml_job gate.  Web-triggered conversions never touch this
 * counter - they only use the kml_job gate in kml.c. */
static int s_convert_pending;

static void convert_note_start(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_convert_pending++;
    s_status.converting = true;
    xSemaphoreGive(s_lock);
}

static void convert_note_done(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_convert_pending > 0) s_convert_pending--;
    s_status.converting = s_convert_pending > 0;
    xSemaphoreGive(s_lock);
}

/* File state is owned by the logging task alone. */
static FILE *s_file;
static char s_file_path[96];
static char s_file_buf[4096];          /* stdio buffer: >= 4 KB flushes */

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static const char CSV_HEADER[] =
    "Millis,Date,Time,Fix,Sats,HDOP,Lat,Lon,Alt_m,Speed_kmh,"
    "Course_deg,Roll_deg,Pitch_deg,Heading_deg,AccX_g,AccY_g,"
    "AccZ_g,GLoad,Bat_V\n";

/* ---- civil date <-> day count (for GPS midnight rollover) -------- */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2) / 5 +
                   (unsigned)(d - 1);
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp + (mp < 10 ? 3 : -9));
    *y = (int)((int64_t)yoe + era * 400) + (*m <= 2);
}

/* "YYYY-MM-DD" written digit by digit: the civil-date ints are
 * unbounded as far as the compiler's -Wformat-truncation analysis
 * is concerned, and this form is provably 10 chars + NUL. */
static void fmt_ymd(char *out, size_t out_sz, int y, int m, int d)
{
    if (out_sz < 11) {
        if (out_sz) out[0] = 0;
        return;
    }
    if (y < 0) y = 0;
    if (y > 9999) y = 9999;
    if (m < 0) m = 0;
    if (m > 99) m = 99;
    if (d < 0) d = 0;
    if (d > 99) d = 99;
    out[0] = (char)('0' + y / 1000);
    out[1] = (char)('0' + (y / 100) % 10);
    out[2] = (char)('0' + (y / 10) % 10);
    out[3] = (char)('0' + y % 10);
    out[4] = '-';
    out[5] = (char)('0' + m / 10);
    out[6] = (char)('0' + m % 10);
    out[7] = '-';
    out[8] = (char)('0' + d / 10);
    out[9] = (char)('0' + d % 10);
    out[10] = 0;
}

/* Date + time-of-day for one log row.  GPS UTC is authoritative:
 * the 1 Hz NMEA time is extrapolated with esp_timer so the .mmm
 * field is real.  Falls back to the merged RTC clock (1 s steps,
 * sub-second phase arbitrary) and finally to zeros. */
static void row_timestamp(const gps_state_t *g, const pfd_view_t *v,
                          char *date, size_t dsz, char *tod, size_t tsz)
{
    int64_t now = now_ms();
    if (g->time_valid && g->last_time_ms > 0 &&
        now - g->last_time_ms < 5000 && g->year > 0) {
        int64_t tod_ms = ((int64_t)g->utc_hh * 3600 + g->utc_mm * 60 +
                          g->utc_ss) * 1000 + (now - g->last_time_ms);
        int64_t days = days_from_civil(g->year, g->mon, g->day) +
                       tod_ms / 86400000;
        tod_ms %= 86400000;
        int y, mo, d;
        civil_from_days(days, &y, &mo, &d);
        fmt_ymd(date, dsz, y, mo, d);
        snprintf(tod, tsz, "%02d:%02d:%02d.%03d",
                 (int)(tod_ms / 3600000),
                 (int)(tod_ms / 60000) % 60,
                 (int)(tod_ms / 1000) % 60,
                 (int)(tod_ms % 1000));
        return;
    }
    if (v->time_valid) {
        fmt_ymd(date, dsz, v->year, v->mon, v->day);
        snprintf(tod, tsz, "%02d:%02d:%02d.%03d", v->hh, v->mm, v->ss,
                 (int)(now % 1000));
        return;
    }
    snprintf(date, dsz, "0000-00-00");
    snprintf(tod, tsz, "00:00:00.000");
}

static int row_fix(const gps_state_t *g, int64_t now)
{
    bool gps_fresh = g->last_sentence_ms > 0 &&
                     now - g->last_sentence_ms <= 3000;
    if (!gps_fresh) return 0;
    bool gsa_fresh = g->gsa_count > 0 && g->last_gsa_ms > 0 &&
                     now - g->last_gsa_ms <= 3000;
    if (gsa_fresh) {
        if (g->fix_type >= 3) return 3;
        if (g->fix_type == 2) return 2;
        return g->time_valid ? 1 : 0;
    }
    /* Fallback when the module sends no GSA: GGA fix stands in. */
    if (g->fix_quality >= 1) return 3;
    return g->time_valid ? 1 : 0;
}

static void write_row(void)
{
    gps_state_t g;
    gps_get_state(&g);
    pfd_view_t v;
    flight_data_get_view(&v);
    float acc[3], amag;
    sensors_get_accel_aircraft(acc, &amag);
    float bat_v = 0.0f;
    battery_get(&bat_v, NULL);

    int64_t now = now_ms();
    char date[16], tod[20];
    row_timestamp(&g, &v, date, sizeof(date), tod, sizeof(tod));

    char line[256];
    int n = snprintf(line, sizeof(line),
        "%lld,%s,%s,%d,%d,%.2f,%.6f,%.6f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,"
        "%.2f,%.2f,%.2f,%.2f,%.2f\n",
        (long long)(esp_timer_get_time() / 1000),
        date, tod,
        row_fix(&g, now),
        g.sats,
        (double)g.hdop,
        g.lat_deg, g.lon_deg,
        (double)g.alt_m,
        g.rmc_valid ? (double)(g.gs_kt * 1.852f) : 0.0,
        g.rmc_valid ? (double)g.course_deg : 0.0,
        (double)v.roll_deg, (double)v.pitch_deg, (double)v.heading_deg,
        (double)(-acc[2]),           /* AccX: longitudinal, fwd + */
        (double)acc[0],              /* AccY: lateral, right + */
        (double)acc[1],              /* AccZ: vertical (+1 g level) */
        (double)amag,                /* GLoad */
        (double)bat_v);
    if (n > 0) {
        fwrite(line, 1, (size_t)n, s_file);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.rows++;
        uint32_t rows = s_status.rows;
        xSemaphoreGive(s_lock);
        if (rows % 10 == 0) fflush(s_file);   /* >= 1 s of rows */
    }
}

/* ---- KML auto-conversion after stop ------------------------------- */
static void kml_task(void *arg)
{
    char *csv_path = (char *)arg;
    /* Wait for the conversion gate: a web-triggered conversion may
     * be running; the auto-convert is background work, so poll. */
    bool got = false;
    for (int i = 0; i < 300 && !got; i++) {
        got = kml_job_begin();
        if (!got) vTaskDelay(pdMS_TO_TICKS(200));
    }
    if (got) {
        char kml_path[112];
        const char *base = strrchr(csv_path, '/');
        base = base ? base + 1 : csv_path;
        kml_path_for(FLIGHT_LOG_DIR, base, kml_path, sizeof(kml_path));
        kml_stats_t st;
        int rc = kml_convert(csv_path, kml_path, &st);
        if (rc == 0) {
            ESP_LOGI(TAG, "KML written: %s (%d/%d track points, "
                          "max alt %.0f m, max speed %.0f km/h)",
                     kml_path, st.track_points, st.total_points,
                     (double)st.max_alt_m, (double)st.max_speed_kmh);
            if (st.used_clean)
                ESP_LOGI(TAG, "KML cleaned: jitter %d, spikes %d, "
                              "gated %d, despin %d, spin %d->%d, "
                              "frozen runs %d",
                         st.clean_jitter, st.clean_spikes,
                         st.clean_gated, st.clean_despin,
                         st.clean_spin_before, st.clean_spin_after,
                         st.clean_frozen_runs);
        } else {
            ESP_LOGW(TAG, "KML conversion failed for %s (rc=%d)",
                     csv_path, rc);
        }
        kml_job_end();
    } else {
        ESP_LOGW(TAG, "KML auto-convert skipped (converter busy): %s",
                 csv_path);
    }
    /* fix12.3: every exit path of this task (converted, convert
     * error, gate wait gave up) funnels through here, so this one
     * call keeps the [KML...] indicator accounting exact. */
    convert_note_done();
    free(csv_path);
    vTaskDelete(NULL);
}

static void rec_start(void)
{
    if (!sd_mounted()) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.nosd_flash_until_ms = now_ms() + 2000;
        xSemaphoreGive(s_lock);
        ESP_LOGW(TAG, "REC pressed but no SD card is mounted");
        return;
    }
    pfd_view_t v;
    flight_data_get_view(&v);
    char name[48];
    if (v.time_valid) {
        snprintf(name, sizeof(name), "FLIGHT_%04d%02d%02d_%02d%02d%02d.csv",
                 v.year, v.mon, v.day, v.hh, v.mm, v.ss);
    } else {
        snprintf(name, sizeof(name), "FLIGHT_BOOT_%lld.csv",
                 (long long)(esp_timer_get_time() / 1000000));
    }
    snprintf(s_file_path, sizeof(s_file_path), "%s/%s",
             FLIGHT_LOG_DIR, name);
    /* Same-second restart would collide: add a suffix. */
    FILE *probe = fopen(s_file_path, "r");
    if (probe) {
        fclose(probe);
        char stem[48];
        snprintf(stem, sizeof(stem), "%.47s", name);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = 0;
        for (int i = 2; i < 100; i++) {
            snprintf(name, sizeof(name), "%.40s_%d.csv", stem, i);
            snprintf(s_file_path, sizeof(s_file_path), "%s/%s",
                     FLIGHT_LOG_DIR, name);
            probe = fopen(s_file_path, "r");
            if (!probe) break;
            fclose(probe);
        }
    }
    s_file = fopen(s_file_path, "w");
    if (!s_file) {
        ESP_LOGE(TAG, "cannot create %s", s_file_path);
        return;
    }
    setvbuf(s_file, s_file_buf, _IOFBF, sizeof(s_file_buf));
    fputs(CSV_HEADER, s_file);
    fflush(s_file);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.recording = true;
    s_status.rows = 0;
    snprintf(s_status.file, sizeof(s_status.file), "%s", name);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "REC start: %s", s_file_path);
}

static void rec_stop(void)
{
    if (s_file) {
        fflush(s_file);
        fclose(s_file);
        s_file = NULL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.recording = false;
    uint32_t rows = s_status.rows;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "REC stop: %s (%u rows) - converting to KML",
             s_file_path, (unsigned)rows);
    char *copy = strdup(s_file_path);
    if (copy) {
        /* fix12.4 diagnostics: the fix12.3 field failure was this
         * spawn failing for lack of internal RAM; log the pool state
         * at the moment of the spawn. */
        ESP_LOGI(TAG, "mem before kml spawn: internal free %u B, "
                      "largest block %u B",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL));
        /* fix12.3: the CSV is fully flushed+closed above; from here
         * until kml_task finishes, the indicator shows [KML...]
         * instead of [SD RDY]. */
        convert_note_start();
        /* fix12.4: PSRAM stack, like recorder/sidekey/battery since
         * fix12.1 - the plain xTaskCreate in fix12.3 could not get a
         * 6144-byte internal-RAM stack on hardware and the conversion
         * never ran. */
        if (xTaskCreateWithCaps(kml_task, "kml", 8192, copy, 3, NULL,
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                != pdPASS) {
            convert_note_done();
            free(copy);
            ESP_LOGW(TAG, "KML task spawn failed; convert from the "
                          "web file manager instead");
        }
    }
}

static void recorder_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(REC_PERIOD_MS));
        if (s_cmd == REC_CMD_START) {
            s_cmd = REC_CMD_NONE;
            if (!s_status.recording) rec_start();
        } else if (s_cmd == REC_CMD_STOP) {
            s_cmd = REC_CMD_NONE;
            if (s_status.recording) rec_stop();
        }
        if (s_status.recording && s_file) write_row();
    }
}

/* ---- side key (GPIO15, "PWR") --------------------------------------
 * Polled + debounced, same scheme as the BOOT cage key.  Active low.
 *
 * fix12.2: NO long-press action, ever.  This key is also wired into
 * the board's hardware power-latch circuit, so holding it (~2 s)
 * makes the hardware cut power / reboot (Rick's hardware finding);
 * a held key must do nothing, and a release after a long hold must
 * also do nothing.
 *
 * Gestures:
 *  - single click (press+release, < 800 ms): toggles the recorder,
 *    but only after a 350 ms double-click window expires with no
 *    second click, so a REC toggle lags the click by ~0.35 s.
 *  - double click (second click starts within the window and also
 *    releases < 800 ms): toggles the Wi-Fi file manager; the
 *    pending REC action is cancelled.
 *  - a press held >= 800 ms is not a click: it cancels any pending
 *    single-click action and fires nothing. */
#define KEY_POLL_MS        20
#define KEY_DEBOUNCE_MS    40
#define KEY_CLICK_MAX_MS   800
#define KEY_DCLICK_MS      350

enum {
    KEY_ST_IDLE = 0,     /* key up, nothing pending */
    KEY_ST_PRESS1,       /* first press in progress */
    KEY_ST_PENDING,      /* first click done, double-click window open */
    KEY_ST_PRESS2,       /* second press in progress */
};

static void side_key_task(void *arg)
{
    (void)arg;
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_PWR_KEY,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);

    int stable = 1, candidate = 1, cand_ms = 0;   /* 1 = released */
    int state = KEY_ST_IDLE;
    int64_t t_press = 0, t_release = 0;
    bool click_ok = false;   /* current press can still become a click */
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(KEY_POLL_MS));
        int64_t now = now_ms();
        int lvl = gpio_get_level(PIN_PWR_KEY);
        if (lvl != candidate) { candidate = lvl; cand_ms = 0; }
        else if (cand_ms < KEY_DEBOUNCE_MS) cand_ms += KEY_POLL_MS;
        if (candidate != stable && cand_ms >= KEY_DEBOUNCE_MS) {
            stable = candidate;
            if (stable == 0) {                    /* pressed */
                if (state == KEY_ST_IDLE) {
                    state = KEY_ST_PRESS1;
                    t_press = now;
                    click_ok = true;
                } else if (state == KEY_ST_PENDING) {
                    state = KEY_ST_PRESS2;
                    t_press = now;
                    click_ok = true;
                }
            } else {                              /* released */
                if (state == KEY_ST_PRESS1) {
                    if (click_ok && now - t_press < KEY_CLICK_MAX_MS) {
                        state = KEY_ST_PENDING;
                        t_release = now;
                        ESP_LOGI(TAG, "side key click (pending)");
                    } else {
                        state = KEY_ST_IDLE;      /* held: no action */
                    }
                } else if (state == KEY_ST_PRESS2) {
                    if (click_ok && now - t_press < KEY_CLICK_MAX_MS) {
                        ESP_LOGI(TAG, "side key double-click -> "
                                      "Wi-Fi manager toggle");
                        webmgr_toggle();
                    }
                    /* else: held press cancelled the pending REC
                     * action and fires nothing. */
                    state = KEY_ST_IDLE;
                }
            }
        }
        /* A press held >= 800 ms stops being a click candidate.
         * In PRESS2 this also cancels the pending single click.
         * Nothing ever fires from a hold. */
        if ((state == KEY_ST_PRESS1 || state == KEY_ST_PRESS2) &&
            click_ok && now - t_press >= KEY_CLICK_MAX_MS) {
            click_ok = false;
            ESP_LOGI(TAG, "side key held - no action");
        }
        /* Double-click window expired with the key fully up (a
         * second press still being debounced keeps candidate == 0
         * and defers this to that press's outcome): the pending
         * single click becomes a recorder toggle. */
        if (state == KEY_ST_PENDING && candidate == 1 &&
            now - t_release >= KEY_DCLICK_MS) {
            ESP_LOGI(TAG, "side key click -> recorder toggle");
            recorder_toggle();
            state = KEY_ST_IDLE;
        }
    }
}

void recorder_toggle(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool recording = s_status.recording;
    xSemaphoreGive(s_lock);
    s_cmd = recording ? REC_CMD_STOP : REC_CMD_START;
}

void recorder_get_status(recorder_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
    out->sd_mounted = sd_mounted();
}

/* fix14: PSRAM allocator shims for the KML cleaning stage. */
static void *kml_psram_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static void kml_psram_free(void *p)
{
    heap_caps_free(p);
}

esp_err_t recorder_init(void)
{
    kc_set_allocator(kml_psram_alloc, kml_psram_free);  /* fix14 */
    s_lock = xSemaphoreCreateMutex();
    memset(&s_status, 0, sizeof(s_status));
    /* fix12.1: both tasks are low-rate (10 Hz logging, key polling);
     * give them PSRAM stacks so internal RAM stays free for the
     * console REPL task and the display bounce buffers. */
    xTaskCreateWithCaps(recorder_task, "recorder", 6144, NULL, 4, NULL,
                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    xTaskCreateWithCaps(side_key_task, "sidekey", 3072, NULL, 5, NULL,
                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_LOGI(TAG, "recorder ready (side key GPIO%d: click = REC, "
                  "double-click = Wi-Fi manager)", PIN_PWR_KEY);
    return ESP_OK;
}
