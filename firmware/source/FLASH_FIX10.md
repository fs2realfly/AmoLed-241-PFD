# SHADOW PRISM 241 — Fix 10 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,208,960 bytes · MD5 `89028878cd70cea9b3ff86e8a1e708b8`
Boot banner to confirm the flash took: `app_main start: SHADOW PRISM 241 fix10`

Two changes this round, exactly the two you asked for. Attitude math and the
GPS parser/baud logic are untouched.

## 1. The DEMO flag is now honest — altitude has a real source

The flag used to mean "no ESP-NOW frames", and the altitude under it was the
demo generator even when GPS was locked. Now the altitude/VS chain picks a
source by priority, and everything on screen reports that source truthfully:

**ESP-NOW baro** (frames live) **> GPS altitude** (fix valid) **> demo**

- The **ALT tape, big ALT readout and ALT chip** all follow the selected
  source. GPS altitude is the GGA value, metres → feet. It is geometric, so
  the QNH knob does **not** offset it (QNH only corrects the baro source).
- The **ALT SRC box** (bottom centre) shows the real source:
  `ALT SRC: BARO` / `ALT SRC: GPS` / `ALT SRC: DEMO`.
- The **top-bar flag** shows `DEMO` (orange) **only** while the demo
  generator is really feeding the tape. With a GPS fix it shows `GPS`
  (green); with live ESP-NOW telemetry it shows `ESPNOW` (green).
- **VS on GPS** is derived from the GPS altitude itself: differentiated when
  a new GGA altitude lands, raw rate clamped to ±4000 fpm, low-passed with a
  ~2 s time constant, and it decays to 0 if the altitude stops changing
  (sitting still on the ground reads VS 0, as it should).
- If the GPS fix is lost for **more than 10 s**, the source falls back to
  the demo generator and the DEMO flag comes back. Source changes are logged
  once each: `alt src: GPS` / `alt src: DEMO` / `alt src: BARO`.
- `status` agrees: the `baro:` line now prints `src=GPS` (or `ESPNOW` /
  `DEMO`) for the same source the screen shows.

One quirk to know: during a brief fix dropout (< 10 s) the tape holds the
last good GPS altitude instead of jumping — a no-fix GGA can carry an empty
altitude field, and holding is the honest behaviour.

## 2. FPS — instrumented first, then optimized

4 FPS meant ~250 ms per frame. This build first **measures** where the
frame time goes, then attacks what the design analysis indicted. The fix4
display invariants are all preserved: DIRECT full-frame PSRAM buffer, every
DMA out of internal-RAM bounce buffers (never PSRAM), one transfer in
flight, semaphore-synchronised, exactly one `flush_ready` per flush.

### What was wrong (before)

- The flush callback **ignored the invalidated area** and pushed the whole
  450-row frame (540 KB) on **every** flush call. LVGL calls it once per
  disjoint invalid area, so a single visual frame (ADI + tapes + top bar)
  could cost **several full-frame pushes**.
- Strips were 50 rows → 9 CASET/RASET/DMA round trips per full push.
- Every timer tick re-set ~25 label texts; LVGL invalidates a label even
  when the text is unchanged, so static text (date, QNH, HDG bug…) forced
  re-render + re-flush of its area several times per second.

### What changed

1. **Flush only the invalidated Y range**, in full-width strips (windows
   stay full-width — partial width is what sheared in fix1; only Y
   narrows). An attitude-only update now pushes ~260 rows instead of 450,
   a top-bar-only update a single strip.
2. **100-row strips** (was 50) — at most 5 round trips for a full frame.
3. **Double bounce buffer**: the next strip's PSRAM→RAM copy overlaps the
   in-flight DMA (the DMA reads the other buffer; still one transfer in
   flight). If internal RAM can't fit two buffers at boot, it falls back
   to one 100-row buffer, then to the fix4 geometry — the boot log line
   `flush geometry ...` says which mode armed.
4. **Label updates are change-gated**: unchanged text no longer
   invalidates anything (one string compare instead of a re-render).

### The instrumentation (please send these back)

- Boot log, ~15 s after the UI starts, one line:
  `perf @15s: fps=… | canvas att=… ms tapes=… ms | flush=… ms (copy … + xfer …) strips=… flush/s=… | handler busy …%`
- `status` now ends with the same breakdown as a `perf:` line.
- The on-screen FPS readout is computed from real elapsed time over each
  ~1 s window — it tells the truth now, whatever the truth is.

**Please send back:**
1. A photo with a GPS fix: top bar should show **GPS** (no DEMO) and the
   bottom box **ALT SRC: GPS**, altitude ≈ your GPS altitude in feet.
2. A `status` paste — I want the `baro: … src=GPS` part and the `perf:`
   line, so we can see the measured frame split on real hardware and
   whether we hit the ≥15 FPS target or what still binds it.
