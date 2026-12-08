# SHADOW PRISM 241 — Fix 12.3 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,563,920 bytes · MD5 `6e07fd4bae31e749ab6214dcaf4a0f0a`
Boot banner to confirm the flash took:
`app_main start: SHADOW PRISM 241 fix12.3`

## Why fix12.3 exists

Rick's requirement: after a stop, [SD RDY] must mean *everything* is
finished. In fix12–12.2 the CSV was flushed+closed safely (that part
was already guaranteed and is unchanged), but the indicator returned
to [SD RDY] immediately while the KML conversion was still running
in the background.

## What fix12.3 changes (nothing else)

- While the post-stop KML conversion runs, the top-left indicator
  shows **[KML...]** in amber instead of [SD RDY]. It flips to
  [SD RDY] only when the conversion has finished — success or
  failure — so RDY on screen now means CSV *and* KML are both done.
  Indicator priority is now: Wi-Fi > REC > KML > NO SD > SD RDY.
- The console `status` rec line reports the same state:
  `rec: CONVERTING KML file=FLIGHT_....csv rows=N`.
- A conversion that fails (e.g. card error) still clears the state:
  the indicator leaves [KML...] and returns to [SD RDY] (or [NO SD]
  if the card is gone) — it can never get stuck on [KML...].

Everything else — the stop-path fflush/fclose guarantee, the
double-click gesture, the console RAM fix, PSRAM stacks, the SD
free-space fix, KML content, the Wi-Fi file manager, attitude, GPS
auto-baud, fix11 heading hold — is identical to fix12.2
(see FEATURES_FIX12.md, fix12.3 section).

## Acceptance checklist — please verify

1. Boot: runs through to the `pfd>` prompt with no reboot; banner
   reads `SHADOW PRISM 241 fix12.3`; indicator shows **[SD RDY]**.
2. **Single click** → REC starts (~0.35 s delay is normal). Record
   about 30 s.
3. **Single click** again → REC stops. The indicator must now show
   **[KML...]** (amber) — *not* [SD RDY].
4. Wait for the conversion: the indicator flips to **[SD RDY]** on
   its own, and the matching .kml is on the card — check it in the
   Wi-Fi file list (double-click the side key) or on a PC.
5. During step 3–4, run `status` in the serial console: the rec line
   reads `CONVERTING KML` while [KML...] is shown, and goes back to
   `idle` once [SD RDY] returns.
6. Regression spot-checks: double-click still toggles the Wi-Fi
   manager; holding the side key still does nothing and never
   reboots the board.
