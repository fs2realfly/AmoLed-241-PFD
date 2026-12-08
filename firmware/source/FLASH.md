# Flashing Shadow Prism 241 — Phase 1 (V2 board, COM9)

Firmware for the **Waveshare ESP32-S3-Touch-AMOLED-2.41, hardware V2**.
Rick's board was identified as V2 (Rev2.0 silkscreen on the PCB / "V2"
QC label). **This package contains only the V2 build.** V1 hardware has
different display/touch reset wiring and must not use this package.

The board is on **COM9** on Rick's Windows PC. Close any serial monitor
before flashing so the port is free.

## Step 0 — back up the factory firmware first (do not skip)

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 read-flash 0x0 0x1000000 C:\amoled241-backup\factory-16mb.bin
```

(Create the folder first.) Verify the file is exactly **16,777,216
bytes**. This backup is the way back if anything goes wrong.

## Step 1 — flash (full set, in this folder)

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 shadow_prism_241.bin
```

Files in this package (verify sizes/MD5 if in doubt):

| File | Size | MD5 |
|---|---|---|
| bootloader.bin | 21,088 | 89093eeaf5858c64cbe5ca0155e596d3 |
| partition-table.bin | 3,072 | cb3debf156ba2d98fe45ca76d1af7970 |
| shadow_prism_241.bin | 1,191,952 | 7a4282df6c3eda318eeeb8adb7b5b614 |

## Step 2 — GPS wiring check (LC76G already wired — please verify)

The firmware expects the LC76G on the board's broken-out **UART
header** (not USB):

| Board | GPIO | LC76G |
|---|---|---|
| TX | GPIO43 | RX |
| RX | GPIO44 | TX |
| 3V3 | — | VCC |
| GND | — | GND |

9600 baud, 3.3 V logic on both sides. If your wiring uses different
pins, tell me which — the pins are one `#define` pair in the firmware.

## Step 3 — what you should see

1. Screen lights up in landscape with the PFD: blue GS/ALT tapes,
   attitude ball in the middle, HSI arc at the bottom. Top-left mode
   flag shows **DEMO** (baro data is simulated until an ESP-NOW sensor
   node exists — expected).
2. **Keep the board still for the first ~2 seconds** (gyro calibration),
   then tilt it: the attitude ball, pitch ladder and roll pointer should
   follow. Heading will wander slowly — normal (no magnetometer).
3. Top bar GPS field: with the LC76G connected it should change from
   "NO GPS" to "NO FIX n SAT" (indoors) and show real satellite counts
   near a window; UTC time appears once sentences arrive.
4. Touch: the −/+ buttons (bottom-left HDG, bottom-right QNH) respond;
   QNH changes move the altitude readouts.
5. Bottom-left corner shows an FPS counter (expect roughly 25–35).

## Step 4 — please send back

- A **photo** of the screen (straight-on). Especially: is the image the
  right way up and not mirrored? Do the four corners of the touch land
  where you tap (try the four −/+ buttons)?
- When you tilt the board: does pitch move the right way (nose up =
  horizon down)? Does roll follow the tilt direction?
- The serial **`status`** output: open COM9 at 115200 in a terminal
  (e.g. `python -m serial.tools.miniterm COM9 115200`), type `status`,
  paste the result here.

If the screen stays black: send the serial log from boot (same
terminal, press the board's RESET and copy the first ~40 lines).
