#include <algorithm>
#include <iostream>
#include <memory>
#include <chrono>
#include <thread>
#include <algorithm>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <signal.h>
#include <gst/gst.h>

#include "headunit/HeadUnit.h"
#include "headunit/BtBootstrap.h"
#include "headunit/BtObdPairer.h"
#include "headunit/NmWifi.h"
#include "radio/RadioController.h"
#include "DoorChime.h"
#include "trip/Consumption.h"
#include "trip/EventDetector.h"
#include "vehicle/Merge.h"
#include "trip/TripLog.h"
#include "trip/TripStore.h"
#include "trip/TripView.h"
#include "trip/AsyncWriter.h"
#include <ctime>
#include "ui/UiController.h"
#include "ui/Image.h"
#include "btcall/AaCall.h"
#include "headunit/WifiWatch.h"
#include "Watchdog.h"
#include "NavRelay.h"
#include "RawRelay.h"
#include <sys/timex.h>
#include <unistd.h>
#include <cstring>
#include "AvRelay.h"
#include "NavDecode.h"
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include "ThreadCpu.h"
#include "device/Device.h"
#include "compositor/Compositor.h"
#include "ui/UiController.h"
#include "obd/Obd.h"
#include "Config.h"
#include "LogRotate.h"
#include "Trace.h"

static volatile bool g_running = true;

void sighandler(int) {
    g_running = false;
}

#include <execinfo.h>
#include <unistd.h>
#include <chrono>
#include <thread>
static void crashhandler(int s) {
    void* bt[40]; int n = backtrace(bt, 40);
    dprintf(2, "[aa-bridge] FATAL signal %d\n", s);
    backtrace_symbols_fd(bt, n, 2);
    sync(); _exit(128 + s);
}
int main(int argc, char* argv[]) {
    signal(SIGSEGV, crashhandler); signal(SIGABRT, crashhandler); signal(SIGBUS, crashhandler);
    std::thread([]{ for (;;) { sleep(1); sync(); } }).detach();
    // Power timeline. The Pi's firmware reports "undervoltage now" through the rpi_volt hwmon (in0_lcrit_alarm, 1 while the rail is below 4.63 V). Polled once a second;
    // only transitions are logged, with a running count, so a brown-out that coincides with a phone drop or a quiet truck shows up next to it in the log.
    std::thread([] {
        std::string alarm;
        if (DIR* d = opendir("/sys/class/hwmon")) { while (dirent* e = readdir(d)) { if (e->d_name[0] == '.') continue; const std::string h = std::string("/sys/class/hwmon/") + e->d_name;
            std::ifstream n(h + "/name"); std::string nm; std::getline(n, nm); if (nm == "rpi_volt") alarm = h + "/in0_lcrit_alarm"; } closedir(d); }
        if (alarm.empty()) { std::cout << "[Power] no rpi_volt hwmon: undervoltage timeline unavailable" << std::endl; return; }
        std::cout << "[Power] undervoltage monitor on " << alarm << std::endl;
        int last = -1; long events = 0;
        for (;;) { std::ifstream f(alarm); int v = -1; f >> v; if (v >= 0 && v != last) { if (v == 1) { ++events; std::cout << "[Power] UNDERVOLTAGE detected (rail below 4.63 V), event #" << events << std::endl; } else if (last == 1) std::cout << "[Power] voltage back to normal" << std::endl; last = v; } sleep(1); }
    }).detach();
    signal(SIGINT, sighandler);
    signal(SIGTERM, sighandler);

    gst_init(&argc, &argv);

    const auto t_start = std::chrono::steady_clock::now();
    auto mark = [&](const char* what) { std::cout << "[aa-bridge] +" << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_start).count() << " ms: " << what << std::endl; };   // where the start-up time goes
    std::cout << "[aa-bridge] Starting up" << std::endl;

    Config config = Config::load("/etc/aa-bridge/aa-bridge.conf");
    trace::enabled = config.log_trace != 0;
    {   // Settings > Experimental, applied before the Compositor / CallBridge are built; config keys still win when set higher (e.g. forced on in aa-bridge.conf)
        ui::Prefs exp_prefs;
        ui::UiController::loadPrefs(config.prefs_path, exp_prefs);
        {   // SAFE MODE: an experiment that kills the bridge must never cost the driver Android Auto (observed: hardware decode crash-looped with no UI
            // left to switch it off). Every start is noted in /run/aab-starts (seconds since boot, cleared by a reboot); the 3rd start within 600 s (a hang is killed by the 90 s process watchdog: restarts ~92 s apart) with
            // a process-level experiment on switches those experiments off in the saved settings and carries on with the proven paths.
            double up = 0; { std::ifstream u("/proc/uptime"); u >> up; }
            std::vector<double> starts; { std::ifstream f("/run/aab-starts"); double s; while (f >> s) if (up - s < 600) starts.push_back(s); }
            starts.push_back(up); { std::ofstream f("/run/aab-starts", std::ios::trunc); for (double s : starts) f << (long long)s << "\n"; }
            // Second counter, on the DATA partition so it survives reboots: starts that never reached healthy video (reset to 0 once ~10 s of frames have
            // been encoded, see the thread started after the pipeline). Catches a hang that cannot even be killed (driver stuck in the kernel): the
            // driver power-cycles the vehicle, and the 3rd boot that never got healthy trips safe mode just the same.
            int unhealthy = 0; { std::ifstream f("/var/lib/aa-bridge/unhealthy-starts"); f >> unhealthy; } ++unhealthy;
            { FILE* f = fopen("/var/lib/aa-bridge/unhealthy-starts", "w"); if (f) { fprintf(f, "%d\n", unhealthy); fflush(f); fsync(fileno(f)); fclose(f); } }   // fsync this file only: a global sync() could stall start-up behind an update download
            const bool risky = exp_prefs.exp_hw_decode || exp_prefs.exp_hd_calling > 0;
            if (risky && (starts.size() >= 3 || unhealthy >= 3)) {
                std::cout << "[Experiments] SAFE MODE: " << unhealthy << " starts in a row without healthy video" << std::endl;
                { std::ofstream f("/var/lib/aa-bridge/unhealthy-starts", std::ios::trunc); f << 0 << "\n"; }
                std::cout << "[Experiments] SAFE MODE: " << starts.size() << " starts in the last 600 s with experiments on (hw_decode=" << exp_prefs.exp_hw_decode
                          << " hd_calling=" << exp_prefs.exp_hd_calling << "): switching them off in the saved settings" << std::endl;
                exp_prefs.exp_hw_decode = false; exp_prefs.exp_hd_calling = 0;
                ui::UiController::savePrefs(config.prefs_path, exp_prefs);
                { std::ofstream f("/run/aab-safe-mode"); f << "experiments switched off after " << starts.size() << " starts in 600 s\n"; }
            }
        }
        if (exp_prefs.exp_hw_decode) config.video_hw_decode = 1;
        config.gps_source = exp_prefs.gps_source;                       // Settings > GPS source (Vehicle / Phone)
        if (exp_prefs.exp_hd_calling > 0) config.bt_hfp_wbs = std::max(config.bt_hfp_wbs, exp_prefs.exp_hd_calling);
        std::cout << "[Experiments] hw_decode=" << config.video_hw_decode << " hd_calling=" << config.bt_hfp_wbs << " (prefs)" << std::endl;
    }
    if (config.log_max_mb > 0) std::thread([mb = config.log_max_mb] {
        for (;;) { sleep(30); if (logrotate::rotateIfLarge(1, (long long)mb * 1024 * 1024)) std::cout << "[aa-bridge] log rotated (previous part kept as aa-bridge.log.1)" << std::endl; }
    }).detach();

    // Compositor: owns the GStreamer pipeline
    // Receives phone H.264 frames, overlays camera, outputs composed H.264
    auto compositor = std::make_shared<Compositor>(config);

    // HeadUnit: AA session toward the phone (Pi acts as head unit)
    // Receives phone video -> feeds compositor
    // Receives touch from Device -> forwards to phone
    auto headunit = std::make_shared<HeadUnit>(config, compositor);

    // Device: AA session toward Sync 4 (Pi acts as Android phone)
    // Sources video from compositor -> sends to Sync 4
    // Receives touch from Sync 4 -> forwards to HeadUnit
    auto device = std::make_shared<Device>(config, compositor, headunit);

    // The vehicle's sensor list and fuel/EV declaration are remembered across restarts too (observed: the phone connected during Sync's start-up USB flap, was
    // offered only the default set without the EV types 23/24 and never saw the battery charge for the whole drive; a phone session cannot be re-advertised).
    auto sensorCacheSave = [path = config.sensor_cache_path](const std::vector<int>& t, const std::vector<int>& f, const std::vector<int>& e) {
        if (path.empty() || t.empty()) return;
        const std::string tmp = path + ".tmp";
        { std::ofstream o(tmp); o << "types"; for (int x : t) o << " " << x; o << "\nfuel"; for (int x : f) o << " " << x; o << "\nev"; for (int x : e) o << " " << x; o << "\n"; }
        std::rename(tmp.c_str(), path.c_str()); };
    auto veh_types = std::make_shared<std::vector<int>>(); auto veh_fuel = std::make_shared<std::vector<int>>(); auto veh_ev = std::make_shared<std::vector<int>>();
    if (config.relay_sensors && !config.sensor_cache_path.empty()) {
        std::ifstream f(config.sensor_cache_path); std::string line; std::vector<int> t, fu, ev;
        while (std::getline(f, line)) { std::istringstream is(line); std::string k; is >> k; int v; std::vector<int>& dst = k == "types" ? t : k == "fuel" ? fu : ev; while (is >> v) dst.push_back(v); }
        if (!t.empty()) { std::cout << "[aa-bridge] sensor cache: " << t.size() << " vehicle sensor types, " << fu.size() << " fuel types, " << ev.size() << " EV connectors (from " << config.sensor_cache_path << ")" << std::endl;
            headunit->setVehicleSensorTypes(t); headunit->setVehicleSensorCaps(fu, ev); *veh_types = t; *veh_fuel = fu; *veh_ev = ev; }
    }
    if (config.relay_sensors) device->setSensorCaps([&headunit, veh_types, veh_fuel, veh_ev, sensorCacheSave](const std::vector<int>& f, const std::vector<int>& e) { headunit->setVehicleSensorCaps(f, e); *veh_fuel = f; *veh_ev = e; sensorCacheSave(*veh_types, f, e); });
    if (config.relay_sensors) device->setSensorRelay([&headunit, veh_types, veh_fuel, veh_ev, sensorCacheSave](const std::vector<int>& t) { headunit->setVehicleSensorTypes(t); if (!t.empty()) { *veh_types = t; sensorCacheSave(t, *veh_fuel, *veh_ev); } }, [&headunit](const std::string& raw) { headunit->relayVehicleSensors(raw); });
    // Navigation channel hub: carries turn-by-turn / EV forecast / nav focus between the phone and the vehicle (config relay_nav)
    std::shared_ptr<AvRelay> av;
    if (config.relay_audio || config.relay_control) { av = std::make_shared<AvRelay>(); av->setTiming(config.phone_grace_s * 1000, config.focus_hold_ms, 1000, 500); headunit->setAvRelay(av); device->setAvRelay(av); }   // audio, microphone and raw control messages
    std::shared_ptr<RawRelay> media_relay;
    if (config.relay_media_status) { media_relay = std::make_shared<RawRelay>("Media"); headunit->setMediaRelay(media_relay); device->setMediaRelay(media_relay); media_relay->setPaging(config.cluster_page_ms); }
    std::shared_ptr<NavRelay> nav;
    if (config.relay_nav) { nav = std::make_shared<NavRelay>(config.nav_require_start); nav->setDecoder(explainNavMessage); headunit->setNavRelay(nav); device->setNavRelay(nav); }

    // UI: layouts (full AA / full camera / split / PIP), prefs, control FIFO
    auto uictl = std::make_shared<ui::UiController>(config, compositor);

    // Touch: Sync 4 -> UiController -> menu | camera window | phone (coordinates remapped)
    if (av) av->spectrum().setEnabled(config.audio_visualizer);
    if (av && config.audio_visualizer) uictl->setAudioLevels(std::shared_ptr<ui::AudioLevels>(av, &av->spectrum()));   // the pane visualiser shows what the truck plays
    if (av) uictl->setStreamInfo([av] { return av->streamLine(); });                     // Debug page: source, format, rate
    if (av) uictl->setTempo([av] { return av->tempo().bpm(); });                       // Debug page shows the tempo of what the truck plays
    uictl->setPhoneTouchForwarder([&headunit](const TouchFrame& f) { headunit->injectTouchFrame(f); });
    BtBootstrap bt(config);
    if (config.bt_call_aa && av) {                                   // phone call audio over Android Auto: call bridge <-> the vehicle's GUIDANCE sink + microphone
        auto aa = std::make_shared<btcall::AaCall>();
        aa->gain_pct = config.bt_call_aa_gain; aa->mic_gain_pct = config.bt_call_aa_mic_gain; aa->duck = config.bt_call_aa_duck; aa->agc = config.bt_call_aa_agc;
        aa->hooks.log = [](const std::string& s) { std::cout << "[Call] " << s << std::endl; };
        aa->hooks.start = [av] { av->phoneAudioStart(AvRelay::GUIDANCE, 0x53434f01); };
        aa->hooks.down = [av](const uint8_t* p, size_t n) { av->phoneAudioData(AvRelay::GUIDANCE, (uint64_t)btcall::AaCall::nowMs() * 1000, p, n); };
        aa->hooks.stop = [av] { av->phoneAudioStop(AvRelay::GUIDANCE); };
        aa->hooks.mic = [av, aa](bool open) { av->setCallMic(open, open ? AvRelay::MicData([aa](uint64_t, const uint8_t* p, size_t n) { aa->pushMic16k(p, n, btcall::AaCall::nowMs()); }) : AvRelay::MicData()); };
        bt.setAaCall(aa);
        std::cout << "[aa-bridge] phone call audio over Android Auto enabled (bt_call_aa=1, gain " << config.bt_call_aa_gain << "%)" << std::endl;
    } else if (config.bt_call_aa) std::cout << "[aa-bridge] bt_call_aa needs relay_audio=1; call audio over Android Auto stays off" << std::endl;
    if (config.precondition_button && nav) {                         // the strip's battery toggle -> a synthetic charging stop on the vehicle's navigation channel (see NavRelay)
        NavRelay::PrecondCfg pc; pc.power_w = config.precond_power_w; pc.eta_min = config.precond_eta_min; pc.tz_min = config.precond_tz_min; pc.period_s = config.precond_period_s; pc.name = config.precond_name; pc.mode = config.precond_mode; pc.replay_pos = config.precond_replay_pos; pc.replay_steps = config.precond_replay_steps; pc.replay_name = config.precond_replay_name; pc.replay_road = config.precond_replay_road; pc.replay_field1 = config.precond_replay_field1; pc.replay_pos_hex = config.precond_replay_pos_hex; pc.replay_field3 = config.precond_replay_field3; pc.replay_plain = config.precond_replay_plain;
        uictl->setPreconditionSink([nav, pc](bool on) { nav->setPrecondition(on, pc); });
        nav->setPrecondStateCallback([&uictl](bool on) { uictl->setPreconditionState(on); });
        std::cout << "[aa-bridge] battery preconditioning button enabled (mode " << pc.mode << ", replay variant: pos=" << pc.replay_pos << " steps=" << pc.replay_steps << " name='" << pc.replay_name << "' field1=" << pc.replay_field1 << " field3=" << pc.replay_field3 << " plain=" << pc.replay_plain << "): charging stop '" << pc.name << "' " << pc.power_w / 1000 << " kW, ETA now+" << pc.eta_min << " min (tz " << pc.tz_min << " min)" << std::endl;
    }
    if (config.bt_bootstrap) {                                       // Settings > Connections: live Bluetooth state, and its Forget / Reset Bluetooth buttons
        bt.setSnapshotCallback([&uictl](const BtSnapshot& s) { uictl->setBluetooth(s); });
        uictl->setBluetoothActionSink([&bt](int kind, std::string addr) { if (kind == 1) bt.forget(addr); else if (kind == 2) bt.reset(); });
    }
    headunit->setPresenceCallback([&uictl, &bt](bool on) { uictl->setPhonePresent(on); bt.setPhoneActive(on);
        if (on) { std::ofstream f("/run/aab-phone"); } else ::unlink("/run/aab-phone"); });   // presence flag for the optional home-network station script (not part of the public release): it yields to a live phone session
    uictl->setUiConfigSender([&headunit](int l, int r, int t, int b) { headunit->sendUiConfig(l, r, t, b); });
    headunit->setUiConfigReplyCallback([&uictl] { uictl->reshapeReply(); });
    device->setVideoParamsCallback([&headunit](const VideoParams& v) { headunit->setVideoParams(v); });
    // No truck attached (bench, truck off): slow the phone and the encoder to ~1 fps; full rate returns the moment the truck's session starts.
    auto truckAttached = [&headunit, compositor](bool a) { headunit->setTruckAttached(a); compositor->setIdleOutput(!a); std::cout << "[aa-bridge] truck " << (a ? "attached: full video rate" : "not attached: video throttled to ~1 fps") << std::endl; };
    truckAttached(false);
    device->setAttachCallback(truckAttached);
    device->setVisibleWindowCallback([&uictl, &headunit](int x, int y, int w, int h) { uictl->setVisibleWindow(x, y, w, h); headunit->setVisibleWindow(x, y, w, h); });
    // The vehicle's window is remembered across restarts: a phone that connects before the vehicle has announced it (Sync's USB link flapping at
    // start-up) is then advertised and laid out for the real window instead of the whole frame.
    if (!config.window_cache_path.empty()) {
        { std::ifstream f(config.window_cache_path); int x = 0, y = 0, w = 0, h = 0; if (f >> x >> y >> w >> h && w > 0 && h > 0) {
            std::cout << "[aa-bridge] window cache: " << w << "x" << h << " at " << x << "," << y << " (from " << config.window_cache_path << ")" << std::endl;
            uictl->setVisibleWindow(x, y, w, h); headunit->setVisibleWindow(x, y, w, h); } }
        uictl->setWindowCallback([path = config.window_cache_path](int x, int y, int w, int h) {
            const std::string tmp = path + ".tmp"; { std::ofstream f(tmp); f << x << " " << y << " " << w << " " << h << "\n"; } std::rename(tmp.c_str(), path.c_str()); });
    }
    device->setGeometryCallback([&uictl](int w, int h) { uictl->setTouchGeometry(w, h); });
    std::shared_ptr<radio::RadioController> radio_ctl;                               // internet radio (radio_enable): plays into the truck's MEDIA channel through the AvRelay gate
    if (config.radio_enable) {
        if (av && config.relay_audio) { radio_ctl = std::make_shared<radio::RadioController>(config, av); radio_ctl->setMediaRelay(media_relay); uictl->setRadio(radio_ctl); std::cout << "[aa-bridge] internet radio enabled (radio_enable=1)" << std::endl; }
        else std::cout << "[aa-bridge] radio_enable needs relay_audio=1; the radio stays off" << std::endl;
    }
    if (config.door_chime && av && config.relay_audio)          // the door prompt's chime: the camera can hide the toast, the speakers cannot be hidden
        uictl->setDoorSound([av, gain = config.door_chime_gain_pct](bool opening) { std::thread([av, pcm = doorChime(opening, gain)] { av->chime(pcm); }).detach(); });
    uictl->setPhoneReset([&bt](std::function<void(int)> done) { bt.forgetPhones(std::move(done)); });   // Settings > Phone Bluetooth: unpair the phones
    ui::setArtDir(config.art_dir);
    { std::vector<std::string> fb; std::stringstream ss(config.font_fallback); for (std::string p; std::getline(ss, p, ':');) if (!p.empty()) fb.push_back(p); ui::setFallbackFonts(fb); }
    uictl->setWifi(std::make_shared<NmWifi>());                // Settings > Wi-Fi: join the truck's hotspot (or any network) from the screen
    std::shared_ptr<obd::Poller> obdp;
    if (config.obd_enable) {                                   // vehicle data over the OBD-II port (own thread, own USB device; Energy page)
        obd::Poller::Options oo; oo.port = config.obd_port; oo.baud = config.obd_baud; oo.log_raw = config.obd_log_raw;
        obdp = std::make_shared<obd::Poller>(oo); obdp->start();
        uictl->setObdPairer(std::make_shared<BtObdPairer>());                                       // Settings > OBD adapter: scan and pair a Bluetooth ELM327 from the screen
        uictl->setObdAdapterHandler([obdp](const std::string& port) { obdp->setPort(port); });      // the saved choice now, and whenever it changes
        std::cout << "[aa-bridge] OBD-II poller started (port " << (config.obd_port.empty() ? "auto" : config.obd_port) << ", raw log " << (config.obd_log_raw ? "on" : "off") << ")" << std::endl;
    }
    auto veh_latest = std::make_shared<vehicle::Latest>();           // newest sensor-channel snapshot, also read by the 1 Hz tick (trip log)
    device->setVehicleSnapshotCallback([&uictl, veh_latest](const vehicle::Snapshot& s) { veh_latest->set(s); uictl->setVehicleSnapshot(s); });
    device->setVehicleCallback([&uictl, obdp](int what, int v) { uictl->setTruckSensor(what, v); if (obdp && what == 5 && v >= 0) obdp->setSpeedMps(v / 1000.0); });
    uictl->setPhoneSensorSink([&headunit](int driving_status, bool night) { headunit->setPhoneSensors(driving_status, night); });
    uictl->setGpsSourceSink([&headunit](int s) { headunit->setGpsSource(s); });
#ifdef AA_BRIDGE_DEBUG_SENSORS   // bench/test builds only: simulated sensor values from the Debug page
    uictl->setMotionOverrideSink([&headunit](int mode) { headunit->setMotionOverride(mode); });
    uictl->setGearOverrideSink([&headunit](int g) { headunit->setGearOverride(g); });
#endif
    if (config.relay_keys) {
        if (media_relay) {                                                                    // the phone player's now-playing and transport on the Pi's screens (pane, Radio page, Drive tab)
            media_relay->setKeySend([&headunit](int kc) { headunit->injectKey(kc, true, false); headunit->injectKey(kc, false, false); });
            uictl->setMedia(media_relay);
        }
        if (radio_ctl) radio_ctl->setPhoneKeys([&headunit](int kc) { headunit->injectKey(kc, true, false); headunit->injectKey(kc, false, false); });   // radio on = phone player paused, radio off = resumed
        auto swallow = std::make_shared<std::atomic<bool>>(false);                          // the Next / Prev press in progress belongs to the radio (its release must not reach the phone)
        device->setKeyCallback([&headunit, &uictl, swallow](int kc, bool down, bool lp, int) {
            if (kc == 87 || kc == 88) {                                                     // wheel Next / Previous: change station while the radio plays
                if (down) swallow->store(!lp ? uictl->radioStep(kc == 87 ? 1 : -1) : swallow->load());
                if (swallow->load()) return;
            }
            headunit->injectKey(kc, down, lp); });
    }
    device->setTouchFrameCallback([&uictl](const TouchFrame& f) { uictl->onTouchFrame(f); });

    // Start: the USB side first (below), then the compositor, the UI and the phone side
    compositor->setCameraPresenceCallback([&uictl](bool on) { uictl->setCameraPresent(on); });
    mark("everything constructed");
    // The truck sees the Pi's USB device as soon as the gadget binds, and gives up on a device that is slow to answer ("USB device not responding"): the USB side starts FIRST, before the
    // video pipeline, the UI and the phone side (what the truck's session needs from them is state that is set up a moment later; their setters are all safe before their start()).
    if (config.bt_pair_proxy && config.bt_pair_initiate) device->setCarAddressCallback([&bt](const std::string& a) { bt.pairWithCar(a); });
    if (config.bt_pair_proxy) device->setBtAddressProvider([&bt]() { return bt.pairAddress(); });
    if (config.aa_requires_truck) device->setTruckLinkCallback([&bt](bool up) { bt.setAaAvailable(up); });   // wireless Android Auto is offered to the phone only while the truck is on the USB link
    if (config.bt_bootstrap) bt.start(); else std::cout << "[aa-bridge] Bluetooth bootstrap disabled by config (bt_bootstrap=0)" << std::endl;
    device->start(); mark("USB side (device) started");

    compositor->start(); mark("compositor started");
    uictl->start(); mark("UI started");
    headunit->start(); mark("phone side (head unit) started");
    { std::ifstream s("/var/lib/aa-bridge/cert-refresh.status"); std::string line; if (std::getline(s, line)) std::cout << "[Cert] last start-up refresh over home Wi-Fi: " << line << std::endl; }
    {   // Which phone-side certificate are we presenting to the vehicle, and when does it stop working? (Sync 4 rejects an expired one: AUTH_COMPLETE -24.)
        // The Pi has no RTC, so its own "days left" would be wrong: log the absolute date; check it on a machine with a real clock.
        if (FILE* f = fopen(config.md_cert.c_str(), "r")) {
            if (X509* x = PEM_read_X509(f, nullptr, nullptr, nullptr)) {
                BIO* b = BIO_new(BIO_s_mem()); ASN1_TIME_print(b, X509_get0_notAfter(x)); char buf[64] = {0}; int n = BIO_read(b, buf, sizeof buf - 1); if (n < 0) n = 0; buf[n] = 0;
                std::cout << "[Cert] phone-side certificate " << config.md_cert << " valid until: " << buf << " (the Pi clock is not trusted, no days-left here)" << std::endl; BIO_free(b); X509_free(x);
            } else std::cout << "[Cert] WARNING: cannot parse " << config.md_cert << std::endl;
            fclose(f);
        } else std::cout << "[Cert] WARNING: cannot open " << config.md_cert << std::endl;
    }
    std::thread([] {   // this start is healthy once ~10 s of video has been encoded: clear the safe-mode counter (see SAFE MODE above)
        while (g_frame_progress.load() < 300) std::this_thread::sleep_for(std::chrono::seconds(1));
        { std::ofstream f("/var/lib/aa-bridge/unhealthy-starts", std::ios::trunc); f << 0 << "\n"; }
        std::cout << "[Experiments] video healthy: safe-mode counter cleared" << std::endl;
    }).detach();
    HangWatchdog hang_wd(config.hang_watchdog_s > 0 ? config.hang_watchdog_s : 1000000000);
    hang_wd.start();   // pings systemd only while frames flow; harmless when the unit has no WatchdogSec
    WifiWatch wifi_watch;
    if (config.wifi_watch) wifi_watch.start();
    ThreadCpuReporter cpu_report; cpu_report.start(5);
    std::cout << "[aa-bridge] Running. Ctrl+C to stop." << std::endl;

    int tick = 0, ckpt_tick = 0; trip::Consumption cons; int64_t next_point_ms = 0;
    trip::EventDetector events(trip::EventConfig::from(config));      // charge/plug/temperature/12 V/battery/preconditioning events (toasts)
    // Trip and charge log (needs the OBD poller). The Pi has no clock battery, and the clock it restores at boot is the time it was last switched off: wall time is only
    // given out once NTP has really synced it (systemd-timesyncd's flag file, or the kernel's own "clock is synchronised" state), and the trip log records nothing before that.
    auto wallNow = []() -> int64_t {
        const time_t t = time(nullptr); if (t <= 1735689600) return 0;
        struct timex tx; std::memset(&tx, 0, sizeof tx);
        const bool synced = ::access("/run/systemd/timesync/synchronized", F_OK) == 0 || (::adjtimex(&tx) != TIME_ERROR && !(tx.status & STA_UNSYNC));
        return synced ? (int64_t)t : 0; };
    std::unique_ptr<trip::TripStore> tstore; std::unique_ptr<trip::TripLog> tlog; std::string boot_id;
    trip::AsyncWriter writer;                                           // file writes happen here, never on the main loop. Declared AFTER the store: locals are destroyed in reverse order, so the writer finishes its queue while the store still exists
    if (config.obd_enable) {
        tstore = std::make_unique<trip::TripStore>(config.trip_log_dir, config.telemetry_conf);   // queues records for upload only when the user created telemetry.conf
        tstore->setMergeGap(config.trip_merge_gap_s);
        if (!tstore->init()) std::cout << "[Trip] log directory " << config.trip_log_dir << " is not usable: trips are shown but not saved" << std::endl;
        trip::TripLog::Cfg tc; tc.park_s = config.trip_park_s; tc.pack_sign = config.ev_pack_sign;
        { std::ifstream bf("/proc/sys/kernel/random/boot_id"); std::string b; std::getline(bf, b); b.erase(std::remove(b.begin(), b.end(), '-'), b.end()); tc.boot_id = b.empty() ? "unknownboot" : b; }
        tlog = std::make_unique<trip::TripLog>(tc); boot_id = tc.boot_id;
        if (tlog->restore(tstore->readCheckpoint())) {                  // a trip or charge was open when the power went: keep what we know of it
            for (const trip::Record& r : tlog->drain()) { std::cout << "[Trip] recovered after a power loss: " << (r.kind == trip::Record::TRIP ? "trip " : "charge ") << r.id << std::endl; tstore->append(r); }
        }
        tstore->writeCheckpoint("");
        uictl->setTrackLookup([&tstore](const std::string& id, std::vector<trip::Point>& out) { return tstore && tstore->track(id, out); });
        std::cout << "[Trip] trip and charge log in " << config.trip_log_dir << std::endl;
    }
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (obdp && ++tick % 10 == 0) {                                          // 1 Hz: ONE snapshot feeds the Energy page and the event detector
            const obd::Snapshot snap = obdp->snapshot();
            uictl->setEnergy(snap);
            for (const trip::Event& e : events.tick(snap)) {
                std::cout << "[Event] " << trip::eventName(e.type) << ": " << e.text << std::endl;
                if (config.toast_enable) uictl->pushToast(e.text, e.severity, e.icon);
            }
            {
                const vehicle::Snapshot vs = veh_latest->get(); const bool have_v = veh_latest->have();
                const obd::Snapshot ms = vehicle::withVehicle(snap, have_v ? &vs : nullptr); const int64_t n = ms.now_ms; const double nan = std::nan("");
                const double spd = ms.speed_mps.fresh(n, 5000) ? ms.speed_mps.v : (have_v && vs.speed_mps.fresh(n, 5000)) ? vs.speed_mps.v : 0;
                cons.tick(n, spd, ms.pack_kw.fresh(n, 3000) ? ms.pack_kw.v : nan);
                uictl->setConsumption(cons.view());
                if (tstore && have_v && n >= next_point_ms && vs.lat.fresh(n, 10000) && vs.lon.fresh(n, 10000)) {      // a position every 5 s for the live sender (stored only if live_url is configured)
                    next_point_ms = n + 5000;
                    trip::LivePoint lp; lp.mono_ms = n; lp.wall_s = wallNow(); lp.lat = vs.lat.v; lp.lon = vs.lon.v; lp.kph = spd * 3.6;
                    if (vs.alt_m.fresh(n, 10000)) lp.alt_m = vs.alt_m.v;
                    if (vs.bearing_deg.fresh(n, 10000)) lp.bearing = vs.bearing_deg.v;
                    if (ms.soc.fresh(n, 10000)) lp.soc = ms.soc.v;
                    if (ms.energy_kwh.fresh(n, 20000)) lp.kwh = ms.energy_kwh.v;
                    trip::TripStore* st = tstore.get(); const std::string bid = boot_id; writer.post([st, bid, lp] { st->appendPoint(bid, lp); });
                }
            }
            if (tlog) {
                const vehicle::Snapshot vs = veh_latest->get(); const bool have_v = veh_latest->have();
                tlog->tick(snap, have_v ? &vs : nullptr, wallNow());
                const std::vector<trip::Record> fin = tlog->drain();
                for (const trip::Record& r : fin) {
                    std::cout << "[Trip] finished " << (r.kind == trip::Record::TRIP ? "trip " : "charge ") << r.id << " (" << r.end_reason << ") " << (r.kind == trip::Record::TRIP ? std::to_string(r.dist_km) + " km " : std::to_string(r.kwh_pack) + " kWh ") << "flags " << r.flags << std::endl;
                    trip::TripStore* st = tstore.get(); writer.post([st, r] { st->append(r); });
                }
                if (!fin.empty() || ++ckpt_tick >= 30) { ckpt_tick = 0; trip::TripStore* st = tstore.get(); const std::string ck = tlog->checkpoint(); writer.post([st, ck] { st->writeCheckpoint(ck); }); }   // every 30 s and after each record
                trip::TripView tv; tv.have = true; tv.trip_open = tlog->tripOpen(); tv.charge_open = tlog->chargeOpen();
                if (tv.trip_open) tv.cur_trip = tlog->currentTrip();
                if (tv.charge_open) tv.cur_charge = tlog->currentCharge();
                tv.recent = tstore->recent(40);
                uictl->setTripView(tv);
            }
        }
    }
    if (tlog) {                                                          // clean shutdown: finish what is open and write it before the writer drains
        tlog->flush(wallNow());
        for (const trip::Record& r : tlog->drain()) { trip::TripStore* st = tstore.get(); writer.post([st, r] { st->append(r); }); }
        trip::TripStore* st = tstore.get(); writer.post([st] { st->writeCheckpoint(""); });
    }

    std::cout << "[aa-bridge] Shutting down..." << std::endl;
    if (obdp) obdp->stop();
    device->stop();
    headunit->stop();
    uictl->stop();
    compositor->stop();

    gst_deinit();
    return 0;
}
