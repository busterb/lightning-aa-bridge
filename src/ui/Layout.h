#pragma once
// Layout engine: pure geometry, no GStreamer. Decides where the phone video and
// the camera video go in the output frame for each mode. The Compositor applies
// the result to its pads; InputRouter uses the same result for hit-testing.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ui {

enum class Mode { FullAA, FullCam, Split, Pip, Energy };   // Energy: full-screen vehicle data page (OBD-II), no video pane; beta of the data view
enum class Corner { TL, TR, BL, BR };
// Split: the phone's share of the height. 0.85 leaves the second pane a slim 1/6 bar, enough for the Energy / Radio panels drawn as one dense strip.
constexpr double kSplitMin = 0.25, kSplitMax = 0.85;
constexpr double kSplitMaxBoth = 0.80;   // Energy + Radio below the phone: a pane shorter than this (the phone taking more than 80% of the height) makes the two rows overlap
inline double splitMaxFor(int panels) { return panels >= 2 ? kSplitMaxBoth : kSplitMax; }

// What the second pane of Window and Split shows. Camera is the picture, Energy and Radio are compact panels drawn by the UI (opaque, laid out like a 16:9 picture).
enum class PaneContent { None, Camera, Energy, Radio, Both };   // Both: Energy above Radio, stacked
// `pref` is Prefs::pane_content: -1 automatic, 0 camera, 1 Energy, 2 Radio, 3 Energy + Radio stacked. A choice that is not available (no camera, OBD off, radio off) falls back to automatic, so a
// saved preference can never leave the pane empty. Automatic is what the bridge always did: the camera if there is one, else Energy when the OBD poller is on; Radio last.
inline PaneContent resolvePane(bool camera, bool energy, bool radio, int pref) {
    const PaneContent want = pref == 0 ? PaneContent::Camera : pref == 1 ? PaneContent::Energy : pref == 2 ? PaneContent::Radio : pref == 3 ? PaneContent::Both : PaneContent::None;
    if ((want == PaneContent::Camera && camera) || (want == PaneContent::Energy && energy) || (want == PaneContent::Radio && radio) || (want == PaneContent::Both && energy && radio)) return want;
    return camera ? PaneContent::Camera : energy ? PaneContent::Energy : radio ? PaneContent::Radio : PaneContent::None;
}
enum class PipSize { S, M, L };

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool intersects(const Rect& o) const { return w > 0 && h > 0 && o.w > 0 && o.h > 0 && x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
    bool contains(int px, int py) const { return w > 0 && h > 0 && px >= x && px < x + w && py >= y && py < y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
};

// Normalised crop of the camera frame ("safe zone"), 0..1 of the source frame.
struct Roi {
    double x = 0, y = 0, w = 1, h = 1;
    bool full() const { return x <= 0 && y <= 0 && w >= 1 && h >= 1; }
    void clamp() {
        x = std::clamp(x, 0.0, 0.95); y = std::clamp(y, 0.0, 0.95);
        w = std::clamp(w, 0.05, 1.0 - x); h = std::clamp(h, 0.05, 1.0 - y);
    }
};

struct Prefs {
    Mode start_mode = Mode::FullCam;     // used when no phone is attached, or as the boot mode
    Corner pip_corner = Corner::TR;      // the last corner PRESET chosen (kept for old prefs files and the Settings buttons); the real position is pip_px/pip_py
    double pip_px = 1.0, pip_py = 0.0;   // where the PiP sits, as a fraction of its free travel: 0 = left/top edge (with margin), 1 = right/bottom. Set by dropping it anywhere (no snapping).
    PipSize pip_size = PipSize::L;       // nearest preset to pip_frac (kept for the Settings buttons)
    double pip_frac = 0.52;              // PiP width as a fraction of the window width (pinch-zoom sets this; persisted)
    double split_ratio = 0.0;            // Split is stacked (phone on top, panes below): fraction of the HEIGHT for the phone. 0 = automatic (split_panels); only the Debug divider drag sets it
    int split_panels = 0;                // transient (set by the controller): 0 camera / nothing, 1 one drawn panel (slim bar: phone 5/6), 2 Energy + Radio stacked (phone 2/3)
    bool auto_cam_reverse = false;
    Roi roi;                             // camera safe zone
    // transient (never saved): the PiP is being dragged and follows the finger; on release it snaps to the nearest corner
    bool pip_drag = false; int pip_x = 0, pip_y = 0;     // top-left in window pixels
    // Debug page values (persisted like every other setting). 0 = follow the truck.
    int dbg_gear = 0;                    // bench/test builds only: simulated gear 0 follow the vehicle, 1 Park, 2 Reverse, 3 Drive (never moves the camera; no effect in release builds)
    int dbg_driving = 0;                 // bench/test builds only: simulated driving status 0 follow the vehicle, 1 Parked, 2 Moving (no effect in release builds)
    int dbg_night = 0;                   // night mode sent to the phone: 0 follow the vehicle (Day until it reports), 1 Day, 2 Night
    bool start_last = false;             // "Always start on: Last": boot into the mode that was showing when power went away
    Mode last_mode = Mode::FullCam;      // updated on every mode change
    bool start_settings = false;         // "Always start on: Settings" (start_mode is then ignored at boot; no longer offered in the UI, kept for old prefs files / the FIFO)
    int theme = 0;                       // 0 Auto (follows the night mode the phone is told), 1 Dark, 2 Light
    bool split_drag = false;             // Debug: the Split divider can be dragged (experiment; config split_drag also turns it on)
    int exp_hd_calling = 0;              // Settings > Experimental: HD calling (mSBC). 0 off, 1 probe (negotiate + log, audio stays standard), 2 on. Feeds config bt_hfp_wbs (main.cpp), config wins if set higher.
    int  gps_source = 0;                 // Settings: 0 = vehicle (Sync's GPS relayed to the phone), 1 = phone (its own GPS; no location sensor advertised). Applies at the next phone connection.
    bool exp_home_wifi = false;          // Settings > Experimental: keep the optional home-network station up while driving (shares the phone's radio). Read from prefs.conf by the optional home-network station script (not part of the public release).
    bool exp_split_cover = false;        // Settings > Experimental: Split camera fills its pane (cropped to the pane's aspect) instead of letterboxing
    bool exp_wake_zone = false;          // Settings > Experimental: the control bar only wakes from a tap in the (invisible) top-centre band where it appears; other taps go to Android Auto only
    bool exp_hw_decode = false;          // Settings > Experimental: decode the phone's video with the Pi's hardware decoder. Feeds config video_hw_decode (main.cpp); applies after a restart.
    // camera view (the full-screen camera bar; applies in every layout, persisted)
    bool cam_fill = false;               // full-screen camera: Fit (whole picture, letterboxed) or Fill (crop to the window)
    bool cam_mirror = false, cam_flip = false;   // horizontal / vertical flip (how the camera is mounted)
    double cam_zoom = 1.0;               // 1..4, pinch in the full-screen camera
    double cam_cx = 0.5, cam_cy = 0.5;   // centre of the zoomed view inside the safe zone, 0..1
    bool cam_inset = true;               // Window / Split with Energy and / or Radio panels: the camera picture is inset beside / below them (the camera icon turns it on or off; persisted)
    int pane_content = -1;               // what the second pane of Window / Split shows: -1 automatic, 0 camera, 1 Energy, 2 Radio, 3 Energy + Radio (resolvePane; unavailable choices fall back to automatic)
    // internet radio (src/radio)
    std::string radio_last;              // the stream URL played last ("" = none)
    std::string obd_addr;                // paired Bluetooth OBD-II adapter chosen on the Settings page ("AA:BB:CC:DD:EE:FF"); empty = none. Config obd_port wins when set.
};

struct Pane {                            // one video layer as the compositor should draw it
    bool visible = false;                // this mode wants the pane (even when its source is missing: a placeholder is drawn there)
    Rect rect;                           // destination in output pixels
    bool live = false;                   // a real video source feeds it (only live panes are given to the compositor / receive touches)
};

struct CropPx { int left = 0, right = 0, top = 0, bottom = 0; };  // for videocrop on the camera branch

struct Layout {
    Rect phone_pane;                     // Split: the whole top pane the phone is shown in (the phone rect itself is letterboxed inside it until the phone reshaped its UI)
    Pane phone, camera;
    int camera_radius = 0;               // rounded corners of the camera window in output px (PiP only; 0 = square)
    CropPx camera_crop;
    Rect camera_hit;                     // area that consumes touches (== camera.rect when visible)
    Rect split_handle;                   // Split: the divider band between the panes (drag to resize; empty elsewhere)
    // Camera inset (Window / Split showing Energy and/or Radio panels with a camera present): the panels are drawn in `body` (empty = camera.rect as before), the camera picture
    // sits in `cam_inset` inside `cam_zone`, the area the door widget uses. Set by the UI controller; empty when there is no inset.
    Rect body, cam_zone, cam_inset;
    // Camera on the main picture (a tap on the inset): the camera replaces what the main area shows (Split: the phone's pane; Window: the whole window), the panels stay where they are
    // and the inset is left empty. `main_area` is that whole area (also the tap target that puts the camera back), `main_cam` the picture in it. All empty when it is not so.
    Rect main_area, main_cam; bool main_cam_live = false;
};

inline int even(int v) { return v & ~1; }
inline int& camCropAlign() { static int a = 16; return a; }
inline bool& splitCover() { static bool b = false; return b; }       // config split_cover: the camera covers its Split pane (cropped to its aspect). OFF: on the Pi the mixer's scaling of the cropped camera
                                                                      // cost 4-9 s of lag (measured on the Pi) until it is measured and done cheaply.           // set from config cam_crop_align (process-wide; the layout is a pure function otherwise)
inline int alignDown(int v, int a) { a = std::max(2, a); return std::max(a, v - v % a); }

// A pane holding the Energy and the Radio panel at once: Energy on top, Radio below, half the height each. One panel alone fills the whole rect.
struct PaneRects { Rect energy, radio; };
inline PaneRects stackPanes(const Rect& r, bool energy, bool radio) {
    PaneRects o;
    if (energy && radio) { const int h1 = even(r.h / 2); o.energy = {r.x, r.y, r.w, h1}; o.radio = {r.x, r.y + h1, r.w, r.h - h1}; }
    else if (energy) o.energy = r;
    else if (radio) o.radio = r;
    return o;
}

// Split with the Energy and the Radio panel both on: one arrangement for the whole pane instead of two bars. Energy on a single line across the top, the radio at the lower
// left (logo, name, title, buttons), and - when aa-bridge-door reports one - the nearest gate / garage opener at the lower right. The radio keeps the same size and place
// whether or not a door is shown (its buttons never move); without a door the right-hand part is just empty.
struct ComboRects { Rect energy, radio, door; };
inline ComboRects comboRects(const Rect& r) {
    ComboRects o; const int eh = even(r.h * 38 / 100), by = r.y + eh, bh = r.h - eh, dw = std::min(r.w * 38 / 100, std::max(r.w * 30 / 100, 300)), rw = even(r.w - dw);   // the door card is as wide as its longest text (a name, "closed  999 ft", the button) needs: about 30% of the width, the radio gets the rest
    o.energy = {r.x, r.y, r.w, eh}; o.radio = {r.x, by, rw, bh}; o.door = {r.x + rw, by, r.w - rw, bh};
    return o;
}

// The floating window with Energy + Radio and a door strip (config door_widget): the panels stack above a thin strip along the bottom for the nearest gate / garage. The strip is
// always there (never appears or disappears with the door data), so the window and the radio in it keep their size.
inline Rect windowBody(const Rect& r, bool strip) { return strip ? Rect{r.x, r.y, r.w, r.h - even(r.h * 20 / 100)} : r; }
inline Rect windowStrip(const Rect& r) { const int h = even(r.h * 20 / 100); return {r.x, r.y + r.h - h, r.w, h}; }

// The Window's parts when the camera is inset below the panels: panels on top (body_u units of height), the camera zone below them (inset_u units), and the door strip along the
// bottom when there is one (20% of the whole window, as windowStrip). Units are relative: only the ratio body_u : inset_u matters.
inline Rect fit(const Rect& box, double aw, double ah);
struct WinParts { Rect body, zone; };
inline WinParts windowParts(const Rect& r, int body_u, int inset_u, bool strip) {
    const Rect rest = windowBody(r, strip); const int bh = even(rest.h * body_u / std::max(1, body_u + inset_u));
    return {{rest.x, rest.y, rest.w, bh}, {rest.x, rest.y + bh, rest.w, rest.h - bh}};
}
// Split's pane with one panel: the panel at the left, the camera zone at the right (a 16:9 picture as tall as the bar, plus its margin).
inline WinParts splitInsetParts(const Rect& r) {
    const int zw = std::min(r.w * 35 / 100, even(r.h * 16 / 9 + r.h / 6));
    return {{r.x, r.y, r.w - zw, r.h}, {r.x + r.w - zw, r.y, zw, r.h}};
}
// The camera picture inside its zone: the source aspect, a margin all round (clear of the window's rounded corners and of the panel above it).
inline Rect insetFit(const Rect& zone, double aw, double ah) {
    const int pad = std::max(6, zone.h / 12);
    return fit({zone.x + pad, zone.y + pad, zone.w - 2 * pad, zone.h - 2 * pad}, aw, ah);
}

// What the compositor may draw: live panes only (placeholders are drawn by the UI overlay).
inline Layout liveOnly(Layout L) {
    if (!L.phone.live) L.phone = {};
    if (!L.camera.live) L.camera = {};
    return L;
}

// The same layout moved by (dx,dy): visible-window coordinates -> output-frame coordinates.
inline Layout shifted(Layout L, int dx, int dy) {
    L.phone.rect.x += dx; L.phone.rect.y += dy;
    L.camera.rect.x += dx; L.camera.rect.y += dy;
    L.camera_hit.x += dx; L.camera_hit.y += dy;
    L.split_handle.x += dx; L.split_handle.y += dy;
    return L;
}

// Top-centre control bar (design "combined", identical at every geometry: 52 px tiles are a touch-target size, not a layout size).
// Panel: 1 px border + 6 px padding, tiles 52x52 with 4 px gaps, group separators 1 px wide with 6 px margins. Top edge 12 px below the window top.
constexpr int kBarTile = 52, kBarPad = 6, kBarGap = 4, kBarSepMargin = 6, kBarTop = 12, kBarMaxTiles = 10, kBarMaxSeps = 2;
inline int barWidth(int tiles, int seps) { return 2 + 2 * kBarPad + kBarTile * tiles + (1 + 2 * kBarSepMargin) * seps + kBarGap * (tiles + seps - 1); }
inline int barHeight() { return kBarTile + 2 * kBarPad + 2; }
// Fixed region (output px) the control bar always lies in, so the small overlay layer that carries it over live Android Auto never needs renegotiation.
// Its SIZE is a constant (the compositor sizes its layer from it with the full frame size); only the position follows the window width.
inline Rect handleRect(int W, int H) {
    (void)H;
    const int w = (barWidth(kBarMaxTiles, kBarMaxSeps) + 5) & ~1, h = (kBarTop + barHeight() + 3) & ~1;   // 436 -> 440 x 80
    return {((W - w) / 2) & ~1, 0, w, h};
}

// Largest rectangle with aspect ratio aw:ah that fits inside `box`, centred.
inline Rect fit(const Rect& box, double aw, double ah) {
    if (box.empty() || aw <= 0 || ah <= 0) return {};
    double s = std::min(box.w / aw, box.h / ah);
    int w = even((int)(aw * s)), h = even((int)(ah * s));
    return {box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
}

// Corner radius of the PiP window: 2.5% of the window height (18 px at 720, 27 px at 1080).
inline int pipCornerRadius(int H) { return std::clamp((int)std::lround(H * 0.025), 8, 40); }
// The PiP starts at kPipMinFrac of the window width and can never be made smaller (smaller than this the window buttons crowd the picture and there is nothing left to grab).
constexpr double kPipMinFrac = 0.30, kPipMaxFrac = 0.85;
inline double pipWidthFraction(PipSize s) { return s == PipSize::S ? kPipMinFrac : s == PipSize::M ? 0.40 : 0.52; }
inline double clampPipFrac(double f) { return std::clamp(f, kPipMinFrac, kPipMaxFrac); }
inline PipSize nearestPipSize(double f) { return f < 0.35 ? PipSize::S : f < 0.46 ? PipSize::M : PipSize::L; }
inline void cornerPos(Corner c, double& px, double& py) { px = (c == Corner::TL || c == Corner::BL) ? 0.0 : 1.0; py = (c == Corner::TL || c == Corner::TR) ? 0.0 : 1.0; }
inline bool atCorner(const Prefs& p, Corner c) { double x, y; cornerPos(c, x, y); return std::fabs(p.pip_px - x) < 0.02 && std::fabs(p.pip_py - y) < 0.02; }
inline constexpr int kPipMargin = 16;                 // px between the PiP and the window edges

// The safe zone narrowed by the zoom/pan view (zoom 1 = the whole safe zone).
inline Roi viewRoi(const Prefs& p) {
    Roi r = p.roi; r.clamp();
    const double z = std::clamp(p.cam_zoom, 1.0, 4.0);
    if (z <= 1.0001) return r;
    const double vw = r.w / z, vh = r.h / z;
    const double x = r.x + std::clamp(std::clamp(p.cam_cx, 0.0, 1.0) * r.w - vw / 2, 0.0, r.w - vw);
    const double y = r.y + std::clamp(std::clamp(p.cam_cy, 0.0, 1.0) * r.h - vh / 2, 0.0, r.h - vh);
    return {x, y, vw, vh};
}

// cam_w/cam_h: camera source resolution (for crop pixels and aspect).
inline Layout compute(Mode mode, const Prefs& p, int W, int H, int cam_w, int cam_h, bool phone_present, bool camera_present, bool phone_reshaped = true, bool fill_pane = false) {
    Layout L;
    Roi roi = viewRoi(p);
    const double sw = cam_w > 0 ? cam_w : 1280, sh = cam_h > 0 ? cam_h : 720;
    // Fill: trim the view to the target's aspect so the picture covers it. Full-screen camera: when the Fill setting is on. Split: always (the
    // camera pane is wide and short; a letterboxed picture there wasted most of it); the safe zone still decides what the crop keeps.
    int split_ph = 0;
    if (mode == Mode::Split) { split_ph = (int)(H * std::clamp(p.split_ratio > 0.0 ? p.split_ratio : 0.5, kSplitMin, kSplitMax)); split_ph = std::clamp(even(split_ph), even((int)(H * kSplitMin)), even((int)(H * kSplitMax))); }
    const bool cover = splitCover() || p.exp_split_cover;
    const bool fill = (p.cam_fill && mode == Mode::FullCam) || (mode == Mode::Split && cover);
    const int tw = W, th = mode == Mode::Split ? H - split_ph : H;      // the rect the camera must cover
    if (fill && tw > 0 && th > 0) {
        const double want = (double)tw / th, have = (sw * roi.w) / (sh * roi.h);
        if (have > want) { const double k = want / have; roi.x += roi.w * (1 - k) / 2; roi.w *= k; }
        else if (have < want) { const double k = have / want; roi.y += roi.h * (1 - k) / 2; roi.h *= k; }
    }
    const double cw = sw * roi.w, ch = sh * roi.h;                    // cropped source size
    if (cam_w > 0 && cam_h > 0) {
        // The cropped frame keeps aligned dimensions (multiples of cam_crop_align, default 16): the mixer's scaler has a fast path only for aligned widths;
        // an arbitrary crop (observed: 814 and 688 px wide) made every frame cost more than its interval and the picture fell seconds behind. Offsets stay even.
        const int a = camCropAlign();
        int cwp = std::min(cam_w, alignDown((int)(roi.w * cam_w), a)), chp = std::min(cam_h, alignDown((int)(roi.h * cam_h), a));
        L.camera_crop.left = std::clamp(even((int)(roi.x * cam_w)), 0, cam_w - cwp);
        L.camera_crop.top = std::clamp(even((int)(roi.y * cam_h)), 0, cam_h - chp);
        L.camera_crop.right = std::max(0, cam_w - L.camera_crop.left - cwp);
        L.camera_crop.bottom = std::max(0, cam_h - L.camera_crop.top - chp);
    }
    // No fallbacks: the chosen mode is always laid out. A pane whose source is missing keeps its place and is marked !live; the UI draws a
    // placeholder there (Android Auto / camera artwork). Only live panes reach the compositor and receive touches.

    const Rect full{0, 0, W, H};
    switch (mode) {
    case Mode::FullAA:
        L.phone = {true, full};
        break;
    case Mode::FullCam:
        L.camera = {true, fill ? full : fit(full, cw, ch)};
        break;
    case Mode::Split: {
        // Stacked: the phone on top in a 16:9 pane (like the Ottocast), the camera in what is left below.
        const double autoRatio = p.split_panels >= 2 ? 0.67 : p.split_panels == 1 ? 0.83 : 0.5;
        const double hi = splitMaxFor(p.split_panels);
        int ph = (int)(H * std::clamp(p.split_ratio > 0.0 ? p.split_ratio : autoRatio, kSplitMin, hi));
        ph = std::clamp(even(ph), even((int)(H * kSplitMin)), even((int)(H * hi)));
        const Rect top{0, 0, W, ph}, bottom{0, ph, W, H - ph};
        L.phone_pane = top;
        L.phone = {true, phone_reshaped ? top : fit(top, W, H)};   // reshaped: the phone's UI fills the pane. Otherwise the whole window picture is scaled down into it
        L.camera = {true, (cover || fill_pane) ? bottom : fit(bottom, cw, ch)};   // cover: the view was trimmed to the pane's aspect above; else letterboxed (the cheap, proven path)
        { const int bh = std::max(24, (int)std::lround(H * 0.05)); L.split_handle = {0, ph - bh / 2, W, bh}; }   // grab band centred on the divider (5% of the height)
        break;
    }
    case Mode::Energy:
        break;                                                      // nothing live: the overlay paints the whole page
    case Mode::Pip: {
        L.phone = {true, full};
        int w = even((int)(W * clampPipFrac(p.pip_frac)));
        int h = even((int)(w * ch / cw));
        const int m = kPipMargin;                       // margin from the edges
        if (H > 0 && h > H - 2 * m) { h = even(std::max(2, H - 2 * m)); w = even(std::max(2, (int)(h * cw / ch))); }   // never taller than the window (wide windows, big PiP)
        if (W > 0 && w > W - 2 * m) { w = even(std::max(2, W - 2 * m)); h = even(std::max(2, (int)(w * ch / cw))); }
        const double fx = std::isfinite(p.pip_px) ? std::clamp(p.pip_px, 0.0, 1.0) : 1.0, fy = std::isfinite(p.pip_py) ? std::clamp(p.pip_py, 0.0, 1.0) : 1.0;
        int x = m + (int)std::lround(std::max(0, W - w - 2 * m) * fx);
        int y = m + (int)std::lround(std::max(0, H - h - 2 * m) * fy);
        if (p.pip_drag) { x = std::clamp(p.pip_x, m, std::max(m, W - w - m)); y = std::clamp(p.pip_y, m, std::max(m, H - h - m)); }   // follows the finger, same margin as at rest (no jump on release)
        L.camera = {true, {x, y, w, h}};
        L.camera_radius = pipCornerRadius(H);
        break;
    }
    }
    L.phone.live = L.phone.visible && phone_present;
    L.camera.live = L.camera.visible && camera_present;
    L.camera_hit = L.camera.visible ? L.camera.rect : Rect{};      // a placeholder PiP can be tapped (expand) just like a live one
    return L;
}

// Position of a PiP rectangle as the pip_px/pip_py fractions of its free travel (inverse of what compute() does).
inline void pipFractions(const Rect& r, int W, int H, double& px, double& py) {
    const int tx = W - r.w - 2 * kPipMargin, ty = H - r.h - 2 * kPipMargin;
    px = tx > 0 ? std::clamp((double)(r.x - kPipMargin) / tx, 0.0, 1.0) : 1.0;
    py = ty > 0 ? std::clamp((double)(r.y - kPipMargin) / ty, 0.0, 1.0) : 1.0;
}
// The corner whose PiP position is nearest to a dragged PiP (by its centre: the quadrant it is in).
inline Corner nearestCorner(const Rect& r, int W, int H) {
    const bool right = r.x + r.w / 2 >= W / 2, bottom = r.y + r.h / 2 >= H / 2;
    return right ? (bottom ? Corner::BR : Corner::TR) : (bottom ? Corner::BL : Corner::TL);
}

inline const char* modeName(Mode m) {
    switch (m) { case Mode::FullAA: return "aa"; case Mode::FullCam: return "cam"; case Mode::Split: return "split"; case Mode::Pip: return "pip"; case Mode::Energy: return "energy"; }
    return "?";
}
inline bool parseMode(const std::string& s, Mode& m) {
    if (s == "aa") m = Mode::FullAA; else if (s == "cam") m = Mode::FullCam;
    else if (s == "split") m = Mode::Split; else if (s == "pip") m = Mode::Pip; else if (s == "energy") m = Mode::Energy; else return false;
    return true;
}

}  // namespace ui
