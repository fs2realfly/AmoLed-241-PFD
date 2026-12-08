# SHADOW PRISM 241 — Fix 4 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong in fix3 (from your full boot log — thank you, it was decisive)

Your complete boot log pinned the failure to the exact millisecond:

```
I (4171) board: self-tests complete - starting LVGL
E (4323) lcd_panel.io.spi: panel_io_spi_tx_param: recycle spi transactions failed
E (4323) sh8601: panel_sh8601_draw_bitmap: send command failed
E (4324) board: flush strip y=50 failed: ESP_ERR_INVALID_STATE
        ... then silence: no more flush activity, ever.
```

The chain, verified against the ESP-IDF driver source:

1. The first UI frame's top strip was DMA'd **straight out of the PSRAM
   frame buffer**. On the ESP32-S3, SPI DMA feeding an 80 MHz QSPI panel
   from PSRAM *underflows* — and the SPI interrupt handler flags the
   completed transfer as "DMA TX fail" **even though the pixels land on
   the screen** (which is why the top bar did appear over the pattern).
2. The failure surfaces one strip later: the next strip's command first
   *recycles* the previous transfer's result, the driver maps that fail
   flag to `ESP_ERR_INVALID_STATE` ("recycle spi transactions failed"),
   and — a driver quirk — returns **without updating its in-flight
   count**, leaving its bookkeeping desynced.
3. The strip after that then blocked **forever inside the driver**,
   waiting for a transfer that no longer exists. The flush never
   returned, LVGL's flush-ready was never called, and LVGL spun waiting
   — which is also what later starved the I2C bus and the USB console
   (those timeouts were symptoms, not separate bugs).
4. The self-test frames never hit any of this because they are written
   from **internal RAM**, and the fail-flag check only applies to
   buffers in PSRAM.

## What changed in fix4

- **Internal-RAM bounce buffer**: every frame strip is now copied from
  the PSRAM frame buffer into a 60 KB internal-RAM buffer and sent from
  there — the exact strategy the (perfect) red/grid self-test frames
  use. No transfer can be fail-flagged, so no recycle can fail and the
  driver's in-flight accounting cannot desync.
- **Completion channel armed late**: the transfer-completion semaphore
  and callback are now created/registered only *after* the self-tests,
  immediately before LVGL starts, and the boot log verifies the count
  is zero at that point (`flush completion armed after self-tests
  (drained 0 stale, count now 0)`). No stale completions from earlier
  transfers can exist.
- **Bounded retry**: if sending a strip still returns the transient
  `ESP_ERR_INVALID_STATE`, it is retried for up to ~100 ms instead of
  abandoning the strip.
- **Flush can never wedge LVGL**: every path through the flush —
  success, error, retry exhaustion, watchdog timeout — reaches a
  single exit that calls flush-ready exactly once. Worst case is now
  one dropped frame plus a log line, never a frozen UI. The first
  successful flush logs `first LVGL flush complete: ...` so we can
  confirm it from the serial log.
- Everything else is unchanged from fix3: synchronous per-strip flush,
  500 ms flush watchdog, correct tape labels, headings normalized to
  0..360, strict boot order (red → grid → LVGL).

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. Does the board now go **red (1 s) → grid pattern (2 s) → PFD UI**,
   and does the UI keep updating (clock seconds ticking)?
2. A **photo (or short video) of the PFD UI with the board lying flat
   on the table**: the attitude ball should show a level blue-over-brown
   split; GS tape labels should step through different numbers; ALT tape
   labels should be altitudes; bottom-left should read "HDG 305"-style
   (no negative numbers).
3. If anything still looks wrong: the **boot serial log** from reset
   (115200). The lines to look for: `flush completion armed`,
   `first LVGL flush complete`, and anything starting with
   `flush watchdog:` — send the whole log either way if the UI misbehaves.

App binary: shadow_prism_241.bin, 1,197,056 bytes,
MD5 `8a28408c8b609ff880cff4085bb49743`
