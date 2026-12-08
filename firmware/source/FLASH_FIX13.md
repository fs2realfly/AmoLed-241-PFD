# fix13 — battery icon + percentage next to the date

## What changed

One addition, in `pfd_ui.c` only (on top of fix12.6):

- A battery indicator now sits in the blank space to the right
  of the date on the top bar (Rick, 2026-11-29): outline icon
  with a fill bar whose width tracks the state of charge, the
  cap nub, and a percentage readout (e.g. `85%`).
- Data source is the fix12 battery sampler (`battery_get()`:
  ADC2 ch6 / GPIO17, x3 divider, 1 Hz, Li-ion knot table) — the
  same voltage/SOC the web status page and console already
  report, so all three agree.
- Colours follow the level: green above 50%, orange 21–50%,
  red at 20% and below (fill bar and percentage text alike).
  Before the first sample lands the icon shows empty with `--%`.
- The display updates only when the SOC value changes, through
  the existing label-timer path and text cache — no extra flush
  cost, so the fix12.4 display pipeline and FPS are untouched.
  Nothing else changed: recording, KML, Wi-Fi file manager,
  heading hold and the altitude-source logic are all as in
  fix12.6.

App: 1,566,448 bytes, MD5 `594e88a994aee7bf239a0fc3cd66a8c6`.

## Flash (app only, COM9, no erase)

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Check

- Top-left: right of the date you should see the battery icon
  and a percentage. On USB power it will read ~100%; on battery
  it follows the cell.
- Still open from fix12.6 (unchanged by this build): download
  `FLIGHT_20261127_061513.kml` directly in a browser (no cloud
  relay) and open it in Google Earth; one phone web
  download/delete spot-check.
