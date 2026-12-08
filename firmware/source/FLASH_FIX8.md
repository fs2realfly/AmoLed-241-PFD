# SHADOW PRISM 241 — Fix 8 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

Two small fixes. Nothing about attitude, display flushing, tapes or FPS
changed in this round.

## 1. Heading digits in the bottom window were cut in half — fixed

The white-bordered heading window at the bottom centre showed only the top
half of its digits ("002" sliced at the window's bottom edge). Root cause
was not the label position itself: LVGL's default theme gives every plain
box object a "card" style with **16 px of padding** on all sides, and child
positions are measured from inside that padding. The heading label
therefore sat 16 px lower than intended; its 27 px-tall digits fell mostly
below the 38 px window and were clipped away. (The GS/ALT readout boxes
were immune because their labels are centred, and symmetric padding does
not move a centred label.)

Fix: the heading window's padding is now zeroed and its two labels (the
digits and "MAG") are placed inside the true interior. The full digit
height now sits inside the window with margin on all sides.

## 2. GPS: new raw byte counter — find out if anything arrives at all

`status` until now only counted *successfully parsed* NMEA sentences
(gga/rmc), which cannot distinguish "the module sends nothing" from
"bytes arrive but don't parse". Fix8 adds a raw counter:

- The `gps:` line in `status` now ends with **`bytes=<n>`** — every byte
  read from UART1 since boot, counted before any parsing.
- About 10 s after boot, if **zero** bytes have arrived, the boot log
  prints once:
  `gps: no data received on UART1 (GPIO44) - check LC76G power and TX->GPIO44 wiring`
  If bytes arrive but no valid sentence parses in 10 s, a different
  one-time warning says so (baud/format suspect).

The UART setup itself was audited line by line and is correct: UART1,
board TX = GPIO43, board RX = GPIO44 (not swapped in code), 9600 8N1
(the LC76G factory default), 2048-byte receive buffer, and no other part
of the firmware touches GPIO43/44 or any UART. Since your LC76G's LED is
on and blinking — the module is powered and streaming — the prime suspect
is now the wiring: **the module's TX must land on the board's GPIO44**
(the pin labelled RX on the board's UART header). If TX/RX are connected
straight instead of crossed (module TX → board TX/GPIO43), the board
hears nothing, exactly as observed.

## Flash (app-only, from the folder containing the .bin)

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. **One photo of the heading window** (bottom centre): the digits
   should now be fully inside the white box, with "MAG" beside them.
2. **One `status` paste after ~30 s of running**: look at the `gps:`
   line — `bytes=` is the verdict. A live LC76G at 9600 baud streams
   roughly 300–600 bytes/second, so after 30 s expect **bytes in the
   thousands** if the wiring is right, and gga/rmc counting up too.
   If `bytes=0`, check the TX→GPIO44 crossing (and reseat the header
   pins); the boot log will also have printed the wiring warning at
   ~10 s.
