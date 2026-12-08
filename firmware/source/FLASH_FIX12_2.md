# SHADOW PRISM 241 — Fix 12.2 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,563,744 bytes · MD5 `8ceb9410dd8188e93d077d02c28a853b`
Boot banner to confirm the flash took:
`app_main start: SHADOW PRISM 241 fix12.2`

## Why fix12.2 exists

Rick's hardware finding: the side key (labelled PWR) is wired into the
board's hardware power-latch circuit as well as to GPIO15. fix12/12.1
used "hold the key for 2 s" to toggle the Wi-Fi file manager — but
holding the key for ~2 s makes the *hardware* cut power / reboot, so
the gesture fights the power circuit and loses. Short clicks never
reach the hardware threshold, which is why REC always worked.

## What fix12.2 changes (nothing else)

- The long-press gesture is **removed entirely**. No action can ever
  fire from holding the side key, however long, and a release after a
  long hold also does nothing.
- **Double-click** the side key now toggles the Wi-Fi file manager.
- A single click still toggles REC, but it now fires after a 350 ms
  double-click window expires — so REC starts/stops ~0.35 s after the
  click. That delay is expected, by design.
- A press held ≥ 800 ms is not a click: it cancels any pending
  single-click action and fires nothing.

Everything else — the fix12.1 console RAM fix, PSRAM task stacks, SD
free-space fix, recorder, KML conversion, Wi-Fi file manager, attitude,
GPS auto-baud, fix11 heading hold — is identical to fix12.1
(see FEATURES_FIX12.md, fix12.2 section).

## Acceptance checklist — please verify

1. Boot: runs through to the `pfd>` prompt with no reboot; banner
   reads `SHADOW PRISM 241 fix12.2`; indicator shows **[SD RDY]**.
2. **Double-click** the side key → **WIFI: 192.168.4.1** appears in
   green; a phone can join **My-Flight-Data** (password 12345678) and
   open http://192.168.4.1 (or http://amoled241.local).
3. **Double-click again** → Wi-Fi off, indicator back to [SD RDY].
4. **Single click** → REC starts (note the ~0.35 s delay is normal);
   single click again → REC stops, CSV closes and the .kml appears.
5. **Hold the side key for several seconds** → nothing happens on
   screen, and the board must **NOT** power off or reboot from the
   firmware's point of view (no new boot banner in the serial log
   caused by a long-press action).
