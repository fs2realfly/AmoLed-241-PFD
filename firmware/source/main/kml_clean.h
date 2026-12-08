/* kml_clean.h -- trajectory cleaning + EKF stage for on-device
 * CSV -> KML conversion. Pure C99 + libm, no ESP-IDF dependency,
 * so the exact code that ships in firmware is host-testable.
 *
 * Pipeline (mirrors the reference clean_ekf_kml.py):
 *   validity screen -> frozen-run dedupe -> stay-point compression
 *   -> out-and-back spike removal -> 6-state EKF (CV model,
 *   geodetic measurement, innovation gating, ZUPT on frozen fixes)
 *   -> low-speed de-spin pass.
 * The raw CSV on SD is never modified; cleaning lives only in
 * the KML conversion path.
 */
#ifndef KML_CLEAN_H
#define KML_CLEAN_H

#include <stdint.h>
#include <stdlib.h>

typedef struct { double lat, lon, alt; } kc_point_t;

typedef struct {
    int dropped_invalid;   /* (0,0) / out-of-range fixes          */
    int frozen_runs;       /* runs >= 10 s of identical fixes     */
    long frozen_samples;   /* samples held inside those runs      */
    int jitter_removed;    /* stay-point compression removals     */
    int spikes_removed;    /* out-and-back spikes                 */
    int gated;             /* EKF innovation-gate rejections      */
    int despin_removed;    /* low-speed >60 deg heading steps cut */
    int spin_before;       /* in-place spin steps in raw track    */
    int spin_after;        /* in-place spin steps in output       */
} kc_report_t;

/* Optional allocator override (firmware sets PSRAM-backed hooks;
 * default is malloc/free). Call once before converting.        */
void kc_set_allocator(void *(*alloc_fn)(size_t), void (*free_fn)(void *));

/* Core stage: pts[0..m) are the unique fixes in time order and
 * runs[i] is how many consecutive raw samples held pts[i].
 * Works in place: on return pts[0..ret) holds the cleaned track.
 * Returns the cleaned point count, or -1 on allocation failure
 * (pts then still holds the unique fixes, count m).             */
int kc_clean_runs(kc_point_t *pts, const uint32_t *runs, int m,
                  double sample_hz, kc_report_t *rep);

/* Convenience wrapper: raw samples -> validity + dedupe -> core.
 * out[] is a caller buffer of n kc_point_t. Returns count.      */
int kc_clean_ekf(const kc_point_t *raw, int n, double sample_hz,
                 kc_point_t *out, kc_report_t *rep);

#endif
