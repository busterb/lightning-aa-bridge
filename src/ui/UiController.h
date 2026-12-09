#pragma once
#include <array>
// UiController: owns the display mode + prefs + on-screen menu. Applies layouts
// to the compositor, routes Sync 4 touches (menu | camera window | phone),
// persists prefs, and accepts text commands on a control FIFO.
//
// Control FIFO commands (one per line):  echo "mode pip" > /run/aa-bridge/control
//   mode aa|cam|split|pip      switch display mode now
//   start aa|cam|split|pip     "always start on" preference (saved)
//   corner tl|tr|bl|br | size s|m|l | split 0.25..0.85 (Debug divider drag; 0 = automatic) | autocam 0|1   (saved)
//   roi x y w h  /  roi reset  camera safe zone, normalised 0..1 (saved)
//   phone 0|1 | camera 0|1     presence (until HeadUnit/RTSP report it)
//   reverse 0|1                gear = reverse (auto-camera when enabled)
//   moving 0|1                 vehicle moving (informational; the menu is never locked)
//   touch X Y d|m|u            inject a touch in truck-touch coordinates (remote testing)
//   menu open|close|settings   show / hide the pill, or open the Settings page
//   camfill 0|1 | mirror 0|1 | flip 0|1 | zoom 1..4 | zoomreset   camera view (saved)
//   start settings             "always start on Settings"
//   theme auto|dark|light      appearance (saved)
//   save                       persist prefs now
#include <atomic>
#include <chrono>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "ObdPairer.h"
#include "WifiConnector.h"
#include "RadioControl.h"
#include "MediaControl.h"
#include "AudioLevels.h"
#include "viz/Hud.h"
#include "viz/ArtPlayer.h"
#include "viz/VizPlayer.h"
#include "../vehicle/VehicleSnapshot.h"
#include "../trip/TripView.h"
#include "../trip/Consumption.h"
#include <utility>
#include "../TouchFrame.h"
#include "../Config.h"
#include "../compositor/Compositor.h"
#include "Gfx.h"
#include "InputRouter.h"
#include "Layout.h"
#include "Menu.h"
#include "../obd/Obd.h"
#include "../headunit/BtSnapshot.h"

namespace ui {

class UiController {
public:
    UiController(const Config& cfg, std::shared_ptr<Compositor> comp);
    ~UiController();

    void start();
    void stop();

    // state inputs
    void setPhonePresent(bool v);
    void setSyncFn(std::function<void()> f) { std::lock_guard<std::mutex> l(m_); sync_fn_ = std::move(f); }
    void setDoorSound(std::function<void(bool opening)> f) { std::lock_guard<std::mutex> l(m_); door_sound_ = std::move(f); }   // the door prompt appeared: play the chime (must not block: it runs under the UI lock)
    void setUiConfigSender(std::function<void(int l, int r, int t, int b)> f) { std::lock_guard<std::mutex> l(m_); ui_config_cb_ = std::move(f); }   // asks the phone for a new UI region
    void reshapeReply();                                                                                                                      // the phone answered UpdateUiConfig
    void onPhoneVideo();
    void setCameraPresent(bool v);
    void setReverse(bool v);
    void setMoving(bool v);
    // Everything the truck's sensor channel reports (what: 1 reverse, 2 moving, 3 gear enum, 4 parking brake, 5 speed m/s*1000, 6 driving-status mask, 7 night mode).
    void setTruckSensor(int what, int value);
    // What the phone is told about driving status / night mode (decided here: the vehicle's value; bench/test builds: or a Debug simulation). Called whenever either changes
    // and once when installed.
    void setPhoneSensorSink(std::function<void(int driving_status, bool night)> sink);
#ifdef AA_BRIDGE_DEBUG_SENSORS   // bench/test builds only: the Debug page's simulated sensor values (compiled out of release builds)
    void setMotionOverrideSink(std::function<void(int mode)> sink) { std::lock_guard<std::mutex> l(m_); motion_sink_ = std::move(sink); }   // Debug driving-status row
    std::function<void(int)> motion_sink_; int sent_motion_ = -1;
    void setGearOverrideSink(std::function<void(int g)> sink) { std::lock_guard<std::mutex> l(m_); gear_sink_ = std::move(sink); sent_gear_ = -1; evalSensorsLocked(); }   // Debug Gear row
    std::function<void(int)> gear_sink_; int sent_gear_ = -1;
#endif
    // Battery preconditioning toggle (staged; only when config precondition_button=1). The sink is told every change the USER makes; setPreconditionState() is for
    // the other direction (e.g. the vehicle / Maps started it). State is never saved: always OFF after a restart.
    void setPreconditionSink(std::function<void(bool on)> sink) { std::lock_guard<std::mutex> l(m_); precond_sink_ = std::move(sink); }
    void setPreconditionState(bool on);
    void setGpsSourceSink(std::function<void(int)> f) { gps_sink_ = std::move(f); }   // Settings > GPS source -> HeadUnit (0 vehicle, 1 phone)
    std::function<void(int)> gps_sink_;
    bool wake_swallow_ = false;                                   // a wake-zone tap is in progress: its moves/up are not forwarded
    // Vehicle data (OBD-II poller) for the Energy page: a fresh snapshot ~1/s. Only re-renders while the page is shown.
    void setEnergy(const obd::Snapshot& s);
    void setConsumption(const trip::Consumption::View& v) { std::lock_guard<std::mutex> l(m_); cons_ = v; }   // 1 Hz from main: the Wh/mi history (Energy tab)
    void setTripView(const trip::TripView& v) { std::lock_guard<std::mutex> l(m_); trip_view_ = v; }   // 1 Hz from main: the live trip/charge and the newest finished records (Trips tab)
    void setTrackLookup(std::function<bool(const std::string&, std::vector<trip::Point>&)> f) { std::lock_guard<std::mutex> l(m_); track_lookup_ = std::move(f); }   // GPS track of a record finished since boot (detail map)
    void pushToast(const std::string& text, int level = 0, int icon = 0);   // an event toast on the Android Auto screen: queued (max 4), de-duplicated, shown toast_ms (faults toast_fault_ms) with toast_gap_ms between them; never opens the pill
    void setVehicleSnapshot(const vehicle::Snapshot& s) { std::lock_guard<std::mutex> l(m_); veh_ = s; veh_have_ = true; }   // everything the truck sends on the sensor channel (Vehicle tab)
    bool energyShown() const { return cfg_.obd_enable; }
    // Bluetooth for Settings > Connections: BtBootstrap's snapshot (every nudge tick and after an action; re-renders only while the page is up and
    // something changed), and where the page's two-tap actions go: kind 1 = forget the phone with this address, 2 = reset (forget all phones).
    void setBluetooth(const BtSnapshot& s);
    void setBluetoothActionSink(std::function<void(int kind, std::string addr)> sink) { std::lock_guard<std::mutex> l(m_); bt_sink_ = std::move(sink); }
    bool preconditionOn() const { std::lock_guard<std::mutex> l(m_); return precond_ != 0; }
    void setVisibleWindow(int x, int y, int w, int h);              // from the SDR video margins (AAP UI resolution); w==0: none advertised
    void setTouchGeometry(int touch_w, int touch_h);                 // from service discovery

    // touch path: Sync 4 -> here. Phone-bound touches go to the forwarder already remapped.
    using PhoneTouch = std::function<void(const TouchFrame&)>;     // every finger, phone-frame coordinates
    void setPhoneTouchForwarder(PhoneTouch f) { std::lock_guard<std::mutex> l(m_); forward_ = std::move(f); }
    void onTouch(int x, int y, int action);
    // Every touch event with ALL fingers (touch-space coordinates). Gestures that start on the phone are forwarded in full (two-finger map zoom
    // etc.); a pinch that starts on the PiP window resizes the PiP instead.
    void onTouchFrame(const TouchFrame& f);

    void setMode(Mode m);
    // The second pane of Window and Split shows the camera, a compact Energy panel or a compact Radio panel (resolvePane: the saved choice among what is available;
    // automatic = the camera if there is one, else Energy when the OBD poller is on). With camera_enable=0 a request for the full-screen camera opens the Energy page;
    // with no pane content at all every pane-bearing mode falls back to Android Auto.
    PaneContent paneContent() const { return resolvePane(cfg_.camera_enable, cfg_.obd_enable, cfg_.radio_enable, pane_pref_.load()); }
    bool panePanel() const { const PaneContent c = paneContent(); return c == PaneContent::Energy || c == PaneContent::Radio || c == PaneContent::Both; }     // drawn panel(s) instead of the camera picture
    bool paneEnergy() const { const PaneContent c = paneContent(); return c == PaneContent::Energy || c == PaneContent::Both; }
    bool paneRadio() const { const PaneContent c = paneContent(); return c == PaneContent::Radio || c == PaneContent::Both; }
    // the camera picture is what the user sees and drags: full-screen, or in Split while the pane shows the camera
    bool camPaneShown() const { return mode_ == Mode::FullCam || (mode_ == Mode::Split && paneContent() == PaneContent::Camera); }
    Mode allowedMode(Mode m) const {
        if (cfg_.camera_enable) return m;
        if (m == Mode::FullCam) return cfg_.obd_enable ? Mode::Energy : Mode::FullAA;
        if (m == Mode::Pip || m == Mode::Split) return paneContent() != PaneContent::None ? m : Mode::FullAA;
        return m;
    }
    void command(const std::string& line);

    Mode mode() const { std::lock_guard<std::mutex> l(m_); return mode_; }
    Screen screen() const { std::lock_guard<std::mutex> l(m_); return menu_.screen(); }
    bool buttonSelected(int id) const { std::lock_guard<std::mutex> l(m_); return menu_.selected(id); }
    Layout liveLayoutApplied() const { std::lock_guard<std::mutex> l(m_); return live_applied_v_; }     // what the compositor was last given (tests)
    Rect buttonRect(int id) const {                     // window-space rect of a widget currently on screen (tests, diagnostics); empty if none
        std::lock_guard<std::mutex> l(m_);
        for (const auto& b : menu_.buttons()) if (b.id == id) return b.rect;
        return {};
    }
    void zoomLagTickLocked(int64_t now); int64_t zoom_lag_since_ms_ = 0; int zoom_lag_resets_ = 0;   // zoom self-heal (mixer lag with a zoomed camera)
    bool live_applied_ = false; Layout live_applied_v_;                           // last live layout given to the compositor (dedup)
    void setWindowCallback(std::function<void(int, int, int, int)> f) { std::lock_guard<std::mutex> l(m_); window_cb_ = std::move(f); }   // the vehicle's window changed (cached by main)
    std::function<void(int, int, int, int)> window_cb_;
    bool splitDragOn() const { return cfg_.split_drag || prefs_.split_drag; }   // config or the Debug toggle
    bool layoutCameraLive() const { std::lock_guard<std::mutex> l(m_); return layout_.camera.live; }
    bool layoutPhoneLive() const { std::lock_guard<std::mutex> l(m_); return layout_.phone.live; }
    int overlayAlphaAt(int x, int y) const {            // alpha of the window overlay at window pixel (x,y): 0 = see-through (tests: is the PiP hole where the camera is?)
        std::lock_guard<std::mutex> l(m_);
        if (x < 0 || y < 0 || x >= canvas_.w() || y >= canvas_.h()) return -1;
        return canvas_.data()[((size_t)y * canvas_.w() + x) * 4 + 3];
    }
    Rect phoneRect() const { std::lock_guard<std::mutex> l(m_); return layout_.phone.rect; }
    Rect cameraRect() const { std::lock_guard<std::mutex> l(m_); return layout_.camera.rect; }
    Prefs prefs() const { std::lock_guard<std::mutex> l(m_); return prefs_; }
    int energyTab() const { std::lock_guard<std::mutex> l(m_); return energy_tab_; }       // selected tab of the full Energy page (tests, diagnostics)
    Model modelSnapshot() const { std::lock_guard<std::mutex> l(m_); return modelLocked(); }
    unsigned overlayRenders() const { std::lock_guard<std::mutex> l(m_); return overlay_renders_; }   // how many times the overlay was drawn (tests: a static page must not be redrawn every second)   // what the overlay is drawn from (tests, screenshots)

    // On-screen pairing of a Bluetooth OBD-II adapter (Settings > OBD adapter). The pairer does the BlueZ work; the handler receives the poller's port
    // ("bt:AA:BB:..." or "" for auto) now and whenever the choice changes. Both are optional (without a pairer the Settings row opens an empty page).
    void setObdPairer(std::shared_ptr<ObdPairer> p) { std::lock_guard<std::mutex> l(m_); pairer_ = std::move(p); }
    void setObdAdapterHandler(std::function<void(const std::string&)> f) { std::lock_guard<std::mutex> l(m_); obd_cb_ = std::move(f); notifyObdAdapterLocked(); }

    // On-screen Wi-Fi for the Pi's own uplink (Settings > Wi-Fi): scan, pick, type the password on the screen keyboard. NetworkManager keeps the profile and the
    // password; nothing is stored here and the password is wiped when the keyboard closes. Optional: without a connector the Settings row is absent.
    void setWifi(std::shared_ptr<WifiConnector> w) { std::lock_guard<std::mutex> l(m_); wifi_ = std::move(w); }
    // Settings > Phone Bluetooth: forget every paired phone (a stale bond is the usual reason a phone cannot connect). The function starts the work in the background and
    // calls back with how many phones it removed (-1 = Bluetooth not reachable). Without one the Settings row is absent.
    void setPhoneReset(std::function<void(std::function<void(int)>)> f) { std::lock_guard<std::mutex> l(m_); phone_reset_ = std::move(f); }
    // Steering-wheel Next / Previous while the radio is on: the next / previous station in list order, wrapping. False (nothing done) when the radio is off: the key is the phone's then.
    bool radioStep(int dir);
    bool radioStepLocked(int dir);
    void setTempo(std::function<float()> f) { std::lock_guard<std::mutex> l(m_); tempo_ = std::move(f); }   // tempo of what the truck plays (AvRelay), shown on the Debug page; 0 = no steady beat
    void setVizMain(bool on) { std::lock_guard<std::mutex> l(m_); viz_main_ = on && viz_ok_; if (viz_main_) art_main_ = false; applyLocked(); }   // the visualiser takes the place of Android Auto in the full / window / split views
    void setArtMain(bool on) { std::lock_guard<std::mutex> l(m_); art_main_ = on && art_ok_; if (art_main_) viz_main_ = false; applyLocked(); }   // the art gallery takes the place of Android Auto
    bool galleryRunning() const { std::lock_guard<std::mutex> l(m_); return (bool)art_; }
    bool vizRunning() const { std::lock_guard<std::mutex> l(m_); return (bool)viz_; }   // the clip player is up (the visualiser is the main picture and shown)
    void setStreamInfo(std::function<std::string()> f) { std::lock_guard<std::mutex> l(m_); stream_ = std::move(f); }   // one-line description of the audio streaming to the truck, shown on the Debug page
    void setAudioLevels(std::shared_ptr<AudioLevels> a) { std::lock_guard<std::mutex> l(m_); audio_ = std::move(a); }   // the spectrum of what the truck plays (AvRelay), for the pane visualiser
    void setMedia(std::shared_ptr<MediaControl> r) { std::lock_guard<std::mutex> l(m_); media_ = std::move(r); }   // the phone player's now-playing and keys (RawRelay); without it the panes keep showing the station
    void setRadio(std::shared_ptr<RadioControl> r) { std::lock_guard<std::mutex> l(m_); radio_ = std::move(r); }   // internet radio (config radio_enable); without it the pane and page stay out of the way

    static bool loadPrefs(const std::string& path, Prefs& p);
    static bool savePrefs(const std::string& path, const Prefs& p);
    // Pure parse of one line of /run/aab-update-status ("idle EPOCH" | "checking" | "downloading BYTES TOTAL VERSION" | "installing VERSION" | "staged VERSION" | "failed REASON")
    // into the two Debug-page SOFTWARE row strings. now_s: wall-clock seconds (for the "Checked N s ago" hint). Unknown/garbage lines leave label/hint empty (Menu shows its own default).
    static void parseUpdateStatus(const std::string& line, int64_t now_s, std::string& label, std::string& hint);

private:
    // *Locked helpers require m_ held
    void applyLocked();
    void renderOverlayLocked();
    void repushOverlayLocked();       // 1 Hz keepalive: re-send the last overlay without re-rendering
    void renderCalibLocked();
    bool pinchLocked(const TouchFrame& f);
    void onTouchLocked(int x, int y, int action, const TouchFrame* frame);
    void updateBaseLocked();          // Android Auto splash as the video base layer (when the phone pane is wanted but not live)
    std::array<int, 7> base_key_{}; bool base_key_valid_ = false;
    void applyLayoutOnlyLocked();     // compute + push the layout (no logging / overlay / status): cheap enough for live gestures
    void setVisibleLocked(int x, int y, int w, int h);
    void windowChangedLocked(bool changed);               // tell a live phone the new layout, cache the window   // the part of the output frame the head unit actually shows
    Model modelLocked() const;
    bool obdPairTickLocked();                                  // pairing progress -> prefs / redraw
    void notifyObdAdapterLocked();
    std::shared_ptr<ObdPairer> pairer_; std::function<void(const std::string&)> obd_cb_;
    unsigned obd_serial_ = 0; mutable ObdPairState obd_shown_;   // obd_shown_: the device list as last drawn (a tap picks from what the user saw)
    bool wifiTickLocked();                                     // Wi-Fi progress -> redraw; wipes a password left behind when the keyboard is gone
    std::function<void(std::function<void(int)>)> phone_reset_; std::string phones_msg_; bool phones_busy_ = false, phones_dirty_ = false;
    std::shared_ptr<WifiConnector> wifi_; unsigned wifi_serial_ = 0; mutable WifiState wifi_shown_;   // wifi_shown_: the network list as last drawn (a tap picks from what the user saw)
    std::string wifi_target_, wifi_pw_; int wifi_layer_ = 0; bool wifi_show_ = false;
    struct RadioRow { std::string name, url; };
    std::shared_ptr<MediaControl> media_; unsigned media_serial_ = 0;
    bool art_ok_ = false, art_main_ = false; std::string art_caption_;   // the art gallery: pictures installed; it is the main picture; the caption last given to the badge
    bool viz_ok_ = false, viz_main_ = false; Rect viz_rect_, radio_area_; std::vector<uint8_t> viz_frame_; std::array<int, 4> viz_win_{}; int64_t viz_rate_ms_ = 0;   // the visualiser: clips installed; the full output frame the clip is placed into; the window it fills
    void vizSyncLocked();                                  // start / stop / resize the clip player to match the mode and the window
    std::function<float()> tempo_; int tempo_shown_ = -1; int64_t tempo_ms_ = 0; std::function<std::string()> stream_; std::string stream_text_;      // Debug page tempo readout and when it was last sampled
    std::shared_ptr<AudioLevels> audio_; bool viz_active_ = false; std::atomic<bool> viz_fast_{false}; int64_t viz_ms_ = 0; float viz_lvl_[kBands] = {}, viz_peak_[kBands] = {};      // the pane visualiser: the truck audio's spectrum, redrawn at 30 Hz while it moves
    bool vizPaneLocked() const { return audio_ && paneRadio() && (mode_ == Mode::Pip || mode_ == Mode::Split) && menu_.screen() != Screen::Radio; }
    bool vizTickLocked(int64_t now);
    double splitMaxLocked() const { return splitMaxFor(panePanel() ? (paneContent() == PaneContent::Both ? 2 : 1) : 0); }   // how much of the height the phone may take (the panes below keep their minimum)
    mutable std::shared_ptr<const std::string> art_src_; mutable std::shared_ptr<const Bitmap> art_bmp_;       // the cover as sent, and its decoded + scaled copy (decoded once per cover)
    bool mediaTickLocked();
    std::shared_ptr<RadioControl> radio_; unsigned radio_serial_ = 0; int radio_page_ = 0;
    mutable std::vector<RadioRow> radio_rows_;                // the list as last drawn: a tap picks from what the user saw
    bool radioTickLocked();                                    // radio progress -> redraw (only while its pane or page is up)
    bool radioShownLocked() const { return radio_ && ((paneRadio() && (mode_ == Mode::Pip || mode_ == Mode::Split)) || menu_.screen() == Screen::Radio || (mode_ == Mode::Energy && energy_tab_ == 0)); }   // (the Drive tab shows a playing station)
    std::vector<RadioRow> radioList(const RadioState& s) const;   // the stations in list order
    void radioPlayLocked(const std::string& url);              // play it and remember it as the last station
    void applyIntentLocked(const Intent& it);
    void handleUiTouchLocked(const Routed& r);
    void panLocked(int ox, int oy, int action);
    void dragPipLocked(int ox, int oy, int action);           // one-finger drag of the PiP window: follows the finger, snaps to a corner on release
    enum class PipDrag { None, Pending, Dragging } pipd_ = PipDrag::None; int pipd_sx_ = 0, pipd_sy_ = 0, pipd_rx_ = 0, pipd_ry_ = 0; int64_t pipd_render_ms_ = 0, pipd_gap_ms_ = 80; bool pipd_dirty_ = false;
    void commandLocked(const std::string& line, bool& save, bool& ok);
    void splitDragLocked(int ox, int oy, Action a);            // the Split divider: follows the finger (phone pane = placeholder), commits 700 ms after release
    void splitCommitLocked(int64_t now);
    // Split divider drag state. split_hold_: keep the phone pane on its placeholder until the phone has re-laid its UI out for the new pane (or gave up).
    bool split_drag_ = false, split_hold_ = false; double split_frac_ = 0.5; int split_edge_ = 0; int64_t split_commit_ms_ = 0; bool split_pending_ = false; int64_t split_render_ms_ = 0;
    Mode shown_mode_ = Mode::FullCam; int64_t mode_changed_ms_ = -1000000;   // for the mode toast
    std::string build_tag_;                                    // /etc/aa-bridge-build (written by the deploy script)
    void writeStatusLocked();
    static int64_t nowMs();
    void loop();

    Config cfg_;
    std::shared_ptr<Compositor> comp_;
    mutable std::mutex m_;
    Prefs prefs_;
    std::atomic<int> pane_pref_{-1};      // prefs_.pane_content, mirrored so paneContent() needs no lock (it is read from const helpers on any thread)
    Mode mode_ = Mode::FullCam, prev_mode_ = Mode::FullCam;
    bool cam_main_ = false; Mode cam_main_mode_ = Mode::Split;   // the camera shows on the main picture of the window / split (a tap on its inset); it ends when the mode changes or the panel goes
    Mode pane_return_ = Mode::Split;     // where the Energy page's minimize button goes back to: the window / split it was opened from
    bool ptap_ = false; int ptap_x_ = 0, ptap_y_ = 0;   // a press on a panel pane that has not moved yet: lifting the finger there maximizes the panel
    void paneTapLocked(int ox, int oy, int action);
    int64_t phone_session_ms_ = 0;
    // truck sensors as reported (-1 = not reported) and what we last told the phone
    bool truck_reverse_ = false, truck_moving_ = false;
    int truck_gear_ = -1, truck_pb_ = -1, truck_speed_e3_ = -1, truck_driving_ = -1, truck_night_ = -1;
    int sent_driving_ = -1, sent_night_ = -1;
    std::function<void(int, bool)> sensor_sink_;
    std::function<void(bool)> precond_sink_;
    int precond_ = 0;                                   // transient
    vehicle::Snapshot veh_; bool veh_have_ = false;   // last sensor-channel snapshot (Vehicle tab)
    obd::Snapshot obd_; bool obd_have_ = false; int64_t energy_render_ms_ = 0;
    double obd_rate_ = 0; uint32_t rate_replies_ = 0; int64_t rate_ms_ = 0;   // adapter replies per second (the status line shows the rate, a running total only grows)
    std::string obdLinkLocked(const obd::Snapshot& s) const;
    uint64_t liveSigLocked() const;                                           // hash of everything the live Energy page draws: the 1 Hz refresh is skipped while it is unchanged
    uint64_t live_sig_ = 0; unsigned overlay_renders_ = 0;                  // the adapter's status line, same on every Energy tab   // last vehicle-data snapshot (Energy page)
    void fillEnergyLocked(Model& m) const;
    BtSnapshot bt_; bool bt_have_ = false;                 // last Bluetooth snapshot (Connections page)
    std::function<void(int, std::string)> bt_sink_;
    void fillVehicleLocked(Model& m, const obd::Snapshot& s) const;
    void fillTripsLocked(Model& m) const;                      // the Trips tab: list pages, or the detail of one record
    std::vector<trip::Record> tripItemsLocked() const;         // live trip, live charge, then the finished records (newest first)
    trip::Consumption::View cons_;
    trip::TripView trip_view_; int trip_page_ = 0; bool trip_sel_ = false; std::string trip_sel_id_;
    std::function<bool(const std::string&, std::vector<trip::Point>&)> track_lookup_;                    // the Vehicle tab: everything on the sensor channel
    bool energyTabTickLocked(int64_t now);
    // The gate / garage countdown prompt: `door <name> <seconds>` on the control FIFO (from aa-bridge-door watch) shows "Opening <name> in N s" with a Cancel button; Cancel sends
    // "cancel <name>" down the door socket (the watcher is waiting for it before it opens anything). `door clear` removes the prompt. The bridge never opens a door itself.
    std::function<void(bool opening)> door_sound_;
    std::string door_name_, door_label_, door_verb_ = "Opening"; int64_t door_until_ms_ = 0; int door_shown_s_ = -1;   // `door <name> <seconds> [opening|closing]`
    bool doorTickLocked(int64_t now);
    // The nearest gate / garage opener, as aa-bridge-door pushes it over the door socket (cfg_.door_socket_path; see doorSocketOpen: name, label, state, auto, distance; gone when the service
    // disconnects or says nothing for 20 s), shown while the combined Split pane (Energy + Radio) is up. The pane's buttons send "skip|unskip|open|close <name>" back; the watcher does the rest.
    bool doorNearTickLocked(int64_t now);
    bool comboShown() const { return mode_ == Mode::Split && paneEnergy() && paneRadio(); }
    bool stripWanted() const { return cfg_.door_widget && mode_ == Mode::Pip && paneEnergy() && paneRadio(); }      // the Energy + Radio window could show the door strip
    bool stripShown() const { return stripWanted() && door_have_; }                                              // ... and does: a door is near (the window is taller by the strip then)
    bool doorWidgetShown() const { return comboShown() || stripWanted(); }                                       // the status file is read for either
    // In Park (gear 101) the filesystem is synced at once and every 30 s: the truck cuts the Pi's power some time after the ignition goes off. sync_fn_ is ::sync (tests replace it).
    std::function<void()> sync_fn_; int64_t park_sync_ms_ = 0;
    bool inParkLocked() const { return truck_gear_ == 101 || (truck_gear_ < 0 && !moving_); }   // before the truck has reported a gear: parked if it is not moving
    void parkSyncTickLocked(int64_t now);
    bool door_have_ = false; std::string door_near_name_, door_near_state_; int door_near_ft_ = 0; std::string door_near_auto_, door_near_label_; int64_t door_auto_hold_until_ms_ = 0; int64_t door_busy_until_ms_ = 0; bool door_busy_shown_ = false;
    // The door service's link (see doorSocketOpen): the bridge listens, aa-bridge-door connects and stays connected. Loop thread owns the descriptors; all of it is under m_.
    std::string door_hidden_name_;                         // Split: the door whose card was dismissed to show the camera (cleared when no door is near)
    CropPx camera_view_crop_;                              // the camera frame's crop for the full picture (safe zone and zoom), for the inset
    int door_listen_fd_ = -1, door_fd_ = -1; std::string door_rx_; bool door_in_have_ = false; std::string door_in_name_, door_in_label_, door_in_state_, door_in_auto_; int door_in_ft_ = 0; int64_t door_in_ms_ = 0;
    int64_t door_fix_ms_ = 0;                               // when the truck's position was last pushed to the door service
    void doorFixTickLocked(int64_t now);
    void doorSocketOpen(); void doorSocketClose();
    void doorAcceptLocked(); void doorReadLocked(); void doorDropLocked(const char* why); void doorLineLocked(const std::string& line); bool doorSendLocked(const std::string& line);
    bool toastTickLocked(int64_t now);                         // start the next toast / expire the current one; true when the picture needs a redraw
    struct ToastItem { std::string text; int level, icon, ms; };
    std::deque<ToastItem> toast_q_; std::string toast_text_; int toast_level_ = 0, toast_icon_ = 0; int64_t toast_until_ms_ = 0, toast_end_ms_ = 0;                     // plug-in debounce and the Charging auto-switch; true when the page needs a redraw
    int energy_tab_ = 0;                                       // selected tab of the full Energy page (0 Drive, 1 Charging, 2 Trips)
    bool plugged_state_ = false, plug_candidate_ = false, auto_switched_ = false; int64_t plug_change_ms_ = 0;
    void evalSensorsLocked();                              // effective reverse (Debug override) + the values sent to the phone
    bool phone_session_ = false;                           // a phone session is up (video may not have started yet)
    bool phone_ = false, camera_ = false, reverse_ = false, moving_ = false, zone_edit_ = false;
    int touch_w_ = 0, touch_h_ = 0;
    bool window_from_margins_ = false;                     // the head unit told us (SDR margins): do not guess from the touchscreen aspect
    enum class Reshape { None, Requested, Accepted, Failed, Restoring };      // Split: has the phone re-laid its UI out for the pane?
    Reshape reshape_ = Reshape::None; int reshape_h_ = 0, crop_bottom_applied_ = -1; int64_t reshape_ms_ = 0; int restore_tries_ = 0;
    std::function<void(int l, int r, int t, int b)> ui_config_cb_;
    void reshapeTickLocked(int64_t now);
    void zoomApplyLocked();
    int64_t zoom_apply_ms_ = 0; bool zoom_dirty_ = false;
    int vx_ = 0, vy_ = 0, vw_ = 0, vh_ = 0;               // visible window inside the output frame (UI is laid out in this space)
    std::vector<uint8_t> full_;                            // full-frame RGBA scratch for the panel overlay
    std::vector<uint8_t> handle_buf_;                      // last small edge-layer content
    bool panel_on_ = false; const uint8_t* panel_ptr_ = nullptr;   // what repushOverlayLocked() sends                                // which overlay layer carries the UI right now
    bool flip_applied_ = false, last_mirror_ = false, last_flip_ = false;
    enum class ZoomGesture { None, Pan, Pinch } zoomg_ = ZoomGesture::None;   // full-screen camera: drag pans, two fingers zoom
    int zpan_x_ = 0, zpan_y_ = 0; double zoom_d0_ = 1, zoom_z0_ = 1;
    struct CalibTouch { int x, y, a; };
    std::vector<CalibTouch> calib_touches_;
    int calib_count_ = 0;
    enum class Pinch { None, Active, Swallow } pinch_ = Pinch::None;   // Swallow: eat the rest of the gesture after a pinch ended
    double pinch_d0_ = 1, pinch_f0_ = 0.3; bool pinch_zoom_ = false;
    InputRouter router_;
    Menu menu_;
    Canvas canvas_;
    Layout layout_;
    int pressed_ui_ = ID_NONE;
    PhoneTouch forward_;
    int64_t last_overlay_push_ = 0;
    bool save_pending_ = false; int64_t save_req_ms_ = 0;     // prefs are written by the UI thread shortly after a change, never on the touch path (fsync on an SD card can take 100 ms+)
    int64_t slow_log_ms_ = 0;                                  // rate limit for the SLOW touch / overlay log lines
    void saveLaterLocked() { save_pending_ = true; save_req_ms_ = nowMs(); }
    void flushPrefs(bool force);
    std::atomic<bool> run_{false};
    std::thread thread_;
    viz::Hud hud_; viz::VizPlayer::Mood viz_mood_ = viz::VizPlayer::Mood::Sleep; float viz_bpm_ = 0; long hud_frames_ = 0; int64_t hud_ms_ = 0;   // the visualiser's corner badge and what it shows
    std::unique_ptr<viz::ArtPlayer> art_;
    std::unique_ptr<viz::VizPlayer> viz_;                  // declared last: destroyed (thread joined) before the frame buffer and compositor it writes to
};

}  // namespace ui
