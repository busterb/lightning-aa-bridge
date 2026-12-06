# Traccar for the truck's live position

Runs Traccar and Caddy on a small Debian VPS (1 vCPU, 1 GB RAM is enough). Only `https://<TRACCAR_HOST>/` is public and it only reaches Traccar's
OsmAnd position port; the web UI is bound to the VPS's loopback.

1. DNS: an A (and AAAA) record `TRACCAR_HOST` -> the VPS. Open TCP 80 and 443 in the VPS firewall (with ufw: `sudo ufw allow 80/tcp && sudo ufw allow 443/tcp`; Docker's published ports bypass ufw on IPv4 but not on IPv6, so without these IPv6 clients time out); nothing else besides ssh.
2. On the VPS: install Docker (`apt install docker.io docker-compose-v2`), copy this directory, then
   `echo TRACCAR_HOST=traccar.example.com > .env && docker compose up -d`.
3. Web UI over an ssh tunnel: `ssh -L 8082:127.0.0.1:8082 <vps>`, open http://127.0.0.1:8082 and register. The first account becomes the administrator.
   After that, turn registration off in Server settings.
4. Add a device with a long random identifier (`openssl rand -hex 16`): that identifier is the only secret of the OsmAnd protocol (no password).
5. On the Pi, `/etc/aa-bridge/telemetry.conf`: `live_url=https://traccar.example.com/` and `live_id=<the identifier>`, plus the `ssids` allowlist.
