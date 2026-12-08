#include "kml.h"
#include "kml_clean.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef KML_HOST_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
static SemaphoreHandle_t s_kml_gate;
#endif

/* ---------------- single-conversion gate ---------------- */

bool kml_job_begin(void)
{
#ifdef KML_HOST_TEST
    static bool busy;
    if (busy) return false;
    busy = true;
    return true;
#else
    if (!s_kml_gate) s_kml_gate = xSemaphoreCreateMutex();
    return xSemaphoreTake(s_kml_gate, 0) == pdTRUE;
#endif
}

void kml_job_end(void)
{
#ifdef KML_HOST_TEST
    /* host test is single-threaded; nothing to release */
#else
    if (s_kml_gate) xSemaphoreGive(s_kml_gate);
#endif
}

bool kml_job_busy(void)
{
#ifdef KML_HOST_TEST
    return false;
#else
    if (!s_kml_gate) return false;
    if (xSemaphoreTake(s_kml_gate, 0) == pdTRUE) {
        xSemaphoreGive(s_kml_gate);
        return false;
    }
    return true;
#endif
}

/* ---------------- path helper ---------------- */

void kml_path_for(const char *dir, const char *csv_name,
                  char *out, unsigned out_sz)
{
    /* copy the base name, swapping a trailing .csv for .kml */
    char base[96];
    snprintf(base, sizeof(base), "%s", csv_name);
    char *dot = strrchr(base, '.');
    if (dot && (strcmp(dot, ".csv") == 0 || strcmp(dot, ".CSV") == 0)) {
        *dot = 0;
    }
    snprintf(out, out_sz, "%s/%s.kml", dir, base);
}

/* ---------------- converter ---------------- */

/* CSV column indices (manual ch.6):
 * 0 Millis, 1 Date, 2 Time, 3 Fix, 4 Sats, 5 HDOP, 6 Lat, 7 Lon,
 * 8 Alt_m, 9 Speed_kmh, 10 Course, 11 Roll, 12 Pitch, 13 Heading,
 * 14 AccX, 15 AccY, 16 AccZ, 17 GLoad, 18 Bat_V */
enum {
    COL_DATE = 1, COL_TIME = 2, COL_FIX = 3,
    COL_LAT = 6, COL_LON = 7, COL_ALT = 8, COL_SPD = 9,
    COL_N = 19
};

/* Recorder row rate: REC_PERIOD_MS = 100 in recorder.c. */
#define KML_SAMPLE_HZ 10.0
/* Unique-fix cap for the cleaning path (~18 h at a 1 Hz GPS).
 * Beyond it the legacy streaming conversion takes over. */
#define KML_MAX_UNIQUE 65536

static int split_csv(char *line, char **f, int maxf)
{
    int n = 0;
    f[n++] = line;
    for (char *p = line; *p && n < maxf; p++) {
        if (*p == ',') {
            *p = 0;
            f[n++] = p + 1;
        }
    }
    return n;
}

static void doc_name_for(const char *csv_path, char *docname, size_t sz)
{
    const char *base = strrchr(csv_path, '/');
    base = base ? base + 1 : csv_path;
    snprintf(docname, sz, "%s", base);
    char *dot = strrchr(docname, '.');
    if (dot) *dot = 0;
}

static void write_styles(FILE *out, const char *docname, bool cleaned)
{
    fprintf(out,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<kml xmlns=\"http://www.opengis.net/kml/2.2\">\n"
        "<Document>\n"
        "<name>%s</name>\n"
        "<Style id=\"trackStyle\">\n"
        "<LineStyle><color>%s</color><width>3</width></LineStyle>\n"
        "<PolyStyle><color>%s</color><fill>1</fill>"
        "<outline>0</outline></PolyStyle>\n"
        "</Style>\n"
        "<Style id=\"takeoffStyle\">\n"
        "<IconStyle><color>ff00ff00</color><scale>1.1</scale>"
        "<Icon><href>http://maps.google.com/mapfiles/kml/pushpin/"
        "grn-pushpin.png</href></Icon></IconStyle>\n"
        "</Style>\n"
        "<Style id=\"touchdownStyle\">\n"
        "<IconStyle><color>ff0000ff</color><scale>1.1</scale>"
        "<Icon><href>http://maps.google.com/mapfiles/kml/pushpin/"
        "red-pushpin.png</href></Icon></IconStyle>\n"
        "</Style>\n",
        docname,
        cleaned ? "ff00cc44" : "ff00bfff",   /* green : amber */
        cleaned ? "7300cc44" : "5900bfff");
}

static void write_placemarks(FILE *out, const kml_stats_t *st,
                             int recorded_points, int cleaned_points)
{
    fprintf(out,
        "<Placemark>\n<name>Takeoff / Start</name>\n"
        "<styleUrl>#takeoffStyle</styleUrl>\n"
        "<description>Takeoff: %s %s UTC\nAltitude: %.0f m</description>\n"
        "<Point>\n<altitudeMode>absolute</altitudeMode>\n"
        "<coordinates>%.6f,%.6f,%.1f</coordinates>\n</Point>\n"
        "</Placemark>\n",
        st->start_date, st->start_time, (double)st->start_alt_m,
        (double)st->start_lon, (double)st->start_lat,
        (double)st->start_alt_m);
    if (cleaned_points >= 0) {
        fprintf(out,
            "<Placemark>\n<name>Touchdown / End</name>\n"
            "<styleUrl>#touchdownStyle</styleUrl>\n"
            "<description>Touchdown: %s %s UTC\n"
            "Max altitude: %.0f m\nMax ground speed: %.0f km/h\n"
            "Recorded points: %d\nTrack points (cleaned): %d</description>\n"
            "<Point>\n<altitudeMode>absolute</altitudeMode>\n"
            "<coordinates>%.6f,%.6f,%.1f</coordinates>\n</Point>\n"
            "</Placemark>\n",
            st->end_date, st->end_time, (double)st->max_alt_m,
            (double)st->max_speed_kmh, recorded_points, cleaned_points,
            (double)st->end_lon, (double)st->end_lat,
            (double)st->end_alt_m);
    } else {
        fprintf(out,
            "<Placemark>\n<name>Touchdown / End</name>\n"
            "<styleUrl>#touchdownStyle</styleUrl>\n"
            "<description>Touchdown: %s %s UTC\n"
            "Max altitude: %.0f m\nMax ground speed: %.0f km/h\n"
            "Recorded points: %d</description>\n"
            "<Point>\n<altitudeMode>absolute</altitudeMode>\n"
            "<coordinates>%.6f,%.6f,%.1f</coordinates>\n</Point>\n"
            "</Placemark>\n",
            st->end_date, st->end_time, (double)st->max_alt_m,
            (double)st->max_speed_kmh, recorded_points,
            (double)st->end_lon, (double)st->end_lat,
            (double)st->end_alt_m);
    }
}

/* The pre-fix14 streaming converter, kept verbatim as the
 * fallback: used whenever the cleaning path cannot run. */
static int kml_convert_legacy(const char *csv_path, const char *kml_path,
                              kml_stats_t *stats)
{
    kml_stats_t st;
    memset(&st, 0, sizeof(st));

    FILE *in = fopen(csv_path, "r");
    if (!in) return -1;
    FILE *out = fopen(kml_path, "w");
    if (!out) {
        fclose(in);
        return -2;
    }
    setvbuf(out, NULL, _IOFBF, 8192);

    char docname[96];
    doc_name_for(csv_path, docname, sizeof(docname));
    write_styles(out, docname, false);

    /* ---- pass over the CSV: stream the track, gather stats ---- */
    fprintf(out,
        "<Placemark>\n<name>Flight Track</name>\n"
        "<styleUrl>#trackStyle</styleUrl>\n"
        "<LineString>\n<extrude>1</extrude>\n<tessellate>1</tessellate>\n"
        "<altitudeMode>absolute</altitudeMode>\n<coordinates>\n");

    char line[1024];
    bool header = true;
    while (fgets(line, sizeof(line), in)) {
        if (header) {           /* first line is the column header */
            header = false;
            continue;
        }
        /* strip trailing CR/LF */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = 0;
        }
        if (len == 0) continue;
        st.total_points++;

        char tmp[1024];
        snprintf(tmp, sizeof(tmp), "%s", line);
        char *f[COL_N + 2];
        int n = split_csv(tmp, f, COL_N + 2);
        if (n < 10) continue;
        int fix = atoi(f[COL_FIX]);
        double lat = strtod(f[COL_LAT], NULL);
        double lon = strtod(f[COL_LON], NULL);
        float alt = (float)strtod(f[COL_ALT], NULL);
        float spd = (float)strtod(f[COL_SPD], NULL);
        if (fix < 2 || (lat == 0.0 && lon == 0.0)) continue;

        fprintf(out, "%.6f,%.6f,%.1f\n", lon, lat, (double)alt);
        if (st.track_points == 0) {
            snprintf(st.start_date, sizeof(st.start_date), "%s", f[COL_DATE]);
            snprintf(st.start_time, sizeof(st.start_time), "%s", f[COL_TIME]);
            st.start_lat = (float)lat;
            st.start_lon = (float)lon;
            st.start_alt_m = alt;
        }
        snprintf(st.end_date, sizeof(st.end_date), "%s", f[COL_DATE]);
        snprintf(st.end_time, sizeof(st.end_time), "%s", f[COL_TIME]);
        st.end_lat = (float)lat;
        st.end_lon = (float)lon;
        st.end_alt_m = alt;
        if (st.track_points == 0 || alt > st.max_alt_m) st.max_alt_m = alt;
        if (spd > st.max_speed_kmh) st.max_speed_kmh = spd;
        st.track_points++;
    }
    fprintf(out, "</coordinates>\n</LineString>\n</Placemark>\n");

    /* ---- takeoff / touchdown placemarks (stats now complete) ---- */
    if (st.track_points > 0) {
        write_placemarks(out, &st, st.total_points, -1);
    }

    fprintf(out, "</Document>\n</kml>\n");
    fclose(in);
    int rc = fclose(out);       /* flush errors surface here */
    if (stats) *stats = st;
    return rc == 0 ? 0 : -2;
}

int kml_convert(const char *csv_path, const char *kml_path,
                kml_stats_t *stats)
{
    kml_stats_t st;
    memset(&st, 0, sizeof(st));

    FILE *in = fopen(csv_path, "r");
    if (!in) return -1;

    /* ---- pass 1: gather stats (exactly the legacy rules) and
     * dedupe the track rows into frozen-run form for cleaning.
     * Nothing is written yet; on any problem below we close and
     * hand the whole job to the legacy converter. */
    kc_point_t *pts = NULL;
    uint32_t *runs = NULL;
    int m = 0, cap = 0;
    bool fallback = false;
    double last_lat = 0, last_lon = 0, last_alt = 0;

    char line[1024];
    bool header = true;
    while (fgets(line, sizeof(line), in)) {
        if (header) {
            header = false;
            continue;
        }
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = 0;
        }
        if (len == 0) continue;
        st.total_points++;

        char tmp[1024];
        snprintf(tmp, sizeof(tmp), "%s", line);
        char *f[COL_N + 2];
        int n = split_csv(tmp, f, COL_N + 2);
        if (n < 10) continue;
        int fix = atoi(f[COL_FIX]);
        double lat = strtod(f[COL_LAT], NULL);
        double lon = strtod(f[COL_LON], NULL);
        float alt = (float)strtod(f[COL_ALT], NULL);
        float spd = (float)strtod(f[COL_SPD], NULL);
        if (fix < 2 || (lat == 0.0 && lon == 0.0)) continue;

        if (st.track_points == 0) {
            snprintf(st.start_date, sizeof(st.start_date), "%s", f[COL_DATE]);
            snprintf(st.start_time, sizeof(st.start_time), "%s", f[COL_TIME]);
            st.start_lat = (float)lat;
            st.start_lon = (float)lon;
            st.start_alt_m = alt;
        }
        snprintf(st.end_date, sizeof(st.end_date), "%s", f[COL_DATE]);
        snprintf(st.end_time, sizeof(st.end_time), "%s", f[COL_TIME]);
        st.end_lat = (float)lat;
        st.end_lon = (float)lon;
        st.end_alt_m = alt;
        if (st.track_points == 0 || alt > st.max_alt_m) st.max_alt_m = alt;
        if (spd > st.max_speed_kmh) st.max_speed_kmh = spd;
        st.track_points++;
        if (fallback) continue;

        if (m > 0 && lat == last_lat && lon == last_lon &&
            (double)alt == last_alt) {
            runs[m - 1]++;
            continue;
        }
        if (m >= KML_MAX_UNIQUE) { fallback = true; continue; }
        if (m == cap) {
            int ncap = cap ? cap * 2 : 1024;
            kc_point_t *np = realloc(pts, sizeof *np * (size_t)ncap);
            if (!np) { fallback = true; continue; }
            pts = np;
            uint32_t *nr = realloc(runs, sizeof *nr * (size_t)ncap);
            if (!nr) { fallback = true; continue; }
            runs = nr;
            cap = ncap;
        }
        pts[m].lat = lat; pts[m].lon = lon; pts[m].alt = (double)alt;
        runs[m] = 1;
        m++;
        last_lat = lat; last_lon = lon; last_alt = (double)alt;
    }
    fclose(in);

    /* ---- pass 2: clean + EKF (pure compute) ---- */
    kc_report_t rep;
    int no = -1;
    if (!fallback && m >= 1 && st.track_points >= 3)
        no = kc_clean_runs(pts, runs, m, KML_SAMPLE_HZ, &rep);
    if (no <= 0) {
        free(pts);
        free(runs);
        return kml_convert_legacy(csv_path, kml_path, stats);
    }

    /* ---- pass 3: write the cleaned track (green) ---- */
    FILE *out = fopen(kml_path, "w");
    if (!out) {
        free(pts);
        free(runs);
        return -2;
    }
    setvbuf(out, NULL, _IOFBF, 8192);

    char docname[96];
    doc_name_for(csv_path, docname, sizeof(docname));
    write_styles(out, docname, true);

    fprintf(out,
        "<Placemark>\n<name>Flight Track</name>\n"
        "<styleUrl>#trackStyle</styleUrl>\n"
        "<LineString>\n<extrude>1</extrude>\n<tessellate>1</tessellate>\n"
        "<altitudeMode>absolute</altitudeMode>\n<coordinates>\n");
    for (int i = 0; i < no; i++)
        fprintf(out, "%.6f,%.6f,%.1f\n", pts[i].lon, pts[i].lat, pts[i].alt);
    fprintf(out, "</coordinates>\n</LineString>\n</Placemark>\n");

    st.used_clean = 1;
    st.clean_jitter = rep.jitter_removed;
    st.clean_spikes = rep.spikes_removed;
    st.clean_gated = rep.gated;
    st.clean_despin = rep.despin_removed;
    st.clean_spin_before = rep.spin_before;
    st.clean_spin_after = rep.spin_after;
    st.clean_frozen_runs = rep.frozen_runs;
    st.start_lat = (float)pts[0].lat;
    st.start_lon = (float)pts[0].lon;
    st.start_alt_m = (float)pts[0].alt;
    st.end_lat = (float)pts[no - 1].lat;
    st.end_lon = (float)pts[no - 1].lon;
    st.end_alt_m = (float)pts[no - 1].alt;
    st.track_points = no;

    write_placemarks(out, &st, st.total_points, no);

    fprintf(out, "</Document>\n</kml>\n");
    free(pts);
    free(runs);
    int rc = fclose(out);
    if (stats) *stats = st;
    return rc == 0 ? 0 : -2;
}
