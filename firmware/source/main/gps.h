#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    bool     module_alive;   /* any checksum-valid sentence in the last 5 s */
    int      fix_quality;    /* GGA: 0 = no fix, 1 = GPS, 2 = DGPS, ... */
    int      sats;           /* GGA satellites in use */
    bool     time_valid;     /* GGA/RMC UTC time seen */
    int      utc_hh, utc_mm, utc_ss;
    bool     pos_valid;
    double   lat_deg, lon_deg;
    float    alt_m;          /* GGA GPS altitude (not used for the baro tape) */
    bool     rmc_valid;      /* RMC status 'A' and sentence < 3 s old */
    float    gs_kt;          /* RMC ground speed */
    float    course_deg;     /* RMC course over ground */
    int      day, mon, year; /* RMC date */
    /* GSA (fix12): fix type 1 = none, 2 = 2D, 3 = 3D; HDOP.  fix_type
     * is 0 until the first GSA parses. */
    int      fix_type;
    float    hdop;
    uint32_t gsa_count;
    int64_t  last_gsa_ms;    /* esp_timer ms of the last GSA, -1 none */
    int64_t  last_time_ms;   /* esp_timer ms of the last sentence that
                              * carried UTC time (GGA or RMC); lets the
                              * recorder interpolate sub-second time
                              * between the 1 Hz NMEA updates */
    uint32_t gga_count, rmc_count;
    uint32_t rx_bytes;       /* raw UART bytes read, before NMEA parsing */
    int      baud;           /* current UART baud (auto-baud scan/lock) */
    int64_t  last_sentence_ms;
} gps_state_t;

/* LC76G on UART1 (board UART header, GPIO43/44), 9600 baud initially.
 * If no checksum-valid sentence parses, an auto-baud scan cycles
 * 4800/38400/115200/9600 until one does. Starts the receiver task. */
esp_err_t gps_init(void);

void gps_get_state(gps_state_t *out);

/* Tap the raw UART stream: copy up to cap bytes as the receiver task
 * reads them (the NMEA parser keeps running on the same bytes; nothing
 * is diverted). Blocks until the capture fills or timeout_ms elapses.
 * Returns the number of bytes captured, or -1 if a capture is already
 * in progress. */
int gps_dump_capture(uint8_t *buf, int cap, int timeout_ms);
