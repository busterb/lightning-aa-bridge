#pragma once
// On-screen controls for the Sync 4 display. Pure model + drawing: no GStreamer, no I/O. UiController feeds it touches/time and applies the
// Intents it returns.
//
// What is on screen (all inside the visible window):
//   * right edge:  a collapsed tab, or the mode pill (AA | Camera | PiP | Split | Settings). The pill is ALWAYS shown in the full-screen camera,
//                  elsewhere it opens from the tab and collapses by itself.
//   * full-screen camera: a bottom bar with the camera controls (Fit/Fill, Mirror, Flip, Reset zoom, Safe zone).
//   * camera window (PiP / split): small window buttons inside the pane (PiP: Max, Close. Split: PiP, Max, Close). Tapping the body does nothing.
//   * panes without a live source show their placeholder artwork (Android Auto / camera).
//   * Settings: an opaque full-window page (X top-left, Debug top-right). Debug: sensor page.   ZoneEdit: draw the camera safe zone.
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>
#include "Gfx.h"
#include "InputRouter.h"
#include "Layout.h"
#include "Placeholder.h"   // Bitmap
#include <memory>

namespace ui {

constexpr int kRadioPerPage = 12;         // the Radio page: two columns of six station buttons

enum Id : int {
    ID_NONE = 0, ID_HANDLE, ID_PRECOND,
    ID_MODE_AA, ID_MODE_CAM, ID_MODE_SPLIT, ID_MODE_PIP, ID_MODE_ENERGY, ID_SETTINGS, ID_CLOSE, ID_BACK, ID_DEBUG,
    ID_START_AA, ID_START_CAM, ID_START_SPLIT, ID_START_PIP, ID_START_SETTINGS, ID_START_LAST,
    ID_CORNER_TL, ID_CORNER_TR, ID_CORNER_BL, ID_CORNER_BR,
    ID_SIZE_S, ID_SIZE_M, ID_SIZE_L,
    ID_REV_OFF, ID_REV_ON,
    ID_ZONE_EDIT, ID_ZONE_RESET, ID_ZONE_CANCEL, ID_ZONE_SAVE, ID_ZONE_CANVAS,
    ID_PANE_MAX, ID_PANE_CLOSE, ID_PANE_PIP,                     // window buttons inside the camera pane
    ID_PANE_MAX_E, ID_PANE_MAX_R, ID_PANE_MAX_C, ID_PANE_MIN,                   // maximize one panel of the pane (a tap on it does the same) / back from the full Energy page to the window or pane
    ID_CAM_FIT, ID_CAM_MIRROR, ID_CAM_FLIP, ID_CAM_RESET, ID_CAM_ZONE, ID_CAM_MIN,   // full-screen camera bar
    ID_DBG_GEAR_T = 100, ID_DBG_GEAR_P, ID_DBG_GEAR_R, ID_DBG_GEAR_D,    // Debug page: gear override
    ID_DBG_DRV_T = 110, ID_DBG_DRV_PARKED, ID_DBG_DRV_MOVING,           // driving status sent to the phone
    ID_DBG_NIGHT_T = 120, ID_DBG_NIGHT_DAY, ID_DBG_NIGHT_NIGHT,         // night mode sent to the phone
    ID_DBG_RESTART = 130, ID_DBG_REBOOT,
    ID_DBG_SPLITDRAG_OFF = 135, ID_DBG_SPLITDRAG_ON,                   // Debug: experiment toggle for the draggable Split divider                                // restart the bridge service / reboot the Pi (two taps within 3 s)
    ID_THEME_AUTO = 140, ID_THEME_DARK, ID_THEME_LIGHT,                 // Settings: Appearance
    ID_OBD_OPEN = 160, ID_OBD_SCAN, ID_OBD_FORGET,                      // Settings: OBD adapter page (Bluetooth pairing)
    ID_TRIP_ROW0 = 210, ID_TRIP_ROW5 = 215, ID_TRIP_PREV = 217, ID_TRIP_NEXT = 218, ID_TRIP_BACK = 219,   // Energy page > Trips tab: six list rows, paging, back from a detail
    ID_ETAB0 = 200,                                                     // Energy page tabs: ID_ETAB0 .. ID_ETAB0+3
    ID_OBD_DEV0 = 170,                                                  // ... ID_OBD_DEV0+4: the devices found by the scan
    ID_WIFI_OPEN = 180, ID_WIFI_SCAN,                                   // Settings: Wi-Fi page (the Pi's own uplink)
    ID_WIFI_NET0 = 230, ID_WIFI_FORGET0 = 240,                          // ... +4: Connect / Forget for the networks found by the scan
    ID_KEY_BKSP = 250, ID_KEY_SHIFT, ID_KEY_SYM, ID_KEY_SHOW, ID_KEY_GO,   // the password keyboard
    ID_KEY0 = 300,                                                      // ID_KEY0 + c: the key that types the ASCII character c (32..126)
    ID_MODE_ART = 701,                                                  // the art gallery
    ID_MODE_VIZ = 700,                                                  // the full-screen visualiser
    ID_SPLIT_HANDLE = 150,                                              // Split: the divider band (drag to resize)
    ID_RADIO_OPEN = 450, ID_RADIO_NEARBY, ID_RADIO_PAGE_PREV, ID_RADIO_PAGE_NEXT,   // internet radio: pane controls and page
    ID_RADIO_LIST = 458,  /* no visible button: a hit area over the station tile opens the Radio page */ ID_PHONES_FORGET = 460,
    ID_MEDIA_PREV = 462, ID_MEDIA_PLAY, ID_MEDIA_NEXT, ID_MEDIA_SWITCH,   // the transport of whichever source plays (pane, Radio page, Drive tab); Switch = to the other source: a radio icon while the phone plays, a phone icon while the radio does                        // the pane's "List" button (opens the Radio page), Settings: forget paired phones
    ID_DOOR_CANCEL = 490, ID_DOOR_TOGGLE = 491, ID_DOOR_SKIP = 492, ID_DOOR_DISMISS = 493,                                              // the gate / garage countdown prompt: Cancel
    ID_RADIO_ROW0 = 470, ID_RADIO_ROW11 = 481,                          // Radio page: one button per station of the page (ID_RADIO_ROW0 + i)
};

enum class Screen { Hidden, Home, Settings, Debug, ZoneEdit, ObdPair, Wifi, WifiKey, Radio };   // Home = the pill, opened (it also stays open on its own in the full-screen camera)

struct Model {
    Mode mode = Mode::FullCam;
    Prefs prefs;
    bool camera_enabled = true;           // config camera_enable: false hides every camera-related control
    bool pane_energy = false;             // the window / split pane shows a compact Energy panel instead of the camera (chosen, or no camera and OBD on)
    bool pane_radio = false;              // ... and / or a compact Radio panel (both: Energy above Radio, stacked)
    bool pane_can_energy = false, pane_can_radio = false;   // what the Settings "Second pane" row may offer (the camera is camera_enabled)
    bool phone = false, camera = false;   // a LIVE video source feeds the phone / camera pane
    Layout layout;                        // pane rectangles in window coordinates (panes without a live source are placeholders)
    bool moving = false;                  // informational only (no lock): vehicle speed state
    Rect cam_view;                        // where the full (un-cropped) camera frame is shown during zone editing
    bool corner_restore = false;          // the video path copies the phone's pixels into the rounded corners over a live phone: no dark fill needed
    bool pip_corners = false;             // cover the square corners of the live camera PiP with the splash (or a dark fill) so it looks rounded (overlay only: no video-path cost)
    bool pip_dragging = false;            // PiP being dragged: no corner covers (they would trail behind the video; they are drawn again on drop)
    bool base_art = false;                // the Android Auto splash is the video base layer (not painted here, no hole for the camera)
    bool precond_shown = false;           // the pill carries the battery-preconditioning toggle (staged feature, config precondition_button)
    int precond = 0;                      // 0 off, 1 on (requested; never saved: always off after a restart)
    bool energy_shown = false;            // the strip carries the Energy (vehicle data) page button (config obd_enable)
    struct EnergyRow { std::string label, value, unit; int level = 0; int slot = 0; };   // slot: 1/2/3 = average of the last 5/15/30 mi, 4 = range at the 15 mi average (the slim bar lays these out in fixed places)   // level: 0 normal, 1 accent (regen / active), 2 warning, -1 stale (dash)
    std::string energy_big_a, energy_big_b, energy_big_a_label, energy_big_b_label;   // the two large readouts (kW, mi/kWh)
    std::vector<EnergyRow> energy_rows;   // the rest, in priority order (full page shows all)
    std::string energy_link;              // adapter / link status line
    bool truck_on = false;                // Drive page: the overhead drawing; states are -1 unknown, else as noted
    int truck_gear = -1;                  // 100 drive, 101 park, 102 reverse, 0 neutral
    int truck_brake = -1;                 // parking brake: 0 off, 1 on
    int truck_port = -1;                  // charge port: 0 empty, 1 plugged, 2 charging
    std::vector<float> wh_bars;           // Energy tab graph: Wh per mile, one bar per half mile, oldest first (empty = no graph)
    double wh_avg = 0;                    // the graph's average line (Wh/mi), 0 = none
    // Energy page > Trips tab. List mode: trip_rows (this page of the list, newest first, the live trip/charge on top) + paging. Detail mode: trip_detail with the stats
    // in energy_rows and, if the record has a GPS track, trip_track (lat, lon pairs, at most ~300) for the mini-map.
    struct TripRow { std::string title, summary; int kind = 0; int level = 0; };   // kind 0 trip, 1 charge; level 0 normal, 1 live (accent), 2 flagged (warm)
    std::vector<TripRow> trip_rows;
    int trip_page = 0, trip_pages = 1;
    bool trip_detail = false;
    std::string trip_map_note;            // a trip's detail has no map: why ("No GPS track for this trip", "Map appears when the trip ends"); the map's place is kept so the layout never jumps
    std::vector<std::pair<double, double>> trip_track;
    bool door_on = false; std::string door_text;   // the gate / garage countdown prompt ("Opening gate in 4 s") with its Cancel button: drawn in every layout
    bool door_strip = false;              // the Energy + Radio window has the door strip along its bottom (config door_widget)
    std::string door_auto;                // what the automatic part will do for the nearest door: "open" / "close" (pending), "skipped" (cancelled in advance), "armed" (re-enabled), or empty (nothing / not automatic)
    bool in_park = true;                  // the truck is in Park (gear 101; before the truck reports a gear: not moving): only then can the door widget open / close by hand
    bool door_have = false; std::string door_name, door_label, door_state; int door_ft = 0;   // the nearest gate / garage opener as aa-bridge-door reports it (state: open / closed / opening / closing / working / unknown); none without the watcher
    bool toast_on = false;                // an event toast is showing (charging started, battery hot ...): drawn in every layout, never opens the pill
    std::string toast_text; int toast_level = 0;   // level: 0 info, 1 warning, 2 fault
    int toast_icon = 0;                   // 0 none, 1 bolt, 2 preconditioning, 3 warning
    std::vector<std::string> energy_tabs; // tab names of the full Energy page (empty = no tab strip); the selected one is energy_tab
    int energy_tab = 0;
    int energy_dot_tab = -1;              // a small dot on this tab (the Charging tab while plugged in and not shown); -1 none
    // Settings > OBD adapter (Bluetooth pairing); only meaningful with config obd_enable
    struct ObdDev { std::string name, addr; int rssi = 0; bool obd_like = false; };
    bool phones_available = false;        // a phone-reset function is set: the Settings row "Phone Bluetooth" is shown
    std::string phones_msg;               // the outcome of the last reset (or "working")
    std::string obd_current;              // paired adapter address from the prefs ("" = none)
    bool obd_fixed = false;               // config obd_port is set: the page cannot change it
    bool obd_scanning = false, obd_pairing = false;
    std::vector<ObdDev> obd_devs;         // devices found by the scan (the page shows the first five)
    std::string obd_msg;                  // footer line of the OBD page
    // Settings > Wi-Fi (the Pi's own uplink) and its password keyboard
    struct WifiRow { std::string ssid; int signal = 0; bool secured = false, saved = false, active = false; };
    std::string wifi_current;             // network the dongle is connected to ("" = none)
    bool wifi_available = false;          // a connector is present
    bool wifi_scanning = false, wifi_connecting = false;
    std::vector<WifiRow> wifi_nets;       // found by the scan (the page shows the first five)
    std::string wifi_msg;                 // footer line of the Wi-Fi page
    std::string wifi_target;              // keyboard: the network the password is for
    std::string wifi_pw_text;             // keyboard: what the field shows (dots, or the text when "Show" is on)
    bool wifi_pw_ok = false;              // keyboard: long enough to try (WPA needs 8 characters)
    int wifi_layer = 0;                   // keyboard: 0 lower case, 1 upper case, 2 symbols
    bool wifi_show = false;
    // Internet radio (config radio_enable): the pane controls, and the Radio page (Settings > Radio, or Max on the Radio pane)
    struct RadioRow { std::string name; bool playing = false; };
    bool viz_main = false;                // the visualiser is the main picture (instead of Android Auto)
    bool art_main = false;                // the art gallery is the main picture
    bool art_available = false;           // pictures are installed (gallery_dir): the gallery button shows
    bool viz_available = false;           // dance clips are installed (viz_dir): the visualiser button shows
    bool radio_available = false;         // a radio is present (radio_enable and its player is running)
    bool radio_paused = false;            // the user paused the station (the radio is still the source)
    int radio_phase = 0;                  // 0 idle, 1 connecting, 2 playing, 3 error
    std::string radio_name, radio_title, radio_msg;   // the station selected (or last played), what the stream says is playing, one line of status
    bool radio_has_station = false, radio_searching = false;
    // The phone's player, shown instead of an idle station (UiController: the radio is off and the phone says it is playing or paused).
    bool media_available = false;                             // the phone player can be reached (the Switch button has somewhere to go)
    bool viz_pane = false; float viz[16] = {}, viz_peak[16] = {};                 // the pane shows the audio visualiser at its far right (UiController: a pane with the radio / phone player, audio levels known); viz = bar levels 0..1 (all 0 when silent), viz_peak = the falling caps
    bool phone_media = false; int pm_state = 0;               // pm_state: 2 playing, 3 paused
    std::string pm_song, pm_artist, pm_album;
    std::shared_ptr<const Bitmap> pm_art;                     // the cover, decoded (null = none)
    std::vector<RadioRow> radio_rows;     // this page of the station list (at most kRadioPerPage)
    int radio_page = 0, radio_pages = 1;
    std::string status;                   // one-line status (debug page)
    std::string truck_line1, truck_line2; // what the truck reports right now (debug page readout)
    std::string stream_line;              // Debug readout, fourth line (audio streaming to the truck)
    std::string info_line;                // Debug readout, third line (camera format, CPU temperature, phone link)
    std::string build;                    // build tag shown in the footers (from /etc/aa-bridge-build, written by the deploy script)
    bool light = false;                   // effective appearance (Prefs::theme resolved with the night state)
    bool split_drag_enabled = false;      // config split_drag: the divider can be grabbed (grip + band shown)
    bool split_dragging = false;          // the split divider is being dragged (phone pane shows its placeholder; the grip follows the finger)
    int split_edge = 0;                   // while dragging: -1 = in the top zone (release -> full camera), +1 = bottom zone (release -> full Android), 0 = normal
    int64_t mode_changed_ms = -1000000;   // when the mode last changed (the mode toast shows for a few seconds after)
};

struct Intent {
    enum Kind { None, SetMode, SetStart, SetStartSettings, SetStartLast, SetMain, SetCorner, SetSize, SetAutoCam, ResetRoi, SaveRoi, BeginZoneEdit, EndZoneEdit,
                SetCamFill, SetCamMirror, SetCamFlip, ResetCamView, OpenDebug, SetDbgGear, SetDbgDriving, SetDbgNight, SetPrecond, SysRestart, SysReboot, SetTheme, SetSplitDrag,
                ForgetPhones, SetPane, PaneMin, DoorCancel, DoorToggle, DoorSkip, DoorDismiss, SetCamInset, CamMain, OpenRadio, MediaKey, RadioStep, PhoneSwitch, RadioToggle, RadioNearby, RadioPlayRow, RadioPage, SetEnergyTab, SetTripPage, OpenTrip, TripBack, OpenObdPair, CloseObdPair, ObdScan, ObdPick, ObdForget,
                OpenWifi, CloseWifi, WifiScan, WifiPick, WifiForget, WifiKeyCancel, WifiType, WifiBksp, WifiShift, WifiSym, WifiShow, WifiGo } kind = None;
    int i = 0;                            // mode / corner / size enum value, or bool; WifiType: the character
    double d = 0;                         // split ratio
    Roi roi;                              // SaveRoi
};

class Menu {
public:
    struct Pal;                                                  // colour palette (dark / light), chosen per render
    Menu(int W, int H) : W_(W), H_(H), s_(H / 720.0) {}

    Screen screen() const { return screen_; }
    bool zoneEditing() const { return screen_ == Screen::ZoneEdit; }

    // Draw everything for the current state into `c` (cleared first) and rebuild the hit areas.
    void render(Canvas& c, const Model& m, int64_t now_ms);
    const std::vector<UiButton>& buttons() const { return buttons_; }
    bool selected(int id) const { for (const auto& w : widgets_) if (w.id == id) return w.selected; return false; }   // a widget on screen is drawn as selected (tests, diagnostics)
    Rect contentBounds(const Canvas& c) const { return c.contentBounds(); }

    // True when the big full-window overlay layer is needed. False = only the small right-edge strip (handleRect) has content, so the cheap
    // edge layer can carry it (live Android Auto with the pill collapsed).
    bool needsPanel(const Model& m) const;

    // Input
    // Any touch anywhere calls this. The pill and the camera-window buttons are only on screen for kAwakeMs after the last touch (the touch itself
    // still goes to the phone / camera as usual). Returns true when this touch just woke something that needs drawing.
    static constexpr int64_t kAwakeMs = 4000;
    bool awakeAt(int64_t t) const { return t - last_activity_ < kAwakeMs; }
    static bool fullPage(Mode m) { return m == Mode::FullCam || m == Mode::Energy; }   // device-owned full screens: the pill stays open on its own
    bool noteActivity(int64_t now_ms) { const bool woke = !awakeAt(now_ms) && !fullPage(mode_); last_activity_ = now_ms; return woke; }
    void setPressed(int id) { pressed_ = id; }
    Intent activate(int id, const Model& m);                    // a completed tap on widget `id`
    void zoneDrag(int x, int y, bool start, const Model& m);    // drag inside ZoneEdit (output px)
    bool tick(int64_t now_ms);                                  // returns true when the picture needs a redraw

    void open() { screen_ = Screen::Home; }
    void openSettings() { screen_ = Screen::Settings; }
    void hide() { screen_ = Screen::Hidden; pressed_ = ID_NONE; }
    void setScreen(Screen s) { screen_ = s; }
    bool rowsPage() const { return screen_ == Screen::Settings || screen_ == Screen::Debug || screen_ == Screen::ObdPair || screen_ == Screen::Wifi || screen_ == Screen::WifiKey || screen_ == Screen::Radio; }   // the opaque card pages with rows
    bool pillOpen(const Model& m) const { return screen_ == Screen::Home || (screen_ == Screen::Hidden && (fullPage(m.mode) || awakeAt(now_))); }
    void drawEnergyPage(Canvas& c, const Model& m);
    void drawDoorWidget(Canvas& c, const Model& m, const Rect& r);
    void drawCameraZone(Canvas& c, const Model& m, int radius, int flat);
    void drawDoorStrip(Canvas& c, const Model& m, const Rect& r, int radius);   // the window's thin version: name and state at the left, the button (see build()) at the right       // the nearest gate / garage opener (combined Split pane)
    static bool combo(const Model& m) { return m.mode == Mode::Split && m.pane_energy && m.pane_radio; }
    void drawEnergyPane(Canvas& c, const Model& m, const Rect& r, int radius, int flat = 0, bool four = false);   // flat: 1 = square bottom corners, 2 = square top corners (the inner edge of a stacked pane)
    void drawRadioPane(Canvas& c, const Model& m0, const Rect& r, int radius, int flat = 0);
    bool winButtons(const Rect& cr, Rect b[4]) const;                          // the window / slim-bar layout's four button rects (the first and third unused when it has two); true = four
    int vizWidth(const Model& m, int areaW) const;                              // the visualiser's width at the far right of a pane area areaW wide (0 = none: not enabled or too narrow)
    void drawViz(Canvas& c, const Rect& r, const Model& m) const;
    void addTransport(const Model& m, const Rect b[4], bool prev_next);                                 // Prev | Play-Pause | Next | Switch (the other source), the same for the phone and the radio; the small window leaves Prev / Next out
    void drawCover(Canvas& c, const Model& m, const Rect& t, int pad);                 // the phone player's cover on a tile (or a placeholder)
    Rect mediaStripRect() const;                                                       // Drive tab: the now-playing strip under the tiles (build() places its buttons in it, drawEnergyPage draws it)
    Bitmap cover_; const Bitmap* cover_src_ = nullptr; int cover_w_ = 0, cover_h_ = 0;   // the cover scaled for the last tile drawn
    struct RadioWin { Rect tile, text, btns; };                         // the floating window with the radio: logo tile at the left, name / title / buttons in a column beside it
    RadioWin radioWinGeom(const Rect& r) const;
    void drawStationTile(Canvas& c, const std::string& key, const Rect& t, int pad, Color blank);
    int stationTileW(int buttonH) const { return (buttonH - S(12)) * 3 / 2; }                 // every station button's tile is this wide, logo or not
    void drawRadioTile(Canvas& c, const Model& m, const Rect& t);       // the station logo (or a radio icon) with the status badge over it: the same width whatever the status says
    bool radioIsBar(const Rect& r) const { return r.h < S(220) && r.w >= 3 * r.h; }   // a wide, short strip (Split at 5/6): text beside the controls. A small window is not one: it stacks
    int radioBtnH(int paneH) const;               // control height in the split pane
    Rect doorCard() const; Rect doorCancelBtn() const;                  // the gate / garage countdown prompt: top centre, Cancel at its right end
    void drawDoorPrompt(Canvas& c, const Model& m);
    void drawToast(Canvas& c, const Model& m);                          // event toast (non-interactive)   // compact Energy panel in a window / split pane

private:
    struct Widget { int id; Rect r; std::string label; int px; bool selected; bool enabled; int icon; int style; std::string art = {}; };   // style: 0 button, 1 segment, 2 pane (translucent), 3 pill, 4 bar chip

    void build(const Model& m, int64_t now);
    void drawPlaceholders(Canvas& c, const Model& m);
    void drawIcon(Canvas& c, int icon, const Rect& box, Color fg, double alpha = 1.0);
    void drawWidget(Canvas& c, const Widget& w);
    const Pal* P_ = nullptr;
    void buildRows(const Model& m, bool settings);              // Settings / Debug page rows
    struct RowSpec { std::string label, hint; std::vector<std::tuple<int, std::string, bool, bool>> segs; bool wide; int y, h, hintW; };   // seg: id, label, selected, enabled; hintW: the width the hint may use (the room the controls leave)
    std::vector<RowSpec> rows_; std::vector<std::pair<Rect, std::string>> sections_; Rect readout_; std::pair<Rect, std::string> pager_label_; std::string foot_left_, foot_right_;
    int S(int v) const { return (int)(v * s_ + 0.5); }

    int W_, H_; double s_;
    Screen screen_ = Screen::Hidden;
    int pressed_ = ID_NONE;
    int64_t last_activity_ = -1000000, now_ = 0;   // starts asleep
    int arm_id_ = 0; int64_t arm_t_ = 0;           // Debug page restart/reboot: first tap arms for 3 s, second tap fires
    bool armed(int id) const { return arm_id_ == id && now_ - arm_t_ < 3000; }
    bool last_awake_ = false;
    Mode mode_ = Mode::FullCam;                                 // from the last build (tick() needs to know if the pill is persistent)
    Rect key_field_;                                            // Wi-Fi password field
    Rect card_, pill_; std::vector<Rect> pill_divs_;   // group dividers inside the strip
    std::vector<Widget> widgets_;
    std::vector<std::pair<Rect, std::string>> labels_;
    std::vector<UiButton> buttons_;
    // zone editor draft (output px)
    bool zone_from_settings_ = true;                            // where Cancel/Save return to (Settings page, or the camera bar)
    bool zone_has_ = false; int zx0_ = 0, zy0_ = 0, zx1_ = 0, zy1_ = 0, ax_ = 0, ay_ = 0;
};

}  // namespace ui
