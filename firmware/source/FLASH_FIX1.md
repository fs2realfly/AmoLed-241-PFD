# SHADOW PRISM 241 — Fix 1 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table from the first package stay as they are. **Do NOT erase anything.**

## What was wrong

Your boot log showed the crash exactly:

```
E (1055) sh8601: swap_xy is not supported by this panel
ESP_ERROR_CHECK failed: 0x106 (ESP_ERR_NOT_SUPPORTED)
  file: "./main/board.c" line 207  expression: esp_lcd_panel_swap_xy(s_panel, true)
abort() -> reboot loop
```

The esp_lcd_sh8601 driver does not implement `swap_xy` at all, and the old
code wrapped the call in `ESP_ERROR_CHECK`, so the app aborted and rebooted
forever before a single pixel was drawn. The panel itself was never reached
by the UI — this was a firmware bug, not a panel/power problem.

## What changed in fix1

- `swap_xy` / `mirror` calls removed. Landscape is now done the way this
  driver supports: **MADCTL 0x36 = 0x60 (MX|MV) inside the panel init
  sequence**, and the 16 px panel offset moved to the matching axis
  (gap 0,16) for the rotated addressing.
- LVGL colour format set to RGB565 **swapped** (the panel takes the high
  byte first; without this, red and blue trade places).
- Expander reset now follows the vendor V2 timing (high 20 ms → low 20 ms
  → high, 120 ms before init), with TCA9554 register readbacks in the log.
- Step-by-step boot logging through the whole display bring-up, plus a
  best-effort panel-ID read.
- **Self-test: right after the panel turns on, the firmware paints the
  whole screen solid RED for 1 second**, before LVGL starts. Red frame =
  panel + QSPI path alive; then the PFD UI should appear.

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. The **full serial log from reset** (115200) — it now logs every init
   step, the TCA9554 readbacks, and the first LVGL flush.
2. Did the **red screen** appear for ~1 s? Then did the PFD UI appear?
3. A **photo of the UI**: is it the right way up? Mirrored? Colours right
   (blue sky on top, brown ground below)? Shifted by a few pixels?
4. **Touch test**: tap the four corners and the QNH/HDG +/- buttons —
   does the response land under your finger?
5. Tilt the board and check the attitude ball moves the right way, plus
   the `status` output from the `pfd>` console as before.

App binary: shadow_prism_241.bin, 1,195,104 bytes,
MD5 `63f8f58b69465ffe155fc22e874c8271`
