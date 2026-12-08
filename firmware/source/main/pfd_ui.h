#pragma once

/* Build the PFD screen and start its refresh timers.
 * Must be called after board_init() (LVGL is up) and before the LVGL
 * task starts handling timers. All LVGL access stays in the LVGL task
 * afterwards (timers + button callbacks). */
void pfd_ui_init(void);

/* Frame-rate / canvas-render instrumentation (fix10). Values are
 * refreshed about once per second by the label timer from the draw
 * callbacks' accumulators; safe to read from any task. */
typedef struct {
    float fps;        /* attitude frames per second (same number the
                         on-screen FPS label shows) */
    float att_ms;     /* avg draw_attitude() time per attitude frame */
    float tapes_ms;   /* avg combined GS+ALT+HSI canvas draw time,
                         amortized per attitude frame */
} pfd_perf_t;

void pfd_ui_get_perf(pfd_perf_t *out);
