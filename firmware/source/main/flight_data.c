#include "flight_data.h"
#include "espnow_rx.h"
#include "gps.h"
#include "sensors.h"

#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "fdata";

#define ESPNOW_FRESH_MS   2000
#define GPS_TIME_FRESH_MS 5000
#define GPS_ALT_STALE_MS  10000  /* fix lost longer than this -> demo */
#define STD_QNH_HPA       1013.25f
#define FT_PER_HPA        27.3f
#define FT_PER_M          3.28084f

/* Altitude sources (view.alt_source) */
#define ALT_SRC_DEMO 0
#define ALT_SRC_GPS  1
#define ALT_SRC_BARO 2

/* GPS-derived vertical speed state (fix10): the GGA altitude is
 * differentiated only when its value changes (a new GGA landed), the
 * raw rate is clamped, then low-passed with a ~2 s time constant. */
static int     s_alt_source = ALT_SRC_DEMO;
static int64_t s_gps_fix_ms = -1;      /* last iteration with fix >= 1 */
static float   s_gps_alt_last_ft;      /* last altitude seen with a fix */
static bool    s_gps_vs_have;          /* a baseline altitude is held */
static float   s_gps_vs_base_ft;       /* altitude at last value change */
static int64_t s_gps_vs_base_ms;       /* ... and when it changed */
static float   s_gps_vs_fpm;           /* smoothed GPS vertical speed */

static SemaphoreHandle_t s_lock;
static pfd_view_t s_view;

/* raw producer state */
static float s_imu_pitch, s_imu_roll, s_imu_heading;
static bool s_att_zero_active, s_att_zero_flash_set;
static int64_t s_att_zero_flash_until;
static float s_qnh = STD_QNH_HPA;
static float s_bug = 305.0f;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

void flight_data_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    memset(&s_view, 0, sizeof(s_view));
    s_view.qnh_hpa = s_qnh;
    s_view.heading_bug_deg = s_bug;
    s_view.baro_demo = true;
    s_view.gps_age_ms = -1;
}

void flight_data_set_imu(float pitch_deg, float roll_deg, float heading_deg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_imu_pitch = pitch_deg;
    s_imu_roll = roll_deg;
    s_imu_heading = heading_deg;
    xSemaphoreGive(s_lock);
}

void flight_data_set_att_zero(bool active, bool flash)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_att_zero_active = active;
    if (flash) {
        s_att_zero_flash_set = active;
        s_att_zero_flash_until = now_ms() + 1000;
    }
    xSemaphoreGive(s_lock);
}

void flight_data_adjust_qnh(float delta_hpa)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_qnh += delta_hpa;
    if (s_qnh < 900.0f) s_qnh = 900.0f;
    if (s_qnh > 1100.0f) s_qnh = 1100.0f;
    xSemaphoreGive(s_lock);
}

void flight_data_set_qnh(float hpa)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (hpa >= 900.0f && hpa <= 1100.0f) s_qnh = hpa;
    xSemaphoreGive(s_lock);
}

float flight_data_get_qnh(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    float v = s_qnh;
    xSemaphoreGive(s_lock);
    return v;
}

void flight_data_adjust_heading_bug(float delta_deg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_bug += delta_deg;
    while (s_bug >= 360.0f) s_bug -= 360.0f;
    while (s_bug < 0.0f) s_bug += 360.0f;
    xSemaphoreGive(s_lock);
}

void flight_data_set_heading_bug(float deg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_bug = deg;
    while (s_bug >= 360.0f) s_bug -= 360.0f;
    while (s_bug < 0.0f) s_bug += 360.0f;
    xSemaphoreGive(s_lock);
}

void flight_data_get_view(pfd_view_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_view;
    xSemaphoreGive(s_lock);
}

void flight_data_task(void *arg)
{
    (void)arg;
    int64_t t0 = now_ms();
    int rtc_tick = 0;
    int ry = 0, rmo = 0, rd = 0, rhh = 0, rmm = 0, rss = 0;
    bool rtc_ok = false;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        int64_t now = now_ms();
        float t = (now - t0) / 1000.0f;

        /* ---- ESP-NOW ---- */
        pfd_telemetry_t telem;
        uint32_t frames = 0;
        int64_t last_rx = -1;
        bool have_telem = espnow_get_latest(&telem, &frames, &last_rx);
        bool espnow_live = have_telem && (now - last_rx) <= ESPNOW_FRESH_MS;

        /* ---- GPS ---- */
        gps_state_t gps;
        gps_get_state(&gps);
        bool gps_course_active = gps.rmc_valid && gps.gs_kt > 3.0f;

        /* ---- RTC (1 Hz is enough) ---- */
        if (++rtc_tick >= 20) {
            rtc_tick = 0;
            rtc_ok = rtc_get_time(&ry, &rmo, &rd, &rhh, &rmm, &rss);
        }

        xSemaphoreTake(s_lock, portMAX_DELAY);

        /* Attitude: ESP-NOW wins, else onboard IMU */
        if (espnow_live) {
            s_view.pitch_deg = telem.pitch_deg;
            s_view.roll_deg = telem.roll_deg;
            s_view.attitude_espnow = true;
        } else {
            s_view.pitch_deg = s_imu_pitch;
            s_view.roll_deg = s_imu_roll;
            s_view.attitude_espnow = false;
        }

        /* Heading: GPS course while actually moving, else ESP-NOW,
         * else the (drifting) gyro heading. Always normalized to
         * 0..360 - ESP-NOW frames can carry out-of-range values. */
        float hdg;
        if (gps_course_active) {
            hdg = gps.course_deg;
        } else if (espnow_live) {
            hdg = telem.heading_deg;
        } else {
            hdg = s_imu_heading;
        }
        while (hdg >= 360.0f) hdg -= 360.0f;
        while (hdg < 0.0f) hdg += 360.0f;
        s_view.heading_deg = hdg;
        s_view.heading_bug_deg = s_bug;
        s_view.att_zero_active = s_att_zero_active;
        s_view.att_zero_flash_set = s_att_zero_flash_set;
        s_view.att_zero_flash_until_ms = s_att_zero_flash_until;
        s_view.gps_course_active = gps_course_active;
        s_view.gps_course_deg = gps.course_deg;

        /* Altitude / VS source priority (fix10):
         *   ESP-NOW baro (frames live) > GPS altitude (fix valid)
         *   > demo generator.
         * The source must be honest because the top-bar DEMO flag and
         * the ALT SRC box both key off it: DEMO shows only when the
         * demo generator is really what is on the tape. GPS altitude
         * is geometric - the QNH offset does NOT apply to it. */
        if (gps.fix_quality >= 1) {
            s_gps_fix_ms = now;
            /* Only a fix-bearing GGA refreshes the held altitude: a
             * no-fix GGA can carry an empty altitude field (alt_m 0),
             * which must not slam the tape to 0 during the 10 s
             * grace window below. */
            s_gps_alt_last_ft = gps.alt_m * FT_PER_M;
        }
        bool gps_alt_ok = gps.last_sentence_ms > 0 &&
                          (now - gps.last_sentence_ms) <= GPS_ALT_STALE_MS &&
                          s_gps_fix_ms > 0 &&
                          (now - s_gps_fix_ms) <= GPS_ALT_STALE_MS;
        int new_src;
        float alt_ft, vs;
        if (espnow_live) {
            new_src = ALT_SRC_BARO;
            alt_ft = telem.baro_alt_ft + (s_qnh - STD_QNH_HPA) * FT_PER_HPA;
            vs = telem.vs_fpm;
            s_gps_vs_have = false;
            s_gps_vs_fpm = 0.0f;
        } else if (gps_alt_ok) {
            new_src = ALT_SRC_GPS;
            alt_ft = s_gps_alt_last_ft;
            /* VS from the GPS altitude itself: differentiate on
             * altitude VALUE changes only (a fresh GGA), clamp the
             * raw rate, low-pass with tau ~= 2 s. Between changes
             * the smoothed value holds; after 4 s without a change
             * (stationary, or fix degrading) it decays to zero. */
            if (gps.fix_quality >= 1) {
                if (!s_gps_vs_have) {
                    s_gps_vs_have = true;
                    s_gps_vs_base_ft = alt_ft;
                    s_gps_vs_base_ms = now;
                    s_gps_vs_fpm = 0.0f;
                } else if (alt_ft != s_gps_vs_base_ft) {
                    float dt = (now - s_gps_vs_base_ms) / 1000.0f;
                    if (dt >= 0.3f && dt <= 10.0f) {
                        float raw = (alt_ft - s_gps_vs_base_ft) / dt * 60.0f;
                        if (raw > 4000.0f) raw = 4000.0f;
                        if (raw < -4000.0f) raw = -4000.0f;
                        float alpha = dt / (2.0f + dt);
                        s_gps_vs_fpm += alpha * (raw - s_gps_vs_fpm);
                    }
                    s_gps_vs_base_ft = alt_ft;
                    s_gps_vs_base_ms = now;
                } else if (now - s_gps_vs_base_ms > 4000) {
                    s_gps_vs_fpm = 0.0f;
                }
            }
            if (s_gps_vs_fpm > 3000.0f) s_gps_vs_fpm = 3000.0f;
            if (s_gps_vs_fpm < -3000.0f) s_gps_vs_fpm = -3000.0f;
            vs = s_gps_vs_fpm;
        } else {
            new_src = ALT_SRC_DEMO;
            const float w1 = 6.2831853f / 150.0f, w2 = 6.2831853f / 37.0f;
            float raw_alt = 383.0f + 28.0f * sinf(w1 * t) + 8.0f * sinf(w2 * t);
            vs = (28.0f * w1 * cosf(w1 * t) + 8.0f * w2 * cosf(w2 * t)) * 60.0f;
            alt_ft = raw_alt + (s_qnh - STD_QNH_HPA) * FT_PER_HPA;
            s_gps_vs_have = false;
            s_gps_vs_fpm = 0.0f;
        }
        if (new_src != s_alt_source) {
            static const char *names[] = { "DEMO", "GPS", "BARO" };
            ESP_LOGI(TAG, "alt src: %s", names[new_src]);
            s_alt_source = new_src;
        }
        s_view.alt_source = new_src;
        s_view.baro_demo = (new_src == ALT_SRC_DEMO);
        s_view.alt_ft = alt_ft;
        s_view.vs_fpm = vs;
        s_view.qnh_hpa = s_qnh;

        /* Ground speed: GPS first, then ESP-NOW, else "--" */
        if (gps.rmc_valid) {
            s_view.gs_kt = gps.gs_kt;
            s_view.gs_valid = true;
            s_view.gs_source = 1;
        } else if (espnow_live) {
            s_view.gs_kt = telem.gs_kt;
            s_view.gs_valid = true;
            s_view.gs_source = 2;
        } else {
            s_view.gs_valid = false;
            s_view.gs_source = 0;
        }

        /* GPS status block */
        s_view.espnow_live = espnow_live;
        s_view.espnow_frames = frames;
        s_view.gps_alive = gps.module_alive;
        s_view.gps_fix_quality = gps.fix_quality;
        s_view.gps_sats = gps.sats;
        s_view.gps_age_ms = gps.last_sentence_ms > 0 ? now - gps.last_sentence_ms : -1;
        s_view.gps_alt_m = gps.alt_m;
        s_view.gps_alt_valid = gps.fix_quality >= 1;
        s_view.gps_time_valid = gps.time_valid && gps.last_sentence_ms > 0 &&
                                (now - gps.last_sentence_ms) <= GPS_TIME_FRESH_MS;
        s_view.gps_hh = gps.utc_hh;
        s_view.gps_mm = gps.utc_mm;
        s_view.gps_ss = gps.utc_ss;

        /* Clock: GPS UTC when fresh, else RTC */
        bool gps_time_fresh = gps.time_valid && gps.last_sentence_ms > 0 &&
                              (now - gps.last_sentence_ms) <= GPS_TIME_FRESH_MS;
        if (gps_time_fresh) {
            s_view.time_valid = true;
            s_view.time_from_gps = true;
            s_view.hh = gps.utc_hh; s_view.mm = gps.utc_mm; s_view.ss = gps.utc_ss;
            if (gps.year > 0) {
                s_view.day = gps.day; s_view.mon = gps.mon; s_view.year = gps.year;
            } else if (rtc_ok) {
                s_view.day = rd; s_view.mon = rmo; s_view.year = ry;
            }
        } else if (rtc_ok) {
            s_view.time_valid = true;
            s_view.time_from_gps = false;
            s_view.hh = rhh; s_view.mm = rmm; s_view.ss = rss;
            s_view.day = rd; s_view.mon = rmo; s_view.year = ry;
        } else {
            s_view.time_valid = false;
            s_view.time_from_gps = false;
        }

        xSemaphoreGive(s_lock);
    }
}
