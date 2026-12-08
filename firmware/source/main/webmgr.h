#pragma once

#include <stdbool.h>
#include "esp_err.h"

/*
 * Wi-Fi file manager (fix12, manual ch.5).
 *
 * Toggled by a double click of the side key.  ON: the radio
 * switches to AP+STA, ESP-NOW reception is paused, a soft AP
 * "My-Flight-Data" (WPA2, 12345678) serves the file-manager page
 * at http://192.168.4.1 and http://amoled241.local (mDNS), and the
 * top-left indicator shows "WIFI: 192.168.4.1".  OFF (double
 * click again): AP, HTTP server and mDNS stop, the radio returns to
 * plain STA on channel 1 and ESP-NOW reception resumes.
 *
 * This is a post-landing ground function; the PFD itself keeps
 * running throughout.
 */
esp_err_t webmgr_init(void);

/* Toggle AP mode.  Called from the side-key task; the transition
 * takes a moment (radio restart) and never blocks the UI. */
void webmgr_toggle(void);

bool webmgr_active(void);
