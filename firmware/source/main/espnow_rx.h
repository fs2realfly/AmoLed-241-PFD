#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/*
 * ESP-NOW telemetry frame sent by an external sensor node.
 * Fixed 40-byte packed struct, little-endian (both ends are ESP32).
 * Broadcast or unicast to this device's STA MAC; WiFi channel 1.
 * A sensor node only has to fill this struct and esp_now_send() it
 * at 10-20 Hz; no pairing handshake is used in phase 1.
 */
#define PFD_TELEM_MAGIC 0x50524644u   /* 'PRFD' */

typedef struct __attribute__((packed)) {
    uint32_t magic;        /* PFD_TELEM_MAGIC */
    uint8_t  version;      /* 1 */
    uint8_t  gps_fix;      /* 0 = none, 1 = 2D, 2 = 3D (sender's GPS) */
    uint8_t  sats;         /* sender's GPS satellites */
    uint8_t  reserved;
    float    pitch_deg;    /* nose-up positive */
    float    roll_deg;     /* right-wing-down positive */
    float    heading_deg;  /* 0..360 */
    float    baro_alt_ft;  /* barometric altitude, referenced to 1013.25 hPa */
    float    vs_fpm;       /* vertical speed */
    float    gs_kt;        /* ground speed */
    uint8_t  utc_hh;
    uint8_t  utc_mm;
    uint8_t  utc_ss;
    uint8_t  pad;
    uint32_t seq;          /* sender frame counter */
} pfd_telemetry_t;         /* 40 bytes */

esp_err_t espnow_rx_init(void);

/* Copy of the newest valid frame. Returns false if none received yet. */
bool espnow_get_latest(pfd_telemetry_t *out, uint32_t *frame_count,
                       int64_t *last_rx_ms);

/* fix12: pause/resume reception while the Wi-Fi file manager owns
 * the radio in AP mode.  pause() unregisters the callback and
 * deinitialises ESP-NOW (frames stop arriving, so flight_data falls
 * back to the onboard IMU / GPS / demo exactly as when no sender is
 * in range); resume() re-initialises it on the STA interface. */
void espnow_rx_pause(void);
void espnow_rx_resume(void);
bool espnow_rx_is_paused(void);
