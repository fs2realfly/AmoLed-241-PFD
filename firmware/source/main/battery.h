#pragma once

#include <stdbool.h>
#include "esp_err.h"

/*
 * Battery voltage sensing (fix12).
 *
 * The board's lithium cell is sensed on ADC2 channel 6 (GPIO17)
 * behind a x3 divider (Waveshare 01_ADC_Test pin facts).  ADC2 is
 * shared with the Wi-Fi radio, so individual reads can fail while
 * Wi-Fi is active; the sampler retries a few times per cycle and
 * holds the last good value.  Sampling runs at ~1 Hz in its own
 * task -- the flight recorder only reads the cached value.
 */
esp_err_t battery_init(void);

/* Latest battery voltage (V) and state of charge (%).  Returns
 * false until the first successful sample lands. */
bool battery_get(float *volts, int *soc_pct);

/* Li-ion SOC estimate (%) for a terminal voltage, from the knot
 * table in battery.c.  Exposed for the console/web status paths so
 * they all agree. */
int battery_soc_from_volts(float volts);
