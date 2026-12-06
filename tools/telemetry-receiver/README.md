# Telemetry receiver (reference)

A small server for the bridge's store-and-forward telemetry. The Pi queues finished trips (with their GPS track) and charge sessions in a SQLite file and
`scripts/aa-bridge-upload.py` posts them here when its USB Wi-Fi adapter joins an allowlisted network. Standard library Python only.

```
AA_RECEIVER_TOKEN=$(openssl rand -hex 24) ./receiver.py --data /srv/aa-bridge --port 8099
```
It listens on 127.0.0.1 and speaks plain HTTP: put your web server's TLS in front of it. The bridge refuses non-https URLs and never turns certificate
checking off. Example nginx location:

```
location /aa-bridge/ { proxy_pass http://127.0.0.1:8099/; client_max_body_size 8m; }
```
then `url=https://your.host/aa-bridge` in the Pi's `/etc/aa-bridge/telemetry.conf` (see `systemd/telemetry.conf.example`).

## Protocol v1

`POST <url>/v1/ingest`, `Content-Type: application/json`, `Authorization: Bearer <token>`, `Idempotency-Key: <the document's id>`, body = one JSON document.

| Answer | Meaning | Bridge does |
|---|---|---|
| 200 | stored | deletes its copy |
| 409 | that id is already stored | deletes its copy |
| 400, 422 | the document itself is the problem | marks it rejected (`up=2`, never retried) and carries on |
| anything else (401, 403, 404, 413, 429, 5xx, redirects, no answer) | the setup or the server has a problem, not the data | keeps everything and stops; the next timer run retries (a wrong URL or token never strands data) |

Every document has `v` (1), `id` (unique, the idempotency key), `kind` (`trip` | `charge`), `device`, `boot_id`, and SI units.
Unknown values are `null`, never invented. The Pi has no clock battery, so `wall_start`/`wall_end` are `null` until its clock was believable; `wall_est: true`
marks a start derived from the end. `truncated: true` means power was cut while the record was open; `sign_suspect: true` means the energy numbers look backwards
(the sign convention of the pack current is not yet verified on a real truck). A `trip` carries its GPS track as `data.track` (`columns` = `t_s, lat, lon, alt_m, kph, heading` and `points`, about one every 2 s) unless the Pi has
`include_track=0`. Files are stored as `<data>/<kind>/<id>.json`.

The receiver never logs request bodies or the Authorization header (locations and the token stay out of its log).
