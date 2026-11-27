#!/bin/bash
# aa-bridge-upload.sh -- send the spooled trip/charge/track/event JSON files to the user's server. Separate from the bridge on purpose: the bridge has no
# network code, the Pi is powered off with the truck at any moment, and an upload that fails must never touch Android Auto.
#
# Runs from a systemd timer and from the NetworkManager dispatcher (when the USB Wi-Fi adapter connects). It does nothing unless ALL of these hold:
#   * /etc/aa-bridge/telemetry.conf exists, has url= and token=, and does not say pause=1
#   * the adapter (iface=, default wlan1) is connected to an SSID listed in ssids= (an allowlist: empty/missing means "never")
#   * no Android Auto session is running (the phone is connected), unless upload_during_session=1
#   * no other copy of this script is running, and the backoff from an earlier failure has expired
# Per file: POST <url>/v1/ingest with Authorization: Bearer <token> and Idempotency-Key: <the record id>. 2xx or 409 (already stored) -> delete the file;
# 401/403/408/429/5xx/network error -> keep it, stop this run, back off (60 s doubling to 1 h); any other 4xx -> move to spool/bad/ and carry on.
# TLS verification is never disabled. The URL must be https:// (plain http only for 127.0.0.1/localhost/[::1], for testing). The token is never logged.
#
# For tests every external command and path can be redirected: AA_TELEMETRY_CONF AA_SPOOL_DIR AA_STATUS_FILE AA_LOG AA_CURL AA_NMCLI AA_NOW (epoch seconds).
set -u
CONF=${AA_TELEMETRY_CONF:-/etc/aa-bridge/telemetry.conf}
MAIN_CONF=${AA_MAIN_CONF:-/etc/aa-bridge/aa-bridge.conf}
CURL=${AA_CURL:-curl}; NMCLI=${AA_NMCLI:-nmcli}
STATUS=${AA_STATUS_FILE:-/run/aa-bridge/status.json}
LOG=${AA_LOG:-/var/log/aa-bridge-upload.log}
now() { if [ -n "${AA_NOW:-}" ]; then echo "$AA_NOW"; else date +%s; fi; }
log() { printf '%s %s\n' "$(date '+%F %T')" "$*" >>"$LOG" 2>/dev/null || true; }

conf() { [ -f "$CONF" ] && sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$CONF" | head -1 | tr -d '\r' | sed 's/[[:space:]]*$//'; }
mainconf() { [ -f "$MAIN_CONF" ] && sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$MAIN_CONF" | head -1 | tr -d '\r'; }

[ -f "$CONF" ] || exit 0                                  # telemetry was never configured: stay silent
URL=$(conf url); TOKEN=$(conf token); IFACE=$(conf iface); IFACE=${IFACE:-wlan1}
SSIDS=$(conf ssids); CACERT=$(conf cacert); DURING=$(conf upload_during_session)
[ "$(conf pause)" = 1 ] && { log "paused (pause=1)"; exit 0; }
[ -n "$URL" ] && [ -n "$TOKEN" ] || { log "telemetry.conf needs url= and token="; exit 0; }
case "$URL" in
  https://*) ;;
  http://127.0.0.1|http://127.0.0.1:*|http://localhost|http://localhost:*|http://\[::1\]|http://\[::1\]:*) ;;
  *) log "refusing to upload to a non-https url"; exit 0 ;;
esac
URL=${URL%/}
[ -n "$SSIDS" ] || { log "ssids= is empty: no network is allowed (set it to the home network name)"; exit 0; }

SPOOL=${AA_SPOOL_DIR:-$(mainconf trip_log_dir)}; SPOOL=${SPOOL:-/var/lib/aa-bridge}; SPOOL=$SPOOL/spool
[ -d "$SPOOL" ] || exit 0
ls "$SPOOL"/*.json >/dev/null 2>&1 || exit 0              # nothing to send

exec 9>"$SPOOL/.lock"; flock -n 9 || exit 0               # one copy at a time
STATE="$SPOOL/.state"; NEXT=0; FAILS=0
[ -f "$STATE" ] && { NEXT=$(sed -n 's/^next=//p' "$STATE" | head -1); FAILS=$(sed -n 's/^fails=//p' "$STATE" | head -1); NEXT=${NEXT:-0}; FAILS=${FAILS:-0}; }
if [ "$(now)" -lt "$NEXT" ]; then exit 0; fi              # still backing off

# --- the network: the adapter must be connected to an allowlisted SSID
LINE=$("$NMCLI" -t -f DEVICE,STATE,CONNECTION device 2>/dev/null | awk -F: -v d="$IFACE" '$1==d {print; exit}')
STATE_NM=$(printf '%s' "$LINE" | cut -d: -f2); CONN=$(printf '%s' "$LINE" | cut -d: -f3-)
[ "$STATE_NM" = connected ] || exit 0
SSID=$("$NMCLI" -g 802-11-wireless.ssid connection show "$CONN" 2>/dev/null | head -1)
ok=0; OLDIFS=$IFS; IFS=,; for s in $SSIDS; do s=$(printf '%s' "$s" | sed 's/^[[:space:]]*//; s/[[:space:]]*$//'); [ -n "$s" ] && [ "$s" = "$SSID" ] && ok=1; done; IFS=$OLDIFS
[ "$ok" = 1 ] || { log "connected to '$SSID', not in the allowlist: not uploading"; exit 0; }

# --- do not compete with a running Android Auto session
if [ "$DURING" != 1 ] && [ -f "$STATUS" ] && grep -q '"phone":[[:space:]]*true' "$STATUS" 2>/dev/null; then exit 0; fi

# --- upload: GPS tracks first (so the server has them when the trip arrives), then events, then records; oldest first within each group
mkdir -p "$SPOOL/bad"
START=$(now); SENT=0; BAD=0; STOP=""
backoff() { FAILS=$((FAILS + 1)); D=$((60 << (FAILS > 6 ? 6 : FAILS - 1))); [ "$D" -gt 3600 ] && D=3600; [ "${1:-}" = auth ] && D=3600
            printf 'next=%s\nfails=%s\n' "$(( $(now) + D ))" "$FAILS" >"$STATE"; log "stopping: $2 (retry in ${D}s)"; }
for group in 'track-*.json' 'event-*.json' 'trip-*.json' 'charge-*.json'; do
  for f in $(ls -tr "$SPOOL"/$group 2>/dev/null); do
    [ -f "$f" ] || continue
    [ $(( $(now) - START )) -gt 300 ] && { STOP="time budget"; break 2; }
    ID=$(sed -n 's/.*"id":"\([^"]*\)".*/\1/p' "$f" | head -1); ID=${ID:-$(basename "$f" .json)}
    ARGS=(-sS --max-time 30 -o /dev/null -w '%{http_code}' -X POST "$URL/v1/ingest" -H "Authorization: Bearer $TOKEN" -H "Idempotency-Key: $ID" -H 'Content-Type: application/json' --data-binary "@$f")
    [ -n "$CACERT" ] && ARGS+=(--cacert "$CACERT")
    CODE=$(nice -n 10 "$CURL" "${ARGS[@]}" 2>/dev/null); CODE=${CODE:-000}
    case "$CODE" in
      2??|409) rm -f "$f"; SENT=$((SENT + 1)) ;;
      401|403) backoff auth "server refused the token (HTTP $CODE)"; STOP=auth; break 2 ;;
      408|429|5??|000) backoff net "HTTP $CODE on $(basename "$f")"; STOP=net; break 2 ;;
      *) mv -f "$f" "$SPOOL/bad/" 2>/dev/null; BAD=$((BAD + 1)); log "HTTP $CODE: moved $(basename "$f") to bad/" ;;
    esac
  done
done
[ -z "$STOP" ] && rm -f "$STATE"
log "sent $SENT, rejected $BAD${STOP:+, stopped: $STOP}"
exit 0
