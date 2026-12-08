# SHADOW PRISM 241 — fix12 feature spec

Baseline: **fix11** (heading hold). fix12 adds the two features from
the user manual (`User_Manual_for_AmoLed_241.pdf`, chapters 4–6)
without changing any fix1–fix11 behaviour.

## Rick's confirmations (2026-11-26) — as built

1. **Indicator position**: unified at the **top-left, on the line
   below the date** (same line as the DEMO/GPS/ESPNOW mode flag, to
   its right): `[SD RDY]` idle, `[* REC]` blinking red/white at
   ~2 Hz while recording, `[NO SD]` when no card is mounted,
   `WIFI: 192.168.4.1` in green while the file manager is on.
2. **mDNS name**: `amoled241.local`. **AP SSID** `My-Flight-Data`,
   **password** `12345678` (kept from the manual).
3. **ESP-NOW may pause** while the Wi-Fi file manager is on — it is
   a post-landing ground function. ESP-NOW reception resumes when
   the manager is switched off.
4. A MicroSD card is inserted in Rick's board and works.
5. Baseline is fix11; after flashing, the fix11 heading-hold check
   (two `status` pastes 60 s apart) is done together with the fix12
   acceptance tests.

## Hardware facts used (Waveshare official V2 repo, text only)

- SD slot: SDMMC 1-bit — CLK GPIO4, CMD GPIO5, D0 GPIO6.
- Side key ("PWR"): GPIO15, active low; the vendor factory firmware
  reads it in software with click/long-press detection.
- Battery ADC: ADC2 channel 6 (GPIO17), ×3 divider, curve-fitting
  calibration. ADC2 is shared with Wi-Fi: reads retry and the last
  good value is held; sampling is ~1 Hz, cached for the recorder.

## Feature 1 — flight recorder (manual ch.4 + ch.6)

- SD mounts at boot (FATFS, `/sdcard`), `/sdcard/flight_logs` is
  created. Mount failure is not fatal: the PFD runs on, the
  indicator shows `[NO SD]`, and a REC press flashes `[NO SD]`.
- Side key **single click** (< 800 ms) toggles recording. 800 ms–2 s
  is a dead zone; at 2 s still held the long press fires (feature 2).
- Start creates `FLIGHT_YYYYMMDD_HHMMSS.csv` (GPS UTC clock if
  available, else RTC) and writes the 19-column header exactly as
  specified in manual ch.6:
  `Millis,Date,Time,Fix,Sats,HDOP,Lat,Lon,Alt_m,Speed_kmh,Course_deg,Roll_deg,Pitch_deg,Heading_deg,AccX_g,AccY_g,AccZ_g,GLoad,Bat_V`
- A dedicated logging task writes at **10 Hz** through a 4 KB stdio
  buffer (flush every ≥ 1 s of rows); the LVGL/flush path is never
  blocked by SD I/O.
  - Date/Time: GPS UTC; milliseconds are interpolated from
    esp_timer between the 1 Hz NMEA updates.
  - Fix: 0 none / 1 time-only / 2 2D / 3 3D, from the **GSA**
    sentence (parsing added in fix12); fallback when no fresh GSA:
    GGA fix ⇒ 3, else time-valid ⇒ 1, else 0. HDOP also from GSA.
  - Speed_kmh = RMC knots × 1.852; Alt_m = GGA altitude.
  - AccX = −a_z (longitudinal, forward +), AccY = a_x (lateral,
    right +), AccZ = a_y (vertical, +1 g in level rest) from the
    existing aircraft-frame accel; GLoad = |a|.
  - Bat_V from the battery ADC (cached 1 Hz value).
- Stop flushes and closes the CSV, then a background task converts
  it to `FLIGHT_....kml`: KML 2.2, amber line with
  `<extrude>1</extrude>` + `<altitudeMode>absolute</altitudeMode>`
  and a translucent amber curtain, green **Takeoff / Start**
  placemark (start time + altitude), red **Touchdown / End**
  placemark (end time, max altitude, max ground speed, total
  recorded points). Only Fix ≥ 2 rows enter the track. The same
  converter backs the web "To KML" button; one conversion runs at
  a time (shared gate).

## Feature 2 — Wi-Fi file manager (manual ch.5)

- Side key **long press (≥ 2 s)** toggles AP mode. On: ESP-NOW
  pauses, the radio restarts as AP+STA on channel 1, AP
  `My-Flight-Data` / `12345678` at 192.168.4.1, mDNS
  `amoled241.local`, HTTP server on port 80, indicator shows
  `WIFI: 192.168.4.1` in green. Off (long press again): server,
  mDNS and AP stop, the radio returns to plain STA channel 1 and
  ESP-NOW resumes.
- One self-contained dark aviation-style page:
  - status chips: battery V + SOC %, GNSS fix + sats, recorder
    state, SD free MB;
  - file table for `/flight_logs` with per-row checkbox +
    select-all, size, date (from the FLIGHT_ filename timestamp);
  - **Download Selected** (sequential downloads), per-file and
    batch **delete behind a red confirmation dialog**, per-CSV
    **To KML** button shown only while the matching `.kml` is
    missing (conversion runs on-device in the background).
- Endpoints: `GET /`, `GET /api/status`, `GET /api/list`,
  `GET /download?file=NAME`, `POST /delete`, `POST /tokml`.
  Only files inside `/flight_logs` are served; names are strictly
  validated (`[A-Za-z0-9._-]`, no `..`, `.csv`/`.kml` only).

## Console

`status` gains four lines: `sd:` (mounted, free/total MB),
`rec:` (idle/recording, current file, row count), `wifi:`
(off / AP on), `battery:` (V + SOC %).

## Interpretations made (flagged in the delivery report)

- The manual says the indicator returns to `[SD RDY]` at the
  "top-right" after stop; Rick's confirmation #1 overrides this —
  everything is at the top-left below the date.
- Click is < 800 ms with an 800 ms–2 s dead zone before the 2 s
  long press (mirrors the existing BOOT-key scheme).
- The file table's date comes from the FLIGHT_ filename (the FAT
  timestamp is stamped by a not-yet-disciplined board clock).

## fix12.1 — boot-loop fix (2026-11-26)

**Failure (hardware-proven by Rick's boot log):** fix12 booted through
every new subsystem — battery ADC 4.22 V, SD mounted (60906 MB total),
recorder + webmgr ready, ESP-NOW up, first LVGL flush complete — then
aborted in `console_start()`:
`ESP_ERROR_CHECK failed: ESP_FAIL at ./main/console.c line 193,
esp_console_new_repl_usb_serial_jtag(...)` → panic (reset reason 4) →
reboot loop.

**Root cause:** in IDF v6.0.1, the USB Serial JTAG REPL returns
ESP_FAIL from exactly one place — when creating its task fails
(`xTaskCreatePinnedToCore(esp_console_repl_task, ...)` in
`components/console/esp_console_repl_chip.c`). The default REPL stack
is 8192 B of internal RAM. console.c was byte-identical to the working
fix10 version; fix12's additions (FATFS/SDMMC, HTTP server, mDNS) plus
three new internal-RAM task stacks (recorder 6144, sidekey 3072,
battery 3072) consumed the headroom. Corroboration in the same log:
the display bounce-buffer ladder only got 1x 100-row buffer (the
second 120 KB internal allocation failed) with 79,967 B internal free
at display-init time.

**Fixes:**
1. `console.c`: `repl_cfg.task_stack_size = 4096`; all
   `ESP_ERROR_CHECK`s in `console_start()` replaced with log-and-
   continue — a diagnostic console can never abort the boot again.
2. `recorder.c` / `battery.c`: recorder_task, side_key_task and
   battery_task now use PSRAM stacks via `xTaskCreateWithCaps(...,
   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)` (sizes unchanged; LVGL,
   flush, IMU and Wi-Fi tasks untouched).
3. `sdcard.c`: fix12 printed "0 MB free" for a healthy 64 GB card.
   The IDF FATFS VFS layer does not implement `statvfs` at all (no
   statvfs op in `components/fatfs/vfs/vfs_fat.c`), so `statvfs()`
   always failed and free/total fell back to 0. `sd_free_mb()` /
   `sd_total_mb()` now use `esp_vfs_fat_info()`, which wraps FatFs
   `f_getfree()` (free = free_clusters x csize sectors; total =
   (n_fatent - 2) x csize sectors). Display/status/web only — the
   recorder write path never used this number.

Banner is now `SHADOW PRISM 241 fix12.1`. All other fix12 behaviour
is unchanged.

## fix12.2 — side-key gesture: long press replaced by double click (2026-11-26)

**Hardware finding (Rick, on the real board):** the fix12.1 gesture
"hold the side key (GPIO15, labelled PWR) for 2 s to toggle the
Wi-Fi file manager" is unusable. The key is also wired into the
board's hardware power-latch circuit, so holding it for ~2 s makes
the hardware cut power / reboot — the firmware's long-press timer
races the power circuit and loses. Short clicks never reach the
hardware threshold, which is why REC toggling always worked.

**Change (recorder.c `side_key_task` only, plus strings):**

- Long-press detection is removed entirely. No action can ever
  fire from holding the key, however long, and a release after a
  long hold also does nothing.
- New gesture state machine on the existing debounced press/release
  events:
  - Single click (< 800 ms) no longer fires REC immediately. It
    becomes pending and a **350 ms double-click window** starts at
    the release.
  - A second click that starts within the window and releases
    < 800 ms fires `webmgr_toggle()` (Wi-Fi manager on/off) and
    cancels the pending REC action.
  - If the window expires with no second click, the pending click
    fires `recorder_toggle()` — so a single-click REC toggle now
    lags the physical click by ~0.35 s. Expected, by design.
  - A press held ≥ 800 ms is not a click: it cancels any pending
    single-click action and fires nothing.
- Logs: `side key click (pending)`, `side key double-click ->
  Wi-Fi manager toggle`, `side key click -> recorder toggle`,
  `side key held - no action`.
- `recorder_init` / `webmgr_init` boot logs and the header comments
  in recorder.h / webmgr.h / board_pins.h now say double-click.

Nothing else changed: fix12.1's console RAM fix, PSRAM task stacks,
SD free-space fix, and all recorder/KML/web-manager behaviour are
as they were. Banner is now `SHADOW PRISM 241 fix12.2`.

## fix12.3 — [SD RDY] waits for the KML conversion (2026-11-26)

**Rick's requirement:** after a single click stops a recording, the
data must be fully written to the TF card *and* the KML conversion
must be finished before the indicator returns to [SD RDY].

The write half was already guaranteed and is unchanged: rec_stop()
runs inside the logging task and does fflush + fclose before any
state changes, so the CSV is complete on the card the moment the
stop lands. What changed is only the indicator semantics: in
fix12–12.2, [SD RDY] reappeared as soon as the CSV was closed,
while the KML was still converting in the background.

**Change:**

- recorder.c keeps a counter (`s_convert_pending`, guarded by the
  status lock) of stop-triggered KML conversions in flight;
  `recorder_status_t.converting` mirrors (count > 0). rec_stop()
  increments it after fclose, before spawning kml_task (and rolls
  it back if the spawn fails); kml_task decrements it at its single
  exit funnel, so success, convert-error and gate-timeout paths all
  clear it exactly once. Queued conversions (serialized by the
  kml_job gate) cannot clear it early. Web-triggered "To KML"
  conversions do not touch the counter (the Wi-Fi indicator has
  display priority while the manager is on anyway).
- pfd_ui.c: new indicator state `[KML...]` in amber (0xFFCA28).
  Priority is now Wi-Fi > REC > KML > NO SD > SD RDY. [SD RDY] on
  screen therefore means: CSV closed *and* KML finished.
- Console `status`: the rec line now reads `rec: CONVERTING KML
  file=FLIGHT_....csv rows=N` while a conversion runs.

Nothing else changed: stop-path write guarantees, the gesture
state machine, the console RAM fix, PSRAM stacks, the SD info fix,
KML content and the web manager are as in fix12.2. Banner is now
`SHADOW PRISM 241 fix12.3`.

## fix12.4 — internal-RAM fix: smaller flush buffer, PSRAM KML stack (2026-11-26)

Rick's first real-hardware run of fix12.3 failed both new paths, and
his serial log pins both to one root cause: internal-RAM exhaustion.

**Failure 1 — KML never converts.** At REC stop:

```
I recorder: REC stop: /sdcard/flight_logs/FLIGHT_20261127_065208.csv (123 rows) - converting to KML
W recorder: KML task spawn failed; convert from the web file manager instead
```

rec_stop() used a plain `xTaskCreate` for kml_task, which needs a
6,144-byte stack from internal RAM; there wasn't one to give. (The
fix12.3 converting-counter rolled back exactly as designed, which is
why the indicator went straight back to [SD RDY] and no [KML...] was
ever seen.)

**Failure 2 — double-click Wi-Fi toggle panics.** The webmgr sequence
itself ran correctly (ESP-NOW paused, mode switched to sta+softAP),
then:

```
W wifi:alloc eb len=752 type=4 fail
W wifi:m f beacon l=224
Guru Meditation Error: Core 0 panic'ed (LoadProhibited). EXCVADDR: 0x0000002c
```

The Wi-Fi driver failed to allocate its 752-byte beacon buffer,
proceeded with NULL, and dereferenced it. Pure allocation failure —
not a sequencing bug.

**Shared root cause.** The boot log shows the display flush ladder
got only ONE 100-row bounce buffer: 600 × 100 × 2 = 120,000 bytes of
MALLOC_CAP_DMA|INTERNAL RAM, with "internal RAM free now 79967 B"
left at display init — before Wi-Fi, FATFS and the task stacks take
their share. That 120 KB buffer is the elephant in the internal pool
that both the KML task stack and the Wi-Fi beacon buffer needed.

**Changes:**

- board.c: flush bounce-buffer ladder is now ONE 50-row buffer
  (60,000 B), falling back to one 25-row buffer (30,000 B) — never
  two buffers, never 100-row strips. This frees ~60 KB of internal
  DMA RAM permanently. Total DMA bytes per frame are unchanged and
  the per-strip overhead is small (expected cost <1 FPS); all fix4
  invariants are kept (DIRECT PSRAM frame buffer, DMA only from the
  internal bounce buffer, ≤1 transfer in flight, semaphore sync,
  single flush_ready exit, bounded retry). The boot log's "flush
  geometry" line now reads `50-row strips x 1 bounce buffer(s)`.
- recorder.c: kml_task is created with `xTaskCreateWithCaps(...,
  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)` (6,144 stack, same priority),
  exactly like recorder_task / side_key_task / battery_task since
  fix12.1. The spawn-failure rollback of the converting counter and
  its log line are unchanged.
- Diagnostics: console `status` gains a `mem:` line (internal free
  bytes + largest free internal block, via heap_caps), and the same
  two numbers are logged in webmgr_toggle() just before the radio
  restart and in rec_stop() just before the kml spawn, so the next
  hardware log shows the headroom at both former failure points.

Nothing else changed: gesture state machine, [KML...] indicator
semantics, stop-path fflush/fclose, the non-fatal console, SD info,
KML content and the web endpoints are as in fix12.3. Banner is now
`SHADOW PRISM 241 fix12.4`.

## fix12.5 — heading-hold stillness gates widened + diagnostics

**Rick's measured evidence (fix12.4 build, board still on a desk):**

```
07:10:26  heading 309   heading hold: off   gyro bias: (-4.98,-1.09,+0.15)
07:12:05  heading 306   heading hold: off   gyro bias: (-4.98,-1.09,+0.15)
```

- Drift ≈ −3° in 99 s ≈ **−1.8°/min** with the board untouched — the
  fix11 stationary hold never engaged, so the heading kept integrating
  the boot-calibration bias residual.
- The printed gyro bias is **identical** across ~7 minutes of pastes:
  the online bias re-estimation (which only runs while held) never ran.
- The unit's resting accel vector is ≈ (−0.97, +0.09, +0.02) g, i.e.
  instantaneous |a| ≈ 0.964–0.974 — this QMI8658 reads ~3% low at
  rest, so the 1 s window mean straddles the fix11 lower gate edge of
  0.97 g. Which gate(s) actually failed was not observable from
  outside; that observability gap is part of the bug.

**Changes (sensors.c only, plus the console line):**

- Stillness gates widened moderately: mean |a| window 0.97–1.03 →
  **0.94–1.06 g**; per-axis accel stddev < 0.010 g → **< 0.020 g**
  (variance 0.0004); per-axis raw-gyro stddev < 1.0 dps → **< 2.0 dps**
  (variance 4.0). Unchanged: the 1 s window, the corrected-|gyro|
  magnitude gate (< 4 dps EMA, relaxing to < 12 dps after 6 s quiet),
  the jolt release, tau = 8 s bias adaptation, and the freeze of
  heading integration while held. The stddev gates + magnitude gate +
  jolt release remain the motion discriminators.
- New `still diag` line in console `status`, directly under the
  `heading hold:` line, fed by a new `sensors_get_still_diag()`
  accessor publishing the latest window stats (updated every fusion
  iteration from the values already computed — no new sampling):

  ```
  still diag: |a|mean=0.968 asd=0.012 gsd=0.6 quiet=1 for 4200 ms
  ```

  (asd/gsd = worst per-axis stddev; quiet 0/1; "for" = current
  continuous-quiet duration, 0 when not quiet.)

Nothing else changed. Banner is now `SHADOW PRISM 241 fix12.5`.

## fix12.6 — /download Content-Length hardening (2026-11-26)

**Field report:** Rick downloaded `FLIGHT_20261127_061513.kml`
(a 10,045-point recording) through the web file manager; the file
reached his PC through an extra cloud hop (it landed in a Baidu
Netdisk download folder), and Google Earth rejected it at
line 1, column 0 ("not well-formed").

**Forensics on the corrupted artifact:** the file has NO `<?xml`
header. Its first ~256 KB are a raw-capture-like mixture —
`/api/list` JSON objects repeated ~500 times WITH their HTTP
chunk-size framing visible, an `/api/status` JSON inside a raw
IP packet (192.168.4.1 → 192.168.4.2, port 80), mDNS scraps and
memory-pointer dumps — and only the last ~430 bytes are genuine
KML (a perfect End placemark + `</kml>`).

**Generator exonerated:** `kml.c` was re-validated on the host at
the same scale — the 10,045-row CSV converts to a 272,732-byte
KML that parses as well-formed XML. The corruption happened in
the transfer chain, not on the board. Contributing factor on our
side: `/download` streamed with bare chunked transfer encoding
and no Content-Length. Browsers tolerate that, but download
managers/accelerators and cloud relays often mishandle chunked
responses, and the client had no expected size to verify
against.

**Change (webmgr.c, `h_download` only):**

- The file is `fstat`'d on the already-open `FILE*` and staged
  in PSRAM, then sent with `httpd_resp_send()`, which emits an
  explicit `Content-Length` (exactly the staged byte count) and
  a raw, un-chunked body. (Verified against the IDF v6.0.1
  source in `components/esp_http_server/src/httpd_txrx.c`:
  `httpd_resp_send_chunk()` always emits
  `Transfer-Encoding: chunked` and frames every call, ignoring
  any preset Content-Length, so it cannot provide this;
  `httpd_resp_send()` emits `Content-Length: %d` and sends the
  body raw via `httpd_send_all()`.)
- A short read against the stat size logs a warning with both
  numbers; every download logs one line: name, size, bytes
  sent, OK/FAILED.
- If a file is too large to stage in PSRAM, the handler falls
  back to the previous chunked 4 KB loop (with the same size
  accounting logged) so the download still works.

Nothing else changed: `/api/list`, `/api/status`, `/delete`,
`/tokml`, the page HTML, and all other modules are untouched.

**Advice (also in FLASH_FIX12_6.md):** download flight files
directly in a browser, in one step — no cloud relays and no
download accelerators between the board and the PC.

Banner is now `SHADOW PRISM 241 fix12.6`.
