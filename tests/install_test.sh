#!/bin/bash
# tools/install-on-pi.sh against a fake root (--root): files, modes, the telemetry pieces, idempotency, refusals. Throwaway certs, a stub aarch64 ELF.
# usage: tests/install_test.sh   (prints "INSTALL ALL PASSED"). Needs bash and openssl.
D=$(mktemp -d); cd "$(dirname "$0")/.." || exit 1; fail=0
chk() { if [ "$2" = ok ]; then echo "ok:   $1"; else echo "FAIL: $1"; fail=1; fi; }
T() { if eval "$2"; then chk "$1" ok; else chk "$1" bad; fi; }
mode() { stat -c %a "$1" 2>/dev/null || stat -f %Lp "$1"; }
printf '\177ELF\002\001\001\000\000\000\000\000\000\000\000\000\002\000\267\000' > $D/aa-bridge; printf 'padding' >> $D/aa-bridge
mkdir -p $D/md $D/hu $D/root/boot/firmware $D/root/etc/bluetooth
for n in md hu; do openssl req -x509 -newkey rsa:2048 -nodes -keyout $D/$n/${n}_key.pem -out $D/$n/${n}_cert.pem -subj /CN=t -days 30 2>/dev/null; done
printf '[all]\n' > $D/root/boot/firmware/config.txt; printf '[General]\n' > $D/root/etc/bluetooth/main.conf
R=$D/root; I=tools/install-on-pi.sh
bash $I --binary $D/aa-bridge --md-cert-dir $D/md --hu-cert-dir $D/hu --root $R --set camera_enable=0 --set obd_enable=1 > $D/out1.txt 2>&1; T "fresh install exits 0" '[ $? = 0 ]' 
T "binary, scripts and units installed" '[ -x $R/usr/local/bin/aa-bridge ] && [ -x $R/usr/local/bin/aa-bridge-setup.sh ] && [ -f $R/etc/systemd/system/aa-bridge.service ]'
T "bluetoothd SAP drop-in installed" 'grep -q -- --noplugin=sap $R/etc/systemd/system/bluetooth.service.d/aa-bridge-nosap.conf'
T "keys 0600, certs 0644, config 0600" '[ $(mode $R/etc/aa-bridge/md_key.pem) = 600 ] && [ $(mode $R/etc/aa-bridge/hu_key.pem) = 600 ] && [ $(mode $R/etc/aa-bridge/md_cert.pem) = 644 ] && [ $(mode $R/etc/aa-bridge/aa-bridge.conf) = 600 ]'
T "NetworkManager leaves only wlan0 unmanaged" 'grep -q "interface-name:wlan0\$" $R/etc/NetworkManager/conf.d/aa-bridge-unmanaged.conf && ! grep -q wlan1 $R/etc/NetworkManager/conf.d/aa-bridge-unmanaged.conf'
# telemetry
T "upload script is executable (755)" '[ $(mode $R/usr/local/bin/aa-bridge-upload) = 755 ]'
T "upload service and timer installed, timer enabled" '[ -f $R/etc/systemd/system/aa-bridge-upload.service ] && [ -f $R/etc/systemd/system/aa-bridge-upload.timer ] && [ -L $R/etc/systemd/system/timers.target.wants/aa-bridge-upload.timer ]'
T "live position service installed and enabled" '[ -f $R/etc/systemd/system/aa-bridge-live.service ] && [ -L $R/etc/systemd/system/multi-user.target.wants/aa-bridge-live.service ]'
T "NetworkManager dispatcher hook installed (755, in dispatcher.d)" '[ -x $R/etc/NetworkManager/dispatcher.d/90-aa-bridge-upload ] && [ $(mode $R/etc/NetworkManager/dispatcher.d/90-aa-bridge-upload) = 755 ]'
T "radio: the station lookup is installed executable (755) and only the example station list is installed, never a stations.conf" '[ $(mode $R/usr/local/bin/aa-bridge-stations) = 755 ] && [ -f $R/etc/aa-bridge/stations.conf.example ] && [ ! -e $R/etc/aa-bridge/stations.conf ]'
T "telemetry.conf is NOT created (only the example): nothing is recorded or sent by default" '[ ! -e $R/etc/aa-bridge/telemetry.conf ] && [ -f $R/etc/aa-bridge/telemetry.conf.example ]'
T "the example has an empty token and a placeholder URL (no real server, no secret)" 'grep -q "^token=\$" $R/etc/aa-bridge/telemetry.conf.example && grep -q "^url=https://example.com" $R/etc/aa-bridge/telemetry.conf.example'
T "the trip database directory exists, not world-readable (750)" '[ -d $R/var/lib/aa-bridge ] && [ $(mode $R/var/lib/aa-bridge) = 750 ]'
T "the installer says telemetry is off until configured" 'grep -q "nothing is recorded or uploaded until you create" $D/out1.txt'
# idempotent, and it never touches a telemetry.conf the user made
printf 'url=https://mine.example/x\ntoken=KEEPME\nssids=uno\n' > $R/etc/aa-bridge/telemetry.conf
PW=$(grep ^ap_password $R/etc/aa-bridge/aa-bridge.conf)
bash $I --binary $D/aa-bridge --md-cert-dir $D/md --root $R --set obd_enable=0 > $D/out2.txt 2>&1; T "re-run (no --hu-cert-dir) exits 0" '[ $? = 0 ]'
T "re-run leaves the user's telemetry.conf alone" 'grep -q KEEPME $R/etc/aa-bridge/telemetry.conf && [ "$(grep -c . $R/etc/aa-bridge/telemetry.conf)" = 3 ]'
T "re-run keeps the AP password and updates a setting once" '[ "$(grep ^ap_password $R/etc/aa-bridge/aa-bridge.conf)" = "$PW" ] && [ $(grep -c ^obd_enable $R/etc/aa-bridge/aa-bridge.conf) = 1 ] && grep -q ^obd_enable=0 $R/etc/aa-bridge/aa-bridge.conf'
T "re-run does not duplicate the dwc2 overlay" '[ $(grep -c ^dtoverlay=dwc2,dr_mode=peripheral $R/boot/firmware/config.txt) = 1 ]'
T "previous binary kept" '[ -f $R/usr/local/bin/aa-bridge.prev ]'
# refusals
echo notelf > $D/fake; bash $I --binary $D/fake --md-cert-dir $D/md --hu-cert-dir $D/hu --root $D/r2 > $D/o3.txt 2>&1; T "a non-aarch64 file is refused" '[ $? = 2 ]'
bash $I --binary $D/aa-bridge --md-cert-dir $D/md --root $D/r3 > $D/o4.txt 2>&1; T "a first install without head-unit certs is refused" '[ $? = 2 ]'
openssl req -x509 -newkey rsa:2048 -nodes -keyout $D/other_key.pem -out $D/other_cert.pem -subj /CN=x -days 30 2>/dev/null; mkdir -p $D/bad; cp $D/md/md_cert.pem $D/bad/md_cert.pem; cp $D/other_key.pem $D/bad/md_key.pem
bash $I --binary $D/aa-bridge --md-cert-dir $D/bad --hu-cert-dir $D/hu --root $D/r4 > $D/o5.txt 2>&1; T "a key that does not match its certificate is refused" '[ $? = 2 ] && grep -q REFUSING $D/o5.txt'
rm -rf $D
[ $fail = 0 ] && echo "INSTALL ALL PASSED" || echo "INSTALL FAILED"
exit $fail
