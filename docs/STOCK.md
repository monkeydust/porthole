# Working with the stock firmware

Notes from setting Porthole up on a Radar 360 running stock firmware **0.4.51**. Other versions
were not tested; check each point on your device before relying on it.

## The device

- Model `radar21en`: ESP32-S3 with 16 MB flash and 8 MB octal PSRAM, 360x360 round LCD.
- No secure boot, no flash encryption, no firmware signature.
- USB-C is power only. Serial needs soldering to pads, which this project avoids.
- The stock firmware answers on port 80 at `radar.local`. Name lookup can take a few seconds;
  use the IP address for anything with a short timeout.

## Flash layout

Read from the device by the backup tool (`GET /` on it). `viewer/partitions.csv` mirrors this
for the build only; it is never written to the device.

| Name | Offset | Size | Notes |
| --- | --- | --- | --- |
| nvs | 0x9000 | 0x6000 | Settings, shared by both firmwares |
| otadata | 0xF000 | 0x2000 | Which slot boots |
| phy_init | 0x11000 | 0x1000 | |
| ota_0 | 0x20000 | 0x500000 | Firmware slot |
| ota_1 | 0x520000 | 0x500000 | Firmware slot |
| storage | 0xA20000 | 0x5E0000 | LittleFS; Porthole keeps photos in `/photos` |

If your table differs, stop: the viewer's storage and slot assumptions would be wrong.

## Stock web API used here

- `GET /api/status`: version, model, uptime, image hash. Porthole's tools use this to tell stock
  from the viewer (the viewer answers `GET /api/state` instead).
- `POST /api/config` with a JSON body changes settings. Send `{"ota_auto_update": false}` to turn
  off the automatic update check. Do this first: an automatic update would be written to the
  spare slot, which is where Porthole lives.
- `POST /api/ota` with the raw `.bin` as the body and `Content-Type: application/octet-stream`
  installs a firmware image. It accepts an image when:
  - the image's project name is `radar21en` (set by `project(radar21en)` in `CMakeLists.txt`);
  - it is no larger than 0x500000 bytes.
  It refuses uploads for roughly the first 40 seconds after starting, until its own start-up
  checks pass; retry until it returns 200. It then restarts into the new image.

## The two slots, and why recovery works

- The stock updater always writes the slot it is **not** running from. So uploading through
  stock can never overwrite stock.
- An image installed this way starts as "pending". If it crashes or the device loses power
  before the image is marked good, the bootloader goes back to the previous slot, which is stock.
  In the viewer, "Keep this firmware" (`POST /keep`) marks it good.
- The viewer's `POST /boot-other` restarts into the other slot (stock). Getting back needs the
  viewer uploaded again through stock: `tools/switch.ps1 photos` does both directions.
- The viewer's own `POST /ota` writes the slot the viewer is not running from, which is the
  stock slot. Never use it unless you mean to replace stock.

## Wi-Fi credentials

Stock does not use ESP-IDF's own Wi-Fi storage. It keeps its settings in NVS namespace
`radar_cfg`, key `settings`, a 1072-byte blob: network name at offset 8 (33 bytes), password at
offset 41 (65 bytes), hostname at offset 106. The viewer reads these when it starts, so no
credentials are in the source. `tools/nvs_keys.py` and `tools/settings_layout.py` inspect a dump
with values masked.

If the viewer cannot join (for example the layout changed in another stock version), it opens
its own hotspot `radar-photos` (password in `viewer/src/net.c`) and serves the same page at
`192.168.4.1`. From there "Switch to radar" still gets you back.

## Backing up with `dumper/`

`dumper/` is a small firmware that serves the flash over HTTP. Build it, upload it through the
stock updater, and:

- It does not join your Wi-Fi. Connect the PC's Wi-Fi to its hotspot `radar-backup` (password in
  `dumper/src/main.c`) and use `192.168.4.1`. The PC is off your normal network while you do this.
- The screen keeps its last picture, because the tool does not drive the display. That is normal.
- `GET /` lists the partitions and which slot is which.
- `GET /flash?off=0&len=0x1000000` downloads the whole flash. Download it twice and compare the
  files; identical copies are the integrity check.
- `GET /sha` is **not reliable** (the first 8 bytes of its answer are zero). Don't use it.
- `POST /boot-other` returns to stock. Stock should report healthy within about a minute.

Then check the backup offline:

    python tools/extract_app.py backup/radar_full_16MB.bin backup

It reports each slot's project, version and whether its stored hash matches, and saves the stock
app image: the file to upload if you ever need to put stock back.

The backup contains your Wi-Fi password and any API keys the device holds. Keep it out of git
and out of anything you share.
