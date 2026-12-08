#include "sensors.h"
#include "board.h"
#include "board_pins.h"
#include "flight_data.h"

#include <math.h>
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"

static const char *TAG = "sensors";

/* ---------------- QMI8658 ----------------
 * Register map (datasheet): WHO_AM_I 0x00, CTRL1 0x02, CTRL2 0x03,
 * CTRL3 0x04, CTRL7 0x08, data 0x35..0x40 (AX..GZ, little-endian).
 * Config: accel +/-8 g (4096 LSB/g) @ 250 Hz, gyro +/-512 dps
 * (64 LSB per deg/s) @ 250 Hz.                                     */

#define QMI_REG_WHOAMI   0x00
#define QMI_REG_CTRL1    0x02
#define QMI_REG_CTRL2    0x03
#define QMI_REG_CTRL3    0x04
#define QMI_REG_CTRL7    0x08
#define QMI_REG_DATA     0x35

#define ACC_LSB_PER_G    4096.0f
#define GYRO_LSB_PER_DPS 64.0f

static i2c_master_dev_handle_t s_imu;
static i2c_master_dev_handle_t s_rtc;
static bool s_imu_ok;

static esp_err_t dev_write(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(dev, buf, 2, 100);
}

static esp_err_t dev_read(i2c_master_dev_handle_t dev, uint8_t reg,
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
    if (i2c_master_bus_add_device(board_i2c_bus(), &cfg, &h) != ESP_OK) return NULL;
    return h;
}

static esp_err_t imu_init(void)
{
    s_imu = add_dev(ADDR_QMI8658);
    if (!s_imu) return ESP_FAIL;
    uint8_t who = 0;
    if (dev_read(s_imu, QMI_REG_WHOAMI, &who, 1) != ESP_OK) return ESP_FAIL;
    if (who != 0x05) {
        ESP_LOGW(TAG, "QMI8658 WHO_AM_I = 0x%02x (expected 0x05)", who);
        return ESP_FAIL;
    }
    ESP_ERROR_CHECK(dev_write(s_imu, QMI_REG_CTRL1, 0x40));  /* auto-increment */
    ESP_ERROR_CHECK(dev_write(s_imu, QMI_REG_CTRL2, 0x25));  /* accel 8g, 250 Hz */
    ESP_ERROR_CHECK(dev_write(s_imu, QMI_REG_CTRL3, 0x55));  /* gyro 512dps, 250 Hz */
    ESP_ERROR_CHECK(dev_write(s_imu, QMI_REG_CTRL7, 0x03));  /* enable accel+gyro */
    vTaskDelay(pdMS_TO_TICKS(10));
    return ESP_OK;
}

/* Read accel (g) and gyro (deg/s, bias not yet removed). */
static bool imu_read(float *ax, float *ay, float *az,
                     float *gx, float *gy, float *gz)
{
    uint8_t b[12];
    if (dev_read(s_imu, QMI_REG_DATA, b, sizeof(b)) != ESP_OK) return false;
    int16_t rax = (int16_t)(b[0]  | (b[1]  << 8));
    int16_t ray = (int16_t)(b[2]  | (b[3]  << 8));
    int16_t raz = (int16_t)(b[4]  | (b[5]  << 8));
    int16_t rgx = (int16_t)(b[6]  | (b[7]  << 8));
    int16_t rgy = (int16_t)(b[8]  | (b[9]  << 8));
    int16_t rgz = (int16_t)(b[10] | (b[11] << 8));
    *ax = rax / ACC_LSB_PER_G;
    *ay = ray / ACC_LSB_PER_G;
    *az = raz / ACC_LSB_PER_G;
    *gx = rgx / GYRO_LSB_PER_DPS;
    *gy = rgy / GYRO_LSB_PER_DPS;
    *gz = rgz / GYRO_LSB_PER_DPS;
    return true;
}

/* ============ Axis mapping: QMI8658 chip frame -> panel frame ========
 * This board is a PANEL instrument, so the attitude frame is the
 * panel frame (right-handed, X_a x Y_a = Z_a):
 *   X_a = display RIGHT (right wing), Y_a = display UP / top edge
 *   (the aircraft's UP), Z_a = out of the screen TOWARD THE PILOT
 *   (the aircraft's BACKWARD -- the nose points INTO the screen, -Z_a).
 * Attitude is extracted from the sky (specific-force) vector s in this
 * frame as
 *   pitch = atan2(-s_z, s_y)  nose-up positive
 *   roll  = atan2(-s_x, s_y)  right-wing-down positive
 * Check: tipping the top edge TOWARD the pilot is a nose-up pitch;
 * the body up axis tips toward the pilot, so s = (0, cos, -sin) and
 * pitch reads +theta.  Upright facing the user reads (0,0); lying
 * flat screen-up gives s = (0,0,+1), pitch = -90 (a panel instrument
 * face-up reads nose-straight-down, all-ground ball) -- that is the
 * panel-correct behaviour since fix7; the BOOT cage exists to make
 * the flat pose read level when wanted.
 *
 * History: fix5/fix6 labelled +Y_a as "nose" (a handheld-box frame)
 * and extracted pitch = atan2(+s_z, s_y), which inverted the pitch
 * sense for panel use -- the user's controlled tilt test proved it.
 * The frame COMPONENTS never changed: the mapping below was always
 * (right, up, toward-pilot); only the interpretation was wrong.
 *
 * The mapping was derived 2026-11-23 from two bench poses on the fix4
 * build, whose fusion fed the RAW chip axes into
 *   pitch = atan2(-ay, az), roll = atan2(ax, az).
 * Those old formulas reproduce both observed status lines EXACTLY (to
 * the printed 0.1 deg) iff the chip-frame accel readings were
 *   flat, screen up:  (ax, ay, az) = (+0.052, 0.00, -0.999)
 *   upright, facing:  (ax, ay, az) = (-0.981, 0.00, -0.196)
 * (flat: pitch_acc = atan2(-0,-1) = -180 deg, so the fused pitch sat
 * at its -90 clamp; roll_acc = atan2(+0.052,-0.999) = +177.0.
 * Upright: pitch_acc = -180 -> -90 clamp again; roll_acc =
 * atan2(-0.981,-0.196) = -101.3.  The -0.196 az upright is the board
 * leaning ~11 deg back in the photo.)  So on this board the sky is
 * along -Z_chip when flat
 * and -X_chip when upright, with Y_chip on the landscape-right
 * rotation axis:
 *   chip +X = panel DOWN, chip +Y = panel LEFT, chip +Z = INTO screen.
 * The unique right-handed rotation to the aircraft frame is
 *   a_aircraft = (-aY_chip, -aX_chip, -aZ_chip),
 * applied to BOTH accel and gyro.  If a future board revision mounts
 * the IMU differently, THIS BLOCK is the only place to change.
 *
 * Scale audit (against the QST reference driver): CTRL2 = 0x25 ->
 * accel range bits [6:4] = 2 = +/-8 g = 4096 LSB/g = ACC_LSB_PER_G;
 * CTRL3 = 0x55 -> gyro range bits [6:4] = 5 = +/-512 dps = 64 LSB/dps
 * = GYRO_LSB_PER_DPS.  Both scale factors are CORRECT: there is no
 * units error, the |a| ~ 1 g correction gate passes, and the old pitch
 * formula really was atan2() -- it read -90 in both poses because
 * pitch_acc itself was -180 (gravity along -Z_chip lands on the atan2
 * branch cut) and the fused pitch railed at its -90 clamp.          */

static inline void map_to_aircraft(float cx, float cy, float cz,
                                   float *ax, float *ay, float *az)
{
    *ax = -cy;
    *ay = -cx;
    *az = -cz;
}

/* ============ Gyro mapping: chip frame -> panel frame ================
 * Angular velocity is a pseudovector; under the proper rotation above
 * (det +1) it transforms with the SAME matrix as the accel vector:
 *   omega_a = (-gY, -gX, -gZ)
 * i.e. pitch rate (about +X_a) = -gY, yaw rate (about +Y_a) = -gX,
 * bank rate (about +Z_a) = -gZ.  With this map, ds = -(omega x s) dt
 * is the physically true integration of the sky vector: after fix7
 * there is NO sign fudge anywhere in the integration -- the only
 * convention lives in the extraction formulas.
 *
 * History: fix6 flipped the pitch-rate channel to (+gY, ...) because
 * the dynamic pitch response looked backwards.  That flip made the
 * integration itself counter-rotate and only MASKED the real fault
 * (the inverted pitch extraction, see the frame block above) during
 * motion; at rest the accel correction still pulled the display to
 * the inverted value.  fix7 reverts the flip.  If a future board
 * revision mounts the IMU differently, change the accel block and
 * this block TOGETHER -- they are the same rotation.                */
static inline void map_gyro_to_aircraft(float cx, float cy, float cz,
                                        float *ax, float *ay, float *az)
{
    *ax = -cy;
    *ay = -cx;
    *az = -cz;
}

/* ---------------- diagnostics: latest raw sample (chip frame) -------- */
static float s_raw_acc[3];      /* g, as read */
static float s_raw_gyro[3];     /* deg/s, startup bias removed */
static float s_raw_amag;        /* |accel| in g */

void sensors_get_raw(float acc_g[3], float gyro_dps[3], float *amag)
{
    for (int i = 0; i < 3; i++) {
        acc_g[i] = s_raw_acc[i];
        gyro_dps[i] = s_raw_gyro[i];
    }
    *amag = s_raw_amag;
}

/* Latest measured accel mapped into the aircraft frame (fix12, for
 * the flight recorder).  Written by sensors_task each iteration. */
static float s_acc_air[3];
static float s_acc_air_mag;

void sensors_get_accel_aircraft(float acc_g[3], float *amag)
{
    for (int i = 0; i < 3; i++) acc_g[i] = s_acc_air[i];
    *amag = s_acc_air_mag;
}

/* ---------------- heading hold state (fix11) --------------------------
 * Mirrored out of sensors_task each iteration so `status` can show
 * whether the stationary hold is engaged and what the gyro bias
 * estimate currently is (chip frame, deg/s).                          */
static float s_bias_chip[3];
static volatile bool s_heading_hold;

void sensors_get_hold_state(bool *heading_hold, float bias_dps[3])
{
    *heading_hold = s_heading_hold;
    for (int i = 0; i < 3; i++) bias_dps[i] = s_bias_chip[i];
}

/* ---------------- stillness diagnostics (fix12.5) ---------------------
 * Latest window statistics behind the heading-hold decision, mirrored
 * out of sensors_task each iteration.  On Rick's unit the fix11 hold
 * never engaged in ~7 minutes of desk-still status pastes (heading
 * drifted -3 deg in 99 s with the bias estimate frozen at its boot
 * values) and there was no way to tell from outside which gate was
 * failing -- this mirror closes that observability gap.              */
static sensors_still_diag_t s_still_diag;

void sensors_get_still_diag(sensors_still_diag_t *out)
{
    *out = s_still_diag;
}

/* ---------------- attitude zero ("cage") ------------------------------
 * BOOT short press captures the current pose as the attitude zero;
 * long press clears it.  The reference is stored in VECTOR space --
 * the captured sky unit vector s0 (aircraft frame) plus the captured
 * heading -- never as pitch/roll angle offsets, so capturing while
 * lying flat (where the Euler roll is degenerate noise) is safe.
 * A reference basis B0 is built from s0 exactly the way the display
 * basis D is built from the level sky (0,1,0):
 *   b3 = sky, b1 = reference axis projected perpendicular to sky,
 *   b2 = b3 x b1;  display basis D: (1,0,0), (0,0,-1), (0,1,0).
 * The displayed sky vector is then  s_d = (s.b1, s.b3, -s.b2),
 * i.e. the fixed rotation D * B0^T applied to the FUSED sky vector
 * (gyro dynamics stay in the absolute frame; the cage rotates the
 * fusion output).  Displayed heading = heading - heading0.
 * RAM only; nothing is persisted.                                    */
static bool  s_cage_active;
static float s_cage_b1[3], s_cage_b2[3], s_cage_b3[3];
static float s_cage_s0[3];
static float s_cage_hdg0;
static volatile bool s_cage_req_set, s_cage_req_clear;

static bool norm3(float v[3])
{
    float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len < 1e-6f) return false;
    v[0] /= len; v[1] /= len; v[2] /= len;
    return true;
}

static void cage_set(float sx, float sy, float sz, float heading)
{
    float s0[3] = { sx, sy, sz };
    if (!norm3(s0)) {
        ESP_LOGW(TAG, "att zero: no gravity vector, set ignored");
        return;
    }
    /* b1: world reference axis (panel right, or nose if the sky is
     * nearly along panel right) projected perpendicular to the sky */
    float r[3] = { 1.0f, 0.0f, 0.0f };
    if (fabsf(s0[0]) > 0.9f) { r[0] = 0.0f; r[1] = 1.0f; }
    float d = r[0] * s0[0] + r[1] * s0[1] + r[2] * s0[2];
    float b1[3] = { r[0] - d * s0[0], r[1] - d * s0[1], r[2] - d * s0[2] };
    if (!norm3(b1)) {
        ESP_LOGW(TAG, "att zero: degenerate reference, set ignored");
        return;
    }
    float b2[3] = { s0[1] * b1[2] - s0[2] * b1[1],
                    s0[2] * b1[0] - s0[0] * b1[2],
                    s0[0] * b1[1] - s0[1] * b1[0] };
    for (int i = 0; i < 3; i++) {
        s_cage_s0[i] = s0[i];
        s_cage_b1[i] = b1[i];
        s_cage_b2[i] = b2[i];
        s_cage_b3[i] = s0[i];
    }
    s_cage_hdg0 = heading;
    s_cage_active = true;
    ESP_LOGI(TAG, "ATT ZERO SET: ref sky=(%+.2f,%+.2f,%+.2f) hdg0=%03.0f "
                  "- this pose now reads level",
             s0[0], s0[1], s0[2], heading);
    flight_data_set_att_zero(true, true);
}

static void cage_clear(void)
{
    if (s_cage_active) {
        s_cage_active = false;
        ESP_LOGI(TAG, "ATT ZERO CLEARED - back to absolute attitude");
        flight_data_set_att_zero(false, true);
    } else {
        ESP_LOGI(TAG, "att zero: long press, but no reference was active");
    }
}

bool sensors_att_zero_info(float ref_sky[3], float *heading0_deg)
{
    if (!s_cage_active) return false;
    for (int i = 0; i < 3; i++) ref_sky[i] = s_cage_s0[i];
    *heading0_deg = s_cage_hdg0;
    return true;
}

/* ---------------- BOOT button (GPIO0) ---------------------------------
 * Polled + debounced.  Short press (< 1.5 s) requests an attitude-zero
 * set; holding >= 2 s requests a clear (fires while still held).
 * Presses of 1.5-2 s are ignored.  Runtime input only: holding BOOT
 * while powering on / resetting still enters ROM download mode.     */
#define BOOT_POLL_MS       20
#define BOOT_DEBOUNCE_MS   40
#define BOOT_SHORT_MAX_MS  1500
#define BOOT_LONG_MS       2000

static void boot_button_task(void *arg)
{
    (void)arg;
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << PIN_BOOT_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);

    int stable = 1, candidate = 1, cand_ms = 0;   /* 1 = released */
    int64_t t_press = 0;
    bool fired = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(BOOT_POLL_MS));
        int64_t now = esp_timer_get_time() / 1000;
        int lvl = gpio_get_level(PIN_BOOT_BTN);
        if (lvl != candidate) { candidate = lvl; cand_ms = 0; }
        else if (cand_ms < BOOT_DEBOUNCE_MS) cand_ms += BOOT_POLL_MS;
        if (candidate != stable && cand_ms >= BOOT_DEBOUNCE_MS) {
            stable = candidate;
            if (stable == 0) {                    /* pressed */
                t_press = now;
                fired = false;
            } else {                              /* released */
                if (!fired && t_press > 0 && now - t_press < BOOT_SHORT_MAX_MS)
                    s_cage_req_set = true;
            }
        }
        if (stable == 0 && !fired && t_press > 0 &&
            now - t_press >= BOOT_LONG_MS) {
            fired = true;
            s_cage_req_clear = true;
        }
    }
}

/*
 * Fusion: the sky (specific-force) vector s is tracked directly in the
 * panel frame -- gyro-integrated (ds = -(omega x s) dt) and pulled
 * toward the measured accel vector by a complementary correction --
 * and pitch/roll are extracted from it each iteration with the panel
 * convention (see the frame block at the top of this file):
 *   pitch = atan2(-s_z, s_y), roll = atan2(-s_x, s_y).
 * Tracking the vector instead of integrating Euler angles keeps the
 * estimate sane at pitch +/-90, where an Euler roll is degenerate --
 * exactly the pose this panel gets caged in.  Heading integrates the
 * gyro rate projected onto the gravity axis (a frame-invariant dot
 * product, so the value matches the old chip-frame expression); with
 * no magnetometer it drifts, and GPS course replaces it when moving.
 *
 * fix11 -- heading hold: gravity cannot observe yaw, so any gyro bias
 * residual left by the 1.5 s boot calibration (ungated, and the
 * QMI8658 zero-rate output keeps drifting as the die warms up)
 * integrated without bound -- on the bench the heading ramped
 * ~+2 deg/s with the board sitting perfectly still.  The loop now
 * detects stationarity from a trailing 1 s window (mean |a| within
 * a window around 1 g, accel and raw-gyro per-axis stddev at the
 * noise floor) and, while stationary:
 *   - heading integration is frozen (the published heading holds);
 *   - the gyro bias is re-estimated continuously (exponential
 *     average of the raw gyro, tau = 8 s, chip frame), so motion
 *     resumes with a fresh bias.
 * The adaptation is gated strictly to detected stillness, so it can
 * never eat real rotation; the sky-vector fusion is untouched (at
 * rest the gravity correction dominates it anyway).  A residual
 * smooth rotation about the gravity axis below ~4 deg/s is
 * indistinguishable from bias for any IMU-only design and is the
 * accepted corner case; real handling is far above the gates.
 */
void sensors_task(void *arg)
{
    (void)arg;
    const float dt = 0.01f;
    const float DEG2RAD = 0.0174532925f;
    float sx = 0, sy = 1, sz = 0;              /* fused sky vector */
    float heading = 0;
    float bias_x = 0, bias_y = 0, bias_z = 0;  /* chip frame */
    int cal = 0;
    const int CAL_SAMPLES = 150;
    bool seeded = false;

    /* fix11 stationarity window: trailing WIN samples (1 s at the
     * 100 Hz loop rate) of chip-frame accel, |accel| and raw gyro,
     * kept as ring buffers with running sums / sums of squares so
     * per-axis means and stddevs are O(1) per iteration.  The window
     * also runs during boot calibration, so a board booted already
     * still engages the heading hold immediately after calibration. */
    enum { WIN = 100 };
    static float w_ax[WIN], w_ay[WIN], w_az[WIN], w_am[WIN];
    static float w_gx[WIN], w_gy[WIN], w_gz[WIN];
    int w_head = 0, w_count = 0;
    float sum_ax = 0, sum_ay = 0, sum_az = 0, sum_am = 0;
    float sq_ax = 0, sq_ay = 0, sq_az = 0;
    float sum_gx = 0, sum_gy = 0, sum_gz = 0;
    float sq_gx = 0, sq_gy = 0, sq_gz = 0;
    int64_t still_since_ms = -1;   /* start of the current quiet run */
    bool hold = false;             /* heading hold engaged */
    float gmag_ema = -1.0f;        /* EMA of |bias-corrected gyro| */
    const float BIAS_TAU_S = 8.0f; /* bias re-estimation time const */

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(10));
        if (!s_imu_ok) continue;
        float cax, cay, caz, cgx, cgy, cgz;    /* chip frame */
        if (!imu_read(&cax, &cay, &caz, &cgx, &cgy, &cgz)) continue;

        s_raw_acc[0] = cax; s_raw_acc[1] = cay; s_raw_acc[2] = caz;
        s_raw_amag = sqrtf(cax * cax + cay * cay + caz * caz);

        /* fix11: push this sample into the stationarity window and
         * track how long the board has been continuously quiet.
         * "Quiet" = mean |a| in 0.94..1.06 g AND every accel axis
         * stddev < 0.020 g AND every raw-gyro axis stddev < 2.0 dps
         * over the trailing second -- a board on a table sits at the
         * sensor noise floor, hand tremor and any real rotation
         * (which swings the gravity vector through the axes, or at
         * least shows up as gyro spread) break it.  Stddev is used
         * rather than the gyro mean precisely because the unknown
         * bias shifts the mean but not the spread.
         *
         * fix12.5: the gates were widened from the original
         * 0.97..1.03 g / 0.010 g / 1.0 dps.  On Rick's unit the hold
         * NEVER engaged in ~7 min of desk-still status pastes: the
         * heading drifted -3 deg in 99 s (-1.8 deg/min) with the
         * bias estimate frozen at its boot values, i.e. the online
         * re-estimation never ran.  That unit's QMI8658 reads ~3%
         * low at rest (resting vector ~(-0.97,+0.09,+0.02) g,
         * instantaneous |a| ~0.964..0.974), so the window mean
         * straddled the old 0.97 lower edge.  The widened stddev
         * gates, the corrected-|gyro| magnitude gate and the jolt
         * release remain the motion discriminators; the window
         * statistics are also mirrored to s_still_diag so `status`
         * can name the blocking gate if it still will not engage. */
        int64_t now_ms = esp_timer_get_time() / 1000;
        {
            if (w_count == WIN) {
                sum_ax -= w_ax[w_head]; sum_ay -= w_ay[w_head];
                sum_az -= w_az[w_head]; sum_am -= w_am[w_head];
                sq_ax -= w_ax[w_head] * w_ax[w_head];
                sq_ay -= w_ay[w_head] * w_ay[w_head];
                sq_az -= w_az[w_head] * w_az[w_head];
                sum_gx -= w_gx[w_head]; sum_gy -= w_gy[w_head];
                sum_gz -= w_gz[w_head];
                sq_gx -= w_gx[w_head] * w_gx[w_head];
                sq_gy -= w_gy[w_head] * w_gy[w_head];
                sq_gz -= w_gz[w_head] * w_gz[w_head];
            } else {
                w_count++;
            }
            w_ax[w_head] = cax; w_ay[w_head] = cay; w_az[w_head] = caz;
            w_am[w_head] = s_raw_amag;
            w_gx[w_head] = cgx; w_gy[w_head] = cgy; w_gz[w_head] = cgz;
            sum_ax += cax; sum_ay += cay; sum_az += caz;
            sum_am += s_raw_amag;
            sq_ax += cax * cax; sq_ay += cay * cay; sq_az += caz * caz;
            sum_gx += cgx; sum_gy += cgy; sum_gz += cgz;
            sq_gx += cgx * cgx; sq_gy += cgy * cgy; sq_gz += cgz * cgz;
            w_head = (w_head + 1) % WIN;

            bool quiet = false;
            if (w_count == WIN) {
                float mean_am = sum_am / WIN;
                float var_ax = sq_ax / WIN - (sum_ax / WIN) * (sum_ax / WIN);
                float var_ay = sq_ay / WIN - (sum_ay / WIN) * (sum_ay / WIN);
                float var_az = sq_az / WIN - (sum_az / WIN) * (sum_az / WIN);
                float var_gx = sq_gx / WIN - (sum_gx / WIN) * (sum_gx / WIN);
                float var_gy = sq_gy / WIN - (sum_gy / WIN) * (sum_gy / WIN);
                float var_gz = sq_gz / WIN - (sum_gz / WIN) * (sum_gz / WIN);
                /* fix12.5 widened gates (see the comment above) */
                quiet = mean_am > 0.94f && mean_am < 1.06f &&
                        var_ax < 0.0004f && var_ay < 0.0004f &&
                        var_az < 0.0004f &&          /* sd < 0.020 g */
                        var_gx < 4.0f && var_gy < 4.0f &&
                        var_gz < 4.0f;               /* sd < 2.0 dps */
                /* fix12.5 diagnostics: worst-axis stddevs (variance
                 * clamped at 0 -- running sums can leave a tiny
                 * negative residue) for the console `status` line. */
                float sd_ax = sqrtf(fmaxf(var_ax, 0.0f));
                float sd_ay = sqrtf(fmaxf(var_ay, 0.0f));
                float sd_az = sqrtf(fmaxf(var_az, 0.0f));
                float sd_gx = sqrtf(fmaxf(var_gx, 0.0f));
                float sd_gy = sqrtf(fmaxf(var_gy, 0.0f));
                float sd_gz = sqrtf(fmaxf(var_gz, 0.0f));
                s_still_diag.amag_mean = mean_am;
                s_still_diag.acc_sd_max =
                    fmaxf(sd_ax, fmaxf(sd_ay, sd_az));
                s_still_diag.gyro_sd_max =
                    fmaxf(sd_gx, fmaxf(sd_gy, sd_gz));
            }
            if (quiet) {
                if (still_since_ms < 0) still_since_ms = now_ms;
            } else {
                still_since_ms = -1;
            }
            s_still_diag.quiet = quiet;
            s_still_diag.quiet_ms =
                (quiet && still_since_ms >= 0) ? now_ms - still_since_ms : 0;
        }

        if (cal < CAL_SAMPLES) {           /* gyro bias calibration */
            bias_x += cgx; bias_y += cgy; bias_z += cgz;
            if (++cal == CAL_SAMPLES) {
                bias_x /= CAL_SAMPLES; bias_y /= CAL_SAMPLES; bias_z /= CAL_SAMPLES;
                ESP_LOGI(TAG, "gyro bias: %.2f %.2f %.2f dps", bias_x, bias_y, bias_z);
                s_bias_chip[0] = bias_x; s_bias_chip[1] = bias_y;
                s_bias_chip[2] = bias_z;
                /* seed the fused sky vector from the measured accel */
                float ax, ay, az;
                map_to_aircraft(cax, cay, caz, &ax, &ay, &az);
                float s[3] = { ax, ay, az };
                if (norm3(s)) {
                    sx = s[0]; sy = s[1]; sz = s[2];
                    seeded = true;
                    ESP_LOGI(TAG, "attitude seed: acc(aircraft)="
                             "(%+.2f,%+.2f,%+.2f) g -> pitch %+.1f roll %+.1f",
                             ax, ay, az,
                             atan2f(-sz, sy) * 57.29578f,
                             atan2f(-sx, sy) * 57.29578f);
                }
            }
            continue;
        }
        /* fix11: heading hold.  Engage when the board has been quiet
         * for >= 1 s AND the bias-corrected gyro magnitude is small
         * (< 4 dps EMA -- the second gate is what stops a smooth
         * constant-rate rotation, which has noise-floor stddev, from
         * being mistaken for stillness; if quiet persists >= 6 s the
         * gate relaxes to 12 dps so even a large boot-calibration
         * miss on a genuinely parked board still converges).  A jolt
         * (|a| outside 0.90..1.10 g or |gyro| > 15 dps) releases the
         * hold within one sample.  While held, the raw gyro is
         * exponentially averaged into the bias estimate (tau 8 s:
         * ~1600 samples per time constant, so sensor noise averages
         * out and the estimate tracks warm-up drift without ever
         * chasing real motion -- the gate above is the only way in). */
        float rgx = cgx, rgy = cgy, rgz = cgz;   /* raw, chip frame */
        cgx -= bias_x; cgy -= bias_y; cgz -= bias_z;
        {
            float gmag = sqrtf(cgx * cgx + cgy * cgy + cgz * cgz);
            if (gmag_ema < 0.0f) gmag_ema = gmag;
            else gmag_ema += 0.04f * (gmag - gmag_ema);
            bool was_hold = hold;
            hold = false;
            if (still_since_ms >= 0) {
                int64_t quiet_ms = now_ms - still_since_ms;
                if (quiet_ms >= 1000 &&
                    (gmag_ema < 4.0f || (quiet_ms >= 6000 && gmag_ema < 12.0f)))
                    hold = true;
            }
            if (s_raw_amag < 0.90f || s_raw_amag > 1.10f || gmag > 15.0f) {
                hold = false;              /* instant release on a jolt */
                still_since_ms = -1;
            }
            if (hold && !was_hold) {
                ESP_LOGI(TAG, "heading hold: stationary - heading "
                              "frozen, gyro bias adapting");
            } else if (!hold && was_hold) {
                ESP_LOGI(TAG, "heading hold: released - bias "
                              "re-estimated (%.2f, %.2f, %.2f) dps",
                         bias_x, bias_y, bias_z);
            }
            if (hold) {
                float alpha = dt / BIAS_TAU_S;
                bias_x += alpha * (rgx - bias_x);
                bias_y += alpha * (rgy - bias_y);
                bias_z += alpha * (rgz - bias_z);
                cgx = rgx - bias_x; cgy = rgy - bias_y; cgz = rgz - bias_z;
                s_bias_chip[0] = bias_x; s_bias_chip[1] = bias_y;
                s_bias_chip[2] = bias_z;
            }
            s_heading_hold = hold;
        }
        s_raw_gyro[0] = cgx; s_raw_gyro[1] = cgy; s_raw_gyro[2] = cgz;
        if (!seeded) continue;

        float ax, ay, az, gx, gy, gz;          /* aircraft frame */
        map_to_aircraft(cax, cay, caz, &ax, &ay, &az);
        map_gyro_to_aircraft(cgx, cgy, cgz, &gx, &gy, &gz);
        float amag = sqrtf(ax * ax + ay * ay + az * az);
        s_acc_air[0] = ax; s_acc_air[1] = ay; s_acc_air[2] = az;
        s_acc_air_mag = amag;

        /* gyro integration of the sky vector */
        float wx = gx * DEG2RAD, wy = gy * DEG2RAD, wz = gz * DEG2RAD;
        float nsx = sx - (wy * sz - wz * sy) * dt;
        float nsy = sy - (wz * sx - wx * sz) * dt;
        float nsz = sz - (wx * sy - wy * sx) * dt;
        sx = nsx; sy = nsy; sz = nsz;

        /* accel correction (complementary) when ~1 g */
        if (amag > 0.8f && amag < 1.2f) {
            float ux = ax / amag, uy = ay / amag, uz = az / amag;
            sx += 0.02f * (ux - sx);
            sy += 0.02f * (uy - sy);
            sz += 0.02f * (uz - sz);
        }
        {
            float s[3] = { sx, sy, sz };
            if (norm3(s)) { sx = s[0]; sy = s[1]; sz = s[2]; }
        }

        /* heading: gyro projected onto the gravity axis.  Frozen
         * while the fix11 stationary hold is engaged -- with no
         * absolute yaw reference, integrating a bias residual at
         * rest is pure error, so the published heading simply holds
         * its value until real motion releases the hold. */
        if (amag > 0.5f && !hold) {
            float ux = ax / amag, uy = ay / amag, uz = az / amag;
            float hdg_rate = -(gx * ux + gy * uy + gz * uz);
            heading += hdg_rate * dt;
            while (heading >= 360.0f) heading -= 360.0f;
            while (heading < 0.0f) heading += 360.0f;
        }

        /* BOOT-button cage requests */
        if (s_cage_req_set) {
            s_cage_req_set = false;
            cage_set(sx, sy, sz, heading);
        }
        if (s_cage_req_clear) {
            s_cage_req_clear = false;
            cage_clear();
        }

        /* extract the displayed attitude (cage transform if active) */
        float dx = sx, dy = sy, dz = sz;
        float hdg_out = heading;
        if (s_cage_active) {
            float c1 = s_cage_b1[0] * sx + s_cage_b1[1] * sy + s_cage_b1[2] * sz;
            float c2 = s_cage_b2[0] * sx + s_cage_b2[1] * sy + s_cage_b2[2] * sz;
            float c3 = s_cage_b3[0] * sx + s_cage_b3[1] * sy + s_cage_b3[2] * sz;
            dx = c1; dy = c3; dz = -c2;         /* D * B0^T * s */
            hdg_out = heading - s_cage_hdg0;
            while (hdg_out >= 360.0f) hdg_out -= 360.0f;
            while (hdg_out < 0.0f) hdg_out += 360.0f;
        }
        float pitch = atan2f(-dz, dy) * 57.29578f;   /* panel convention */
        float roll  = atan2f(-dx, dy) * 57.29578f;
        if (pitch > 90.0f) pitch = 90.0f;
        if (pitch < -90.0f) pitch = -90.0f;

        /* Pole safeguard (fix6): near |pitch| = 90 the extracted roll
         * is atan2 of two near-zero quantities, so a board lying flat
         * but a few degrees uneven shows a huge bogus scene roll
         * (the fix5 flat photo: pointer ~+40 deg, FD bars diagonal,
         * from a ~3 deg diagonal lie -- reproduced numerically).
         * While in the pole region, hold the displayed roll at the
         * value it had on entry; resume live roll on exit.  The
         * horizon/FD/pointer all follow the published roll, so the
         * flat display stays clean.  Hysteresis 80/76 deg avoids
         * chattering on the boundary.  The guard is |pitch|-based,
         * so it covers the flat pose identically now that the panel
         * convention (fix7) puts flat at pitch -90 instead of +90
         * (verified numerically).  Display-only: the fused vector
         * and the cage math are untouched, and a board caged while
         * flat shows displayed pitch ~0, so the guard is inactive
         * there and relative roll stays live. */
        static float s_roll_hold = 0.0f;
        static bool s_in_pole = false;
        if (!s_in_pole && fabsf(pitch) > 80.0f) s_in_pole = true;
        else if (s_in_pole && fabsf(pitch) < 76.0f) s_in_pole = false;
        if (s_in_pole) roll = s_roll_hold;
        else s_roll_hold = roll;

        flight_data_set_imu(pitch, roll, hdg_out);
    }
}

/* ---------------- PCF85063 RTC ----------------
 * Time registers start at 0x04: sec, min, hour, day, weekday, month, year
 * (all BCD; seconds bit 7 = oscillator-stop flag).                    */

static uint8_t bcd2bin(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

bool rtc_get_time(int *year, int *month, int *day, int *hh, int *mm, int *ss)
{
    if (!s_rtc) return false;
    uint8_t b[7];
    if (dev_read(s_rtc, 0x04, b, sizeof(b)) != ESP_OK) return false;
    if (b[0] & 0x80) return false;               /* oscillator stop: unset */
    *ss = bcd2bin(b[0] & 0x7F);
    *mm = bcd2bin(b[1] & 0x7F);
    *hh = bcd2bin(b[2] & 0x3F);
    *day = bcd2bin(b[3] & 0x3F);
    *month = bcd2bin(b[5] & 0x1F);
    *year = 2000 + bcd2bin(b[6]);
    return (*year >= 2025 && *month >= 1 && *month <= 12);
}

void rtc_set_time(int year, int month, int day, int hh, int mm, int ss)
{
    if (!s_rtc) return;
    uint8_t b[8];
    b[0] = 0x04;
    b[1] = bin2bcd(ss);
    b[2] = bin2bcd(mm);
    b[3] = bin2bcd(hh);
    b[4] = bin2bcd(day);
    b[5] = 0;                                    /* weekday, unused */
    b[6] = bin2bcd(month);
    b[7] = bin2bcd(year - 2000);
    i2c_master_transmit(s_rtc, b, sizeof(b), 100);
}

/* Set the RTC from the firmware build timestamp (__DATE__/__TIME__, UTC
 * on the build machine) when it has never been set. */
static void rtc_maybe_set_from_build(void)
{
    int y, mo, d, hh, mm, ss;
    if (rtc_get_time(&y, &mo, &d, &hh, &mm, &ss)) return;
    char mon_str[4] = {0};
    int bd = 0, by = 0, bh = 0, bmi = 0, bs = 0;
    sscanf(__DATE__, "%3s %d %d", mon_str, &bd, &by);
    sscanf(__TIME__, "%d:%d:%d", &bh, &bmi, &bs);
    const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *p = strstr(months, mon_str);
    int bmo = p ? (int)(p - months) / 3 + 1 : 1;
    rtc_set_time(by, bmo, bd, bh, bmi, bs);
    ESP_LOGI(TAG, "RTC was unset; set from build time %04d-%02d-%02d %02d:%02d:%02d",
             by, bmo, bd, bh, bmi, bs);
}

esp_err_t sensors_init(void)
{
    s_rtc = add_dev(ADDR_PCF85063);
    esp_err_t err = imu_init();
    s_imu_ok = (err == ESP_OK);
    if (!s_imu_ok) ESP_LOGW(TAG, "QMI8658 init failed: %s", esp_err_to_name(err));
    else ESP_LOGI(TAG, "QMI8658 ok");
    rtc_maybe_set_from_build();
    xTaskCreate(boot_button_task, "bootbtn", 2048, NULL, 3, NULL);
    ESP_LOGI(TAG, "BOOT button (GPIO0): short press = attitude zero, "
                  "long press (>=2 s) = clear");
    return ESP_OK;   /* RTC/IMU absence must not block the demo */
}

bool sensors_imu_ok(void)
{
    return s_imu_ok;
}
