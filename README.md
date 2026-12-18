# Porthole

<p align="center"><img src="docs/demo.gif" width="360" alt="A Radar 360 running Porthole in demo mode: the Whirlpool Galaxy, then the Horsehead Nebula and the Milky Way centre, each introduced by its name"></p>

A photo-frame firmware for the GeekMagic **Radar 360** (model `radar21en`: ESP32-S3, 16 MB flash,
8 MB PSRAM, 360x360 round LCD). The little round screen becomes a porthole onto whatever you
point it at: planets, nebulae, paintings, your own photos.

It installs **alongside** the stock radar firmware, not over it. The device has two firmware
slots; Porthole lives in the spare one and the stock firmware stays untouched, so you can switch
back at any time over Wi-Fi. No soldering or serial cable is needed.

## What it does

- **Three picture sources**, shown clearly on the device's web page:
  - photos stored on the device, uploaded from the browser, each with its own zoom and centre point;
  - a folder on a PC, streamed by a small program that only makes outbound connections;
  - an online folder, fetched by the device itself over HTTPS.
- **Live framing editor**: drag, pinch or scroll in the browser and the screen follows.
- **Name card**: press the button on the back and the picture's name appears over the dimmed
  picture, wrapped to fit the round screen, scrolling if it is long. The picture then gets extra time.
- **Now playing** card on the web page with the name and source.
- **Demo mode**, started from the web page: each picture's name for 2 seconds, then the picture
  for 3, then the next. Made for filming the device.
- Recovery built in: a build that fails to start rolls back to the stock firmware by itself.

## Set it up with Claude

The whole setup can be done by [Claude Code](https://claude.com/claude-code) from a PC on the same
Wi-Fi as the device. Open Claude Code in an empty folder and paste this; it fetches the project
itself:

```text
I have a GeekMagic Radar 360 (model radar21en, ESP32-S3, 360x360 round LCD) on my Wi-Fi, running
its stock radar firmware. Clone https://github.com/monkeydust/porthole into this folder and work
inside it. Using that project (Porthole), set the device up as a photo frame that runs alongside
the stock firmware. Read README.md, docs/STOCK.md and DEPLOYMENT.md first, then work through the steps
below in order, checking each one before moving on and telling me plainly what you found.

Rules that apply throughout:
- Wi-Fi only. No soldering, no serial cable.
- Never overwrite the stock firmware's slot. Install the viewer only through the stock updater
  (tools/switch.ps1 photos), never through the viewer's own /ota endpoint.
- Never print, commit or send anywhere my Wi-Fi password or any keys found on the device. Keep
  the backup/ folder out of git.
- Do not change firewall rules or router settings. If something is blocked, tell me and design
  around it.
- Ask me before anything that cannot be undone over Wi-Fi.

Steps:
1. Find the device. Try radar.local, otherwise ask me for its address. Confirm it answers as the
   stock firmware (GET /api/status) and note its version and model. If the model is not
   radar21en, stop and tell me. If the version is not 0.4.51, tell me: docs/STOCK.md was written
   against that version, so treat its details as things to check, not facts.
2. Set up the tools: a Python virtual environment in .venv with platformio and pillow.
3. Turn off the stock firmware's automatic update check (docs/STOCK.md says how), so it cannot
   overwrite the spare slot. Read the setting back to confirm.
4. Back up before changing anything, following docs/STOCK.md. Build dumper/, upload it through
   the stock updater, and reach it through its own hotspot (warn me first: the PC leaves my
   normal Wi-Fi while connected to it). Check that the partition table it reports matches
   viewer/partitions.csv; if not, boot back to stock and stop. Download the full 16 MB flash
   twice, confirm the two copies are identical, and save them under backup/. Boot back to stock
   and confirm it is healthy. Then run tools/extract_app.py on the backup and confirm the stock
   image's stored hash matches. While the backup tool runs the screen freezes on its last
   picture; that is expected. Do not use the tool's /sha endpoint.
5. Build viewer/ and install it with tools/switch.ps1 photos (PowerShell; pass -Device <ip> if
   radar.local is not found). Confirm the viewer is running from the spare slot, the stock
   firmware is still intact in the other slot, the device joined my Wi-Fi using the credentials
   the stock firmware saved, and storage mounted. If it did not join, it will be on its own
   hotspot (docs/STOCK.md); switch back to radar from there and tell me.
6. Ask me to look at the screen: with no photos it shows a test pattern whose arrow should point
   up and whose squares should read red, green, blue. Fix the rotation setting if not.
7. Prove the round trip: switch to radar and back to photos with tools/switch.ps1, and confirm
   both work. If a new build ever fails to start, the device returns to stock by itself.
8. Ask me which picture sources I want, then set up the ones I choose:
   - On the device: I upload photos at http://radar.local and frame them there.
   - PC folder: run server/photo_server.py, with its parent folder set to a folder I name. It
     must only ever offer folders inside that parent.
   - Online folder: fetch, review, fit and publish a picture set (tools/fetch_nasa.py,
     tools/contact_sheet.py, tools/fit_set.py, tools/round_sheet.py, tools/publish.py). I will
     tell you where to host it; DEPLOYMENT.md covers the server side and tools/publish.json
     holds the addresses. The folder is public, so
     only publish pictures that can be public. Look at every candidate picture yourself, drop
     charts, logos and anything off-topic, and name each file for what it shows, because the
     file name is what appears on the screen.
9. Check the name card: trigger it with POST /info, read the screen back with
   tools/screen_grab.py, and show me that the name fits. Then ask me to press the button on the back.
10. Finish by telling me: which firmware is in which slot, where the backup is, which source is
    playing, and that the viewer survives a power cut only after I press "Keep this firmware".
    Do not press it for me.
```

Claude will need your go-ahead at a few points (the first upload to the device, and anything it
cannot undo). The backup step is what makes the rest safe, so don't let it be skipped.

What you need: a PC with Wi-Fi on the same network as the device, Python 3.10 or newer, and
PowerShell (built into Windows; `pwsh` on macOS and Linux, where `curl.exe` in
`tools/switch.ps1` becomes `curl`). This has been done once, on Windows, against stock firmware
0.4.51. [docs/STOCK.md](docs/STOCK.md) records what was learned about the stock firmware.

## Layout

| Path | What |
| --- | --- |
| `viewer/` | The firmware (PlatformIO, ESP-IDF 5.4). Web page in `viewer/src/index.html`. |
| `dumper/` | One-off tool firmware that backs up the whole flash over Wi-Fi before anything is changed. |
| `server/` | The PC folder streamer (`photo_server.py`, Python + Pillow). |
| `tools/` | Switching between firmwares, checking a backup, fetching and fitting picture sets, publishing an online folder. |
| `docs/STOCK.md` | The stock firmware's update API, flash layout, recovery behaviour and backup procedure. |
| `DEPLOYMENT.md` | How the online folder is hosted. |

## Build and install

    cd viewer
    pio run
    ..\tools\switch.ps1 photos     # uploads through the stock updater, into the spare slot
    ..\tools\switch.ps1 radar      # back to the stock firmware

Always install through `switch.ps1`. The viewer's own `/ota` endpoint writes the *other* slot,
which is where the stock firmware lives.

The firmware reads the Wi-Fi name and password the stock firmware already saved on the device;
none are stored in this repository. Take a backup with `dumper/` first, and keep it out of git:
it contains your Wi-Fi password.

## Picture sets

`tools/fetch_nasa.py` and `tools/fetch_sets.py` download candidates from NASA's image library and
Wikimedia Commons, `tools/contact_sheet.py` makes a sheet to review them, `tools/fit_set.py` fits
the chosen ones to 360x360, and `tools/publish.py` uploads a fitted folder for the device to pull.
No pictures are kept in this repository.

## Credits

- Display initialisation sequence from the MIT-licensed [PV2KSM radar360 firmware](https://github.com/PV2KSM/radar360-pv2ksm); pin and button details cross-checked with [esphome-geekmagic-radar-360](https://github.com/scottbambrick/esphome-geekmagic-radar-360).
- On-screen type is Aileron (CC0), rasterised by `tools/make_font.py`.
- JPEG decoding by Espressif's `esp_jpeg`; storage by `joltwallet/littlefs`.

This is a personal project and is not affiliated with GeekMagic.
