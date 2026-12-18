# Porthole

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
- Recovery built in: a build that fails to start rolls back to the stock firmware by itself.

## Layout

| Path | What |
| --- | --- |
| `viewer/` | The firmware (PlatformIO, ESP-IDF 5.4). Web page in `viewer/src/index.html`. |
| `dumper/` | One-off tool firmware that backs up the whole flash over Wi-Fi before anything is changed. |
| `server/` | The PC folder streamer (`photo_server.py`, Python + Pillow). |
| `tools/` | Switching between firmwares, fetching and fitting picture sets, publishing an online folder. |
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
