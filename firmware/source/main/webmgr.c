#include "webmgr.h"
#include "board_pins.h"
#include "webpage.h"
#include "espnow_rx.h"
#include "sdcard.h"
#include "recorder.h"
#include "gps.h"
#include "battery.h"
#include "kml.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "mdns.h"

static const char *TAG = "webmgr";

#define AP_SSID     "My-Flight-Data"
#define AP_PASS     "12345678"
#define MDNS_NAME   "amoled241"
#define MAX_LIST    256

static volatile bool s_active;
static httpd_handle_t s_server;
static esp_netif_t *s_ap_netif;

bool webmgr_active(void)
{
    return s_active;
}

/* ---- filename safety ------------------------------------------------
 * Only plain base names from /flight_logs may ever be addressed:
 * [A-Za-z0-9._-], no "..", no leading dot, .csv/.kml extension.
 * Every file endpoint funnels through this check, so a request can
 * never escape the log directory. */
static bool name_valid(const char *name)
{
    size_t len = strlen(name);
    if (len < 5 || len > 63) return false;
    if (name[0] == '.') return false;
    if (strstr(name, "..")) return false;
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                  c == '-';
        if (!ok) return false;
    }
    const char *ext = name + len - 4;
    return strcmp(ext, ".csv") == 0 || strcmp(ext, ".kml") == 0 ||
           strcmp(ext, ".CSV") == 0 || strcmp(ext, ".KML") == 0;
}

static bool name_listable(const char *name)
{
    /* The manager page injects names into HTML/JSON; only ever
     * list files inside the safe charset (in practice: ours). */
    for (const char *p = name; *p; p++) {
        char c = *p;
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                  c == '-';
        if (!ok) return false;
    }
    return name_valid(name);
}

/* ---- handlers ------------------------------------------------------ */

static esp_err_t h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, WEBPAGE_HTML, strlen(WEBPAGE_HTML));
}

static const char *fix_text(const gps_state_t *g)
{
    if (!g->module_alive) return "No GPS";
    int64_t now = esp_timer_get_time() / 1000;
    bool gsa_fresh = g->gsa_count > 0 && g->last_gsa_ms > 0 &&
                     now - g->last_gsa_ms <= 3000;
    if (gsa_fresh) {
        if (g->fix_type >= 3) return "3D Fix";
        if (g->fix_type == 2) return "2D Fix";
        return g->time_valid ? "Time Only" : "No Fix";
    }
    if (g->fix_quality >= 1) return "3D Fix";
    return g->time_valid ? "Time Only" : "No Fix";
}

static esp_err_t h_status(httpd_req_t *req)
{
    float bv = 0.0f;
    int soc = 0;
    battery_get(&bv, &soc);
    gps_state_t g;
    gps_get_state(&g);
    recorder_status_t rs;
    recorder_get_status(&rs);
    char buf[192];
    int n = snprintf(buf, sizeof(buf),
        "{\"bat_v\":%.2f,\"soc\":%d,\"fix\":\"%s\",\"sats\":%d,"
        "\"rec\":\"%s\",\"sd_free_mb\":%u}",
        (double)bv, soc, fix_text(&g), g.sats,
        rs.recording ? "RECORDING" : (rs.sd_mounted ? "SD RDY" : "NO SD"),
        (unsigned)sd_free_mb());
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, buf, n);
}

typedef struct {
    char name[64];
    uint32_t size;
    char date[24];
} file_ent_t;

static int ent_cmp(const void *a, const void *b)
{
    return strcmp(((const file_ent_t *)a)->name,
                  ((const file_ent_t *)b)->name);
}

static void ent_date(file_ent_t *e, const char *path)
{
    /* FLIGHT_YYYYMMDD_HHMMSS names carry the true flight time;
     * prefer it over the FAT timestamp (the board clock that
     * stamps files is not disciplined before the first GPS fix). */
    int y, mo, d, hh, mm, ss;
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    if (sscanf(b, "FLIGHT_%4d%2d%2d_%2d%2d%2d",
               &y, &mo, &d, &hh, &mm, &ss) == 6) {
        snprintf(e->date, sizeof(e->date), "%04d-%02d-%02d %02d:%02d:%02d",
                 y, mo, d, hh, mm, ss);
        return;
    }
    struct stat st;
    if (stat(path, &st) == 0) {
        struct tm tmv;
        gmtime_r(&st.st_mtime, &tmv);
        strftime(e->date, sizeof(e->date), "%Y-%m-%d %H:%M:%S", &tmv);
    } else {
        snprintf(e->date, sizeof(e->date), "-");
    }
}

static esp_err_t h_list(httpd_req_t *req)
{
    file_ent_t *ents = calloc(MAX_LIST, sizeof(file_ent_t));
    if (!ents) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                          "oom");
    int count = 0;
    DIR *dir = opendir(FLIGHT_LOG_DIR);
    if (dir) {
        struct dirent *de;
        while ((de = readdir(dir)) != NULL && count < MAX_LIST) {
            if (!name_listable(de->d_name)) continue;
            file_ent_t *e = &ents[count];
            snprintf(e->name, sizeof(e->name), "%.63s", de->d_name);
            char path[112];
            snprintf(path, sizeof(path), "%s/%s", FLIGHT_LOG_DIR, e->name);
            struct stat st;
            e->size = stat(path, &st) == 0 ? (uint32_t)st.st_size : 0;
            ent_date(e, path);
            count++;
        }
        closedir(dir);
    }
    qsort(ents, (size_t)count, sizeof(file_ent_t), ent_cmp);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_send_chunk(req, "[", 1);
    for (int i = 0; i < count; i++) {
        char item[192];
        int n = snprintf(item, sizeof(item),
                         "%s{\"name\":\"%s\",\"size\":%u,\"date\":\"%s\"}",
                         i ? "," : "", ents[i].name,
                         (unsigned)ents[i].size, ents[i].date);
        httpd_resp_send_chunk(req, item, n);
    }
    httpd_resp_send_chunk(req, "]", 1);
    httpd_resp_send_chunk(req, NULL, 0);
    free(ents);
    return ESP_OK;
}

static esp_err_t h_download(httpd_req_t *req)
{
    char query[160];
    char name[64];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "file", name, sizeof(name)) != ESP_OK ||
        !name_valid(name)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad file");
    }
    char path[112];
    snprintf(path, sizeof(path), "%s/%s", FLIGHT_LOG_DIR, name);
    FILE *f = fopen(path, "r");
    if (!f) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "not found");
    }
    /* fix12.6: answer with an explicit Content-Length and a raw,
     * un-chunked body.  The old handler streamed with bare chunked
     * transfer encoding, which browsers tolerate but download
     * managers/accelerators and cloud relays can reassemble
     * wrongly: a KML that reached a PC through a cloud relay
     * arrived with chunk framing and unrelated response bytes
     * baked into the file, and Google Earth rejected it.
     * httpd_resp_send_chunk() cannot provide Content-Length --
     * in IDF v6.0.1 it always emits "Transfer-Encoding: chunked"
     * and frames every call, ignoring any preset Content-Length
     * (see components/esp_http_server/src/httpd_txrx.c).
     * httpd_resp_send() emits Content-Length itself and sends
     * the body raw, so the file is staged in PSRAM and sent in
     * one call; the byte count is verified against the stat size
     * below.  If the file does not fit in PSRAM, fall back to
     * the old chunked loop so the download still works. */
    struct stat st;
    long fsize = (fstat(fileno(f), &st) == 0 && st.st_size >= 0)
                     ? (long)st.st_size : -1;
    httpd_resp_set_type(req, "application/octet-stream");
    char hdr[96];
    snprintf(hdr, sizeof(hdr), "attachment; filename=\"%s\"", name);
    httpd_resp_set_hdr(req, "Content-Disposition", hdr);
    if (fsize == 0) {
        fclose(f);
        esp_err_t err = httpd_resp_send(req, NULL, 0);
        ESP_LOGI(TAG, "download %s: size 0, sent 0, %s", name,
                 err == ESP_OK ? "OK" : "FAILED");
        return err;
    }
    if (fsize > 0) {
        char *big = heap_caps_malloc((size_t)fsize,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (big) {
            size_t got = fread(big, 1, (size_t)fsize, f);
            fclose(f);
            if ((long)got != fsize) {
                ESP_LOGW(TAG, "download %s: short read - stat %ld "
                              "bytes, read %u", name, fsize,
                         (unsigned)got);
            }
            /* httpd_send_all() inside httpd_resp_send() either
             * delivers all `got` bytes or returns an error, and
             * the Content-Length it emits is exactly `got`. */
            esp_err_t err = httpd_resp_send(req, big, (ssize_t)got);
            ESP_LOGI(TAG, "download %s: size %ld, sent %u, %s",
                     name, fsize, (unsigned)got,
                     err == ESP_OK ? "OK" : "FAILED");
            free(big);
            return err;
        }
        ESP_LOGW(TAG, "download %s: %ld bytes do not fit PSRAM - "
                      "chunked fallback", name, fsize);
        /* file offset is still 0; fall through to the chunked loop */
    }
    char *buf = malloc(4096);
    if (!buf) {
        fclose(f);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "oom");
    }
    size_t r;
    size_t sent = 0;
    esp_err_t err = ESP_OK;
    while ((r = fread(buf, 1, 4096, f)) > 0) {
        err = httpd_resp_send_chunk(req, buf, r);
        if (err != ESP_OK) break;      /* client went away */
        sent += r;
    }
    free(buf);
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);
    if (fsize >= 0 && (long)sent != fsize) {
        ESP_LOGW(TAG, "download %s: chunked sent %u of %ld bytes",
                 name, (unsigned)sent, fsize);
    }
    ESP_LOGI(TAG, "download %s: size %ld, sent %u (chunked), %s",
             name, fsize, (unsigned)sent,
             err == ESP_OK ? "OK" : "FAILED");
    return err;
}

/* Read a small POST body.  Returns a NUL-terminated heap buffer. */
static char *read_body(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > 4096) return NULL;
    char *buf = malloc((size_t)req->content_len + 1);
    if (!buf) return NULL;
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got,
                               (size_t)(req->content_len - got));
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        got += r;
    }
    buf[got] = 0;
    return buf;
}

/* Extract up to maxn quoted filename tokens from a JSON-ish body.
 * Every token is validated by name_valid() before use. */
static int extract_names(const char *body, char names[][64], int maxn)
{
    int count = 0;
    const char *p = body;
    while (*p && count < maxn) {
        if (*p != '"') {
            p++;
            continue;
        }
        const char *start = ++p;
        while (*p && *p != '"') p++;
        size_t len = (size_t)(p - start);
        if (len > 0 && len < 64) {
            char tok[64];
            memcpy(tok, start, len);
            tok[len] = 0;
            if (name_valid(tok)) {
                snprintf(names[count], 64, "%s", tok);
                count++;
            }
        }
        if (*p) p++;
    }
    return count;
}

static esp_err_t h_delete(httpd_req_t *req)
{
    char *body = read_body(req);
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    static char names[32][64];
    int count = extract_names(body, names, 32);
    free(body);
    int deleted = 0;
    for (int i = 0; i < count; i++) {
        char path[112];
        snprintf(path, sizeof(path), "%s/%.63s", FLIGHT_LOG_DIR, names[i]);
        if (unlink(path) == 0) {
            deleted++;
            ESP_LOGI(TAG, "deleted %s", path);
        }
    }
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "{\"deleted\":%d}", deleted);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, buf, n);
}

static void web_kml_task(void *arg)
{
    char *csv_path = (char *)arg;   /* gate already held by caller */
    char kml_path[112];
    const char *base = strrchr(csv_path, '/');
    base = base ? base + 1 : csv_path;
    kml_path_for(FLIGHT_LOG_DIR, base, kml_path, sizeof(kml_path));
    kml_stats_t st;
    int rc = kml_convert(csv_path, kml_path, &st);
    ESP_LOGI(TAG, "web To KML: %s -> rc=%d (%d track points)",
             csv_path, rc, rc == 0 ? st.track_points : 0);
    kml_job_end();
    free(csv_path);
    vTaskDelete(NULL);
}

static esp_err_t h_tokml(httpd_req_t *req)
{
    char *body = read_body(req);
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    static char names[1][64];
    int count = extract_names(body, names, 1);
    free(body);
    httpd_resp_set_type(req, "application/json");
    if (count != 1 || strlen(names[0]) < 4 ||
        strcasecmp(names[0] + strlen(names[0]) - 4, ".csv") != 0) {
        return httpd_resp_send(req,
            "{\"ok\":false,\"msg\":\"not a CSV file\"}", HTTPD_RESP_USE_STRLEN);
    }
    char csv_path[112], kml_path[112];
    snprintf(csv_path, sizeof(csv_path), "%s/%.63s",
             FLIGHT_LOG_DIR, names[0]);
    kml_path_for(FLIGHT_LOG_DIR, names[0], kml_path, sizeof(kml_path));
    struct stat st;
    if (stat(csv_path, &st) != 0) {
        return httpd_resp_send(req,
            "{\"ok\":false,\"msg\":\"file not found\"}", HTTPD_RESP_USE_STRLEN);
    }
    if (stat(kml_path, &st) == 0) {
        return httpd_resp_send(req,
            "{\"ok\":false,\"msg\":\"KML already exists\"}",
            HTTPD_RESP_USE_STRLEN);
    }
    if (!kml_job_begin()) {
        return httpd_resp_send(req,
            "{\"ok\":false,\"msg\":\"converter busy, try again shortly\"}",
            HTTPD_RESP_USE_STRLEN);
    }
    char *copy = strdup(csv_path);
    if (!copy || xTaskCreate(web_kml_task, "webkml", 6144, copy, 3,
                             NULL) != pdPASS) {
        free(copy);
        kml_job_end();
        return httpd_resp_send(req,
            "{\"ok\":false,\"msg\":\"could not start conversion\"}",
            HTTPD_RESP_USE_STRLEN);
    }
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

/* ---- AP / server lifecycle ------------------------------------------ */

static esp_err_t server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 8;
    cfg.lru_purge_enable = true;
    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) return err;
    const httpd_uri_t uris[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_root },
        { .uri = "/api/status", .method = HTTP_GET, .handler = h_status },
        { .uri = "/api/list", .method = HTTP_GET, .handler = h_list },
        { .uri = "/download", .method = HTTP_GET, .handler = h_download },
        { .uri = "/delete", .method = HTTP_POST, .handler = h_delete },
        { .uri = "/tokml", .method = HTTP_POST, .handler = h_tokml },
    };
    for (unsigned i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }
    return ESP_OK;
}

static void ap_start(void)
{
    espnow_rx_pause();

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "esp_netif_init: %s", esp_err_to_name(err));
    }
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
    }
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    wifi_config_t ap_cfg = { 0 };
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s", AP_SSID);
    ap_cfg.ap.ssid_len = strlen(AP_SSID);
    snprintf((char *)ap_cfg.ap.password, sizeof(ap_cfg.ap.password),
             "%s", AP_PASS);
    ap_cfg.ap.channel = 1;             /* same channel as the STA side */
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.max_connection = 4;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(MDNS_NAME);
        mdns_instance_name_set("Shadow Prism 241");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS init failed - use http://192.168.4.1");
    }
    err = server_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(err));
    }
    s_active = true;
    ESP_LOGI(TAG, "Wi-Fi file manager ON: AP \"%s\", "
                  "http://192.168.4.1 / http://%s.local",
             AP_SSID, MDNS_NAME);
}

static void ap_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    mdns_free();
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE));
    if (s_ap_netif) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
    espnow_rx_resume();
    s_active = false;
    ESP_LOGI(TAG, "Wi-Fi file manager OFF: back to STA + ESP-NOW");
}

void webmgr_toggle(void)
{
    /* fix12.4 diagnostics: the fix12.3 AP-start panic was an
     * internal-RAM allocation failure inside the Wi-Fi driver (its
     * 752-byte beacon buffer), so log the pool state at the moment
     * of the radio restart. */
    ESP_LOGI(TAG, "mem before radio restart: internal free %u B, "
                  "largest block %u B",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL));
    if (s_active) ap_stop();
    else ap_start();
}

esp_err_t webmgr_init(void)
{
    ESP_LOGI(TAG, "Wi-Fi file manager ready (double-click the side key "
                  "to toggle AP \"%s\")", AP_SSID);
    return ESP_OK;
}
