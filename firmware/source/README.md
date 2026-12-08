# Shadow Prism 241 — portable PFD firmware (current: fix12.6)

A "SHADOW PRISM"-style primary flight display for the **Waveshare
ESP32-S3-Touch-AMOLED-2.41**, hardware **V2 (Rev2.0)** only.

Phase 1 (fix1–fix10) built the PFD itself; fix11 added the stationary
heading hold; fix12–fix12.6 added the SD flight recorder with KML
export and the Wi-Fi file manager. All features are verified on real
hardware (2026-11-23 phase 1, 2026-11-26 fix11/fix12) — one check
remains open: fix12.6's direct-browser re-download of a KML (see
`FEATURES_FIX12.md`, which carries the fix12 spec and per-fix
change log).

> Bench/advisory demo only — **not certified avionics**. Do not use for
> navigation or as a flight reference.

## What it shows (600x450 landscape, LVGL)

Layout matches the approved preview in `preview/pfd_preview.png`:

- **Top bar** — date | local time (RTC, or GPS-disciplined) | GPS status
  ("GPS FIX 08 SAT" / "NO FIX 0 SAT" / "NO GPS") + GPS UTC | baro setting
  (inHg), VS digital, big altitude readout; DEMO / ESPNOW mode flag
- **Left** — ground-speed tape (blue) with centre digital readout,
  metric sub-readouts (m/s, km/h), HDG bug −/+ buttons ("HDG +0.0" offset)
- **Centre** — attitude indicator: gradient sky / brown ground ball,
  pitch ladder (±10/20/30), roll scale with yellow pointer, pink
  flight-director bars, fixed yellow aircraft symbol, HDG / ALT corner chips
- **Right** — altitude tape (blue) with centre digital readout, VS scale
  (x100 fpm marks 1/2/6, green dot), red hatching below 0 ft
- **Bottom** — HSI compass arc with "305 MAG" digital box, GPS altitude
  in metres ("117 M"), QNH −/+ buttons, "ALT SRC: BARO" box
- Small FPS readout (bottom-left) for diagnostics
- **Recorder indicator** — top-left, on the line below the date (right
  of the DEMO/GPS/ESPNOW mode flag): `[SD RDY]` idle, `[* REC]`
  blinking red/white while recording, `[KML...]` in amber while the
  post-stop KML conversion runs, `[NO SD]` with no card mounted,
  `WIFI: 192.168.4.1` in green while the file manager is on.
  Display priority: Wi-Fi > REC > KML > NO SD > RDY.

## Data sources and priority

| Quantity | 1st choice | 2nd choice | Fallback |
|---|---|---|---|
| Pitch / roll | ESP-NOW telemetry | onboard QMI8658 IMU | — |
| Heading | GPS course (RMC, only when GS > 3 kt) | ESP-NOW heading | gyro heading (stationary hold, see below) |
| Altitude / VS | ESP-NOW baro telemetry | GPS altitude (geometric; VS differentiated) | demo generator (~383 ft, gentle sine) |
| Ground speed | GPS (LC76G RMC) | ESP-NOW | "--" |
| GPS status / UTC | LC76G GGA | — | "NO GPS" |
| Clock | GPS UTC (fresh) | PCF85063 RTC | — |

The top-bar flag and the ALT SRC box always name the true altitude
source: `GPS` (green), `ESPNOW` (green) or `DEMO` (orange, only while
the demo generator really feeds the tape). GPS altitude is geometric
and is **not** QNH-corrected; if the fix is lost for > 10 s the source
falls back to the demo generator.

**Heading hold (fix11, gates finalised in fix12.5):** with no
magnetometer, any gyro bias residual integrates straight into the
heading (the original bug: ≈ +2°/s sitting still, from an ungated
1.5 s boot bias average that was never adapted afterwards). The IMU
loop now detects stillness over a trailing 1 s window — mean |a| in
0.94–1.06 g, per-axis accel stddev < 0.020 g, per-axis raw-gyro
stddev < 2.0 dps, plus a bias-corrected |gyro| magnitude gate
(< 4 dps, relaxing to < 12 dps after 6 s quiet) so a smooth
constant-rate turn is not mistaken for stillness; a jolt releases
the hold within one sample. While still, heading integration is
frozen and the gyro bias is re-estimated online (exponential
average, tau = 8 s). Hardware-verified 2026-11-26: heading constant
at 001 for 206 s (0° drift), bias converged to ≈ (−4.96, −0.99,
+0.09) dps. Note this unit's resting |a| mean is 0.969 — below the
original 0.97 gate edge, which is why the first fix11 build never
engaged; `status` now prints a `still diag:` line with the live
window statistics so a non-engagement explains itself.

QNH is adjustable with the touch −/+ buttons (click ±1 hPa, long-press
±5) or the console `qnh` command. Changing QNH re-offsets the displayed
altitude at 27.3 ft/hPa relative to 1013.25 hPa. The heading bug is
adjustable the same way (click ±1°, long-press ±10°) or via `hdg`.

## GPS: LC76G on the board's UART header

The LC76G is wired to the board's broken-out UART (this is the UART
header on the GPIO breakout, **not** the USB port):

| Board pin | GPIO | Connects to |
|---|---|---|
| TX | GPIO43 | LC76G RX |
| RX | GPIO44 | LC76G TX |
| 3V3 | — | LC76G VCC |
| GND | — | LC76G GND |

- UART1 peripheral, 8N1, 1 Hz NMEA. **This LC76G unit actually runs
  at 115200 baud, not the 9600 factory default** (hard-won fact: at
  9600 the bytes arrive but no sentence ever passes the XOR
  checksum). Since fix9 the firmware auto-scans 4800 → 38400 →
  115200 → 9600 (~6 s per step) and locks onto the first
  checksum-valid sentence; `status` shows the locked `baud=` and a
  raw `bytes=` counter, and the `gpsdump` console command dumps the
  raw stream for diagnosis.
- The firmware parses **GGA** (fix quality, satellites, UTC, position,
  GPS altitude), **RMC** (ground speed, course, date, validity) and
  **GSA** (fix type 2D/3D, HDOP — added in fix12 for the recorder),
  with checksum validation. Any talker prefix ($GP/$GN) is accepted.
- No conflict: the Type-C port is native USB (GPIO19/20) and carries
  flashing + the serial console; UART0's ROM pins are these same
  GPIO43/44, but the IDF console runs on USB Serial/JTAG and the GPS
  uses UART peripheral 1, so nothing else claims the header.
- LC76G logic is 3.3 V, matching the ESP32-S3 — no level shifter.

## ESP-NOW telemetry (for a future sensor node)

WiFi STA mode, channel 1, no AP connection. A sensor node sends this
packed 40-byte struct at 10–20 Hz (broadcast is fine, no pairing in
phase 1). Frames are "live" for 2 s after reception.

```c
typedef struct __attribute__((packed)) {
    uint32_t magic;        /* 0x50524644 'PRFD' */
    uint8_t  version;      /* 1 */
    uint8_t  gps_fix;      /* sender GPS: 0 none, 1 2D, 2 3D */
    uint8_t  sats;
    uint8_t  reserved;
    float    pitch_deg;    /* nose-up positive */
    float    roll_deg;     /* right-wing-down positive */
    float    heading_deg;  /* 0..360 */
    float    baro_alt_ft;  /* referenced to 1013.25 hPa */
    float    vs_fpm;
    float    gs_kt;
    uint8_t  utc_hh, utc_mm, utc_ss;
    uint8_t  pad;
    uint32_t seq;
} pfd_telemetry_t;         /* 40 bytes */
```

Defined in `main/espnow_rx.h`.

## SD flight recorder + Wi-Fi file manager (fix12)

**Side key (GPIO15, labelled PWR)** — gestures:

- **Click** toggles recording. REC fires ~0.35 s after the release
  (the double-click window below); that lag is by design.
- **Double-click** toggles the Wi-Fi file manager.
- **Never hold this key.** It is also wired into the board's
  hardware power-latch circuit: holding it for ~2 s makes the
  hardware cut power / reboot. The firmware long-press gesture was
  removed in fix12.2 for exactly this reason (Rick's hardware
  finding); holding the key now fires nothing at all.

**Recorder:** the MicroSD slot (SDMMC 1-bit: CMD = GPIO5, D0 =
GPIO6, CLK = GPIO4) mounts at boot as `/sdcard`. Recording writes
`/flight_logs/FLIGHT_YYYYMMDD_HHMMSS.csv` at 10 Hz with the
19-column header
`Millis,Date,Time,Fix,Sats,HDOP,Lat,Lon,Alt_m,Speed_kmh,Course_deg,Roll_deg,Pitch_deg,Heading_deg,AccX_g,AccY_g,AccZ_g,GLoad,Bat_V`
(GPS UTC with interpolated milliseconds; Fix 0/1/2/3 from GSA with a
GGA fallback; AccX = −a_z, AccY = a_x, AccZ = a_y in the aircraft
frame; battery from ADC2 ch6 / GPIO17, ×3 divider). On stop, the
CSV is `fflush`ed and `fclose`d first — the data is on the card —
then a background task converts it to a same-name `.kml` (KML 2.2:
amber extruded curtain track, absolute altitude mode, green
"Takeoff / Start" and red "Touchdown / End" placemarks with end
time, max altitude, max ground speed and point count). The
indicator shows `[KML...]` until the conversion finishes and only
then returns to `[SD RDY]` (fix12.3 semantics).

**Wi-Fi file manager:** double-click starts an AP —
SSID `My-Flight-Data`, password `12345678` — at
http://192.168.4.1 or http://amoled241.local. The page shows live
status (battery V + SOC, GNSS fix/sats, recorder state, SD free MB)
and a file table with checkboxes + select-all: **Download
Selected**, a per-CSV **To KML** button while the `.kml` is
missing, and single/batch **delete behind a red confirmation
dialog**. ESP-NOW pauses while the manager is on (it is a
post-landing ground function) and resumes when it is switched off.
SD free/total come from `esp_vfs_fat_info()` — the IDF FATFS VFS
layer implements no `statvfs`, which was the original "0 MB free"
bug. Downloads (`/download`, since fix12.6) are staged whole in
PSRAM and sent in a single `httpd_resp_send` with an explicit
Content-Length and a raw, un-chunked body, with sent-byte
accounting and a per-download log line; the old chunked 4 KB loop
remains only as a fallback for a file too large to stage.
(`httpd_resp_send_chunk` always uses chunked encoding and ignores
a preset Content-Length — verified in the IDF v6.0.1 source.)
Download files directly in a browser: a cloud-relayed chunked
download was corrupted in the field (see `FEATURES_FIX12.md`).

Full spec and the fix12.1–12.6 change log: `FEATURES_FIX12.md`.

## Serial console (USB, 115200)

Open the COM9 serial port (USB Serial/JTAG) in any terminal:

- `status` — all sources and values: attitude + source, `heading
  hold:` state with the current gyro bias, `still diag:` window
  statistics (|a| mean, worst accel/gyro stddev, quiet flag and
  duration), attitude-zero state, baro/QNH + altitude source, perf
  (fps and frame-time split), GPS (fix, sats, GS, course, sentence
  counts, raw byte count, locked baud, last-sentence age, position),
  ESP-NOW frame count, clock source, IMU health, and the fix12 lines
  `sd:` (mounted, free/total MB), `rec:` (idle / recording /
  CONVERTING KML, file, rows), `wifi:` (off / AP on), `battery:`
  (V + SOC %) and `mem:` (internal RAM free + largest free block).
  **This is the main diagnostic — please send its output with any
  problem report.**
- `gpsdump` — dump ~512 raw GPS UART bytes as text (parser keeps
  running)
- `settime 2026-11-23 08:30:00` — set the RTC
- `qnh [1013.9]` — get/set QNH (hPa)
- `hdg [305]` — get/set heading bug

The RTC is set from the firmware build time on first boot if unset.

## Building

ESP-IDF v6.0.1, target esp32s3:

```sh
. ~/esp/esp-idf-v6/export.sh
idf.py set-target esp32s3
idf.py build
```

Dependencies come from the Espressif component registry
(`lvgl/lvgl` 9.6, `espressif/esp_lcd_sh8601` — the RM690B0 panel is
driven through the SH8601 driver with an RM690B0 init table, the two
controllers share the QSPI command protocol).

## Board notes (V2)

- Display: RM690B0 QSPI (CS9 CLK10 D11–14), reset via TCA9554 EXIO0,
  panel column offset 16, MADCTL MX|MV for landscape.
- Touch: FT6336 @ I2C 0x38, reset via TCA9554 EXIO1, interrupt on
  GPIO3 — firmware **polls** the touch controller.
- Shared I2C (SDA47/SCL48, 400 kHz): touch 0x38, TCA9554 0x20,
  PCF85063 RTC 0x51, QMI8658 IMU 0x6B.
- GPIO16 (battery-path hold latch) is driven high at boot — it is
  not a panel power gate.
- MicroSD: SDMMC 1-bit, CMD = GPIO5, D0 = GPIO6, CLK = GPIO4.
- Side key (PWR label): GPIO15, active low — shares the hardware
  power-latch circuit; **never hold it** (see the fix12 section).
- Battery sense: ADC2 channel 6 (GPIO17), ×3 divider, curve-fitting
  calibration; ADC2 is shared with Wi-Fi, so reads retry and the
  last good value is held.

## Internal RAM budget (hard-won, fix12 series)

Internal RAM is the scarce resource on this build; three hardware
failures traced back to it. Final state: ~72 KB internal free at
idle, largest free block 31,744 B (`mem:` line in `status`).

- The serial console can never abort the boot: its REPL creation /
  registration / start failures log and continue (fix12's original
  boot loop was an `ESP_ERROR_CHECK` on the REPL task creation).
- recorder / side-key / battery / KML task stacks live in PSRAM
  (`xTaskCreateWithCaps`), not internal RAM.
- The display flush bounce buffer is one 50-row strip (60,000 B of
  internal DMA RAM), not 100 rows — the 120 KB version starved both
  the KML task spawn (`KML task spawn failed`) and the Wi-Fi AP
  start (`wifi:alloc eb len=752 type=4 fail` → NULL dereference
  panic). The smaller strip costs ~1 FPS; the final build runs at
  ~14 FPS.

## Known limitations

- **Heading has no absolute reference**: no magnetometer on the
  board. At rest the stationary hold freezes it (verified: 0° over
  206 s); while moving it is corrected by GPS course (GS > 3 kt) or
  ESP-NOW, otherwise it integrates the gyro and can drift slowly.
  A dead-level rotation about gravity slower than ~4°/s is
  indistinguishable from bias for any gyro-only design.
- **Attitude uses the panel convention**: the board is a panel
  instrument (nose = into the screen, −Z); lying flat screen-up
  reads pitch −90 (all-ground ball) by design. The BOOT cage
  (short press = set zero at the current pose, long press = clear)
  exists to make a flat pose read level for bench demos.
- Baro altitude/VS have no onboard sensor: without an ESP-NOW
  sender the tape uses GPS altitude (geometric) or, with no fix,
  the **demo simulation**, flagged "DEMO" on screen.
- Display runs at ~14 FPS in the final build (fix12.4 flush-buffer
  trade-off, see above); tapes/HSI update at ~8 Hz, top bar at 4 Hz.
- GPS is 1 Hz NMEA; no attempt is made to reconfigure the module.
- Gyro bias calibration runs for ~1.5 s after boot — keep the board
  still during that time; the heading hold refines it afterwards
  whenever the board sits still.
- The Wi-Fi file manager is a ground function: ESP-NOW reception
  pauses while it is on.
