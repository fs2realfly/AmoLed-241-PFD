# SHADOW PRISM 241 — Fix 6 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

## What was wrong in fix5 — the dynamic pitch was inverted

Fix5 got the static poses perfect (your upright photo: level ball, centred
ladder; flat photo: all sky). But when you *tilt* the board, pitch first
moved the wrong way and only crept back over seconds.

Why: the static calibration poses both happened to read exactly 0.00 on the
chip's Y accel channel, so that channel's sign was never actually measured —
it was filled in by assuming the gyro channels follow the same frame as the
accel channels. On this board the gyro Y readout (the pitch-rate channel)
carries the opposite sign to that assumption. The gyro term therefore pushed
the attitude the wrong way at the start of every tilt, and the slow accel
correction (2 % per step) needed seconds to win it back — at 4 FPS you see
the horizon run backwards, then crawl home and settle at about half the
true angle. This was verified by transcribing the fusion loop against an
independent ground-truth simulation: with the channel as shipped, a 30°
nose-down tilt first swings +2° nose-up and settles at −15° instead of −30°;
with the one sign corrected it tracks −30.00° exactly.

## What changed in fix6

- **Gyro pitch-rate sign corrected.** The gyro now has its own axis map:
  pitch rate uses the chip gyro Y channel with the sign the dynamic test
  proved. The other two channels were already right (bank was never
  reported wrong and checks out identically) and are unchanged.
  The accel mapping from fix5 is **not** touched — it is hardware-proven.
- **Pole safeguard for the flat display.** Near pitch ±90° a "roll" angle
  is mathematically meaningless (it is the ratio of two near-zero
  numbers), so a board lying flat but a few degrees uneven showed a
  ~40° roll pointer and diagonal FD bars in your flat photo — that was a
  ~3° uneven lie being amplified, not a real bank. Fix6 now holds the
  displayed roll at its last good value while |pitch| is above 80°
  (releasing below 76°). Lying flat now shows a clean all-sky ball with
  the roll pointer at top centre and horizontal FD bars. Nothing about
  the attitude estimate itself changes — display only.
- BOOT-button cage, tapes, HSI, GPS, ESP-NOW: unchanged.

## Flash (app only, no erase)

Unzip, open a terminal in this folder, run:

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. **Slow tilt test, board upright:** tip the **top edge toward you**
   (nose down) slowly — the horizon must start rising **immediately**,
   with no initial dip the other way. Tip it away (nose up) — the horizon
   must sink immediately. A short video is ideal, photos at a held
   ~20–30° tilt also work.
2. **Lay it flat slowly, screen up:** the ball should go all-sky with
   **no diagonal pink FD bars** and the yellow roll pointer staying at
   top centre — even if the board lies a little unevenly.
3. Optional: with it flat, tap **BOOT** once (attitude zero), then tilt —
   relative pitch/roll should behave as before, just zeroed at the flat
   pose.

App binary: shadow_prism_241.bin — size/MD5 in the delivery message.
