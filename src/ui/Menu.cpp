#include "Menu.h"
#include "Image.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include "Placeholder.h"
#include "IconData.h"

namespace ui {

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Palette (flat navy design). Dark is the design; light is a plain inversion for the day theme.
// ---------------------------------------------------------------------------------------------------------------------------------------------
struct Menu::Pal {
    Color bg, surf, surf2, track, tgt, line, line2, text, dim, off, tileIc, acc, accT, bat, ok, okT, warn, warnT, danger, dangerBg, dangerFg, dangerFg2,
          armedFg2, barBg, paneBtn, onAcc, shade;
};
static constexpr Color hex(uint32_t v, uint8_t a = 255) { return Color{(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, a}; }
static const Menu::Pal kDark{
    hex(0x1A2130), hex(0x232C3C), hex(0x2C3647), hex(0x344057), hex(0x4A5A78), hex(0xFFFFFF, 26), hex(0xFFFFFF, 41), hex(0xF1F4F9), hex(0x9AA6B9),
    hex(0x5D687C), hex(0xC9D2E0), hex(0x2F80FF), hex(0x6FA8FF), hex(0x2F6BFF), hex(0x3CC37A), hex(0x0E1A12), hex(0xF2B53A), hex(0x1E1500), hex(0xE5484D),
    hex(0x3B2431), hex(0xFFB3AE), hex(0xC98E92), hex(0xFFE0E1), hex(0x141A26, 242), hex(0x141A26, 204), hex(0xFFFFFF), hex(0x000000, 150)};
static const Menu::Pal kLight{
    hex(0xF2F4F7), hex(0xFFFFFF), hex(0xE3E7EE), hex(0xD5DBE5), hex(0xAEB9CC), hex(0x000000, 28), hex(0x000000, 41), hex(0x111418), hex(0x5A6474),
    hex(0x9AA3B2), hex(0x3A4352), hex(0x2F80FF), hex(0x1F63D6), hex(0x2F6BFF), hex(0x2EA866), hex(0xFFFFFF), hex(0xF2B53A), hex(0x1E1500), hex(0xE5484D),
    hex(0xFBE3E4), hex(0xB4232A), hex(0xA0585C), hex(0xFFE0E1), hex(0xF6F7F9, 242), hex(0x141A26, 204), hex(0xFFFFFF), hex(0x000000, 110)};

enum Icon { ICON_NONE, ICON_AA, ICON_CAM, ICON_SPLIT, ICON_PIP, ICON_GEAR, ICON_MAX, ICON_CLOSE, ICON_FIT, ICON_FILL, ICON_MIRROR, ICON_FLIP, ICON_ZOOM, ICON_ZONE, ICON_PRECOND, ICON_RESET, ICON_ENERGY,
            ICON_CHEV, ICON_CHECK, ICON_BANG, ICON_RADIO, ICON_PLAY, ICON_STOP, ICON_MIN, ICON_PREV, ICON_NEXT, ICON_PAUSE, ICON_PHONE, ICON_VIZ, ICON_ART };
enum Style { ST_BUTTON = 0, ST_SEGMENT, ST_PANE, ST_TILE, ST_CHIP, ST_HEADER, ST_ROW, ST_TOGGLE, ST_DANGER, ST_XBTN, ST_DANGER_SM };   // ST_DANGER_SM: one-line two-tap button inside a list row

int Menu::G(int a1080, int a720) const {
    const double k = std::clamp((H_ - 720) / 360.0, 0.0, 1.0);
    return a720 + (int)std::lround((a1080 - a720) * k);
}
static int lh(int px) { return (int)std::lround(px * 1.25); }                  // CSS line-height 1.25
static int capY(int top, int px) { return top + (int)std::lround(px * 0.57); }  // centre of the capitals of a 1.25 line box whose top is `top` (Lato typo metrics, as the browser lays it out)
static int capB(int base, int px) { return base - (int)std::lround(px * 0.36); } // ...of a line whose baseline is `base`

// Greedy word wrap. Never shortens: a word longer than the width gets a line of its own (the page layouts are sized so this does not happen).
static std::vector<std::string> wrap(const Canvas& c, const std::string& s, int px, int maxw, bool bold = false) {
    std::vector<std::string> out; std::string cur; size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find(' ', i); if (j == std::string::npos) j = s.size();
        const std::string w = s.substr(i, j - i), t = cur.empty() ? w : cur + " " + w;
        if (!cur.empty() && c.textWidth(t, px, bold) > maxw) { out.push_back(cur); cur = w; } else cur = t;
        i = j + 1;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}
static const Canvas& meas() { static Canvas c(1, 1); return c; }

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Which layers carry content
// ---------------------------------------------------------------------------------------------------------------------------------------------
// `s` cut at a character boundary and ended with "..." so that it is at most maxw pixels wide at px (a long station name must never run into the buttons beside it).
static void fillPaneBg(Canvas& c, const Rect& r, int radius, int flat, Color bg);   // (defined with the panes below)
// The Energy page's Trips tab: its two tiles are this tall and this far above what follows. The rows are DRAWN from these and their touch areas are BUILT from them: one place, so they cannot drift apart.
constexpr int kTripTileH = 112, kTripTileGap = 14;
static std::string clipText(Canvas& c, std::string s, int px, int maxw, bool bold = false) {
    if (c.textWidth(s, px, bold) <= maxw) return s;
    while (!s.empty() && c.textWidth(s + "...", px, bold) > maxw) { while (!s.empty()) { const unsigned char b = (unsigned char)s.back(); s.pop_back(); if ((b & 0xC0) != 0x80) break; } }   // drops one whole UTF-8 character
    return s + "...";
}

// The rectangle the panels are drawn in: the window / pane minus the camera inset and the door strip.
static Rect bodyOf(const Layout& L, bool strip) { return L.body.empty() ? windowBody(L.camera.rect, strip) : L.body; }
int Menu::vizWidth(const Model& m, int areaW) const { return m.viz_pane && !m.door_have && !m.door_strip && areaW >= S(640) ? std::clamp(areaW * 14 / 100, S(90), S(200)) : 0; }

void Menu::drawViz(Canvas& c, const Rect& r, const Model& m) const {      // mirrored bars from a centre line, each with a cap that falls slowly behind it
    const int n = 16, gap = std::max(2, S(3)), bw = std::max(2, (r.w - (n - 1) * gap) / n), mid = r.y + r.h / 2, half = r.h / 2, ch = std::max(2, S(3));
    for (int i = 0; i < n; ++i) {
        const int x = r.x + i * (bw + gap), h = std::max(S(2), (int)std::lround(std::clamp(m.viz[i], 0.0f, 1.0f) * (half - ch - 1))), cap = (int)std::lround(std::clamp(m.viz_peak[i], 0.0f, 1.0f) * (half - ch - 1));
        const bool live = m.viz[i] > 0.02f || m.viz_peak[i] > 0.02f;
        c.fillRoundRect({x, mid - h, bw, 2 * h}, std::min(bw / 2, S(3)), live ? P_->acc : P_->dim);          // the bar: up and down from the centre
        if (cap > h + 1) { c.fillRoundRect({x, mid - cap - ch, bw, ch}, std::min(bw / 2, 1), P_->text); c.fillRoundRect({x, mid + cap, bw, ch}, std::min(bw / 2, 1), P_->text); }
    }
}

// Window / Split with more than one thing the pane could show (camera, Energy, Radio): the icons replace what the pane shows and keep the layout. In full-screen Android
// Auto, or when the pane can only show one thing, they open the full page as before.
static bool swapsPane(const Model& m) {
    return (m.mode == Mode::Pip || m.mode == Mode::Split) && (m.camera_enabled ? 1 : 0) + (m.pane_can_energy ? 1 : 0) + (m.pane_can_radio ? 1 : 0) >= 2;
}

// An Energy / Radio icon in Window / Split turns that panel on or off; the other panel stays as it is. Both on = Energy above Radio (SetPane 3). Turning the last one off
// shows the camera if there is one, else goes back to Android Auto.
static void paneToggle(const Model& m, bool energy, bool radio, Intent& it) {
    const bool e = energy ? !m.pane_energy : m.pane_energy, r = radio ? !m.pane_radio : m.pane_radio;
    if (e || r) { it.kind = Intent::SetPane; it.i = e && r ? 3 : e ? 1 : 2; }
    else if (m.camera_enabled) { it.kind = Intent::SetPane; it.i = 0; }
    else { it.kind = Intent::SetMode; it.i = (int)Mode::FullAA; }
}

bool Menu::needsPanel(const Model& m) const {
    if (page(screen_) || screen_ == Screen::ZoneEdit) return true;
    if (m.toast_on) return true;                                         // the toast is outside the control bar: it needs the full-window layer while it is up
    if (m.door_on) return true;                                          // the door prompt is outside the control bar too
    const Layout& L = m.layout;
    if ((L.phone.visible && !L.phone.live && !m.base_art) || (L.camera.visible && !L.camera.live)) return true;   // placeholder art in the overlay somewhere
    return m.mode != Mode::FullAA;                                                                   // camera bar / window buttons / Energy page
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Build: widgets (hit areas) for the current state
// ---------------------------------------------------------------------------------------------------------------------------------------------
void Menu::build(const Model& m, int64_t now) {
    widgets_.clear(); labels_.clear(); buttons_.clear(); bar_divs_.clear(); bar_ = {};
    mode_ = m.mode;
    auto add = [&](int id, Rect r, std::string label, int px, bool sel, bool en, int icon = ICON_NONE, int style = ST_BUTTON) {
        widgets_.push_back({id, r, std::move(label), px, sel, en, icon, style});
    };
    const Layout& L = m.layout;

    if (screen_ == Screen::Hidden || screen_ == Screen::Home || radioArea(m)) {
        const bool barUp = barOpen(m) && !m.split_dragging;               // no bar while the divider is dragged: the overlay must stay tiny
        // ---- control bar geometry first (the window buttons dodge it) ----
        struct B { int id; int ic; Mode md; bool isMode; bool sepBefore; };
        std::vector<B> bs = {{ID_MODE_AA, ICON_AA, Mode::FullAA, true, false}};
        if (m.viz_available) bs.push_back({ID_MODE_VIZ, ICON_VIZ, Mode::FullAA, false, false});          // dance clips installed: the visualiser takes the place of Android Auto
        if (m.art_available) bs.push_back({ID_MODE_ART, ICON_ART, Mode::FullAA, false, false});          // pictures installed: the art gallery takes the place of Android Auto
        if (m.camera_enabled || m.pane_energy || m.pane_radio) {                                     // window and split need a second pane: the camera, the Energy panel or the Radio panel
            bs.push_back({ID_MODE_PIP, ICON_PIP, Mode::Pip, true, false});
            bs.push_back({ID_MODE_SPLIT, ICON_SPLIT, Mode::Split, true, false});
        }
        if (m.camera_enabled) bs.push_back({ID_MODE_CAM, ICON_CAM, Mode::FullCam, true, false});      // camera_enable=0: no full-screen camera
        if (m.energy_shown) bs.push_back({ID_MODE_ENERGY, ICON_ENERGY, Mode::Energy, true, false});
        if (m.radio_available) bs.push_back({ID_RADIO_OPEN, ICON_RADIO, Mode::FullAA, false, false});       // the Radio page (or, in Window / Split, the radio in the pane)
        if (m.precond_shown) bs.push_back({ID_PRECOND, ICON_PRECOND, Mode::FullAA, false, true});
        bs.push_back({ID_SETTINGS, ICON_GEAR, Mode::FullAA, false, true});
        int nsep = 0; for (const auto& b : bs) nsep += b.sepBefore;
        const int bw = barWidth((int)bs.size(), nsep), bx = (W_ - bw) / 2, by = kBarTop;
        bar_ = {bx, by, bw, barHeight()};
        // ---- camera window buttons (PiP: Max, Close) in the pane's bottom-right corner; Split has none ----
        const bool awake = awakeAt(now) || screen_ == Screen::Home;      // window buttons only for a few seconds after a touch
        if (!L.main_area.empty()) {      // the camera is on the main picture: a tap anywhere on it (not on the window or the strip, which are added after and win) puts it back in its place, and so does the X
            const Rect a = L.main_area; Rect w = L.camera.visible ? L.camera.rect : Rect{};
            if (!w.empty() && w.intersects(a)) {            // (Window: the floating window sits inside the area: the four strips round it)
                const int x0 = std::max(a.x, w.x), y0 = std::max(a.y, w.y), x1 = std::min(a.x + a.w, w.x + w.w), y1 = std::min(a.y + a.h, w.y + w.h);
                const Rect strips[4] = {{a.x, a.y, a.w, y0 - a.y}, {a.x, y1, a.w, a.y + a.h - y1}, {a.x, y0, x0 - a.x, y1 - y0}, {x1, y0, a.x + a.w - x1, y1 - y0}};
                for (const Rect& r : strips) if (!r.empty()) add(ID_CAM_MIN, r, "", 0, false, true, ICON_NONE, ST_BUTTON);
            } else add(ID_CAM_MIN, a, "", 0, false, true, ICON_NONE, ST_BUTTON);
            add(ID_CAM_MIN, {a.x + S(28), a.y + S(26), S(56), S(56)}, "", 0, false, true, ICON_CLOSE, ST_PANE);
        }
        if (awake && !m.prefs.pip_drag && m.mode == Mode::Pip && L.camera.visible && !L.camera.rect.empty()) {   // hidden while dragging: nothing to redraw per step
            const Rect cr = L.camera.rect;
            const int sz = kBarTile, gp = 8, in = 10, gw = 2 * sz + gp;
            Rect grp{cr.x + cr.w - in - gw, cr.y + cr.h - in - sz, gw, sz};
            if (m.pane_radio) grp.y = cr.y + in;                              // the radio window's own buttons fill the bottom: Max / Close sit at the top right
            if (barUp && grp.intersects(bar_)) grp.x = cr.x + in;             // a small PiP pushed up under the bar: use the bottom-left corner instead
            if (barUp && grp.intersects(bar_) && cr.y + cr.h + 8 + sz <= H_) { grp.x = cr.x + cr.w - gw; grp.y = cr.y + cr.h + 8; }   // both under it: just below the pane
            add(ID_PANE_MAX, {grp.x, grp.y, sz, sz}, "", 0, false, true, ICON_MAX, ST_PANE);
            add(ID_PANE_CLOSE, {grp.x + sz + gp, grp.y, sz, sz}, "", 0, false, true, ICON_CLOSE, ST_PANE);
        }
        if ((combo(m) || (m.door_strip && m.mode == Mode::Pip)) && m.door_have && !m.prefs.pip_drag && L.camera.visible && !L.camera.rect.empty()) {      // the nearest gate / garage: one button to open or close it
            const bool strip = !combo(m); const Rect d = strip ? windowStrip(L.camera.rect) : comboRects(L.camera.rect).door;
            const int pad = std::max(S(6), d.h / 16), bh = strip ? d.h - 2 * pad : std::clamp(d.h * 30 / 100, S(28), S(44));   // beside the radio row it has the same height as the player's buttons
            const bool open = m.door_state == "open", can = open || m.door_state == "closed";
            const Rect br = strip ? Rect{d.x + d.w - pad - std::min(d.w * 40 / 100, S(150)), d.y + pad, std::min(d.w * 40 / 100, S(150)), bh} : Rect{d.x + pad, d.y + d.h - pad - bh, std::min(d.w - 2 * pad, S(128)), bh};   // and never wider than a label needs
            // One button, one place. In Park: Open / Close the door by hand. In any other gear: Skip - cancel the next automatic open / close of this door in advance (tap again to undo),
            // and nothing at all when no automatic action is pending (no opening a door by hand while driving).
            if (!m.in_park) {
                if (!m.door_auto.empty()) {
                    const bool skipped = m.door_auto == "skipped";
                    add(ID_DOOR_SKIP, br, skipped ? "Skipped" : m.door_auto == "open" ? "Skip open" : m.door_auto == "close" ? "Skip close" : "Skip", S(24), skipped, true, ICON_NONE, ST_BUTTON);
                }
            } else
                add(ID_DOOR_TOGGLE, br, m.door_state == "working" ? "..." : open ? "Close" : m.door_state == "closed" ? "Open" : "...", S(24), false, can, ICON_NONE, ST_BUTTON);
        }
        if (combo(m) && m.door_have && !m.prefs.pip_drag && L.camera.visible && !L.camera.rect.empty()) {      // the door card covers the camera: an X in its upper right corner shows the camera instead
            const Rect d = comboRects(L.camera.rect).door; const int sz = std::clamp(d.h * 22 / 100, S(28), S(40));
            add(ID_DOOR_DISMISS, {d.x + d.w - sz - S(4), d.y + S(4), sz, sz}, "", 0, false, true, ICON_CLOSE, ST_PANE);
        }
        if (m.door_on) add(ID_DOOR_CANCEL, doorCancelBtn(), "Cancel", S(26), true, true, ICON_NONE, ST_BUTTON);   // the countdown prompt: the only way to stop the gate opening
        // ---- Split: no Maximize icon per panel: a tap on the panel itself opens it full screen (UiController::paneTapLocked, via activate(ID_PANE_MAX_E / _R)) ----
        // ---- Radio pane controls: Prev | Play / Pause | Next | Switch, the same for the radio and the phone (always there: they are the pane's content, not window chrome).
        // Tapping the station logo / cover opens the station list. In the slim bar the controls sit in one row at the right ----
        if (m.pane_radio && m.radio_available && !m.prefs.pip_drag && !m.split_dragging && (m.mode == Mode::Pip || m.mode == Mode::Split) && L.camera.visible && !L.camera.rect.empty()) {
            const Rect cr = combo(m) ? comboRects(L.camera.rect).radio : stackPanes(bodyOf(L, m.door_strip), m.pane_energy, true).radio;      // Energy above Radio (Window), or the combined Split layout
            const bool win = m.mode == Mode::Pip || combo(m) || radioIsBar(cr);   // the window, the combined pane and the slim bar share one layout: the logo at the left, name and title above the buttons
            const int pad = std::max(S(8), cr.h / 22), gap = S(8), nb = 4; Rect b[nb];
            auto limit = [](int, int, int right) { return right; };
            bool four = true;
            if (win) four = winButtons(cr, b);
            else {
                const int bh = radioBtnH(cr.h), y = cr.y + cr.h - pad - bh, right = limit(y, bh, cr.x + cr.w - pad), bw = (right - (cr.x + pad) - (nb - 1) * gap) / nb;
                for (int i = 0; i < nb; ++i) b[i] = {cr.x + pad + i * (bw + gap), y, bw, bh};   // the stacked pane: along the bottom
            }
            addTransport(m, b, four);
        }
        // ---- full-screen camera bar: three toggles | two actions ----
        if (m.mode == Mode::FullCam) {
            const Prefs& p = m.prefs;
            const int mg = G(16, 12), gp = 8, div = G(16, 12), n = 5, cw = (W_ - 2 * mg - (n - 1) * gp - div) / n, ch = G(88, 76), y = H_ - G(20, 16) - ch;
            const bool zoomed = p.cam_zoom > 1.01;
            struct C { int id; const char* l; int ic; bool sel, en; } cs[n] = {
                {ID_CAM_FIT, p.cam_fill ? "Fill screen" : "Fit", p.cam_fill ? ICON_FILL : ICON_FIT, p.cam_fill, true},
                {ID_CAM_MIRROR, "Mirror", ICON_MIRROR, p.cam_mirror, true},
                {ID_CAM_FLIP, "Flip", ICON_FLIP, p.cam_flip, true},
                {ID_CAM_RESET, "Reset view", ICON_RESET, false, zoomed},
                {ID_CAM_ZONE, "Safe zone", ICON_ZONE, !p.roi.full(), m.camera}};
            for (int i = 0; i < n; ++i) add(cs[i].id, {mg + i * (cw + gp) + (i >= 3 ? div : 0), y, cw, ch}, cs[i].l, fLabel(), cs[i].sel, cs[i].en, cs[i].ic, ST_CHIP);
        }
        // ---- split divider grip ----
        if (m.split_drag_enabled && m.mode == Mode::Split && !L.split_handle.empty()) add(ID_SPLIT_HANDLE, L.split_handle, "", 0, m.split_dragging, true, ICON_NONE, ST_BUTTON);
        // ---- Energy page tab strip and the Trips tab's list rows / paging (the bar is added after, so it wins the hit test) ----
        if (m.mode == Mode::Energy && m.energy_shown) {   // back to the window / pane the page was opened from, at the right end of the tab row
            const int mg = G(48, 24), bs = 52, hdr = G(84, 64);   // the X at the left of the header, as on the Radio page: back to the window / pane the page was opened from
            add(ID_PANE_MIN, {mg - 12, (hdr - bs) / 2, bs, bs}, "", 0, false, true, ICON_CLOSE, ST_XBTN);
        }
        // ---- Drive / Charging / Trips: the phone player's transport, right end of the now-playing strip ----
        if (m.mode == Mode::Energy && m.energy_shown && stripShownOn(m)) {
            const Rect b = mediaStripRect(); Rect bt[4]; const bool four = winButtons(b, bt);          // the same layout as the slim pane: logo, name and title above the buttons
            addTransport(m, bt, four);
            const Rect t = radioWinGeom(b).tile; add(ID_RADIO_LIST, t, "", 0, false, true, ICON_NONE, ST_BUTTON);   // the logo / cover opens the station list
        }
        if (m.mode == Mode::Energy && m.energy_shown && !m.energy_tabs.empty()) {
            const int mg = G(48, 24), cw = W_ - 2 * mg, n = std::min<int>(5, (int)m.energy_tabs.size()), gp = 10, tw = (cw - (n - 1) * gp) / n, ty = G(84, 64) + 10;
            for (int i = 0; i < n; ++i) add(ID_ETAB0 + i, {mg + i * (tw + gp), ty, tw, 52}, m.energy_tabs[i], fBody(), i == m.energy_tab, true, ICON_NONE, ST_SEGMENT);
            if (m.energy_tab == 2) {
                layoutTrips(m); const int ry0 = energyTop(m) + S(kTripTileH) + S(kTripTileGap), rh = tripRowH(), by = stripShownOn(m) ? mediaStripRect().y - S(12) - 52 : H_ - S(120);
                if (!m.trip_detail) {
                    for (int i = 0; i < tp_per_ && tp_first_ + i < (int)m.trip_rows.size(); ++i) add(ID_TRIP_ROW0 + (int)i, {mg, ry0 + (int)i * rh, cw, rh - S(4)}, "", 0, false, true, ICON_NONE, ST_BUTTON);
                    if (tp_pages_ > 1) {
                        add(ID_TRIP_PREV, {mg + cw - S(230), by, S(110), 52}, "<", fBody(), false, tp_page_ > 0, ICON_NONE, ST_SEGMENT);
                        add(ID_TRIP_NEXT, {mg + cw - S(110), by, S(110), 52}, ">", fBody(), false, tp_page_ + 1 < tp_pages_, ICON_NONE, ST_SEGMENT);
                    }
                } else add(ID_TRIP_BACK, {mg, by, S(200), 52}, "< Back", fBody(), false, true, ICON_NONE, ST_SEGMENT);
            }
        }
        if (radioArea(m)) {              // the station list in the main picture's place: the Radio page laid out by a Menu of that size, its buttons moved into place (the bar below still wins the hit test)
            const Rect a = m.radio_area;
            if (!rsub_ || rsub_->W_ != a.w || rsub_->H_ != a.h) { rsub_ = std::make_shared<Menu>(a.w, a.h); rsub_->is_sub_ = true; }
            rsub_->screen_ = Screen::Radio; rsub_->P_ = P_; rsub_->now_ = now_;
            rsub_->build(m, now); rp_first_ = rsub_->rp_first_; rp_page_ = rsub_->rp_page_; rp_pages_ = rsub_->rp_pages_;
            add(ID_NONE, a, "", 0, false, true);
            for (auto w : rsub_->widgets_) { w.r.x += a.x; w.r.y += a.y; widgets_.push_back(w); }
        }
        // ---- the control bar tiles (on top of everything: added last, so they win the hit test) ----
        if (barUp) {
            int x = bx + 1 + kBarPad; const int y = by + 1 + kBarPad;
            for (size_t i = 0; i < bs.size(); ++i) {
                if (bs[i].sepBefore) { x += kBarSepMargin; bar_divs_.push_back({x, y + (kBarTile - 32) / 2, 1, 32}); x += 1 + kBarSepMargin + kBarGap; }
                const bool paneSel = swapsPane(m) && (bs[i].id == ID_MODE_ENERGY ? m.pane_energy : bs[i].id == ID_RADIO_OPEN ? m.pane_radio : bs[i].id == ID_MODE_CAM ? (m.pane_energy || m.pane_radio ? m.prefs.cam_inset : true) : false);   // Window / Split: the icon of what the pane shows is lit
                const bool mainShown = m.mode == Mode::FullAA || m.mode == Mode::Pip || m.mode == Mode::Split;     // the main picture (Android Auto or the visualiser) is on screen
                const bool sel = bs[i].id == ID_PRECOND ? m.precond != 0 : bs[i].id == ID_MODE_VIZ ? m.viz_main && mainShown : bs[i].id == ID_MODE_ART ? m.art_main && mainShown : bs[i].id == ID_MODE_AA ? !m.viz_main && !m.art_main && mainShown : paneSel || (bs[i].isMode && m.mode == bs[i].md);
                add(bs[i].id, {x, y, kBarTile, kBarTile}, "", 0, sel, true, bs[i].ic, ST_TILE);
                x += kBarTile + kBarGap;
            }
        } else bar_ = {};
    } else if (page(screen_)) {
        add(ID_NONE, {0, 0, W_, H_}, "", 0, false, true);                      // opaque page: swallows every touch that hits nothing else
        pagePass(m, nullptr);
    } else {  // ZoneEdit
        const int gap = 16;
        add(ID_ZONE_CANVAS, {0, 0, W_, H_}, "", 0, false, true);
        const int bh = G(68, 56), w = std::min(G(260, 200), (W_ - 48 - 2 * gap) / 3), tot = 3 * w + 2 * gap, x0 = (W_ - tot) / 2, y = H_ - G(28, 20) - bh;
        bool valid = zone_has_ && (zx1_ - zx0_) >= S(24) && (zy1_ - zy0_) >= S(24);
        add(ID_ZONE_CANCEL, {x0, y, w, bh}, "Cancel", fBody(), false, true);
        add(ID_ZONE_RESET, {x0 + w + gap, y, w, bh}, "Full frame", fBody(), false, true);
        add(ID_ZONE_SAVE, {x0 + 2 * (w + gap), y, w, bh}, "Save", fBody(), valid, valid);
    }
    for (const auto& wd : widgets_) buttons_.push_back({wd.id, wd.r});
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Settings / Experimental / Connections / Debug pages (design "combined", README section 4): flat page in the bg colour, header (X left, bold title, actions right,
// hairline), content at the side margin, footer band pinned to the bottom. pagePass() is run twice per render: without a canvas from build() (hit
// areas only) and with one from render() (static text + rules); the widgets are drawn afterwards on top.
// ---------------------------------------------------------------------------------------------------------------------------------------------
void Menu::pagePass(const Model& m, Canvas* c) {
    const Canvas& ms = meas();
    std::vector<Widget> added;
    auto add = [&](int id, Rect r, std::string label, int px, bool sel, bool en, int icon = ICON_NONE, int style = ST_BUTTON, int corners = 0, std::string l2 = "") {
        added.push_back({id, r, std::move(label), px, sel, en, icon, style, corners, std::move(l2)});
    };
    const bool settings = screen_ == Screen::Settings, experimental = screen_ == Screen::Experimental, debug = screen_ == Screen::Debug, connections = screen_ == Screen::Connections, obdpair = screen_ == Screen::ObdPair, wifi = screen_ == Screen::Wifi, wifikey = screen_ == Screen::WifiKey, radiopage = screen_ == Screen::Radio;
    const bool compact = H_ < 900;                                                  // the 720-line geometry (694x720 / 1280x720)
    const int mx = G(48, 24), cw = W_ - 2 * mx, hdr = G(84, 64), bh = 52, fc = fCap(), fl = fLabel(), fb = fBody();
    const Prefs& p = m.prefs;
    auto hline = [&](int x, int y, int w) { if (c) c->fillRoundRect({x, y, w, 1}, 0, P_->line); };
    auto textTop = [&](int x, int top, const std::string& s, int px, Color col, bool bold = false) { if (c) c->text(x, capY(top, px), s, px, col, bold); };

    // ---- header ----
    if (c) c->fillRoundRect({0, 0, W_, H_}, 0, P_->bg);
    add(settings ? ID_CLOSE : ID_BACK, {mx - 12, (hdr - bh) / 2, bh, bh}, "", 0, false, true, ICON_CLOSE, ST_XBTN);
    if (c) c->text(mx - 12 + bh + 16, hdr / 2, settings ? "Settings" : debug ? "Debug" : connections ? "Connections" : obdpair ? "OBD adapter" : wifi ? "Wi-Fi" : wifikey ? "Wi-Fi password" : radiopage ? "Radio" : "Experimental", fb, P_->text, true);
    hline(0, hdr - 1, W_);
    if (settings) {   // right side: "Connections >", "Experimental >", then "Debug >" (rightmost)
        int right = W_ - mx;
        auto hdrBtn = [&](int id, const char* label) {
            const int w = 18 + ms.textWidth(label, fl) + 4 + 22 + 12;
            right -= w; add(id, {right, (hdr - bh) / 2, w, bh}, label, fl, false, true, ICON_NONE, ST_HEADER); right -= 8;
        };
        hdrBtn(ID_DEBUG, "Debug");
        hdrBtn(ID_EXPERIMENTAL, "Experimental");
        hdrBtn(ID_CONNECTIONS, "Connections");
    }
    int y = hdr;

    // A setting block: name -> full-width segmented control (equal segments) -> hint (wraps, never shortened)
    using Seg = std::tuple<int, std::string, bool, bool>;   // id, label, selected, enabled
    const int blk = debug ? G(28, 16) : G(24, 14), segT = 8, hintT = G(7, 6);
    auto segments = [&](int x, int top, int w, const std::vector<Seg>& segs) {
        const int n = (int)segs.size(), gap = 4, sw = (w - (n - 1) * gap) / n;
        for (int i = 0; i < n; ++i) {
            const int sx = x + i * (sw + gap), ww = i == n - 1 ? x + w - sx : sw;
            add(std::get<0>(segs[i]), {sx, top, ww, bh}, std::get<1>(segs[i]), fl, std::get<2>(segs[i]), std::get<3>(segs[i]), ICON_NONE, ST_SEGMENT, (i == 0 ? 1 : 0) | (i == n - 1 ? 2 : 0));
        }
    };
    auto hintLines = [&](int x, int top, int w, const std::string& hint) {   // returns the height used
        const auto ls = wrap(ms, hint, fl, w);
        for (size_t i = 0; i < ls.size(); ++i) textTop(x, top + (int)i * lh(fl), ls[i], fl, P_->dim);
        return (int)ls.size() * lh(fl);
    };
    auto block = [&](const std::string& name, const std::string& hint, const std::vector<Seg>& segs) {
        y += blk;
        textTop(mx, y, name, fb, P_->text); y += lh(fb) + segT;
        segments(mx, y, cw, segs); y += bh;
        if (!hint.empty()) { y += hintT; y += hintLines(mx, y, cw, hint); }
    };
    auto caption = [&](const std::string& t) { y += blk; textTop(mx, y, t, fc, P_->dim); y += lh(fc) + 8; };
    // A list row (chevron / toggle): name + hint at the left, `rightW` px reserved at the right; hairlines above (first row) and below.
    auto listRow = [&](bool first, const std::string& name, const std::string& hint, int rightW, bool enabled) {
        const int pad = G(12, 10), tw = cw - rightW - 16;
        if (first) hline(mx, y, cw);
        const int top = y + 1;
        const auto hl = wrap(ms, hint, fl, tw);
        const int textH = lh(fb) + (hl.empty() ? 0 : 4 + (int)hl.size() * lh(fl));
        const int h = std::max(62, textH + 2 * pad);
        const int ty = top + (h - textH) / 2;
        textTop(mx, ty, name, fb, enabled ? P_->text : P_->off);
        for (size_t i = 0; i < hl.size(); ++i) textTop(mx, ty + lh(fb) + 4 + (int)i * lh(fl), hl[i], fl, P_->dim);
        y = top + h; hline(mx, y, cw); y += 1;
        return Rect{mx, top, cw, h};
    };

    std::vector<std::string> footLeft; std::string footRight;
    if (settings) {
        // ---- status line: Android Auto badge + text, chips at the right ----
        const int slh = G(64, 58);
        {
            const int cy = y + slh / 2;
            const Color badge = m.phone ? P_->ok : P_->warn;
            if (c) {
                c->fillRoundRect({mx, cy - 16, 32, 32}, 16, badge);
                drawIcon(*c, m.phone ? ICON_CHECK : ICON_BANG, {mx + 5, cy - 11, 22, 22}, m.phone ? P_->okT : P_->warnT);
            }
            const std::string big = m.phone ? "Android Auto connected" : "Android Auto not connected";
            if (c) c->text(mx + 44, cy, big, fb, P_->text);
            struct Chip { bool ok; std::string t; };
            std::vector<Chip> chips = {{m.camera, m.camera ? "Camera" : "No camera"}, {true, "Vehicle"}, {!m.home_wifi.empty(), m.home_wifi.empty() ? "Home Wi-Fi off" : "Home Wi-Fi"}};
            const int cg = G(20, 14), leftEnd = mx + 44 + ms.textWidth(big, fb) + 24;
            while (!chips.empty()) {                       // the chips never run into the status text: on a narrow window the last ones are left out
                int tot = -cg; for (auto& ch : chips) tot += 18 + ms.textWidth(ch.t, fc) + cg;
                if (W_ - mx - tot >= leftEnd) break;
                chips.pop_back();
            }
            int x = W_ - mx; for (auto& ch : chips) x -= 18 + ms.textWidth(ch.t, fc) + cg; x += cg;
            for (auto& ch : chips) {
                if (c) { c->fillRoundRect({x, cy - 5, 10, 10}, 5, ch.ok ? P_->ok : P_->warn); c->text(x + 18, cy, ch.t, fc, P_->dim); }
                x += 18 + ms.textWidth(ch.t, fc) + cg;
            }
            y += slh; hline(mx, y - 1, cw);
        }
        const bool sl = p.start_last, ss = p.start_settings;
        auto on = [&](Mode md) { return !sl && !ss && p.start_mode == md; };
        if (m.camera_enabled)
            block("Start on", "What the screen shows when the vehicle starts.", {{ID_START_AA, "Android", on(Mode::FullAA), true}, {ID_START_CAM, "Camera", on(Mode::FullCam), true},
                {ID_START_PIP, "Window", on(Mode::Pip), true}, {ID_START_SPLIT, "Split", on(Mode::Split), true}, {ID_START_LAST, "Last", sl, true}});
        else if (m.pane_energy || m.pane_radio)
            block("Start on", "What the screen shows when the vehicle starts.", {{ID_START_AA, "Android", on(Mode::FullAA), true},
                {ID_START_PIP, "Window", on(Mode::Pip), true}, {ID_START_SPLIT, "Split", on(Mode::Split), true}, {ID_START_LAST, "Last", sl, true}});
        else
            block("Start on", "What the screen shows when the vehicle starts.", {{ID_START_AA, "Android", !sl && !ss, true}, {ID_START_LAST, "Last", sl, true}});
        const double sr = p.split_ratio > 0.0 ? p.split_ratio : m.pane_energy && m.pane_radio ? 0.67 : (m.pane_energy || m.pane_radio) ? 0.83 : 0.5;   // 0 = automatic: what Split picks for the panes it shows
        if (m.camera_enabled || m.pane_energy || m.pane_radio)     // second-pane settings
        block("Split: phone share", m.split_drag_enabled ? "How much of the screen the phone gets in Split. Drag the divider for any other size." : "How much of the screen the phone gets in Split.",
            {{ID_SPLIT_33, "1/3", std::fabs(sr - 0.33) < 0.04, true}, {ID_SPLIT_50, "1/2", std::fabs(sr - 0.5) < 0.04, true}, {ID_SPLIT_67, "2/3", std::fabs(sr - 0.67) < 0.04, true}, {ID_SPLIT_83, "5/6", std::fabs(sr - 0.83) < 0.04, true}});
        block("GPS source", H_ >= 1000 ? "Position Android Auto navigates with. Applies at the next phone connection." : "",   // the short window has no room for the hints of the two self-explanatory rows
            {{ID_GPS_VEHICLE, "Vehicle", p.gps_source == 0, true}, {ID_GPS_PHONE, "Phone", p.gps_source == 1, true}});
        block("Appearance", H_ >= 1000 ? "Auto follows the vehicle's day and night mode." : "", {{ID_THEME_AUTO, "Auto", p.theme == 0, true}, {ID_THEME_DARK, "Dark", p.theme == 1, true}, {ID_THEME_LIGHT, "Light", p.theme == 2, true}});
        if (m.camera_enabled) {   // chevron row: Camera safe zone -> the zone editor. With a zone set, a "Clear" button sits at the right end of the row.
            y += blk;
            const bool zone = !p.roi.full();
            const std::string val = !m.camera ? "No camera" : zone ? "Custom" : "Full frame";
            const int chev = G(28, 24), clearW = zone ? 16 + ms.textWidth("Clear", fl) + 32 : 0;
            const int rightW = ms.textWidth(val, fl) + 16 + chev + (zone ? clearW + 16 : 0);
            const Rect row = listRow(true, "Camera safe zone", "The part of the picture that always stays visible.", rightW, m.camera);
            add(ID_ZONE_EDIT, row, "", 0, false, m.camera, ICON_NONE, ST_ROW);
            int rx = W_ - mx;
            if (zone) { rx -= clearW; add(ID_ZONE_RESET, {rx, row.y + (row.h - bh) / 2, clearW, bh}, "Clear", fl, false, true, ICON_NONE, ST_BUTTON); rx -= 16; }
            if (c) {
                drawIcon(*c, ICON_CHEV, {rx - chev, row.y + (row.h - chev) / 2, chev, chev}, P_->dim);
                const int vw = ms.textWidth(val, fl); c->text(rx - chev - 16 - vw, row.y + row.h / 2, val, fl, P_->dim);
            }
        }
        footLeft = {"Changes apply right away.", ""};
        footRight = m.build;
    } else if (experimental) {
        block("HD calling", "Wideband (mSBC) call audio. Probe only logs. Applies at the next connection.",
            {{ID_EXP_HD_OFF, "Off", p.exp_hd_calling == 0, true}, {ID_EXP_HD_PROBE, "Probe", p.exp_hd_calling == 1, true}, {ID_EXP_HD_ON, "On", p.exp_hd_calling == 2, true}});
        y += blk;
        struct T { const char* name; const char* hint; bool on; int idOff, idOn; } ts[] = {
            {"Hardware video decode", "Less CPU at 1080p. Applies after Restart bridge in Debug.", p.exp_hw_decode, ID_EXP_HWDEC_OFF, ID_EXP_HWDEC_ON},
            {"Home Wi-Fi link while driving", "Keeps the home network link while moving (shares the phone's radio). Off: parked only.", p.exp_home_wifi, ID_EXP_HOMEWIFI_OFF, ID_EXP_HOMEWIFI_ON},
            {"Split divider drag", "Drag the line between the panes.", p.split_drag, ID_DBG_SPLITDRAG_OFF, ID_DBG_SPLITDRAG_ON},
            {"Full-width camera in Split", "The camera fills its half of Split instead of showing bars.", p.exp_split_cover, ID_EXP_SPLITCOVER_OFF, ID_EXP_SPLITCOVER_ON},
            {"Bar wakes from the top only", "Tap the top center of the screen for the control bar. Other taps go to Android Auto only.", p.exp_wake_zone, ID_EXP_WAKEZONE_OFF, ID_EXP_WAKEZONE_ON}};
        bool first = true;
        for (const auto& t : ts) {   // the whole row is the hit target; a tap asks for the opposite state
            const Rect row = listRow(first, t.name, t.hint, 64, true); first = false;
            add(t.on ? t.idOff : t.idOn, row, "", 0, t.on, true, ICON_NONE, ST_TOGGLE);
        }
        footLeft = {"Experiments can be switched off here at any time.", "Experiments can be switched off any time.", ""};
        footRight = m.software_line.empty() ? m.build : m.software_line;
    } else if (radiopage) {   // Radio: what plays now, the station buttons, paging
        const bool busy = m.radio_phase != 0, strip = !is_sub_;   // full screen: the now-playing strip at the bottom, like Drive / Charging / Trips; in the Split area the row stays at the top
        if (strip) {
            const int nw = 32 + std::max(ms.textWidth("Searching", fl, true), ms.textWidth("Nearby", fl, true));
            const Rect r0 = listRow(true, "Stations", "Tap a station to play it.", nw, true);
            add(ID_RADIO_NEARBY, {W_ - mx - nw, r0.y + (r0.h - 56) / 2, nw, 56}, m.radio_searching ? "Searching" : "Nearby", fl, m.radio_searching, !m.radio_searching, ICON_NONE, ST_BUTTON);
            if (!c) { const Rect b = mediaStripRect(); Rect bt[4]; const bool four = winButtons(b, bt); addTransport(m, bt, four); }
            else { const Rect b = mediaStripRect(); drawRadioPane(*c, m, b, S(18), 0); c->strokeRoundRect(b, S(18), std::max(1, S(2)), P_->line); }
        } else {   // what plays (the phone or a station) with its transport; the same four buttons as the pane
            const std::string by = m.pm_artist.empty() ? m.pm_album : m.pm_artist;
            const std::string now = m.phone_media ? m.pm_song + (by.empty() ? "" : "  -  " + by) : !m.radio_name.empty() ? m.radio_name + (m.radio_title.empty() ? "" : "  -  " + m.radio_title) : "";
            const bool pl = m.phone_media ? m.pm_state == 2 : busy;
            const int tb = 56, g = 8, nw = 32 + std::max(ms.textWidth("Searching", fl, true), ms.textWidth("Nearby", fl, true));
            const Rect r0 = listRow(true, m.phone_media ? "Phone" : "Radio", !now.empty() ? now : "No station selected. Tap a station below.", 4 * tb + 3 * g + 12 + nw, true);
            const int ty = r0.y + (r0.h - tb) / 2; int x = W_ - mx - nw - 12 - 4 * tb - 3 * g;
            auto tbtn = [&](int id, bool en, int ic) { add(id, {x, ty, tb, tb}, "", 0, false, en, ic, ST_BUTTON); x += tb + g; };
            tbtn(ID_MEDIA_PREV, m.phone_media || busy, ICON_PREV);
            tbtn(ID_MEDIA_PLAY, m.phone_media || busy || m.radio_has_station, pl ? ICON_PAUSE : ICON_PLAY);
            tbtn(ID_MEDIA_NEXT, m.phone_media || busy, ICON_NEXT);
            tbtn(ID_MEDIA_SWITCH, m.phone_media ? m.radio_has_station : m.media_available, m.phone_media ? ICON_RADIO : ICON_PHONE);
            add(ID_RADIO_NEARBY, {W_ - mx - nw, ty, nw, tb}, m.radio_searching ? "Searching" : "Nearby", fl, m.radio_searching, !m.radio_searching, ICON_NONE, ST_BUTTON);
        }
        {   // the stations: two columns of buttons, as many rows as fit above the footer (and above the pager when the list needs more than one page); tap one to play it (the playing one is lit)
            const int cols = 2, cg = 12, rg = G(10, 6), gh = G(58, 46), cwid = (cw - cg) / cols, total = (int)m.radio_rows.size();
            y += G(12, 8);
            const int limit = (is_sub_ ? H_ - G(56, 48) : mediaStripRect().y - S(10)) - G(8, 4), pagerH = G(6, 2) + bh, maxPer = ID_RADIO_ROWMAX - ID_RADIO_ROW0 + 1;
            auto fit = [&](int room) { return std::clamp((room + rg) / (gh + rg), 1, maxPer / cols) * cols; };
            int per = fit(limit - y); if (total > per) per = fit(limit - pagerH - y);
            if (total <= per) per = std::max(1, total);
            rp_pages_ = std::max(1, (total + per - 1) / per); rp_page_ = std::clamp(m.radio_page, 0, rp_pages_ - 1); rp_first_ = rp_page_ * per;
            const int n = std::max(0, std::min(per, total - rp_first_));
            for (int i = 0; i < n; ++i) {
                const auto& row = m.radio_rows[(size_t)(rp_first_ + i)];
                add(ID_RADIO_ROW0 + i, {mx + (i % cols) * (cwid + cg), y + (i / cols) * (gh + rg), cwid, gh}, row.name, fl, row.playing, true, ICON_NONE, ST_BUTTON);
                { const std::string k = stationArtName(row.name); added.back().art = k.empty() ? "station-" : k; }   // never empty: every station button gets a tile
            }
            y += ((n + cols - 1) / cols) * (gh + rg);
            if (m.radio_rows.empty()) { y += G(12, 8); textTop(mx, y, "No stations. Put \"Name | https://stream-url\" lines in the stations file, or tap Nearby.", fl, P_->dim); y += lh(fl); }
        }
        if (rp_pages_ > 1) {   // Previous | Page 1 of 4 | Next
            const int bw = G(130, 110); y += G(6, 2);
            add(ID_RADIO_PAGE_PREV, {mx, y, bw, bh}, "Previous", fl, false, rp_page_ > 0, ICON_NONE, ST_BUTTON);
            add(ID_RADIO_PAGE_NEXT, {W_ - mx - bw, y, bw, bh}, "Next", fl, false, rp_page_ + 1 < rp_pages_, ICON_NONE, ST_BUTTON);
            if (c) c->textCentered({mx + bw, y, cw - 2 * bw, bh}, "Page " + std::to_string(rp_page_ + 1) + " of " + std::to_string(rp_pages_), fl, P_->dim);
            y += bh;
        }
        footLeft = {m.radio_msg, ""}; footRight = m.build;
    } else if (wifi) {   // Wi-Fi: the Pi's own uplink. Scan, connect, forget
        const bool busy = m.wifi_connecting;
        const int sw = 32 + std::max(ms.textWidth("Scanning", fl, true), ms.textWidth("Scan", fl, true));
        const Rect r0 = listRow(true, "Wi-Fi network", m.wifi_current.empty() ? "Not connected. Tap Connect next to a network." : "Connected to " + m.wifi_current + ".", sw, true);
        add(ID_WIFI_SCAN, {W_ - mx - sw, r0.y + (r0.h - bh) / 2, sw, bh}, m.wifi_scanning ? "Scanning" : "Scan", fl, m.wifi_scanning, !busy && !m.wifi_scanning, ICON_NONE, ST_BUTTON);
        for (size_t i = 0; i < m.wifi_nets.size() && i < 5; ++i) {
            const auto& n = m.wifi_nets[i];
            const std::string hint = std::string(n.secured ? "Secured" : "Open") + (n.saved ? "   Saved" : "") + "   Signal " + std::to_string(n.signal) + "%";
            const int cwid = 32 + std::max(ms.textWidth("Connected", fl, true), ms.textWidth("Connect", fl, true)), fwid = 32 + ms.textWidth("Forget", fl, true), gap = 12;
            const bool forget = n.saved && !n.active;                                 // never offered for the connection in use: it could cut the Pi off
            const Rect rr = listRow(false, n.ssid, hint, cwid + (forget ? gap + fwid : 0), true);
            add(ID_WIFI_NET0 + (int)i, {W_ - mx - cwid, rr.y + (rr.h - bh) / 2, cwid, bh}, n.active ? "Connected" : "Connect", fl, n.active, !busy && !n.active, ICON_NONE, ST_BUTTON);
            if (forget) add(ID_WIFI_FORGET0 + (int)i, {W_ - mx - cwid - gap - fwid, rr.y + (rr.h - bh) / 2, fwid, bh}, "Forget", fl, false, !busy, ICON_NONE, ST_BUTTON);
        }
        footLeft = {m.wifi_msg, ""}; footRight = m.build;
    } else if (wifikey) {   // the password keyboard: three layers (lower, upper, symbols), every printable ASCII character is reachable
        const int gap = G(8, 6), kh = G(66, 50), kw = (cw - 9 * gap) / 10;
        key_field_ = {mx, y + G(14, 8), cw, G(64, 50)}; y = key_field_.y + key_field_.h + G(14, 8);
        if (c) {
            c->fillRoundRect(key_field_, 10, P_->surf);
            const std::string t = m.wifi_pw_text.empty() ? "Password for " + m.wifi_target : m.wifi_pw_text;
            c->text(key_field_.x + 18, key_field_.y + key_field_.h / 2, t, fb, m.wifi_pw_text.empty() ? P_->dim : P_->text);
        }
        static const char* L0[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
        static const char* L1[] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
        static const char* L2[] = {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "`~"};
        const char** L = m.wifi_layer == 2 ? L2 : m.wifi_layer == 1 ? L1 : L0;
        auto key = [&](int x, int ky, int w, const std::string& k) { add(ID_KEY0 + (unsigned char)k[0], {x, ky, w, kh}, k, fb, false, true, ICON_NONE, ST_SEGMENT); };
        for (int r = 0; r < 3; ++r) {
            const int n = (int)std::strlen(L[r]), x0 = mx + (cw - (n * kw + (n - 1) * gap)) / 2;
            for (int k = 0; k < n; ++k) key(x0 + k * (kw + gap), y, kw, std::string(1, L[r][k]));
            y += kh + gap;
        }
        {   // row 4: Shift (not on the symbol layer), the letters, Backspace
            const int wide = kw * 3 / 2, n = (int)std::strlen(L[3]), tw = (m.wifi_layer == 2 ? 0 : wide + gap) + n * kw + (n - 1) * gap + gap + wide;
            int x = mx + (cw - tw) / 2;
            if (m.wifi_layer != 2) { add(ID_KEY_SHIFT, {x, y, wide, kh}, "Shift", fl, m.wifi_layer == 1, true, ICON_NONE, ST_SEGMENT); x += wide + gap; }
            for (int k = 0; k < n; ++k) { key(x, y, kw, std::string(1, L[3][k])); x += kw + gap; }
            add(ID_KEY_BKSP, {x, y, wide, kh}, "Delete", fl, false, true, ICON_NONE, ST_SEGMENT);
            y += kh + gap;
        }
        {   // row 5: ?123 / abc, Show, Space, Connect
            const int wide = kw * 3 / 2, go = kw * 5 / 2, sp = cw - 2 * wide - go - 3 * gap;
            int x = mx;
            add(ID_KEY_SYM, {x, y, wide, kh}, m.wifi_layer == 2 ? "abc" : "?123", fl, m.wifi_layer == 2, true, ICON_NONE, ST_SEGMENT); x += wide + gap;
            add(ID_KEY_SHOW, {x, y, wide, kh}, m.wifi_show ? "Hide" : "Show", fl, m.wifi_show, true, ICON_NONE, ST_SEGMENT); x += wide + gap;
            add(ID_KEY0 + ' ', {x, y, sp, kh}, "space", fl, false, true, ICON_NONE, ST_SEGMENT); x += sp + gap;
            add(ID_KEY_GO, {x, y, go, kh}, "Connect", fb, m.wifi_pw_ok, m.wifi_pw_ok, ICON_NONE, ST_SEGMENT);
            y += kh;
        }
        footLeft = {m.wifi_pw_ok ? "" : "A Wi-Fi password has at least 8 characters.", ""}; footRight = m.build;
    } else if (obdpair) {   // OBD adapter: scan, pick a device to pair, forget
        const bool have = !m.obd_current.empty(), idle = !m.obd_pairing && !m.obd_fixed;
        const int sw = 32 + std::max(ms.textWidth("Forget", fl, true), ms.textWidth("Stop", fl, true)), gap = 12;
        const Rect r0 = listRow(true, "OBD-II adapter", have ? "Using " + m.obd_current + ". Press the button on the adapter and scan to change it." : "None paired yet. Press the button on the adapter, then tap Scan.", 2 * sw + gap, true);
        add(ID_OBD_SCAN, {W_ - mx - sw, r0.y + (r0.h - bh) / 2, sw, bh}, m.obd_scanning ? "Stop" : "Scan", fl, m.obd_scanning, idle, ICON_NONE, ST_BUTTON);
        add(ID_OBD_FORGET, {W_ - mx - 2 * sw - gap, r0.y + (r0.h - bh) / 2, sw, bh}, "Forget", fl, false, have && idle, ICON_NONE, ST_BUTTON);
        for (size_t i = 0; i < m.obd_devs.size() && i < 5; ++i) {
            const auto& d = m.obd_devs[i];
            std::string hint = d.addr; if (d.rssi) hint += "   " + std::to_string(d.rssi) + " dBm";
            const bool cur = d.addr == m.obd_current;
            const int pw = 32 + std::max(ms.textWidth("Paired", fl, true), ms.textWidth("Pair", fl, true));
            const Rect rr = listRow(false, d.name.empty() ? d.addr : d.name, hint, pw, true);
            add(ID_OBD_DEV0 + (int)i, {W_ - mx - pw, rr.y + (rr.h - bh) / 2, pw, bh}, cur ? "Paired" : "Pair", fl, cur, idle, ICON_NONE, ST_BUTTON);
        }
        footLeft = {m.obd_fixed ? "The adapter is set by obd_port in the config file." : m.obd_msg, ""}; footRight = m.build;
    } else if (connections) {   // Connections: fixed height, no scrolling. Bluetooth (phone radio, bonded phones, vehicle) | Wi-Fi | Recovery always visible
        // Everything is measured first. On a short window hints are left out, least useful first (the refusal advice last), and any that fit again
        // afterwards are put back, most useful first; only if that is not enough are fewer phone rows shown ("and N more"). Nothing is shortened or scrolled.
        const int pad = G(12, 10), rh = G(68, 56), moreH = lh(fl) + 8, limit = H_ - G(56, 48) - G(16, 8);
        const int forgetW = 32 + std::max(ms.textWidth("Forget", fl, true), ms.textWidth("Tap again", fl, true)), dotW = 10;
        struct Row { std::string name, hint; int rightW; bool enabled; int prio; bool hide = false; std::string tag; };   // tag: short status shown at the right when the hint is left out   // prio: lower = left out first
        auto rowH = [&](const Row& r) {                                // the same sums as listRow()
            const auto hl = r.hide ? std::vector<std::string>() : wrap(ms, r.hint, fl, cw - r.rightW - 16);
            const int textH = lh(fb) + (hl.empty() ? 0 : 4 + (int)hl.size() * lh(fl));
            return std::max(62, textH + 2 * pad) + 2;
        };
        Row radio{m.bt_phone_radio.empty() ? std::string("Phone radio") : m.bt_phone_radio, "Phones pair with this name. Visible for pairing.", 0, true, 1};
        std::vector<Row> phones;
        for (const auto& d : m.bt_phones) {
            const bool refused = d.refused >= 3 && !d.connected;
            phones.push_back({d.name.empty() ? d.addr : d.name, d.connected ? std::string("Connected") : refused
                ? "Refusing the bridge (" + std::to_string(d.refused) + " times). Forget it here and on the phone, then pair again." : std::string("Paired, not connected"),
                forgetW, true, refused ? 5 : 3, false, d.connected ? "Connected" : refused ? "Refusing" : "Not connected"});
        }
        const std::string vr = m.bt_vehicle_radio;
        Row vehicle{vr.empty() ? std::string("Vehicle") : "Vehicle (pairs with \"" + vr + "\")",
            m.bt_vehicle_paired == 1 ? (m.bt_vehicle_name.empty() ? std::string("Paired") : m.bt_vehicle_name) + (m.bt_vehicle_connected ? ", connected" : ", not connected")
            : m.bt_vehicle_paired == 0 ? "Not paired. In the vehicle's Bluetooth menu, pair \"" + vr + "\". Needed for calls." : std::string("No vehicle radio found."), dotW + 8, true, 4, false, m.bt_vehicle_paired == 1 ? (m.bt_vehicle_connected ? "Connected" : "Not connected") : m.bt_vehicle_paired == 0 ? "Not paired" : "No radio"};
        Row home{"Home network", m.home_wifi.empty() ? "Not connected. The bridge joins it while parked at home." : "Connected", 0, true, 2, false, m.home_wifi.empty() ? "Not connected" : "Connected"};
        const int obdW = 32 + std::max(ms.textWidth("Change", fl, true), ms.textWidth("Pair", fl, true)), wifiW = 32 + std::max(ms.textWidth("Change", fl, true), ms.textWidth("Connect", fl, true));
        Row more = m.wifi_available ? Row{"Pi's Wi-Fi", m.wifi_current.empty() ? "The Pi's own connection (for example the truck's hotspot). Not connected." : "Connected to " + m.wifi_current, wifiW, true, 0, false, m.wifi_current.empty() ? "Not connected" : "Connected"}
                                    : Row{"More networks", "Coming in a later update.", 0, false, 0, false, "Later update"};
        Row obd{"OBD adapter", m.obd_fixed ? "Set by obd_port in the config file." : !m.obd_current.empty() ? "Bluetooth adapter " + m.obd_current : "Pair a Bluetooth OBD-II adapter for the Energy data.", obdW, !m.obd_fixed, 0, false, m.obd_current.empty() ? "Not paired" : "Paired"};
        int shown = std::min(3, (int)phones.size());
        for (;;) {
            std::vector<Row*> rows = {&radio, &vehicle, &home, &more};
            if (m.energy_shown) rows.push_back(&obd);
            for (int i = 0; i < shown; ++i) rows.push_back(&phones[i]);
            std::stable_sort(rows.begin(), rows.end(), [](const Row* a, const Row* b) { return a->prio < b->prio; });
            auto total = [&] {
                int h = y + 3 * (blk + lh(fc) + 8) + rowH(radio) + rowH(vehicle) + rowH(home) + rowH(more) + (m.energy_shown ? rowH(obd) : 0) + rh + ((int)phones.size() > shown ? moreH : 0);
                for (int i = 0; i < shown; ++i) h += rowH(phones[i]);
                return h;
            };
            for (Row* r : rows) r->hide = false;
            for (Row* r : rows) { if (total() <= limit) break; r->hide = true; }
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) if ((*it)->hide) { (*it)->hide = false; if (total() > limit) (*it)->hide = true; }
            if (total() <= limit || shown <= 1) break;
            --shown;
        }
        auto row = [&](bool first, const Row& r) {
            const bool tagged = r.hide && !r.tag.empty();
            const int tw = tagged ? ms.textWidth(r.tag, fl) : 0, right = r.rightW + (tagged ? tw + (r.rightW ? 16 : 0) : 0);
            const Rect rr = listRow(first, r.name, r.hide ? std::string() : r.hint, right, r.enabled);
            if (tagged && c) c->text(W_ - mx - r.rightW - (r.rightW ? 16 : 0) - tw, rr.y + rr.h / 2, r.tag, fl, P_->dim);   // same look as Settings' row values ("Full frame")
            return rr;
        };
        caption("Bluetooth");
        row(true, radio);
        for (int i = 0; i < shown; ++i) {
            const Rect rr = row(false, phones[i]);
            const int id = ID_BT_FORGET0 + i;
            add(id, {W_ - mx - forgetW, rr.y + (rr.h - bh) / 2, forgetW, bh}, "Forget", fl, armed(id), true, ICON_NONE, ST_DANGER_SM);
        }
        bool vfirst = false;
        if ((int)phones.size() > shown) {
            textTop(mx, y + 4, "and " + std::to_string((int)phones.size() - shown) + " more", fl, P_->dim);
            y += moreH; vfirst = true;
        }
        {
            const Rect vrr = row(vfirst, vehicle);
            const bool ok = m.bt_vehicle_paired == 1 && m.bt_vehicle_connected;
            if (c) c->fillRoundRect({W_ - mx - dotW, vrr.y + vrr.h / 2 - 5, dotW, dotW}, 5, ok ? P_->ok : P_->warn);
        }
        if (m.energy_shown) {   // Bluetooth OBD-II adapter: opens the pairing page
            const Rect orr = row(false, obd);
            add(ID_OBD_OPEN, {W_ - mx - obdW, orr.y + (orr.h - bh) / 2, obdW, bh}, m.obd_current.empty() ? "Pair" : "Change", fl, false, !m.obd_fixed, ICON_NONE, ST_BUTTON);
        }
        caption("Wi-Fi");
        row(true, home);
        { const Rect wrr = row(false, more);
          if (m.wifi_available) add(ID_WIFI_OPEN, {W_ - mx - wifiW, wrr.y + (wrr.h - bh) / 2, wifiW, bh}, m.wifi_current.empty() ? "Connect" : "Change", fl, false, true, ICON_NONE, ST_BUTTON); }
        caption("Recovery, tap twice");
        add(ID_BT_RESET, {mx, y, cw, rh}, "Reset Bluetooth", fl, armed(ID_BT_RESET), true, ICON_NONE, ST_DANGER, 0, "Forget all phones. The vehicle stays paired.");
        y += rh;
        footLeft = {"Forget a phone here and on the phone before pairing again.", "Forget on both sides before re-pairing.", ""};
        footRight = m.software_line.empty() ? m.build : m.software_line;
    } else {   // Debug: fixed height, no scrolling; RECOVERY always visible
#ifdef AA_BRIDGE_DEBUG_SENSORS
        caption("Test values sent to the phone");
#else
        caption("Display override");
#endif
        auto override_ = [&](const std::string& name, const std::string& hint, const std::vector<Seg>& segs, bool firstRow) {
            if (compact) {   // one line: 150 px name column, segmented control fills the rest; no hint
                if (!firstRow) y += 8;
                const auto nl = wrap(ms, name, fb, 150);
                for (size_t i = 0; i < nl.size(); ++i) if (c) c->text(mx, y + bh / 2 + (int)((i - (nl.size() - 1) / 2.0) * fb * 1.1), nl[i], fb, P_->text);
                segments(mx + 162, y, cw - 162, segs); y += bh;
            } else {
                if (!firstRow) y += blk;
                textTop(mx, y, name, fb, P_->text); y += lh(fb) + segT;
                segments(mx, y, cw, segs); y += bh;
                if (!hint.empty()) { y += hintT; y += hintLines(mx, y, cw, hint); }
            }
        };
#ifdef AA_BRIDGE_DEBUG_SENSORS   // bench/test builds only: simulated vehicle sensor values (compiled out of release builds)
        override_("Gear", "", {{ID_DBG_GEAR_T, "Vehicle", p.dbg_gear == 0, true}, {ID_DBG_GEAR_P, "Park", p.dbg_gear == 1, true}, {ID_DBG_GEAR_R, "Reverse", p.dbg_gear == 2, true}, {ID_DBG_GEAR_D, "Drive", p.dbg_gear == 3, true}}, true);
        override_("Driving status", "Bench test: simulated speed, gear and brake values.", {{ID_DBG_DRV_T, "Vehicle", p.dbg_driving == 0, true}, {ID_DBG_DRV_PARKED, "Parked", p.dbg_driving == 1, true}, {ID_DBG_DRV_MOVING, "Moving", p.dbg_driving == 2, true}}, false);
        const bool nightFirst = false;
#else
        const bool nightFirst = true;
#endif
        override_("Night mode", "", {{ID_DBG_NIGHT_T, "Vehicle", p.dbg_night == 0, true}, {ID_DBG_NIGHT_DAY, "Day", p.dbg_night == 1, true}, {ID_DBG_NIGHT_NIGHT, "Night", p.dbg_night == 2, true}}, nightFirst);
        caption("Software");
        {   // live update line + hint; while downloading, a progress bar at the right of the row
            const std::string lbl = m.update_line.empty() ? "Up to date" : m.update_line;
            const std::string hint = m.update_line.empty() && m.update_hint.empty() ? "Not checked yet" : m.update_hint;
            int pct = -1;
            if (m.update_line.rfind("Downloading", 0) == 0) { const char* d = m.update_line.c_str() + 11; while (*d == ' ') ++d; if (*d >= '0' && *d <= '9') pct = std::clamp(std::atoi(d), 0, 100); }
            const int barW = pct >= 0 ? std::min(G(300, 200), cw / 3) : 0, tw = cw - (barW ? barW + 24 : 0);
            const auto ll = wrap(ms, lbl, fb, tw);
            for (size_t i = 0; i < ll.size(); ++i) textTop(mx, y + (int)i * lh(fb), ll[i], fb, P_->text);
            const int top = y; y += (int)ll.size() * lh(fb);
            if (!hint.empty()) { y += compact ? 2 : 4; y += hintLines(mx, y, tw, hint); }
            if (barW && c) {
                const Rect tr{W_ - mx - barW, top + (y - top) / 2 - 5, barW, 10};
                c->fillRoundRect(tr, 5, P_->track);
                if (pct > 0) c->fillRoundRect({tr.x, tr.y, std::max(10, barW * pct / 100), 10}, 5, P_->acc);
            }
        }
        caption("Vehicle reports");
        {   // 3-column key/value grid in a card. 1080: key above value. 720: key and value on one line.
            const int padY = compact ? 10 : 14, padX = compact ? 16 : 20, rg = compact ? 6 : 10, colG = 16, colW = (cw - 2 * padX - 2 * colG) / 3;
            const int n = (int)m.vehicle_kv.size(), rows = n ? (n + 2) / 3 : 1, cellH = compact ? lh(fl) : lh(fc) + lh(fl);
            const Rect box{mx, y, cw, 2 * padY + rows * cellH + (rows - 1) * rg};
            if (c) {
                c->fillRoundRect(box, 8, P_->surf);
                if (!n) textTop(box.x + padX, box.y + padY, "No vehicle data yet", fl, P_->dim);
                for (int i = 0; i < n; ++i) {
                    const int cx = box.x + padX + (i % 3) * (colW + colG), cy = box.y + padY + (i / 3) * (cellH + rg);
                    const auto& kv = m.vehicle_kv[i];
                    if (compact) {   // shared baseline
                        const int base = cy + (int)std::lround(fl * 0.93);
                        c->text(cx, capB(base, fc), kv.first, fc, P_->dim);
                        c->text(cx + ms.textWidth(kv.first, fc) + 8, capB(base, fl), kv.second, fl, P_->text);
                    } else {
                        textTop(cx, cy, kv.first, fc, P_->dim);
                        textTop(cx, cy + lh(fc), kv.second, fl, P_->text);
                    }
                }
            }
            y = box.y + box.h;
        }
        caption("Recovery, tap twice");
        {   // equal buttons; the first tap turns the SAME rectangle red ("Tap again to confirm" + a 3 s countdown line), nothing moves or resizes
            struct R { int id; std::string l1, l2; };
            std::vector<R> rs;
            if (!m.update_staged.empty()) rs.push_back({ID_DBG_APPLY_UPDATE, "Restart into", m.update_staged});
            rs.push_back({ID_DBG_RESTART, "Restart bridge", "Video and phone link"});
            rs.push_back({ID_DBG_REBOOT, "Reboot Pi", "Whole adapter"});
            const int n = (int)rs.size(), gap = 8, rh = G(68, 56), w = (cw - (n - 1) * gap) / n;
            for (int i = 0; i < n; ++i) {
                const int x = mx + i * (w + gap), ww = i == n - 1 ? mx + cw - x : w;
                add(rs[i].id, {x, y, ww, rh}, rs[i].l1, fl, armed(rs[i].id), true, ICON_NONE, ST_DANGER, 0, rs[i].l2);
            }
            y += rh;
        }
        footLeft = {"Android Auto returns by itself.", ""};
        footRight = m.software_line.empty() ? m.build : m.software_line;
    }
    if (c) drawFooter(*c, footLeft, footRight);
    if (!c) for (auto& w : added) widgets_.push_back(std::move(w));
    else page_bottom_ = y;
}

void Menu::drawFooter(Canvas& c, const std::vector<std::string>& left, const std::string& right) {
    const int mx = G(48, 24), fh = G(56, 48), cy = H_ - fh / 2, fc = fCap();
    c.fillRoundRect({mx, H_ - fh, W_ - 2 * mx, 1}, 0, P_->line);
    const int rw = right.empty() ? 0 : c.textWidth(right, fc);
    if (rw) c.text(W_ - mx - rw, cy, right, fc, P_->dim);
    for (const auto& l : left) {                                     // first candidate that fits left of the tag (24 px clear); never shortened with "..."
        if (c.textWidth(l, fc) <= W_ - 2 * mx - rw - (rw ? 24 : 0)) { if (!l.empty()) c.text(mx, cy, l, fc, P_->dim); break; }
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------------------------------------------
// Icons are drawn into a square box: Material masks fill the box (their 24 px grid carries its own padding), hand-drawn ones use fractions of it.
void Menu::drawIcon(Canvas& c, int icon, const Rect& area, Color fg, double alpha) {
    const int u = std::min(area.w, area.h);
    const double ox = area.x + (area.w - u) / 2.0, oy = area.y + (area.h - u) / 2.0;
    auto X = [&](double f) { return ox + f * u; };
    auto Y = [&](double f) { return oy + f * u; };
    auto R = [&](double fx, double fy, double fw, double fh) { return Rect{(int)std::lround(X(fx)), (int)std::lround(Y(fy)), std::max(1, (int)std::lround(fw * u)), std::max(1, (int)std::lround(fh * u))}; };
    const Color col = fg.withAlpha(alpha);
    {   // the icon set (Material Design Icons, alpha masks): everything but the Android Auto mark, the bolt and the small glyphs
        const char* nm = icon == ICON_CAM ? "videocam" : icon == ICON_PIP ? "picture_in_picture_alt" : icon == ICON_SPLIT ? "splitscreen" : icon == ICON_GEAR ? "settings"
            : icon == ICON_MAX ? "fullscreen" : icon == ICON_CLOSE ? "close" : icon == ICON_FIT ? "fit_screen" : icon == ICON_FILL ? "zoom_out_map" : icon == ICON_MIRROR ? "flip"
            : icon == ICON_FLIP ? "flip_vertical" : icon == ICON_RESET ? "settings_backup_restore" : icon == ICON_ZONE ? "crop" : icon == ICON_PRECOND ? "battery_charging_full" : nullptr;
        if (const IconMask* mk = nm ? iconMask(nm) : nullptr) {
            c.drawMask(mk->a, mk->w, mk->h, {(int)std::lround(ox), (int)std::lround(oy), u, u}, col);
            return;
        }
    }
    const double t = std::max(2.0, u * 0.075);                                   // stroke of the hand-drawn icons
    switch (icon) {
    case ICON_AA:      // navigation arrow (the Android Auto mark)
        c.fillTriangle(X(0.5), Y(0.14), X(0.18), Y(0.84), X(0.5), Y(0.68), col);
        c.fillTriangle(X(0.5), Y(0.14), X(0.82), Y(0.84), X(0.5), Y(0.68), col.withAlpha(alpha * 0.72));
        break;
    case ICON_ENERGY: {    // lightning bolt (Material "bolt" shape, hand-drawn: not in the icon set)
        c.fillTriangle(X(0.56), Y(0.10), X(0.30), Y(0.56), X(0.50), Y(0.56), col);
        c.fillTriangle(X(0.44), Y(0.90), X(0.70), Y(0.44), X(0.50), Y(0.44), col);
        c.fillTriangle(X(0.30), Y(0.56), X(0.50), Y(0.56), X(0.52), Y(0.44), col);
        c.fillTriangle(X(0.48), Y(0.56), X(0.70), Y(0.44), X(0.50), Y(0.44), col);
        break; }
    case ICON_MIN: {   // four corner brackets pointing inward (leave full screen)
        const double a = 0.20, b = 0.46, k = 0.08;
        for (int sx = 0; sx < 2; ++sx) for (int sy = 0; sy < 2; ++sy) {
            const double x0 = sx ? 1 - b : b, y0 = sy ? 1 - b : b, lx = (b - a) * (sx ? 1 : -1), ly = (b - a) * (sy ? 1 : -1);
            c.fillRoundRect(R(std::min(x0, x0 + lx), sy ? y0 : y0 - k, std::abs(lx), k), 1, col);
            c.fillRoundRect(R(sx ? x0 : x0 - k, std::min(y0, y0 + ly), k, std::abs(ly)), 1, col);
        }
        break; }
    case ICON_CHEV:    // ">" (header buttons, list rows)
        c.line(X(0.42), Y(0.30), X(0.60), Y(0.50), std::max(2.0, u * 0.09), col);
        c.line(X(0.60), Y(0.50), X(0.42), Y(0.70), std::max(2.0, u * 0.09), col);
        break;
    case ICON_CHECK:
        c.line(X(0.20), Y(0.52), X(0.40), Y(0.72), std::max(2.0, u * 0.11), col);
        c.line(X(0.40), Y(0.72), X(0.80), Y(0.30), std::max(2.0, u * 0.11), col);
        break;
    case ICON_BANG:
        c.line(X(0.5), Y(0.20), X(0.5), Y(0.56), std::max(2.0, u * 0.13), col);
        c.fillRoundRect(R(0.43, 0.70, 0.14, 0.14), u * 0.07, col);
        break;
    case ICON_VIZ: {       // a dancer: head, torso, one arm up and one out, a bent knee
        const double th = t * 1.5;
        c.fillRoundRect(R(0.41, 0.06, 0.18, 0.18), u * 0.09, col);
        c.line(X(0.50), Y(0.30), X(0.48), Y(0.58), th, col);
        c.line(X(0.50), Y(0.35), X(0.78), Y(0.13), th, col);
        c.line(X(0.50), Y(0.38), X(0.20), Y(0.52), th, col);
        c.line(X(0.48), Y(0.58), X(0.30), Y(0.92), th, col);
        c.line(X(0.48), Y(0.58), X(0.72), Y(0.74), th, col); c.line(X(0.72), Y(0.74), X(0.80), Y(0.93), th, col);
        break; }
    case ICON_ART: {       // a framed picture: sun and two hills
        c.strokeRoundRect(R(0.10, 0.18, 0.80, 0.64), u * 0.06, t, col);
        c.fillRoundRect(R(0.62, 0.30, 0.14, 0.14), u * 0.07, col);
        c.fillTriangle(X(0.16), Y(0.76), X(0.40), Y(0.44), X(0.64), Y(0.76), col);
        c.fillTriangle(X(0.46), Y(0.76), X(0.66), Y(0.54), X(0.84), Y(0.76), col.withAlpha(alpha * 0.6));
        break; }
    case ICON_PLAY: c.fillTriangle(X(0.30), Y(0.18), X(0.30), Y(0.82), X(0.82), Y(0.50), col); break;
    case ICON_STOP: c.fillRoundRect(R(0.22, 0.22, 0.56, 0.56), u * 0.08, col); break;
    case ICON_PHONE: c.strokeRoundRect(R(0.30, 0.10, 0.40, 0.80), u * 0.07, t, col); c.fillRoundRect(R(0.43, 0.76, 0.14, 0.04), u * 0.02, col); break;   // a phone, portrait, with its home bar
    case ICON_PAUSE: c.fillRoundRect(R(0.26, 0.20, 0.16, 0.60), u * 0.04, col); c.fillRoundRect(R(0.58, 0.20, 0.16, 0.60), u * 0.04, col); break;
    case ICON_NEXT: c.fillTriangle(X(0.22), Y(0.20), X(0.22), Y(0.80), X(0.64), Y(0.50), col); c.fillRoundRect(R(0.68, 0.20, 0.10, 0.60), u * 0.03, col); break;
    case ICON_PREV: c.fillTriangle(X(0.78), Y(0.20), X(0.78), Y(0.80), X(0.36), Y(0.50), col); c.fillRoundRect(R(0.22, 0.20, 0.10, 0.60), u * 0.03, col); break;
    case ICON_RADIO: {     // a portable radio: body, speaker, two dial lines, antenna
        c.strokeRoundRect(R(0.12, 0.34, 0.76, 0.48), u * 0.07, t, col);
        c.strokeRoundRect(R(0.22, 0.45, 0.26, 0.26), u * 0.13, std::max(1.5, t * 0.8), col);
        c.line(X(0.58), Y(0.50), X(0.78), Y(0.50), t * 0.9, col);
        c.line(X(0.58), Y(0.66), X(0.78), Y(0.66), t * 0.9, col);
        c.line(X(0.64), Y(0.34), X(0.80), Y(0.12), t * 0.9, col);
        break; }
    default: break;
    }
}

// A station logo (art key from stationArtName) centred on a light rounded tile, so dark logos stay readable; false (nothing drawn) when the station has no art.
static bool drawLogoTile(Canvas& c, const std::string& key, const Rect& t, int pad, int radius) {
    const Bitmap* a = key.empty() ? nullptr : art(key, t.w - 2 * pad, t.h - 2 * pad);
    if (!a) return false;
    c.fillRoundRect(t, radius, Color{245, 245, 245, 255});
    c.drawImage(a->rgba.data(), a->w, a->h, t.x + (t.w - a->w) / 2, t.y + (t.h - a->h) / 2);   // drawImage blends transparent pixels onto the tile
    return true;
}

void Menu::drawWidget(Canvas& c, const Widget& w) {
    if (w.id == ID_NONE || w.id == ID_ZONE_CANVAS) return;                    // invisible touch absorbers
    const Color white{255, 255, 255, 255};
    if (w.id == ID_SPLIT_HANDLE) {                                            // the divider grip: a short bar on the pane boundary (the hit band is much taller)
        const int gw = S(96), gh = S(8), cy = w.r.y + w.r.h / 2;
        c.fillRoundRect({(w.r.x + w.r.w - gw) / 2 - S(6), cy - gh / 2 - S(6), gw + S(12), gh + S(12)}, S(10), P_->paneBtn);
        c.fillRoundRect({(w.r.x + w.r.w - gw) / 2, cy - gh / 2, gw, gh}, gh / 2, w.selected ? P_->acc : white.withAlpha(0.85));
        return;
    }
    const bool pressed = pressed_ == w.id;
    switch (w.style) {
    case ST_TILE: {    // control bar tile: rest = no fill; selected mode = blue; Precondition on = amber
        const bool warm = w.id == ID_PRECOND && w.selected;
        const Color bg = warm ? P_->warn : w.selected ? P_->acc : pressed ? P_->surf2 : Color{0, 0, 0, 0};
        if (bg.a) c.fillRoundRect(w.r, 10, bg);
        const Color fg = warm ? P_->warnT : w.selected ? white : P_->tileIc;
        drawIcon(c, w.icon, {w.r.x + (w.r.w - 28) / 2, w.r.y + (w.r.h - 28) / 2, 28, 28}, fg, 1.0);
        break; }
    case ST_PANE: {    // PiP Max / Close
        c.fillRoundRect(w.r, 10, pressed ? P_->acc : P_->paneBtn);
        drawIcon(c, w.icon, {w.r.x + (w.r.w - 28) / 2, w.r.y + (w.r.h - 28) / 2, 28, 28}, white, 1.0);
        break; }
    case ST_CHIP: {    // full-screen camera bar
        const Color bg = w.selected ? P_->acc : pressed ? P_->surf2 : P_->barBg;
        const Color fg = w.selected ? white : w.enabled ? P_->text : P_->off;
        c.fillRoundRect(w.r, 12, bg);
        if (!w.selected) c.strokeRoundRect(w.r, 12, 1, P_->line2);
        const int ic = 28, gap = 6, tot = ic + gap + lh(w.px), top = w.r.y + (w.r.h - tot) / 2;
        drawIcon(c, w.icon, {w.r.x + (w.r.w - ic) / 2, top, ic, ic}, fg, 1.0);
        c.textCentered({w.r.x, top + ic + gap, w.r.w, lh(w.px)}, w.label, w.px, fg);
        break; }
    case ST_SEGMENT: {
        const Color bg = w.selected ? P_->acc : pressed ? P_->track : P_->surf2;
        const double ro = 6, ri = 4, l = (w.corners & 1) ? ro : ri, r = (w.corners & 2) ? ro : ri;
        c.fillRoundRect4(w.r, l, r, r, l, bg);
        c.textCentered(w.r, w.label, w.px, w.selected ? white : w.enabled ? P_->text : P_->off, w.selected);
        break; }
    case ST_HEADER: {  // "Experimental >" / "Debug >"
        c.fillRoundRect(w.r, 6, pressed ? P_->track : P_->surf2);
        c.text(w.r.x + 18, w.r.y + w.r.h / 2, w.label, w.px, P_->text);
        drawIcon(c, ICON_CHEV, {w.r.x + w.r.w - 12 - 22, w.r.y + (w.r.h - 22) / 2, 22, 22}, P_->dim);
        break; }
    case ST_XBTN: {
        c.fillRoundRect(w.r, 6, pressed ? P_->track : P_->surf2);
        const int ic = G(28, 24);
        drawIcon(c, ICON_CLOSE, {w.r.x + (w.r.w - ic) / 2, w.r.y + (w.r.h - ic) / 2, ic, ic}, P_->text);
        break; }
    case ST_ROW:       // chevron row: text drawn by the page; only press feedback here
        if (pressed) c.fillRoundRect(w.r, 0, P_->surf2.withAlpha(0.5));
        break;
    case ST_TOGGLE: {  // 64x36 switch at the right end of the row
        const Rect t{w.r.x + w.r.w - 64, w.r.y + (w.r.h - 36) / 2, 64, 36};
        if (w.selected) c.fillRoundRect(t, 18, P_->acc);
        else { c.fillRoundRect(t, 18, P_->surf2); c.strokeRoundRect(t, 18, 1, P_->line2); }
        c.fillRoundRect({t.x + (w.selected ? 32 : 4), t.y + 4, 28, 28}, 14, w.selected ? white : P_->tileIc);
        break; }
    case ST_DANGER: {  // recovery: at rest dark red with two lines; armed: the same rect solid red, "Tap again to confirm" + countdown line
        const bool arm = w.selected;
        c.fillRoundRect(w.r, 6, arm ? P_->danger : P_->dangerBg);
        const int fc = fCap(), tot = lh(w.px) + lh(fc), top = w.r.y + (w.r.h - tot) / 2;
        c.textCentered({w.r.x, top, w.r.w, lh(w.px)}, arm ? std::string("Tap again to confirm") : w.label, w.px, arm ? white : P_->dangerFg, true);
        c.textCentered({w.r.x, top + lh(w.px), w.r.w, lh(fc)}, arm ? w.label : w.label2, fc, arm ? P_->armedFg2 : P_->dangerFg2);
        if (arm) {
            const double left = std::clamp((3000.0 - (now_ - arm_t_)) / 3000.0, 0.0, 1.0);
            const int bw = (int)std::lround(w.r.w * left);
            if (bw > 0) c.fillRoundRect4({w.r.x, w.r.y + w.r.h - 4, bw, 4}, 0, bw >= w.r.w - 2 ? 0 : 2, 2, 2, white.withAlpha(0.85));
        }
        break; }
    case ST_DANGER_SM: {   // "Forget" in a list row: the same two-tap rule in one line; armed = the same rect solid red, "Tap again" + countdown line
        const bool arm = w.selected;
        c.fillRoundRect(w.r, 6, arm ? P_->danger : P_->dangerBg);
        c.textCentered(w.r, arm ? std::string("Tap again") : w.label, w.px, arm ? white : P_->dangerFg, true);
        if (arm) {
            const double left = std::clamp((3000.0 - (now_ - arm_t_)) / 3000.0, 0.0, 1.0);
            const int bw = (int)std::lround(w.r.w * left);
            if (bw > 0) c.fillRoundRect4({w.r.x, w.r.y + w.r.h - 4, bw, 4}, 0, bw >= w.r.w - 2 ? 0 : 2, 2, 2, white.withAlpha(0.85));
        }
        break; }
    default: {         // plain button (Clear, zone editor buttons)
        const Color bg = !w.enabled ? P_->surf2.withAlpha(0.6) : w.selected ? P_->acc : (pressed ? P_->track : P_->surf2);
        const Color fg = !w.enabled ? P_->off : w.selected ? white : P_->text;
        c.fillRoundRect(w.r, 6, bg);
        if (w.icon != ICON_NONE) drawIcon(c, w.icon, {w.r.x + w.r.w / 5, w.r.y + w.r.h / 5, w.r.w * 3 / 5, w.r.h * 3 / 5}, fg, 1.0);
        else if (!w.art.empty()) {                                                      // a station button: its logo (or a placeholder) at the left, the name after it, the same place every time
            const int sz = w.r.h - S(12), tw = stationTileW(w.r.h), tx = w.r.x + S(6);
            drawStationTile(c, w.art, {tx, w.r.y + S(6), tw, sz}, S(4), P_->surf);
            const int nx = tx + tw + S(10), room = w.r.x + w.r.w - nx - S(8); int fp = w.px;      // left-aligned so every name starts in the same place; a long one shrinks to fit
            while (fp > S(13) && c.textWidth(w.label, fp, w.selected) > room) --fp;
            c.text(nx, w.r.y + w.r.h / 2, w.label, fp, fg, w.selected);
        } else c.textCentered(w.r, w.label, w.px, fg, w.selected);
    } }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Energy page (Mode::Energy): opaque, device-owned. Design "combined" (ford-native layout): header, hero line (battery %), battery bar, two cards,
// a details list in priority order (as many rows as fit above the footer), footer. Everything comes from the Model's energy_* fields; values the
// Model does not carry (range, time to target, trip efficiency) are left out rather than invented.
// ---------------------------------------------------------------------------------------------------------------------------------------------
namespace {
struct Tok { std::string s; bool num; };
// "+12.3 kW" -> [+12.3 (num), kW], "62% to 90%" -> [62, %, to, 90, %], "regen" -> [regen (num)]
std::vector<Tok> tokens(const std::string& v) {
    std::vector<Tok> out; size_t i = 0;
    while (i < v.size()) {
        while (i < v.size() && v[i] == ' ') ++i;
        if (i >= v.size()) break;
        size_t j = v.find(' ', i); if (j == std::string::npos) j = v.size();
        const std::string w = v.substr(i, j - i);
        size_t k = 0; while (k < w.size() && (std::isdigit((unsigned char)w[k]) || w[k] == '.' || w[k] == '+' || w[k] == '-')) ++k;
        if (k == 0) out.push_back({w, out.empty()});                     // a leading word ("regen", a dash) is the readout itself
        else { out.push_back({w.substr(0, k), true}); if (k < w.size()) out.push_back({w.substr(k), false}); }
        i = j;
    }
    return out;
}
bool parseNum(const std::string& s, double& v) { char* e = nullptr; const char* b = s.c_str(); while (*b == ' ' || *b == '+') ++b; v = std::strtod(b, &e); return e && e != b; }
}  // namespace

void Menu::layoutTrips(const Model& m) {
    const int ry0 = G(84, 64) + 10 + 52 + 14 + S(kTripTileH) + S(kTripTileGap), by = stripShownOn(m) ? mediaStripRect().y - S(12) - 52 : H_ - S(120);
    const int per = std::clamp((by - S(8) - ry0) / tripRowH(), 3, ID_TRIP_ROWMAX - ID_TRIP_ROW0 + 1), total = (int)m.trip_rows.size();
    tp_pages_ = std::max(1, (total + per - 1) / per); tp_page_ = std::clamp(m.trip_page, 0, tp_pages_ - 1); tp_first_ = tp_page_ * per;
    tp_per_ = per;
}

// Top of the Energy page's content: under the header and, with tabs, under the tab strip.
int Menu::energyTop(const Model& m) const { return G(84, 64) + (m.energy_tabs.empty() ? 14 : 10 + 52 + 14); }

void Menu::drawEnergyPage(Canvas& c, const Model& m) {
    if (m.energy_tabs.empty() || m.energy_tab <= 1) { drawEnergyMain(c, m); return; }   // the Drive and Charging tabs: the design of the single page
    Color pageBg = P_->bg; pageBg.a = 255;                              // opaque, in the current theme: text colours follow the palette, so a hard-coded black page made day-mode values unreadable
    c.fillRoundRect({0, 0, W_, H_}, 0, pageBg);
    const int mg = G(48, 24), cw = W_ - 2 * mg, hdr = G(84, 64);
    energyHeader(c, m, hdr);
    int y = energyTop(m);
    // two big tiles (a Trips detail uses shorter ones: its statistics need the room)
    const bool det = m.trip_detail, compact = det || m.energy_tab == 2;       // the Trips tab (list and detail alike) has the same shorter tiles: the same numbers look the same in both
    const int th = compact ? S(kTripTileH) : S(150), tw = (cw - S(16)) / 2;
    auto tile = [&](int x, const std::string& big, const std::string& label, bool accent) {
        c.fillRoundRect({x, y, tw, th}, 8, P_->surf);                                   // the Drive tab's card: flat surface, small dim title, big readout with its unit small
        const int fl = fLabel(), fb = fBody(), fr = std::min(fRead(), th - lh(fl) - S(40));
        c.text(x + S(22), capY(y + S(14), fl), label, fl, P_->dim);
        const int base = y + S(14) + lh(fl) + S(12) + (int)std::lround(fr * 0.805); int xx = x + S(22);
        for (const auto& t : tokens(big)) {
            if (t.num) { c.text(xx, capB(base, fr), t.s, fr, accent ? P_->accT : P_->text); xx += c.textWidth(t.s, fr) + 8; }
            else { c.text(xx, capB(base, fb), t.s, fb, P_->dim); xx += c.textWidth(t.s, fb) + 14; }
        }
    };
    tile(mg, m.energy_big_a, m.energy_big_a_label, false);
    tile(mg + tw + S(16), m.energy_big_b, m.energy_big_b_label, m.energy_big_b == "regen");
    y += th + (compact ? S(kTripTileGap) : S(18));
    if (m.energy_tab == 2 && !m.trip_detail) {                           // Trips list: one full-width row per record, then the paging buttons
        const int trh = tripRowH(), px = G(22, 19), cw2 = cw - S(40);
        // columns: type | when | distance or energy | efficiency or peak | battery (numbers right-aligned in their column, so the figures line up down the page)
        const double fx[5] = {0.0, 0.10, 0.34, 0.53, 0.74}, fw[5] = {0.10, 0.24, 0.19, 0.21, 0.26};
        const int x0 = mg + S(26);
        for (int i = 0; i < tp_per_ && tp_first_ + i < (int)m.trip_rows.size(); ++i) {
            const auto& tr = m.trip_rows[(size_t)(tp_first_ + i)]; const int ry = y + i * trh;
            c.fillRoundRect({mg, ry, cw, trh - S(4)}, 8, P_->surf);                                  // a card per record, like the Drive tab's
            const Color tc = tr.level == 1 ? P_->acc : P_->text, sc = tr.level == 2 ? P_->warn : tr.level == 1 ? P_->acc : P_->text;
            c.fillRoundRect({mg + S(8), ry + S(8), S(5), trh - S(4) - S(16)}, S(2), tr.kind == 1 ? P_->acc : P_->dim);          // the bar's colour tells a charge from a trip
            const int cy = ry + (trh - S(4)) / 2;
            if (tr.cols.size() == 5) {
                for (int k = 0; k < 5; ++k) {
                    const int cx = x0 + (int)(fx[k] * cw2), cwid = (int)(fw[k] * cw2);
                    int fp = px; while (fp > S(13) && c.textWidth(tr.cols[k], fp) > cwid - S(8)) fp -= 1;
                    const int tw2 = c.textWidth(tr.cols[k], fp);
                    c.text(k >= 2 ? cx + cwid - S(8) - tw2 : cx, cy, tr.cols[k], fp, k < 2 ? tc : sc);
                }
            } else {                                                                                // a record without columns: title left, summary right
                c.text(x0, cy, tr.title, px, tc);
                c.text(mg + cw - S(16) - c.textWidth(tr.summary, px), cy, tr.summary, px, sc);
            }
        }
        if (m.trip_rows.empty()) c.text(mg, y + S(30), "No trips or charges recorded yet", S(26), P_->dim);
        const int pagerY = stripShownOn(m) ? mediaStripRect().y - S(12) - 52 : H_ - S(120);
        if (tp_pages_ > 1) { const std::string pg = "Page " + std::to_string(tp_page_ + 1) + " / " + std::to_string(tp_pages_); c.text(mg, pagerY + S(26), pg, S(22), P_->dim); }
        if (stripShownOn(m)) { const Rect sb = mediaStripRect(); drawRadioPane(c, m, sb, S(18), 0); c.strokeRoundRect(sb, S(18), std::max(1, S(2)), P_->line); }
        c.text(mg, H_ - S(28), m.energy_link, S(18), P_->dim);
        if (!m.build.empty()) { const int bw = c.textWidth(m.build, S(18)); c.text(mg + cw - bw, H_ - S(28), m.build, S(18), P_->dim); }
        return;
    }
    // GPS track mini-map (trip detail): the polyline fitted into a box on the right, start and end marked
    int rows_cw = cw;
    if (m.trip_detail && (m.trip_track.size() >= 2 || !m.trip_map_note.empty())) {      // a trip's detail always has the map's place (a note says why when there is none)
        rows_cw = cw * 55 / 100;
        const Rect box{mg + rows_cw + S(24), y, cw - rows_cw - S(24), H_ - S(130) - y};
        c.fillRoundRect(box, S(18), P_->surf); c.strokeRoundRect(box, S(18), std::max(1, S(2)), P_->line);
        if (m.trip_track.size() < 2) {                                                   // the note wraps at spaces to the box (a narrow window is far narrower than the sentence)
            std::vector<std::string> lines; std::string cur; const int maxw = box.w - S(32), px = S(22);
            for (size_t i = 0; i < m.trip_map_note.size();) {
                size_t j = m.trip_map_note.find(' ', i); if (j == std::string::npos) j = m.trip_map_note.size();
                const std::string w = m.trip_map_note.substr(i, j - i), t = cur.empty() ? w : cur + " " + w;
                if (!cur.empty() && c.textWidth(t, px) > maxw) { lines.push_back(cur); cur = w; } else cur = t;
                i = j + 1;
            }
            if (!cur.empty()) lines.push_back(cur);
            const int lh = S(30), y0 = box.y + (box.h - (int)lines.size() * lh) / 2;
            for (size_t i = 0; i < lines.size(); ++i) c.textCentered({box.x, y0 + (int)i * lh, box.w, lh}, lines[i], px, P_->dim);
        }
    }
    if (m.trip_detail && m.trip_track.size() >= 2) {
        const Rect box{mg + rows_cw + S(24), y, cw - rows_cw - S(24), H_ - S(130) - y};
        double la0 = 1e9, la1 = -1e9, lo0 = 1e9, lo1 = -1e9;
        for (const auto& p : m.trip_track) { la0 = std::min(la0, p.first); la1 = std::max(la1, p.first); lo0 = std::min(lo0, p.second); lo1 = std::max(lo1, p.second); }
        const double kx = std::cos((la0 + la1) / 2.0 * 3.14159265358979 / 180.0);            // a degree of longitude is shorter away from the equator
        const double w = std::max(1e-6, (lo1 - lo0) * kx), h = std::max(1e-6, la1 - la0), pad = S(28);
        const double sc = std::min((box.w - 2 * pad) / w, (box.h - 2 * pad) / h);
        const double ox = box.x + (box.w - w * sc) / 2.0, oy = box.y + (box.h - h * sc) / 2.0;
        auto pt = [&](const std::pair<double, double>& p) { return std::make_pair(ox + (p.second - lo0) * kx * sc, oy + (la1 - p.first) * sc); };
        for (size_t i = 1; i < m.trip_track.size(); ++i) { const auto a = pt(m.trip_track[i - 1]), b = pt(m.trip_track[i]); c.line(a.first, a.second, b.first, b.second, std::max(2.0, (double)S(4)), P_->acc); }
        const auto s0 = pt(m.trip_track.front()), s1 = pt(m.trip_track.back());
        c.fillRoundRect({(int)s0.first - S(9), (int)s0.second - S(9), S(18), S(18)}, S(9), P_->text);
        c.fillRoundRect({(int)s1.first - S(9), (int)s1.second - S(9), S(18), S(18)}, S(9), P_->warn);
    }
    if (m.truck_on) {                                                    // overhead truck, nose up, in a small box at the upper right; the rows keep the wide column on the left (one font size)
        rows_cw = cw * 68 / 100;
        const Rect box{mg + rows_cw + S(24), y, cw - rows_cw - S(24), std::min(H_ - S(80) - y, S(330))};
        c.fillRoundRect(box, S(18), P_->surf); c.strokeRoundRect(box, S(18), std::max(1, S(2)), P_->line);
        const int L = std::min(box.h - S(90), (int)((box.w - S(60)) / 0.46)), Wd = (int)(L * 0.36);           // body length / width
        const int cx = box.x + box.w / 2, bx = cx - Wd / 2, by = box.y + S(40) + (box.h - S(40) - L) / 2;
        auto R = [&](int x, int yy, int w, int h, int r, Color col) { c.fillRoundRect({x, yy, w, h}, r, col); };
        if (const Bitmap* a = art("truck", Wd * 14 / 10, L)) c.drawImage(a->rgba.data(), a->w, a->h, cx - a->w / 2, by + (L - a->h) / 2);   // photo-style art replaces the drawn body; lamps, port and gear still draw on top
        else {
        const int ww = (int)(L * 0.06), wl = (int)(L * 0.15);                                                // wheels stick out a little at each side
        for (int fy : {(int)(L * 0.17), (int)(L * 0.80)}) { R(bx - ww / 2, by + fy - wl / 2, ww, wl, ww / 3, P_->dim); R(bx + Wd - ww / 2, by + fy - wl / 2, ww, wl, ww / 3, P_->dim); }
        R(bx, by, Wd, L, Wd / 6, P_->line);                                                               // body
        R(bx + Wd / 12, by + (int)(L * 0.62), Wd - Wd / 6, (int)(L * 0.35), Wd / 20, P_->surf);               // bed
        R(bx + Wd / 9, by + (int)(L * 0.30), Wd - 2 * Wd / 9, (int)(L * 0.07), Wd / 14, P_->surf);            // windshield
        R(bx + Wd / 9, by + (int)(L * 0.51), Wd - 2 * Wd / 9, (int)(L * 0.06), Wd / 14, P_->surf);            // rear glass
        R(bx - Wd / 9, by + (int)(L * 0.32), Wd / 9, (int)(L * 0.05), Wd / 30, P_->dim); R(bx + Wd, by + (int)(L * 0.32), Wd / 9, (int)(L * 0.05), Wd / 30, P_->dim);   // mirrors
        }
        const int hw = std::max(S(14), Wd / 4), hh = std::max(S(8), (int)(L * 0.02));
        const Color rev = m.truck_gear == 102 ? P_->text : P_->off;
        R(bx + Wd / 14 + hw / 2, by + L - (int)(L * 0.012) - hh, hw / 2, hh, hh / 2, rev); R(bx + Wd - Wd / 14 - hw, by + L - (int)(L * 0.012) - hh, hw / 2, hh, hh / 2, rev);   // reverse lamps
        const Color port = m.truck_port == 2 ? P_->acc : m.truck_port == 1 ? P_->text : P_->off;                   // charge port: front left fender (driver side)
        R(bx - S(3), by + (int)(L * 0.21), S(10), (int)(L * 0.05), S(3), port);
        if (m.truck_gear >= 0) { const char* g = m.truck_gear == 101 ? "P" : m.truck_gear == 102 ? "R" : m.truck_gear == 100 ? "D" : "N"; c.textCentered({bx, by + (int)(L * 0.38), Wd, (int)(L * 0.12)}, g, S(44), P_->text); }
        if (m.truck_brake == 1) c.textCentered({box.x, box.y + S(6), box.w, S(36)}, "PARKING BRAKE", S(22), P_->warn);
    }
    // rows: label left, value+unit right, in two columns when the width allows
    const int rh = det ? S(34) : S(50), cols = rows_cw >= S(820) ? 2 : 1, colw = (rows_cw - (cols - 1) * S(24)) / cols;
    const int lpx = det ? S(21) : S(24), vpx0 = det ? S(25) : S(28), rgap = det ? S(3) : S(6);
    int col = 0, rowy = y;
    for (const auto& r : m.energy_rows) {
        if (rowy + rh > H_ - (m.trip_detail ? S(130) : S(56))) break;    // what does not fit is simply not shown (a detail keeps room for its Back button)
        const int x = mg + col * (colw + S(24));
        c.fillRoundRect({x, rowy + rh - std::max(1, S(1)), colw, std::max(1, S(1))}, 0, P_->line);
        c.text(x, rowy + rh / 2, r.label, lpx, P_->dim);
        const Color vc = r.level < 0 ? P_->off : r.level == 1 ? P_->acc : r.level == 2 ? P_->warn : r.level == 3 ? P_->dim : P_->text;     // 3 = raw / undecoded value
        const std::string v = r.level < 0 ? std::string("\xe2\x80\x94") : r.value;        // em dash for stale
        const int uw = r.unit.empty() || r.level < 0 ? 0 : c.textWidth(r.unit, S(18)) + S(6);
        int vpx = vpx0, lp = lpx;
        auto fits = [&] { return c.textWidth(r.label, lp) + S(24) + uw + c.textWidth(v, vpx) <= colw; };
        while (!fits() && vpx > S(15)) vpx -= S(2);                                              // a long value shrinks until it fits beside its label instead of running over it...
        while (!fits() && lp > S(14)) lp -= S(2);                                                // ...and then the label does, so the two never overlap in a narrow column
        c.text(x, rowy + rh / 2, r.label, lp, P_->dim);
        const int vw = c.textWidth(v, vpx);
        c.text(x + colw - uw - vw, rowy + rh / 2, v, vpx, vc);
        if (uw) c.text(x + colw - uw + S(6), rowy + rh / 2 + S(3), r.unit, S(18), P_->dim);
        if (++col >= cols) { col = 0; rowy += rh + rgap; }
    }
    c.text(mg, H_ - S(28), m.energy_link, S(18), P_->dim);
    if (!m.build.empty()) { const int bw = c.textWidth(m.build, S(18)); c.text(mg + cw - bw, H_ - S(28), m.build, S(18), P_->dim); }
}

static bool pluggedView(const Model& m) { return (m.energy_big_a_label == "Charging" || m.energy_big_a_label == "Charger") && m.energy_big_a != "Not plugged in" && m.energy_big_a != "No data"; }

// Page header: icon, title, state at the right, hairline, and the tab strip under it (only with tabs).
void Menu::energyHeader(Canvas& c, const Model& m, int hdr, int charging) {
    const int mx = G(48, 24), fc = fCap(), fb = fBody();
    const int ico = G(28, 24);
    const int tx = mx - 12 + 52 + 16;                                 // right of the X button
    drawIcon(c, ICON_ENERGY, {tx, (hdr - ico) / 2, ico, ico}, P_->dim);
    c.text(tx + ico + 8, hdr / 2, "Energy", fb, P_->text, true);
    const std::string st = charging < 0 ? (pluggedView(m) ? "Plugged in" : m.moving ? "Driving" : "Parked") : charging ? "Plugged in" : m.moving ? "Driving" : "Parked";
    const int tw = c.textWidth(st, fc);
    c.text(W_ - mx - tw, hdr / 2, st, fc, P_->dim);
    c.fillRoundRect({W_ - mx - tw - 18, hdr / 2 - 5, 10, 10}, 5, P_->ok);
    c.fillRoundRect({0, hdr - 1, W_, 1}, 0, P_->line);
}

void Menu::drawEnergyMain(Canvas& c, const Model& m) {
    const int mx = G(48, 24), cw = W_ - 2 * mx, hdr = G(84, 64), fc = fCap(), fl = fLabel(), fb = fBody(), fr = fRead();
    c.fillRoundRect({0, 0, W_, H_}, 0, P_->bg);
    const bool charging = pluggedView(m);   // UiController's plugged-in view (the unplugged Charging tab has the same label, with "Not plugged in" / "No data" as the value)
    // pull the hero / bar values out of the rows
    const Model::EnergyRow* batt = nullptr; const Model::EnergyRow* kwh = nullptr; const Model::EnergyRow* range = nullptr; const Model::EnergyRow* drawing = nullptr;
    const bool unplugged = !m.energy_tabs.empty() && m.energy_tab == 1 && !charging;   // the Charging tab with nothing plugged in: the battery, and why there is no charging
    std::vector<const Model::EnergyRow*> rows;
    for (const auto& r : m.energy_rows) {
        if (r.label == "Battery" && !batt) batt = &r;
        else if (r.label == "Energy remaining" && !kwh) kwh = &r;
        else if (r.label == "Range" && !range) range = &r;
        else if (r.label == "Drawing" && charging && !drawing) drawing = &r;   // shown as the Charging card's sub-line instead
        else rows.push_back(&r);
    }
    double soc = -1, target = -1;
    if (charging) {   // energy_big_b: "62%" or "62% to 90%"
        double v; if (parseNum(m.energy_big_b, v)) soc = v;
        const size_t to = m.energy_big_b.find(" to "); if (to != std::string::npos && parseNum(m.energy_big_b.substr(to + 4), v)) target = v;
    } else if (unplugged) { double v; if (parseNum(m.energy_big_b, v)) soc = v; }
    else if (batt && batt->level >= 0) { double v; if (parseNum(batt->value, v)) soc = v; }

    energyHeader(c, m, hdr, charging);
    const bool stripOn = (m.phone_media || m.radio_phase != 0) && !m.trip_detail;
    const int stripH = stripOn ? S(124) + S(14) : 0;     // the now-playing strip sits above the footer: the graph and the details list leave room for it
    // ---- hero line: "71 %  208 mi" + state at the right ----
    int y = energyTop(m) + 4;
    {
        const int base = y + (int)std::lround(fr * 0.805);              // baseline of a line-height:1 readout box
        int x = mx;
        auto part = [&](const std::string& num, const std::string& unit) {
            c.text(x, capB(base, fr), num, fr, P_->text); x += c.textWidth(num, fr) + 6;
            c.text(x, capB(base, fb), unit, fb, P_->dim); x += c.textWidth(unit, fb) + 28;
        };
        if (soc >= 0) part(std::to_string((int)std::lround(soc)), "%"); else part("\xe2\x80\x94", "%");
        if (range && range->level >= 0) part(range->value, range->unit.empty() ? "mi" : range->unit);
        std::string lab, val;
        double kw = 0; const bool haveKw = parseNum(m.energy_big_a, kw);
        if (charging) { if (haveKw) { lab = m.energy_big_a_label + ": "; val = m.energy_big_a; } }
        else if (haveKw && !m.energy_big_a.empty() && m.energy_big_a[0] == '+') { lab = "Regenerating: "; val = m.energy_big_a.substr(1); }
        else if (haveKw && kw > 0.05) { lab = "Using: "; val = m.energy_big_a; }
        if (!val.empty()) {
            const int vw = c.textWidth(val, fl, true), lw = c.textWidth(lab, fl);
            if (W_ - mx - vw - lw >= x) {                                // never over the readout
                c.text(W_ - mx - vw - lw, capB(base, fl), lab, fl, P_->dim);
                c.text(W_ - mx - vw, capB(base, fl), val, fl, P_->accT, true);
            }
        }
        y += fr + 14;
        c.fillRoundRect({mx, y, cw, 1}, 0, P_->line); y += 1;
    }
    // ---- battery bar ----
    {
        y += 20;
        const int cy = capY(y, fl);
        if (charging && target >= 0) {
            const std::string a = "Target charge: ", b = std::to_string((int)std::lround(target)) + "%";
            c.text(mx, cy, a, fl, P_->dim); c.text(mx + c.textWidth(a, fl), cy, b, fl, P_->text);
        } else c.text(mx, cy, charging ? "Battery" : "Battery", fl, P_->dim);
        if (kwh && kwh->level >= 0) {
            const std::string a = kwh->value + " " + kwh->unit, b = " remaining";
            const int bw = c.textWidth(b, fl), aw = c.textWidth(a, fl);
            c.text(W_ - mx - bw, cy, b, fl, P_->dim); c.text(W_ - mx - bw - aw, cy, a, fl, P_->text);
        }
        y += lh(fl) + 12;
        const Rect tr{mx, y, cw, 14};
        c.fillRoundRect(tr, 7, P_->track);
        const int fx = soc >= 0 ? (int)std::lround(cw * std::clamp(soc, 0.0, 100.0) / 100.0) : 0;
        if (charging && target > soc && soc >= 0) {
            const int tx = (int)std::lround(cw * std::clamp(target, 0.0, 100.0) / 100.0);
            c.fillRoundRect4({mx + fx - 7, y, tx - fx + 7, 14}, 0, 7, 7, 0, P_->tgt);
        }
        if (fx > 0) c.fillRoundRect({mx, y, std::max(14, fx), 14}, 7, P_->bat);
        if (charging && target >= 0) {
            const int kx = mx + (int)std::lround(cw * std::clamp(target, 0.0, 100.0) / 100.0);
            c.fillRoundRect({kx - 19, y + 7 - 19, 38, 38}, 19, P_->bg);      // 5 px ring in the page colour
            c.fillRoundRect({kx - 14, y + 7 - 14, 28, 28}, 14, P_->text);
        }
        y += 14;
    }
    // ---- two cards ----
    {
        y += 24;
        const int gap = G(12, 8), w = (cw - gap) / 2, pt = 16, px = 22, pb = 18;
        struct Card { std::string title, value, sub; bool accent, meter; bool plain = false; };
        Card a, b;
        if (charging) {
            a = {m.energy_big_a_label, m.energy_big_a, drawing && drawing->level >= 0 ? drawing->value : "", true, false};
            if (size_t k = a.sub.find(" @ "); k != std::string::npos) a.sub.replace(k, 3, " at ");
            b = {m.energy_big_b_label, m.energy_big_b, "", false, false};
        } else if (unplugged) {
            a = {m.energy_big_a_label, m.energy_big_a, "", false, false, true};
            b = {m.energy_big_b_label, m.energy_big_b, "", false, false};
        } else {
            a = {m.energy_big_a_label.empty() ? "Power" : m.energy_big_a_label, m.energy_big_a, "", true, true};
            double v; const bool numeric = parseNum(m.energy_big_b, v);
            b = {"Efficiency, last 30 s", numeric ? m.energy_big_b + " mi/kWh" : m.energy_big_b, numeric && v > 0.05 ? std::to_string((int)std::lround(1000.0 / v)) + " Wh/mi" : "", false, false};   // Wh/mi too: the figure a Tesla shows
        }
        auto body = [&](const Card& k) { return lh(fl) + 14 + fr + (k.meter ? 18 + 10 + 8 + lh(fc) : 0) + (k.sub.empty() ? 0 : 14 + lh(fl)); };
        const int ch = pt + std::max(body(a), body(b)) + pb;
        auto draw = [&](int x, const Card& k) {
            c.fillRoundRect({x, y, w, ch}, 8, P_->surf);
            int yy = y + pt;
            c.text(x + px, capY(yy, fl), k.title, fl, P_->dim); yy += lh(fl) + 14;
            const int base = yy + (int)std::lround(fr * 0.805);
            int xx = x + px;
            if (k.plain) { int px2 = fr; while (px2 > fb && c.textWidth(k.value, px2) > w - 2 * px) px2 -= 2; c.text(xx, capB(base, px2), k.value, px2, P_->dim); }   // a sentence, not a number with a unit
            else for (const auto& t : tokens(k.value)) {
                if (t.num) { c.text(xx, capB(base, fr), t.s, fr, k.accent ? P_->accT : P_->text); xx += c.textWidth(t.s, fr) + 8; }
                else { c.text(xx, capB(base, fb), t.s, fb, P_->dim); xx += c.textWidth(t.s, fb) + 14; }
            }
            yy += fr;
            if (k.meter) {   // regen (left) / use (right) around a centre tick; fill from the value to the centre. Full scale: 100 kW each way.
                yy += 18;
                const Rect mr{x + px, yy, w - 2 * px, 10}; const int mid = mr.x + mr.w / 2;
                c.fillRoundRect(mr, 5, P_->track);
                double kw = 0;
                if (parseNum(k.value, kw)) {
                    if (!k.value.empty() && k.value[0] == '+') kw = -kw;            // "+" = regen into the pack
                    const int len = (int)std::lround(std::min(1.0, std::fabs(kw) / 100.0) * mr.w / 2);
                    if (len > 0) c.fillRoundRect(kw < 0 ? Rect{mid - len, mr.y, len, 10} : Rect{mid, mr.y, len, 10}, 5, P_->acc);
                }
                c.fillRoundRect({mid - 1, mr.y - 5, 2, 20}, 0, P_->dim);
                yy += 10 + 8;
                c.text(mr.x, capY(yy, fc), "Regen", fc, P_->dim);
                c.text(mr.x + mr.w - c.textWidth("Use", fc), capY(yy, fc), "Use", fc, P_->dim);
                yy += lh(fc);
            }
            if (!k.sub.empty()) { yy += 14; c.text(x + px, capY(yy, fl), k.sub, fl, P_->dim); }
        };
        draw(mx, a); draw(mx + w + gap, b);
        y += ch;
    }
    // Energy tab graph: one bar per half mile (newest on the right) from a zero line, use above it and regen below it, the 15 mile average as a line, a scale on the
    // left and a legend; empty until the first half mile is driven (and absent without pack power: see trip/Consumption.h)
    if (!m.wh_bars.empty() && H_ - y - stripH > G(560, 430)) {
        y += 18;
        bool anyNeg = false; for (float b : m.wh_bars) if (b < 0) anyNeg = true;
        std::vector<std::pair<std::string, Color>> legend = {{"15 mi average", P_->warn}}; if (anyNeg) legend.push_back({"regen", P_->acc});   // right to left
        const Rect box{mx, y, cw, S(190)};
        c.fillRoundRect(box, S(18), P_->surf); c.strokeRoundRect(box, S(18), std::max(1, S(2)), P_->line);
        {   // no title (the page says what it is); a one-line legend, bars are Wh per mile, one per half mile
            int lx = box.x + box.w - S(20); const int ly = box.y + S(26);
            for (const auto& l : legend) { const int tw = c.textWidth(l.first, S(18)); c.text(lx - tw, ly, l.first, S(18), P_->dim);
                c.fillRoundRect({lx - tw - S(26), ly - S(7), S(18), S(14)}, S(3), l.second); lx -= tw + S(26) + S(24); }
        }
        float top = 200, neg = 0; for (float b : m.wh_bars) { top = std::max(top, b); neg = std::max(neg, -b); }
        top = std::ceil(top / 100) * 100;                                                                       // the scale steps in 100s so it does not jump every second
        neg = neg > 0 ? std::ceil(std::max(neg, 100.f) / 100) * 100 : 0;
        const int gut = S(64);                                                                                   // left gutter for the scale
        const int gy = S(44); const Rect g{box.x + S(20) + gut, box.y + gy, box.w - S(40) - gut, box.h - gy - S(18)};
        const double span = top + neg; const int y0 = g.y + (int)(g.h * top / span);                             // the zero line
        auto lab = [&](const std::string& t, int ly) { c.text(g.x - S(10) - c.textWidth(t, S(18)), ly, t, S(18), P_->dim); };
        const int top_ly = g.y + S(8), bot_ly = g.y + g.h - S(8);
        if (y0 - top_ly >= S(24)) lab(std::to_string((int)top), top_ly);                                          // a label that would sit on the zero label is left out
        lab("0", y0); if (neg > 0 && bot_ly - y0 >= S(24)) lab("-" + std::to_string((int)neg), bot_ly);
        const int n = (int)60, slot = g.w / n, bw = std::max(2, slot - std::max(1, S(2)));
        const int x0 = g.x + g.w - (int)m.wh_bars.size() * slot;
        for (size_t i = 0; i < m.wh_bars.size(); ++i) {
            const float b = m.wh_bars[i]; const int bh = (int)(std::min<float>(std::fabs(b), b < 0 ? (float)neg : top) / span * g.h);
            if (b < 0) c.fillRoundRect({x0 + (int)i * slot, y0, bw, std::max(1, bh)}, 0, P_->acc);              // regen: below the line
            else c.fillRoundRect({x0 + (int)i * slot, y0 - bh, bw, std::max(1, bh)}, 0, P_->text);
        }
        c.fillRoundRect({g.x, y0, g.w, std::max(1, S(1))}, 0, P_->dim);
        if (m.wh_avg > 0) { const int ly = y0 - (int)(std::min<double>(m.wh_avg, top) / span * g.h); c.fillRoundRect({g.x, ly, g.w, std::max(2, S(3))}, 0, P_->warn);
            const std::string t = std::to_string((int)(m.wh_avg + 0.5)); const int tw = c.textWidth(t, S(20)), tx = g.x + g.w - tw;
            const Rect lb{tx - S(8), ly - S(38), tw + S(16), S(28)};                                            // a box behind the number: it sits over the white bars
            c.fillRoundRect(lb, S(8), P_->surf); c.strokeRoundRect(lb, S(8), std::max(1, S(2)), P_->warn);
            c.text(tx, ly - S(24), t, S(20), P_->warn); }
        y += box.h + S(14);
    }
    // ---- details list: priority order, as many rows as fit above the footer rule ----
    {
        y += 22;
        c.text(mx, capY(y, fc), charging ? "Charging details" : "Battery and drive", fc, P_->dim);
        y += lh(fc);
        const int rh = G(52, 44), cols = cw >= 800 ? 2 : 1, gut = 32, colw = (cw - (cols - 1) * gut) / cols, limit = H_ - G(56, 48) - 4 - stripH;
        int fit = 0; for (int yy = y; yy + rh <= limit; yy += rh) ++fit;
        int n = std::min((int)rows.size(), fit * cols);
        if (cols == 2 && n % 2) --n;                                       // keep rows paired: drop an orphan in the left column
        for (int i = 0; i < n; ++i) {
            const auto& r = *rows[i];
            const int x = mx + (i % cols) * (colw + gut), top = y + (i / cols) * rh;
            c.fillRoundRect({x, top + rh - 1, colw, 1}, 0, P_->line);
            const int cy = top + rh / 2, base = cy + (int)std::lround(fb * 0.36);
            c.text(x, cy, r.label, fl, P_->dim);
            const bool stale = r.level < 0;
            std::string v = stale ? std::string("\xe2\x80\x94") : r.value;
            for (size_t k; (k = v.find(" @ ")) != std::string::npos;) v.replace(k, 3, " at ");   // "25.6 A @ 365 V" reads as "25.6 A at 365 V"
            const Color vc = stale ? P_->dim : r.level == 1 ? P_->accT : r.level == 2 ? P_->warn : P_->text;
            const int uw = stale || r.unit.empty() ? 0 : c.textWidth(r.unit, fl) + 5, vw = c.textWidth(v, fb);
            c.text(x + colw - uw - vw, capB(base, fb), v, fb, vc);
            if (uw) c.text(x + colw - uw + 5, capB(base, fl), r.unit, fl, P_->dim);
        }
    }
    if (stripOn) {   // what plays (the phone or a station), with its transport (the buttons come from build()): the slim pane's layout in a strip
        const Rect b = mediaStripRect();
        drawRadioPane(c, m, b, S(18), 0);
        c.strokeRoundRect(b, S(18), std::max(1, S(2)), P_->line);
    }
    drawFooter(c, {m.energy_link, ""}, m.build);
}

// Compact Energy panel for the window / split pane: the two big readouts side by side, then as many rows as fit. Everything is sized from the pane (a small
// window shows just the two readouts); text is shrunk until it fits its cell, so nothing runs outside the rectangle.
// Event toast: one line in a rounded chip, top centre (bottom centre on the Energy page, whose tabs are at the top). Warnings get a warm border and a "!",
// faults the red scheme. It is not a widget: touches go through to whatever is underneath, and it never wakes the pill.
// The nearest gate / garage opener: its name, state and distance; the button (see build()) opens or closes it.
// The camera inset's surroundings: an opaque band round the picture (so Android Auto never shows through), the picture's own area left clear for the video layer under the overlay
// (or a dark tile with "No camera" while there is no picture). `flat`: 1 = square the zone's bottom corners, 2 = square its top corners (as fillPaneBg).
void Menu::drawCameraZone(Canvas& c, const Model& m, int radius, int flat) {
    const Layout& L = m.layout; const Rect z = L.cam_zone, p = L.cam_inset;
    Color bg = P_->surf; bg.a = 255;
    fillPaneBg(c, z, radius, flat, bg);                                                                       // the whole zone at once: its bottom corners follow the window's, nothing spills into the panel above
    if (p.empty()) return;
    if (!(L.camera.live || m.camera)) { c.fillRoundRect(p, 0, Color{12, 14, 18, 255}); const int px = std::clamp(p.h / 8, S(12), S(20)); c.textCentered(p, "No camera", px, P_->dim); }
    else c.clearRect(p);                                                                                      // the hole the live camera shows through
    c.fillRoundCorners(p, std::clamp(p.h / 12, S(8), S(14)), nullptr, Rect{0, 0, 0, 0}, bg);                // rounded corners on the picture (the live video is square: the zone's colour covers its corners)
}

void Menu::drawDoorStrip(Canvas& c, const Model& m, const Rect& r, int radius) {
    Color bg = P_->surf; bg.a = 255; fillPaneBg(c, r, radius, 2, bg);
    if (!m.door_have) return;                                                      // nothing reported: an empty strip (the window keeps its size)
    const int pad = std::max(S(6), r.h / 16), tpx = std::clamp(r.h * 34 / 100, S(14), S(22));
    std::string name = m.door_label; if (name.empty()) { name = m.door_name; std::replace(name.begin(), name.end(), '_', ' '); }
    std::string st = m.door_state == "unknown" || m.door_state.empty() ? "unknown" : m.door_state == "working" ? "working" : m.door_state;
    if (m.door_ft > 0) st += "  " + std::to_string(m.door_ft) + " ft";
    const int room = r.w - 2 * pad - std::min(r.w * 40 / 100, S(150)) - S(10);
    const bool moving = m.door_state == "opening" || m.door_state == "closing" || m.door_state == "working";
    c.text(r.x + pad + S(4), r.y + r.h * 36 / 100, clipText(c, name, tpx, room), tpx, P_->text);
    const int spx = std::max(S(12), tpx * 70 / 100);
    c.text(r.x + pad + S(4), r.y + r.h * 74 / 100, clipText(c, st, spx, room), spx, moving ? P_->warn : m.door_state == "open" ? P_->acc : P_->dim);
}

void Menu::drawDoorWidget(Canvas& c, const Model& m, const Rect& r) {
    const int pad = std::max(S(8), r.h / 16), tpx = std::clamp(r.h * 17 / 100, S(16), S(24)), spx = std::clamp(r.h * 13 / 100, S(13), S(18));
    c.fillRoundRect({r.x + pad / 2, r.y + pad / 2, r.w - pad, r.h - pad}, S(10), Color{255, 255, 255, 22});
    std::string name = m.door_label; if (name.empty()) { name = m.door_name; std::replace(name.begin(), name.end(), '_', ' '); }
    int npx = tpx; while (npx > S(14) && c.textWidth(name, npx) > r.w - 2 * pad - S(8)) npx -= S(2);        // a long name shrinks to fit before it is cut
    c.text(r.x + pad + S(4), r.y + pad + tpx / 2 + S(2), clipText(c, name, npx, r.w - 2 * pad - S(8)), npx, P_->text);
    const bool moving = m.door_state == "opening" || m.door_state == "closing" || m.door_state == "working";
    std::string st = m.door_state == "unknown" || m.door_state.empty() ? "state unknown" : m.door_state == "working" ? "working" : m.door_state;
    if (m.door_ft > 0) st += "  " + std::to_string(m.door_ft) + " ft";
    c.text(r.x + pad + S(4), r.y + pad + tpx + S(10) + spx / 2, clipText(c, st, spx, r.w - 2 * pad - S(8)), spx, moving ? P_->warn : m.door_state == "open" ? P_->acc : P_->dim);
}

Rect Menu::doorCard() const {
    const int w = std::min(S(640), W_ - S(48)), h = S(88);
    return {(W_ - w) / 2, kBarTop + barHeight() + 12, w, h};   // top centre, just under the control bar
}
Rect Menu::doorCancelBtn() const {
    const Rect k = doorCard(); const int bw = S(190);
    return {k.x + k.w - bw - S(10), k.y + S(10), bw, k.h - S(20)};
}
void Menu::drawDoorPrompt(Canvas& c, const Model& m) {
    if (!m.door_on || m.door_text.empty()) return;
    const Rect k = doorCard(), b = doorCancelBtn();
    c.fillRoundRect(k, S(24), P_->barBg); c.strokeRoundRect(k, S(24), std::max(1, S(3)), P_->warn);
    const int px = S(26);
    c.text(k.x + S(24), k.y + k.h / 2, clipText(c, m.door_text, px, b.x - k.x - S(40)), px, P_->text);
    for (const auto& w : widgets_) if (w.id == ID_DOOR_CANCEL) drawWidget(c, w);   // after the card: it is drawn over everything else
}

void Menu::drawToast(Canvas& c, const Model& m) {
    if (!m.toast_on || m.toast_text.empty()) return;
    const int th = S(56), pad = S(22), isz = m.toast_icon ? S(28) : 0, gap = isz ? S(12) : 0;
    const int avail = W_ - S(48);
    std::string txt = m.toast_text;
    int px = S(26); while (px > S(16) && c.textWidth(txt, px) + 2 * pad + isz + gap > avail) px -= S(2);
    if (c.textWidth(txt, px) + 2 * pad + isz + gap > avail) {                         // still too long at the smallest size: cut it and add an ellipsis (never run into the strip)
        const int room = avail - 2 * pad - isz - gap;
        while (txt.size() > 1 && c.textWidth(txt + "...", px) > room) { txt.pop_back(); while (txt.size() > 1 && ((unsigned char)txt.back() & 0xC0) == 0x80) txt.pop_back(); }
        txt += "...";
    }
    const int tw = std::min(avail, c.textWidth(txt, px) + 2 * pad + isz + gap), x = (W_ - tw) / 2;
    const int y = m.mode == Mode::Energy ? H_ - S(130) - th : barOpen(m) ? kBarTop + barHeight() + 12 : S(28);     // under the control bar when it is up
    const Rect r{x, y, tw, th};
    const bool fault = m.toast_level >= 2, warn = m.toast_level == 1;
    c.fillRoundRect(r, th / 2, fault ? P_->dangerBg : P_->barBg);
    c.strokeRoundRect(r, th / 2, std::max(1, S(warn || fault ? 3 : 2)), fault ? P_->dangerFg : warn ? P_->warn : P_->line2);
    const Color fg = fault ? P_->dangerFg : P_->text;
    if (isz) {
        const Rect ir{x + pad, y + (th - isz) / 2, isz, isz};
        if (m.toast_icon == 3) { c.fillRoundRect(ir, isz / 2, fault ? P_->dangerFg : P_->warn); c.textCentered(ir, "!", S(22), Color{255, 255, 255, 255}); }
        else drawIcon(c, m.toast_icon == 2 ? ICON_PRECOND : ICON_ENERGY, ir, P_->acc, 1.0);
    }
    c.text(x + pad + isz + gap, y + th / 2, txt, px, fg);
}

// The pane's opaque background. `flat` squares the corners on the inner edge of a stacked pane (1 = bottom, 2 = top): only the outside of the pair is rounded.
static void fillPaneBg(Canvas& c, const Rect& r, int radius, int flat, Color bg) {
    c.fillRoundRect(r, radius, bg);
    if ((flat & 1) && radius > 0) c.fillRoundRect({r.x, r.y + r.h - radius, r.w, radius}, 0, bg);      // square bottom corners
    if ((flat & 2) && radius > 0) c.fillRoundRect({r.x, r.y, r.w, radius}, 0, bg);                         // square top corners
}

void Menu::drawEnergyPane(Canvas& c, const Model& m, const Rect& r, int radius, int flat, bool four) {
    Color bg = P_->surf; bg.a = 255;                              // opaque: live Android Auto must not show through the numbers
    fillPaneBg(c, r, radius, flat, bg);
    if (r.h < S(220)) {   // the slim bar: a grid of label-over-value cells (two rows when there is room), as many as fit; the numbers are small but the whole picture is there
        struct Cell { std::string label, value, unit; Color col; };
        std::vector<Cell> cs = {{m.energy_big_a_label, m.energy_big_a, "", P_->text}, {m.energy_big_b_label, m.energy_big_b, "", m.energy_big_b == "regen" ? P_->acc : P_->text}};
        for (const auto& row : m.energy_rows)
            cs.push_back({row.label, row.level < 0 ? std::string("\xe2\x80\x94") : row.value, row.level < 0 ? std::string() : row.unit,
                          row.level < 0 ? P_->off : row.level == 1 ? P_->acc : row.level == 2 ? P_->warn : row.level == 3 ? P_->dim : P_->text});
        const int pad = S(10), gy = S(6), nr = r.h >= S(120) ? 2 : 1, ch = (r.h - 2 * pad - (nr - 1) * gy) / nr;
        auto bySlot = [&](int slot) { for (const auto& row : m.energy_rows) if (row.slot == slot) return std::find_if(cs.begin(), cs.end(), [&](const Cell& x) { return x.label == row.label; }); return cs.end(); };
        const bool haveSlots = bySlot(1) != cs.end() && bySlot(2) != cs.end() && bySlot(3) != cs.end() && bySlot(4) != cs.end();
        if (four && haveSlots) {                       // the combined pane's single line: power, the 30 s figure, the 15 mi average, the range at it
            std::vector<Cell> o = {cs[0], cs[1], *bySlot(2), *bySlot(4)}; cs = o;
            if ((r.w - 2 * pad) / 4 < S(200)) { cs[2].label = "Avg 15 mi"; cs[3].label = "Range @ 15 mi"; }      // narrow cells: short labels
        }
        const bool grid3 = !four && nr == 2 && haveSlots && (r.w - 2 * pad) / S(105) >= 3;
        if (grid3) {                                    // two rows of three: power, 30 s, range on top; the averages of 5, 15 and 30 mi along the bottom (also in the small window)
            std::vector<Cell> o = {cs[0], cs[1], *bySlot(4), *bySlot(1), *bySlot(2), *bySlot(3)}; cs = o;
            if ((r.w - 2 * pad) / 3 < S(150)) {         // narrow cells: short labels
                const char* sh[6] = {nullptr, nullptr, "Range @ 15 mi", "Avg 5 mi", "Avg 15 mi", "Avg 30 mi"};
                for (int k = 2; k < 6; ++k) cs[k].label = sh[k];
            }
        }
        const int minw = four ? S(150) : grid3 ? S(105) : S(170);
        const int cols = std::max(1, std::min((r.w - 2 * pad) / minw, ((int)cs.size() + nr - 1) / nr)), cw = (r.w - 2 * pad) / cols;
        const int lpx = std::min(std::clamp(ch * 30 / 100, S(12), S(18)), cw < S(150) ? S(13) : S(18)), maxv = std::clamp(ch * 50 / 100, S(18), S(34));
        for (int i = 0; i < (int)cs.size() && i < cols * nr; ++i) {
            const int x = r.x + pad + (i % cols) * cw, y = r.y + pad + (i / cols) * (ch + gy);
            c.text(x + S(4), y + ch * 28 / 100, clipText(c, cs[i].label, lpx, cw - S(10)), lpx, P_->dim);
            const int upx = std::max(S(12), lpx), uw = cs[i].unit.empty() ? 0 : c.textWidth(cs[i].unit, upx) + S(4);
            int px = maxv; while (px > S(14) && c.textWidth(cs[i].value, px) + uw > cw - S(12)) px -= S(2);
            c.text(x + S(4), y + ch * 72 / 100, cs[i].value, px, cs[i].col);
            if (uw) c.text(x + S(4) + c.textWidth(cs[i].value, px) + S(4), y + ch * 78 / 100, cs[i].unit, upx, P_->dim);
        }
        return;
    }
    const int pad = std::max(S(8), r.h / 22), iw = r.w - 2 * pad, gap = pad;
    const int tileh = r.h >= S(260) ? std::min(r.h * 2 / 5, S(150)) : r.h - 2 * pad;     // tall pane: tiles on top, rows below; small pane: the tiles fill it
    const int tw = (iw - gap) / 2;
    const int lpx = std::clamp(tileh / 7, S(11), S(22)), maxbig = std::clamp(tileh * 55 / 100, S(18), S(84));
    auto tile = [&](int x, const std::string& big, const std::string& label, bool accent) {
        c.text(x + pad / 2, r.y + pad + lpx / 2 + S(2), label, lpx, P_->dim);
        int px = maxbig; while (px > S(14) && c.textWidth(big, px) > tw - pad) px -= S(2);
        c.text(x + pad / 2, r.y + pad + tileh * 62 / 100, big, px, accent ? P_->acc : P_->text);
    };
    tile(r.x + pad, m.energy_big_a, m.energy_big_a_label, false);
    tile(r.x + pad + tw + gap, m.energy_big_b, m.energy_big_b_label, m.energy_big_b == "regen");
    if (r.h < S(260)) return;
    const int rh = S(36), rpx = S(20), vpx = S(22);
    int y = r.y + pad + tileh + pad;
    for (const auto& row : m.energy_rows) {
        if (y + rh > r.y + r.h - pad) break;                                // what does not fit is simply not shown
        c.fillRoundRect({r.x + pad, y + rh - std::max(1, S(1)), iw, std::max(1, S(1))}, 0, P_->line);
        c.text(r.x + pad, y + rh / 2, row.label, rpx, P_->dim);
        const Color vc = row.level < 0 ? P_->off : row.level == 1 ? P_->acc : row.level == 2 ? P_->warn : row.level == 3 ? P_->dim : P_->text;
        const std::string v = row.level < 0 ? std::string("\xe2\x80\x94") : row.value;
        const int uw = row.unit.empty() || row.level < 0 ? 0 : c.textWidth(row.unit, S(16)) + S(5), vw = c.textWidth(v, vpx);
        c.text(r.x + r.w - pad - uw - vw, y + rh / 2, v, vpx, vc);
        if (uw) c.text(r.x + r.w - pad - uw + S(5), y + rh / 2 + S(2), row.unit, S(16), P_->dim);
        y += rh + S(2);
    }
}

// The Radio pane (compact, opaque like the Energy pane): a status line, the station, what the stream says is playing, and (drawn as widgets by build()) the controls
// along the bottom. Top-right stays clear of text: the window buttons (Max / Close / PiP) appear there for a few seconds after a touch.
// The slim bar gives the text 45% of its width: the controls get the rest, two buttons (List, Play / Stop) of 64 to 100 px.
// The four transport buttons, in the same places for the radio and the phone. The phone: its own keys. The radio: previous / next station, Stop <-> Play (a live stream
// has no pause: it stops, and Play starts the last station again). Switch goes to the other source and shows its icon.
void Menu::addTransport(const Model& m, const Rect b[4], bool prev_next) {
    const bool ph = m.phone_media, on = m.radio_phase != 0, any = m.radio_has_station || !m.radio_rows.empty();
    auto add = [&](int id, const Rect& r, bool en, int icon) { widgets_.push_back({id, r, "", 0, false, en, icon, ST_BUTTON}); };
    if (prev_next) add(ID_MEDIA_PREV, b[0], ph || on, ICON_PREV);
    add(ID_MEDIA_PLAY, b[1], ph || on || any, (ph ? m.pm_state == 2 : on) ? ICON_PAUSE : ICON_PLAY);
    if (prev_next) add(ID_MEDIA_NEXT, b[2], ph || on, ICON_NEXT);
    add(ID_MEDIA_SWITCH, b[3], ph ? any : m.media_available, ph ? ICON_RADIO : ICON_PHONE);
}

Rect Menu::mediaStripRect() const {   // above the footer of the Energy page
    const int mx = G(48, 24);
    return {mx, H_ - G(56, 48) - 4 - S(124), W_ - 2 * mx, S(124)};
}

// The buttons of the window / slim-bar layout: all four where the row is wide enough for finger-sized buttons, else just Play / Pause and Switch; never wider than 80. True = four.
bool Menu::winButtons(const Rect& cr, Rect b[4]) const {
    const RadioWin g = radioWinGeom(cr); const int gap = S(8), four = g.btns.w >= 4 * S(60) + 3 * gap, n = four ? 4 : 2, bw = std::min(S(80), (g.btns.w - (n - 1) * gap) / n);
    for (int i = 0; i < 4; ++i) b[i] = {g.btns.x + (four ? i : i == 3 ? 1 : 0) * (bw + gap), g.btns.y, bw, g.btns.h};
    return four;
}

int Menu::radioBtnH(int paneH) const {
    return std::clamp((int)(paneH * 0.26), S(44), S(72));
}

// The station's logo on a light tile, or - without one - a plain tile in `blank` with a radio icon, so a name never moves.
void Menu::drawStationTile(Canvas& c, const std::string& key, const Rect& t, int pad, Color blank) {
    if (drawLogoTile(c, key, t, pad, S(8))) return;
    c.fillRoundRect(t, S(8), blank);
    drawIcon(c, ICON_RADIO, {t.x + t.w / 4, t.y + t.h / 8, t.w / 2, t.h * 3 / 4}, P_->dim, 1.0);
}

// The phone player's cover, scaled to the tile (kept between frames: the scaling is not free), or a play triangle on a plain tile.
void Menu::drawCover(Canvas& c, const Model& m, const Rect& t, int pad) {
    c.fillRoundRect(t, S(8), P_->surf);
    if (!m.pm_art || m.pm_art->w <= 0) { drawIcon(c, ICON_PLAY, {t.x + t.w / 4, t.y + t.h / 4, t.w / 2, t.h / 2}, P_->dim, 1.0); return; }
    const int mw = t.w - 2 * pad, mh = t.h - 2 * pad;
    if (cover_src_ != m.pm_art.get() || cover_w_ != mw || cover_h_ != mh) { cover_ = scaleFit(*m.pm_art, mw, mh); cover_src_ = m.pm_art.get(); cover_w_ = mw; cover_h_ = mh; }
    if (cover_.w > 0) c.drawImage(cover_.rgba.data(), cover_.w, cover_.h, t.x + (t.w - cover_.w) / 2, t.y + (t.h - cover_.h) / 2);
}

void Menu::drawRadioTile(Canvas& c, const Model& m, const Rect& t) {
    if (m.phone_media) drawCover(c, m, t, std::max(S(3), t.h / 10)); else
    drawStationTile(c, m.radio_name.empty() ? std::string() : stationArtName(m.radio_name), t, std::max(S(3), t.h / 10), P_->surf);
    const char* sts = m.phone_media ? (m.pm_state == 2 ? "PHONE" : "PAUSED") : m.radio_phase == 1 ? "CONNECTING" : m.radio_phase == 2 ? "LIVE" : m.radio_phase == 3 ? "NO SIGNAL" : m.radio_paused ? "PAUSED" : "STOPPED";
    int px = std::clamp(t.h * 20 / 100, S(11), S(18)); Canvas tmp(1, 1);
    while (px > S(9) && tmp.textWidth(sts, px) > t.w - S(12)) px -= 1;                                // shrink to fit the tile
    const int bh = px + S(8), by = t.y + t.h - bh - S(3);
    c.fillRoundRect({t.x + S(3), by, t.w - S(6), bh}, bh / 2, Color{0, 0, 0, 190});
    c.textCentered({t.x + S(3), by, t.w - S(6), bh}, sts, px, m.phone_media ? (m.pm_state == 2 ? P_->acc : P_->text) : m.radio_phase == 3 ? P_->warn : m.radio_phase == 2 ? P_->acc : P_->text);
}

// The window's layout: logo tile at the left, the name and title above the two buttons (Play / Pause, Switch) in the column beside it. The edge strip would eat a tap, so the
// buttons stay left of it where the window is under it.
Menu::RadioWin Menu::radioWinGeom(const Rect& r, bool group) const {
    const int pad = std::max(S(6), r.h / 16), bh = std::max(S(28), std::min(std::clamp(r.h * 30 / 100, S(28), S(44)), r.h / 6)), tsz = r.h - 2 * pad;
    const int tw = std::min(tsz * 3 / 2, r.w * 36 / 100), cx = r.x + pad + tw + pad;
    RadioWin g; g.tile = {r.x + pad, r.y + pad, tw, tsz}; g.btns = {cx, r.y + r.h - pad - bh, r.x + r.w - pad - cx, bh};
    g.text = {cx, r.y + pad, g.btns.w - (group ? 2 * kBarTile + 8 + 10 : 0), g.btns.y - S(4) - (r.y + pad)};   // the floating window leaves its top right to Max / Close; the Split panes have no such buttons: the text runs on to the pane's edge
    return g;
}

void Menu::drawRadioPane(Canvas& c, const Model& m0, const Rect& r, int radius, int flat) {
    Model alt; const Model* mp = &m0;
    if (m0.phone_media) {                                                      // the phone is the source: the same layouts, with its track and artist where the station and its title go
        alt = m0; alt.radio_name = m0.pm_song; alt.radio_phase = 0; alt.radio_msg.clear();
        alt.radio_title = m0.pm_artist.empty() ? m0.pm_album : m0.pm_album.empty() ? m0.pm_artist : m0.pm_artist + "  -  " + m0.pm_album; mp = &alt;
    }
    const Model& m = *mp;
    Color bg = P_->surf; bg.a = 255;
    fillPaneBg(c, r, radius, flat, bg);
    if (m.mode == Mode::Pip || combo(m) || radioIsBar(r)) {   // the floating window, the combined Split pane and the slim bar: logo tile at the left; name and title above the buttons (see build()) in the column beside it
        RadioWin g = radioWinGeom(r, m.mode == Mode::Pip);
        const bool wide = combo(m) && !m.door_have && m.layout.cam_zone.empty();       // (the combined pane without a door or a camera: the radio runs the full width)
        if (wide) {                                    // no door shown: the logo and the buttons stay where they are, the text runs on to the right edge of the pane
            const Rect full = m.layout.camera.rect; g.text.w = std::max(g.text.w, full.x + full.w - S(12) - g.text.x);
        }
        if (const int vw = vizWidth(m, wide ? m.layout.camera.rect.w : r.w)) {
            const int rx = wide ? m.layout.camera.rect.x + m.layout.camera.rect.w - S(12) : r.x + r.w - S(8);
            const Rect vr{rx - vw, g.text.y + g.text.h * 10 / 100, vw, g.text.h * 80 / 100}; drawViz(c, vr, m); g.text.w = std::min(g.text.w, vr.x - S(14) - g.text.x);
        }
        drawRadioTile(c, m, g.tile);
        const std::string name = m.radio_name.empty() ? (m.radio_available && m.radio_rows.empty() ? "No stations" : "No station selected") : m.radio_name;
        const int npx = std::clamp(g.text.h * 50 / 100, S(18), S(26)), tpx = std::clamp(g.text.h * 32 / 100, S(13), S(18));
        int n2 = npx; while (n2 > S(15) && c.textWidth(name, n2) > g.text.w) n2 -= S(2);
        const int tp = std::min(tpx, n2);                                              // the title is never bigger than the name
        c.text(g.text.x, g.text.y + n2 / 2 + S(2), clipText(c, name, n2, g.text.w), n2, P_->text);
        const std::string line2 = !m.radio_title.empty() ? m.radio_title : m.radio_phase == 3 || m.radio_name.empty() ? (m.radio_msg.empty() && m.radio_name.empty() ? "Tap the logo to choose a station" : m.radio_msg) : "";
        if (!line2.empty()) c.text(g.text.x, g.text.y + n2 + S(6) + tp / 2, clipText(c, line2, tp, g.text.w), tp, m.radio_title.empty() ? P_->warn : P_->dim);
        return;
    }
    const int pad = std::max(S(8), r.h / 22), bh = radioBtnH(r.h);
    const int avail = std::max(S(40), r.h - bh - 3 * pad);
    const int lh = std::clamp(avail * 55 / 100, S(36), S(96)), lw = std::min(lh * 3 / 2, (r.w - 2 * pad) / 3);   // the station tile (logo + status) left of the name and the title
    drawRadioTile(c, m, {r.x + pad, r.y + pad, lw, lh});
    const int vw = vizWidth(m, r.w), tx = r.x + pad + lw + pad, fullw = r.w - pad - (tx - r.x) - (vw ? vw + S(14) : 0);
    if (vw) drawViz(c, {r.x + r.w - pad - vw, r.y + pad, vw, lh}, m);                                     // the text block's left edge and width
    const bool win = m.mode == Mode::Pip;                                            // the floating window keeps its larger text; the split pane uses about the station buttons' size (19) so a long name shows more
    const int npx = win ? std::clamp(avail * 38 / 100, S(22), S(46)) : std::clamp(avail * 38 / 100, S(20), S(24));
    const std::string name = m.radio_name.empty() ? (m.radio_available && m.radio_rows.empty() ? "No stations" : "No station selected") : m.radio_name;
    int npx2 = npx; while (npx2 > S(15) && c.textWidth(name, npx2) > fullw) npx2 -= S(2);                    // shrink to fit before clipping (a small window)
    c.text(tx, r.y + pad + npx2 / 2, clipText(c, name, npx2, fullw), npx2, P_->text);
    int y = r.y + pad + npx + S(6) + S(11);
    const std::string line2 = !m.radio_title.empty() ? m.radio_title : m.radio_phase == 3 || m.radio_name.empty() ? (m.radio_msg.empty() && m.radio_name.empty() ? "Tap the logo to choose a station, or Play for the first one" : m.radio_msg) : "";
    int lpx = win ? S(20) : S(18); while (lpx > S(12) && c.textWidth(line2, lpx) > fullw) lpx -= S(2);
    if (!line2.empty() && y + S(11) < r.y + r.h - bh - pad) c.text(tx, y, clipText(c, line2, lpx, fullw), lpx, m.radio_title.empty() ? P_->warn : P_->dim);
}

void Menu::drawPlaceholders(Canvas& c, const Model& m) {
    const Layout& L = m.layout;
    auto paint = [&](const Pane& p, Art a, int radius) {
        if (!p.visible || p.live || p.rect.empty()) return;
        const std::vector<uint8_t>& px = placeholderCover(a, p.rect.w, p.rect.h, radius);
        c.drawImage(px.data(), p.rect.w, p.rect.h, p.rect.x, p.rect.y);
    };
    if (m.split_dragging) return;   // divider drag: nothing is painted for the panes (both video layers are hidden, the plain base shows through); the overlay carries only the
                                    // divider band, so the per-step layer convert and the per-frame blend stay tiny. Art/icons here cost a full-window layer per step (measured: still laggy).
    if (!L.main_area.empty()) {         // the camera on the main picture: black round it (the phone / visualiser underneath must not show), a hole where the live picture is, else the camera art (the window's panels are drawn over all this)
        c.fillRoundRect(L.main_area, 0, Color{0, 0, 0, 255});
        if (L.main_cam_live) c.clearRect(L.main_cam); else paint(Pane{true, L.main_area, false}, Art::Camera, 0);
    }
    // Z-order is phone (bottom) < camera (top). The overlay sits above BOTH video layers, so: phone art first, then a hole where a LIVE camera window
    // is (it must not be covered by the phone art), then the camera art. A live phone needs no hole: nothing is painted for it, and the camera art above stays.
    if (!m.base_art) {                                  // base_art: the splash is video underneath, so there is no art to paint and no hole to keep in step with the PiP
        paint(L.phone, Art::AndroidAuto, 0);
        if (L.camera.live && L.camera.visible) c.clearRect(L.camera.rect);
    }
    if (m.pip_corners && !m.pip_dragging && m.mode == Mode::Pip && L.camera.live && L.camera.visible && L.camera_radius > 1 && !L.camera.rect.empty()) {
        // Over the splash (base layer, phone not live) the corners show the splash itself; over a live phone picture we do not know the pixels underneath, so a dark fill is used.
        const bool splash = m.base_art && L.phone.visible && !L.phone.live && !L.phone.rect.empty();
        const std::vector<uint8_t>* art = splash ? &placeholderCover(Art::AndroidAuto, L.phone.rect.w, L.phone.rect.h, 0) : nullptr;
        if (splash || !m.corner_restore || !L.phone.live)     // over a live phone the video path puts the phone's own pixels back (corner_restore); otherwise paint the cover
            c.fillRoundCorners(L.camera.rect, L.camera_radius, art ? art->data() : nullptr, splash ? L.phone.rect : Rect{0, 0, 0, 0}, Color{12, 14, 18, 255});
    }
    if ((m.pane_energy || m.pane_radio) && (m.mode == Mode::Pip || m.mode == Mode::Split) && L.camera.visible && !L.camera.rect.empty()) {      // (the full-screen camera is the camera, whatever panels Window / Split carry)
        const PaneRects pr = stackPanes(bodyOf(L, m.door_strip && m.mode == Mode::Pip), m.pane_energy, m.pane_radio); const int rad = m.mode == Mode::Pip ? L.camera_radius : 0, both = m.pane_energy && m.pane_radio;
        const bool zone = !L.cam_zone.empty();
        if (combo(m)) {                                                           // Split with both: energy on one line, radio lower left, the nearest door (or the camera) lower right
            const ComboRects cb = comboRects(L.camera.rect);
            drawEnergyPane(c, m, cb.energy, 0, 1, true);
            Color bg = P_->surf; bg.a = 255; c.fillRoundRect({L.camera.rect.x, cb.energy.y + cb.energy.h, cb.radio.w, L.camera.rect.h - cb.energy.h}, 0, bg);
            if (m.door_have || !zone) c.fillRoundRect(cb.door, 0, bg);                // (before the radio pane: with no door, its visualiser bars sit in this area)
            drawRadioPane(c, m, cb.radio, 0, 2);
            if (m.door_have || !zone) { if (m.door_have) drawDoorWidget(c, m, cb.door); }
            else drawCameraZone(c, m, 0, 1);
        } else {
            const bool strip = m.door_strip && m.mode == Mode::Pip;                // the door strip below: the panels end square
            if (m.pane_energy) drawEnergyPane(c, m, pr.energy, rad, (both ? 1 : 0) | ((strip || zone) && !both ? 1 : 0));
            if (m.pane_radio) drawRadioPane(c, m, pr.radio, rad, (both ? 2 : 0) | ((strip || zone) ? 1 : 0));
            if (zone) drawCameraZone(c, m, rad, strip ? 3 : 2);
            if (strip) drawDoorStrip(c, m, windowStrip(L.camera.rect), rad);
        }
    }
    else if (!(L.camera.live && L.camera.visible)) paint(L.camera, Art::Camera, m.mode == Mode::Pip ? L.camera_radius : 0);   // same corner radius as the live picture
}

void Menu::render(Canvas& c, const Model& m, int64_t now) {
    now_ = now;
    P_ = m.light ? &kLight : &kDark;
    c.clear();
    build(m, now);
    const Color white{255, 255, 255, 255};

    if (screen_ == Screen::Hidden || screen_ == Screen::Home || radioArea(m)) {
        if (m.mode == Mode::Energy) drawEnergyPage(c, m);                // opaque data page under the bar
        else drawPlaceholders(c, m);
        if (radioArea(m)) {              // the station list over the main picture's area
            const Rect a = m.radio_area; Canvas sc(a.w, a.h);
            rsub_->pressed_ = pressed_; rsub_->render(sc, m, now);
            c.drawImage(sc.data(), a.w, a.h, a.x, a.y);
        }
        const Layout& L = m.layout;
        for (const auto& w : widgets_) if (w.style == ST_PANE || w.style == ST_CHIP || w.id == ID_SPLIT_HANDLE || w.id == ID_PANE_MIN) drawWidget(c, w);
        for (const auto& w : widgets_) if (w.id >= ID_TRIP_PREV && w.id <= ID_TRIP_BACK) drawWidget(c, w);                      // Trips tab paging / back
        for (const auto& w : widgets_) if ((w.id >= ID_MEDIA_PREV && w.id <= ID_MEDIA_SWITCH) || w.id == ID_DOOR_TOGGLE || w.id == ID_DOOR_SKIP) drawWidget(c, w);                    // Radio pane controls (Prev / Play / Next / Fav)
        for (const auto& w : widgets_) if (w.id >= ID_ETAB0 && w.id < ID_ETAB0 + 5) {            // Energy page tabs (+ a dot on the one that has news)
            drawWidget(c, w);
            if (w.id - ID_ETAB0 == m.energy_dot_tab && w.id - ID_ETAB0 != m.energy_tab) c.fillRoundRect({w.r.x + w.r.w - S(26), w.r.y + S(12), S(14), S(14)}, S(7), P_->acc);
        }
        if (m.split_dragging && m.split_edge != 0 && !L.split_handle.empty()) {        // edge zone hint while dragging: inside the divider band, left of the grip
            const std::string hint = m.split_edge < 0 ? (m.pane_energy ? "Full Energy" : m.pane_radio ? "Full radio" : "Full camera") : "Full Android Auto";                    // short: it must fit left of the grip inside the band
            const int fl = fLabel();
            const Rect b = L.split_handle; const int hh = std::min(b.h, S(40)), hw = c.textWidth(hint, fl) + S(32), hx = std::max(b.x + S(16), (W_ - S(96)) / 2 - S(28) - hw), hy = b.y + (b.h - hh) / 2;
            c.fillRoundRect({hx, hy, hw, hh}, hh / 2, P_->acc); c.textCentered({hx, hy, hw, hh}, hint, fl, white);
        }
        const bool barUp = !bar_.empty();
        if (now - m.mode_changed_ms < kAwakeMs && !m.split_dragging && (screen_ == Screen::Home || awakeAt(now)) && m.mode != Mode::Energy) {   // mode toast under the bar
            const char* name = m.mode == Mode::FullAA ? "Android Auto" : m.mode == Mode::FullCam ? "Camera" : m.mode == Mode::Pip ? (m.pane_energy && m.pane_radio ? "Energy + Radio window" : m.pane_energy ? "Energy window" : m.pane_radio ? "Radio window" : "Camera window") : "Split";
            const int ic = m.mode == Mode::FullAA ? ICON_AA : m.mode == Mode::FullCam ? ICON_CAM : m.mode == Mode::Pip ? ICON_PIP : ICON_SPLIT;
            const int fb = fBody(), th = 52, tw = c.textWidth(name, fb) + 28 + 12 + 36;
            const Rect tr{(W_ - tw) / 2, kBarTop + barHeight() + 12, tw, th};
            if (!(L.camera.visible && m.mode != Mode::FullCam && tr.intersects(L.camera.rect))) {
                c.fillRoundRect(tr, th / 2, P_->barBg); c.strokeRoundRect(tr, th / 2, 1, P_->line2);
                drawIcon(c, ic, {tr.x + 18, tr.y + (th - 28) / 2, 28, 28}, P_->text, 1.0);
                c.text(tr.x + 18 + 28 + 12, tr.y + th / 2, name, fb, P_->text);
            }
        }
        drawToast(c, m);                                                              // above the content, below the bar
        drawDoorPrompt(c, m);
        if (barUp) {
            c.fillRoundRect(bar_, 16, P_->barBg);
            c.strokeRoundRect(bar_, 16, 1, P_->line2);
            for (const auto& d : bar_divs_) c.fillRoundRect(d, 0, P_->line2);
            for (const auto& w : widgets_) if (w.style == ST_TILE) drawWidget(c, w);
        }
        last_awake_ = awakeAt(now) || screen_ == Screen::Home;
        return;
    }
    if (page(screen_)) {
        pagePass(m, &c);
        for (const auto& w : widgets_) drawWidget(c, w);
        return;
    }
    // ZoneEdit
    const Rect v = m.cam_view;
    const Color dim = P_->shade;
    int x0 = zx0_, y0 = zy0_, x1 = zx1_, y1 = zy1_;
    if (!zone_has_) { x0 = v.x; y0 = v.y; x1 = v.x + v.w; y1 = v.y + v.h; }
    c.fillRoundRect({v.x, v.y, v.w, std::max(0, y0 - v.y)}, 0, dim);
    c.fillRoundRect({v.x, y1, v.w, std::max(0, v.y + v.h - y1)}, 0, dim);
    c.fillRoundRect({v.x, y0, std::max(0, x0 - v.x), std::max(0, y1 - y0)}, 0, dim);
    c.fillRoundRect({x1, y0, std::max(0, v.x + v.w - x1), std::max(0, y1 - y0)}, 0, dim);
    c.strokeRoundRect({x0, y0, x1 - x0, y1 - y0}, 0, S(4), P_->acc);
    for (int cx : {x0, x1}) for (int cy : {y0, y1}) c.fillRoundRect({cx - S(10), cy - S(10), S(20), S(20)}, S(10), white);
    const std::string hint = zone_has_ ? "Area to keep. Drag again to redraw." : "Drag on the picture to choose the area to keep.";
    const int fb = fBody(), hw = c.textWidth(hint, fb) + 48, hh = 56;
    c.fillRoundRect({(W_ - hw) / 2, 24, hw, hh}, 8, P_->surf);
    c.textCentered({(W_ - hw) / 2, 24, hw, hh}, hint, fb, P_->text);
    for (const auto& w : widgets_) drawWidget(c, w);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------------------------------------------------------------------------
Intent Menu::activate(int id, const Model& m) {
    Intent it;
    auto find = [&](int i) -> const Widget* { for (const auto& w : widgets_) if (w.id == i) return &w; return nullptr; };
    const Widget* w = find(id);
    if (w && !w->enabled) return it;
    pressed_ = ID_NONE;
    if (radioArea(m)) {              // the station list is open in the main picture's area: its own buttons work in place, the Radio tile closes it, anything else closes it and then does its job
        const bool own = id == ID_BACK || id == ID_NONE || id == ID_RADIO_NEARBY || id == ID_RADIO_PAGE_PREV || id == ID_RADIO_PAGE_NEXT || (id >= ID_RADIO_ROW0 && id <= ID_RADIO_ROWMAX)
                      || (id >= ID_MEDIA_PREV && id <= ID_MEDIA_SWITCH) || id == ID_PANE_MAX_R || id == ID_RADIO_LIST;
        if (id == ID_RADIO_OPEN) { screen_ = Screen::Home; return it; }
        if (!own) screen_ = Screen::Home;
    }
    auto setMode = [&](Mode md) { it.kind = Intent::SetMode; it.i = (int)md; if (screen_ == Screen::Hidden || screen_ == Screen::Home) screen_ = Screen::Home; };   // the bar stays up a moment
    auto setStart = [&](Mode md) { it.kind = Intent::SetStart; it.i = (int)md; };
    const bool was_obd = screen_ == Screen::ObdPair, was_wifi = screen_ == Screen::Wifi, was_key = screen_ == Screen::WifiKey;
    switch (id) {
    case ID_HANDLE: screen_ = Screen::Home; break;
    case ID_SETTINGS: screen_ = Screen::Settings; break;
    case ID_PRECOND: it.kind = Intent::SetPrecond; it.i = m.precond ? 0 : 1; if (screen_ == Screen::Hidden) screen_ = Screen::Home; break;   // the bar stays up a moment so the new state is seen
    case ID_CLOSE: screen_ = Screen::Hidden; break;
    case ID_BACK: screen_ = (screen_ == Screen::Debug || screen_ == Screen::Experimental || screen_ == Screen::Connections) ? Screen::Settings : (screen_ == Screen::ObdPair || screen_ == Screen::Wifi) ? Screen::Connections : screen_ == Screen::WifiKey ? Screen::Wifi : Screen::Hidden;
        if (screen_ == Screen::Connections && was_obd) it.kind = Intent::CloseObdPair;
        if (screen_ == Screen::Connections && was_wifi) it.kind = Intent::CloseWifi;
        if (was_key) it.kind = Intent::WifiKeyCancel;
        break;
    case ID_DEBUG: screen_ = Screen::Debug; it.kind = Intent::OpenDebug; break;
    case ID_EXPERIMENTAL: screen_ = Screen::Experimental; break;
    case ID_CONNECTIONS: screen_ = Screen::Connections; break;
    case ID_TRIP_PREV: it.kind = Intent::SetTripPage; it.i = std::max(0, tp_page_ - 1); break;
    case ID_TRIP_NEXT: it.kind = Intent::SetTripPage; it.i = std::min(tp_pages_ - 1, tp_page_ + 1); break;
    case ID_TRIP_BACK: it.kind = Intent::TripBack; break;
    case ID_ETAB0: case ID_ETAB0 + 1: case ID_ETAB0 + 2: case ID_ETAB0 + 3: it.kind = Intent::SetEnergyTab; it.i = id - ID_ETAB0; break;
    case ID_OBD_OPEN: screen_ = Screen::ObdPair; it.kind = Intent::OpenObdPair; break;
    case ID_OBD_SCAN: it.kind = Intent::ObdScan; it.i = m.obd_scanning ? 0 : 1; break;
    case ID_OBD_FORGET: it.kind = Intent::ObdForget; break;
    case ID_OBD_DEV0: case ID_OBD_DEV0 + 1: case ID_OBD_DEV0 + 2: case ID_OBD_DEV0 + 3: case ID_OBD_DEV0 + 4: it.kind = Intent::ObdPick; it.i = id - ID_OBD_DEV0; break;
    case ID_WIFI_OPEN: screen_ = Screen::Wifi; it.kind = Intent::OpenWifi; break;
    case ID_WIFI_SCAN: it.kind = Intent::WifiScan; break;
    case ID_WIFI_NET0: case ID_WIFI_NET0 + 1: case ID_WIFI_NET0 + 2: case ID_WIFI_NET0 + 3: case ID_WIFI_NET0 + 4: it.kind = Intent::WifiPick; it.i = id - ID_WIFI_NET0; break;
    case ID_WIFI_FORGET0: case ID_WIFI_FORGET0 + 1: case ID_WIFI_FORGET0 + 2: case ID_WIFI_FORGET0 + 3: case ID_WIFI_FORGET0 + 4: it.kind = Intent::WifiForget; it.i = id - ID_WIFI_FORGET0; break;
    case ID_KEY_BKSP: it.kind = Intent::WifiBksp; break;
    case ID_KEY_SHIFT: it.kind = Intent::WifiShift; break;
    case ID_KEY_SYM: it.kind = Intent::WifiSym; break;
    case ID_KEY_SHOW: it.kind = Intent::WifiShow; break;
    case ID_KEY_GO: it.kind = Intent::WifiGo; break;
    case ID_MODE_AA: if (m.viz_main || m.art_main) { it.kind = Intent::SetMain; it.i = 0; } else setMode(Mode::FullAA); break;     // with the visualiser as the main picture this switches back to Android Auto
    case ID_MODE_VIZ: it.kind = Intent::SetMain; it.i = 1; break;
    case ID_MODE_ART: it.kind = Intent::SetMain; it.i = 2; break;
    case ID_MODE_CAM: if (swapsPane(m) && (m.pane_energy || m.pane_radio)) { it.kind = Intent::SetCamInset; it.i = m.prefs.cam_inset ? 0 : 1; }      // Window / Split with panels: the icon turns the camera picture beside / below them on or off
                      else if (swapsPane(m)) { it.kind = Intent::SetPane; it.i = 0; } else setMode(Mode::FullCam); break;                                      // (no panels: the camera is the pane; otherwise the full-screen camera)
    case ID_MODE_SPLIT: setMode(Mode::Split); break;
    case ID_MODE_PIP: setMode(Mode::Pip); break;
    case ID_MODE_ENERGY: if (swapsPane(m)) paneToggle(m, true, false, it); else setMode(Mode::Energy); break;      // Window / Split: turns the Energy panel on or off, the Radio panel stays as it is
    case ID_PANE_MAX:
        if (m.pane_radio && !m.pane_energy) { screen_ = Screen::Radio; it.kind = Intent::OpenRadio; break; }          // the Radio pane opens the Radio page
        it.kind = Intent::SetMode; it.i = (int)(m.pane_energy ? Mode::Energy : Mode::FullCam); break;   // the Energy pane opens the full Energy page
    case ID_PANE_MAX_E: it.kind = Intent::SetMode; it.i = (int)Mode::Energy; break;
    case ID_PANE_MAX_R: screen_ = Screen::Radio; it.kind = Intent::OpenRadio; break;
    case ID_PANE_MIN: it.kind = Intent::PaneMin; break;
    case ID_SPLIT_169: it.kind = Intent::SetSplit; it.d = 0.0; break;
    case ID_SPLIT_33: it.kind = Intent::SetSplit; it.d = 0.33; break;
    case ID_SPLIT_50: it.kind = Intent::SetSplit; it.d = 0.50; break;
    case ID_SPLIT_67: it.kind = Intent::SetSplit; it.d = 0.67; break;
    case ID_SPLIT_83: it.kind = Intent::SetSplit; it.d = 0.83; break;
    case ID_PANE_MAX_C: it.kind = Intent::CamMain; it.i = 1; break;      // a tap on the camera picture beside / below the panels: it takes the main picture's place
    case ID_CAM_MIN: it.kind = Intent::CamMain; it.i = 0; break;         // a tap on the camera on the main picture (or its X): back in its place
    case ID_DOOR_CANCEL: it.kind = Intent::DoorCancel; break;
    case ID_DOOR_DISMISS: it.kind = Intent::DoorDismiss; break;
    case ID_DOOR_SKIP: if (!m.door_auto.empty()) it.kind = Intent::DoorSkip; break;
    case ID_DOOR_TOGGLE: if (m.door_state == "open" || m.door_state == "closed") it.kind = Intent::DoorToggle; break;
    case ID_RADIO_OPEN: if (swapsPane(m)) { paneToggle(m, false, true, it); break; }
        screen_ = Screen::Radio; it.kind = Intent::OpenRadio; break;
    case ID_RADIO_LIST: screen_ = Screen::Radio; it.kind = Intent::OpenRadio; break;
    case ID_MEDIA_PREV: if (m.phone_media) { it.kind = Intent::MediaKey; it.i = 88; } else { it.kind = Intent::RadioStep; it.i = -1; } break;     // media keys as the phone knows them; the radio steps stations
    case ID_MEDIA_NEXT: if (m.phone_media) { it.kind = Intent::MediaKey; it.i = 87; } else { it.kind = Intent::RadioStep; it.i = 1; } break;
    case ID_MEDIA_PLAY: if (m.phone_media) { it.kind = Intent::MediaKey; it.i = m.pm_state == 2 ? 127 : 126; } else it.kind = Intent::RadioToggle; break;   // the phone pauses / plays; the radio stops / starts the last station
    case ID_MEDIA_SWITCH: it.kind = m.phone_media ? Intent::RadioToggle : Intent::PhoneSwitch; break;                    // to the other source: the toggle starts the last station (and pauses the phone)
    case ID_RADIO_NEARBY: it.kind = Intent::RadioNearby; break;
    case ID_RADIO_PAGE_PREV: it.kind = Intent::RadioPage; it.i = std::max(0, rp_page_ - 1); break;
    case ID_RADIO_PAGE_NEXT: it.kind = Intent::RadioPage; it.i = std::min(rp_pages_ - 1, rp_page_ + 1); break;
    case ID_PANE_CLOSE: it.kind = Intent::SetMode; it.i = (int)Mode::FullAA; break;       // close the camera window -> Android Auto
    case ID_PANE_PIP: it.kind = Intent::SetMode; it.i = (int)Mode::Pip; break;
    case ID_START_AA: setStart(Mode::FullAA); break;
    case ID_START_CAM: setStart(Mode::FullCam); break;
    case ID_START_SPLIT: setStart(Mode::Split); break;
    case ID_START_PIP: setStart(Mode::Pip); break;
    case ID_START_SETTINGS: it.kind = Intent::SetStartSettings; break;
    case ID_START_LAST: it.kind = Intent::SetStartLast; break;
    case ID_CORNER_TL: it.kind = Intent::SetCorner; it.i = (int)Corner::TL; break;
    case ID_CORNER_TR: it.kind = Intent::SetCorner; it.i = (int)Corner::TR; break;
    case ID_CORNER_BL: it.kind = Intent::SetCorner; it.i = (int)Corner::BL; break;
    case ID_CORNER_BR: it.kind = Intent::SetCorner; it.i = (int)Corner::BR; break;
    case ID_SIZE_S: it.kind = Intent::SetSize; it.i = (int)PipSize::S; break;
    case ID_SIZE_M: it.kind = Intent::SetSize; it.i = (int)PipSize::M; break;
    case ID_SIZE_L: it.kind = Intent::SetSize; it.i = (int)PipSize::L; break;
    case ID_REV_OFF: it.kind = Intent::SetAutoCam; it.i = 0; break;
    case ID_REV_ON: it.kind = Intent::SetAutoCam; it.i = 1; break;
#ifdef AA_BRIDGE_DEBUG_SENSORS   // bench/test builds only
    case ID_DBG_GEAR_T: case ID_DBG_GEAR_P: case ID_DBG_GEAR_R: case ID_DBG_GEAR_D: it.kind = Intent::SetDbgGear; it.i = id - ID_DBG_GEAR_T; break;
    case ID_DBG_DRV_T: case ID_DBG_DRV_PARKED: case ID_DBG_DRV_MOVING: it.kind = Intent::SetDbgDriving; it.i = id - ID_DBG_DRV_T; break;
#endif
    case ID_DBG_NIGHT_T: case ID_DBG_NIGHT_DAY: case ID_DBG_NIGHT_NIGHT: it.kind = Intent::SetDbgNight; it.i = id - ID_DBG_NIGHT_T; break;
    case ID_THEME_AUTO: case ID_THEME_DARK: case ID_THEME_LIGHT: it.kind = Intent::SetTheme; it.i = id - ID_THEME_AUTO; break;
    case ID_DBG_SPLITDRAG_OFF: case ID_DBG_SPLITDRAG_ON: it.kind = Intent::SetSplitDrag; it.i = id - ID_DBG_SPLITDRAG_OFF; break;
    case ID_EXP_HD_OFF: case ID_EXP_HD_PROBE: case ID_EXP_HD_ON: it.kind = Intent::SetExpHdCalling; it.i = id - ID_EXP_HD_OFF; break;
    case ID_EXP_HWDEC_OFF: case ID_EXP_HWDEC_ON: it.kind = Intent::SetExpHwDecode; it.i = id - ID_EXP_HWDEC_OFF; break;
    case ID_EXP_HOMEWIFI_OFF: case ID_EXP_HOMEWIFI_ON: it.kind = Intent::SetExpHomeWifi; it.i = id - ID_EXP_HOMEWIFI_OFF; break;
    case ID_GPS_VEHICLE: case ID_GPS_PHONE: it.kind = Intent::SetGpsSource; it.i = id - ID_GPS_VEHICLE; break;
    case ID_EXP_SPLITCOVER_OFF: case ID_EXP_SPLITCOVER_ON: it.kind = Intent::SetExpSplitCover; it.i = id - ID_EXP_SPLITCOVER_OFF; break;
    case ID_EXP_WAKEZONE_OFF: case ID_EXP_WAKEZONE_ON: it.kind = Intent::SetExpWakeZone; it.i = id - ID_EXP_WAKEZONE_OFF; break;
    case ID_DBG_RESTART: case ID_DBG_REBOOT: case ID_DBG_APPLY_UPDATE:
        if (armed(id)) { it.kind = id == ID_DBG_RESTART ? Intent::SysRestart : id == ID_DBG_REBOOT ? Intent::SysReboot : Intent::SysApplyUpdate; arm_id_ = 0; }
        else { arm_id_ = id; arm_t_ = now_; arm_draw_ = now_; }     // first tap: arm (the same button turns red, "Tap again to confirm", for 3 s)
        break;
    case ID_BT_FORGET0: case ID_BT_FORGET0 + 1: case ID_BT_FORGET0 + 2: case ID_BT_FORGET0 + 3: case ID_BT_RESET:   // Connections: same two-tap rule
        if (!w) break;                                                   // not on screen (no such phone row)
        if (armed(id)) { it.kind = id == ID_BT_RESET ? Intent::BtReset : Intent::BtForget; it.i = id == ID_BT_RESET ? 0 : id - ID_BT_FORGET0; arm_id_ = 0; }
        else { arm_id_ = id; arm_t_ = now_; arm_draw_ = now_; }
        break;
    case ID_CAM_FIT: it.kind = Intent::SetCamFill; it.i = m.prefs.cam_fill ? 0 : 1; break;
    case ID_CAM_MIRROR: it.kind = Intent::SetCamMirror; it.i = m.prefs.cam_mirror ? 0 : 1; break;
    case ID_CAM_FLIP: it.kind = Intent::SetCamFlip; it.i = m.prefs.cam_flip ? 0 : 1; break;
    case ID_CAM_RESET: it.kind = Intent::ResetCamView; break;
    case ID_ZONE_EDIT: case ID_CAM_ZONE: {
        zone_from_settings_ = (id == ID_ZONE_EDIT);
        screen_ = Screen::ZoneEdit; it.kind = Intent::BeginZoneEdit;
        const Rect& v = m.cam_view; const Roi& r = m.prefs.roi;
        zone_has_ = !r.full() && !v.empty();
        zx0_ = v.x + (int)(r.x * v.w); zy0_ = v.y + (int)(r.y * v.h);
        zx1_ = zx0_ + (int)(r.w * v.w); zy1_ = zy0_ + (int)(r.h * v.h);
        break; }
    case ID_ZONE_RESET:
        if (screen_ == Screen::Settings && !w) break;                    // Settings shows "Clear" only while a zone is set
        it.kind = Intent::ResetRoi; zone_has_ = false;
        if (screen_ == Screen::ZoneEdit) screen_ = zone_from_settings_ ? Screen::Settings : Screen::Hidden;
        break;
    case ID_ZONE_CANCEL: screen_ = zone_from_settings_ ? Screen::Settings : Screen::Hidden; it.kind = Intent::EndZoneEdit; zone_has_ = false; break;
    case ID_ZONE_SAVE: {
        const Rect& v = m.cam_view;
        if (!zone_has_ || v.empty()) break;
        it.kind = Intent::SaveRoi;
        it.roi = {double(zx0_ - v.x) / v.w, double(zy0_ - v.y) / v.h, double(zx1_ - zx0_) / v.w, double(zy1_ - zy0_) / v.h};
        it.roi.clamp();
        screen_ = zone_from_settings_ ? Screen::Settings : Screen::Hidden; zone_has_ = false;
        break; }
    default:
        if (id >= ID_TRIP_ROW0 && id <= ID_TRIP_ROWMAX) { it.kind = Intent::OpenTrip; it.i = tp_first_ + (id - ID_TRIP_ROW0); break; }
        if (id >= ID_RADIO_ROW0 && id <= ID_RADIO_ROWMAX) { it.kind = Intent::RadioPlayRow; it.i = rp_first_ + (id - ID_RADIO_ROW0); break; }   // an absolute index into the station list
        if (id >= ID_KEY0 + 32 && id <= ID_KEY0 + 126 && screen_ == Screen::WifiKey) { it.kind = Intent::WifiType; it.i = id - ID_KEY0; }
        break;
    }
    return it;
}

void Menu::zoneDrag(int x, int y, bool start, const Model& m) {
    const Rect& v = m.cam_view;
    if (v.empty()) return;
    x = std::clamp(x, v.x, v.x + v.w); y = std::clamp(y, v.y, v.y + v.h);
    if (start) { ax_ = x; ay_ = y; zx0_ = zx1_ = x; zy0_ = zy1_ = y; zone_has_ = false; return; }
    zx0_ = std::min(ax_, x); zx1_ = std::max(ax_, x); zy0_ = std::min(ay_, y); zy1_ = std::max(ay_, y);
    zone_has_ = (zx1_ - zx0_) >= S(24) && (zy1_ - zy0_) >= S(24);
}

bool Menu::tick(int64_t now) {
    bool changed = false;
    // The control bar / window buttons disappear by themselves a few seconds after the last touch (the bar stays on the full-screen camera and Energy).
    // Settings / Debug / zone editor never time out.
    if (screen_ == Screen::Home && !fullPage(mode_) && now - last_activity_ > kAwakeMs) { screen_ = Screen::Hidden; changed = true; }
    if (screen_ == Screen::Hidden && !fullPage(mode_) && awakeAt(now) != last_awake_) changed = true;
    if (arm_id_ && now - arm_t_ >= 3000) { arm_id_ = 0; changed = true; }
    else if (arm_id_ && (screen_ == Screen::Debug || screen_ == Screen::Connections) && now - arm_draw_ >= 100) { arm_draw_ = now; changed = true; }   // the countdown line along the armed button
    return changed;
}

}  // namespace ui
