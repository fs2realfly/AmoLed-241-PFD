# SHADOW PRISM 241 — Fix 12.4 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,564,240 bytes · MD5 `3b622450d727f0209d907145fc3097ed`
Boot banner to confirm the flash took:
`app_main start: SHADOW PRISM 241 fix12.4`
Boot log also confirms the smaller flush buffer:
`flush geometry 50-row strips x 1 bounce buffer(s)`

## Why fix12.4 exists — both fix12.3 failures, one root cause

**Failure 1 — the KML never converted.** Your log at REC stop:

```
REC stop: ...FLIGHT_20261127_065208.csv (123 rows) - converting to KML
W recorder: KML task spawn failed; convert from the web file manager instead
```

The KML conversion task is created with a plain `xTaskCreate`, which needs a
6,144-byte stack from **internal RAM** — and there wasn't one available. The
conversion simply never ran. (The indicator going straight back to [SD RDY]
was the fix12.3 rollback working as designed.)

**Failure 2 — double-clicking for Wi-Fi panicked the board.** Your log:

```
W wifi:alloc eb len=752 type=4 fail
W wifi:m f beacon l=224
Guru Meditation Error: Core 0 panic'ed (LoadProhibited)
```

The web-manager sequence itself was correct (ESP-NOW paused, mode switched
to sta+softAP) — then the Wi-Fi driver tried to allocate its 752-byte beacon
buffer, the allocation failed, and it dereferenced the NULL result. Again:
**internal RAM**, not logic.

**Root cause.** At boot the display takes a 100-row strip bounce buffer —
600 × 100 × 2 = **120,000 bytes** of internal DMA RAM — leaving only
~80 KB free before Wi-Fi, the SD/FAT layer and the task stacks take their
share. That buffer is the elephant in the internal pool both failures
needed room in.

## What fix12.4 changes (nothing else)

- **Flush strips 100 rows → 50 rows, one buffer** (60,000 B; falls back to
  25 rows if even that fails). Frees ~60 KB of internal RAM permanently.
  The total bytes pushed to the panel per frame are identical — only the
  chunk size changed — so the frame rate should be unaffected (<1 FPS).
  All display invariants (PSRAM frame buffer, DMA only from internal RAM,
  one transfer at a time) are unchanged.
- **KML task stack moved to PSRAM** (`xTaskCreateWithCaps`, same as the
  recorder/side-key/battery tasks since fix12.1). The conversion no longer
  competes for internal RAM at all.
- **New `mem:` diagnostics.** Console `status` now ends with
  `mem: internal free N B, largest block N B`, and the same two numbers
  are logged at the two former failure points (`mem before kml spawn:` /
  `mem before radio restart:`), so the headroom is visible in the log.

Everything else — the double-click gesture, the [KML...] indicator
semantics, the stop-path fflush/fclose guarantee, the non-fatal console,
SD info, KML content, the web file manager, attitude, GPS auto-baud,
fix11 heading hold — is identical to fix12.3.

## Checklist

1. **KML conversion:** record ~1 minute → single-click stop.
   - Indicator shows **[* REC]** → **[KML...]** for a few seconds →
     **[SD RDY]**. It must NOT jump straight to [SD RDY].
   - Log shows `KML written: ...` and must NOT contain
     `KML task spawn failed`.
   - The matching `.kml` file is on the card / in the web file list,
     next to the `.csv`.
2. **Wi-Fi file manager:** double-click the side key.
   - Log shows `mem before radio restart: ...` then
     `Wi-Fi file manager ON: AP "My-Flight-Data"` — **no panic, no reboot**.
   - Phone joins **My-Flight-Data** (password 12345678), page loads at
     http://192.168.4.1 or http://amoled241.local — live status, file
     list, download, To KML and delete (red confirm) all work.
   - Double-click again → Wi-Fi off, ESP-NOW receiver resumes.
3. **Status paste:** run `status` once on the console and paste the whole
   output back — the new `mem:` line puts the internal-RAM headroom on
   record, and the same paste covers the still-open fix11 heading check
   if the two `attitude:` lines come ~60 s apart with the board
   untouched.
4. **Regression spot-check:** on-screen FPS should still read ~15
   (the flush change is expected to cost <1 FPS). Attitude, GPS fix,
   touch QNH/HDG buttons as before.
