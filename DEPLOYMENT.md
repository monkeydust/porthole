# Radar 360: hosted picture folders

The photo viewer can pull pictures from a folder on a web server instead of from the PC.
The addresses below are placeholders; yours go in `tools/publish.json`.

- **Address:** `https://radar.your-host.example/<folder>/` (sslip.io name, so no DNS record)
- **Files on the server:** `/opt/radar360/photos/<folder>/` holding the fitted 360x360 JPEGs and `index.json` (the list of file names)
- **Served by:** Caddy as static files; block `radar.your-host.example` in `/etc/caddy/Caddyfile`. No container, no port, no database, no environment file.
- **Access:** public, read-only, no directory listing. Do not publish private photos without adding authentication first.

## First-time server setup (any server running Caddy)

1. Pick a hostname that points at the server. With no DNS record to hand, `<name>.<ip-with-dashes>.sslip.io` works.
2. Create the folder: `mkdir -p /opt/radar360/photos`.
3. Append this block to `/etc/caddy/Caddyfile`, leaving the existing blocks alone:

       radar.<your-host> {
           root * /opt/radar360/photos
           header Cache-Control "no-cache"
           file_server
       }

   There is no `browse`, so folders are not listed.
4. Check before applying: `caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile`, then `systemctl reload caddy`.
5. Create `tools/publish.json` with your `host`, `remote` and `site` (the top of `tools/publish.py` shows the shape). It is kept out of git.

Caddy fetches the certificate on the first request. The device checks it against its built-in list of authorities, so use a real certificate (Let's Encrypt), not a self-signed one.

## Publish or update a folder

    .venv\Scripts\python.exe tools\publish.py "C:\Pictures\Space"

This replaces the folder on the server with the local fitted pictures (spaces in the folder name become `-`). Uses the SSH key for the host in `tools/publish.json`.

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
