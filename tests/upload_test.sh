#!/bin/bash
# Sandbox test of scripts/aa-bridge-upload.sh with stub curl/nmcli, plus a round trip against tools/telemetry-receiver/receiver.py over loopback.
# usage: tests/upload_test.sh   (prints "UPLOAD ALL PASSED"). Needs bash, flock, python3; the round trip uses real curl if there is one, else a small stand-in.
D=$(mktemp -d); cd "$(dirname "$0")/.." || exit 1; ROOT=$PWD; fail=0
chk() { if [ "$2" = ok ]; then echo "ok:   $1"; else echo "FAIL: $1"; fail=1; fi; }
T() { if eval "$2"; then chk "$1" ok; else chk "$1" bad; fi; }
UP=$ROOT/scripts/aa-bridge-upload.sh
SPOOL=$D/var/spool; mkdir -p "$SPOOL"
# --- stubs
cat > $D/nmcli <<EOT
#!/bin/bash
case "\$*" in
  *"-t -f DEVICE,STATE,CONNECTION device"*) cat $D/nm.line ;;
  *"802-11-wireless.ssid"*) cat $D/nm.ssid ;;
esac
EOT
cat > $D/curl <<EOT
#!/bin/bash
echo "\$*" >> $D/curl.calls
f=$D/codes; code=200
if [ -s \$f ]; then code=\$(head -1 \$f); sed -i '1d' \$f; fi
printf '%s' "\$code"
EOT
chmod +x $D/nmcli $D/curl
echo "wlan1:connected:homeconn" > $D/nm.line; echo "uno" > $D/nm.ssid
run() { env AA_TELEMETRY_CONF=$D/telemetry.conf AA_SPOOL_DIR=$D/var AA_STATUS_FILE=$D/status.json AA_LOG=$D/up.log AA_CURL=${CURLBIN:-$D/curl} AA_NMCLI=$D/nmcli AA_MAIN_CONF=$D/none.conf "$@" bash $UP; }
conf() { printf 'url=https://example.invalid/aa\ntoken=SUPERSECRETTOKEN123\nssids=uno, Guest Net\n%s\n' "$1" > $D/telemetry.conf; }
mk() { for n in "$@"; do printf '{"v":1,"id":"%s","kind":"x"}\n' "${n%.json}" > "$SPOOL/$n"; done; }
calls() { [ -f $D/curl.calls ] && wc -l < $D/curl.calls || echo 0; }
reset() { rm -f $D/curl.calls $D/codes $D/up.log $SPOOL/.state $SPOOL/*.json; rm -rf $SPOOL/bad $D/status.json; echo "wlan1:connected:homeconn" > $D/nm.line; echo uno > $D/nm.ssid; }

# 1. nothing happens unless everything is in place
reset; mk trip-a.json; rm -f $D/telemetry.conf; run; T "no telemetry.conf: silent, nothing sent" '[ $(calls) = 0 ] && [ -f $SPOOL/trip-a.json ]'
conf ""; printf 'url=https://example.invalid\n' > $D/telemetry.conf; run; T "no token: nothing sent" '[ $(calls) = 0 ]'
conf "pause=1"; run; T "pause=1: nothing sent" '[ $(calls) = 0 ]'
printf 'url=https://example.invalid\ntoken=SUPERSECRETTOKEN123\n' > $D/telemetry.conf; run; T "no ssids= allowlist: nothing sent" '[ $(calls) = 0 ] && grep -q "ssids= is empty" $D/up.log'
conf ""; sed -i 's#https://#http://#' $D/telemetry.conf; run; T "http:// to a remote host is refused" '[ $(calls) = 0 ] && grep -q "non-https" $D/up.log'
conf ""; echo "wlan1:disconnected:" > $D/nm.line; run; T "adapter not connected: nothing sent" '[ $(calls) = 0 ]'
echo "wlan1:connected:homeconn" > $D/nm.line; echo "CoffeeShop" > $D/nm.ssid; run; T "connected to a network that is not allowlisted: nothing sent" '[ $(calls) = 0 ] && grep -q "not in the allowlist" $D/up.log'
echo uno > $D/nm.ssid; echo '{"mode":"aa","phone":true}' > $D/status.json; run; T "Android Auto session running: nothing sent" '[ $(calls) = 0 ]'
conf "upload_during_session=1"; run; T "upload_during_session=1 allows it" '[ $(calls) = 1 ]'

# 2. happy path: order, headers, deletion, no token in the log, never insecure
reset; conf ""; mk trip-t1.json charge-c1.json event-e1.json track-t1-t0.json track-t1-t1.json
touch -d '2025-01-01 10:00' $SPOOL/trip-t1.json; touch -d '2025-01-01 10:01' $SPOOL/charge-c1.json; touch -d '2025-01-01 10:02' $SPOOL/event-e1.json; touch -d '2025-01-01 10:03' $SPOOL/track-t1-t0.json; touch -d '2025-01-01 10:04' $SPOOL/track-t1-t1.json
run; T "all five files sent" '[ $(calls) = 5 ]'
T "tracks first, then events, then trips, then charges" '[ "$(sed -n "s/.*@\([^ ]*\).*/\1/p" $D/curl.calls | xargs -n1 basename | tr "\n" " ")" = "track-t1-t0.json track-t1-t1.json event-e1.json trip-t1.json charge-c1.json " ]'
T "spooled files are deleted after 2xx" '! ls $SPOOL/*.json >/dev/null 2>&1'
T "Authorization bearer and Idempotency-Key = the record id" 'grep -q "Authorization: Bearer SUPERSECRETTOKEN123" $D/curl.calls && grep -q "Idempotency-Key: track-t1-t0 " $D/curl.calls && grep -q "Idempotency-Key: charge-c1 " $D/curl.calls && grep -q "Idempotency-Key: trip-t1 " $D/curl.calls'
T "POST to /v1/ingest, JSON content type" 'grep -q "POST https://example.invalid/aa/v1/ingest" $D/curl.calls && grep -q "Content-Type: application/json" $D/curl.calls'
T "TLS checks are never disabled" '! grep -q -E -- "(^| )-k( |$)|--insecure|--proxy-insecure" $D/curl.calls'
T "the token never reaches the log" '! grep -q SUPERSECRET $D/up.log && grep -q "sent 5" $D/up.log'
conf "cacert=/etc/aa-bridge/private-ca.pem"; mk trip-ca.json; run; T "a private CA is passed as --cacert" 'grep -q -- "--cacert /etc/aa-bridge/private-ca.pem" $D/curl.calls'

# 3. server answers: 409 duplicate, 400 bad, 5xx/network retry with backoff, 401 keeps data
reset; conf ""; mk trip-a.json trip-b.json trip-c.json; touch -d '2025-01-01 10:00' $SPOOL/trip-a.json; touch -d '2025-01-01 10:01' $SPOOL/trip-b.json; touch -d '2025-01-01 10:02' $SPOOL/trip-c.json
printf '409\n400\n200\n' > $D/codes; run
T "409 (already stored) deletes the file" '[ ! -f $SPOOL/trip-a.json ]'
T "400 moves the file to bad/ and carries on" '[ -f $SPOOL/bad/trip-b.json ] && [ ! -f $SPOOL/trip-b.json ] && [ ! -f $SPOOL/trip-c.json ] && [ $(calls) = 3 ]'
reset; conf ""; mk trip-a.json trip-b.json; touch -d '2025-01-01 10:00' $SPOOL/trip-a.json; touch -d '2025-01-01 10:01' $SPOOL/trip-b.json; printf '503\n' > $D/codes; run AA_NOW=1000000
T "503 keeps the file and stops the run" '[ $(calls) = 1 ] && [ -f $SPOOL/trip-a.json ] && [ -f $SPOOL/trip-b.json ]'
T "backoff written: next try 60 s later" 'grep -q "^next=1000060" $SPOOL/.state && grep -q "^fails=1" $SPOOL/.state'
run AA_NOW=1000030; T "still backing off: no request" '[ $(calls) = 1 ]'
printf '503\n' > $D/codes; run AA_NOW=1000061; T "after the backoff it tries again, and doubles it" '[ $(calls) = 2 ] && grep -q "^next=1000181" $SPOOL/.state && grep -q "^fails=2" $SPOOL/.state'
printf '200\n200\n' > $D/codes; run AA_NOW=1000200; T "a good run sends everything and clears the backoff" '[ $(calls) = 4 ] && [ ! -f $SPOOL/.state ] && ! ls $SPOOL/*.json >/dev/null 2>&1'
reset; conf ""; mk trip-a.json; printf '000\n' > $D/codes; run AA_NOW=2000; T "no connection (000): kept, backoff" '[ -f $SPOOL/trip-a.json ] && grep -q "^fails=1" $SPOOL/.state'
reset; conf ""; mk trip-a.json trip-b.json; printf '401\n' > $D/codes; run AA_NOW=3000
T "401 keeps everything, stops, long backoff (never discards data over a bad token)" '[ $(calls) = 1 ] && [ -f $SPOOL/trip-a.json ] && [ -f $SPOOL/trip-b.json ] && grep -q "^next=6600" $SPOOL/.state && [ ! -d $SPOOL/bad ] || [ -z "$(ls $SPOOL/bad 2>/dev/null)" ]'
reset; conf ""; mk trip-a.json; printf '429\n' > $D/codes; run AA_NOW=4000; T "429 is retried later" '[ -f $SPOOL/trip-a.json ] && grep -q "^fails=1" $SPOOL/.state'

# 4. one copy at a time
reset; conf ""; mk trip-a.json; ( exec 9>"$SPOOL/.lock"; flock -n 9; sleep 3 ) & sleep 0.5
run; T "a second run while one is active does nothing" '[ $(calls) = 0 ] && [ -f $SPOOL/trip-a.json ]'; wait

# 5. real round trip: uploader + (real or stand-in) curl + the reference receiver over loopback
if command -v python3 >/dev/null; then
  if command -v curl >/dev/null; then CURLBIN=$(command -v curl); else
    cat > $D/pycurl.py <<'EOT'
#!/usr/bin/env python3
import sys, urllib.request, urllib.error
a = sys.argv[1:]; url = headers = None; hdr = {}; data = None; i = 0
while i < len(a):
    if a[i] == '-H': k, v = a[i+1].split(': ', 1); hdr[k] = v; i += 2
    elif a[i] == '--data-binary': data = open(a[i+1][1:], 'rb').read(); i += 2
    elif a[i] in ('--max-time', '-o', '-w', '-X', '--cacert'): i += 2
    elif a[i].startswith('http'): url = a[i]; i += 1
    else: i += 1
try:
    r = urllib.request.urlopen(urllib.request.Request(url, data=data, headers=hdr, method='POST'), timeout=10); print(r.status, end='')
except urllib.error.HTTPError as e: print(e.code, end='')
except Exception: print('000', end='')
EOT
    chmod +x $D/pycurl.py; CURLBIN=$D/pycurl.py
  fi
  PORT=$((20000 + RANDOM % 20000)); DATA=$D/received; AA_RECEIVER_TOKEN=averysecrettoken0123456789 python3 tools/telemetry-receiver/receiver.py --data $DATA --port $PORT 2>$D/receiver.log & RP=$!
  for i in $(seq 1 50); do (exec 3<>/dev/tcp/127.0.0.1/$PORT) 2>/dev/null && break; sleep 0.1; done
  reset; printf 'url=http://127.0.0.1:%s\ntoken=averysecrettoken0123456789\nssids=uno\n' $PORT > $D/telemetry.conf
  printf '{"v":1,"id":"b1-1","kind":"trip","data":{"distance_km":1.5}}\n' > $SPOOL/trip-b1-1.json; printf '{"v":1,"id":"b1-1-t0","kind":"track","trip_id":"b1-1","points":[[0,37,-122]]}\n' > $SPOOL/track-b1-1-t0.json; printf '{"v":1,"id":"b1-e1","kind":"event","text":"Plugged in"}\n' > $SPOOL/event-b1-e1.json
  printf 'not json at all\n' > $SPOOL/trip-garbage.json
  run
  T "round trip: trip, track and event stored by the receiver" '[ -f $DATA/trip/b1-1.json ] && [ -f $DATA/track/b1-1-t0.json ] && [ -f $DATA/event/b1-e1.json ]'
  T "round trip: delivered files are gone from the spool" '[ ! -f $SPOOL/trip-b1-1.json ] && [ ! -f $SPOOL/track-b1-1-t0.json ] && [ ! -f $SPOOL/event-b1-e1.json ]'
  T "round trip: a document the server rejects (400) goes to bad/" '[ -f $SPOOL/bad/trip-garbage.json ]'
  printf '{"v":1,"id":"b1-1","kind":"trip","data":{"distance_km":99}}\n' > $SPOOL/trip-b1-1.json; run
  T "round trip: sending the same id again is a duplicate (409): deleted here, stored once there" '[ ! -f $SPOOL/trip-b1-1.json ] && grep -q "1.5" $DATA/trip/b1-1.json && ! grep -q "99" $DATA/trip/b1-1.json'
  printf 'url=http://127.0.0.1:%s\ntoken=wrongtokenwrongtoken\nssids=uno\n' $PORT > $D/telemetry.conf; printf '{"v":1,"id":"b2-1","kind":"trip"}\n' > $SPOOL/trip-b2-1.json; run
  T "round trip: a wrong token is refused (401): the file stays, long backoff, nothing stored" '[ -f $SPOOL/trip-b2-1.json ] && [ ! -f $DATA/trip/b2-1.json ] && grep -q "^next=" $SPOOL/.state'
  ! grep -q -E "averysecrettoken|wrongtoken" $D/up.log && chk "round trip: no token in the uploader log" ok || chk "round trip: no token in the uploader log" bad
  ! grep -q -E "averysecrettoken|wrongtoken|Bearer|\[\[0,37|Plugged in" $D/receiver.log && chk "round trip: the receiver does not log tokens or locations" ok || chk "round trip: the receiver does not log tokens or locations" bad
  kill $RP 2>/dev/null; wait $RP 2>/dev/null
fi
rm -rf $D
[ $fail = 0 ] && echo "UPLOAD ALL PASSED" || echo "UPLOAD FAILED"
exit $fail
