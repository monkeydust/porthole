# Radar 360: hosted picture folders

The photo viewer can pull pictures from a folder on a web server
(`your.server.example`) instead of from the PC.

- **Address:** `https://radar.your-host.example/<folder>/` (sslip.io name, so no DNS record)
- **Files on the server:** `/opt/radar360/photos/<folder>/` holding the fitted 360x360 JPEGs and `index.json` (the list of file names)
- **Served by:** Caddy as static files; block `radar.your-host.example` in `/etc/caddy/Caddyfile`. No container, no port, no database, no environment file.
- **Access:** public, read-only, no directory listing. Do not publish private photos without adding authentication first.

## Publish or update a folder

    .venv\Scripts\python.exe tools\publish.py "C:\Pictures\Space"

This replaces the folder on the server with the local fitted pictures (spaces in the folder name become `-`). Uses the SSH key for `root@your.server.example`.

## Point the device at it

On `http://radar.local`, "Online folder": enter the address and press "Play from this folder"
(or `POST /source` with the address as the body; an empty body stops it).
The device re-reads `index.json` after each full pass, so new pictures appear without touching the device.

## Check

    curl -s -o NUL -w "%{http_code}" https://radar.your-host.example/Space/index.json

## Undo

Remove the `radar.your-host.example` block from the Caddyfile, `systemctl reload caddy`,
and delete `/opt/radar360`. A copy of the Caddyfile from before the block was added is at
`/etc/caddy/Caddyfile.bak-radar360`.
