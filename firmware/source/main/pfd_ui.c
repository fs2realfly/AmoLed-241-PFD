#include "pfd_ui.h"
#include "flight_data.h"
#include "board_pins.h"
#include "recorder.h"
#include "webmgr.h"
#include "battery.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "lvgl.h"

/*
 * Layout matched to the approved preview (preview/pfd_preview.png,
 * drawn at 2x; coordinates here are real 600x450 panel pixels):
 *   top bar: date | time+source | GPS status+UTC | inHg, VS, big ALT
 *   left:  GS tape (blue) with centre readout box + metric sub-readouts
 *   centre: ADI with HDG/ALT corner chips
 *   right: ALT tape (blue) + VS scale + red hatch below 0 ft
 *   bottom: HSI arc (centre below screen edge), HDG bug controls left,
 *           GPS altitude (m), QNH controls + ALT SRC box right
 */

#define WHITE  0xE8EDF2
#define GREEN  0x3DDC5A
#define CYAN   0x39C2D7
#define ORANGE 0xF0A13A
#define PURPLE 0xC86DD7
#define YELLOW 0xFFD83D
#define PINK   0xFF7AD9
#define TAPE   0x1D3F9E
#define TICKC  0x9DB9F2
#define TAPETXT 0xDBE6FF
#define GRAY   0x8FA3B8
#define DARK   0x0A0F1E
#define GROUND 0x8A6A52
#define SKY_HI 0x2B6FD6
#define SKY_LO 0x4A97E8
#define SEPGREEN 0x39D353

/* geometry */
#define GS_CANVAS_X 26
#define GS_CANVAS_Y 94
#define GS_CANVAS_W 104
#define GS_CANVAS_H 256
#define ATT_X 120
#define ATT_Y 90
#define ATT_W 345
#define ATT_H 260
#define ALT_CANVAS_X 452
#define ALT_CANVAS_Y 90
#define ALT_CANVAS_W 148
#define ALT_CANVAS_H 270
#define HSI_CANVAS_X 180
#define HSI_CANVAS_Y 338
#define HSI_CANVAS_W 225
#define HSI_CANVAS_H 112

static lv_obj_t *s_att_canvas, *s_gs_canvas, *s_alt_canvas, *s_hsi_canvas;
static lv_obj_t *s_date_lbl, *s_time_lbl, *s_time_src_lbl, *s_gps_lbl, *s_utc_lbl;
static lv_obj_t *s_mode_lbl, *s_baro_lbl, *s_vs_lbl, *s_bigalt_lbl, *s_fps_lbl;
static lv_obj_t *s_sd_lbl;
static lv_obj_t *s_batt_fill, *s_batt_pct_lbl;
static lv_obj_t *s_hdg_chip, *s_alt_chip, *s_gs_box_lbl, *s_alt_box_lbl;
static lv_obj_t *s_hdg_val_lbl, *s_qnh_val_lbl, *s_hdg_num_lbl;
static lv_obj_t *s_gpsalt_lbl, *s_ms_lbl, *s_kmh_lbl;
static lv_obj_t *s_att_zero_lbl;
static lv_obj_t *s_altsrc_lbl;

/* ---- label text cache (fix10) ----
 * lv_label_set_text() invalidates the label (and everything under it)
 * even when the new text is identical, so re-setting every label on
 * every timer tick forces LVGL to re-render - and re-flush - areas
 * that did not change. Gate every periodic label update through this
 * cache: unchanged text costs one strcmp, changed text behaves
 * exactly like lv_label_set_text(). LVGL-task context only. */
#define LABEL_CACHE_N 28
typedef struct { lv_obj_t *obj; char text[48]; } label_cache_t;
static label_cache_t s_label_cache[LABEL_CACHE_N];

static void set_text_cached(lv_obj_t *obj, const char *txt)
{
    label_cache_t *free_slot = NULL;
    for (int i = 0; i < LABEL_CACHE_N; i++) {
        label_cache_t *e = &s_label_cache[i];
        if (e->obj == obj) {
            if (strcmp(e->text, txt) == 0) return;
            snprintf(e->text, sizeof(e->text), "%s", txt);
            lv_label_set_text(obj, txt);
            return;
        }
        if (!e->obj && !free_slot) free_slot = e;
    }
    if (free_slot) {
        free_slot->obj = obj;
        snprintf(free_slot->text, sizeof(free_slot->text), "%s", txt);
    }
    lv_label_set_text(obj, txt);
}

/* ---- canvas render instrumentation (fix10) ----
 * Draw-callback times accumulate here; the label timer publishes
 * per-second averages (read by pfd_ui_get_perf). */
static uint64_t s_perf_att_us, s_perf_tapes_us;
static float s_perf_fps, s_perf_att_ms, s_perf_tapes_ms;

void pfd_ui_get_perf(pfd_perf_t *out)
{
    out->fps = s_perf_fps;
    out->att_ms = s_perf_att_ms;
    out->tapes_ms = s_perf_tapes_ms;
}

static lv_obj_t *make_canvas(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *c = lv_canvas_create(parent);
    void *buf = heap_caps_malloc(w * h * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    lv_canvas_set_buffer(c, buf, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_radius(c, 0, 0);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    return c;
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int w,
                            const lv_font_t *font, uint32_t color,
                            lv_text_align_t align, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, text);
    lv_obj_set_clickable(l, false);
    return l;
}

/* ---------------- canvas draw helpers ---------------- */

static void c_rect(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = LV_OPA_COVER;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}

static void c_rrect(lv_layer_t *l, int x1, int y1, int x2, int y2,
                    uint32_t color, int radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}

static void c_line(lv_layer_t *l, float x1, float y1, float x2, float y2,
                   uint32_t color, int width)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = width;
    d.p1.x = x1; d.p1.y = y1;
    d.p2.x = x2; d.p2.y = y2;
    lv_draw_line(l, &d);
}

static void c_tri(lv_layer_t *l, float x1, float y1, float x2, float y2,
                  float x3, float y3, uint32_t color)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.opa = LV_OPA_COVER;
    d.p[0].x = x1; d.p[0].y = y1;
    d.p[1].x = x2; d.p[1].y = y2;
    d.p[2].x = x3; d.p[2].y = y3;
    lv_draw_triangle(l, &d);
}

/* LVGL canvas draw tasks keep the label text POINTER and only copy it
 * when dsc.text_local is set (see lv_draw_label.c); the tasks execute
 * at lv_canvas_finish_layer time. Passing a loop's reused stack buffer
 * therefore makes EVERY label in the loop render with the buffer's
 * final contents - that was the fix1 bug behind the GS tape reading
 * "70" at every tick and the ALT tape's garbage glyphs. Give each
 * drawn label its own storage from a small rotating pool instead.
 * The pool is large enough for the worst single canvas draw (HSI,
 * ~13 labels) before its layer is finished and the tasks execute. */
#define LABEL_POOL_N   40
#define LABEL_POOL_LEN 20
static char s_label_pool[LABEL_POOL_N][LABEL_POOL_LEN];
static unsigned s_label_pool_idx;

static const char *label_pool_copy(const char *txt)
{
    char *slot = s_label_pool[s_label_pool_idx++ % LABEL_POOL_N];
    snprintf(slot, LABEL_POOL_LEN, "%s", txt);
    return slot;
}

static void c_label(lv_layer_t *l, int x, int y, int w, const char *txt,
                    const lv_font_t *font, uint32_t color, lv_text_align_t align)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.color = lv_color_hex(color);
    d.text = label_pool_copy(txt);
    d.align = align;
    lv_area_t a = { x, y, x + w - 1, y + 30 };
    lv_draw_label(l, &d, &a);
}

static float norm360f(float h)
{
    while (h >= 360.0f) h -= 360.0f;
    while (h < 0.0f) h += 360.0f;
    return h;
}

/* ---------------- attitude indicator ---------------- */

static void draw_attitude(const pfd_view_t *v)
{
    const int W = ATT_W, H = ATT_H;
    const float cx = W / 2.0f, cy = H / 2.0f;      /* 172.5, 130 */
    const float ppd = 3.5f;                        /* px per pitch degree */
    float roll_r = v->roll_deg * 0.01745329f;
    float ux = cosf(roll_r), uy = -sinf(roll_r);    /* along the horizon */
    float nx = sinf(roll_r), ny = cosf(roll_r);     /* toward the ground */
    float hx = cx + nx * v->pitch_deg * ppd;
    float hy = cy + ny * v->pitch_deg * ppd;

    lv_layer_t layer;
    lv_canvas_init_layer(s_att_canvas, &layer);

    /* sky with vertical gradient */
    {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_grad.dir = LV_GRAD_DIR_VER;
        d.bg_grad.stops_count = 2;
        d.bg_grad.stops[0].color = lv_color_hex(SKY_HI);
        d.bg_grad.stops[0].opa = LV_OPA_COVER;
        d.bg_grad.stops[0].frac = 0;
        d.bg_grad.stops[1].color = lv_color_hex(SKY_LO);
        d.bg_grad.stops[1].opa = LV_OPA_COVER;
        d.bg_grad.stops[1].frac = 255;
        lv_area_t a = { 0, 0, W - 1, H - 1 };
        lv_draw_rect(&layer, &d, &a);
    }
    /* ground: two triangles = rotated half-plane quad */
    float gx1 = hx - ux * 560, gy1 = hy - uy * 560;
    float gx2 = hx + ux * 560, gy2 = hy + uy * 560;
    float gx3 = gx2 + nx * 560, gy3 = gy2 + ny * 560;
    float gx4 = gx1 + nx * 560, gy4 = gy1 + ny * 560;
    c_tri(&layer, gx1, gy1, gx2, gy2, gx3, gy3, GROUND);
    c_tri(&layer, gx1, gy1, gx3, gy3, gx4, gy4, GROUND);
    c_line(&layer, hx - ux * 560, hy - uy * 560, hx + ux * 560, hy + uy * 560,
           0xFFFFFF, 3);

    /* pitch ladder: +-10/20 (labelled, half 60), +-30 (half 40) */
    for (int a = -30; a <= 30; a += 10) {
        if (a == 0) continue;
        float o = (v->pitch_deg - a) * ppd;
        float lx = cx + nx * o, ly = cy + ny * o;
        if (lx < -90 || lx > W + 90 || ly < -60 || ly > H + 60) continue;
        float half = (abs(a) == 30) ? 40 : 60;
        if (a > 0) {
            c_line(&layer, lx - ux * half, ly - uy * half,
                   lx + ux * half, ly + uy * half, 0xFFFFFF, 3);
        } else {
            c_line(&layer, lx - ux * half, ly - uy * half,
                   lx - ux * half * 0.35f, ly - uy * half * 0.35f, 0xFFFFFF, 3);
            c_line(&layer, lx + ux * half * 0.35f, ly + uy * half * 0.35f,
                   lx + ux * half, ly + uy * half, 0xFFFFFF, 3);
        }
        if (abs(a) <= 20) {
            char num[8];
            snprintf(num, sizeof(num), "%d", abs(a));
            int tx = (int)(lx + ux * (half + 8)) - 11;
            int ty = (int)(ly + uy * (half + 8)) - 7;
            c_label(&layer, tx, ty, 22, num, &lv_font_montserrat_12, 0xFFFFFF,
                    LV_TEXT_ALIGN_CENTER);
            tx = (int)(lx - ux * (half + 8)) - 11;
            ty = (int)(ly - uy * (half + 8)) - 7;
            c_label(&layer, tx, ty, 22, num, &lv_font_montserrat_12, 0xFFFFFF,
                    LV_TEXT_ALIGN_CENTER);
        }
    }

    /* roll scale (fixed ticks) + yellow pointer rotating with the ball */
    const float R = 118.0f;
    const int ticks[] = { -45, -30, -10, 0, 10, 30, 45 };
    for (unsigned i = 0; i < sizeof(ticks) / sizeof(ticks[0]); i++) {
        int b = ticks[i];
        float br = b * 0.01745329f;
        float len = (b % 30 == 0) ? 14 : 11;
        float sx = cx + R * sinf(br), sy = cy - R * cosf(br);
        float ex = cx + (R - len) * sinf(br), ey = cy - (R - len) * cosf(br);
        c_line(&layer, ex, ey, sx, sy, 0xFFFFFF, 3);
    }
    {
        float dx = sinf(roll_r), dy = -cosf(roll_r);
        float qx = cosf(roll_r), qy = sinf(roll_r);
        float axp = cx + (R - 26) * dx, ayp = cy + (R - 26) * dy;  /* apex, inward */
        float bx = cx + (R - 4) * dx, by = cy + (R - 4) * dy;      /* base centre */
        c_tri(&layer, axp, ayp, bx - qx * 9, by - qy * 9, bx + qx * 9, by + qy * 9,
              YELLOW);
    }

    /* flight-director bars: two pink segments, gap at centre,
     * rotated with the horizon, offset by pitch/roll error to level */
    {
        float fdy = v->pitch_deg * 2.0f;
        if (fdy > 45) fdy = 45;
        if (fdy < -45) fdy = -45;
        float fcx = cx + nx * fdy, fcy = cy + ny * fdy;
        c_line(&layer, fcx - ux * 110, fcy - uy * 110, fcx - ux * 18, fcy - uy * 18,
               PINK, 6);
        c_line(&layer, fcx + ux * 18, fcy + uy * 18, fcx + ux * 110, fcy + uy * 110,
               PINK, 6);
    }

    /* fixed aircraft symbol: outline square + W wings (preview style) */
    {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_opa = LV_OPA_TRANSP;
        d.border_color = lv_color_hex(YELLOW);
        d.border_width = 4;
        d.border_opa = LV_OPA_COVER;
        lv_area_t a = { (int)cx - 9, (int)cy - 9, (int)cx + 8, (int)cy + 8 };
        lv_draw_rect(&layer, &d, &a);
    }
    c_line(&layer, cx - 127, cy + 15, cx - 127, cy + 42, YELLOW, 5);
    c_line(&layer, cx - 127, cy + 42, cx - 80, cy + 42, YELLOW, 5);
    c_line(&layer, cx - 80, cy + 42, cx - 80, cy + 28, YELLOW, 5);
    c_line(&layer, cx + 127, cy + 15, cx + 127, cy + 42, YELLOW, 5);
    c_line(&layer, cx + 127, cy + 42, cx + 80, cy + 42, YELLOW, 5);
    c_line(&layer, cx + 80, cy + 42, cx + 80, cy + 28, YELLOW, 5);

    lv_canvas_finish_layer(s_att_canvas, &layer);
    lv_obj_invalidate(s_att_canvas);
}

/* ---------------- GS tape ---------------- */

static void draw_gs_tape(const pfd_view_t *v)
{
    const int W = GS_CANVAS_W, H = GS_CANVAS_H;
    const int cy = 136;                    /* readout centre, canvas coords */
    float gs = v->gs_valid ? v->gs_kt : 30.0f;   /* nominal when "--" */
    lv_layer_t layer;
    lv_canvas_init_layer(s_gs_canvas, &layer);
    c_rect(&layer, 0, 0, W - 1, H - 1, 0x000000);
    c_rrect(&layer, 5, 0, 60, H - 1, TAPE, 7);
    const float ppu = 3.2f;                /* px per knot */
    int lo = (int)floorf(gs) - 45;
    int hi = (int)ceilf(gs) + 45;
    for (int val = lo; val <= hi; val++) {
        if (val < 0) continue;
        int y = cy + (int)((gs - val) * ppu);
        if (y < -8 || y > H + 8) continue;
        if (val % 10 == 0) {
            c_line(&layer, 44, y, 58, y, TICKC, 2);
            char num[12];
            snprintf(num, sizeof(num), "%d", val);
            c_label(&layer, 2, y - 8, 38, num, &lv_font_montserrat_14,
                    TAPETXT, LV_TEXT_ALIGN_RIGHT);
        } else if (val % 5 == 0) {
            c_line(&layer, 50, y, 58, y, TICKC, 2);
        }
    }
    /* cyan pointer triangle at the readout */
    c_tri(&layer, 87, cy - 7, 100, cy, 87, cy + 7, CYAN);
    lv_canvas_finish_layer(s_gs_canvas, &layer);
    lv_obj_invalidate(s_gs_canvas);
}

/* ---------------- ALT tape + VS scale ---------------- */

static int vs_offset_px(float vs)
{
    /* piecewise scale matching the drawn marks:
     * 0 -> 0, 100 -> -35, 200 -> -70, 600 -> -105 (and mirrored) */
    float a = fabsf(vs);
    float off;
    if (a <= 100) off = a * 0.35f;
    else if (a <= 200) off = 35 + (a - 100) * 0.35f;
    else if (a <= 600) off = 70 + (a - 200) * (35.0f / 400.0f);
    else off = 105;
    return (int)(vs < 0 ? off : -off);
}

static void draw_alt_tape(const pfd_view_t *v)
{
    const int W = ALT_CANVAS_W, H = ALT_CANVAS_H;
    const int cy = 140;                    /* readout centre, canvas coords */
    lv_layer_t layer;
    lv_canvas_init_layer(s_alt_canvas, &layer);
    c_rect(&layer, 0, 0, W - 1, H - 1, 0x000000);
    c_rrect(&layer, 34, 0, 93, H - 1, TAPE, 7);
    const float ppf = 0.45f;               /* px per foot */
    int lo = (int)floorf(v->alt_ft / 20.0f) * 20 - 340;
    int hi = (int)ceilf(v->alt_ft / 20.0f) * 20 + 340;
    for (int val = lo; val <= hi; val += 20) {
        int y = cy + (int)((v->alt_ft - val) * ppf);
        if (y < -8 || y > H + 8) continue;
        if (val % 100 == 0) {
            c_line(&layer, 34, y, 48, y, TICKC, 2);
            char num[12];
            snprintf(num, sizeof(num), "%d", val);
            c_label(&layer, 51, y - 7, 42, num, &lv_font_montserrat_12,
                    TAPETXT, LV_TEXT_ALIGN_LEFT);
        } else {
            c_line(&layer, 34, y, 41, y, TICKC, 2);
        }
        /* red hatching below sea level, along the tape's left edge */
        if (val < 0 && val % 40 == 0) {
            c_line(&layer, 36, y + 4, 45, y - 3, 0xFF4040, 2);
        }
    }
    /* VS scale: ticks + labels (x100 fpm: 1, 2, 6) + green dot */
    const int marks[] = { 600, 200, 100, 0, -100, -200, -600 };
    const char *mlab[] = { "6", "2", "1", "", "1", "2", "6" };
    for (unsigned i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
        int y = cy + vs_offset_px((float)marks[i]);
        c_line(&layer, 103, y, 113, y, 0x5A6C82, 2);
        if (mlab[i][0]) {
            c_label(&layer, 116, y - 7, 30, mlab[i], &lv_font_montserrat_12,
                    GRAY, LV_TEXT_ALIGN_LEFT);
        }
    }
    int dy = cy + vs_offset_px(v->vs_fpm);
    c_rrect(&layer, 103, dy - 5, 113, dy + 5, GREEN, 5);
    lv_canvas_finish_layer(s_alt_canvas, &layer);
    lv_obj_invalidate(s_alt_canvas);
}

/* ---------------- HSI arc ---------------- */

static const char *cardinal(float hdg)
{
    int h = ((int)hdg + 360) % 360;
    if (h == 0) return "N";
    if (h == 90) return "E";
    if (h == 180) return "S";
    if (h == 270) return "W";
    return NULL;
}

static void draw_hsi(const pfd_view_t *v)
{
    const int W = HSI_CANVAS_W, H = HSI_CANVAS_H;
    const float cx = 112.0f, cy = 114.0f, R = 92.0f;  /* centre below screen */
    lv_layer_t layer;
    lv_canvas_init_layer(s_hsi_canvas, &layer);
    c_rect(&layer, 0, 0, W - 1, H - 1, 0x000000);
    {
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.color = lv_color_hex(0xFFFFFF);
        d.width = 3;
        d.start_angle = 200;
        d.end_angle = 340;
        d.center.x = (int)cx;
        d.center.y = (int)cy;
        d.radius = (uint16_t)R;
        lv_draw_arc(&layer, &d);
    }
    for (int off = -60; off <= 60; off += 5) {
        float hdg = v->heading_deg + off;
        while (hdg >= 360) hdg -= 360;
        while (hdg < 0) hdg += 360;
        float a = off * 0.01745329f;
        float sx = cx + R * sinf(a), sy = cy - R * cosf(a);
        bool major = (off % 30 == 0);
        float len = major ? 11 : 6;
        float ex = cx + (R - len) * sinf(a), ey = cy - (R - len) * cosf(a);
        c_line(&layer, ex, ey, sx, sy, 0xFFFFFF, 2);
        if (off % 10 == 0) {
            char txt[4];
            const char *card = cardinal(hdg);
            if (card) snprintf(txt, sizeof(txt), "%s", card);
            else snprintf(txt, sizeof(txt), "%02d", (int)(hdg / 10));
            int tx = (int)(cx + (R + 15) * sinf(a)) - 10;
            int ty = (int)(cy - (R + 15) * cosf(a)) - 7;
            c_label(&layer, tx, ty, 20, txt, &lv_font_montserrat_12,
                    0xFFFFFF, LV_TEXT_ALIGN_CENTER);
        }
    }
    /* heading bug (orange) */
    float boff = v->heading_bug_deg - v->heading_deg;
    while (boff > 180) boff -= 360;
    while (boff < -180) boff += 360;
    if (boff >= -62 && boff <= 62) {
        float a = boff * 0.01745329f;
        float bx = cx + (R + 5) * sinf(a), by = cy - (R + 5) * cosf(a);
        c_tri(&layer, bx - 6, by - 4, bx + 6, by - 4, bx, by + 7, ORANGE);
    }
    /* fixed lubber triangle (yellow, pointing up at the arc top) */
    c_tri(&layer, cx, 25, cx - 8, 39, cx + 8, 39, YELLOW);
    lv_canvas_finish_layer(s_hsi_canvas, &layer);
    lv_obj_invalidate(s_hsi_canvas);
}

/* ---------------- periodic updates ---------------- */

static uint32_t s_att_frames;

static void att_timer_cb(lv_timer_t *t)
{
    (void)t;
    pfd_view_t v;
    flight_data_get_view(&v);
    int64_t draw_t0 = esp_timer_get_time();
    draw_attitude(&v);
    s_perf_att_us += (uint64_t)(esp_timer_get_time() - draw_t0);
    s_att_frames++;

    /* transient attitude-zero note (~1 s after a BOOT press);
     * touch the label only when the shown state actually changes -
     * re-setting it every tick would invalidate the ADI top strip
     * at the full attitude rate for no visible effect. */
    if (s_att_zero_lbl) {
        static int shown;   /* 0 hidden, 1 "SET", 2 "ABSOLUTE" */
        int want = 0;
        if (v.att_zero_flash_until_ms > esp_timer_get_time() / 1000) {
            want = v.att_zero_flash_set ? 1 : 2;
        }
        if (want != shown) {
            shown = want;
            if (want) {
                lv_label_set_text(s_att_zero_lbl,
                                  want == 1 ? "ATT ZERO SET"
                                            : "ATT ABSOLUTE");
                lv_obj_clear_flag(s_att_zero_lbl, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_att_zero_lbl, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    static int div;
    if (++div >= 6) {   /* ~5 Hz chips */
        div = 0;
        char buf[32];
        snprintf(buf, sizeof(buf), "HDG %03d",
                 (int)lroundf(norm360f(v.heading_deg)) % 360);
        set_text_cached(s_hdg_chip, buf);
        snprintf(buf, sizeof(buf), "ALT %d", (int)lroundf(v.alt_ft));
        set_text_cached(s_alt_chip, buf);
    }
}

static void tape_timer_cb(lv_timer_t *t)
{
    (void)t;
    pfd_view_t v;
    flight_data_get_view(&v);
    int64_t draw_t0 = esp_timer_get_time();
    draw_gs_tape(&v);
    draw_alt_tape(&v);
    draw_hsi(&v);
    s_perf_tapes_us += (uint64_t)(esp_timer_get_time() - draw_t0);

    char buf[40];
    if (v.gs_valid) snprintf(buf, sizeof(buf), "%03d", (int)lroundf(v.gs_kt));
    else snprintf(buf, sizeof(buf), "--");
    set_text_cached(s_gs_box_lbl, buf);
    snprintf(buf, sizeof(buf), "%d", (int)lroundf(v.alt_ft));
    set_text_cached(s_alt_box_lbl, buf);
    snprintf(buf, sizeof(buf), "%03d",
             (int)lroundf(norm360f(v.heading_deg)) % 360);
    set_text_cached(s_hdg_num_lbl, buf);

    /* The readout between the HDG -/+ buttons is the bug value itself,
     * always shown as a compass heading 0..360 (fix1 showed the signed
     * bug-minus-heading offset, e.g. "HDG -134.7"). */
    snprintf(buf, sizeof(buf), "HDG %03.0f", norm360f(v.heading_bug_deg));
    set_text_cached(s_hdg_val_lbl, buf);
    snprintf(buf, sizeof(buf), "QNH %.1f", v.qnh_hpa);
    set_text_cached(s_qnh_val_lbl, buf);

    static int gpsalt_state = -1;   /* colour follows validity only */
    if (v.gps_alt_valid) {
        snprintf(buf, sizeof(buf), "%d M", (int)lroundf(v.gps_alt_m));
        set_text_cached(s_gpsalt_lbl, buf);
        if (gpsalt_state != 1) {
            gpsalt_state = 1;
            lv_obj_set_style_text_color(s_gpsalt_lbl, lv_color_hex(GREEN), 0);
        }
    } else {
        set_text_cached(s_gpsalt_lbl, "-- M");
        if (gpsalt_state != 0) {
            gpsalt_state = 0;
            lv_obj_set_style_text_color(s_gpsalt_lbl, lv_color_hex(GRAY), 0);
        }
    }
    if (v.gs_valid) {
        snprintf(buf, sizeof(buf), "M %.0f", v.gs_kt * 0.514444f);
        set_text_cached(s_ms_lbl, buf);
        snprintf(buf, sizeof(buf), "%.0f KM/H", v.gs_kt * 1.852f);
        set_text_cached(s_kmh_lbl, buf);
    } else {
        set_text_cached(s_ms_lbl, "M --");
        set_text_cached(s_kmh_lbl, "-- KM/H");
    }
}

static void label_timer_cb(lv_timer_t *t)
{
    (void)t;
    pfd_view_t v;
    flight_data_get_view(&v);
    char buf[48];
    static const char *MON[] = { "JAN","FEB","MAR","APR","MAY","JUN",
                                 "JUL","AUG","SEP","OCT","NOV","DEC" };
    if (v.time_valid) {
        snprintf(buf, sizeof(buf), "%02d %s %04d", v.day,
                 MON[(v.mon >= 1 && v.mon <= 12) ? v.mon - 1 : 0], v.year);
        set_text_cached(s_date_lbl, buf);
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", v.hh, v.mm, v.ss);
        set_text_cached(s_time_lbl, buf);
        set_text_cached(s_time_src_lbl, v.time_from_gps ? "GPS" : "RTC");
    }
    if (v.gps_time_valid) {
        snprintf(buf, sizeof(buf), "UTC %02d:%02d:%02d",
                 v.gps_hh, v.gps_mm, v.gps_ss);
    } else {
        snprintf(buf, sizeof(buf), "UTC --:--:--");
    }
    set_text_cached(s_utc_lbl, buf);

    static int gps_state_class = -1;   /* colour follows the class only */
    int gps_class = !v.gps_alive ? 0 : (v.gps_fix_quality >= 1 ? 1 : 2);
    if (!v.gps_alive) {
        set_text_cached(s_gps_lbl, "NO GPS");
    } else if (v.gps_fix_quality >= 1) {
        snprintf(buf, sizeof(buf), "GPS FIX %02d SAT", v.gps_sats);
        set_text_cached(s_gps_lbl, buf);
    } else {
        snprintf(buf, sizeof(buf), "NO FIX %02d SAT", v.gps_sats);
        set_text_cached(s_gps_lbl, buf);
    }
    if (gps_class != gps_state_class) {
        gps_state_class = gps_class;
        lv_obj_set_style_text_color(s_gps_lbl,
            lv_color_hex(gps_class == 0 ? 0xFF6060 :
                         gps_class == 1 ? GREEN : ORANGE), 0);
    }

    /* Mode flag + ALT SRC box both report the ALTITUDE source
     * (fix10): DEMO appears only when the demo generator is really
     * feeding the altitude tape. */
    static int shown_src = -1;
    if (v.alt_source != shown_src) {
        shown_src = v.alt_source;
        if (v.alt_source == 2) {
            lv_label_set_text(s_mode_lbl, "ESPNOW");
            lv_obj_set_style_text_color(s_mode_lbl, lv_color_hex(GREEN), 0);
            lv_label_set_text(s_altsrc_lbl, "ALT SRC: BARO");
        } else if (v.alt_source == 1) {
            lv_label_set_text(s_mode_lbl, "GPS");
            lv_obj_set_style_text_color(s_mode_lbl, lv_color_hex(GREEN), 0);
            lv_label_set_text(s_altsrc_lbl, "ALT SRC: GPS");
        } else {
            lv_label_set_text(s_mode_lbl, "DEMO");
            lv_obj_set_style_text_color(s_mode_lbl, lv_color_hex(ORANGE), 0);
            lv_label_set_text(s_altsrc_lbl, "ALT SRC: DEMO");
        }
    }
    snprintf(buf, sizeof(buf), "%.2f inHg", v.qnh_hpa * 0.02953f);
    set_text_cached(s_baro_lbl, buf);
    snprintf(buf, sizeof(buf), "VS %+d", (int)lroundf(v.vs_fpm));
    set_text_cached(s_vs_lbl, buf);
    snprintf(buf, sizeof(buf), "%d", (int)lroundf(v.alt_ft));
    set_text_cached(s_bigalt_lbl, buf);

    /* fix12: recorder / Wi-Fi status indicator.  Text goes through
     * the fix10 cache; the ~2 Hz REC blink only flips the label
     * colour (and only when the colour actually changes), so a
     * blinking indicator costs at most one small label redraw per
     * half second.  Priority: Wi-Fi > REC > KML > NO SD > SD RDY.
     * fix12.3: [KML...] shows while the post-stop KML conversion
     * runs - [SD RDY] means CSV *and* KML are both finished. */
    {
        static int sd_tick;
        static uint32_t sd_color = 0xFFFFFFFF;
        sd_tick++;
        recorder_status_t rs;
        recorder_get_status(&rs);
        const char *txt;
        uint32_t color;
        if (webmgr_active()) {
            txt = "WIFI: 192.168.4.1";
            color = 0x69F0AE;                       /* green */
        } else if (rs.recording) {
            txt = "[* REC]";
            color = (sd_tick / 2) % 2 ? 0xFFFFFF : 0xFF4040;
        } else if (rs.converting) {
            txt = "[KML...]";
            color = 0xFFCA28;                       /* amber */
        } else if (!rs.sd_mounted) {
            txt = "[NO SD]";
            bool flash = rs.nosd_flash_until_ms >
                         esp_timer_get_time() / 1000;
            color = (flash && (sd_tick / 2) % 2) ? 0xFFFFFF : 0xFFA726;
        } else {
            txt = "[SD RDY]";
            color = 0x90A4AE;
        }
        set_text_cached(s_sd_lbl, txt);
        if (color != sd_color) {
            sd_color = color;
            lv_obj_set_style_text_color(s_sd_lbl, lv_color_hex(color), 0);
        }
    }

    /* fix13: battery icon fill + percentage, right of the date.
     * battery_get() serves the 1 Hz sampler's cached value; touch
     * the objects only when the displayed SOC changes (or when the
     * first sample arrives), so a steady battery costs nothing. */
    {
        static int batt_shown = -2;   /* -2 nothing yet, -1 no sample */
        float bv;
        int soc;
        if (battery_get(&bv, &soc)) {
            if (soc != batt_shown) {
                batt_shown = soc;
                uint32_t c = soc > 50 ? GREEN :
                             soc > 20 ? ORANGE : 0xFF4040;
                lv_obj_set_width(s_batt_fill, 26 * soc / 100);
                lv_obj_set_style_bg_color(s_batt_fill,
                                          lv_color_hex(c), 0);
                snprintf(buf, sizeof(buf), "%d%%", soc);
                set_text_cached(s_batt_pct_lbl, buf);
                lv_obj_set_style_text_color(s_batt_pct_lbl,
                                            lv_color_hex(c), 0);
            }
        } else if (batt_shown != -1) {
            batt_shown = -1;
            lv_obj_set_width(s_batt_fill, 0);
            set_text_cached(s_batt_pct_lbl, "--%");
            lv_obj_set_style_text_color(s_batt_pct_lbl,
                                        lv_color_hex(GRAY), 0);
        }
    }

    /* Perf publish, ~1 Hz: FPS + per-frame canvas draw averages over
     * the window since the last publish (real elapsed time, so the
     * numbers stay honest when the handler is loaded). The on-screen
     * FPS is this same published value. */
    static uint32_t last_frames;
    static int64_t window_t0_us;
    static int tick;
    if (++tick >= 4) {
        tick = 0;
        int64_t now_us = esp_timer_get_time();
        if (window_t0_us == 0) {
            window_t0_us = now_us;
            last_frames = s_att_frames;
            s_perf_att_us = 0;
            s_perf_tapes_us = 0;
        } else {
            float win_s = (now_us - window_t0_us) / 1000000.0f;
            uint32_t frames = s_att_frames - last_frames;
            if (win_s > 0.3f && frames > 0) {
                s_perf_fps = frames / win_s;
                s_perf_att_ms = (float)(s_perf_att_us / 1000.0) / frames;
                s_perf_tapes_ms = (float)(s_perf_tapes_us / 1000.0) / frames;
            }
            window_t0_us = now_us;
            last_frames = s_att_frames;
            s_perf_att_us = 0;
            s_perf_tapes_us = 0;
        }
        snprintf(buf, sizeof(buf), "%u FPS", (unsigned)(s_perf_fps + 0.5f));
        set_text_cached(s_fps_lbl, buf);
    }
}

/* ---------------- controls ---------------- */

static void hdg_btn_cb(lv_event_t *e)
{
    float step = (intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) flight_data_adjust_heading_bug(step);
    else if (code == LV_EVENT_LONG_PRESSED) flight_data_adjust_heading_bug(step * 10);
}

static void qnh_btn_cb(lv_event_t *e)
{
    float step = (intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CLICKED) flight_data_adjust_qnh(step);
    else if (code == LV_EVENT_LONG_PRESSED) flight_data_adjust_qnh(step * 5);
}

static lv_obj_t *make_small_button(lv_obj_t *parent, int x, int y,
                                   const char *text, lv_event_cb_t cb,
                                   intptr_t step)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, 26, 26);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(CYAN), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_radius(b, 4, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(CYAN), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)step);
    lv_obj_add_event_cb(b, cb, LV_EVENT_LONG_PRESSED, (void *)step);
    return b;
}

static lv_obj_t *make_box(lv_obj_t *parent, int x, int y, int w, int h,
                          const lv_font_t *font)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, w, h);
    lv_obj_set_style_bg_color(box, lv_color_hex(DARK), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_radius(box, 2, 0);
    lv_obj_set_scrollable(box, false);
    lv_obj_set_clickable(box, false);
    lv_obj_t *l = lv_label_create(box);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(GREEN), 0);
    lv_label_set_text(l, "--");
    lv_obj_center(l);
    return l;
}

static lv_obj_t *make_chip(lv_obj_t *parent, int x, int y, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, 75, 23);
    lv_obj_set_style_bg_color(l, lv_color_hex(0x0A1428), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(CYAN), 0);
    lv_obj_set_style_pad_left(l, 6, 0);
    lv_obj_set_style_pad_top(l, 4, 0);
    lv_label_set_text(l, text);
    lv_obj_set_clickable(l, false);
    return l;
}

/* ---------------- init ---------------- */

void pfd_ui_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_scrollable(scr, false);

    /* ---- top bar ---- */
    s_date_lbl = make_label(scr, 16, 10, 170, &lv_font_montserrat_16, PURPLE,
                            LV_TEXT_ALIGN_LEFT, "-- --- ----");
    s_mode_lbl = make_label(scr, 16, 32, 90, &lv_font_montserrat_12, ORANGE,
                            LV_TEXT_ALIGN_LEFT, "DEMO");
    /* fix12: recorder / Wi-Fi status on the same line below the
     * date, right of the mode flag (Rick, 2026-11-26: the indicator
     * is unified at the top-left below the date). */
    s_sd_lbl = make_label(scr, 112, 32, 120, &lv_font_montserrat_12,
                          0x90A4AE, LV_TEXT_ALIGN_LEFT, "[SD RDY]");
    /* fix13: battery icon + percentage in the blank space right of
     * the date (Rick, 2026-11-29).  The date text ends around
     * x=125 and the first separator sits at x=234, so the group
     * lives at x=134..228 on the date row: outline 30x14, a fill
     * bar inside whose width tracks SOC, the cap nub, then the %
     * label.  Fill and text colours follow the level (green > 50,
     * orange 21..50, red <= 20); label_timer_cb refreshes them
     * only when the SOC value actually changes. */
    {
        lv_obj_t *batt = lv_obj_create(scr);
        lv_obj_set_pos(batt, 134, 12);
        lv_obj_set_size(batt, 30, 14);
        lv_obj_set_style_bg_opa(batt, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(batt, lv_color_hex(0xCFD6DD), 0);
        lv_obj_set_style_border_width(batt, 1, 0);
        lv_obj_set_style_radius(batt, 2, 0);
        lv_obj_set_style_pad_all(batt, 0, 0);
        lv_obj_set_scrollable(batt, false);
        lv_obj_set_clickable(batt, false);
        s_batt_fill = lv_obj_create(scr);
        lv_obj_set_pos(s_batt_fill, 136, 14);
        lv_obj_set_size(s_batt_fill, 0, 10);
        lv_obj_set_style_bg_color(s_batt_fill, lv_color_hex(GREEN), 0);
        lv_obj_set_style_bg_opa(s_batt_fill, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_batt_fill, 0, 0);
        lv_obj_set_style_radius(s_batt_fill, 1, 0);
        lv_obj_set_style_pad_all(s_batt_fill, 0, 0);
        lv_obj_set_scrollable(s_batt_fill, false);
        lv_obj_set_clickable(s_batt_fill, false);
        lv_obj_t *cap = lv_obj_create(scr);
        lv_obj_set_pos(cap, 165, 15);
        lv_obj_set_size(cap, 3, 8);
        lv_obj_set_style_bg_color(cap, lv_color_hex(0xCFD6DD), 0);
        lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(cap, 0, 0);
        lv_obj_set_style_radius(cap, 1, 0);
        lv_obj_set_style_pad_all(cap, 0, 0);
        lv_obj_set_scrollable(cap, false);
        lv_obj_set_clickable(cap, false);
    }
    s_batt_pct_lbl = make_label(scr, 172, 10, 58, &lv_font_montserrat_16,
                                GRAY, LV_TEXT_ALIGN_LEFT, "--%");
    const int seps[] = { 234, 350, 464 };
    for (unsigned i = 0; i < 3; i++) {
        lv_obj_t *sep = lv_obj_create(scr);
        lv_obj_set_pos(sep, seps[i], 7);
        lv_obj_set_size(sep, 3, 42);
        lv_obj_set_style_bg_color(sep, lv_color_hex(SEPGREEN), 0);
        lv_obj_set_style_border_width(sep, 0, 0);
        lv_obj_set_scrollable(sep, false);
    lv_obj_set_clickable(sep, false);
    }
    s_time_lbl = make_label(scr, 239, 7, 106, &lv_font_montserrat_16, GREEN,
                            LV_TEXT_ALIGN_CENTER, "--:--:--");
    s_time_src_lbl = make_label(scr, 239, 30, 106, &lv_font_montserrat_12, CYAN,
                                LV_TEXT_ALIGN_CENTER, "RTC");
    s_gps_lbl = make_label(scr, 353, 8, 108, &lv_font_montserrat_14, ORANGE,
                           LV_TEXT_ALIGN_CENTER, "NO GPS");
    s_utc_lbl = make_label(scr, 353, 30, 108, &lv_font_montserrat_12, 0xCFD6DD,
                           LV_TEXT_ALIGN_CENTER, "UTC --:--:--");
    s_baro_lbl = make_label(scr, 470, 7, 128, &lv_font_montserrat_16, GREEN,
                            LV_TEXT_ALIGN_RIGHT, "--.-- inHg");
    s_vs_lbl = make_label(scr, 470, 29, 128, &lv_font_montserrat_12, WHITE,
                          LV_TEXT_ALIGN_RIGHT, "VS +0");
    s_bigalt_lbl = make_label(scr, 470, 48, 76, &lv_font_montserrat_28, CYAN,
                              LV_TEXT_ALIGN_RIGHT, "---");
    s_fps_lbl = make_label(scr, 2, 434, 60, &lv_font_montserrat_12, GRAY,
                           LV_TEXT_ALIGN_LEFT, "");

    /* ---- GS tape ---- */
    make_label(scr, 28, 68, 70, &lv_font_montserrat_14, 0xCFD6DD,
               LV_TEXT_ALIGN_LEFT, "G SPEED");
    make_label(scr, 96, 68, 30, &lv_font_montserrat_14, CYAN,
               LV_TEXT_ALIGN_LEFT, "KT");
    s_gs_canvas = make_canvas(scr, GS_CANVAS_X, GS_CANVAS_Y,
                              GS_CANVAS_W, GS_CANVAS_H);
    s_gs_box_lbl = make_box(scr, 26, 214, 79, 33, &lv_font_montserrat_20);
    s_ms_lbl = make_label(scr, 31, 358, 90, &lv_font_montserrat_12, GREEN,
                          LV_TEXT_ALIGN_LEFT, "M --");
    s_kmh_lbl = make_label(scr, 31, 375, 90, &lv_font_montserrat_12, GRAY,
                           LV_TEXT_ALIGN_LEFT, "-- KM/H");

    /* ---- ADI ---- */
    s_att_canvas = make_canvas(scr, ATT_X, ATT_Y, ATT_W, ATT_H);
    lv_obj_set_style_radius(s_att_canvas, 21, 0);
    lv_obj_set_style_clip_corner(s_att_canvas, true, 0);
    lv_obj_set_style_border_color(s_att_canvas, lv_color_hex(0x2A3444), 0);
    lv_obj_set_style_border_width(s_att_canvas, 2, 0);
    s_hdg_chip = make_chip(scr, ATT_X + 11, ATT_Y + 21, "HDG ---");
    s_alt_chip = make_chip(scr, 378, ATT_Y + 21, "ALT ----");

    /* attitude-zero flash note: hidden except for ~1 s after BOOT set/clear */
    s_att_zero_lbl = lv_label_create(scr);
    lv_obj_set_pos(s_att_zero_lbl, ATT_X, ATT_Y + 5);
    lv_obj_set_width(s_att_zero_lbl, ATT_W);
    lv_obj_set_style_text_font(s_att_zero_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_align(s_att_zero_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_att_zero_lbl, lv_color_hex(YELLOW), 0);
    lv_obj_set_style_bg_color(s_att_zero_lbl, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_att_zero_lbl, LV_OPA_70, 0);
    lv_obj_set_style_pad_all(s_att_zero_lbl, 3, 0);
    lv_label_set_text(s_att_zero_lbl, "");
    lv_obj_add_flag(s_att_zero_lbl, LV_OBJ_FLAG_HIDDEN);

    /* ---- ALT tape + VS ---- */
    s_alt_canvas = make_canvas(scr, ALT_CANVAS_X, ALT_CANVAS_Y,
                               ALT_CANVAS_W, ALT_CANVAS_H);
    s_alt_box_lbl = make_box(scr, 464, 212, 88, 36, &lv_font_montserrat_24);

    /* ---- HSI ---- */
    s_hsi_canvas = make_canvas(scr, HSI_CANVAS_X, HSI_CANVAS_Y,
                               HSI_CANVAS_W, HSI_CANVAS_H);
    {
        lv_obj_t *box = lv_obj_create(scr);
        lv_obj_set_pos(box, 246, 394);
        lv_obj_set_size(box, 93, 38);
        lv_obj_set_style_bg_color(box, lv_color_hex(DARK), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_radius(box, 2, 0);
        /* LVGL's default theme gives every plain lv_obj its "card" style,
         * which includes 16 px padding on all sides (PAD_DEF at DPI 130,
         * DISP_MEDIUM). Child positions are relative to the content area
         * (border + padding), so without this the labels below would sit
         * 16 px lower than intended and the 27 px-tall heading label would
         * fall mostly below this 38 px box and be clipped to its top
         * sliver (the fix1..fix7 "heading digits cut in half" bug).
         * Zero the padding: content area = interior, 89x34 px. */
        lv_obj_set_style_pad_all(box, 0, 0);
        lv_obj_set_scrollable(box, false);
    lv_obj_set_clickable(box, false);
        s_hdg_num_lbl = lv_label_create(box);
        lv_obj_set_pos(s_hdg_num_lbl, 8, 4);
        lv_obj_set_style_text_font(s_hdg_num_lbl, &lv_font_montserrat_24, 0);
        lv_obj_set_style_text_color(s_hdg_num_lbl, lv_color_hex(GREEN), 0);
        lv_label_set_text(s_hdg_num_lbl, "---");
        lv_obj_t *mag = lv_label_create(box);
        lv_obj_set_pos(mag, 59, 12);
        lv_obj_set_style_text_font(mag, &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(mag, lv_color_hex(WHITE), 0);
        lv_label_set_text(mag, "MAG");
    }

    /* ---- bottom-left: HDG bug controls ---- */
    make_small_button(scr, 26, 403, "-", hdg_btn_cb, -1);
    s_hdg_val_lbl = make_label(scr, 54, 408, 92, &lv_font_montserrat_14, WHITE,
                               LV_TEXT_ALIGN_CENTER, "HDG +0.0");
    make_small_button(scr, 150, 403, "+", hdg_btn_cb, 1);

    /* ---- bottom-right: GPS alt, QNH controls, ALT SRC ---- */
    s_gpsalt_lbl = make_label(scr, 318, 346, 82, &lv_font_montserrat_14, GREEN,
                              LV_TEXT_ALIGN_RIGHT, "-- M");
    make_small_button(scr, 403, 371, "-", qnh_btn_cb, -1);
    s_qnh_val_lbl = make_label(scr, 431, 376, 110, &lv_font_montserrat_14, WHITE,
                               LV_TEXT_ALIGN_CENTER, "QNH 1013.3");
    make_small_button(scr, 543, 371, "+", qnh_btn_cb, 1);
    {
        lv_obj_t *box = lv_obj_create(scr);
        lv_obj_set_pos(box, 403, 406);
        lv_obj_set_size(box, 166, 27);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(box, lv_color_hex(CYAN), 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_radius(box, 3, 0);
        lv_obj_set_scrollable(box, false);
    lv_obj_set_clickable(box, false);
        s_altsrc_lbl = lv_label_create(box);
        lv_obj_set_style_text_font(s_altsrc_lbl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(s_altsrc_lbl, lv_color_hex(CYAN), 0);
        lv_label_set_text(s_altsrc_lbl, "ALT SRC: DEMO");
        lv_obj_center(s_altsrc_lbl);
    }

    lv_timer_create(att_timer_cb, 33, NULL);
    lv_timer_create(tape_timer_cb, 120, NULL);
    lv_timer_create(label_timer_cb, 250, NULL);
}
