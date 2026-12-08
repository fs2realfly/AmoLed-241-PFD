#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/*
 * Flight data recorder (fix12, manual ch.4 + ch.6).
 *
 * Side key (GPIO15) single click toggles recording to the MicroSD
 * card: /sdcard/flight_logs/FLIGHT_YYYYMMDD_HHMMSS.csv at 10 Hz,
 * 19 columns.  Stopping the recording flushes and closes the CSV
 * and auto-converts it to a matching .kml in a background task.
 * A double click on the same key toggles the Wi-Fi file
 * manager instead (handled here, forwarded to webmgr).  There is
 * deliberately NO long-press action: the key shares the board's
 * hardware power-latch circuit, so holding it cuts power (fix12.2).
 *
 * The status block below drives the top-left on-screen indicator:
 * [SD RDY] / [* REC] / [KML...] / [NO SD] / WIFI (webmgr has
 * display priority).  [KML...] (fix12.3) covers the window after
 * a stop has flushed+closed the CSV but the background KML
 * conversion is still running: [SD RDY] only returns once the
 * .kml is finished, so RDY on screen means both files are done.
 */

typedef struct {
    bool     sd_mounted;
    bool     recording;
    bool     converting;        /* fix12.3: stop-triggered KML
                                 * conversion still running */
    char     file[48];          /* current/last CSV base name */
    uint32_t rows;              /* rows written to the current file */
    int64_t  nosd_flash_until_ms; /* REC pressed with no card: flash
                                   * [NO SD] until this esp_timer ms */
} recorder_status_t;

esp_err_t recorder_init(void);

/* Toggle recording (same action as a side-key click).  Safe to
 * call from any task; the logging task performs the file work. */
void recorder_toggle(void);

void recorder_get_status(recorder_status_t *out);
