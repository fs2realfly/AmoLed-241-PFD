# SHADOW PRISM 241 — Fix 12.5 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,564,720 bytes · MD5 `d0b7afe02f4eded20b3088bb77a09012`
Boot banner to confirm the flash took:
`app_main start: SHADOW PRISM 241 fix12.5`

## Why fix12.5 exists — the fix11 heading hold never engages on this unit

Your fix12.4 status pastes, board sitting still on the desk:

```
07:10:26  heading 309   heading hold: off   gyro bias: (-4.98,-1.09,+0.15)
07:12:05  heading 306   heading hold: off   gyro bias: (-4.98,-1.09,+0.15)
```

Two facts in those lines:

- **Hold off + heading still drifting:** −3° in 99 s ≈ −1.8°/min. The
  stationary hold is the only thing that freezes heading integration
  at rest, and it never engaged.
- **Bias identical in every paste (~7 min):** the online bias
  re-estimation only runs while the hold is engaged — so it never ran
  either. The bias is still whatever the 1.5 s boot calibration got.

Root cause: this unit's QMI8658 reads ~3% low at rest (resting vector
≈ (−0.97, +0.09, +0.02) g, |a| ≈ 0.964–0.974), so the stillness
detector's 1 s window mean straddles its 0.97 g lower gate edge and
the "quiet" verdict keeps failing. (Which gate failed could not be
seen from outside — this build fixes that too, see below.)

## What fix12.5 changes (nothing else)

- **Stillness gates widened moderately:** mean |a| 0.97–1.03 →
  **0.94–1.06 g**; per-axis accel stddev < 0.010 g → **< 0.020 g**;
  per-axis raw-gyro stddev < 1.0 dps → **< 2.0 dps**. The real motion
  discriminators are unchanged: the stddev gates themselves, the
  corrected-|gyro| magnitude gate (< 4 dps, relaxing to < 12 dps
  after 6 s quiet), the instant jolt release, the 1 s window, and the
  tau = 8 s bias adaptation while held.
- **New `still diag` line in `status`**, directly under `heading hold:`:

  ```
  still diag: |a|mean=0.968 asd=0.012 gsd=0.6 quiet=1 for 4200 ms
  ```

  Window mean |a|, worst-axis accel/gyro stddevs, the quiet verdict
  and how long the board has been continuously quiet. If the hold
  ever refuses to engage again, this line names the blocking gate.

Everything else — recorder, KML, Wi-Fi file manager, gestures,
display, GPS — is identical to fix12.4.

## Checklist

Board **flat on a desk, untouched** for both status runs (give it a
few seconds after boot calibration finishes before the first one).

1. **~15 s after boot, run `status`:**
   - `heading hold:` should read **ACTIVE** (shown as `on` state:
     "ACTIVE (stationary, heading frozen)").
   - The `still diag:` line should show **quiet=1** with a growing
     "for … ms".
2. **60 s later, run `status` again (board still untouched):**
   - **Heading within ±1°** of the first paste.
   - The printed **gyro bias should have MOVED** from the boot values
     (−4.98, −1.09, +0.15) — that movement is the proof the online
     re-estimation ran while held.
3. **If hold is still off:** don't poke at it — just paste both status
   outputs back. The `still diag` line now shows exactly which gate
   is blocking (|a|mean vs 0.94–1.06, asd vs 0.020, gsd vs 2.0).
4. Regression spot-check: a slow ~90° turn and set-down should
   release the hold, settle near the new heading, and re-engage.
