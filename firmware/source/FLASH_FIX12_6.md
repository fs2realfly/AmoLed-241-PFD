# fix12.6 — /download Content-Length hardening

## Why

A KML downloaded through the web file manager reached the PC via
a cloud relay (Baidu Netdisk download folder) and Google Earth
rejected it at line 1, column 0. Inspection of the corrupted
file showed it was not KML at all for its first ~256 KB — it
contained repeated `/api/list` JSON with HTTP chunk-size framing
visible, an `/api/status` response inside a raw IP packet, mDNS
scraps and pointer dumps; only the last ~430 bytes were genuine
KML. The board's KML generator was re-validated on a PC at the
same scale (10,045 rows → 272,732-byte KML, well-formed XML), so
the file on the card is good — the corruption happened in the
transfer chain. Our contributing factor: `/download` streamed
with bare chunked transfer encoding and no Content-Length,
which browsers tolerate but download managers/accelerators and
cloud relays often mishandle, and which gives the client no
size to verify against.

fix12.6 makes `/download` answer with an explicit
`Content-Length` header and a raw, un-chunked body (the file is
staged in PSRAM and sent in one verified send; a per-download
log line records name, size, bytes sent and result). Nothing
else changed.

## Flash (app only, COM9, no erase)

```bat
python -m esptool --chip esp32s3 --port COM9 --baud 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x10000 shadow_prism_241.bin
```

## Decisive verification

1. Flash fix12.6, open the Wi-Fi file manager (double-click the
   side key, join `My-Flight-Data`).
2. Re-download the SAME file, `FLIGHT_20261127_061513.kml` — it
   is still on the card — **directly with a desktop or phone
   browser, in one step. No Baidu Netdisk, no download
   accelerator, no relay of any kind.**
3. Open the downloaded file in Google Earth.
   Expected: the flight track displays.

Fallback isolation test (if the direct download still fails):
take the card out, read `FLIGHT_20261127_061513.kml` off it with
a card reader, and open that copy in Google Earth. If the
card-reader copy opens, the file on the card is intact and the
remaining fault is in the transfer path, not the board.
