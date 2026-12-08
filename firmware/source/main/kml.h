#pragma once

#include <stdbool.h>

/*
 * CSV -> KML converter (fix12).
 *
 * Turns one flight-recorder CSV (see recorder.c for the 19-column
 * format) into a Google Earth KML 2.2 file: an amber 3D-extruded
 * track (absolute altitude), a green "Takeoff / Start" placemark
 * and a red "Touchdown / End" placemark carrying the flight stats.
 * Only rows with a valid position fix (Fix >= 2) enter the track.
 *
 * This module is pure stdio C on purpose: the same file compiles
 * on the host for verification (build with -DKML_HOST_TEST).
 */

typedef struct {
    int   total_points;    /* all data rows in the CSV */
    int   track_points;    /* rows with Fix >= 2 that form the track */
    float max_alt_m;
    float max_speed_kmh;
    char  start_date[16], start_time[16];   /* first track row */
    char  end_date[16], end_time[16];       /* last track row */
    float start_lat, start_lon, start_alt_m;
    float end_lat, end_lon, end_alt_m;
    /* fix14: cleaning-stage results. used_clean = 1 when the
     * track came from the clean+EKF pipeline (kml_clean.c);
     * then track_points is the CLEANED point count and
     * start/end describe the cleaned track. 0 = legacy raw
     * streaming fallback (amber line), track_points as before. */
    int   used_clean;
    int   clean_jitter;    /* stay-point compression removals */
    int   clean_spikes;    /* out-and-back spikes removed */
    int   clean_gated;     /* EKF innovation-gate rejections */
    int   clean_despin;    /* low-speed spin points removed */
    int   clean_spin_before;
    int   clean_spin_after;
    int   clean_frozen_runs;
} kml_stats_t;

/* Convert csv_path to kml_path.  Returns 0 on success, -1 if the
 * CSV cannot be opened, -2 if the KML cannot be created.  stats
 * may be NULL. */
int kml_convert(const char *csv_path, const char *kml_path,
                kml_stats_t *stats);

/* Build "<dir>/<csv_name with .csv replaced by .kml>". */
void kml_path_for(const char *dir, const char *csv_name,
                  char *out, unsigned out_sz);

/* Single-conversion gate shared by the recorder's auto-convert and
 * the web "To KML" action: only one conversion runs at a time. */
bool kml_job_begin(void);   /* false when a conversion is running */
void kml_job_end(void);
bool kml_job_busy(void);
