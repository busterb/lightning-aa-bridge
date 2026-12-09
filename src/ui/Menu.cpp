#include "Menu.h"
#include "Image.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>
#include "Placeholder.h"
#include "IconData.h"

namespace ui {

struct Menu::Pal { Color panel, btn, btnPress, btnOff, accent, text, dim, off, pillBg, pillBorder, pillSel, icon, paneBg, chip, warm, line, readout, warnBg, warnFg; };
static const Menu::Pal kDark{
    {20, 23, 29, 248}, {58, 62, 74, 255}, {92, 98, 114, 255}, {40, 42, 50, 255}, {38, 132, 255, 255}, {255, 255, 255, 255}, {150, 156, 168, 255}, {96, 100, 110, 255},
    {15, 19, 24, 238}, {42, 51, 64, 255}, {60, 69, 84, 255}, {200, 206, 216, 255}, {8, 10, 14, 178}, {16, 20, 26, 232}, {255, 149, 0, 255},
    {48, 54, 63, 255}, {43, 48, 58, 255}, {74, 47, 46, 255}, {255, 180, 176, 255}};
static const Menu::Pal kLight{
    {246, 247, 249, 250}, {223, 226, 232, 255}, {200, 205, 214, 255}, {236, 238, 242, 255}, {31, 111, 232, 255}, {21, 23, 28, 255}, {93, 102, 117, 255}, {160, 166, 178, 255},
    {246, 247, 249, 236}, {201, 206, 216, 255}, {210, 214, 222, 255}, {52, 58, 70, 255}, {246, 247, 249, 190}, {240, 242, 246, 236}, {255, 149, 0, 255},
    {201, 206, 216, 255}, {231, 234, 239, 255}, {250, 226, 224, 255}, {170, 40, 36, 255}};
#define kPanel (P_->panel)
#define kBtn (P_->btn)
#define kBtnPress (P_->btnPress)
#define kBtnOff (P_->btnOff)
#define kAccent (P_->accent)
#define kText (P_->text)
#define kDim (P_->dim)
#define kOff (P_->off)
#define kPillBg (P_->pillBg)
#define kPillBorder (P_->pillBorder)
#define kPillSel (P_->pillSel)
#define kIcon (P_->icon)
#define kPaneBg (P_->paneBg)
#define kChip (P_->chip)
#define kWarm (P_->warm)

enum Icon { ICON_NONE, ICON_AA, ICON_CAM, ICON_SPLIT, ICON_PIP, ICON_GEAR, ICON_MAX, ICON_CLOSE, ICON_FIT, ICON_FILL, ICON_MIRROR, ICON_FLIP, ICON_ZOOM, ICON_ZONE, ICON_PRECOND, ICON_RESET, ICON_ENERGY, ICON_RADIO, ICON_PLAY, ICON_STOP, ICON_MIN, ICON_PREV, ICON_NEXT, ICON_PAUSE, ICON_PHONE, ICON_VIZ, ICON_ART };
enum Style { ST_BUTTON = 0, ST_SEGMENT = 1, ST_PANE = 2, ST_PILL = 3, ST_CHIP = 4 };

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Which layers carry content
// ---------------------------------------------------------------------------------------------------------------------------------------------
// `s` cut at a character boundary and ended with "..." so that it is at most maxw pixels wide at px (a long station name must never run into the buttons beside it).
static void fillPaneBg(Canvas& c, const Rect& r, int radius, int flat, Color bg);   // (defined with the panes below)
// The Energy page's Trips tab: its two tiles are this tall and this far above what follows. The rows are DRAWN from these and their touch areas are BUILT from them: one place, so they cannot drift apart.
constexpr int kTripTileH = 112, kTripTileGap = 14;
static std::string clipText(Canvas& c, std::string s, int px, int maxw, Font f = Font::Bold) {
    if (c.textWidth(s, px, f) <= maxw) return s;
    while (!s.empty() && c.textWidth(s + "...", px, f) > maxw) { while (!s.empty()) { const unsigned char b = (unsigned char)s.back(); s.pop_back(); if ((b & 0xC0) != 0x80) break; } }   // drops one whole UTF-8 character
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
        c.fillRoundRect({x, mid - h, bw, 2 * h}, std::min(bw / 2, S(3)), live ? kAccent : kDim);          // the bar: up and down from the centre
        if (cap > h + 1) { c.fillRoundRect({x, mid - cap - ch, bw, ch}, std::min(bw / 2, 1), kText); c.fillRoundRect({x, mid + cap, bw, ch}, std::min(bw / 2, 1), kText); }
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
    if (rowsPage() || screen_ == Screen::ZoneEdit) return true;
    if (m.toast_on || m.door_on) return true;                            // the toast / door prompt is outside the edge strip: it needs the full-window layer while it is up
    const Layout& L = m.layout;
    if ((L.phone.visible && !L.phone.live && !m.base_art) || (L.camera.visible && !L.camera.live)) return true;   // placeholder art in the overlay somewhere
    return m.mode != Mode::FullAA;                                                                   // camera bar / window buttons
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Build: widgets (hit areas) for the current state
// ---------------------------------------------------------------------------------------------------------------------------------------------
void Menu::build(const Model& m, int64_t now) {
    widgets_.clear(); labels_.clear(); buttons_.clear();
    mode_ = m.mode;
    Canvas tmp(1, 1);
    auto add = [&](int id, Rect r, std::string label, int px, bool sel, bool en, int icon = ICON_NONE, int style = ST_BUTTON) {
        widgets_.push_back({id, r, std::move(label), px, sel, en, icon, style});
    };
    const Layout& L = m.layout;

    if (screen_ == Screen::Hidden || screen_ == Screen::Home) {
        // ---- camera window buttons (PiP: Max, Close.  Split: PiP, Max, Close) ----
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
            const int sz = std::clamp((int)(cr.h * 0.30), S(34), S(48)), mg = S(6), gp = S(5);
            const int nb = m.mode == Mode::Split ? 3 : 2, y = cr.y + mg;
            // The edge tab / pill owns the right edge. If the buttons at the pane's top-right corner would sit under it (a big PiP in a right-hand
            // corner reaches up into the strip), put them at the top-left of the pane instead, so they can never be covered.
            Rect strip = handleRect(W_, H_); strip.x -= S(8);
            const Rect trCorner{cr.x + cr.w - mg - nb * sz - (nb - 1) * gp, y, nb * sz + (nb - 1) * gp, sz};
            const bool left = strip.intersects(trCorner);
            int x = left ? cr.x + mg + (nb - 1) * (sz + gp) : cr.x + cr.w - mg - sz;         // x of the first (rightmost) button
            add(ID_PANE_CLOSE, {x, y, sz, sz}, "", 0, false, true, ICON_CLOSE, ST_PANE); x -= sz + gp;
            add(ID_PANE_MAX, {x, y, sz, sz}, "", 0, false, true, ICON_MAX, ST_PANE); x -= sz + gp;
            if (m.mode == Mode::Split) add(ID_PANE_PIP, {x, y, sz, sz}, "", 0, false, true, ICON_PIP, ST_PANE);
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
            const int pad = std::max(S(8), cr.h / 22), gap = S(8), nb = 4; Rect b[nb]; const Rect hr = handleRect(W_, H_);
            auto limit = [&](int y0, int h, int right) { return hr.y < y0 + h && y0 < hr.y + hr.h ? std::min(right, hr.x - S(8)) : right; };   // the edge strip would eat a tap: keep the row left of it
            bool four = true;
            if (win) four = winButtons(cr, b);
            else {
                const int bh = radioBtnH(cr.h), y = cr.y + cr.h - pad - bh, right = limit(y, bh, cr.x + cr.w - pad), bw = (right - (cr.x + pad) - (nb - 1) * gap) / nb;
                for (int i = 0; i < nb; ++i) b[i] = {cr.x + pad + i * (bw + gap), y, bw, bh};   // the stacked pane: along the bottom
            }
            addTransport(m, b, four);
        }
        // ---- full-screen camera bar: three toggles (state dot) | divider | two actions ----
        if (m.mode == Mode::FullCam && !m.energy_shown) {   // (energy_shown only hides nothing: guard kept simple)
            const Prefs& p = m.prefs;
            const int mg = S(12), gp = S(8), div = S(14), n = 5, cw = (W_ - 2 * mg - (n - 1) * gp - div) / n, ch = S(76), y = H_ - S(18) - ch;
            const bool zoomed = p.cam_zoom > 1.01;
            struct C { int id; const char* l; int ic; bool sel, en; } cs[n] = {
                {ID_CAM_FIT, p.cam_fill ? "Fill screen" : "Fit", p.cam_fill ? ICON_FILL : ICON_FIT, p.cam_fill, true},
                {ID_CAM_MIRROR, "Mirror", ICON_MIRROR, p.cam_mirror, true},
                {ID_CAM_FLIP, "Flip", ICON_FLIP, p.cam_flip, true},
                {ID_CAM_RESET, "Reset view", ICON_RESET, false, zoomed},
                {ID_CAM_ZONE, "Safe zone", ICON_ZONE, !p.roi.full(), m.camera}};
            for (int i = 0; i < n; ++i) add(cs[i].id, {mg + i * (cw + gp) + (i >= 3 ? div : 0), y, cw, ch}, cs[i].l, S(18), cs[i].sel, cs[i].en, cs[i].ic, ST_CHIP);
        }
        // ---- split divider grip ----
        if (m.split_drag_enabled && m.mode == Mode::Split && !L.split_handle.empty()) add(ID_SPLIT_HANDLE, L.split_handle, "", 0, m.split_dragging, true, ICON_NONE, ST_BUTTON);
        // ---- Energy page: back to the window / pane, then the tab strip (left of the pill strip) ----
        if (m.mode == Mode::Energy && m.energy_shown) {             // the X at the left, where the Radio page has it; the tab strip fills the rest of the row
            const int bs = S(56);
            add(ID_PANE_MIN, {S(28), S(26), bs, bs}, "", 0, false, true, ICON_CLOSE, ST_BUTTON);
        }
        if (m.mode == Mode::Energy && m.energy_shown && !m.energy_tabs.empty()) {
            const int x0 = S(28) + S(56) + S(14), cw = W_ - (handleRect(W_, H_).w + S(16)) - S(28) - x0, n = std::min<int>(5, (int)m.energy_tabs.size()), gp = S(10), tw = (cw - (n - 1) * gp) / n;
            for (int i = 0; i < n; ++i) add(ID_ETAB0 + i, {x0 + i * (tw + gp), S(24), tw, S(56)}, m.energy_tabs[i], S(24), i == m.energy_tab, true, ICON_NONE, ST_SEGMENT);
        }
        // ---- Drive tab: the phone player's transport, right end of the now-playing strip ----
        if (m.mode == Mode::Energy && m.energy_shown && m.energy_tab == 0 && (m.phone_media || m.radio_phase != 0)) {
            const Rect b = mediaStripRect(); Rect bt[4]; const bool four = winButtons(b, bt);          // the same layout as the slim pane: logo, name and title above the buttons
            addTransport(m, bt, four);
            const Rect t = radioWinGeom(b).tile; add(ID_RADIO_LIST, t, "", 0, false, true, ICON_NONE, ST_BUTTON);   // the logo / cover opens the station list
        }
        // ---- Trips tab: list rows (invisible hit areas over the drawn rows), paging, back ----
        if (m.mode == Mode::Energy && m.energy_shown && m.energy_tab == 2) {
            const int stripw = handleRect(W_, H_).w + S(16), mg = S(28), cw = W_ - stripw - 2 * mg;
            const int ry0 = S(24) + S(56) + S(18) + S(kTripTileH) + S(kTripTileGap), rh = S(56), by = H_ - S(120);
            if (!m.trip_detail) {
                for (size_t i = 0; i < m.trip_rows.size() && i < 6; ++i) add(ID_TRIP_ROW0 + (int)i, {mg, ry0 + (int)i * rh, cw, rh - S(4)}, "", 0, false, true, ICON_NONE, ST_BUTTON);
                if (m.trip_pages > 1) {
                    add(ID_TRIP_PREV, {mg + cw - S(240), by, S(110), S(52)}, "<", S(30), false, m.trip_page > 0, ICON_NONE, ST_SEGMENT);
                    add(ID_TRIP_NEXT, {mg + cw - S(120), by, S(110), S(52)}, ">", S(30), false, m.trip_page + 1 < m.trip_pages, ICON_NONE, ST_SEGMENT);
                }
            } else add(ID_TRIP_BACK, {mg, by, S(200), S(52)}, "< Back", S(24), false, true, ICON_NONE, ST_SEGMENT);
        }
        // ---- right-edge pill / tab ----
        const Rect R = handleRect(W_, H_);
        pill_ = R;
        if (pillOpen(m) && !m.split_dragging) {                           // no strip while the divider is dragged: the overlay must stay tiny
            const bool pc = m.precond_shown, en = m.energy_shown;          // 6-7 buttons instead of 5: the strip height is fixed, so they get a little smaller
            struct B { int id; int ic; Mode md; bool isMode; bool divBefore; };
            std::vector<B> bs = {{ID_MODE_AA, ICON_AA, Mode::FullAA, true, false}};
            if (m.viz_available) bs.push_back({ID_MODE_VIZ, ICON_VIZ, Mode::FullAA, false, false});          // dance clips installed: the visualiser takes the place of Android Auto
            if (m.art_available) bs.push_back({ID_MODE_ART, ICON_ART, Mode::FullAA, false, false});          // pictures installed: the art gallery takes the place of Android Auto
            if (m.camera_enabled || m.pane_energy || m.pane_radio) {       // window and split need a second pane: the camera, the Energy panel or the Radio panel
                bs.push_back({ID_MODE_PIP, ICON_PIP, Mode::Pip, true, true});
                bs.push_back({ID_MODE_SPLIT, ICON_SPLIT, Mode::Split, true, false});
            }
            const bool rd = m.radio_available;                             // the Radio page's quick link, like the Energy bolt
            bool grp = true;                                               // the last group (full-screen camera, Energy, Radio, preconditioning, Settings): a divider before its first button
            auto div = [&] { const bool d = grp; grp = false; return d; };
            if (m.camera_enabled) bs.push_back({ID_MODE_CAM, ICON_CAM, Mode::FullCam, true, div()});       // camera_enable=0: no full-screen camera
            if (en) bs.push_back({ID_MODE_ENERGY, ICON_ENERGY, Mode::Energy, true, div()});
            if (rd) bs.push_back({ID_RADIO_OPEN, ICON_RADIO, Mode::FullAA, false, div()});
            if (pc) bs.push_back({ID_PRECOND, ICON_PRECOND, Mode::FullAA, false, div()});
            bs.push_back({ID_SETTINGS, ICON_GEAR, Mode::FullAA, false, div()});
            auto paneSel = [&](int id) {                                    // Window / Split: the icon of what the pane shows is lit
                if (!swapsPane(m)) return false;
                return id == ID_MODE_ENERGY ? m.pane_energy : id == ID_RADIO_OPEN ? m.pane_radio : id == ID_MODE_CAM ? (m.pane_energy || m.pane_radio ? m.prefs.cam_inset : true) : false; };
            const bool mainShown = m.mode == Mode::FullAA || m.mode == Mode::Pip || m.mode == Mode::Split;                // the main picture (Android Auto or the visualiser) is on screen
            const bool vizLit = m.viz_main && mainShown, artLit = m.art_main && mainShown, aaLit = !m.viz_main && !m.art_main && mainShown;
            const int n = (int)bs.size(), bw = S(60), divh = S(12), gp = (pc || en || rd) ? S(5) : S(6);
            int ndiv = 0; for (const auto& b : bs) if (b.divBefore) ++ndiv;
            int bh = (R.h - S(12) - (n - 1) * gp - ndiv * divh) / n; bh = std::min(bh, S(56));
            const int tot = n * bh + (n - 1) * gp + ndiv * divh, x = R.x + S(8); int y = R.y + (R.h - tot) / 2;
            pill_divs_.clear();
            for (int i = 0; i < n; ++i) {
                if (bs[i].divBefore) { pill_divs_.push_back({x + S(10), y + divh / 2 - S(1), bw - S(20), std::max(1, S(2))}); y += divh; }
                add(bs[i].id, {x, y, bw, bh}, "", 0, bs[i].id == ID_PRECOND ? m.precond != 0 : bs[i].id == ID_MODE_VIZ ? vizLit : bs[i].id == ID_MODE_ART ? artLit : bs[i].id == ID_MODE_AA ? aaLit : paneSel(bs[i].id) || (bs[i].isMode && m.mode == bs[i].md), true, bs[i].ic, ST_PILL);
                y += bh + gp;
            }
        }   // no pill: nothing at all on the edge (a touch anywhere brings it back)
    } else if (rowsPage()) {
        add(ID_NONE, {0, 0, W_, H_}, "", 0, false, true);                      // opaque page: swallows every touch outside the card
        buildRows(m, screen_ == Screen::Settings);
    } else {  // ZoneEdit
        const int gap = S(16);
        add(ID_ZONE_CANVAS, {0, 0, W_, H_}, "", 0, false, true);
        const int w = std::min(S(220), (W_ - S(24) - 2 * gap) / 3), tot = 3 * w + 2 * gap, x0 = (W_ - tot) / 2, y = H_ - S(100);
        bool valid = zone_has_ && (zx1_ - zx0_) >= S(24) && (zy1_ - zy0_) >= S(24);
        add(ID_ZONE_CANCEL, {x0, y, w, S(76)}, "Cancel", S(28), false, true);
        add(ID_ZONE_RESET, {x0 + w + gap, y, w, S(76)}, "Full frame", S(26), false, true);
        add(ID_ZONE_SAVE, {x0 + 2 * (w + gap), y, w, S(76)}, "Save", S(28), valid, valid);
    }
    for (const auto& wd : widgets_) buttons_.push_back({wd.id, wd.r});
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Settings / Debug pages: a card with a header (X left, title, Debug right), rows of "label + hint | segmented control", sections, a readout box and a footer.
// A row whose controls do not fit beside the label gets its controls on a full-width line below it (equal segments).
// ---------------------------------------------------------------------------------------------------------------------------------------------
void Menu::buildRows(const Model& m, bool settings) {
    Canvas tmp(1, 1);
    auto add = [&](int id, Rect r, std::string label, int px, bool sel, bool en, int icon = ICON_NONE, int style = ST_BUTTON) { widgets_.push_back({id, r, std::move(label), px, sel, en, icon, style}); };
    rows_.clear(); sections_.clear(); readout_ = {}; pager_label_ = {}; foot_left_.clear(); foot_right_.clear();
    const int pad = S(12);
    card_ = {pad, pad, W_ - 2 * pad, H_ - 2 * pad};
    const int ix = card_.x + S(30), iw = card_.w - 2 * S(30);                           // inner column
    const int hy = card_.y + S(14), hs = S(56);
    add(settings ? ID_CLOSE : ID_BACK, {card_.x + S(16), hy, hs, hs}, "", 0, false, true, ICON_CLOSE, ST_BUTTON);
    if (settings) add(ID_DEBUG, {card_.x + card_.w - S(16) - S(140), hy + S(4), S(140), hs - S(8)}, "Debug", S(24), false, true, ICON_NONE, ST_BUTTON);
    const Prefs& p = m.prefs;
    const bool big = settings || screen_ == Screen::ObdPair || screen_ == Screen::Wifi || screen_ == Screen::Radio;
    const int sh = big ? S(50) : S(44), spx = S(22), segGap = S(6), labelW = big ? S(330) : S(180);   // Debug: shorter labels and buttons so all five rows + the readout fit   // Debug labels are short: narrower column so the override rows fit beside them
    int y = card_.y + S(14) + hs + S(18);
    auto section = [&](const char* t) { sections_.push_back({{ix, y, iw, S(22)}, t}); y += big ? S(30) : S(27); };
    auto segIcon = [&](int id, const std::string& l) {      // the Radio page's transport buttons are icons
        return id == ID_MEDIA_PLAY ? (l == "Pause" ? ICON_PAUSE : ICON_PLAY) : id == ID_MEDIA_PREV ? ICON_PREV : id == ID_MEDIA_NEXT ? ICON_NEXT : id == ID_MEDIA_SWITCH ? (m.phone_media ? ICON_RADIO : ICON_PHONE) : ICON_NONE; };
    auto segW = [&](int id, const std::string& l) { return segIcon(id, l) != ICON_NONE ? S(64) : std::max(S(76), tmp.textWidth(l, spx) + S(30)); };
    auto row = [&](std::string label, std::string hint, std::vector<std::tuple<int, std::string, bool, bool>> segs) {
        int tot = 0; for (auto& s : segs) tot += segW(std::get<0>(s), std::get<1>(s)) + segGap; tot -= segGap;
        const bool wide = tot > iw - labelW;
        const int hintW = wide ? iw : std::max(labelW, iw - tot - S(24));              // a short control leaves room: the hint runs on one line and the row stays low
        const int hintLines = hint.empty() ? 0 : (tmp.textWidth(hint, S(15), Font::Regular) > hintW ? 2 : 1);
        const int textH = S(26) + hintLines * S(20);
        const int rh = wide ? textH + S(10) + sh + S(14) : std::max(textH, sh) + S(14);
        RowSpec r{label, hint, segs, wide, y, rh, hintW};
        rows_.push_back(r);
        if (wide) {
            const int sy = y + textH + S(10), w = (iw - (int)(segs.size() - 1) * segGap) / (int)segs.size();
            for (size_t i = 0; i < segs.size(); ++i) add(std::get<0>(segs[i]), {ix + (int)i * (w + segGap), sy, w, sh}, std::get<1>(segs[i]), spx, std::get<2>(segs[i]), std::get<3>(segs[i]), segIcon(std::get<0>(segs[i]), std::get<1>(segs[i])), ST_SEGMENT);
        } else {
            int right = ix + iw; const int sy = y + (rh - sh) / 2;
            for (auto it = segs.rbegin(); it != segs.rend(); ++it) {
                const int w = segW(std::get<0>(*it), std::get<1>(*it)); right -= w;
                add(std::get<0>(*it), {right, sy, w, sh}, std::get<1>(*it), spx, std::get<2>(*it), std::get<3>(*it), segIcon(std::get<0>(*it), std::get<1>(*it)), ST_SEGMENT);
                right -= segGap;
            }
        }
        y += rh;
    };
    if (settings) {
        const bool sl = p.start_last, ss = p.start_settings;
        auto on = [&](Mode md) { return !sl && !ss && p.start_mode == md; };
        if (m.camera_enabled)
            row("Start on", "", {{ID_START_AA, "Android", on(Mode::FullAA), true}, {ID_START_CAM, "Camera", on(Mode::FullCam), true},
                {ID_START_PIP, "Window", on(Mode::Pip), true}, {ID_START_SPLIT, "Split", on(Mode::Split), true}, {ID_START_LAST, "Last", sl, true}});
        else if (m.pane_energy || m.pane_radio)
            row("Start on", "", {{ID_START_AA, "Android", on(Mode::FullAA), true},
                {ID_START_PIP, "Window", on(Mode::Pip), true}, {ID_START_SPLIT, "Split", on(Mode::Split), true}, {ID_START_LAST, "Last", sl, true}});
        else
            row("Start on", "", {{ID_START_AA, "Android", !sl && !ss, true}, {ID_START_LAST, "Last", sl, true}});
        if (m.camera_enabled || m.pane_energy || m.pane_radio) {   // second-pane settings
        if (m.camera_enabled)
            row("Camera safe zone", "", {{ID_ZONE_EDIT, "Edit", false, m.camera}, {ID_ZONE_RESET, "Clear", false, !p.roi.full()}});
        }
        {   // setup actions in one row: the OBD adapter, the Pi's Wi-Fi, and unpairing every phone (the fix for a phone that cannot connect)
            std::vector<std::tuple<int, std::string, bool, bool>> a;
            if (m.energy_shown) a.emplace_back(ID_OBD_OPEN, m.obd_current.empty() ? "Pair OBD adapter" : "OBD adapter", false, !m.obd_fixed);
            if (m.wifi_available) a.emplace_back(ID_WIFI_OPEN, m.wifi_current.empty() ? "Connect Wi-Fi" : "Wi-Fi: " + clipText(tmp, m.wifi_current, spx, S(150)), false, true);
            if (m.phones_available) a.emplace_back(ID_PHONES_FORGET, armed(ID_PHONES_FORGET) ? "Tap again" : "Forget BT", armed(ID_PHONES_FORGET), true);
            if (!a.empty()) row("Setup", m.phones_msg, a);          // the hint is only the outcome of the last phone reset
        }
        row("Appearance", "", {{ID_THEME_AUTO, "Auto", p.theme == 0, true}, {ID_THEME_DARK, "Dark", p.theme == 1, true}, {ID_THEME_LIGHT, "Light", p.theme == 2, true}});
        foot_left_ = m.status; foot_right_ = m.build;
    } else if (screen_ == Screen::Radio) {
        const bool busy = m.radio_phase != 0;
        auto clip = [&](const std::string& s, int px, int maxw) { return clipText(tmp, s, px, maxw, Font::Regular); };
        {   // what plays (the phone or a station) with its transport; the same four buttons as the pane
            const std::string by = m.pm_artist.empty() ? m.pm_album : m.pm_artist;
            const std::string now = m.phone_media ? m.pm_song + (by.empty() ? "" : "  -  " + by) : !m.radio_name.empty() ? m.radio_name + (m.radio_title.empty() ? "" : "  -  " + m.radio_title) : "";
            const bool pl = m.phone_media ? m.pm_state == 2 : busy;
            row(m.phone_media ? "Phone" : "Radio", !now.empty() ? clip(now, S(15), S(600)) : "No station selected. Tap a station below.",
                {{ID_MEDIA_PREV, "Prev", false, m.phone_media || busy}, {ID_MEDIA_PLAY, pl ? "Pause" : "Play", false, m.phone_media || busy || m.radio_has_station}, {ID_MEDIA_NEXT, "Next", false, m.phone_media || busy},
                 {ID_MEDIA_SWITCH, "Switch", false, m.phone_media ? m.radio_has_station : m.media_available}, {ID_RADIO_NEARBY, m.radio_searching ? "Searching" : "Nearby", m.radio_searching, !m.radio_searching}});
        }
        {   // the stations: two columns of buttons, tap one to play it (the playing one is lit)
            const int cols = 2, cg = S(12), rg = S(10), gh = m.radio_pages > 1 ? S(58) : S(64), cw = (iw - cg) / cols, n = (int)std::min<size_t>(m.radio_rows.size(), kRadioPerPage), rpx = S(19);   // a little smaller than the other rows: more of a long name fits
            y += S(6);
            for (int i = 0; i < n; ++i) {
                add(ID_RADIO_ROW0 + i, {ix + (i % cols) * (cw + cg), y + (i / cols) * (gh + rg), cw, gh}, clipText(tmp, m.radio_rows[i].name, rpx, cw - stationTileW(gh) - S(24)), rpx, m.radio_rows[i].playing, true, ICON_NONE, ST_SEGMENT);
                { const std::string k = stationArtName(m.radio_rows[i].name); widgets_.back().art = k.empty() ? "station-" : k; }   // never empty: every station button gets a tile
            }
            y += ((n + cols - 1) / cols) * (gh + rg) + S(6);
        }
        if (m.radio_rows.empty()) row("No stations", "Put \"Name | https://stream-url\" lines in the stations file, or tap Nearby", {});
        if (m.radio_pages > 1) {          // Previous | Page 1 of 4 | Next, one row, the count in the middle (the rows above are a little shorter so this clears the footer)
            const int bw = S(130);
            add(ID_RADIO_PAGE_PREV, {ix, y, bw, sh}, "Previous", spx, false, m.radio_page > 0, ICON_NONE, ST_SEGMENT);
            add(ID_RADIO_PAGE_NEXT, {ix + iw - bw, y, bw, sh}, "Next", spx, false, m.radio_page + 1 < m.radio_pages, ICON_NONE, ST_SEGMENT);
            pager_label_ = {{ix + bw, y, iw - 2 * bw, sh}, "Page " + std::to_string(m.radio_page + 1) + " of " + std::to_string(m.radio_pages)};
            y += sh + S(8);
        }
        foot_left_ = m.radio_msg; foot_right_ = m.build;
    } else if (screen_ == Screen::Wifi) {
        const bool busy = m.wifi_connecting;
        row("Wi-Fi network", m.wifi_current.empty() ? "Not connected. Tap Connect next to a network." : "Connected to " + m.wifi_current + ".",
            {{ID_WIFI_SCAN, m.wifi_scanning ? "Scanning" : "Scan", m.wifi_scanning, !busy && !m.wifi_scanning}});
        for (size_t i = 0; i < m.wifi_nets.size() && i < 5; ++i) {
            const auto& n = m.wifi_nets[i];
            std::string hint = std::string(n.secured ? "Secured" : "Open") + (n.saved ? "   Saved" : "") + "   Signal " + std::to_string(n.signal) + "%";
            std::vector<std::tuple<int, std::string, bool, bool>> segs;
            if (n.saved && !n.active) segs.push_back({ID_WIFI_FORGET0 + (int)i, "Forget", false, !busy});          // never offered for the connection in use: it could cut the Pi off
            segs.push_back({ID_WIFI_NET0 + (int)i, n.active ? "Connected" : "Connect", n.active, !busy && !n.active});
            row(n.ssid, hint, segs);
        }
        foot_left_ = m.wifi_msg; foot_right_ = m.build;
    } else if (screen_ == Screen::WifiKey) {
        // The password keyboard: three layers (lower, upper, symbols), every printable ASCII character is reachable.
        const int gap = S(8), kh = S(66), kw = (iw - 9 * gap) / 10;
        key_field_ = {ix, y, iw, S(64)}; y += S(64) + S(14);
        static const char* L0[] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm"};
        static const char* L1[] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM"};
        static const char* L2[] = {"!@#$%^&*()", "-_=+[]{}\\|", ";:'\",.<>/?", "`~"};
        const char** L = m.wifi_layer == 2 ? L2 : m.wifi_layer == 1 ? L1 : L0;
        auto key = [&](int x, int ky, int w, const std::string& s) { add(ID_KEY0 + (unsigned char)s[0], {x, ky, w, kh}, s, S(30), false, true, ICON_NONE, ST_SEGMENT); };
        for (int r = 0; r < 3; ++r) {
            const int n = (int)std::strlen(L[r]), x0 = ix + (iw - (n * kw + (n - 1) * gap)) / 2;
            for (int k = 0; k < n; ++k) key(x0 + k * (kw + gap), y, kw, std::string(1, L[r][k]));
            y += kh + gap;
        }
        {   // row 4: Shift (not on the symbol layer), the letters, Backspace
            const int wide = kw * 3 / 2, n = (int)std::strlen(L[3]), tw = (m.wifi_layer == 2 ? 0 : wide + gap) + n * kw + (n - 1) * gap + gap + wide;
            int x = ix + (iw - tw) / 2;
            if (m.wifi_layer != 2) { add(ID_KEY_SHIFT, {x, y, wide, kh}, "Shift", S(22), m.wifi_layer == 1, true, ICON_NONE, ST_SEGMENT); x += wide + gap; }
            for (int k = 0; k < n; ++k) { key(x, y, kw, std::string(1, L[3][k])); x += kw + gap; }
            add(ID_KEY_BKSP, {x, y, wide, kh}, "Delete", S(22), false, true, ICON_NONE, ST_SEGMENT);
            y += kh + gap;
        }
        {   // row 5: ?123 / abc, Show, Space, Connect
            const int wide = kw * 3 / 2, go = kw * 5 / 2, sp = iw - 2 * wide - go - 3 * gap;
            int x = ix;
            add(ID_KEY_SYM, {x, y, wide, kh}, m.wifi_layer == 2 ? "abc" : "?123", S(22), m.wifi_layer == 2, true, ICON_NONE, ST_SEGMENT); x += wide + gap;
            add(ID_KEY_SHOW, {x, y, wide, kh}, m.wifi_show ? "Hide" : "Show", S(22), m.wifi_show, true, ICON_NONE, ST_SEGMENT); x += wide + gap;
            add(ID_KEY0 + ' ', {x, y, sp, kh}, "space", S(22), false, true, ICON_NONE, ST_SEGMENT); x += sp + gap;
            add(ID_KEY_GO, {x, y, go, kh}, "Connect", S(26), m.wifi_pw_ok, m.wifi_pw_ok, ICON_NONE, ST_SEGMENT);
        }
        foot_left_ = m.wifi_pw_ok ? "" : "A Wi-Fi password has at least 8 characters."; foot_right_ = m.build;
    } else if (screen_ == Screen::ObdPair) {
        const bool have = !m.obd_current.empty();
        row("OBD-II adapter", have ? "Using " + m.obd_current + ". Press the button on the adapter and scan to change it." : "None paired yet. Press the button on the adapter, then tap Scan.",
            {{ID_OBD_SCAN, m.obd_scanning ? "Stop" : "Scan", m.obd_scanning, !m.obd_pairing && !m.obd_fixed}, {ID_OBD_FORGET, "Forget", false, have && !m.obd_pairing && !m.obd_fixed}});
        for (size_t i = 0; i < m.obd_devs.size() && i < 5; ++i) {
            const auto& d = m.obd_devs[i];
            std::string hint = d.addr; if (d.rssi) hint += "   " + std::to_string(d.rssi) + " dBm";
            row(d.name.empty() ? d.addr : d.name, hint, {{ID_OBD_DEV0 + (int)i, d.addr == m.obd_current ? "Paired" : "Pair", d.addr == m.obd_current, !m.obd_pairing && !m.obd_fixed}});
        }
        foot_left_ = m.obd_fixed ? "The adapter is set by obd_port in the config file." : m.obd_msg; foot_right_ = m.build;
    } else {
        section("OVERRIDES (SENT TO THE PHONE)");
        row("Gear", "", {{ID_DBG_GEAR_T, "Vehicle", p.dbg_gear == 0, true}, {ID_DBG_GEAR_P, "Park", p.dbg_gear == 1, true}, {ID_DBG_GEAR_R, "Reverse", p.dbg_gear == 2, true}, {ID_DBG_GEAR_D, "Drive", p.dbg_gear == 3, true}});
#ifdef AA_BRIDGE_DEBUG_SENSORS
        row("Driving status", "", {{ID_DBG_DRV_T, "Vehicle", p.dbg_driving == 0, true}, {ID_DBG_DRV_PARKED, "Parked", p.dbg_driving == 1, true}, {ID_DBG_DRV_MOVING, "Moving", p.dbg_driving == 2, true}});
#endif
        row("Night mode", "", {{ID_DBG_NIGHT_T, "Vehicle", p.dbg_night == 0, true}, {ID_DBG_NIGHT_DAY, "Day", p.dbg_night == 1, true}, {ID_DBG_NIGHT_NIGHT, "Night", p.dbg_night == 2, true}});
        section("EXPERIMENTS");
        row("Split divider drag", "Drag the line between the panes", {{ID_DBG_SPLITDRAG_OFF, "Off", !p.split_drag, true}, {ID_DBG_SPLITDRAG_ON, "On", p.split_drag, true}});
        section("VEHICLE REPORTS");
        readout_ = {ix, y, iw, S(24) * 4 + S(12)}; y += readout_.h + S(8);
        section("RECOVERY");
        {   // Reboot Pi | Restart bridge, right-aligned; first tap arms ("Tap again" for 3 s), second fires
            int right = ix + iw;
            std::vector<std::pair<int, std::string>> bs = {{ID_DBG_RESTART, armed(ID_DBG_RESTART) ? "Tap again" : "Restart bridge"}, {ID_DBG_REBOOT, armed(ID_DBG_REBOOT) ? "Tap again" : "Reboot Pi"}};
            for (auto& b : bs) { const int w = std::max(S(120), tmp.textWidth(b.second, spx) + S(36)); right -= w; add(b.first, {right, y, w, sh}, b.second, spx, armed(b.first), true, ICON_NONE, ST_SEGMENT); right -= S(8); }
            y += sh + S(8);
        }
        foot_left_ = "Tap a recovery button twice within 3 s. Android Auto returns by itself."; foot_right_ = m.build;
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------------------------------------------------------
// All icons are drawn from fractions of a square box, so one routine serves the 36 px window buttons and the 60 px pill buttons alike.
void Menu::drawIcon(Canvas& c, int icon, const Rect& area, Color fg, double alpha) {
    const int u = std::min(area.w, area.h);
    const double ox = area.x + (area.w - u) / 2.0, oy = area.y + (area.h - u) / 2.0;
    auto X = [&](double f) { return ox + f * u; };
    auto Y = [&](double f) { return oy + f * u; };
    auto R = [&](double fx, double fy, double fw, double fh) { return Rect{(int)std::lround(X(fx)), (int)std::lround(Y(fy)), std::max(1, (int)std::lround(fw * u)), std::max(1, (int)std::lround(fh * u))}; };
    const Color col = fg.withAlpha(alpha);
    const double t = std::max(2.0, u * 0.085);
    {   // the icon set (Material Design Icons, alpha masks): everything but the Android Auto mark
        const char* nm = icon == ICON_CAM ? "videocam" : icon == ICON_PIP ? "picture_in_picture_alt" : icon == ICON_SPLIT ? "splitscreen" : icon == ICON_GEAR ? "settings"
            : icon == ICON_MAX ? "fullscreen" : icon == ICON_CLOSE ? "close" : icon == ICON_FIT ? "fit_screen" : icon == ICON_FILL ? "zoom_out_map" : icon == ICON_MIRROR ? "flip"
            : icon == ICON_FLIP ? "flip_vertical" : icon == ICON_RESET ? "settings_backup_restore" : icon == ICON_ZONE ? "crop" : icon == ICON_PRECOND ? "battery_charging_full" : nullptr;
        if (const IconMask* mk = nm ? iconMask(nm) : nullptr) {
            const int side = (int)std::lround(u * (icon == ICON_CLOSE ? 0.78 : 0.92));   // the 24-px grid has its own padding; the X is drawn a little smaller
            c.drawMask(mk->a, mk->w, mk->h, {(int)std::lround(ox + (u - side) / 2.0), (int)std::lround(oy + (u - side) / 2.0), side, side}, col);
            return;
        }
    }
    switch (icon) {
    case ICON_AA:      // navigation arrow (the Android Auto mark)
        c.fillTriangle(X(0.5), Y(0.14), X(0.16), Y(0.84), X(0.5), Y(0.66), col);
        c.fillTriangle(X(0.5), Y(0.14), X(0.84), Y(0.84), X(0.5), Y(0.66), col.withAlpha(alpha * 0.72));
        break;
    case ICON_CAM:
        c.fillRoundRect(R(0.10, 0.30, 0.54, 0.40), u * 0.07, col);
        c.fillTriangle(X(0.68), Y(0.50), X(0.90), Y(0.32), X(0.90), Y(0.68), col);
        break;
    case ICON_PIP:
        c.strokeRoundRect(R(0.10, 0.22, 0.80, 0.56), u * 0.08, t, col);
        c.fillRoundRect(R(0.50, 0.46, 0.32, 0.24), u * 0.04, col);
        break;
    case ICON_SPLIT:   // stacked: phone on top, camera below
        c.strokeRoundRect(R(0.10, 0.18, 0.80, 0.64), u * 0.08, t, col);
        c.fillRoundRect(R(0.16, 0.485, 0.68, 0.035), 1, col);
        break;
    case ICON_GEAR: {  // cog: a ring (outer 0.32, hole 0.16) with eight SQUARE teeth (rotated rectangles) outside it
        const double cx = X(0.5), cy = Y(0.5), ro = 0.32 * u, ri = 0.16 * u;
        for (int k = 0; k < 8; ++k) {
            const double a = k * M_PI / 4 + M_PI / 8, dx = std::cos(a), dy = std::sin(a), px = -dy, py = dx, r0 = 0.24 * u, r1 = 0.45 * u, hw = 0.085 * u;
            const double ax = cx + dx * r0 + px * hw, ay = cy + dy * r0 + py * hw, bx = cx + dx * r0 - px * hw, by = cy + dy * r0 - py * hw;
            const double ex = cx + dx * r1 + px * hw, ey = cy + dy * r1 + py * hw, fx = cx + dx * r1 - px * hw, fy = cy + dy * r1 - py * hw;
            c.fillTriangle(ax, ay, bx, by, ex, ey, col); c.fillTriangle(bx, by, fx, fy, ex, ey, col);
        }
        c.strokeRoundRect({(int)std::lround(cx - ro), (int)std::lround(cy - ro), (int)std::lround(2 * ro), (int)std::lround(2 * ro)}, ro, ro - ri, col);   // stroke lies inside the rect
        break; }
    case ICON_MIN: {   // four corner brackets pointing inward (leave full screen)
        const double a = 0.20, b = 0.46, k = 0.08;
        for (int sx = 0; sx < 2; ++sx) for (int sy = 0; sy < 2; ++sy) {
            const double x0 = sx ? 1 - b : b, y0 = sy ? 1 - b : b, lx = (b - a) * (sx ? 1 : -1), ly = (b - a) * (sy ? 1 : -1);
            c.fillRoundRect(R(std::min(x0, x0 + lx), sy ? y0 : y0 - k, std::abs(lx), k), 1, col);
            c.fillRoundRect(R(sx ? x0 : x0 - k, std::min(y0, y0 + ly), k, std::abs(ly)), 1, col);
        }
        break; }
    case ICON_MAX: {   // four corner brackets
        const double a = 0.20, b = 0.46, k = 0.08;
        for (int sx = 0; sx < 2; ++sx) for (int sy = 0; sy < 2; ++sy) {
            const double x0 = sx ? 1 - a : a, y0 = sy ? 1 - a : a, dx = sx ? -1 : 1, dy = sy ? -1 : 1;
            const double lx = (b - a) * dx, ly = (b - a) * dy;
            c.fillRoundRect(R(std::min(x0, x0 + lx), sy ? y0 - k : y0, std::abs(lx), k), 1, col);
            c.fillRoundRect(R(sx ? x0 - k : x0, std::min(y0, y0 + ly), k, std::abs(ly)), 1, col);
        }
        break; }
    case ICON_CLOSE:
        c.line(X(0.28), Y(0.28), X(0.72), Y(0.72), t * 1.25, col);
        c.line(X(0.72), Y(0.28), X(0.28), Y(0.72), t * 1.25, col);
        break;
    case ICON_FIT:     // whole picture inside the window
        c.strokeRoundRect(R(0.08, 0.20, 0.84, 0.60), u * 0.06, t, col);
        c.fillRoundRect(R(0.30, 0.34, 0.40, 0.32), u * 0.04, col);
        break;
    case ICON_FILL:    // picture covers the window: frame with arrows pushing out of all four corners
        c.strokeRoundRect(R(0.22, 0.26, 0.56, 0.48), u * 0.06, t, col);
        for (int sx = 0; sx < 2; ++sx) for (int sy = 0; sy < 2; ++sy) {
            const double x0 = sx ? 0.74 : 0.26, y0 = sy ? 0.70 : 0.30, x1 = sx ? 0.92 : 0.08, y1 = sy ? 0.92 : 0.08;
            c.line(X(x0), Y(y0), X(x1), Y(y1), t, col);
            c.line(X(x1), Y(y1), X(sx ? x1 - 0.12 : x1 + 0.12), Y(y1), t, col); c.line(X(x1), Y(y1), X(x1), Y(sy ? y1 - 0.12 : y1 + 0.12), t, col);
        }
        break;
    case ICON_RESET: { // circular arrow (back to the start)
        const double cx = X(0.5), cy = Y(0.52), r = 0.30 * u;
        for (int k = 0; k < 26; ++k) { const double a0 = -2.0 + k * 0.19, a1 = a0 + 0.2; c.line(cx + std::cos(a0) * r, cy + std::sin(a0) * r, cx + std::cos(a1) * r, cy + std::sin(a1) * r, t, col); }
        c.fillTriangle(cx + std::cos(-2.0) * r - 0.13 * u, cy + std::sin(-2.0) * r - 0.02 * u, cx + std::cos(-2.0) * r + 0.10 * u, cy + std::sin(-2.0) * r - 0.14 * u, cx + std::cos(-2.0) * r + 0.06 * u, cy + std::sin(-2.0) * r + 0.12 * u, col);
        break; }
    case ICON_MIRROR:  // left-right
        c.fillTriangle(X(0.10), Y(0.28), X(0.10), Y(0.72), X(0.42), Y(0.50), col);
        c.fillTriangle(X(0.90), Y(0.28), X(0.90), Y(0.72), X(0.58), Y(0.50), col.withAlpha(alpha * 0.5));
        for (int k = 0; k < 4; ++k) c.fillRoundRect(R(0.485, 0.12 + k * 0.24, 0.03, 0.14), 1, col);
        break;
    case ICON_FLIP:    // up-down
        c.fillTriangle(X(0.28), Y(0.10), X(0.72), Y(0.10), X(0.50), Y(0.42), col);
        c.fillTriangle(X(0.28), Y(0.90), X(0.72), Y(0.90), X(0.50), Y(0.58), col.withAlpha(alpha * 0.5));
        for (int k = 0; k < 4; ++k) c.fillRoundRect(R(0.12 + k * 0.24, 0.485, 0.14, 0.03), 1, col);
        break;
    case ICON_ZOOM: {  // magnifier
        const double cx = X(0.43), cy = Y(0.43), r = 0.26 * u;
        c.strokeRoundRect({(int)(cx - r), (int)(cy - r), (int)(2 * r), (int)(2 * r)}, r, t * 1.1, col);
        c.line(X(0.63), Y(0.63), X(0.88), Y(0.88), t * 1.3, col);
        break; }
    case ICON_ENERGY: {    // lightning bolt (two triangles), hand-drawn: no Material mask in the icon set
        c.fillTriangle(X(0.58), Y(0.10), X(0.26), Y(0.56), X(0.50), Y(0.56), col);
        c.fillTriangle(X(0.42), Y(0.90), X(0.74), Y(0.44), X(0.50), Y(0.44), col);
        c.fillTriangle(X(0.26), Y(0.56), X(0.50), Y(0.56), X(0.50), Y(0.44), col);
        c.fillTriangle(X(0.50), Y(0.44), X(0.74), Y(0.44), X(0.50), Y(0.56), col);
        break; }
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
    case ICON_PRECOND: {   // battery with a bolt
        c.strokeRoundRect(R(0.10, 0.28, 0.72, 0.44), u * 0.08, t, col);
        c.fillRoundRect(R(0.84, 0.42, 0.07, 0.16), u * 0.02, col);
        c.fillTriangle(X(0.56), Y(0.33), X(0.31), Y(0.55), X(0.50), Y(0.55), col);
        c.fillTriangle(X(0.44), Y(0.45), X(0.66), Y(0.45), X(0.40), Y(0.68), col);
        break; }
    case ICON_ZONE: {  // crop frame with corner handles
        c.strokeRoundRect(R(0.20, 0.24, 0.60, 0.52), u * 0.02, std::max(1.5, t * 0.6), col);
        for (int sx = 0; sx < 2; ++sx) for (int sy = 0; sy < 2; ++sy) c.fillRoundRect(R(sx ? 0.74 : 0.14, sy ? 0.70 : 0.18, 0.12, 0.12), u * 0.02, col);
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
    if (w.id == ID_SPLIT_HANDLE) {                                            // the divider grip: a short bar on the pane boundary (the hit band is much taller)
        const int gw = S(96), gh = S(8), cy = w.r.y + w.r.h / 2;
        c.fillRoundRect({(w.r.x + w.r.w - gw) / 2 - S(6), cy - gh / 2 - S(6), gw + S(12), gh + S(12)}, S(10), kPaneBg);
        c.fillRoundRect({(w.r.x + w.r.w - gw) / 2, cy - gh / 2, gw, gh}, gh / 2, w.selected ? kAccent : kText.withAlpha(0.85));
        return;
    }
    const bool pressed = pressed_ == w.id;
    switch (w.style) {
    case ST_PILL: {
        const bool warm = w.id == ID_PRECOND && w.selected;            // preconditioning ON: solid warm fill, impossible to miss; OFF: plain dim icon
        Color bg = warm ? kWarm : w.selected ? kAccent : pressed ? kPillSel : Color{0, 0, 0, 0};
        if (bg.a) c.fillRoundRect(w.r, S(16), bg);
        drawIcon(c, w.icon, {w.r.x + S(10), w.r.y + S(8), w.r.w - S(20), w.r.h - S(16)}, warm ? Color{20, 12, 0, 255} : w.selected ? Color{255, 255, 255, 255} : kIcon, w.enabled ? (w.id == ID_PRECOND && !w.selected ? 0.8 : 1.0) : 0.4);
        break; }
    case ST_PANE: {
        c.fillRoundRect(w.r, S(10), pressed ? Color{46, 52, 66, 225} : kPaneBg);
        drawIcon(c, w.icon, {w.r.x + w.r.w / 8, w.r.y + w.r.h / 8, w.r.w * 3 / 4, w.r.h * 3 / 4}, kText, 1.0);
        break; }
    case ST_CHIP: {
        Color bg = !w.enabled ? kBtnOff.withAlpha(0.85) : w.selected ? kAccent : pressed ? kBtnPress : kChip;
        const Color fg = w.selected ? Color{255, 255, 255, 255} : w.enabled ? kText : kOff;
        c.fillRoundRect(w.r, S(16), bg);
        c.strokeRoundRect(w.r, S(16), std::max(1, S(2)), w.selected ? kAccent : kPillBorder);
        const int ih = w.r.h * 54 / 100;
        drawIcon(c, w.icon, {w.r.x, w.r.y + S(6), w.r.w, ih}, fg, 1.0);
        c.textCentered({w.r.x, w.r.y + w.r.h - S(26), w.r.w, S(22)}, w.label, w.px, fg);
        if (w.id == ID_CAM_FIT || w.id == ID_CAM_MIRROR || w.id == ID_CAM_FLIP)        // toggles carry a state dot: lit when on
            c.fillRoundRect({w.r.x + w.r.w - S(16), w.r.y + S(8), S(8), S(8)}, S(4), w.selected ? Color{255, 255, 255, 255} : kDim.withAlpha(0.6));
        break; }
    default: {
        Color bg = !w.enabled ? kBtnOff : w.selected ? kAccent : (pressed ? kBtnPress : kBtn);
        Color fg = !w.enabled ? kOff : kText;
        c.fillRoundRect(w.r, w.style == ST_SEGMENT ? S(12) : S(18), bg);
        if (w.icon != ICON_NONE) drawIcon(c, w.icon, {w.r.x + w.r.w / 5, w.r.y + w.r.h / 5, w.r.w * 3 / 5, w.r.h * 3 / 5}, fg, 1.0);
        else if (!w.art.empty()) {                                                      // a station button: its logo (or a placeholder) at the left, the name after it, the same place every time
            const int sz = w.r.h - S(12), tw = stationTileW(w.r.h), tx = w.r.x + S(6);
            drawStationTile(c, w.art, {tx, w.r.y + S(6), tw, sz}, S(4), kPaneBg);
            c.textCentered({tx + tw + S(6), w.r.y, w.r.x + w.r.w - (tx + tw + S(6)) - S(6), w.r.h}, w.label, w.px, fg);
        } else c.textCentered(w.r, w.label, w.px, fg);
    } }
}

// Panes that are wanted by the layout but have no live source show their artwork; live panes above them punch a hole (the overlay sits on top of video).
// ---------------------------------------------------------------------------------------------------------------------------------------------
// Energy page (Mode::Energy, beta): opaque, device-owned. Two large readouts on top (live power, 30 s efficiency), then a fixed-type list of rows in
// priority order; the list simply shows as many rows as fit (a smaller window later = fewer rows, same type size). Stale values are dashes.
void Menu::drawEnergyPage(Canvas& c, const Model& m) {
    Color pageBg = kPanel; pageBg.a = 255;                              // opaque, in the current theme: text colours follow the palette, so a hard-coded black page made day-mode values unreadable
    c.fillRoundRect({0, 0, W_, H_}, 0, pageBg);
    const int stripw = handleRect(W_, H_).w + S(16);                    // keep clear of the right-edge pill
    const int mg = S(28), cw = W_ - stripw - 2 * mg;
    int y = S(24) + (m.energy_tabs.empty() ? 0 : S(56) + S(18));          // the tab strip sits above the tiles
    // two big tiles (a Trips detail uses shorter ones: its statistics need the room)
    const bool det = m.trip_detail, compact = det || m.energy_tab == 2;       // the Trips tab (list and detail alike) has the same shorter tiles: the same numbers look the same in both
    const int th = compact ? S(kTripTileH) : S(150), tw = (cw - S(16)) / 2;
    auto tile = [&](int x, const std::string& big, const std::string& label, bool accent) {
        c.fillRoundRect({x, y, tw, th}, S(18), kPaneBg);
        c.strokeRoundRect({x, y, tw, th}, S(18), std::max(1, S(2)), kPillBorder);
        c.text(x + S(20), y + S(26), label, S(22), kDim, Font::Regular);
        int px = compact ? S(60) : S(84); while (px > S(18) && c.textWidth(big, px) > tw - S(40)) px -= S(2);   // "+12.3 kW" during regen ran off the tile at one fixed fallback size (ui62a)
        c.text(x + S(20), y + th - (compact ? S(40) : S(58)), big, px, accent ? kAccent : kText);
    };
    tile(mg, m.energy_big_a, m.energy_big_a_label, false);
    tile(mg + tw + S(16), m.energy_big_b, m.energy_big_b_label, m.energy_big_b == "regen");
    y += th + (compact ? S(kTripTileGap) : S(18));
    if ((m.phone_media || m.radio_phase != 0) && m.energy_tab == 0 && !m.trip_detail) {   // Drive tab: what plays (the phone or a station), with its transport (the buttons come from build())
        const Rect b = mediaStripRect();
        drawRadioPane(c, m, b, S(18), 0);                                                                    // the slim pane's layout, here in the Drive tab's strip
        c.strokeRoundRect(b, S(18), std::max(1, S(2)), kPillBorder);
        y += b.h + S(14);
    }
    if (m.energy_tab == 2 && !m.trip_detail) {                           // Trips list: one full-width row per record, then the paging buttons
        const int trh = S(56);
        bool twoLine = false;                                                                      // one layout for the whole list: two lines for every row if any row will not fit on one
        for (size_t i = 0; i < m.trip_rows.size() && i < 6; ++i) if (c.textWidth(m.trip_rows[i].title, S(24)) + S(24) + c.textWidth(m.trip_rows[i].summary, S(18), Font::Regular) > cw - S(20)) twoLine = true;
        for (size_t i = 0; i < m.trip_rows.size() && i < 6; ++i) {
            const auto& tr = m.trip_rows[i]; const int ry = y + (int)i * trh;
            c.fillRoundRect({mg, ry + trh - std::max(1, S(1)) - S(4), cw, std::max(1, S(1))}, 0, kPillBorder);
            const Color tc = tr.level == 1 ? kAccent : kText, sc = tr.level == 2 ? kWarm : tr.level == 1 ? kAccent : kText;
            c.fillRoundRect({mg, ry + S(10), S(6), trh - S(28)}, S(3), tr.kind == 1 ? kAccent : kDim);          // the bar's colour tells a charge from a trip
            const std::string& title = tr.title; const int avail = cw - S(20), gap = S(24);
            int tpx = S(24), spx = S(26);
            while (spx > S(18) && c.textWidth(title, tpx) + gap + c.textWidth(tr.summary, spx, Font::Regular) > avail) spx -= S(2);
            if (!twoLine) {                                                                       // fits side by side: title left, summary right
                c.text(mg + S(20), ry + trh / 2 - S(2), title, tpx, tc);
                c.text(mg + cw - c.textWidth(tr.summary, spx, Font::Regular), ry + trh / 2 - S(2), tr.summary, spx, sc, Font::Regular);
            } else {                                                                              // a narrow window: the summary goes on a second line under the title
                tpx = S(22); spx = S(19);
                while (spx > S(14) && c.textWidth(tr.summary, spx, Font::Regular) > avail) spx -= S(1);
                c.text(mg + S(20), ry + S(17), title, tpx, tc);
                c.text(mg + S(20), ry + S(40), tr.summary, spx, sc, Font::Regular);
            }
        }
        if (m.trip_rows.empty()) c.text(mg, y + S(30), "No trips or charges recorded yet", S(26), kDim, Font::Regular);
        if (m.trip_pages > 1) { const std::string pg = "Page " + std::to_string(m.trip_page + 1) + " / " + std::to_string(m.trip_pages); c.text(mg, H_ - S(120) + S(26), pg, S(22), kDim, Font::Regular); }
        c.text(mg, H_ - S(28), m.energy_link, S(18), kDim, Font::Regular);
        if (!m.build.empty()) { const int bw = c.textWidth(m.build, S(18), Font::Regular); c.text(mg + cw - bw, H_ - S(28), m.build, S(18), kDim, Font::Regular); }
        return;
    }
    // GPS track mini-map (trip detail): the polyline fitted into a box on the right, start and end marked
    int rows_cw = cw;
    if (m.trip_detail && (m.trip_track.size() >= 2 || !m.trip_map_note.empty())) {      // a trip's detail always has the map's place (a note says why when there is none)
        rows_cw = cw * 55 / 100;
        const Rect box{mg + rows_cw + S(24), y, cw - rows_cw - S(24), H_ - S(130) - y};
        c.fillRoundRect(box, S(18), kPaneBg); c.strokeRoundRect(box, S(18), std::max(1, S(2)), kPillBorder);
        if (m.trip_track.size() < 2) {                                                   // the note wraps at spaces to the box (a narrow window is far narrower than the sentence)
            std::vector<std::string> lines; std::string cur; const int maxw = box.w - S(32), px = S(22);
            for (size_t i = 0; i < m.trip_map_note.size();) {
                size_t j = m.trip_map_note.find(' ', i); if (j == std::string::npos) j = m.trip_map_note.size();
                const std::string w = m.trip_map_note.substr(i, j - i), t = cur.empty() ? w : cur + " " + w;
                if (!cur.empty() && c.textWidth(t, px, Font::Regular) > maxw) { lines.push_back(cur); cur = w; } else cur = t;
                i = j + 1;
            }
            if (!cur.empty()) lines.push_back(cur);
            const int lh = S(30), y0 = box.y + (box.h - (int)lines.size() * lh) / 2;
            for (size_t i = 0; i < lines.size(); ++i) c.textCentered({box.x, y0 + (int)i * lh, box.w, lh}, lines[i], px, kDim, Font::Regular);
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
        for (size_t i = 1; i < m.trip_track.size(); ++i) { const auto a = pt(m.trip_track[i - 1]), b = pt(m.trip_track[i]); c.line(a.first, a.second, b.first, b.second, std::max(2.0, (double)S(4)), kAccent); }
        const auto s0 = pt(m.trip_track.front()), s1 = pt(m.trip_track.back());
        c.fillRoundRect({(int)s0.first - S(9), (int)s0.second - S(9), S(18), S(18)}, S(9), kText);
        c.fillRoundRect({(int)s1.first - S(9), (int)s1.second - S(9), S(18), S(18)}, S(9), kWarm);
    }
    // Energy tab graph: one bar per half mile (newest on the right) from a zero line, use above it and regen below it, the 15 mile average as a line, a scale on the
    // left and a legend; empty until the first half mile is driven (and absent without pack power: see trip/Consumption.h)
    if (!m.wh_bars.empty() && m.energy_tab == 0 && H_ - y > S(400)) {
        bool anyNeg = false; for (float b : m.wh_bars) if (b < 0) anyNeg = true;
        std::vector<std::pair<std::string, Color>> legend = {{"15 mi average", kWarm}}; if (anyNeg) legend.push_back({"regen", kAccent});   // right to left
        const Rect box{mg, y, cw, S(190)};
        c.fillRoundRect(box, S(18), kPaneBg); c.strokeRoundRect(box, S(18), std::max(1, S(2)), kPillBorder);
        {   // no title (the page says what it is); a one-line legend, bars are Wh per mile, one per half mile
            int lx = box.x + box.w - S(20); const int ly = box.y + S(26);
            for (const auto& l : legend) { const int tw = c.textWidth(l.first, S(18), Font::Regular); c.text(lx - tw, ly, l.first, S(18), kDim, Font::Regular);
                c.fillRoundRect({lx - tw - S(26), ly - S(7), S(18), S(14)}, S(3), l.second); lx -= tw + S(26) + S(24); }
        }
        float top = 200, neg = 0; for (float b : m.wh_bars) { top = std::max(top, b); neg = std::max(neg, -b); }
        top = std::ceil(top / 100) * 100;                                                                       // the scale steps in 100s so it does not jump every second
        neg = neg > 0 ? std::ceil(std::max(neg, 100.f) / 100) * 100 : 0;
        const int gut = S(64);                                                                                   // left gutter for the scale
        const int gy = S(44); const Rect g{box.x + S(20) + gut, box.y + gy, box.w - S(40) - gut, box.h - gy - S(18)};
        const double span = top + neg; const int y0 = g.y + (int)(g.h * top / span);                             // the zero line
        auto lab = [&](const std::string& t, int ly) { c.text(g.x - S(10) - c.textWidth(t, S(18), Font::Regular), ly, t, S(18), kDim, Font::Regular); };
        const int top_ly = g.y + S(8), bot_ly = g.y + g.h - S(8);
        if (y0 - top_ly >= S(24)) lab(std::to_string((int)top), top_ly);                                          // a label that would sit on the zero label is left out
        lab("0", y0); if (neg > 0 && bot_ly - y0 >= S(24)) lab("-" + std::to_string((int)neg), bot_ly);
        const int n = (int)60, slot = g.w / n, bw = std::max(2, slot - std::max(1, S(2)));
        const int x0 = g.x + g.w - (int)m.wh_bars.size() * slot;
        for (size_t i = 0; i < m.wh_bars.size(); ++i) {
            const float b = m.wh_bars[i]; const int bh = (int)(std::min<float>(std::fabs(b), b < 0 ? (float)neg : top) / span * g.h);
            if (b < 0) c.fillRoundRect({x0 + (int)i * slot, y0, bw, std::max(1, bh)}, 0, kAccent);              // regen: below the line
            else c.fillRoundRect({x0 + (int)i * slot, y0 - bh, bw, std::max(1, bh)}, 0, kText);
        }
        c.fillRoundRect({g.x, y0, g.w, std::max(1, S(1))}, 0, kDim);
        if (m.wh_avg > 0) { const int ly = y0 - (int)(std::min<double>(m.wh_avg, top) / span * g.h); c.fillRoundRect({g.x, ly, g.w, std::max(2, S(3))}, 0, kWarm);
            const std::string t = std::to_string((int)(m.wh_avg + 0.5)); const int tw = c.textWidth(t, S(20), Font::Regular), tx = g.x + g.w - tw;
            const Rect lb{tx - S(8), ly - S(38), tw + S(16), S(28)};                                            // a box behind the number: it sits over the white bars
            c.fillRoundRect(lb, S(8), kPaneBg); c.strokeRoundRect(lb, S(8), std::max(1, S(2)), kWarm);
            c.text(tx, ly - S(24), t, S(20), kWarm, Font::Regular); }
        y += box.h + S(14);
    }
    if (m.truck_on) {                                                    // overhead truck, nose up, in a small box at the upper right; the rows keep the wide column on the left (one font size)
        rows_cw = cw * 68 / 100;
        const Rect box{mg + rows_cw + S(24), y, cw - rows_cw - S(24), std::min(H_ - S(80) - y, S(330))};
        c.fillRoundRect(box, S(18), kPaneBg); c.strokeRoundRect(box, S(18), std::max(1, S(2)), kPillBorder);
        const int L = std::min(box.h - S(90), (int)((box.w - S(60)) / 0.46)), Wd = (int)(L * 0.36);           // body length / width
        const int cx = box.x + box.w / 2, bx = cx - Wd / 2, by = box.y + S(40) + (box.h - S(40) - L) / 2;
        auto R = [&](int x, int yy, int w, int h, int r, Color col) { c.fillRoundRect({x, yy, w, h}, r, col); };
        if (const Bitmap* a = art("truck", Wd * 14 / 10, L)) c.drawImage(a->rgba.data(), a->w, a->h, cx - a->w / 2, by + (L - a->h) / 2);   // photo-style art replaces the drawn body; lamps, port and gear still draw on top
        else {
        const int ww = (int)(L * 0.06), wl = (int)(L * 0.15);                                                // wheels stick out a little at each side
        for (int fy : {(int)(L * 0.17), (int)(L * 0.80)}) { R(bx - ww / 2, by + fy - wl / 2, ww, wl, ww / 3, kDim); R(bx + Wd - ww / 2, by + fy - wl / 2, ww, wl, ww / 3, kDim); }
        R(bx, by, Wd, L, Wd / 6, kPillBorder);                                                               // body
        R(bx + Wd / 12, by + (int)(L * 0.62), Wd - Wd / 6, (int)(L * 0.35), Wd / 20, kPaneBg);               // bed
        R(bx + Wd / 9, by + (int)(L * 0.30), Wd - 2 * Wd / 9, (int)(L * 0.07), Wd / 14, kPaneBg);            // windshield
        R(bx + Wd / 9, by + (int)(L * 0.51), Wd - 2 * Wd / 9, (int)(L * 0.06), Wd / 14, kPaneBg);            // rear glass
        R(bx - Wd / 9, by + (int)(L * 0.32), Wd / 9, (int)(L * 0.05), Wd / 30, kDim); R(bx + Wd, by + (int)(L * 0.32), Wd / 9, (int)(L * 0.05), Wd / 30, kDim);   // mirrors
        }
        const int hw = std::max(S(14), Wd / 4), hh = std::max(S(8), (int)(L * 0.02));
        const Color rev = m.truck_gear == 102 ? kText : kOff;
        R(bx + Wd / 14 + hw / 2, by + L - (int)(L * 0.012) - hh, hw / 2, hh, hh / 2, rev); R(bx + Wd - Wd / 14 - hw, by + L - (int)(L * 0.012) - hh, hw / 2, hh, hh / 2, rev);   // reverse lamps
        const Color port = m.truck_port == 2 ? kAccent : m.truck_port == 1 ? kText : kOff;                   // charge port: front left fender (driver side)
        R(bx - S(3), by + (int)(L * 0.21), S(10), (int)(L * 0.05), S(3), port);
        if (m.truck_gear >= 0) { const char* g = m.truck_gear == 101 ? "P" : m.truck_gear == 102 ? "R" : m.truck_gear == 100 ? "D" : "N"; c.textCentered({bx, by + (int)(L * 0.38), Wd, (int)(L * 0.12)}, g, S(44), kText); }
        if (m.truck_brake == 1) c.textCentered({box.x, box.y + S(6), box.w, S(36)}, "PARKING BRAKE", S(22), kWarm);
    }
    // rows: label left, value+unit right, in two columns when the width allows
    const int rh = det ? S(34) : S(50), cols = rows_cw >= S(820) ? 2 : 1, colw = (rows_cw - (cols - 1) * S(24)) / cols;
    const int lpx = det ? S(21) : S(24), vpx0 = det ? S(25) : S(28), rgap = det ? S(3) : S(6);
    int col = 0, rowy = y;
    for (const auto& r : m.energy_rows) {
        if (rowy + rh > H_ - (m.trip_detail ? S(130) : S(56))) break;    // what does not fit is simply not shown (a detail keeps room for its Back button)
        const int x = mg + col * (colw + S(24));
        c.fillRoundRect({x, rowy + rh - std::max(1, S(1)), colw, std::max(1, S(1))}, 0, kPillBorder);
        const Color vc = r.level < 0 ? kOff : r.level == 1 ? kAccent : r.level == 2 ? kWarm : r.level == 3 ? kDim : kText;     // 3 = raw / undecoded value
        const std::string v = r.level < 0 ? std::string("\xe2\x80\x94") : r.value;        // em dash for stale
        const int uw = r.unit.empty() || r.level < 0 ? 0 : c.textWidth(r.unit, S(18), Font::Regular) + S(6);
        int vpx = vpx0, lp = lpx;
        auto fits = [&] { return c.textWidth(r.label, lp, Font::Regular) + S(24) + uw + c.textWidth(v, vpx) <= colw; };
        while (!fits() && vpx > S(15)) vpx -= S(2);                                              // a long value shrinks until it fits beside its label instead of running over it...
        while (!fits() && lp > S(14)) lp -= S(2);                                                // ...and then the label does, so the two never overlap in a narrow column
        c.text(x, rowy + rh / 2, r.label, lp, kDim, Font::Regular);
        const int vw = c.textWidth(v, vpx);
        c.text(x + colw - uw - vw, rowy + rh / 2, v, vpx, vc);
        if (uw) c.text(x + colw - uw + S(6), rowy + rh / 2 + S(3), r.unit, S(18), kDim, Font::Regular);
        if (++col >= cols) { col = 0; rowy += rh + rgap; }
    }
    c.text(mg, H_ - S(28), m.energy_link, S(18), kDim, Font::Regular);
    if (!m.build.empty()) { const int bw = c.textWidth(m.build, S(18), Font::Regular); c.text(mg + cw - bw, H_ - S(28), m.build, S(18), kDim, Font::Regular); }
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
    Color bg = kPaneBg; bg.a = 255;
    fillPaneBg(c, z, radius, flat, bg);                                                                       // the whole zone at once: its bottom corners follow the window's, nothing spills into the panel above
    if (p.empty()) return;
    if (!(L.camera.live || m.camera)) { c.fillRoundRect(p, 0, Color{12, 14, 18, 255}); const int px = std::clamp(p.h / 8, S(12), S(20)); c.textCentered(p, "No camera", px, kDim); }
    else c.clearRect(p);                                                                                      // the hole the live camera shows through
    c.fillRoundCorners(p, std::clamp(p.h / 12, S(8), S(14)), nullptr, Rect{0, 0, 0, 0}, bg);                // rounded corners on the picture (the live video is square: the zone's colour covers its corners)
}

void Menu::drawDoorStrip(Canvas& c, const Model& m, const Rect& r, int radius) {
    Color bg = kPaneBg; bg.a = 255; fillPaneBg(c, r, radius, 2, bg);
    if (!m.door_have) return;                                                      // nothing reported: an empty strip (the window keeps its size)
    const int pad = std::max(S(6), r.h / 16), tpx = std::clamp(r.h * 34 / 100, S(14), S(22));
    std::string name = m.door_label; if (name.empty()) { name = m.door_name; std::replace(name.begin(), name.end(), '_', ' '); }
    std::string st = m.door_state == "unknown" || m.door_state.empty() ? "unknown" : m.door_state == "working" ? "working" : m.door_state;
    if (m.door_ft > 0) st += "  " + std::to_string(m.door_ft) + " ft";
    const int room = r.w - 2 * pad - std::min(r.w * 40 / 100, S(150)) - S(10);
    const bool moving = m.door_state == "opening" || m.door_state == "closing" || m.door_state == "working";
    c.text(r.x + pad + S(4), r.y + r.h * 36 / 100, clipText(c, name, tpx, room), tpx, kText);
    const int spx = std::max(S(12), tpx * 70 / 100);
    c.text(r.x + pad + S(4), r.y + r.h * 74 / 100, clipText(c, st, spx, room, Font::Regular), spx, moving ? kWarm : m.door_state == "open" ? kAccent : kDim, Font::Regular);
}

void Menu::drawDoorWidget(Canvas& c, const Model& m, const Rect& r) {
    const int pad = std::max(S(8), r.h / 16), tpx = std::clamp(r.h * 17 / 100, S(16), S(24)), spx = std::clamp(r.h * 13 / 100, S(13), S(18));
    c.fillRoundRect({r.x + pad / 2, r.y + pad / 2, r.w - pad, r.h - pad}, S(10), Color{255, 255, 255, 22});
    std::string name = m.door_label; if (name.empty()) { name = m.door_name; std::replace(name.begin(), name.end(), '_', ' '); }
    int npx = tpx; while (npx > S(14) && c.textWidth(name, npx) > r.w - 2 * pad - S(8)) npx -= S(2);        // a long name shrinks to fit before it is cut
    c.text(r.x + pad + S(4), r.y + pad + tpx / 2 + S(2), clipText(c, name, npx, r.w - 2 * pad - S(8)), npx, kText);
    const bool moving = m.door_state == "opening" || m.door_state == "closing" || m.door_state == "working";
    std::string st = m.door_state == "unknown" || m.door_state.empty() ? "state unknown" : m.door_state == "working" ? "working" : m.door_state;
    if (m.door_ft > 0) st += "  " + std::to_string(m.door_ft) + " ft";
    c.text(r.x + pad + S(4), r.y + pad + tpx + S(10) + spx / 2, clipText(c, st, spx, r.w - 2 * pad - S(8), Font::Regular), spx, moving ? kWarm : m.door_state == "open" ? kAccent : kDim, Font::Regular);
}

Rect Menu::doorCard() const {
    const int free = W_ - handleRect(W_, H_).w, w = std::min(S(640), free - S(48)), h = S(88);
    return {(free - w) / 2, S(100), w, h};
}
Rect Menu::doorCancelBtn() const {
    const Rect k = doorCard(); const int bw = S(190);
    return {k.x + k.w - bw - S(10), k.y + S(10), bw, k.h - S(20)};
}
void Menu::drawDoorPrompt(Canvas& c, const Model& m) {
    if (!m.door_on || m.door_text.empty()) return;
    const Rect k = doorCard(), b = doorCancelBtn();
    c.fillRoundRect(k, S(24), kPillBg); c.strokeRoundRect(k, S(24), std::max(1, S(3)), kWarm);
    const int px = S(26);
    c.text(k.x + S(24), k.y + k.h / 2, clipText(c, m.door_text, px, b.x - k.x - S(40)), px, kText);
    for (const auto& w : widgets_) if (w.id == ID_DOOR_CANCEL) drawWidget(c, w);   // after the card: it is drawn over everything else
}

void Menu::drawToast(Canvas& c, const Model& m) {
    if (!m.toast_on || m.toast_text.empty()) return;
    const int th = S(56), pad = S(22), isz = m.toast_icon ? S(28) : 0, gap = isz ? S(12) : 0;
    const int avail = W_ - handleRect(W_, H_).w - S(48);
    std::string txt = m.toast_text;
    int px = S(26); while (px > S(16) && c.textWidth(txt, px, Font::Regular) + 2 * pad + isz + gap > avail) px -= S(2);
    if (c.textWidth(txt, px, Font::Regular) + 2 * pad + isz + gap > avail) {                         // still too long at the smallest size: cut it and add an ellipsis (never run into the strip)
        const int room = avail - 2 * pad - isz - gap;
        while (txt.size() > 1 && c.textWidth(txt + "...", px, Font::Regular) > room) { txt.pop_back(); while (txt.size() > 1 && ((unsigned char)txt.back() & 0xC0) == 0x80) txt.pop_back(); }
        txt += "...";
    }
    const int tw = std::min(avail, c.textWidth(txt, px, Font::Regular) + 2 * pad + isz + gap), x = (W_ - handleRect(W_, H_).w - tw) / 2;
    const int y = m.mode == Mode::Energy ? H_ - S(130) - th : S(28);
    const Rect r{x, y, tw, th};
    const bool fault = m.toast_level >= 2, warn = m.toast_level == 1;
    c.fillRoundRect(r, th / 2, fault ? P_->warnBg : kPillBg);
    c.strokeRoundRect(r, th / 2, std::max(1, S(warn || fault ? 3 : 2)), fault ? P_->warnFg : warn ? kWarm : kPillBorder);
    const Color fg = fault ? P_->warnFg : kText;
    if (isz) {
        const Rect ir{x + pad, y + (th - isz) / 2, isz, isz};
        if (m.toast_icon == 3) { c.fillRoundRect(ir, isz / 2, fault ? P_->warnFg : kWarm); c.textCentered(ir, "!", S(22), Color{255, 255, 255, 255}); }
        else drawIcon(c, m.toast_icon == 2 ? ICON_PRECOND : ICON_ENERGY, ir, kAccent, 1.0);
    }
    c.text(x + pad + isz + gap, y + th / 2, txt, px, fg, Font::Regular);
}

// The pane's opaque background. `flat` squares the corners on the inner edge of a stacked pane (1 = bottom, 2 = top): only the outside of the pair is rounded.
static void fillPaneBg(Canvas& c, const Rect& r, int radius, int flat, Color bg) {
    c.fillRoundRect(r, radius, bg);
    if ((flat & 1) && radius > 0) c.fillRoundRect({r.x, r.y + r.h - radius, r.w, radius}, 0, bg);      // square bottom corners
    if ((flat & 2) && radius > 0) c.fillRoundRect({r.x, r.y, r.w, radius}, 0, bg);                         // square top corners
}

void Menu::drawEnergyPane(Canvas& c, const Model& m, const Rect& r, int radius, int flat, bool four) {
    Color bg = kPaneBg; bg.a = 255;                              // opaque: live Android Auto must not show through the numbers
    fillPaneBg(c, r, radius, flat, bg);
    if (r.h < S(220)) {   // the slim bar: a grid of label-over-value cells (two rows when there is room), as many as fit; the numbers are small but the whole picture is there
        struct Cell { std::string label, value, unit; Color col; };
        std::vector<Cell> cs = {{m.energy_big_a_label, m.energy_big_a, "", kText}, {m.energy_big_b_label, m.energy_big_b, "", m.energy_big_b == "regen" ? kAccent : kText}};
        for (const auto& row : m.energy_rows)
            cs.push_back({row.label, row.level < 0 ? std::string("\xe2\x80\x94") : row.value, row.level < 0 ? std::string() : row.unit,
                          row.level < 0 ? kOff : row.level == 1 ? kAccent : row.level == 2 ? kWarm : row.level == 3 ? kDim : kText});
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
            c.text(x + S(4), y + ch * 28 / 100, clipText(c, cs[i].label, lpx, cw - S(10), Font::Regular), lpx, kDim, Font::Regular);
            const int upx = std::max(S(12), lpx), uw = cs[i].unit.empty() ? 0 : c.textWidth(cs[i].unit, upx, Font::Regular) + S(4);
            int px = maxv; while (px > S(14) && c.textWidth(cs[i].value, px) + uw > cw - S(12)) px -= S(2);
            c.text(x + S(4), y + ch * 72 / 100, cs[i].value, px, cs[i].col);
            if (uw) c.text(x + S(4) + c.textWidth(cs[i].value, px) + S(4), y + ch * 78 / 100, cs[i].unit, upx, kDim, Font::Regular);
        }
        return;
    }
    const int pad = std::max(S(8), r.h / 22), iw = r.w - 2 * pad, gap = pad;
    const int tileh = r.h >= S(260) ? std::min(r.h * 2 / 5, S(150)) : r.h - 2 * pad;     // tall pane: tiles on top, rows below; small pane: the tiles fill it
    const int tw = (iw - gap) / 2;
    const int lpx = std::clamp(tileh / 7, S(11), S(22)), maxbig = std::clamp(tileh * 55 / 100, S(18), S(84));
    auto tile = [&](int x, const std::string& big, const std::string& label, bool accent) {
        c.text(x + pad / 2, r.y + pad + lpx / 2 + S(2), label, lpx, kDim, Font::Regular);
        int px = maxbig; while (px > S(14) && c.textWidth(big, px) > tw - pad) px -= S(2);
        c.text(x + pad / 2, r.y + pad + tileh * 62 / 100, big, px, accent ? kAccent : kText);
    };
    tile(r.x + pad, m.energy_big_a, m.energy_big_a_label, false);
    tile(r.x + pad + tw + gap, m.energy_big_b, m.energy_big_b_label, m.energy_big_b == "regen");
    if (r.h < S(260)) return;
    const int rh = S(36), rpx = S(20), vpx = S(22);
    int y = r.y + pad + tileh + pad;
    for (const auto& row : m.energy_rows) {
        if (y + rh > r.y + r.h - pad) break;                                // what does not fit is simply not shown
        c.fillRoundRect({r.x + pad, y + rh - std::max(1, S(1)), iw, std::max(1, S(1))}, 0, kPillBorder);
        c.text(r.x + pad, y + rh / 2, row.label, rpx, kDim, Font::Regular);
        const Color vc = row.level < 0 ? kOff : row.level == 1 ? kAccent : row.level == 2 ? kWarm : row.level == 3 ? kDim : kText;
        const std::string v = row.level < 0 ? std::string("\xe2\x80\x94") : row.value;
        const int uw = row.unit.empty() || row.level < 0 ? 0 : c.textWidth(row.unit, S(16), Font::Regular) + S(5), vw = c.textWidth(v, vpx);
        c.text(r.x + r.w - pad - uw - vw, y + rh / 2, v, vpx, vc);
        if (uw) c.text(r.x + r.w - pad - uw + S(5), y + rh / 2 + S(2), row.unit, S(16), kDim, Font::Regular);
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

Rect Menu::mediaStripRect() const {
    const int stripw = handleRect(W_, H_).w + S(16), mg = S(28), cw = W_ - stripw - 2 * mg;
    return {mg, S(24) + S(56) + S(18) + S(150) + S(18), cw, S(124)};
}

// The buttons of the window / slim-bar layout: all four where the row is wide enough for finger-sized buttons, else just Play / Pause and Switch; never wider than 96. True = four.
bool Menu::winButtons(const Rect& cr, Rect b[4]) const {
    const RadioWin g = radioWinGeom(cr); const int gap = S(8), four = g.btns.w >= 4 * S(60) + 3 * gap, n = four ? 4 : 2, bw = std::min(S(96), (g.btns.w - (n - 1) * gap) / n);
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
    drawIcon(c, ICON_RADIO, {t.x + t.w / 4, t.y + t.h / 8, t.w / 2, t.h * 3 / 4}, kDim, 1.0);
}

// The phone player's cover, scaled to the tile (kept between frames: the scaling is not free), or a play triangle on a plain tile.
void Menu::drawCover(Canvas& c, const Model& m, const Rect& t, int pad) {
    c.fillRoundRect(t, S(8), kBtn);
    if (!m.pm_art || m.pm_art->w <= 0) { drawIcon(c, ICON_PLAY, {t.x + t.w / 4, t.y + t.h / 4, t.w / 2, t.h / 2}, kDim, 1.0); return; }
    const int mw = t.w - 2 * pad, mh = t.h - 2 * pad;
    if (cover_src_ != m.pm_art.get() || cover_w_ != mw || cover_h_ != mh) { cover_ = scaleFit(*m.pm_art, mw, mh); cover_src_ = m.pm_art.get(); cover_w_ = mw; cover_h_ = mh; }
    if (cover_.w > 0) c.drawImage(cover_.rgba.data(), cover_.w, cover_.h, t.x + (t.w - cover_.w) / 2, t.y + (t.h - cover_.h) / 2);
}

void Menu::drawRadioTile(Canvas& c, const Model& m, const Rect& t) {
    if (m.phone_media) drawCover(c, m, t, std::max(S(3), t.h / 10)); else
    drawStationTile(c, m.radio_name.empty() ? std::string() : stationArtName(m.radio_name), t, std::max(S(3), t.h / 10), kBtn);
    const char* sts = m.phone_media ? (m.pm_state == 2 ? "PHONE" : "PAUSED") : m.radio_phase == 1 ? "CONNECTING" : m.radio_phase == 2 ? "LIVE" : m.radio_phase == 3 ? "NO SIGNAL" : m.radio_paused ? "PAUSED" : "STOPPED";
    int px = std::clamp(t.h * 20 / 100, S(11), S(18)); Canvas tmp(1, 1);
    while (px > S(9) && tmp.textWidth(sts, px) > t.w - S(12)) px -= 1;                                // shrink to fit the tile
    const int bh = px + S(8), by = t.y + t.h - bh - S(3);
    c.fillRoundRect({t.x + S(3), by, t.w - S(6), bh}, bh / 2, Color{0, 0, 0, 190});
    c.textCentered({t.x + S(3), by, t.w - S(6), bh}, sts, px, m.phone_media ? (m.pm_state == 2 ? kAccent : kText) : m.radio_phase == 3 ? kWarm : m.radio_phase == 2 ? kAccent : kText);
}

// The window's layout: logo tile at the left, the name and title above the two buttons (Play / Pause, Switch) in the column beside it. The edge strip would eat a tap, so the
// buttons stay left of it where the window is under it.
Menu::RadioWin Menu::radioWinGeom(const Rect& r) const {
    const int pad = std::max(S(6), r.h / 16), bh = std::clamp(r.h * 30 / 100, S(28), S(44)), tsz = r.h - 2 * pad, by = r.y + r.h - pad - bh;
    const int tw = std::min(tsz * 3 / 2, r.w * 36 / 100), cx = r.x + pad + tw + pad;
    const Rect hr = handleRect(W_, H_);
    const int right = hr.y < by + bh && by < hr.y + hr.h ? std::min(r.x + r.w - pad, hr.x - S(8)) : r.x + r.w - pad;
    RadioWin g; g.tile = {r.x + pad, r.y + pad, tw, tsz}; g.btns = {cx, by, std::max(S(60), right - cx), bh};
    g.text = {cx, r.y + pad, r.x + r.w - pad - cx, by - S(4) - (r.y + pad)};
    return g;
}

void Menu::drawRadioPane(Canvas& c, const Model& m0, const Rect& r, int radius, int flat) {
    Model alt; const Model* mp = &m0;
    if (m0.phone_media) {                                                      // the phone is the source: the same layouts, with its track and artist where the station and its title go
        alt = m0; alt.radio_name = m0.pm_song; alt.radio_phase = 0; alt.radio_msg.clear();
        alt.radio_title = m0.pm_artist.empty() ? m0.pm_album : m0.pm_album.empty() ? m0.pm_artist : m0.pm_artist + "  -  " + m0.pm_album; mp = &alt;
    }
    const Model& m = *mp;
    Color bg = kPaneBg; bg.a = 255;
    fillPaneBg(c, r, radius, flat, bg);
    if (m.mode == Mode::Pip || combo(m) || radioIsBar(r)) {   // the floating window, the combined Split pane and the slim bar: logo tile at the left; name and title above the buttons (see build()) in the column beside it
        RadioWin g = radioWinGeom(r);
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
        c.text(g.text.x, g.text.y + n2 / 2 + S(2), clipText(c, name, n2, g.text.w), n2, kText);
        const std::string line2 = !m.radio_title.empty() ? m.radio_title : m.radio_phase == 3 || m.radio_name.empty() ? (m.radio_msg.empty() && m.radio_name.empty() ? "Tap the logo to choose a station" : m.radio_msg) : "";
        if (!line2.empty()) c.text(g.text.x, g.text.y + n2 + S(6) + tp / 2, clipText(c, line2, tp, g.text.w, Font::Regular), tp, m.radio_title.empty() ? kWarm : kDim, Font::Regular);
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
    c.text(tx, r.y + pad + npx2 / 2, clipText(c, name, npx2, fullw), npx2, kText);
    int y = r.y + pad + npx + S(6) + S(11);
    const std::string line2 = !m.radio_title.empty() ? m.radio_title : m.radio_phase == 3 || m.radio_name.empty() ? (m.radio_msg.empty() && m.radio_name.empty() ? "Tap the logo to choose a station, or Play for the first one" : m.radio_msg) : "";
    int lpx = win ? S(20) : S(18); while (lpx > S(12) && c.textWidth(line2, lpx, Font::Regular) > fullw) lpx -= S(2);
    if (!line2.empty() && y + S(11) < r.y + r.h - bh - pad) c.text(tx, y, clipText(c, line2, lpx, fullw, Font::Regular), lpx, m.radio_title.empty() ? kWarm : kDim, Font::Regular);
}

void Menu::drawPlaceholders(Canvas& c, const Model& m) {
    const Layout& L = m.layout;
    auto paint = [&](const Pane& p, Art a, int radius) {
        if (!p.visible || p.live || p.rect.empty()) return;
        const std::vector<uint8_t>& px = placeholderCover(a, p.rect.w, p.rect.h, radius);
        c.drawImage(px.data(), p.rect.w, p.rect.h, p.rect.x, p.rect.y);
    };
    if (m.split_dragging) return;   // divider drag: nothing is painted for the panes (both video layers are hidden, the plain base shows through); the overlay carries only the
                                    // divider band, so the per-step layer convert and the per-frame blend stay tiny. Art/icons here cost a full-window layer per step (ui49: still laggy).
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
            Color bg = kPaneBg; bg.a = 255; c.fillRoundRect({L.camera.rect.x, cb.energy.y + cb.energy.h, cb.radio.w, L.camera.rect.h - cb.energy.h}, 0, bg);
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

    if (rowsPage()) c.fillRoundRect({0, 0, W_, H_}, 0, Color{0, 0, 0, 255});   // opaque device-owned page
    else if (m.mode == Mode::Energy && screen_ != Screen::ZoneEdit) drawEnergyPage(c, m);                                    // opaque data page under the pill
    else if (screen_ != Screen::ZoneEdit) drawPlaceholders(c, m);

    if (screen_ == Screen::Hidden || screen_ == Screen::Home) {
        const Layout& L = m.layout;
        for (const auto& w : widgets_) if (w.style == ST_PANE || w.style == ST_CHIP || w.id == ID_SPLIT_HANDLE || w.id == ID_PANE_MIN) drawWidget(c, w);
        for (const auto& w : widgets_) if (w.id >= ID_TRIP_PREV && w.id <= ID_TRIP_BACK) drawWidget(c, w);                      // Trips tab paging / back
        for (const auto& w : widgets_) if ((w.id >= ID_MEDIA_PREV && w.id <= ID_MEDIA_SWITCH) || w.id == ID_DOOR_TOGGLE || w.id == ID_DOOR_SKIP) drawWidget(c, w);                    // Radio pane controls (Prev / Play / Next / Fav)
        for (const auto& w : widgets_) if (w.id >= ID_ETAB0 && w.id < ID_ETAB0 + 5) {            // Energy page tabs (+ a dot on the one that has news)
            drawWidget(c, w);
            if (w.id - ID_ETAB0 == m.energy_dot_tab && w.id - ID_ETAB0 != m.energy_tab) c.fillRoundRect({w.r.x + w.r.w - S(26), w.r.y + S(12), S(14), S(14)}, S(7), kAccent);
        }
        if (m.split_dragging && m.split_edge != 0 && !L.split_handle.empty()) {        // edge zone hint while dragging: inside the divider band, left of the grip
            const std::string hint = m.split_edge < 0 ? (m.pane_energy ? "Full Energy" : m.pane_radio ? "Full radio" : "Full camera") : "Full Android Auto";                    // short: it must fit left of the grip inside the band
            const Rect b = L.split_handle; const int hh = std::min(b.h, S(40)), hw = c.textWidth(hint, S(20)) + S(32), hx = std::max(b.x + S(16), (W_ - S(96)) / 2 - S(28) - hw), hy = b.y + (b.h - hh) / 2;
            c.fillRoundRect({hx, hy, hw, hh}, hh / 2, kAccent); c.textCentered({hx, hy, hw, hh}, hint, S(20), Color{255, 255, 255, 255});
        }
        if (now - m.mode_changed_ms < kAwakeMs && !m.split_dragging && (screen_ == Screen::Home || awakeAt(now))) {   // mode toast: what you just switched to
            const char* name = m.mode == Mode::FullAA ? "Android Auto" : m.mode == Mode::FullCam ? "Camera" : m.mode == Mode::Pip ? (m.pane_energy && m.pane_radio ? "Energy + Radio window" : m.pane_energy ? "Energy window" : m.pane_radio ? "Radio window" : "Camera window") : m.mode == Mode::Energy ? "Drive" : "Split";
            const int ic = m.mode == Mode::FullAA ? ICON_AA : m.mode == Mode::FullCam ? ICON_CAM : m.mode == Mode::Pip ? ICON_PIP : m.mode == Mode::Energy ? ICON_ENERGY : ICON_SPLIT;
            const int th = S(44), tw = c.textWidth(name, S(22)) + S(70), tx = (W_ - handleRect(W_, H_).w - tw) / 2;
            Rect tr{tx, H_ - S(90) - th, tw, th};                                                  // bottom centre; over a camera window -> top centre; still covered -> no toast
            if (L.camera.visible && tr.intersects(L.camera.rect)) tr.y = S(40);
            if (!(L.camera.visible && tr.intersects(L.camera.rect))) {
                c.fillRoundRect(tr, th / 2, kPillBg); c.strokeRoundRect(tr, th / 2, std::max(1, S(2)), kPillBorder);
                drawIcon(c, ic, {tr.x + S(12), tr.y + S(8), th - S(16), th - S(16)}, kText, 1.0);
                c.text(tr.x + S(48), tr.y + th / 2, name, S(22), kText);
            }
        }
        drawToast(c, m);                                                              // above the content, below the pill
        drawDoorPrompt(c, m);
        if (pillOpen(m) && !m.split_dragging) {
            const Rect R = pill_;
            c.fillRoundRect({R.x, R.y, R.w + S(30), R.h}, S(28), kPillBg);
            c.strokeRoundRect({R.x, R.y, R.w + S(30), R.h}, S(28), std::max(1, S(2)), kPillBorder);
            for (const auto& d : pill_divs_) c.fillRoundRect(d, 1, kPillBorder);
            for (const auto& w : widgets_) if (w.style == ST_PILL) drawWidget(c, w);
        }
        last_awake_ = awakeAt(now) || screen_ == Screen::Home;
        return;
    }
    if (rowsPage()) {
        c.fillRoundRect(card_, S(30), kPanel);
        c.text(card_.x + S(90), card_.y + S(14) + S(28), screen_ == Screen::Settings ? "Settings" : screen_ == Screen::ObdPair ? "OBD adapter" : screen_ == Screen::Wifi ? "Wi-Fi" : screen_ == Screen::WifiKey ? "Wi-Fi password" : screen_ == Screen::Radio ? "Radio" : "Debug", S(36), kText);
        if (screen_ == Screen::WifiKey) {
            c.fillRoundRect(key_field_, S(14), P_->readout);
            const std::string t = m.wifi_pw_text.empty() ? "Password for " + m.wifi_target : m.wifi_pw_text;
            c.text(key_field_.x + S(18), key_field_.y + key_field_.h / 2, t, S(28), m.wifi_pw_text.empty() ? kDim : kText, Font::Regular);
        }
        const int ix = card_.x + S(30), iw = card_.w - 2 * S(30);
        for (size_t i = 0; i < rows_.size(); ++i) {
            const RowSpec& r = rows_[i];
            if (i) c.fillRoundRect({ix, r.y, iw, std::max(1, S(1))}, 0, P_->line);                    // separator between rows
            const bool hint2 = !r.hint.empty() && c.textWidth(r.hint, S(15), Font::Regular) > r.hintW;
            const int textH = S(26) + (r.hint.empty() ? 0 : (hint2 ? 2 : 1) * S(20));
            const int ty = r.wide ? r.y + S(4) : r.y + (r.h - textH) / 2;
            c.text(ix, ty + S(13), r.label, S(22), kText, Font::Regular);
            if (!r.hint.empty()) {
                if (!hint2) c.text(ix, ty + S(26) + S(10), r.hint, S(15), kDim, Font::Regular);
                else {   // wrap once at the last space that fits
                    const int maxw = r.hintW; size_t cut = r.hint.size();
                    while (cut > 0 && c.textWidth(r.hint.substr(0, cut), S(15), Font::Regular) > maxw) { cut = r.hint.rfind(' ', cut - 1); if (cut == std::string::npos) { cut = 0; break; } }
                    c.text(ix, ty + S(26) + S(10), r.hint.substr(0, cut), S(15), kDim, Font::Regular);
                    c.text(ix, ty + S(26) + S(30), cut < r.hint.size() ? r.hint.substr(cut + 1) : "", S(15), kDim, Font::Regular);
                }
            }
        }
        for (const auto& s : sections_) c.text(s.first.x, s.first.y + s.first.h / 2, s.second, S(16), kDim, Font::Regular);
        if (!pager_label_.second.empty()) c.textCentered(pager_label_.first, pager_label_.second, S(20), kDim, Font::Regular);
        if (!readout_.empty()) {
            c.fillRoundRect(readout_, S(14), P_->readout);
            c.text(readout_.x + S(18), readout_.y + S(12) + S(12), m.truck_line1.empty() ? "no sensor data yet" : m.truck_line1, S(19), kText, Font::Regular);
            c.text(readout_.x + S(18), readout_.y + S(12) + S(36), m.truck_line2, S(19), kText, Font::Regular);
            c.text(readout_.x + S(18), readout_.y + S(12) + S(60), m.info_line, S(19), kText, Font::Regular);
            c.text(readout_.x + S(18), readout_.y + S(12) + S(84), m.stream_line, S(19), kText, Font::Regular);
        }
        {   // footer: status dots (Settings) or the recovery hint (Debug), build tag on the right
            const int fy = card_.y + card_.h - S(36);
            if (screen_ != Screen::Radio) c.fillRoundRect({ix, fy - S(16), iw, std::max(1, S(1))}, 0, P_->line);   // the Radio page has no footer rule: the pager sits just above
            if (screen_ == Screen::Settings) {
                int x = ix;
                struct D { bool ok; std::string t; } ds[3] = {{m.phone, m.phone ? "Phone connected" : "No phone"}, {m.camera, m.camera ? "Camera OK" : "No camera"}, {true, "Vehicle"}};
                for (const auto& d : ds) { c.fillRoundRect({x, fy - S(5), S(10), S(10)}, S(5), d.ok ? Color{56, 193, 114, 255} : Color{240, 173, 78, 255}); c.text(x + S(18), fy, d.t, S(16), kDim, Font::Regular); x += S(18) + c.textWidth(d.t, S(16), Font::Regular) + S(26); }
            } else c.text(ix, fy, foot_left_, S(15), kDim, Font::Regular);
            if (!foot_right_.empty()) c.text(ix + iw - c.textWidth(foot_right_, S(15), Font::Regular), fy, foot_right_, S(15), kDim, Font::Regular);
        }
        for (const auto& w : widgets_) {
            if (w.id == ID_DBG_RESTART || w.id == ID_DBG_REBOOT) {                    // recovery buttons: "careful" tint unless armed (then the accent)
                Widget t = w; drawWidget(c, t);
                if (!w.selected) { c.fillRoundRect(w.r, S(12), P_->warnBg); c.textCentered(w.r, w.label, w.px, P_->warnFg); }
            } else drawWidget(c, w);
        }
        return;
    }
    // ZoneEdit
    const Rect v = m.cam_view;
    const Color dim{0, 0, 0, 150};
    int x0 = zx0_, y0 = zy0_, x1 = zx1_, y1 = zy1_;
    if (!zone_has_) { x0 = v.x; y0 = v.y; x1 = v.x + v.w; y1 = v.y + v.h; }
    c.fillRoundRect({v.x, v.y, v.w, std::max(0, y0 - v.y)}, 0, dim);
    c.fillRoundRect({v.x, y1, v.w, std::max(0, v.y + v.h - y1)}, 0, dim);
    c.fillRoundRect({v.x, y0, std::max(0, x0 - v.x), std::max(0, y1 - y0)}, 0, dim);
    c.fillRoundRect({x1, y0, std::max(0, v.x + v.w - x1), std::max(0, y1 - y0)}, 0, dim);
    c.strokeRoundRect({x0, y0, x1 - x0, y1 - y0}, 0, S(4), kAccent);
    for (int cx : {x0, x1}) for (int cy : {y0, y1}) c.fillRoundRect({cx - S(10), cy - S(10), S(20), S(20)}, S(10), kText);
    std::string hint = zone_has_ ? "Area to keep. Drag again to redraw." : "Drag on the picture to choose the area to keep";
    int hw = c.textWidth(hint, S(26)) + S(40);
    c.fillRoundRect({(W_ - hw) / 2, S(24), hw, S(52)}, S(14), kPanel);
    c.textCentered({(W_ - hw) / 2, S(24), hw, S(52)}, hint, S(26), kText);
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
    auto setMode = [&](Mode md) { it.kind = Intent::SetMode; it.i = (int)md; if (screen_ == Screen::Hidden || screen_ == Screen::Home) screen_ = Screen::Home; };   // the pill stays open a moment
    auto setStart = [&](Mode md) { it.kind = Intent::SetStart; it.i = (int)md; };
    switch (id) {
    case ID_HANDLE: screen_ = Screen::Home; break;
    case ID_SETTINGS: screen_ = Screen::Settings; break;
    case ID_PRECOND: it.kind = Intent::SetPrecond; it.i = m.precond ? 0 : 1; if (screen_ == Screen::Hidden) screen_ = Screen::Home; break;   // the pill stays open a moment so the new state is seen
    case ID_CLOSE: screen_ = Screen::Hidden; break;
    case ID_BACK:
        if (screen_ == Screen::ObdPair) { screen_ = Screen::Settings; it.kind = Intent::CloseObdPair; break; }
        if (screen_ == Screen::WifiKey) { screen_ = Screen::Wifi; it.kind = Intent::WifiKeyCancel; break; }
        if (screen_ == Screen::Wifi) { screen_ = Screen::Settings; it.kind = Intent::CloseWifi; break; }
        screen_ = (screen_ == Screen::Debug) ? Screen::Settings : Screen::Hidden; break;
    case ID_TRIP_ROW0: case ID_TRIP_ROW0 + 1: case ID_TRIP_ROW0 + 2: case ID_TRIP_ROW0 + 3: case ID_TRIP_ROW0 + 4: case ID_TRIP_ROW5: it.kind = Intent::OpenTrip; it.i = id - ID_TRIP_ROW0; break;
    case ID_TRIP_PREV: it.kind = Intent::SetTripPage; it.i = std::max(0, m.trip_page - 1); break;
    case ID_TRIP_NEXT: it.kind = Intent::SetTripPage; it.i = std::min(m.trip_pages - 1, m.trip_page + 1); break;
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
    case ID_DEBUG: screen_ = Screen::Debug; it.kind = Intent::OpenDebug; break;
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
    case ID_RADIO_PAGE_PREV: it.kind = Intent::RadioPage; it.i = std::max(0, m.radio_page - 1); break;
    case ID_RADIO_PAGE_NEXT: it.kind = Intent::RadioPage; it.i = std::min(m.radio_pages - 1, m.radio_page + 1); break;
    case ID_RADIO_ROW0: case ID_RADIO_ROW0 + 1: case ID_RADIO_ROW0 + 2: case ID_RADIO_ROW0 + 3: case ID_RADIO_ROW0 + 4: case ID_RADIO_ROW0 + 5: case ID_RADIO_ROW0 + 6: case ID_RADIO_ROW0 + 7: case ID_RADIO_ROW0 + 8: case ID_RADIO_ROW0 + 9: case ID_RADIO_ROW0 + 10: case ID_RADIO_ROW0 + 11: it.kind = Intent::RadioPlayRow; it.i = id - ID_RADIO_ROW0; break;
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
    case ID_DBG_GEAR_T: case ID_DBG_GEAR_P: case ID_DBG_GEAR_R: case ID_DBG_GEAR_D: it.kind = Intent::SetDbgGear; it.i = id - ID_DBG_GEAR_T; break;
    case ID_DBG_DRV_T: case ID_DBG_DRV_PARKED: case ID_DBG_DRV_MOVING: it.kind = Intent::SetDbgDriving; it.i = id - ID_DBG_DRV_T; break;
    case ID_DBG_NIGHT_T: case ID_DBG_NIGHT_DAY: case ID_DBG_NIGHT_NIGHT: it.kind = Intent::SetDbgNight; it.i = id - ID_DBG_NIGHT_T; break;
    case ID_THEME_AUTO: case ID_THEME_DARK: case ID_THEME_LIGHT: it.kind = Intent::SetTheme; it.i = id - ID_THEME_AUTO; break;
    case ID_DBG_SPLITDRAG_OFF: case ID_DBG_SPLITDRAG_ON: it.kind = Intent::SetSplitDrag; it.i = id - ID_DBG_SPLITDRAG_OFF; break;
    case ID_DBG_RESTART: case ID_DBG_REBOOT: case ID_PHONES_FORGET:
        if (armed(id)) { it.kind = id == ID_DBG_RESTART ? Intent::SysRestart : id == ID_PHONES_FORGET ? Intent::ForgetPhones : Intent::SysReboot; arm_id_ = 0; }
        else { arm_id_ = id; arm_t_ = now_; }                       // first tap: arm (the label becomes "Tap again" for 3 s)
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
    // The pill / window buttons disappear by themselves a few seconds after the last touch (the pill stays in the full-screen camera).
    // Settings / Debug / zone editor never time out.
    if (screen_ == Screen::Home && !fullPage(mode_) && now - last_activity_ > kAwakeMs) { screen_ = Screen::Hidden; changed = true; }
    if (screen_ == Screen::Hidden && !fullPage(mode_) && awakeAt(now) != last_awake_) changed = true;
    if (arm_id_ && now - arm_t_ >= 3000) { arm_id_ = 0; changed = true; }
    return changed;
}

}  // namespace ui
