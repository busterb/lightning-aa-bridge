# Building and installing

Read the first section of `README.md` first: without an Android Auto **device** certificate the truck-facing half will not start. This document assumes you understand that and still want to build, read, or port the code.

There are two ways to build:

1. **Buildroot image** (what the author runs since v0.65): a complete SD-card image with a read-only squashfs root, A/B slots and signed over-the-air updates. The Buildroot tree is in `buildroot/`.
2. **Raspberry Pi OS** (the original path): build the binary on or for Pi OS (Bookworm, 64-bit) and copy it onto a Pi OS card.

Either way you need the hardware from `README.md`: a Raspberry Pi 4, a USB-C cable to the vehicle's Android Auto port (it powers the Pi), a UVC camera, two USB Bluetooth adapters, and optionally a vLinker FS for OBD-II.

## Buildroot image

### Build
`buildroot/` is a Buildroot *external tree*. Check out a current Buildroot release next to this repository, then:
```
cd buildroot-src                      # your Buildroot checkout
make BR2_EXTERNAL=/path/to/lightning-aa-bridge/buildroot aabridge_rpi4_defconfig
make menuconfig                       # optional: e.g. System configuration > Root password
AAB_SWU_KEY=/path/to/swupdate-priv.pem AAB_SWU_PUB=/path/to/swupdate-pub.pem make
```
The defconfig pins the Raspberry Pi kernel and pulls in aasdk (`buildroot/package/aasdk`), the bridge itself (`buildroot/package/aa-bridge`), GStreamer, BlueZ, hostapd, dnsmasq and swupdate. A full build takes a while the first time.

Results in `output/images/`:
- `sdcard.img`: the whole card (autoboot, boot A/B, root A/B, data partition).
- `aa-bridge-<version>.swu` and the `aa-bridge-latest.swu` link: the update bundle for the other slot. The version is the build tag `buildroot-YYYYMMDD` (`AAB_BUILD_TAG=...` overrides it).

Notes:
- **Root password.** With the default empty `BR2_TARGET_GENERIC_ROOT_PASSWD`, `post-build.sh` locks the root account and turns off console logins. Set a password in menuconfig if you want console access. SSH is not started.
- **Bench-only option.** `BR2_PACKAGE_AA_BRIDGE_DEBUG_SENSORS` (CMake: `-DAA_BRIDGE_DEBUG_SENSORS=ON`) compiles in simulated vehicle sensor values on the Debug page, for testing on a bench without a vehicle. It is off in the defconfig. Never enable it in a build that goes in a vehicle.
- **Kernel patch.** `buildroot/board/aabridge/patches/linux/` carries a small btusb patch (wideband speech on ATS2851 dongles), applied automatically.

### Signing keys
Updates are RSA-signed. Make a key pair once and keep the private half off the Pi:
```
openssl genrsa -out swupdate-priv.pem 4096
openssl rsa -in swupdate-priv.pem -pubout -out swupdate-pub.pem
```
`AAB_SWU_PUB` is baked into the image as `/etc/swupdate/public.pem`; `AAB_SWU_KEY` signs the bundle. Without them the build still finishes, but the bundle is unsigned and the image has no public key, so its updater refuses every bundle.

### Flash
```
tools/flash-image.sh output/images/sdcard.img /dev/sdX --md-cert-dir DIR --hu-dir DIR \
    [--conf aa-bridge.conf] [--set key=value ...] [--prefs prefs.conf] [--update-url URL]
```
It writes the image to a USB card reader (it refuses any device that is not USB), grows the data partition to the end of the card and seeds it: the configuration (`/etc/aa-bridge/aa-bridge.conf`), the certificates, the optional UI preferences and the update URL. `--md-cert-dir` holds `md_cert.pem` + `md_key.pem` (the device certificate, see `README.md`); `--hu-dir` holds `hu_cert.pem` + `hu_key.pem` (the head-unit identity toward the phone). Read the script before running it; it is short. Set your own `ap_password` with `--set`.

### Over-the-air updates
The updater reads `/etc/aa-bridge/update.conf` on the data partition:
```
url=http://your-server:8000/aa-bridge-latest.swu
```
Serve `aa-bridge-latest.swu` and a text file `aa-bridge-latest.version` (the version string, e.g. `buildroot-20250101`) from the same directory. When the Pi has a network connection, a timer checks the version file. If it differs from the running build, the Pi downloads the bundle (resuming after a power cut), checks the signature and installs it into the inactive slot. Nothing restarts: the Debug page then offers "Restart into <version>". A build that fails to come up falls back to the previous slot. Getting the Pi onto a network for updates is up to you. Its Wi-Fi radio already runs the phone's access point, and a station on the same radio has to use the same channel (`ap_channel`).

### Home network link (not included)
The Settings "Home Wi-Fi" chip, the Connections "Home network" row and the Experimental "Home Wi-Fi link while driving" toggle report on an optional station that joins your own network while parked (for updates). The station script is not part of this release: without one, those rows simply show "Not connected". If you write your own, it brings up a second interface on the AP's channel (the radio cannot do two channels at once), writes the station's address to `/run/aab-home`, and must remove the station when `/run/aab-moving` exists.

## Raspberry Pi OS

### What you need
- Raspberry Pi 4 running Raspberry Pi OS (Bookworm, 64-bit). Kernel 6.6 is what the author ran.
- Packages: `cmake g++ pkg-config libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libssl-dev libprotobuf-dev protobuf-compiler libboost-all-dev libbluetooth-dev libglib2.0-dev libusb-1.0-0-dev`
- [aasdk](https://github.com/opencardev/aasdk) (the opencardev fork; `buildroot/package/aasdk/aasdk.mk` names the exact commit) built and installed on the Pi or in your cross sysroot. `CMakeLists.txt` finds it with `find_package(aasdk)`.

### Build
```
mkdir build && cd build
cmake .. && make -j4
```
To cross-build on an x86 host against a copied Pi OS root filesystem, use `-DCMAKE_TOOLCHAIN_FILE=../aarch64-sysroot.cmake -DSYSROOT=/path/to/rootfs`. The author runs the test suite under `qemu-aarch64-static`. `tools/regress.sh` is that suite; it takes its paths from `AAB_BUILD_DIR`, `AAB_SYSROOT`, `AAB_HU_CERT_DIR` and `AAB_MD_CERT_DIR`. Every test that touches the AA protocol takes certificate paths, which is why you cannot run the full suite without the certificates. The UI and protocol-free tests build on any Linux PC with g++; the command line is in each test's first lines (for example `tests/menu_test.cpp`).

### Install on a card
`tools/deploy-card.sh <binary> --scripts --md-cert-dir <dir with md_cert.pem + md_key.pem> [--set key=value ...]` copies the binary, scripts, systemd units and config onto an already-imaged **Pi OS** card in a USB reader on this host. It does not work on a Buildroot card (different partition layout). Read the script; it is short and every option is commented. Configuration keys and defaults are in `src/Config.h`.

## Screenshots
`tools/gen-screenshots.sh` renders `docs/screenshots/` from the UI code on a PC (g++ and Python with Pillow).

## Install on a running Pi
`sudo tools/install-on-pi.sh --binary <aa-bridge> --md-cert-dir <dir> --hu-cert-dir <dir> [--runtime-dir <dir>] [--set key=value ...]`, run on the Pi from a checkout of this repository, then reboot. `--help` lists every option; the header of the script explains each piece it sets up. Re-running it upgrades in place (the old binary is kept as `aa-bridge.prev`, the config and AP password are kept).
Things it does that are easy to get wrong by hand: it masks the system `hostapd`, adds `dtoverlay=dwc2,dr_mode=peripheral` for the Pi 4's USB-C port, and installs a `bluetoothd` drop-in with `--noplugin=sap`. Without that drop-in BlueZ's SIM Access server holds RFCOMM channel 8, the AA Wireless profile fails to register (`bluetoothd: RFCOMM server failed for AA Wireless: Address already in use`) and the phone pairs but never starts wireless Android Auto. Check with `bluetoothctl show | grep -c 4de17a00` (1 = registered). After the reboot wlan0 is the phone's access point, so keep Ethernet for SSH.
**Hardware H.264 encode (Pi 4).** `hw_encode=1` in the config encodes the output with the Pi 4's VideoCore (`v4l2h264enc`) instead of software x264: about half the CPU and less heat at 1080p (measured: 73-115% of 400% against 165-217% for the same load). It needs the GStreamer v4l2 plugin, `libgstvideo4linux2.so` (package `gstreamer1.0-plugins-good`), plus `libgstallocators-1.0.so.0` if you use the bundled runtime; put both in the `--runtime-dir` before installing. The bridge encodes a few test frames at start-up and falls back to x264 (with a log line) if the plugin is missing or the codec will not start. The encoder must be given an explicit H.264 level in the caps (the bridge uses level 4, enough for 1080p30). Without one GStreamer programs level 1.0, the firmware refuses to start the input port at any real picture size and every frame fails (`STREAMON ... No such process`, kernel `Failed enabling i/p port`); this, not buffer sizes or `gpu_mem`, is what stopped the old hardware path. The Pi 5 has no H.264 hardware, so this is Pi 4 only.
`video_hw_decode=1` (Settings > Experimental; phone video decoded by `v4l2h264dec`) works for Android Auto and Window but drops Split with the Energy panel to ~17 fps (a GStreamer worker thread saturates; probably CPU reads of the decoder's buffers while scaling). Leave it off until that is understood.
**Video size.** The Sync 4 offers 1920x1080, 1280x720 and 800x480; the bridge uses the one matching `video_width` x `video_height`. 1920x1080 with `video_bitrate=8000000` is noticeably sharper than the 1280x720 default. After changing it, delete `/etc/aa-bridge/window.conf` (the cached window of the old size) so the next truck connection learns the new one.
**Phone audio and calls in the truck.** Music, navigation voice and calls only reach the truck's speakers when `relay_audio=1`; with it off (the default) the bridge drops all phone audio and the phone plays it itself. `bt_call_aa=1` additionally makes the Pi the phone's hands-free unit with its single onboard Bluetooth radio: call audio (SCO) is bridged into the truck's navigation-voice channel and the truck's microphone feeds the call (no call screen or caller ID on the truck). The phone needs "Phone calls" allowed for the AA-Bridge device (Android Bluetooth settings; a re-pair may be needed because an older bond may only know the headset profile). Settings > Phone audio in the truck switches both on or off from the truck screen (saved in the prefs, applied after a restart), so a problem can be undone without ssh. The full two-radio bridge (`bt_call_bridge=1`, a second USB Bluetooth adapter facing the truck, the truck's own call UI) remains the alternative.
**Energy page: tabs, toasts, trip and charge log.** With `obd_enable=1` the full page ("Drive" in the pill) has three tabs: Drive (power, Wh/mi, the overhead truck with gear, parking brake and charge port, the OBD rows, and what the truck adds on the Android Auto sensor channel: speed, cruise, GPS; the Sync 4 sends no lamp, door or brake-pedal data), Charging (shown automatically at plug-in only if the page is already open, otherwise the tab gets a dot) and Trips. `sensor_raw_log=N` logs the first N raw payloads of the undecoded types 23/24 in full for a capture. Event toasts (charge started/complete/fault, plugged in, battery hot, 12 V low, battery level, preconditioning) appear on the Android Auto screen without opening the menu; the thresholds you may want to change are `ev_pack_temp_hi_c`, `ev_lv_low_v`, `ev_batt_levels`, `toast_enable` and `toast_ms`. The trip and charge log is one SQLite file, `<trip_log_dir>/trips.db` (default `/var/lib/aa-bridge`; one row per record, SI units, unknown values NULL) with a 30-second checkpoint in it, so a trip or charge that was open when the truck cut the Pi's power is recovered as a `power-loss` record at the next start. The Pi has no clock battery: wall times are only recorded once the clock is believable (NTP has run), otherwise a record has only boot-relative times and the Trips tab shows `#<n>`. Energy comes from integrating pack power, whose sign convention is still UNVERIFIED on a real truck: a record whose numbers look backwards is flagged (`energy sign unverified`) instead of trusted, and `ev_pack_sign=-1` flips the convention.
**Fonts.** The screens use the embedded Lato Regular and Bold. A character those lack (a phone track in Japanese, Korean or Chinese; emoji) is taken from the first file in `font_fallback` (":"-separated, default: Noto Sans CJK, Noto Emoji, Droid Sans Fallback, Unifont; missing files are skipped, the files are memory-mapped). `sudo apt install fonts-noto-cjk` on the Pi covers CJK. Emoji need an outline font (`NotoEmoji-Regular.ttf` at `/usr/share/fonts/truetype/noto/`): the colour bitmap font `fonts-noto-color-emoji` cannot be drawn, and without a font those characters show an empty box. Restart aa-bridge after installing fonts.
**CSV export:** `python3 -c "import sqlite3,csv,sys;c=sqlite3.connect('/var/lib/aa-bridge/trips.db').execute('select * from records where kind=\"trip\"');w=csv.writer(sys.stdout);w.writerow([d[0] for d in c.description]);w.writerows(c)" > trips.csv` (use `kind="charge"` for charges).
**Telemetry (store-and-forward).** Finished trips and charge sessions are queued in `trips.db` (`up=0`; the GPS track too unless `include_track=0`) and uploaded later by `scripts/aa-bridge-upload.py` (stdlib Python, installed as `/usr/local/bin/aa-bridge-upload`); the bridge itself has no network code. **Off by default**: nothing is queued or uploaded until you create `/etc/aa-bridge/telemetry.conf` (copy `telemetry.conf.example`, `chmod 600`; the installer only ever installs the example). It needs `url=` (https), `token=` and `ssids=` (the networks the upload may use; empty means never). `include_track=0` means no location data is ever written; `pause=1` or deleting the file stops queuing at once. The upload runs from a 15-minute timer and from a NetworkManager hook when the USB Wi-Fi adapter connects, only while that adapter is on an allowlisted network and no Android Auto session is running; a failed run stops and the timer retries it, and it never touches the video. Files are deleted once the server answers 2xx or 409 (already stored), moved to `spool/bad/` only on 400/422 (the server rejects that document), and kept on anything else (a wrong URL or token never strands data). TLS verification is never disabled. The spool is capped (`spool_max_mb`): the oldest files are dropped first. Protocol and a reference receiver to run behind your own TLS: `tools/telemetry-receiver/`.

**Live position (optional, to Traccar).** With `live_url=` (the Traccar OsmAnd endpoint, https) and `live_id=` (the Traccar device identifier) in `telemetry.conf`, the bridge stores one position per 5 s in the `points` table of `trips.db` (only then; `pause=1`, `include_track=0` or no `live_url` store nothing). `aa-bridge-live.service` runs `aa-bridge-upload live`, a loop that sends those rows every 10 s as an HTTP POST (id, lat, lon, timestamp, speed in knots, bearing, altitude, `batt` = the truck's battery %, `kwh`), oldest first, and deletes a row only after a 2xx answer; anything else keeps it and retries (Traccar answers 400 for a device that has not been created yet, so create it first). It uses the same allowlisted-SSID gate as the trip upload but also runs during a phone session, so the truck's own Wi-Fi hotspot can carry it. The Pi has no clock battery: a point's wall time is the one stored when the clock was set, or derived from its monotonic time once the clock is set; points from an earlier boot that were never dated are dropped. The OsmAnd protocol has no password: the device id is the only secret, so use a long random id and put Traccar behind a TLS reverse proxy (tested here over plain http on loopback against Traccar 6; the proxy setup is yours).
**Network camera (RTSP, optional).** On the bridge's own AP (`camera_mac=` and `camera_ip=` in the config pin the camera's DHCP address; 5 GHz, off the truck hotspot) or on the truck hotspot. `camera_rtsp=rtsp://<ip>/` (with `camera_codec=h264` for a dashcam, `camera_width` / `camera_height` set to its live-view size, e.g. 640 and 360 for a VIOFO A229 Pro in Wi-Fi station mode) shows an IP camera. It is software-decoded (`openh264dec`, in the bundle already) whatever `hw_decode` says, and the bridge retries the RTSP source every 5 s while no frames arrive, so the camera can join the network late or drop out and come back. **The runtime bundle needs more GStreamer plugins for this**: `rtsp` (rtspsrc), `rtp` (the depayloaders), `rtpmanager` and `udp` (the four are in `gstreamer1.0-plugins-good`) in `<runtime-dir>/gst`, plus `libgstrtsp-1.0.so.0` and `libgstsdp-1.0.so.0` (`libgstreamer-plugins-base1.0-0`) in `<runtime-dir>/lib` (`libgstrtp-1.0.so.0` is needed by the radio already). Without them the bridge cannot build its pipeline at start (`no element "rtspsrc"`) and the service restarts in a loop, so put them in before setting `camera_rtsp`. The GStreamer version must match the bundle's (1.26.x on Debian 13): on the Pi, `apt-get download gstreamer1.0-plugins-good libgstreamer-plugins-base1.0-0`, `dpkg-deb -x` each into a scratch folder, and copy the files above from it.

**Internet radio (optional).** `radio_enable=1` (needs `relay_audio=1` and the Pi on a network: Settings > Wi-Fi, e.g. the truck's hotspot) adds a Radio pane and page. The pane is one of what Window and Split can show beside Android Auto (Settings > Second pane picks it; the default is unchanged: the camera, else Energy). It plays internet streams into the truck's media channel, exclusive with the phone's music: while the radio plays, the phone's media is held (navigation voice and calls are not), and the radio stops when the truck takes the audio focus away. It is not the truck's own tuner: no AM/FM/HD/SiriusXM, a few seconds behind live, and it uses data. Stations: copy `stations.conf.example` to `/etc/aa-bridge/stations.conf` (`Name | https://stream-url`, one per line); favorites are marked on the screen and shown first. The page's Nearby button runs `/usr/local/bin/aa-bridge-stations` (stdlib Python, installed by the installer) as a separate process: it asks the public Radio Browser directory for stations by `radio_country` (two letters) and `radio_region` (a state or region name) and writes `/var/lib/aa-bridge/stations.nearby`. It sends only those two words, never the truck's position (the directory has coordinates for about one station in ten, so a radius search would miss most). **The runtime bundle needs more GStreamer plugins for this** (the bundle the installer's `--runtime-dir` takes): `playback` (uridecodebin), `audioconvert`, `audioresample`, `audioparsers`, `soup` with libsoup-3.0, `icydemux`, `adaptivedemux2` (HLS; the player uses `uridecodebin3` because only decodebin3 can host it) with `mpegtsdemux`, `id3demux` and `isomp4` for its segments (their libgstmpegts, libgstriff and libgstrtp libraries too) and a TLS module for https (glib-networking's `libgiognutls.so` in `<runtime-dir>/gio/modules`, which the installer points `GIO_EXTRA_MODULES` at); `libav` is already there for MP3/AAC. Without them the radio shows "Cannot play this station right now".
**Stopping.** `systemctl stop aa-bridge` takes about a second. (It used to wait out the stop timeout when no truck was attached, because the USB session thread sat in a blocking read; `Device::stop()` now unbinds the gadget to wake it, and the unit has `TimeoutStopSec=15` as a backstop.)

**Reaching the Pi while it is in the vehicle.** wlan0 is the phone's access point, so a USB Wi-Fi adapter (wlan1) is the Pi's own network connection there. The installer leaves only the AP interface (`ap_iface`) unmanaged, so NetworkManager manages the dongle: `sudo nmcli device wifi connect <ssid> password <pw> ifname wlan1` (saved, autoconnects). The same can be done on the truck screen: Settings > Wi-Fi scans, lists the networks the dongle sees and takes the password on an on-screen keyboard (NetworkManager keeps the profile; the bridge keeps nothing). Forget is not offered for the connection in use. The telemetry `ssids` allowlist still decides where trips and positions are sent, so add a new network's name there too. A 2.4 GHz-only adapter (e.g. MT7601U, in-kernel `mt7601u`) needs a network with a 2.4 GHz band. If an adapter shows no networks at all, try another USB port before suspecting the adapter (a marginal port gave an empty scan once).
If a phone says "incorrect PIN" when pairing (no PIN is involved), the Pi still holds a bond the phone has forgotten: `bluetoothctl remove <phone address>` on the Pi, forget the Pi on the phone, pair again (or install with `--bluez-justworks` to let the Pi accept a re-pair).

## Layout
- `src/headunit/` the head-unit role (phone side): Wi-Fi AP, Bluetooth bootstrap, AA session with the phone
- `src/device/` the phone role (vehicle side): USB gadget, AA session with the head unit, sensor/audio relays
- `src/compositor/` GStreamer pipeline: decode, camera, overlay, encode
- `src/ui/` the on-screen UI: layout, menu, rasterizer, touch routing
- `src/btcall/` the hands-free call bridge between the two Bluetooth radios
- `src/obd/` OBD-II poller and the Lightning request table
- `tests/` one program per subsystem, run by `tools/regress.sh`
- `buildroot/` the Buildroot external tree: defconfig, board files (A/B layout, post-build/post-image, swupdate), packages for aasdk and the bridge
- `config/` a sample `aa-bridge.conf`
