# SHADOW PRISM 241 — Fix 3 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong in fix2 (from your photo)

Your test-pattern photo was decisive — in a good way and a bad way:

- **The grid pattern itself was perfect**: straight lines, complete border,
  centre lines crossing in the middle, zero shear. The panel configuration
  and the full-width strip write shape are fully vindicated.
- **But the firmware never left the pattern.** Only the top strip of the
  first UI frame (the top bar: DEMO / RTC / UTC / VS) overwrote the
  pattern; the PFD UI never appeared.

Root cause: fix2 decided "the frame is fully sent" by counting DMA
completion callbacks in interrupt context — it armed a counter with the
strip count and had the panel's transfer-done callback decrement it,
calling LVGL's flush-ready only when the count hit exactly zero. LVGL
then waits for that signal with no timeout, so if the count never lands
on zero the UI wedges forever and silently — which is exactly what
happened. (The flush also reconstructed the frame buffer address from
the flushed area's offset, which is wrong for LVGL 9.6 DIRECT mode:
the pointer it hands over is already the buffer base.)

## What changed in fix3

- **Synchronous flush**: the flush callback now sends the frame strip by
  strip and *waits for each strip's transfer to complete* (on a
  semaphore signalled by the completion callback) before sending the
  next — operationally identical to the self-test writes that render
  perfectly on your board. LVGL's flush-ready is called exactly once,
  from the LVGL task, when the frame is actually on the panel.
- **Flush watchdog**: if a strip does not complete within 500 ms, the
  firmware logs `flush watchdog: ...` on the serial console and forces
  the flush to finish instead of hanging silently — so if anything like
  this ever happens again, the log will say so.
- **Boot order made strict**: panel init → red frame (1 s) → grid
  pattern (2 s) → only then does LVGL start and the UI get created, so
  no UI fragment can bleed into the test pattern.
- Everything else from fix2 is unchanged: correct tape labels (own text
  storage per label), headings normalized to 0..360, full instrumentation
  logging.

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. Does the board now go **red (1 s) → grid pattern (2 s) → PFD UI**?
2. A **photo (or short video) of the PFD UI with the board lying flat
   on the table**: the attitude ball should show a level blue-over-brown
   split; GS tape labels should step through different numbers; ALT tape
   labels should be altitudes; bottom-left should read "HDG 305"-style
   (no negative numbers). Does the clock/top bar update (seconds ticking)?
3. If it still sticks on the pattern: the **boot serial log** from reset
   (115200) — look for a line starting `flush watchdog:` and send the
   whole log.

App binary: shadow_prism_241.bin — size/MD5 as reported with this package.
