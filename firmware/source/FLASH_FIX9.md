# SHADOW PRISM 241 — Fix 9 (APP-ONLY update)

**Board:** Waveshare ESP32-S3-Touch-AMOLED-2.41 **V2 (Rev2.0)** · Windows port **COM9**

This package contains ONLY the application binary. Bootloader and partition
table stay as they are. **Do NOT erase anything.**

GPS only. Nothing about attitude, display, tapes or FPS changed in this
round.

## Where we stand — the wiring is innocent, the baud is the suspect

Your fix8 `status` pastes settled the wiring question for good: `bytes=`
climbs steadily (~88 bytes/second, 7807 → 11212 over ~40 s) while `gga=`
and `rmc=` stay at 0 forever. The module is powered, its TX reaches the
board's GPIO44, and bytes pour in — you were right about the plug. What
never happens is a single sentence passing the parser.

The parser itself was re-audited for this round. It is **already
talker-agnostic**: it accepts any 2-letter talker (GP, GN, GL, ...) and
matches the GGA/RMC formatter at a fixed position, so the LC76G's
`$GNGGA`/`$GNRMC` would parse fine — the only other gates are the
standard NMEA XOR checksum and ≥ 10 fields, both of which a healthy
LC76G stream satisfies. Clean sentences at 9600 baud **would** parse.
Since none ever do, the stream arriving at 9600 is almost certainly
garbled: **the module is very likely not actually running at 9600 baud**
(at the wrong baud the XOR checksum essentially never validates, which
is exactly the observed "bytes flow, zero sentences, forever").

Fix9 therefore attacks the baud question from both ends:

## 1. New console command: `gpsdump`

Type `gpsdump` at the `pfd>` prompt. It captures the next ~512 raw bytes
straight off the UART (a copy — the parser keeps running on the same
bytes) and prints them as text: printable ASCII as-is, CR/LF as line
breaks, anything non-printable as `.`. One paste of its output shows
exactly what the module is sending:

- Clean `$GNGGA,...` / `$GNRMC,...` lines → the stream is fine and the
  hunt moves back into the parser with the evidence in hand.
- Mostly dots and garbage fragments → wrong baud, case closed.

At the currently observed ~88 B/s the capture takes ~6 s (it gives up
after 12 s and prints whatever arrived).

## 2. Auto-baud scan

If no checksum-valid sentence has parsed within ~6 s of boot, the
firmware now steps the UART through **4800 → 38400 → 115200 → 9600**
(~6 s each, repeating) until the first valid sentence parses. Watch the
boot log for:

```
gps: trying 4800 baud
gps: locked at 4800 baud
```

Once locked, the scan stops permanently. The `gps:` line in `status`
now also shows **`baud=<n>`** — the rate currently in use (the locked
rate, once locked).

## Flash (app-only, from the folder containing the .bin)

```
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Please send back

1. Flash fix9, wait ~15 s (let the auto-baud scan run), then type
   **`gpsdump`** at the `pfd>` prompt and paste the whole output.
2. One **`status`** paste showing the `gps:` line — `bytes=`, `baud=`,
   `gga=`, `rmc=`. If the scan found the module's real baud, gga/rmc
   will be counting and `baud=` will name the winner.
