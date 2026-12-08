# SHADOW PRISM 241 — Fix 2 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong in fix1 (from your video)

1. **Whole picture sheared diagonally** (everything slanted like italics,
   dark diagonal bands in the ADI, HSI arc in fragments). Your boot
   self-test gave the decisive clue: the solid **red frame was clean and
   complete** — and that frame is painted with full-width strip writes
   starting at (0,0), bypassing LVGL. So the panel, QSPI path, MADCTL
   landscape window and gap are fine for full-frame writes. The shear
   lived in the LVGL flushing path: fix1 flushed arbitrary partial
   sub-areas, and this LCD driver programs the panel window verbatim
   from those coordinates — under MADCTL row/column exchange those
   partial windows came out sheared on the real panel.
2. **GS tape labels all read "70"**, and the **ALT tape labels were
   garbage**: LVGL canvas draw tasks keep the label text *pointer* (they
   only copy the string when told to), and the tasks run when the canvas
   layer is finished — by then the tape loops' shared text buffer held
   its last value, so every label rendered with that.
3. **"HDG -134.7"**: the bottom-left readout showed the signed
   bug-minus-heading offset instead of a compass heading.

## What changed in fix2

- **Flush path rebuilt**: LVGL now renders into one full-frame buffer
  (DIRECT mode) and every flush pushes the **whole frame** to the panel
  as full-width 50-row strips from (0,0) — byte-for-byte the same
  `draw_bitmap` call shape as the clean red self-test frame.
- **Tape labels fixed**: every canvas label now gets its own text
  storage, so GS labels step 0/10/20/… and ALT labels show real
  altitudes again.
- **Headings normalized**: all heading readouts (ADI chip, HSI box,
  bottom-left bug readout) show 0..360 compass values; the bug readout
  now shows the bug heading itself.
- **Longer boot self-test**: red screen 1 s (as before), then a
  **measurement pattern for 2 s** — white grid every 60 px, white border
  on the edge, red horizontal centre line, green vertical centre line —
  then the PFD UI.

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. A **photo of the test pattern** (the grid screen shown for 2 s after
   the red screen): are the grid lines straight and vertical/horizontal?
   Is the white border complete on all four edges, no offset? Do the red
   and green centre lines cross at the screen centre?
2. A **photo (or short video) of the PFD UI with the board lying flat
   on the table**: the attitude ball should show a level blue-over-brown
   split; GS tape labels should step through different numbers; ALT tape
   labels should be altitudes; bottom-left should read "HDG 305"-style
   (no negative numbers).
3. The **boot serial log** from reset (115200) if anything looks wrong.

App binary: shadow_prism_241.bin, 1,196,032 bytes,
MD5 `bf9a10d8c11e38b9622c1cba177d5192`
