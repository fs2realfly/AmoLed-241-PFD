# fix12 boot-loop triage (2026-11-27 ~02:35 UTC, prepared during the live thread)

## Situation
- Rick flashed fix12 (app-only, 0x10000, COM9) with the exact command from
  FLASH_FIX12.md. Board now reboots continuously, on USB and on battery alone.
- Main agent already asked (02:32 UTC) for one full boot log via miniterm + RST.
  **The log is still the decider.** This note is the pre-read for when it lands.

## Already ruled out (checked 02:33–02:35 UTC)
1. **Wrong file / wrong offset**: verified. `shadow_prism_241.bin` in the zip is
   1,562,864 bytes, MD5 `4a9f889a383005a9e84db9b5df6586bf`, contains the fix12
   banner, `SD RDY`, `flight_logs`, `My-Flight-Data` strings. The command Rick
   ran matches FLASH_FIX12.md exactly. Partition factory is 8 MB, app fits.
2. **SD slot d1/d3 leftover pins**: `sdcard.c` leaves d1/d2/d3 at the ESP32-S3
   defaults (d1=GPIO4 — same pin as SD CLK, d3=GPIO13 — LCD QSPI D2). Checked
   against IDF v6.0.1 `sd_host_sdmmc.c`: in 1-bit mode the driver never
   configures d1/d2/d3 and never pulls them up (all guarded by width>=4), and
   only saves them. So this is **NOT the reboot cause** — but it is still a
   latent trap: set d1/d2/d3 to `GPIO_NUM_NC` in fix12.1 for hygiene.
3. **Battery ADC2 + Wi-Fi**: IDF v6 oneshot driver has no Wi-Fi exclusion for
   ADC2 (reads can time out while the radio is busy, never abort). `battery.c`
   handles read failure by retry + hold-last-value. Not a fatal path.
4. **webmgr at boot**: `webmgr_init()` only logs; AP/HTTP/mDNS start only on a
   2 s side-key hold. Cannot crash a fresh boot.
5. **recorder_init / GSA parse**: `recorder_init()` only creates two tasks and
   returns OK; GSA parsing in `gps.c` is bounds-gated (`n >= 18`, fields array
   is 20). `sensors_get_accel_aircraft()` only mirrors already-written floats.
6. **fix11 heading-hold code** (`sensors_task` window/stddev): read in full —
   no division by zero (all divisions by WIN=100 or guarded counts), no OOB
   ring-buffer indexing, variance compared, never sqrt'd. No smoking gun.
   Note fix11 itself was **never flashed/validated on hardware** before fix12
   was built on top of it, so it stays a (less likely) suspect.
7. **New inits are non-fatal by design**: `battery_init()` / `sdcard_init()`
   failures only log warnings in `main.c`; only `recorder_init()` /
   `webmgr_init()` are ESP_ERROR_CHECK'd and both always return ESP_OK.

## What the log will show — read it this way
- Last log line before the reset tells which init/task died:
  - dies before `battery ADC up` → battery_init (ADC2/cali).
  - dies at/after `SD mounted` or during mount, or no `app_main start` banner
    repeats with `rst:0x...` + brownout text → SD mount / power.
  - `Guru Meditation` / `LoadProhibited` / `abort()` with a backtrace →
    decode the PC: if in `sensors_task`/`imu_read` → fix11 path; if in
    `sdmmc`/`ff` → SD path; if `Task watchdog` → a task starving (check
    which task is named).
  - `rst:0x1 (POWERON)` / brownout detector lines repeating with almost no
    app log → power/brownout, not a software crash (SD inrush on battery
    is the prime suspect there).
- The `reset reason` printed in the fix12 banner (`app_main start: ...
  reset reason N`) is also useful: 1=power-on, 3=software reset,
  4=watchdog, etc.

## Quick isolation test (no serial tools needed, 30 s)
Power off, **remove the MicroSD card**, power on:
- Boots normally → crash is in the SD path (mount or card/power inrush).
  Fix direction: fix12.1 with SD mount deferred/guarded + d1/d2/d3 = NC,
  and/or try another card / lower SD clock.
- Still loops with no card → crash is in the new boot code (battery ADC,
  recorder/side-key tasks, or fix11 sensors_task) — the serial log is then
  the only way to pin it; do not guess further.
Either way, rollback to fix11 stays available (same esptool command with
`shadow-prism-241-app-fix11.zip`'s bin at 0x10000, no erase).

## fix12.1 draft (build only once the log / card test points at a cause)
- `sdcard.c`: set `slot.d1/slot.d2/slot.d3 = GPIO_NUM_NC`; keep width=1.
- Consider: move `sdcard_init()` after the UI is up, or mount in a task
  with a timeout, so a hanging mount cannot wedge boot.
- Do NOT ship a fix12.1 that only contains the pin cleanup and claim it
  fixes the reboot — the IDF source check above says it does not.
