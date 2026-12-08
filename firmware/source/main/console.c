#include "console.h"
#include "flight_data.h"
#include "gps.h"
#include "sensors.h"
#include "pfd_ui.h"
#include "board.h"
#include "recorder.h"
#include "sdcard.h"
#include "webmgr.h"
#include "battery.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static int cmd_status(int argc, char **argv)
{
    (void)argc; (void)argv;
    pfd_view_t v;
    flight_data_get_view(&v);
    gps_state_t g;
    gps_get_state(&g);

    printf("=== Shadow Prism 241 status ===\n");
    printf("attitude: pitch %+.1f roll %+.1f heading %03.0f (bug %03.0f) src=%s\n",
           v.pitch_deg, v.roll_deg, v.heading_deg, v.heading_bug_deg,
           v.attitude_espnow ? "ESPNOW" : "IMU");
    {
        float ra[3], rg[3], ramag;
        sensors_get_raw(ra, rg, &ramag);
        printf("imu raw (chip frame): acc=(%+.2f,%+.2f,%+.2f) g |a|=%.2f  "
               "gyro=(%+.1f,%+.1f,%+.1f) dps\n",
               ra[0], ra[1], ra[2], ramag, rg[0], rg[1], rg[2]);
        {
            bool hold;
            float b[3];
            sensors_get_hold_state(&hold, b);
            printf("heading hold: %s  gyro bias (chip frame): "
                   "(%+.2f,%+.2f,%+.2f) dps\n",
                   hold ? "ACTIVE (stationary, heading frozen)" : "off",
                   b[0], b[1], b[2]);
        }
        {
            /* fix12.5: which stillness gate is blocking, if any */
            sensors_still_diag_t d;
            sensors_get_still_diag(&d);
            printf("still diag: |a|mean=%.3f asd=%.3f gsd=%.1f quiet=%d "
                   "for %lld ms\n",
                   d.amag_mean, d.acc_sd_max, d.gyro_sd_max,
                   d.quiet ? 1 : 0, (long long)d.quiet_ms);
        }
        float s0[3], h0;
        if (sensors_att_zero_info(s0, &h0)) {
            printf("att zero: ACTIVE ref_sky=(%+.2f,%+.2f,%+.2f) hdg0=%03.0f "
                   "(BOOT long press = clear)\n", s0[0], s0[1], s0[2], h0);
        } else {
            printf("att zero: none (BOOT short press = set zero at this "
                   "pose, long press = clear)\n");
        }
    }
    printf("baro: alt %.0f ft  vs %+0.0f fpm  QNH %.1f hPa (%.2f inHg) src=%s\n",
           v.alt_ft, v.vs_fpm, v.qnh_hpa, v.qnh_hpa * 0.02953f,
           v.alt_source == 2 ? "ESPNOW" :
           v.alt_source == 1 ? "GPS" : "DEMO");
    {
        pfd_perf_t pp;
        board_perf_t bp;
        pfd_ui_get_perf(&pp);
        board_get_perf(&bp);
        float refresh_ms = 0.0f;
        if (pp.fps > 0.1f) {
            refresh_ms = 1000.0f / pp.fps - pp.att_ms - pp.tapes_ms - bp.flush_ms;
            if (refresh_ms < 0.0f) refresh_ms = 0.0f;
        }
        printf("perf: fps=%.1f | canvas att=%.1f ms tapes=%.1f ms | "
               "refresh~%.1f ms | flush=%.1f ms (copy %.1f + xfer %.1f) "
               "strips=%.1f flush/s=%.1f | handler busy %.0f%%\n",
               pp.fps, pp.att_ms, pp.tapes_ms, refresh_ms, bp.flush_ms,
               bp.copy_ms, bp.xfer_ms, bp.strips, bp.flush_fps,
               bp.handler_busy);
    }
    printf("gps: alive=%d fix=%d sats=%d gs=%.1fkt course=%.0f rmc_valid=%d "
           "gga=%u rmc=%u bytes=%u baud=%d last_age=%lld ms\n",
           g.module_alive, g.fix_quality, g.sats, g.gs_kt, g.course_deg,
           g.rmc_valid, (unsigned)g.gga_count, (unsigned)g.rmc_count,
           (unsigned)g.rx_bytes, g.baud, (long long)v.gps_age_ms);
    printf("gps pos: %.5f, %.5f  gps_alt=%.0f m  utc=%02d:%02d:%02d\n",
           g.lat_deg, g.lon_deg, g.alt_m, g.utc_hh, g.utc_mm, g.utc_ss);
    printf("espnow: live=%d frames=%u\n", v.espnow_live, (unsigned)v.espnow_frames);
    printf("clock: %04d-%02d-%02d %02d:%02d:%02d src=%s  imu_ok=%d\n",
           v.year, v.mon, v.day, v.hh, v.mm, v.ss,
           v.time_from_gps ? "GPS" : "RTC", sensors_imu_ok());
    {
        recorder_status_t rs;
        recorder_get_status(&rs);
        printf("sd: mounted=%d free=%u MB total=%u MB\n",
               rs.sd_mounted, (unsigned)sd_free_mb(),
               (unsigned)sd_total_mb());
        printf("rec: %s file=%s rows=%u\n",
               rs.recording ? "RECORDING" :
               rs.converting ? "CONVERTING KML" : "idle",
               rs.file[0] ? rs.file : "-", (unsigned)rs.rows);
        printf("wifi: %s\n",
               webmgr_active() ? "AP on (SSID My-Flight-Data, "
                                 "http://192.168.4.1)" : "off");
        float bv;
        int soc;
        if (battery_get(&bv, &soc)) {
            printf("battery: %.2f V %d%%\n", (double)bv, soc);
        } else {
            printf("battery: -- (no sample yet)\n");
        }
        /* fix12.4: internal-RAM headroom - the pool the Wi-Fi AP
         * beacon buffer and task stacks draw from. */
        printf("mem: internal free %u B, largest block %u B\n",
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_largest_free_block(
                   MALLOC_CAP_INTERNAL));
    }
    return 0;
}

static int cmd_gpsdump(int argc, char **argv)
{
    (void)argc; (void)argv;
    static uint8_t buf[512];
    printf("gpsdump: capturing up to 512 raw UART bytes "
           "(parser keeps running)...\n");
    int n = gps_dump_capture(buf, (int)sizeof(buf), 12000);
    if (n < 0) {
        printf("gpsdump: another capture is already in progress\n");
        return 1;
    }
    gps_state_t g;
    gps_get_state(&g);
    printf("--- gpsdump: %d bytes @ baud %d "
           "(printable as-is, '.' = non-printable) ---\n", n, g.baud);
    bool prev_cr = false;
    for (int i = 0; i < n; i++) {
        uint8_t b = buf[i];
        if (b == '\r') { putchar('\n'); prev_cr = true; continue; }
        if (b == '\n') { if (!prev_cr) putchar('\n'); prev_cr = false; continue; }
        prev_cr = false;
        if (b >= 0x20 && b <= 0x7e) putchar((int)b);
        else putchar('.');
    }
    putchar('\n');
    printf("--- end gpsdump ---\n");
    return 0;
}

static int cmd_settime(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: settime YYYY-MM-DD HH:MM:SS\n");
        return 1;
    }
    int y, mo, d, hh, mm, ss;
    if (sscanf(argv[1], "%d-%d-%d", &y, &mo, &d) != 3 ||
        sscanf(argv[2], "%d:%d:%d", &hh, &mm, &ss) != 3) {
        printf("bad format\n");
        return 1;
    }
    rtc_set_time(y, mo, d, hh, mm, ss);
    printf("RTC set to %04d-%02d-%02d %02d:%02d:%02d\n", y, mo, d, hh, mm, ss);
    return 0;
}

static int cmd_qnh(int argc, char **argv)
{
    if (argc >= 2) flight_data_set_qnh(strtof(argv[1], NULL));
    printf("QNH = %.1f hPa (%.2f inHg)\n", flight_data_get_qnh(),
           flight_data_get_qnh() * 0.02953f);
    return 0;
}

static int cmd_hdg(int argc, char **argv)
{
    if (argc >= 2) flight_data_set_heading_bug(strtof(argv[1], NULL));
    pfd_view_t v;
    flight_data_get_view(&v);
    printf("heading bug = %03.0f\n", v.heading_bug_deg);
    return 0;
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "pfd>";
    repl_cfg.max_cmdline_length = 128;
    /* fix12.1: the default 8192 B REPL task stack no longer fits in
     * internal RAM once the fix12 components (FATFS/SDMMC, HTTP server,
     * mDNS) are linked in - esp_console_new_repl_usb_serial_jtag()
     * returned ESP_FAIL when its task creation failed and the old
     * ESP_ERROR_CHECK turned that into a boot-loop abort.  4096 B is
     * ample for this command set, and the console must never be able
     * to take the PFD down: log and continue without it on failure. */
    repl_cfg.task_stack_size = 4096;
    esp_console_dev_usb_serial_jtag_config_t hw =
        ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();

    const esp_console_cmd_t cmds[] = {
        { .command = "status", .help = "show all PFD data sources and values",
          .func = &cmd_status },
        { .command = "gpsdump", .help = "dump ~512 raw GPS UART bytes as text",
          .func = &cmd_gpsdump },
        { .command = "settime", .help = "set RTC: settime YYYY-MM-DD HH:MM:SS",
          .func = &cmd_settime },
        { .command = "qnh", .help = "get/set QNH in hPa: qnh [1013.9]",
          .func = &cmd_qnh },
        { .command = "hdg", .help = "get/set heading bug: hdg [305]",
          .func = &cmd_hdg },
    };
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&hw, &repl_cfg, &repl);
    if (err != ESP_OK) {
        ESP_LOGE("console", "REPL create failed (%s) - continuing "
                 "without the serial console", esp_err_to_name(err));
        return;
    }
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        err = esp_console_cmd_register(&cmds[i]);
        if (err != ESP_OK) {
            ESP_LOGE("console", "register '%s' failed (%s) - continuing",
                     cmds[i].command, esp_err_to_name(err));
        }
    }
    err = esp_console_start_repl(repl);
    if (err != ESP_OK) {
        ESP_LOGE("console", "REPL start failed (%s) - continuing "
                 "without the serial console", esp_err_to_name(err));
    }
}
