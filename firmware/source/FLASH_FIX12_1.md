# SHADOW PRISM 241 — Fix 12.1 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,563,424 bytes · MD5 `bf8674842b0d082a3a3dfae6632b986e`
Boot banner to confirm the flash took: `app_main start: SHADOW PRISM 241 fix12.1`

## What was wrong in fix12

fix12 itself was fine — battery ADC, SD mount, recorder, Wi-Fi manager and
the first LVGL frame all came up — but the board then **reboot-looped**.
The very last boot step, starting the USB serial console (`pfd>` prompt),
failed: creating the console's REPL task needs an 8192-byte stack of
*internal* RAM, and fix12's new components (FATFS/SDMMC, HTTP server,
mDNS, plus three new task stacks) had eaten the headroom that fix10/fix11
used to leave. The console start was guarded by `ESP_ERROR_CHECK`, so the
failure aborted the boot — every time.

## What fix12.1 changes (nothing else)

1. The console REPL task now uses a 4096-byte stack, and console startup
   can **never abort the boot** again: if REPL creation ever fails, the
   error is logged and the PFD keeps running without the console.
2. The three new low-rate tasks (recorder, side key, battery) now run on
   PSRAM stacks, handing their internal RAM back to the console and the
   display buffers.
3. `status` / boot log SD free space is real now. fix12 printed
   "0 MB free" for a healthy card because the IDF FATFS layer does not
   implement `statvfs` at all; the value now comes from the supported
   `esp_vfs_fat_info()` (FatFs `f_getfree`).

Everything else — recorder, KML conversion, Wi-Fi file manager, attitude,
GPS auto-baud, fix11 heading hold — is identical to fix12
(see FEATURES_FIX12.md).

## Acceptance checklist — please verify

**Boot (new in 12.1)**
0. Boot with the serial monitor attached: the boot runs through to the
   **`pfd>` prompt with no reboot**, and the banner reads
   `SHADOW PRISM 241 fix12.1`. In `status`, the `sd:` line shows a
   **plausible free MB** (a nearly empty 64 GB card should read
   ~60,000 MB free), not 0.

**Recorder**
1. Boot: indicator shows **[SD RDY]** (card inserted). Console
   `status`: `sd: mounted=1`, `rec: idle`, `battery:` showing a
   plausible voltage.
2. Click the side key once → **[* REC]** blinking; wait ~30 s;
   click again → back to **[SD RDY]**.
3. `status` after the flight: `rec: idle file=FLIGHT_....csv
   rows=~300` (10 Hz × 30 s).

**Wi-Fi manager**
4. Hold the side key 2 s → **WIFI: 192.168.4.1** in green.
   Join **My-Flight-Data** (password 12345678) with a phone,
   open http://192.168.4.1 — the status chips and the file list
   load, and the flight from step 2 appears **with its .kml**.
5. Download the CSV (check the 19-column header and 10 Hz rows),
   try **To KML** on any older CSV without one, and delete a
   throwaway file via the red confirmation dialog.
6. Hold the side key 2 s again → Wi-Fi off, indicator back to
   [SD RDY]; GPS/ESP-NOW behave as before.

**fix11 (carried over)**
7. Board untouched on the table: two `status` pastes **60 s
   apart** — the `attitude:` headings should agree within ±1°
   and the `heading hold:` line should read ACTIVE.

**Please send back:** the two `status` pastes from step 7 (they
also cover steps 0–3: sd/rec/battery lines), plus a note on how
steps 4–6 went — and, if convenient, the downloaded CSV itself
so the KML conversion can be checked against real data.
