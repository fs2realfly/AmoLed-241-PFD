#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Merged, display-ready snapshot produced by flight_data_task(). */
typedef struct {
    float pitch_deg;         /* nose-up positive */
    float roll_deg;          /* right-wing-down positive */
    float heading_deg;       /* 0..360 */
    float heading_bug_deg;
    bool  attitude_espnow;   /* true: ESP-NOW, false: onboard IMU */

    /* Attitude zero ("cage", BOOT button on the IMU path) */
    bool  att_zero_active;
    bool  att_zero_flash_set;        /* flash text: true SET, false ABSOLUTE */
    int64_t att_zero_flash_until_ms; /* show the on-screen note until then */

    float alt_ft;            /* displayed altitude (source per alt_source) */
    float vs_fpm;
    bool  baro_demo;         /* true: altitude source is the demo generator */
    int   alt_source;        /* 0 DEMO, 1 GPS, 2 BARO (ESP-NOW telemetry) */

    float gs_kt;
    bool  gs_valid;          /* false -> tape shows "--" */
    int   gs_source;         /* 0 none, 1 GPS, 2 ESP-NOW */

    float qnh_hpa;

    bool  espnow_live;       /* valid frame within the last 2 s */
    uint32_t espnow_frames;

    /* GPS (LC76G) */
    bool  gps_alive;
    int   gps_fix_quality;
    int   gps_sats;
    float gps_course_deg;
    bool  gps_course_active; /* RMC valid and GS > 3 kt: heading = course */
    int64_t gps_age_ms;      /* age of last NMEA sentence, -1 if none */
    float gps_alt_m;         /* GGA GPS altitude, metres */
    bool  gps_alt_valid;     /* fix present, alt usable */
    bool  gps_time_valid;    /* fresh GPS UTC available */
    int   gps_hh, gps_mm, gps_ss;

    /* Clock shown in the top bar: GPS UTC when fresh, else RTC */
    bool  time_valid;
    bool  time_from_gps;
    int   hh, mm, ss;
    int   day, mon, year;
} pfd_view_t;

void flight_data_init(void);

/* 20 Hz merge + demo-data housekeeping. Never returns - spawn as task. */
void flight_data_task(void *arg);

void flight_data_get_view(pfd_view_t *out);

/* Producers */
void flight_data_set_imu(float pitch_deg, float roll_deg, float heading_deg);

/* Attitude-zero state from the IMU module.  flash=true shows the
 * ~1 s on-screen note ("ATT ZERO SET" when active, else
 * "ATT ABSOLUTE"). */
void flight_data_set_att_zero(bool active, bool flash);

/* User adjustments (touch buttons + console) */
void flight_data_adjust_qnh(float delta_hpa);
void flight_data_set_qnh(float hpa);
float flight_data_get_qnh(void);
void flight_data_adjust_heading_bug(float delta_deg);
void flight_data_set_heading_bug(float deg);
