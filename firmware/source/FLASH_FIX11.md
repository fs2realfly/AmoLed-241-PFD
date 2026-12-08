# SHADOW PRISM 241 — Fix 11 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,211,040 bytes · MD5 `ab2e4684538a6a9fa5c9a5b5101c7c58`
Boot banner to confirm the flash took: `app_main start: SHADOW PRISM 241 fix11`

One change this round: the stationary heading ramp. Pitch/roll fusion,
the display code and the GPS parser/baud logic are untouched.

## The problem

Your video: board sitting perfectly still on the table, GPS FIX 27 sats,
GS 000 — and the heading climbs 098 → 100 → 103 → 106 → 109, about
**+2°/s**, wrapping forever.

The cause is structural. Heading comes from integrating the gyro rate
projected onto the gravity axis. This board has **no magnetometer**, and
gravity cannot observe yaw, so nothing ever corrects the heading. The
only defence was the gyro bias captured at boot — the first 1.5 s after
power-on, averaged with **no motion check** — and the QMI8658's zero-rate
output keeps drifting as the chip warms up. Whatever residual that left
(~2°/s on your unit) integrated without bound: a full 360° wrap in
about 3 minutes. GPS course can't help at standstill — it only takes
over above 3 kt ground speed, by design.

## The fix: heading hold

The firmware now watches for stationarity and, while the board is still:

1. **Freezes heading integration** — the published heading holds its
   value exactly.
2. **Re-estimates the gyro bias continuously** — a slow exponential
   average of the raw gyro (time constant 8 s) — so when you pick the
   board up, integration resumes with a fresh, warm bias instead of
   the stale boot estimate.

**How stillness is detected** (all from the IMU, so it also works
indoors with no GPS fix): over a trailing 1-second window the mean
|accel| must sit within 0.97–1.03 g and every accel/gyro axis must be
at the sensor noise floor (stddev < 0.010 g / < 1.0 dps), sustained
for a full second — plus the bias-corrected gyro magnitude must be
small, which is what stops a smooth constant-rate rotation from being
mistaken for stillness. A jolt (tilt, tap, pickup) releases the hold
within a single sample. The bias adaptation is gated strictly to
detected stillness and is far too slow to chase real motion, so it can
never eat a real rotation; pitch/roll behave exactly as before.

Boot logs, once per transition:

```
I sensors: heading hold: stationary - heading frozen, gyro bias adapting
I sensors: heading hold: released - bias re-estimated (x.xx, y.yy, z.zz) dps
```

`status` gains one line:

```
heading hold: ACTIVE (stationary, heading frozen)  gyro bias (chip frame): (+x.xx,+y.yy,+z.zz) dps
```

One honest limitation: a perfectly smooth rotation about the gravity
axis slower than ~4°/s (think precision turntable, board dead level)
is indistinguishable from bias drift for any gyro-only design and
would still be held. Anything you do by hand is far above the gates.

## Acceptance targets — please verify

1. **Board still on the table for 60 s:** heading stays within **±1°**
   the whole time (before this fix it wrapped 360° in ~3 min).
2. **Pick up, rotate ~90°, set back down:** heading settles near the
   new heading and then stays there.
3. **Boot with the board already still:** no initial ramp — the hold
   engages about half a second after the boot calibration finishes.

**Please send back:**
1. Two `status` pastes ~60 s apart with the board untouched in
   between — I want the `attitude:` heading values and the new
   `heading hold:` line (or a 60 s video of the heading readout).
2. The rotate-and-set-down check: heading before, heading after.
