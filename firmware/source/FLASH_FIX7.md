# SHADOW PRISM 241 — Fix 7 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong — the attitude frame was a handheld box, not a panel

Your correction was right, and thank you for insisting: this board is a
**panel instrument**. In fix5/fix6 the attitude math treated the panel's top
edge as the aircraft's *nose* (a handheld-sensor-box frame). For a panel
instrument the nose points *into* the screen; the top edge is the aircraft's
*up*. That one wrong label inverted the pitch sense:

- Tip the top edge **toward you** = nose **up** → the ball must show **more
  sky**. Fix6 showed the opposite (and at rest it settled on the opposite
  value, no matter how the tilt looked mid-motion).
- Fix6's gyro "sign fix" only masked this while the board was moving; it is
  reverted — the gyro integration is back to the physically true rotation,
  and the single correction now lives where the mistake was: the pitch
  readout formula.

## ⚠ Behaviour change you will see immediately — flat is now "nose down"

Under the panel convention, **lying flat screen-up now reads pitch −90:
the ball goes all GROUND**, not all sky. That is the panel-correct reading
(a face-up panel instrument points its nose straight down) and it is **by
design**, not a regression. The roll display stays frozen at its last good
value while flat (the pole protection covers −90 exactly as it covered +90).

If you want the flat pose to read level — e.g. for bench demos — **tap the
BOOT button once while the board is lying flat**. That cages the current
pose as zero: the ball centres, and tilting the top edge toward you from
there reads as nose-up (sky grows), lifting an edge reads as a bank.
Hold BOOT ≥ 2 s to clear the cage and return to absolute attitude.

## What changed in fix7

- **Pitch readout formula corrected** to the panel convention
  (`pitch = atan2(-s_z, s_y)`). Roll's formula was already correct in this
  frame and is unchanged — but note the roll *sign* has still never been
  verified on hardware (see test 2 below).
- **Fix6's gyro sign flip reverted.** Gyro and accel now use the same
  physical axis rotation again; the sky-vector integration is physically
  true, with no compensating fudge anywhere.
- Frame-definition comments in the source rewritten to the panel
  convention so this confusion cannot recur.
- Nothing else touched: accel mapping, display/flush, tapes, HSI, FPS,
  GPS, ESP-NOW all as in fix6.

Verified numerically before building (fusion loop transcribed against
independent ground truth): nose-up tilt settles at exactly +30.00°
(fix6 settled at −30.00°), nose-down −30.00°, right bank +30.00° with
zero pitch cross-talk, lay-flat settles at pitch −90 with the roll
display held while the raw roll extraction swings wildly, and all BOOT
cage cases (cage-at-flat then tilt/bank, cage-upright) read per the
panel convention.

## Flash (app-only, from the folder containing the .bin)

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. **Upright slow tilt, both ways** (video ideal): tip the top edge
   slowly **toward you** — the horizon must sink and the sky must grow
   *immediately*, and stay correct when you hold the tilt. Tip it away —
   ground grows. This is the decisive check for the pitch correction.
2. **A held right-bank photo** (board upright, right edge down ~30°,
   held still): the ball should bank right with the roll pointer ~30°
   to the right. The roll sign has never been hardware-verified — this
   photo settles it.
3. **Flat photo**: ball all ground, roll pointer held near where it was
   when you laid it down (no diagonal FD bars).
4. **Cage check**: while flat, tap BOOT once (screen flashes
   "ATT ZERO SET", ball centres) → tip the top edge toward you → sky
   must grow. Hold BOOT 2 s → back to all-ground absolute.
