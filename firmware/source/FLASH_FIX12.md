# SHADOW PRISM 241 — Fix 12 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

App: 1,562,864 bytes · MD5 `4a9f889a383005a9e84db9b5df6586bf`
Boot banner to confirm the flash took: `app_main start: SHADOW PRISM 241 fix12`

Baseline is fix11 — attitude, GPS auto-baud (locks at 115200), the
heading hold and everything else are unchanged. fix12 adds the two
features from the manual (see FEATURES_FIX12.md for the full spec):

## 1. Flight data recorder (side key "PWR", GPIO15)

- The SD card mounts at boot; `/flight_logs` is created on it.
  Top-left, below the date, the indicator reads **[SD RDY]**
  (or **[NO SD]** if the card is missing/unreadable — the PFD
  itself runs normally either way).
- **Single click** the side key → recording starts: the indicator
  switches to **[* REC]**, blinking red/white, and
  `FLIGHT_YYYYMMDD_HHMMSS.csv` is written at **10 Hz** with the
  19 columns from the manual (GPS position/alt/speed/course, HDOP
  and 2D/3D fix type from the GSA sentence, attitude, body-axis
  accelerations + G load, battery volts).
- **Click again** → the CSV is flushed and closed, the indicator
  returns to [SD RDY], and the firmware **automatically converts
  the flight to `FLIGHT_....kml`** (amber 3D-extruded track,
  green Takeoff / Start and red Touchdown / End placemarks with
  max altitude / max speed / point count).

## 2. Wi-Fi file manager

- **Hold the side key for 2 seconds** → the indicator shows green
  **WIFI: 192.168.4.1**, and a Wi-Fi hotspot appears:
  **SSID `My-Flight-Data`, password `12345678`**.
  (ESP-NOW reception pauses while the manager is on — it resumes
  when you switch it off. This is a ground function.)
- Connect the phone/computer to that hotspot and open
  **http://192.168.4.1** (or **http://amoled241.local**).
  The page shows live battery/GNSS/recorder/SD status and the
  flight-log list: select files → **Download Selected**,
  **Delete** (with a red confirmation), and **To KML** for any
  older CSV that has no KML yet.
- **Hold the side key 2 seconds again** → Wi-Fi off, back to
  normal PFD operation.

`status` on the console gains `sd:` / `rec:` / `wifi:` / `battery:`
lines.

## Acceptance checklist — please verify

**Recorder**
1. Boot: indicator shows **[SD RDY]** (card inserted). Console
   `status`: `sd: mounted=1` with sensible free MB,
   `rec: idle`, `battery:` showing a plausible voltage.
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
also cover steps 1–3: sd/rec/battery lines), plus a note on how
steps 4–6 went — and, if convenient, the downloaded CSV itself
so the KML conversion can be checked against real data.
