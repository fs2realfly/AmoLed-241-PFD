# fix14 — on-device track cleaning + EKF in the KML converter

## What changed

One change, in the CSV -> KML conversion (`kml.c`, plus the new
`kml_clean.c` module; the recorder's KML task stack grows
6144 -> 8192 for headroom). Everything else is fix13 as-is:
recording, Wi-Fi file manager, battery icon, heading hold,
altitude-source logic are untouched.

When a recording stops (or a "To KML" is run from the web file
manager), the converter now cleans the track on the board
before writing the KML — the same pipeline that was verified
off-line against the Python reference:

- no-fix / invalid rows are skipped (as before);
- **frozen runs deduplicated** — a held GPS fix repeated at
  10 Hz collapses to one point (real data had a 93 s run);
- **stay-point compression** — sub-4 m low-speed wander is
  dropped; this jitter is what made the heading spin in place
  at stops;
- **out-and-back spike removal** (detour-ratio test);
- **6-state EKF** (constant-velocity model) with innovation
  gating against wild fixes and a ZUPT zero-velocity update
  on frozen fixes;
- **de-spin pass** — steps turning >60 deg below 3 m/s are
  physically impossible and are removed.

The track line in the KML is now **green** (was amber). The
raw CSV on the card is never modified — cleaning lives only
in the generated KML. Existing KMLs are not re-converted;
only new recordings use the pipeline. The Touchdown
placemark gains a "Track points (cleaned): N" line, and the
serial log prints a `KML cleaned: ...` line with the counts
(jitter / spikes / gated / despin / spin before->after /
frozen runs).

Fallback: if the cleaning path cannot run (allocation
failure, or a recording with more than ~65 k unique fixes,
about 18 h at 1 Hz GPS), the converter silently falls back
to the pre-fix14 raw streaming conversion — the KML is
always produced, and a fallback KML is recognisable by its
amber line.

## Verification (host, device-identical source)

- Real flight data (2026-12-03 recorder file, fed as a
  19-column CSV): 21,634 rows -> 1,472 cleaned points,
  byte-for-byte the same track as the Python reference
  (0.00 m deviation); in-place spin steps 38 -> 1;
  12 frozen runs (longest 93 s), 184 jitter points and
  5 spikes removed, 0 gated.
- The existing host vectors (synthetic.csv, big.csv) still
  convert successfully and produce well-formed KML.

App size / MD5: see MD5SUMS in the archive package.

## Flash (app only, COM9, no erase)

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Check after flashing

- Record a drive with a few stops, stop recording, wait for
  [SD RDY] to return;
- Download the new .kml over Wi-Fi and open it in Google
  Earth: the track should be **green**, with no spinning at
  stops and visibly fewer points;
- The matching .csv must still be on the card, unchanged;
- If you capture the serial log, the `KML cleaned:` line
  after conversion shows the per-file counts.
