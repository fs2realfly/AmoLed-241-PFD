# SHADOW PRISM 241 — Fix 5 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong with the attitude ball (fix4) — proven by your two `status` lines

Your two readings were the key evidence:

```
flat, screen up:    attitude: pitch -90.0 roll +177.0
upright, facing:    attitude: pitch -90.0 roll -101.3
```

Working backwards through the fix4 code, those numbers are reproduced
**exactly** if the IMU chip was reading gravity as:

```
flat:    (ax, ay, az) = (+0.05, 0.00, -1.00)   sky along -Z of the chip
upright: (ax, ay, az) = (-0.98, 0.00, -0.20)   sky along -X of the chip
```

In other words, the chip sits on the board rotated relative to the
landscape screen: fix4 used the chip's raw axes as if they were the
screen's axes. Also, with gravity along the chip's -Z, the old pitch
formula landed exactly on its ±180° branch cut, so pitch pinned itself
at the -90 clamp in **both** poses (that's why it never moved). The
sensor scales themselves were checked against the manufacturer's
reference driver and are correct — no units problem.

## What changed in fix5

- **Axis mapping fixed.** Chip axes are now rotated into the panel's
  landscape "aircraft" frame (nose = top edge of the screen):
  upright facing you now reads pitch 0 / roll 0 with a level
  blue-over-brown split; lying flat screen-up reads pitch +90
  (sky-dominant ball).
- **Fusion reworked** to track the gravity vector directly, so the
  estimate stays sane at pitch ±90 where a roll angle is meaningless.
- **`status` now prints the raw IMU values** (chip frame) so any
  residual axis problem is visible at a glance:
  `imu raw (chip frame): acc=(...) g |a|=... gyro=(...) dps`.
  At rest, exactly one accel axis should read ±1.00 and |a| ≈ 1.00.
  Prediction for lying flat: `acc=(+0.05, 0.00, -1.00)`-ish.
- The boot log prints one `attitude seed:` line after calibration with
  the same information.

## NEW: BOOT button = attitude zero ("cage")

- **Short press** (tap BOOT, under ~1.5 s): the pose the board is in
  *right now* becomes the zero — it will read pitch 0 / roll 0 with the
  horizon centred, and the heading readout is zeroed too. The screen
  briefly shows **ATT ZERO SET** (~1 s) and the serial log confirms it.
  This works in any pose, including lying flat (the reference is stored
  as a gravity vector, not as angles, so flat calibration is exact).
- **Long press** (hold BOOT ≥ 2 s): clears the zero — back to absolute
  attitude. The screen briefly shows **ATT ABSOLUTE**.
- The zero is kept in RAM only: rebooting clears it.
- `status` shows the state on its `att zero:` line.
- ⚠️ Do **not** hold BOOT while plugging in USB or pressing reset —
  that is the board's download-mode combination, unchanged by this
  firmware. Press BOOT only while the PFD is already running.

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. **Photo, board held UPRIGHT** (vertical, screen facing you, top edge
   up — lean it against something so it is truly vertical): the ball
   should show a level blue-over-brown split, ladder centred, aircraft
   symbol centred.
2. **Photo, board LYING FLAT, screen up**: the ball should be almost
   all SKY (blue) — the opposite of fix4's all-brown.
3. **One `status` paste while the board is upright** (type `status` in
   miniterm). It should show pitch ≈ 0, roll ≈ 0, and an
   `imu raw (chip frame)` line with `acc≈(0.00, 0.00, 0.00)` except one
   axis — for the upright pose we predict `acc≈(-1.00, 0.00, 0.00)`.
4. Optional cage check: lying flat, tap BOOT once — the ball should
   centre itself (level split) and flash **ATT ZERO SET**; then tilt
   the top edge toward you — it should read as nose-down. Hold BOOT
   2 s to clear.

App binary: shadow_prism_241.bin, 1,202,288 bytes,
MD5 `c890b96e9682cd5086596c75ca6476e0`
