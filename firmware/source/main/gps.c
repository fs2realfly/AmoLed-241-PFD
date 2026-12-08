#include "gps.h"
#include "board_pins.h"

#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/uart.h"

static const char *TAG = "gps";

static SemaphoreHandle_t s_lock;
static gps_state_t s_state;
static int64_t s_last_gga_ms = -1, s_last_rmc_ms = -1, s_last_gsa_ms = -1;
/* Raw UART byte counter: written only by gps_task, read by
 * gps_get_state(). Distinguishes "no bytes at all" (module power /
 * TX->GPIO44 wiring) from "bytes but no valid NMEA" (baud / format),
 * which the checksum-gated sentence counters cannot. */
static uint32_t s_rx_bytes;

/* Auto-baud state: current UART baud and the last time any
 * checksum-valid sentence parsed (proof the baud is right; a matching
 * XOR checksum on garbled wrong-baud data is essentially impossible).
 * Both written only by gps_task / handle_sentence on that same task. */
static int s_cur_baud = GPS_UART_BAUD;
static int64_t s_last_valid_ms = -1;

/* Raw-stream tap for the `gpsdump` console command: gps_task copies
 * bytes into this buffer while a capture is armed; the parser still
 * receives every byte, so a dump never disturbs normal operation. */
#define GPS_DUMP_CAP 512
static uint8_t s_dump_buf[GPS_DUMP_CAP];
static volatile uint32_t s_dump_len;
static volatile bool s_dump_active;
static SemaphoreHandle_t s_dump_sem;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool checksum_ok(const char *s)
{
    if (s[0] != '$') return false;
    const char *star = strchr(s, '*');
    if (!star || strlen(star) < 3) return false;
    uint8_t x = 0;
    for (const char *p = s + 1; p < star; p++) x ^= (uint8_t)*p;
    char hex[3] = { star[1], star[2], 0 };
    return x == (uint8_t)strtol(hex, NULL, 16);
}

/* Split a sentence body into comma fields (in place). Returns count. */
static int split_fields(char *s, char **f, int maxf)
{
    int n = 0;
    f[n++] = s;
    for (char *p = s; *p && n < maxf; p++) {
        if (*p == ',') {
            *p = 0;
            f[n++] = p + 1;
        }
    }
    return n;
}

static double parse_coord(const char *ddmm, const char *hemi)
{
    if (!ddmm || !*ddmm) return 0;
    double v = strtod(ddmm, NULL);
    int deg = (int)(v / 100);
    double dec = deg + (v - deg * 100) / 60.0;
    if (hemi && (*hemi == 'S' || *hemi == 'W')) dec = -dec;
    return dec;
}

static void parse_hhmmss(const char *s, int *hh, int *mm, int *ss)
{
    if (!s || strlen(s) < 6) return;
    char b[3] = {0};
    memcpy(b, s, 2);     *hh = atoi(b);
    memcpy(b, s + 2, 2); *mm = atoi(b);
    memcpy(b, s + 4, 2); *ss = atoi(b);
}

static void handle_sentence(char *line)
{
    if (!checksum_ok(line)) return;
    s_last_valid_ms = now_ms();   /* baud proven: auto-baud may lock */
    char *star = strchr(line, '*');
    if (star) *star = 0;
    char buf[128];
    strncpy(buf, line, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    char *f[20];
    int n = split_fields(buf, f, 20);
    if (n < 1) return;
    /* Sentence ID contract (audited fix9): exactly 6 chars — '$', a
     * 2-char talker (GP/GN/GL/...) and a 3-char formatter. Matching the
     * formatter at id+3 makes this talker-agnostic: $GNGGA from the
     * multi-GNSS LC76G matches "GGA" exactly like $GPGGA does. The only
     * other gates are the XOR checksum above and >= 10 fields below. */
    const char *id = f[0];   /* e.g. $GNGGA */
    if (strlen(id) != 6) return;
    const char *type = id + 3;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state.last_sentence_ms = now_ms();
    if (strcmp(type, "GGA") == 0 && n >= 10) {
        parse_hhmmss(f[1], &s_state.utc_hh, &s_state.utc_mm, &s_state.utc_ss);
        if (f[1][0]) {
            s_state.time_valid = true;
            s_state.last_time_ms = now_ms();
        }
        s_state.pos_valid = f[2][0] && f[4][0];
        s_state.lat_deg = parse_coord(f[2], f[3]);
        s_state.lon_deg = parse_coord(f[4], f[5]);
        s_state.fix_quality = atoi(f[6]);
        s_state.sats = atoi(f[7]);
        s_state.alt_m = (float)atof(f[9]);
        s_state.gga_count++;
        s_last_gga_ms = now_ms();
    } else if (strcmp(type, "RMC") == 0 && n >= 10) {
        parse_hhmmss(f[1], &s_state.utc_hh, &s_state.utc_mm, &s_state.utc_ss);
        if (f[1][0]) {
            s_state.time_valid = true;
            s_state.last_time_ms = now_ms();
        }
        s_state.pos_valid = f[3][0] && f[5][0];
        s_state.lat_deg = parse_coord(f[3], f[4]);
        s_state.lon_deg = parse_coord(f[5], f[6]);
        /* status 'A' is folded into rmc_valid in gps_get_state() */
        s_state.gs_kt = (float)atof(f[7]);
        s_state.course_deg = (float)atof(f[8]);
        if (f[2][0] == 'A') s_state.rmc_valid = true;
        else s_state.rmc_valid = false;
        if (strlen(f[9]) >= 6) {
            char b[3] = {0};
            memcpy(b, f[9], 2);     s_state.day = atoi(b);
            memcpy(b, f[9] + 2, 2); s_state.mon = atoi(b);
            memcpy(b, f[9] + 4, 2); s_state.year = 2000 + atoi(b);
        }
        s_state.rmc_count++;
        s_last_rmc_ms = now_ms();
    } else if (strcmp(type, "GSA") == 0 && n >= 18) {
        /* GSA: f[2] = fix type (1 none, 2 2D, 3 3D), f[3..14] = the
         * satellite IDs used, f[15] = PDOP, f[16] = HDOP, f[17] =
         * VDOP.  Added in fix12 for the flight recorder's Fix and
         * HDOP columns; the LC76G emits GSA by default. */
        s_state.fix_type = atoi(f[2]);
        if (f[16][0]) s_state.hdop = (float)atof(f[16]);
        s_state.gsa_count++;
        s_last_gsa_ms = now_ms();
        s_state.last_gsa_ms = s_last_gsa_ms;
    }
    xSemaphoreGive(s_lock);
}

static void gps_task(void *arg)
{
    (void)arg;
    uint8_t byte;
    char line[128];
    int pos = 0;
    const int64_t t_start_ms = now_ms();
    bool diag_done = false;
    /* Auto-baud scan: boot at 9600; while no checksum-valid sentence
     * has parsed at the current baud for ~6 s, step to the next rate.
     * The first valid sentence locks the scan for good. */
    static const int baud_cycle[] = { 4800, 38400, 115200, 9600 };
    int baud_idx = 0;
    int64_t baud_since_ms = t_start_ms;
    bool baud_locked = false;
    for (;;) {
        /* One-time wiring/format hint ~10 s after GPS init. */
        if (!diag_done && now_ms() - t_start_ms >= 10000) {
            diag_done = true;
            if (s_rx_bytes == 0) {
                ESP_LOGW(TAG, "gps: no data received on UART1 (GPIO44) "
                              "- check LC76G power and TX->GPIO44 wiring");
            } else {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                uint32_t sentences = s_state.gga_count + s_state.rmc_count;
                xSemaphoreGive(s_lock);
                if (sentences == 0) {
                    ESP_LOGW(TAG, "gps: %u bytes received but no valid "
                                  "NMEA sentences yet - auto-baud scan "
                                  "in progress",
                             (unsigned)s_rx_bytes);
                }
            }
        }
        /* Auto-baud management (loop iterates at least every 200 ms
         * via the read timeout below). */
        if (!baud_locked) {
            if (s_last_valid_ms >= baud_since_ms) {
                baud_locked = true;
                ESP_LOGI(TAG, "gps: locked at %d baud", s_cur_baud);
            } else if (now_ms() - baud_since_ms >= 6000) {
                int nb = baud_cycle[baud_idx];
                baud_idx = (baud_idx + 1) %
                           (int)(sizeof(baud_cycle) / sizeof(baud_cycle[0]));
                ESP_LOGI(TAG, "gps: trying %d baud", nb);
                uart_set_baudrate(GPS_UART_NUM, (uint32_t)nb);
                uart_flush_input(GPS_UART_NUM);
                s_cur_baud = nb;
                pos = 0;   /* drop any half-assembled garbled line */
                baud_since_ms = now_ms();
            }
        }
        int r = uart_read_bytes(GPS_UART_NUM, &byte, 1, pdMS_TO_TICKS(200));
        if (r <= 0) continue;
        s_rx_bytes += (uint32_t)r;
        /* gpsdump tap: copy the byte, never divert it. */
        if (s_dump_active && s_dump_len < GPS_DUMP_CAP) {
            s_dump_buf[s_dump_len++] = byte;
            if (s_dump_len >= GPS_DUMP_CAP) {
                s_dump_active = false;
                xSemaphoreGive(s_dump_sem);
            }
        }
        if (byte == '$') { pos = 0; line[pos++] = '$'; continue; }
        if (pos == 0) continue;
        if (byte == '\n' || byte == '\r') {
            line[pos] = 0;
            if (pos > 6) handle_sentence(line);
            pos = 0;
            continue;
        }
        if (pos < (int)sizeof(line) - 1) line[pos++] = (char)byte;
        else pos = 0;
    }
}

int gps_dump_capture(uint8_t *buf, int cap, int timeout_ms)
{
    if (s_dump_active) return -1;
    if (cap > GPS_DUMP_CAP) cap = GPS_DUMP_CAP;
    s_dump_len = 0;
    xSemaphoreTake(s_dump_sem, 0);   /* drain any stale completion */
    s_dump_active = true;
    /* Wait for gps_task to fill the buffer; on timeout keep whatever
     * partial capture arrived (at ~88 B/s a full 512 B takes ~6 s). */
    xSemaphoreTake(s_dump_sem, pdMS_TO_TICKS(timeout_ms));
    s_dump_active = false;
    vTaskDelay(pdMS_TO_TICKS(10));   /* let any in-flight append land */
    int n = (int)s_dump_len;
    if (n > cap) n = cap;
    memcpy(buf, s_dump_buf, (size_t)n);
    return n;
}

esp_err_t gps_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_dump_sem = xSemaphoreCreateBinary();
    memset(&s_state, 0, sizeof(s_state));
    s_state.last_sentence_ms = -1;
    s_state.last_gsa_ms = -1;
    s_state.last_time_ms = -1;

    uart_config_t cfg = {
        .baud_rate = GPS_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(GPS_UART_NUM, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(GPS_UART_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(GPS_UART_NUM, PIN_GPS_TX, PIN_GPS_RX,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    xTaskCreate(gps_task, "gps", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "LC76G UART up: UART%d TX=GPIO%d RX=GPIO%d @ %d baud "
                  "(auto-baud scan armed)",
             GPS_UART_NUM, PIN_GPS_TX, PIN_GPS_RX, GPS_UART_BAUD);
    return ESP_OK;
}

void gps_get_state(gps_state_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_state;
    xSemaphoreGive(s_lock);
    out->rx_bytes = s_rx_bytes;
    out->baud = s_cur_baud;
    int64_t now = now_ms();
    out->module_alive = s_last_gga_ms > 0 || s_last_rmc_ms > 0;
    if (out->module_alive) {
        int64_t last = s_last_gga_ms > s_last_rmc_ms ? s_last_gga_ms : s_last_rmc_ms;
        out->module_alive = (now - last) <= 5000;
    }
    /* RMC data only counts while sentences keep arriving */
    if (out->rmc_valid && (s_last_rmc_ms < 0 || (now - s_last_rmc_ms) > 3000)) {
        out->rmc_valid = false;
    }
    (void)s_last_gga_ms;
}
