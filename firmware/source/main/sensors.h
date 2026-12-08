#pragma once

#include <stdbool.h>
#include "esp_err.h"

/* QMI8658 IMU + PCF85063 RTC on the shared I2C bus. */
esp_err_t sensors_init(void);

/* 100 Hz IMU fusion loop; publishes pitch/roll/heading into flight_data.
 * Never returns - spawn as a task. The first ~1.5 s are used for gyro
 * bias calibration, so keep the board still right after power-on.
 * Afterwards, detected stationarity freezes heading integration and
 * re-estimates the gyro bias in the background (fix11 heading hold). */
void sensors_task(void *arg);

bool sensors_imu_ok(void);

/* Latest raw IMU sample in the CHIP frame (register axes, before the
 * aircraft-frame mapping): accel in g, gyro in deg/s with the startup
 * bias removed, plus |accel| in g.  Diagnostic for the `status`
 * console command: at rest exactly one accel axis should read
 * +/-1.00 g. */
void sensors_get_raw(float acc_g[3], float gyro_dps[3], float *amag);

/* Latest measured accel in the AIRCRAFT (panel) frame, in g:
 * (x = display right, y = display up, z = toward the pilot), plus
 * its magnitude.  Updated every fusion iteration once the attitude
 * is seeded.  Used by the fix12 flight recorder for its AccX/Y/Z_g
 * and GLoad columns. */
void sensors_get_accel_aircraft(float acc_g[3], float *amag);

/* Attitude-zero ("cage", BOOT button) state: returns true when a
 * reference is active; ref_sky receives the captured sky unit vector
 * in the AIRCRAFT frame, heading0_deg the captured heading. */
bool sensors_att_zero_info(float ref_sky[3], float *heading0_deg);

/* Heading hold (fix11): true while the board is detected stationary
 * and heading integration is frozen (the gyro bias is being
 * re-estimated in the background).  bias_dps receives the current
 * gyro bias estimate in the CHIP frame, deg/s.  Diagnostic for the
 * `status` console command. */
void sensors_get_hold_state(bool *heading_hold, float bias_dps[3]);

/* Stillness diagnostics (fix12.5): the latest 1 s window statistics
 * behind the heading-hold decision, so `status` can show WHICH gate
 * is blocking when the hold will not engage.  amag_mean is the window
 * mean of |accel| in g; acc_sd_max / gyro_sd_max are the worst
 * (largest) per-axis stddevs, in g and dps; quiet is the result of
 * the latest window evaluation; quiet_ms is how long the board has
 * been continuously quiet (0 when the latest evaluation was not
 * quiet).  Updated every fusion iteration once the window is full;
 * all zeros before that. */
typedef struct {
    float   amag_mean;
    float   acc_sd_max;
    float   gyro_sd_max;
    bool    quiet;
    int64_t quiet_ms;
} sensors_still_diag_t;

void sensors_get_still_diag(sensors_still_diag_t *out);

/* RTC access. Returns false if the RTC did not respond or its oscillator
 * stop flag is set (time unset). */
bool rtc_get_time(int *year, int *month, int *day, int *hh, int *mm, int *ss);
void rtc_set_time(int year, int month, int day, int hh, int mm, int ss);
