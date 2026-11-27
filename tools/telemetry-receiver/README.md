# Telemetry receiver (reference)

A small server for the bridge's store-and-forward telemetry. The Pi spools finished trips, charge sessions, GPS tracks and events as JSON files and
`scripts/aa-bridge-upload.sh` posts them here when its USB Wi-Fi adapter joins an allowlisted network. Standard library Python only.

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
| 401, 403 | token refused | keeps everything, retries in an hour (never discards data over a bad token) |
| 408, 429, 5xx, no answer | try later | keeps it, backs off 60 s doubling to 1 h |
| other 4xx (400, 413, 415 ...) | the document itself is the problem | moves it to `spool/bad/` and carries on |

Every document has `v` (1), `id` (unique, the idempotency key), `kind` (`trip` | `charge` | `track` | `event`), `device`, `boot_id`, and SI units.
Unknown values are `null`, never invented. The Pi has no clock battery, so `wall_start`/`wall_end` are `null` until its clock was believable; `wall_est: true`
marks a start derived from the end. `truncated: true` means power was cut while the record was open; `sign_suspect: true` means the energy numbers look backwards
(the sign convention of the pack current is not yet verified on a real truck). `track` documents carry `trip_id`, `chunk`/`chunks` and `points`
(columns `t_s, lat, lon, alt_m, kph, heading`; at most 2000 points each, about one point every 2 s). Files are stored as `<data>/<kind>/<id>.json`.

The receiver never logs request bodies or the Authorization header (locations and the token stay out of its log).
