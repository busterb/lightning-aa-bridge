// Host test for Menu: state machine + rendering.
// g++ -std=c++17 tests/menu_test.cpp src/ui/Menu.cpp src/ui/Gfx.cpp src/ui/FontData.cpp src/ui/Placeholder.cpp src/ui/PlaceholderData.cpp -o menu_test
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "../src/ui/Menu.h"
using namespace ui;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static int W = 1280, H = 720;      // override: menu_test <w> <h>  (the Sync 4 window is 694x720 at 720p, 1042x1080 at 1080p)

static void backdrop(std::vector<uint8_t>& bg) {   // synthetic "Android Auto-ish" backdrop so translucency/legibility can be judged
    bg.assign((size_t)W * H * 3, 0);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        uint8_t* p = &bg[((size_t)y * W + x) * 3];
        p[0] = 30 + x * 40 / W; p[1] = 60 + y * 60 / H; p[2] = 110;
        if (((x / 160) + (y / 120)) % 2 == 0) { p[0] += 18; p[1] += 18; p[2] += 18; }
    }
}
static void save(const char* name, const Canvas& c, std::vector<uint8_t> bg) {
    for (size_t i = 0; i < (size_t)W * H; ++i) {
        double a = c.data()[i * 4 + 3] / 255.0;
        for (int k = 0; k < 3; ++k) bg[i * 3 + k] = (uint8_t)(c.data()[i * 4 + k] * a + bg[i * 3 + k] * (1 - a));
    }
    std::string path = std::string("/tmp/menu-") + name + ".ppm";
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", W, H); std::fwrite(bg.data(), 1, bg.size(), f); std::fclose(f);
}
static const UiButton* findBtn(const Menu& m, int id) { for (auto& b : m.buttons()) if (b.id == id) return &b; return nullptr; }
static int c_at(const Canvas& c, int x, int y, int k) { return c.data()[((size_t)y * c.w() + x) * 4 + k]; }
static uint8_t alphaAt(const Canvas& c, int x, int y) { return c.data()[((size_t)y * c.w() + x) * 4 + 3]; }
static Model mk(Mode mode, bool phone, bool cam, const Prefs& p = Prefs()) {
    Model m; m.mode = mode; m.prefs = p; m.phone = phone; m.camera = cam;
    m.layout = compute(mode, p, W, H, 640, 480, phone, cam);
    m.cam_view = compute(Mode::FullCam, Prefs(), W, H, 640, 480, false, true).camera.rect;
    return m;
}

int main(int argc, char** argv) {
    if (argc > 2) { W = atoi(argv[1]); H = atoi(argv[2]); }
    const double sc = H / 720.0;
    Canvas c(W, H);
    std::vector<uint8_t> bg; backdrop(bg);
    int64_t t = 1000;
    Menu m(W, H);

    // ---- live Android Auto, nobody touched the screen: NOTHING is drawn and nothing is hit-testable (no tab, no pill) ----
    Model aa = mk(Mode::FullAA, true, true);
    m.render(c, aa, t);
    CHECK(m.screen() == Screen::Hidden && !m.needsPanel(aa) && m.buttons().empty());
    CHECK(c.contentBounds().w == 0 || c.contentBounds().h == 0);                    // fully transparent
    save("aa-idle", c, bg);
    CHECK(!m.tick(t + 1000));                                                         // idle stays idle (no redraw churn)

    // ---- any touch anywhere wakes the pill (5 buttons, big targets, inside the right-edge strip); the touch itself still goes to the phone ----
    CHECK(m.noteActivity(t) == true);                                                 // it woke something that needs drawing
    m.render(c, aa, t);
    CHECK(m.pillOpen(aa) && findBtn(m, ID_MODE_AA) && findBtn(m, ID_MODE_CAM) && findBtn(m, ID_MODE_PIP) && findBtn(m, ID_MODE_SPLIT) && findBtn(m, ID_SETTINGS) && m.buttons().size() == 5);
    { Rect hr = handleRect(W, H); for (auto& b : m.buttons()) CHECK(b.rect.w >= 60 * sc - 1 && b.rect.h >= 56 * sc - 1 && b.rect.x >= hr.x && b.rect.y >= hr.y && b.rect.y + b.rect.h <= hr.y + hr.h); }
    CHECK(!m.needsPanel(aa));                                                         // still the cheap edge layer with live AA
    save("aa-pill", c, bg);
    CHECK(m.noteActivity(t + 500) == false);                                          // already awake: no redraw needed
    // touches outside the pill are NOT absorbed: the router sends them on to the phone
    { InputRouter r; r.configure(W, H, W, H, W, H); r.setButtons(m.buttons()); r.setLayout(aa.layout);
      auto hit = r.route(W / 2, H / 2, Action::Down); CHECK(hit.target == Target::Phone); r.route(W / 2, H / 2, Action::Up);
      Rect pb = findBtn(m, ID_MODE_CAM)->rect; hit = r.route(pb.x + 5, pb.y + 5, Action::Down); CHECK(hit.target == Target::Ui && hit.ui_id == ID_MODE_CAM); r.route(pb.x + 5, pb.y + 5, Action::Up); }
    // it disappears by itself a few seconds after the LAST touch (each touch restarts the timer)
    m.noteActivity(t + 2500);
    CHECK(!m.tick(t + 4500));                                                         // 2 s after the last touch: still there
    CHECK(m.tick(t + 7000));                                                          // 4.5 s after: time to redraw without it
    m.render(c, aa, t + 7000); CHECK(m.buttons().empty() && !m.pillOpen(aa));
    // choosing a mode keeps the pill for the usual few seconds, then it goes
    Intent it = m.activate(ID_MODE_SPLIT, aa); CHECK(it.kind == Intent::SetMode && it.i == (int)Mode::Split && m.screen() == Screen::Home);
    m.noteActivity(t + 8000); CHECK(!m.tick(t + 10000)); CHECK(m.tick(t + 13000) && m.screen() == Screen::Hidden);
    // the pill never closes by itself in the full-screen camera; there it is simply always there
    Model cam = mk(Mode::FullCam, true, true);
    m.hide(); m.render(c, cam, t + 100000);                    // nobody touched for ages
    CHECK(m.screen() == Screen::Hidden && m.pillOpen(cam) && findBtn(m, ID_MODE_AA) && !findBtn(m, ID_HANDLE));
    CHECK(!m.tick(t + 160000));
    CHECK(m.needsPanel(cam));
    // no mode is ever greyed out: all five buttons enabled with nothing connected
    { Model none = mk(Mode::FullAA, false, false); m.open(); m.render(c, none, t);
      for (int id : {ID_MODE_AA, ID_MODE_CAM, ID_MODE_PIP, ID_MODE_SPLIT, ID_SETTINGS}) CHECK(m.activate(id, none).kind != Intent::None || id == ID_SETTINGS);
      m.hide(); }

    // ---- placeholders: a wanted pane without a live source shows its art; live panes are left clear ----
    { Model na = mk(Mode::FullAA, false, true); Menu mm(W, H); mm.render(c, na, t);
      CHECK(mm.needsPanel(na) && alphaAt(c, W / 2, H / 2) == 255 && alphaAt(c, 3, 3) == 255);                                         // art covers the whole window
      save("aa-placeholder", c, bg);
      Model la = mk(Mode::FullAA, true, true); mm.render(c, la, t); CHECK(!mm.needsPanel(la) && alphaAt(c, W / 2, H / 2) == 0); }
    { Model nc = mk(Mode::FullCam, true, false); Menu mm(W, H); mm.render(c, nc, t);
      CHECK(alphaAt(c, W / 2, H / 2) == 255);                                                                                         // camera art in the (letterboxed) camera pane
      save("cam-placeholder", c, bg); }
    { Model pc = mk(Mode::Pip, false, true); Menu mm(W, H); mm.render(c, pc, t);                                                      // AA art behind a LIVE camera window
      Rect cr = pc.layout.camera.rect;
      CHECK(alphaAt(c, cr.x + cr.w / 2, cr.y + cr.h / 2) == 0 && alphaAt(c, 20, 20) == 255);                                           // hole where the live camera is
      save("pip-aa-placeholder", c, bg); }
    { Model pn = mk(Mode::Pip, true, false); Menu mm(W, H); mm.render(c, pn, t);                                                      // camera art in the PiP, live phone around it
      Rect cr = pn.layout.camera.rect;
      CHECK(alphaAt(c, cr.x + cr.w / 2, cr.y + cr.h / 2) == 255 && alphaAt(c, 20, 20) == 0 && alphaAt(c, cr.x, cr.y) < 255);        // rounded corner
      save("pip-cam-placeholder", c, bg); }
    { Model sp = mk(Mode::Split, false, false); Menu mm(W, H); mm.render(c, sp, t); save("split-both-placeholders", c, bg);
      Rect pr = sp.layout.phone.rect, cr = sp.layout.camera.rect;
      CHECK(alphaAt(c, pr.x + pr.w / 2, pr.y + pr.h / 2) == 255 && alphaAt(c, cr.x + cr.w / 2, cr.y + cr.h / 2) == 255); }

    // ---- window buttons inside the camera pane: PiP = Max, Close.  Split = PiP, Max, Close. The body takes no taps (router: Camera, ignored) ----
    { Model pip = mk(Mode::Pip, true, true); Menu mm(W, H); mm.render(c, pip, t + 50000); CHECK(!findBtn(mm, ID_PANE_MAX));   // asleep: no buttons
      mm.noteActivity(t); mm.render(c, pip, t); save("pip-live", c, bg);
      Rect cr = pip.layout.camera.rect;
      const UiButton* mx = findBtn(mm, ID_PANE_MAX); const UiButton* cl = findBtn(mm, ID_PANE_CLOSE);
      CHECK(mx && cl && !findBtn(mm, ID_PANE_PIP));
      CHECK(cl->rect.x + cl->rect.w <= cr.x + cr.w && cl->rect.y >= cr.y && mx->rect.x + mx->rect.w <= cl->rect.x && cl->rect.y + cl->rect.h <= cr.y + cr.h);
      CHECK(mm.activate(ID_PANE_MAX, pip).kind == Intent::SetMode && mm.activate(ID_PANE_MAX, pip).i == (int)Mode::FullCam);
      CHECK(mm.activate(ID_PANE_CLOSE, pip).i == (int)Mode::FullAA);                                                                // close -> full-screen Android Auto
      Model sp = mk(Mode::Split, true, true); mm.render(c, sp, t); save("split-live", c, bg);
      CHECK(!findBtn(mm, ID_PANE_PIP) && !findBtn(mm, ID_PANE_MAX) && !findBtn(mm, ID_PANE_CLOSE));                                // split has NO window buttons (user decision 2026-10-17)
      CHECK(!findBtn(mm, ID_SPLIT_HANDLE));                                                                                        // no grab band unless config split_drag
      { Model en = sp; en.split_drag_enabled = true; mm.render(c, en, t); CHECK(findBtn(mm, ID_SPLIT_HANDLE) && findBtn(mm, ID_SPLIT_HANDLE)->rect.w == W); }
      { Model dr = sp; dr.split_drag_enabled = true; dr.split_dragging = true; dr.split_edge = -1; mm.render(c, dr, t); save("split-dragging-top", c, bg);
        dr.split_edge = 0; dr.layout = compute(Mode::Split, dr.prefs, W, H, 1280, 720, true, true); mm.render(c, dr, t); save("split-dragging", c, bg); }
      { Model tm = sp; tm.mode_changed_ms = t; mm.noteActivity(t); mm.render(c, tm, t + 100); save("mode-toast", c, bg); }
      { // a big PiP in the bottom-right corner reaches up into the edge strip: its buttons must move to the left, clear of the tab
        Prefs bp; bp.pip_frac = 0.68; Model big = mk(Mode::Pip, true, true, bp); Menu mb(W, H); mb.noteActivity(t); mb.render(c, big, t); save("pip-big-buttons", c, bg);
        Rect strip = handleRect(W, H); Rect cr3 = big.layout.camera.rect;
        for (int id : {ID_PANE_MAX, ID_PANE_CLOSE}) { Rect b = findBtn(mb, id)->rect; CHECK(!strip.intersects(b) && b.x >= cr3.x && b.x + b.w <= cr3.x + cr3.w); }
        CHECK(findBtn(mb, ID_MODE_AA)); }                                           // the pill (awake) is there too, and the buttons dodge it
      Model pp = mk(Mode::Pip, false, false); mm.render(c, pp, t); CHECK(findBtn(mm, ID_PANE_MAX) && findBtn(mm, ID_PANE_CLOSE));   // also on a placeholder window
      Model ful = mk(Mode::FullAA, true, true); mm.render(c, ful, t); CHECK(!findBtn(mm, ID_PANE_MAX)); }

    // ---- full-screen camera bar: Fit/Fill, Mirror, Flip, Reset (zoomed only), Zone (live camera only) ----
    { Prefs p; Model fc = mk(Mode::FullCam, true, true, p); Menu mm(W, H); mm.render(c, fc, t); save("cam-bar", c, bg);
      for (int id : {ID_CAM_FIT, ID_CAM_MIRROR, ID_CAM_FLIP, ID_CAM_RESET, ID_CAM_ZONE}) CHECK(findBtn(mm, id));
      { Rect b = findBtn(mm, ID_CAM_FIT)->rect; CHECK(b.y + b.h <= H && b.h >= 60 * sc && b.x >= 0); }
      it = mm.activate(ID_CAM_FIT, fc); CHECK(it.kind == Intent::SetCamFill && it.i == 1);
      it = mm.activate(ID_CAM_MIRROR, fc); CHECK(it.kind == Intent::SetCamMirror && it.i == 1);
      it = mm.activate(ID_CAM_FLIP, fc); CHECK(it.kind == Intent::SetCamFlip && it.i == 1);
      CHECK(mm.activate(ID_CAM_RESET, fc).kind == Intent::None);                                                                   // not zoomed -> disabled
      p.cam_fill = p.cam_mirror = p.cam_flip = true; p.cam_zoom = 2.5; Model on = mk(Mode::FullCam, true, true, p); mm.render(c, on, t); save("cam-bar-on", c, bg);
      CHECK(mm.activate(ID_CAM_FIT, on).i == 0 && mm.activate(ID_CAM_MIRROR, on).i == 0 && mm.activate(ID_CAM_FLIP, on).i == 0);   // toggles go back
      CHECK(mm.activate(ID_CAM_RESET, on).kind == Intent::ResetCamView);
      Model off = mk(Mode::FullCam, true, false); mm.render(c, off, t); CHECK(mm.activate(ID_CAM_ZONE, off).kind == Intent::None);   // no live camera: no zone editing
      mm.render(c, fc, t); it = mm.activate(ID_CAM_ZONE, fc); CHECK(it.kind == Intent::BeginZoneEdit && mm.zoneEditing()); }

    // ---- staged preconditioning toggle: 6 pill buttons all inside the strip; OFF and ON must look clearly different; a tap asks for the opposite state ----
    {   Menu pm(W, H); Model pa = mk(Mode::FullAA, true, true); pa.precond_shown = true;
        pm.noteActivity(t); pm.render(c, pa, t);
        CHECK(pm.buttons().size() == 6 && findBtn(pm, ID_PRECOND));
        { Rect hr = handleRect(W, H); for (auto& b : pm.buttons()) CHECK(b.rect.w >= 60 * sc - 1 && b.rect.h >= 46 * sc - 1 && b.rect.x >= hr.x && b.rect.y >= hr.y && b.rect.y + b.rect.h <= hr.y + hr.h); }
        save("pill-precond-off", c, bg);
        Rect pr = findBtn(pm, ID_PRECOND)->rect; const int cx = pr.x + pr.w / 2, cy = pr.y + pr.h - 3;
        std::vector<uint8_t> offPx(c.data() + ((size_t)cy * c.w() + cx) * 4, c.data() + ((size_t)cy * c.w() + cx) * 4 + 4);
        Intent pi = pm.activate(ID_PRECOND, pa); CHECK(pi.kind == Intent::SetPrecond && pi.i == 1);
        pa.precond = 1; pm.render(c, pa, t); save("pill-precond-on", c, bg);
        const uint8_t* onPx = c.data() + ((size_t)cy * c.w() + cx) * 4;
        CHECK(onPx[3] == 255 && onPx[0] > 200 && onPx[2] < 60);                                    // solid orange fill when ON
        CHECK(!(offPx[3] == 255 && offPx[0] > 200 && offPx[2] < 60));                              // not orange when OFF
        pi = pm.activate(ID_PRECOND, pa); CHECK(pi.kind == Intent::SetPrecond && pi.i == 0);
        Model p5 = mk(Mode::FullAA, true, true); pm.render(c, p5, t); CHECK(pm.buttons().size() == 5 && !findBtn(pm, ID_PRECOND));   // feature off -> exactly the old pill
    }

    // ---- Settings: opaque page, X left, Debug right, all five start screens, no auto-hide, no driving lock ----
    Model md = mk(Mode::Pip, true, true); md.moving = true;
    m.hide(); m.open(); m.render(c, md, t);
    it = m.activate(ID_SETTINGS, md); CHECK(m.screen() == Screen::Settings);
    md.prefs.start_mode = Mode::Pip; md.prefs.pip_corner = Corner::BR; md.prefs.pip_size = PipSize::M; md.prefs.split_ratio = 0.5;
    m.render(c, md, t); save("settings", c, bg);
    { const UiButton* x = findBtn(m, ID_CLOSE); const UiButton* dbg = findBtn(m, ID_DEBUG);
      CHECK(x && dbg && x->rect.x < dbg->rect.x && x->rect.x < W / 3 && dbg->rect.x > W / 2);                                       // X left, Debug right
      CHECK(alphaAt(c, 2, 2) == 255 && c.data()[0] == 0 && c.data()[1] == 0 && c.data()[2] == 0); }                                   // black page (nothing shows through)
    for (int id : {ID_START_AA, ID_START_CAM, ID_START_SPLIT, ID_START_PIP, ID_START_LAST, ID_THEME_AUTO, ID_THEME_DARK, ID_THEME_LIGHT}) CHECK(findBtn(m, id));
    CHECK(!findBtn(m, ID_START_SETTINGS));                                                                                            // "start on Settings" is no longer offered
    { const UiButton* a = findBtn(m, ID_START_AA); const UiButton* l = findBtn(m, ID_START_LAST);
      CHECK(a && l && a->rect.y == l->rect.y && a->rect.h == l->rect.h && a->rect.x > W / 2 && l->rect.x + l->rect.w > W * 3 / 4 && l->rect.x + l->rect.w <= W);   // five start options: one right-aligned row (segments sized to their labels), all on screen
      CHECK(!findBtn(m, ID_START_SETTINGS));
      it = m.activate(ID_THEME_LIGHT, md); CHECK(it.kind == Intent::SetTheme && it.i == 2);
      md.light = true; m.render(c, md, t); save("settings-light", c, bg); CHECK(c.data()[(((size_t)(H / 2)) * W + W / 2) * 4] > 200);   // light card: bright pixel mid-card
      md.light = false; }
    it = m.activate(ID_START_CAM, md); CHECK(it.kind == Intent::SetStart && it.i == (int)Mode::FullCam && m.screen() == Screen::Settings);
    it = m.activate(ID_START_AA, md); CHECK(it.kind == Intent::SetStart && it.i == (int)Mode::FullAA);
    it = m.activate(ID_CORNER_TL, md); CHECK(it.kind == Intent::SetCorner && it.i == (int)Corner::TL);
    it = m.activate(ID_SIZE_L, md); CHECK(it.kind == Intent::SetSize && it.i == (int)PipSize::L);
    it = m.activate(ID_REV_ON, md); CHECK(it.kind == Intent::SetAutoCam && it.i == 1);
    CHECK(!m.tick(t + 10 * 60 * 1000) && m.screen() == Screen::Settings);                                                            // no auto-close, ever
    // a settings page whose start screen is Settings highlights it (and not the mode)
    { Model ss = md; ss.prefs.start_settings = true; m.render(c, ss, t); save("settings-start-settings", c, bg); }
    m.render(c, md, t);
    // Debug page: X left goes back to Settings
    it = m.activate(ID_DEBUG, md); CHECK(it.kind == Intent::OpenDebug && m.screen() == Screen::Debug);
    md.truck_line1 = "Gear P   Parking brake on   Speed 0 km/h"; md.truck_line2 = "Driving status 0   Night no   Sent to phone: 0 / day"; md.status = "Phone connected  |  Camera OK";
    m.render(c, md, t); save("debug", c, bg); CHECK(findBtn(m, ID_BACK) && findBtn(m, ID_BACK)->rect.x < W / 3);
    for (int id : {ID_DBG_GEAR_T, ID_DBG_GEAR_P, ID_DBG_GEAR_R, ID_DBG_GEAR_D,
#ifdef AA_BRIDGE_DEBUG_SENSORS
                   ID_DBG_DRV_T, ID_DBG_DRV_PARKED, ID_DBG_DRV_MOVING,       // the "Driving status" override row exists only in debug-sensor builds (Menu.cpp)
#endif
                   ID_DBG_NIGHT_T, ID_DBG_NIGHT_DAY, ID_DBG_NIGHT_NIGHT}) CHECK(findBtn(m, id));
    it = m.activate(ID_DBG_GEAR_R, md); CHECK(it.kind == Intent::SetDbgGear && it.i == 2);
    it = m.activate(ID_DBG_GEAR_T, md); CHECK(it.kind == Intent::SetDbgGear && it.i == 0);
    it = m.activate(ID_DBG_DRV_MOVING, md); CHECK(it.kind == Intent::SetDbgDriving && it.i == 2);
    it = m.activate(ID_DBG_DRV_T, md); CHECK(it.kind == Intent::SetDbgDriving && it.i == 0);
    it = m.activate(ID_DBG_NIGHT_NIGHT, md); CHECK(it.kind == Intent::SetDbgNight && it.i == 2);
    { Rect card = {0, 0, W, H}; for (auto& b : m.buttons()) if (b.id >= ID_DBG_GEAR_T) CHECK(b.rect.x >= card.x && b.rect.x + b.rect.w <= W && b.rect.y + b.rect.h <= H && b.rect.h >= 40 * sc); }   // all on screen, usable size
    { Model ov = md; ov.prefs.dbg_gear = 2; ov.prefs.dbg_driving = 2; ov.prefs.dbg_night = 2; m.render(c, ov, t); save("debug-overrides", c, bg); }
    m.render(c, md, t);
    CHECK(!m.tick(t + 600000) && m.screen() == Screen::Debug);
    // restart / reboot buttons: present, bottom of the page, two taps within 3 s to fire, a late second tap only re-arms
    { m.render(c, md, t); auto* so = findBtn(m, ID_DBG_SPLITDRAG_OFF); auto* sn = findBtn(m, ID_DBG_SPLITDRAG_ON);
      CHECK(so && sn && so->rect.x < sn->rect.x);                                                                   // Debug: Split divider drag Off | On (Off by default)
      it = m.activate(ID_DBG_SPLITDRAG_ON, md); CHECK(it.kind == Intent::SetSplitDrag && it.i == 1);
      it = m.activate(ID_DBG_SPLITDRAG_OFF, md); CHECK(it.kind == Intent::SetSplitDrag && it.i == 0); }
    { m.render(c, md, t); auto* rb = findBtn(m, ID_DBG_RESTART); auto* bb = findBtn(m, ID_DBG_REBOOT);
      CHECK(rb && bb && rb->rect.y > H / 2 && bb->rect.x < rb->rect.x);
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::None);                                      // first tap arms only
      m.render(c, md, t + 500); save("debug-armed", c, bg);
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::SysRestart);                                // second tap within 3 s fires
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::None); m.render(c, md, t + 5000);
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::None);                                       // 4.5 s later: window expired -> re-armed, not fired
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::SysReboot);
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::None); CHECK(m.tick(t + 9000));           // disarm after 3 s asks for a redraw
      m.render(c, md, t + 9000); }
    m.activate(ID_BACK, md); CHECK(m.screen() == Screen::Settings);
    // X closes Settings
    m.activate(ID_CLOSE, md); CHECK(m.screen() == Screen::Hidden);
    // start on Settings: the page can be opened with no state underneath
    { Menu ms(W, H); ms.openSettings(); Model nn = mk(Mode::FullAA, false, false); ms.render(c, nn, t); CHECK(ms.screen() == Screen::Settings && c.data()[3] == 255); }

    // ---- safe zone editor, from Settings (returns there) and from the camera bar (returns to the camera) ----
    m.hide(); m.open(); m.render(c, md, t); m.activate(ID_SETTINGS, md); m.render(c, md, t);
    CHECK(m.activate(ID_ZONE_RESET, md).kind == Intent::None);                     // disabled: no zone set (full frame)
    md.cam_view = {160, 0, 960, 720};                                              // 4:3 camera pillarboxed
    it = m.activate(ID_ZONE_EDIT, md); CHECK(it.kind == Intent::BeginZoneEdit && m.zoneEditing());
    m.render(c, md, t); save("zone-empty", c, bg);
    CHECK(m.activate(ID_ZONE_SAVE, md).kind == Intent::None);                      // nothing drawn yet -> cannot save
    m.zoneDrag(400, 100, true, md); m.zoneDrag(700, 400, false, md); m.zoneDrag(880, 560, false, md);
    m.render(c, md, t); save("zone-drawn", c, bg);
    it = m.activate(ID_ZONE_SAVE, md);
    CHECK(it.kind == Intent::SaveRoi);
    CHECK(std::abs(it.roi.x - 0.25) < 0.01 && std::abs(it.roi.y - 100.0 / 720) < 0.01 && std::abs(it.roi.w - 0.5) < 0.01 && std::abs(it.roi.h - 460.0 / 720) < 0.01);
    CHECK(m.screen() == Screen::Settings);
    m.open(); m.activate(ID_SETTINGS, md); m.render(c, md, t); m.activate(ID_ZONE_EDIT, md);          // clamps to the camera area; reverse drag works
    m.zoneDrag(1270, 710, true, md); m.zoneDrag(10, 10, false, md); m.render(c, md, t);
    it = m.activate(ID_ZONE_SAVE, md); CHECK(it.kind == Intent::SaveRoi && it.roi.x >= 0 && it.roi.x + it.roi.w <= 1.0001 && it.roi.w > 0.99);
    m.open(); m.activate(ID_SETTINGS, md); m.render(c, md, t); m.activate(ID_ZONE_EDIT, md); m.render(c, md, t);
    it = m.activate(ID_ZONE_CANCEL, md); CHECK(it.kind == Intent::EndZoneEdit && m.screen() == Screen::Settings);
    { Model fcm = mk(Mode::FullCam, true, true); fcm.cam_view = md.cam_view; Menu mm(W, H); mm.render(c, fcm, t);
      mm.activate(ID_CAM_ZONE, fcm); CHECK(mm.zoneEditing()); mm.render(c, fcm, t);
      CHECK(mm.activate(ID_ZONE_CANCEL, fcm).kind == Intent::EndZoneEdit && mm.screen() == Screen::Hidden); }                          // back to the camera
    m.open(); m.activate(ID_SETTINGS, md); m.render(c, md, t); m.activate(ID_ZONE_EDIT, md); m.noteActivity(t);
    CHECK(!m.tick(t + 60000) && m.zoneEditing());                                  // the zone editor never auto-hides

    // ---- router integration: while idle EVERY touch (right edge included) is the phone's; while awake only the pill buttons are ours ----
    { Menu mm(W, H); mm.render(c, aa, t);
      InputRouter r; r.configure(W, H, W, H, W, H); r.setButtons(mm.buttons()); r.setLayout(aa.layout);
      auto hit = r.route(W - 20, H / 2, Action::Down); CHECK(hit.target == Target::Phone); r.route(W - 20, H / 2, Action::Up);
      hit = r.route(300, 300, Action::Down); CHECK(hit.target == Target::Phone); r.route(300, 300, Action::Up); }

    // ---- camera_enable=0, OBD off: the pill has Android Auto and Settings only; Settings has no camera / window / split rows ----
    {
        Menu nm(W, H); Canvas nc(W, H);
        Model nocam = mk(Mode::FullAA, true, false); nocam.camera_enabled = false;
        nm.noteActivity(t); nm.render(nc, nocam, t);
        CHECK(nm.pillOpen(nocam) && findBtn(nm, ID_MODE_AA) && findBtn(nm, ID_SETTINGS) && nm.buttons().size() == 2);
        CHECK(!findBtn(nm, ID_MODE_CAM) && !findBtn(nm, ID_MODE_PIP) && !findBtn(nm, ID_MODE_SPLIT) && !findBtn(nm, ID_MODE_ENERGY));
        nm.activate(ID_SETTINGS, nocam); nm.render(nc, nocam, t + 10);
        CHECK(nm.screen() == Screen::Settings && findBtn(nm, ID_START_AA) && findBtn(nm, ID_START_LAST));
        CHECK(!findBtn(nm, ID_START_CAM) && !findBtn(nm, ID_START_PIP) && !findBtn(nm, ID_START_SPLIT) && !findBtn(nm, ID_ZONE_EDIT) );
        CHECK(findBtn(nm, ID_THEME_AUTO));
    }
    // ---- camera_enable=0, OBD on: window and split show a compact Energy panel instead of the camera ----
    {
        Menu nm(W, H); Canvas nc(W, H);
        auto en = [&](Mode md, bool wake) {
            Model e = mk(md, true, false); e.camera_enabled = false; e.pane_energy = true; e.energy_shown = true;
            e.layout = compute(md, Prefs(), W, H, 640, 360, true, false, true, true);
            e.energy_big_a = "42.5 kW"; e.energy_big_a_label = "Power"; e.energy_big_b = "2.1"; e.energy_big_b_label = "mi/kWh (30 s)";
            for (int k = 0; k < 8; ++k) e.energy_rows.push_back({"Row " + std::to_string(k), std::to_string(k * 11), "V", 0});
            if (wake) nm.noteActivity(t);
            return e; };
        Model pip = en(Mode::Pip, true);
        nm.render(nc, pip, t);
        CHECK(findBtn(nm, ID_MODE_AA) && findBtn(nm, ID_MODE_PIP) && findBtn(nm, ID_MODE_SPLIT) && findBtn(nm, ID_MODE_ENERGY) && findBtn(nm, ID_SETTINGS) && !findBtn(nm, ID_MODE_CAM));
        { const Rect r = pip.layout.camera.rect; CHECK(!pip.layout.camera.live && pip.layout.camera.visible && r.w > 0);
          CHECK(alphaAt(nc, r.x + r.w / 2, r.y + r.h / 2) == 255 && alphaAt(nc, r.x + r.w / 2, r.y + 2) == 255);              // an opaque panel where the camera would be
          const Rect b = nc.contentBounds(); CHECK(b.w > 0);
          save("energy-pane-pip", nc, bg); }
        Intent mx = nm.activate(ID_PANE_MAX, pip); CHECK(mx.kind == Intent::SetMode && mx.i == (int)Mode::Energy);          // Max opens the full Energy page
        Model spl = en(Mode::Split, true);
        nm.render(nc, spl, t + 100);
        { const Rect r = spl.layout.camera.rect; CHECK(r.x == 0 && r.w == W && r.y + r.h == H && r.h > H / 3);                   // the panel fills the whole lower pane
          CHECK(alphaAt(nc, r.x + 4, r.y + r.h - 4) == 255); save("energy-pane-split", nc, bg); }
        nm.activate(ID_SETTINGS, pip); nm.render(nc, pip, t + 200);
        CHECK(findBtn(nm, ID_START_AA) && findBtn(nm, ID_START_PIP) && findBtn(nm, ID_START_SPLIT) && findBtn(nm, ID_START_LAST));
        CHECK(!findBtn(nm, ID_START_CAM) && !findBtn(nm, ID_ZONE_EDIT));
    }
    // ---- Second pane: the pill icons pick what Window / Split show; a Radio pane is an opaque panel ----
    {
        auto pillWith = [&](Mode md, bool cam, bool energy, bool radio, bool paneE, bool paneR) {
            Menu pm(W, H); Canvas pc(W, H);
            Model s = mk(md, true, false); s.camera_enabled = cam; s.pane_can_energy = energy; s.pane_can_radio = radio; s.pane_energy = paneE; s.pane_radio = paneR; s.energy_shown = energy; s.radio_available = radio;
            pm.hide(); pm.open(); pm.render(pc, s, t);
            return std::make_pair(std::move(pm), s); };
        for (Mode md : {Mode::Pip, Mode::Split}) {   // Window / Split: the icons replace the pane's content, the layout stays (no Settings row for it any more)
            { auto r = pillWith(md, false, true, true, true, false); Intent q = r.first.activate(ID_RADIO_OPEN, r.second); CHECK(q.kind == Intent::SetPane && q.i == 3 && r.first.screen() != Screen::Radio); }   // Energy is on: Radio joins it (stacked)
            { auto r = pillWith(md, false, true, true, false, true); Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetPane && e.i == 3); }
            { auto r = pillWith(md, false, true, true, true, true); Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetPane && e.i == 2);    // both on: each icon turns only its own panel off
              Intent q = r.first.activate(ID_RADIO_OPEN, r.second); CHECK(q.kind == Intent::SetPane && q.i == 1); }
            { auto r = pillWith(md, false, true, true, true, false); Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetMode && e.i == (int)Mode::FullAA); }   // the last panel off, no camera: Android Auto
            { auto r = pillWith(md, true, true, true, true, false); Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetPane && e.i == 0); }               // ... with a camera: the camera
            { auto r = pillWith(md, true, true, true, false, false); Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetPane && e.i == 1); }              // camera showing: Energy replaces it
            { auto r = pillWith(md, true, true, true, true, false); Intent k = r.first.activate(ID_MODE_CAM, r.second); CHECK(k.kind == Intent::SetCamInset && k.i == 0); }      // both panels on, the camera picture showing: its icon turns that picture off
        }
        { auto r = pillWith(Mode::FullAA, false, true, true, false, false);                                   // full-screen Android Auto: the icons open the full pages
          Intent e = r.first.activate(ID_MODE_ENERGY, r.second); CHECK(e.kind == Intent::SetMode && e.i == (int)Mode::Energy);
          Intent q = r.first.activate(ID_RADIO_OPEN, r.second); CHECK(q.kind == Intent::OpenRadio && r.first.screen() == Screen::Radio); }
        { auto r = pillWith(Mode::Pip, false, false, true, false, true); Intent q = r.first.activate(ID_RADIO_OPEN, r.second); CHECK(q.kind == Intent::OpenRadio); }    // Radio is all the pane can show: the full page
        { auto r = pillWith(Mode::Split, true, false, false, false, false); Intent k = r.first.activate(ID_MODE_CAM, r.second); CHECK(k.kind == Intent::SetMode && k.i == (int)Mode::FullCam); }   // camera only: as before
        { Menu rm(W, H); Canvas rc(W, H);                                                                        // the Radio panel is drawn opaque where the pane is
          Model rp = mk(Mode::Split, true, false); rp.camera_enabled = false; rp.pane_radio = true; rp.pane_can_radio = true;
          rp.layout = compute(Mode::Split, Prefs(), W, H, 640, 360, true, false, true, true);
          rm.noteActivity(t); rm.render(rc, rp, t);
          const Rect pr = rp.layout.camera.rect; CHECK(pr.w > 0 && alphaAt(rc, pr.x + pr.w / 2, pr.y + pr.h / 2) == 255 && alphaAt(rc, pr.x + 4, pr.y + pr.h - 4) == 255);
          CHECK(findBtn(rm, ID_MODE_SPLIT) && findBtn(rm, ID_MODE_PIP) && !findBtn(rm, ID_MODE_CAM));             // window / split exist for a Radio pane
          Intent mx = rm.activate(ID_PANE_MAX, rp); CHECK(mx.kind == Intent::OpenRadio && rm.screen() == Screen::Radio); }   // Max opens the Radio page
    }
    // ---- Energy + Radio stacked: the pane splits in two, Split sizes itself, each panel can be maximized ----
    {
        { const Rect r{0, 100, 800, 241}; const PaneRects both = stackPanes(r, true, true);
          CHECK(both.energy.y == r.y && both.energy.h + both.radio.h == r.h && both.radio.y == both.energy.y + both.energy.h && both.energy.w == r.w && both.radio.w == r.w);
          const PaneRects e1 = stackPanes(r, true, false), r1 = stackPanes(r, false, true);
          CHECK(e1.energy.h == r.h && e1.radio.empty() && r1.radio.h == r.h && r1.energy.empty()); }
        { Prefs a; a.split_panels = 1; Layout one = compute(Mode::Split, a, W, H, 640, 360, true, false, true, true);
          Prefs b; b.split_panels = 2; Layout two = compute(Mode::Split, b, W, H, 640, 360, true, false, true, true);
          Prefs z; Layout none = compute(Mode::Split, z, W, H, 640, 360, true, false, true, true);
          CHECK(std::abs(one.phone_pane.h - (int)(H * 0.83)) <= 2 && std::abs(two.phone_pane.h - (int)(H * 0.67)) <= 2 && std::abs(none.phone_pane.h - H / 2) <= 2);   // slim bar / two bars / camera
          { Prefs d; d.split_panels = 2; d.split_ratio = 0.85; const Layout l2 = compute(Mode::Split, d, W, H, 640, 360, true, false, true, true); CHECK(l2.phone_pane.h <= (int)(H * 0.80) + 2);   // two panes never get shorter than the 80% split
            d.split_panels = 1; const Layout l1 = compute(Mode::Split, d, W, H, 640, 360, true, false, true, true); CHECK(l1.phone_pane.h >= (int)(H * 0.84)); }   // one pane may still be the slim bar
          Prefs d; d.split_panels = 2; d.split_ratio = 0.4; CHECK(std::abs(compute(Mode::Split, d, W, H, 640, 360, true, false, true, true).phone_pane.h - (int)(H * 0.4)) <= 2); }   // an explicit (Debug drag) share wins
        for (Mode md : {Mode::Split, Mode::Pip}) {
            Model b = mk(md, true, false); b.camera_enabled = false; b.pane_energy = true; b.pane_radio = true; b.pane_can_energy = true; b.pane_can_radio = true; b.energy_shown = true; b.radio_available = true;
            Prefs sp; sp.split_panels = 2; b.prefs = sp;
            b.layout = compute(md, sp, W, H, 640, md == Mode::Pip ? 360 : 360, true, false, true, true);
            Menu bm(W, H); Canvas bc(W, H); bm.noteActivity(t); bm.render(bc, b, t);
            { int n = 0; for (int id : {ID_MEDIA_PREV, ID_MEDIA_PLAY, ID_MEDIA_NEXT, ID_MEDIA_SWITCH}) if (findBtn(bm, id)) ++n; CHECK(n == 4); }   // the panes beside Energy have all four buttons, as the lone slim pane does
            if (md == Mode::Split) {                                       // the visualiser sits at the far right of the combined pane's radio row (no door), and goes when a door shows
                auto bars = [&](bool viz, bool door) { Model v = b; v.viz_pane = viz; v.door_have = door; for (int i = 0; i < 16; ++i) v.viz[i] = 0.9f; Menu vm(W, H); Canvas vc(W, H); vm.noteActivity(t); vm.render(vc, v, t);
                    const Rect q = v.layout.camera.rect; int n = 0; for (int y = q.y; y < q.y + q.h; ++y) for (int x = q.x + q.w - 220; x < q.x + q.w - 12; ++x) { const uint8_t* px = vc.data() + ((size_t)y * W + x) * 4; if (px[2] > 200 && px[0] < 60) ++n; } return n; };
                CHECK(bars(true, false) > 200 && bars(false, false) == 0 && bars(true, true) == 0);
            }
            const Rect pr = b.layout.camera.rect; PaneRects sub = stackPanes(pr, true, true);
            if (md == Mode::Split) { const ComboRects cb = comboRects(pr); sub.energy = cb.energy; sub.radio = cb.radio; }      // Split with both has its own arrangement
            const UiButton* pl = findBtn(bm, ID_MEDIA_PLAY); const UiButton* ls = findBtn(bm, ID_MEDIA_SWITCH);
            CHECK(pl && ls && sub.radio.contains(pl->rect.x + pl->rect.w / 2, pl->rect.y + pl->rect.h / 2) && sub.radio.contains(ls->rect.x + ls->rect.w / 2, ls->rect.y + ls->rect.h / 2));   // the controls sit in the lower (Radio) half
            CHECK(alphaAt(bc, sub.energy.x + sub.energy.w / 2, sub.energy.y + sub.energy.h / 2) == 255 && alphaAt(bc, sub.radio.x + sub.radio.w / 2, sub.radio.y + sub.radio.h / 2) == 255);
            if (md == Mode::Split) {
                const UiButton* me = findBtn(bm, ID_PANE_MAX_E); const UiButton* mr = findBtn(bm, ID_PANE_MAX_R);
                CHECK(!me && !mr);      // no Maximize icons in Split: a tap on the panel does it
                CHECK(bm.activate(ID_PANE_MAX_E, b).kind == Intent::SetMode && bm.activate(ID_PANE_MAX_E, b).i == (int)Mode::Energy);
                Intent q = bm.activate(ID_PANE_MAX_R, b); CHECK(q.kind == Intent::OpenRadio && bm.screen() == Screen::Radio);
            }
            save(md == Mode::Split ? "stack-split" : "stack-window", bc, bg);
        }
        for (Mode md : {Mode::Split, Mode::Pip}) {                    // a tap on the camera inset puts the camera on the main picture; the panels stay, the inset is empty
            Prefs sp; sp.split_panels = 1; Model cm = mk(md, true, true, sp); cm.camera_enabled = true; cm.pane_radio = true; cm.pane_can_radio = true; cm.radio_available = true;
            cm.layout = compute(md, sp, W, H, 640, 360, true, false, true, true);
            const WinParts wp = md == Mode::Pip ? windowParts(cm.layout.camera.rect, 360, 216, false) : splitInsetParts(cm.layout.camera.rect);
            cm.layout.body = wp.body; cm.layout.cam_zone = wp.zone;
            { Menu m0(W, H); Canvas c0(W, H); m0.noteActivity(t); cm.layout.cam_inset = insetFit(wp.zone, 16, 9); m0.render(c0, cm, t); CHECK(findBtn(m0, ID_CAM_MIN) == nullptr); }      // on its inset: no X
            Rect area = md == Mode::Split ? cm.layout.phone_pane : cm.layout.phone.rect; cm.layout.main_area = area; cm.layout.main_cam = fit(area, 16, 9); cm.layout.main_cam_live = true; cm.layout.cam_inset = {}; cm.layout.phone = {};
            Menu mm(W, H); Canvas cc(W, H); mm.noteActivity(t); mm.render(cc, cm, t);
            const UiButton* x = findBtn(mm, ID_CAM_MIN);
            CHECK(x != nullptr && x->rect.x < area.x + area.w / 4 && x->rect.y < area.y + area.h / 4);                          // the X is in the upper left of the camera view
            CHECK(mm.activate(ID_CAM_MIN, cm).kind == Intent::CamMain && mm.activate(ID_CAM_MIN, cm).i == 0);                   // it (and a tap anywhere on the view) puts the camera back
            CHECK(mm.activate(ID_PANE_MAX_C, cm).kind == Intent::CamMain && mm.activate(ID_PANE_MAX_C, cm).i == 1);
            const Rect q = cm.layout.main_cam; CHECK(alphaAt(cc, q.x + q.w / 10, q.y + q.h / 2) == 0);                       // the live camera shows through the overlay (left of the floating window)
            if (md == Mode::Split) CHECK(alphaAt(cc, area.x + 3, area.y + area.h / 2) == 255);                                  // black bars at the sides (16:9 in a wider pane): nothing of the phone shows
            const Rect pr = cm.layout.camera.rect; CHECK(alphaAt(cc, pr.x + pr.w / 4, pr.y + pr.h / 8) == 255);                 // the panel is still drawn
            int hits = 0; for (const auto& bt : mm.buttons()) if (bt.id == ID_CAM_MIN) { ++hits; if (md == Mode::Pip) CHECK(!bt.rect.intersects(cm.layout.camera.rect) || bt.rect.w <= 64); }
            CHECK(hits >= 2);                                                                                                   // the X and the tap area (Window: the strips round the floating window)
            save(md == Mode::Split ? "cam-main-split" : "cam-main-window", cc, bg);
        }
        { Model en = mk(Mode::Energy, true, false); en.energy_shown = true; en.energy_tabs = {"Energy", "Charging", "Trips", "Settings"};
          Menu em(W, H); Canvas ec(W, H); em.noteActivity(t); em.render(ec, en, t);
          const UiButton* mn = findBtn(em, ID_PANE_MIN); CHECK(mn != nullptr && em.activate(ID_PANE_MIN, en).kind == Intent::PaneMin);        // the full Energy page can go back to the window / pane
          const UiButton* t0 = findBtn(em, ID_ETAB0); const UiButton* t3 = findBtn(em, ID_ETAB0 + 3);
          CHECK(mn && t0 && t3 && mn->rect.x + mn->rect.w <= t0->rect.x && t3->rect.x + t3->rect.w <= W - handleRect(W, H).w && mn->rect.x < t0->rect.x);   // the X sits at the left, the tabs fill the rest of the row and stay clear of the strip
          save("energy-page-min", ec, bg); }
    }
    // ---- the gate countdown prompt ----
    {
        Model d = mk(Mode::FullAA, true, false); d.door_on = true; d.door_text = "Opening gate in 3 s";
        Menu dm(W, H); Canvas dc(W, H); dm.render(dc, d, t);
        const UiButton* cb = findBtn(dm, ID_DOOR_CANCEL); CHECK(cb != nullptr && dm.needsPanel(d));
        if (cb) { const Rect free{0, 0, W - handleRect(W, H).w, H}; CHECK(cb->rect.x >= free.x && cb->rect.x + cb->rect.w <= free.w && cb->rect.y >= 0 && cb->rect.h >= 40);   // clear of the edge strip, big enough for a finger
                  CHECK(alphaAt(dc, cb->rect.x - 6, cb->rect.y + cb->rect.h / 2) >= 200); }                                                               // the card behind it is opaque
        CHECK(dm.activate(ID_DOOR_CANCEL, d).kind == Intent::DoorCancel);
        save("door-prompt", dc, bg);
        Model off = d; off.door_on = false; Menu om(W, H); Canvas oc(W, H); om.render(oc, off, t); CHECK(!findBtn(om, ID_DOOR_CANCEL));
    }
    // ---- Split with Energy + Radio: energy on one line, radio lower left, the nearest door lower right ----
    {
        Prefs sp; sp.split_panels = 2;
        auto cm = [&](bool door, const char* st) {
            Model b = mk(Mode::Split, true, false); b.camera_enabled = false; b.pane_energy = true; b.pane_radio = true; b.pane_can_energy = true; b.pane_can_radio = true; b.energy_shown = true; b.radio_available = true;
            b.prefs = sp; b.layout = compute(Mode::Split, sp, W, H, 640, 360, true, false, true, true);
            b.energy_big_a = "42.5 kW"; b.energy_big_a_label = "Power"; b.energy_big_b = "412"; b.energy_big_b_label = "Wh/mi (30 s)";
            const char* lb[4] = {"Average, last 5 mi", "Average, last 15 mi", "Average, last 30 mi", "Range at 15 mi average"}; const char* un[4] = {"Wh/mi", "Wh/mi", "Wh/mi", "mi"}; const char* vl[4] = {"389", "458", "458", "176"};
            for (int k = 0; k < 4; ++k) { Model::EnergyRow r; r.label = lb[k]; r.value = vl[k]; r.unit = un[k]; r.slot = k + 1; b.energy_rows.push_back(r); }
            if (door) { b.door_have = true; b.door_name = "home_garage"; b.door_state = st; b.door_ft = 84; }
            return b; };
        { Model b = cm(true, "closed"); Menu bm(W, H); Canvas bc(W, H); bm.noteActivity(t); bm.render(bc, b, t);
          const ComboRects cb = comboRects(b.layout.camera.rect);
          CHECK(cb.energy.y == b.layout.camera.rect.y && cb.radio.y == cb.energy.y + cb.energy.h && cb.door.y == cb.radio.y && cb.radio.x == cb.energy.x && cb.door.x == cb.radio.x + cb.radio.w && cb.door.x + cb.door.w == cb.energy.x + cb.energy.w);
          const UiButton* pl = findBtn(bm, ID_MEDIA_PLAY); const UiButton* ls = findBtn(bm, ID_MEDIA_SWITCH); const UiButton* dt = findBtn(bm, ID_DOOR_TOGGLE);
          CHECK(pl && ls && dt);
          if (pl && ls && dt) {
              CHECK(cb.radio.contains(pl->rect.x + pl->rect.w / 2, pl->rect.y + pl->rect.h / 2) && cb.radio.contains(ls->rect.x + ls->rect.w / 2, ls->rect.y + ls->rect.h / 2));   // the radio's buttons stay in its lower-left corner
              CHECK(cb.door.contains(dt->rect.x, dt->rect.y) && cb.door.contains(dt->rect.x + dt->rect.w, dt->rect.y + dt->rect.h - 1) && dt->rect.h >= 40);                    // the door button is inside its widget and finger-sized
              CHECK(!pl->rect.intersects(dt->rect) && !ls->rect.intersects(dt->rect));
          }
          Intent q = bm.activate(ID_DOOR_TOGGLE, b); CHECK(q.kind == Intent::DoorToggle);                                       // closed: the button opens it
          save("combo-split", bc, bg); }
        { Model b = cm(true, "closed"); b.door_auto = "open"; b.in_park = false; Menu bm(W, H); Canvas bc(W, H); bm.noteActivity(t); bm.render(bc, b, t);   // driving, an automatic open pending: Skip - and only Skip
          const ComboRects cb = comboRects(b.layout.camera.rect); const UiButton *sk = findBtn(bm, ID_DOOR_SKIP);
          CHECK(sk && !findBtn(bm, ID_DOOR_TOGGLE) && cb.door.contains(sk->rect.x, sk->rect.y) && cb.door.contains(sk->rect.x + sk->rect.w - 1, sk->rect.y + sk->rect.h - 1) && sk->rect.h >= 28 && sk->rect.h <= 44 && sk->rect.w <= 128);
          CHECK(bm.activate(ID_DOOR_SKIP, b).kind == Intent::DoorSkip); save("combo-split-skip", bc, bg);
          Model st2 = b; st2.in_park = true; Menu bs(W, H); Canvas cs2(W, H); bs.noteActivity(t); bs.render(cs2, st2, t);                                   // stopped: Open / Close in the very same place
          const UiButton* tg = findBtn(bs, ID_DOOR_TOGGLE); CHECK(tg && !findBtn(bs, ID_DOOR_SKIP) && sk && tg->rect.x == sk->rect.x && tg->rect.y == sk->rect.y && tg->rect.w == sk->rect.w && tg->rect.h == sk->rect.h);
          b.door_auto = "skipped"; Menu bm2(W, H); Canvas bc2(W, H); bm2.noteActivity(t); bm2.render(bc2, b, t); CHECK(findBtn(bm2, ID_DOOR_SKIP) && bm2.activate(ID_DOOR_SKIP, b).kind == Intent::DoorSkip);   // tap again: undo
          b.door_auto = ""; Menu bm3(W, H); Canvas bc3(W, H); bm3.noteActivity(t); bm3.render(bc3, b, t); CHECK(!findBtn(bm3, ID_DOOR_SKIP) && !findBtn(bm3, ID_DOOR_TOGGLE)); }   // not in Park and nothing automatic pending: no button at all (no opening a door by hand while driving)
          { Model pk = cm(true, "closed"); pk.in_park = true; pk.door_auto = "open"; Menu bp(W, H); Canvas cp(W, H); bp.noteActivity(t); bp.render(cp, pk, t); CHECK(findBtn(bp, ID_DOOR_TOGGLE) && !findBtn(bp, ID_DOOR_SKIP)); }   // in Park, even with an automatic action pending: Open / Close
        { Model b = cm(true, "opening"); Menu bm(W, H); Canvas bc(W, H); bm.noteActivity(t); bm.render(bc, b, t); const UiButton* dt = findBtn(bm, ID_DOOR_TOGGLE);
          CHECK(dt && bm.activate(ID_DOOR_TOGGLE, b).kind == Intent::None); }                                     // moving: nothing to press
        { Model with = cm(true, "closed"), without = cm(false, ""); Menu m1(W, H), m2(W, H); Canvas c1(W, H), c2(W, H); m1.noteActivity(t); m2.noteActivity(t); m1.render(c1, with, t); m2.render(c2, without, t);
          const UiButton *p1 = findBtn(m1, ID_MEDIA_PLAY), *p2 = findBtn(m2, ID_MEDIA_PLAY), *l1 = findBtn(m1, ID_MEDIA_SWITCH), *l2 = findBtn(m2, ID_MEDIA_SWITCH);
          CHECK(!findBtn(m2, ID_DOOR_TOGGLE) && p1 && p2 && l1 && l2);
          if (p1 && p2 && l1 && l2) CHECK(p1->rect.x == p2->rect.x && p1->rect.y == p2->rect.y && p1->rect.w == p2->rect.w && l1->rect.x == l2->rect.x && l1->rect.w == l2->rect.w);   // the radio never moves or resizes
          save("combo-split-nodoor", c2, bg); }                                                               // no door reported: the right-hand part is just empty
        { Model b = cm(true, "open"); Menu bm(W, H); Canvas bc(W, H); bm.noteActivity(t); bm.render(bc, b, t); CHECK(bm.activate(ID_DOOR_TOGGLE, b).kind == Intent::DoorToggle); }
        // the slim Energy bar on its own (Split, one panel): two rows of three - power, 30 s, range on top; 5 / 15 / 30 mi along the bottom
        { Model b = cm(false, ""); b.pane_radio = false; Prefs one; one.split_panels = 1; b.prefs = one; b.layout = compute(Mode::Split, one, W, H, 640, 360, true, false, true, true);
          Rect r = b.layout.camera.rect; r.h = std::max(r.h, 130); b.layout.camera.rect = r;                                      // room for two rows
          Menu em(W, H); Canvas ec(W, H); em.render(ec, b, t); save("energy-bar-2rows", ec, bg); }
    }
    // ---- the Trips list: a row's touch area is exactly where the row is drawn (it was 42 px low once, after the tiles were made shorter) ----
    {
        Model tm = mk(Mode::Energy, true, false); tm.energy_shown = true; tm.energy_tabs = {"Energy", "Charging", "Trips", "Settings"}; tm.energy_tab = 2;
        for (int k = 0; k < 4; ++k) { Model::TripRow r; r.title = "Trip  Dec 1  06:4" + std::to_string(k); r.summary = "12.0 mi   3.1 mi/kWh"; r.kind = 0; tm.trip_rows.push_back(r); }
        Menu tmenu(W, H); Canvas tc(W, H); tmenu.noteActivity(t); tmenu.render(tc, tm, t);
        const int mg = (int)std::lround(28.0 * H / 720);
        for (int i = 0; i < 4; ++i) {
            const UiButton* rb = findBtn(tmenu, ID_TRIP_ROW0 + i); CHECK(rb != nullptr);
            if (!rb) continue;
            const int top = rb->rect.y + (int)std::lround(10.0 * H / 720);                         // each row draws a small coloured bar at its left, 10 px below its top
            auto px = [&](int x, int y, int k) { return c_at(tc, x, y, k); };
            const bool barHere = std::abs(px(mg + 3, top + 4, 0) - px(mg - 8, top + 4, 0)) + std::abs(px(mg + 3, top + 4, 1) - px(mg - 8, top + 4, 1)) + std::abs(px(mg + 3, top + 4, 2) - px(mg - 8, top + 4, 2)) > 30;
            const bool barNotAbove = std::abs(px(mg + 3, top - 8, 0) - px(mg - 8, top - 8, 0)) + std::abs(px(mg + 3, top - 8, 1) - px(mg - 8, top - 8, 1)) + std::abs(px(mg + 3, top - 8, 2) - px(mg - 8, top - 8, 2)) < 12;
            CHECK(barHere && barNotAbove);
        }
    }
    // ---- the window with Energy + Radio and the door strip; the Energy-only window with the slim bar's order ----
    {
        auto wm = [&](bool strip, bool door, const char* st) {
            Model b = mk(Mode::Pip, true, false); b.camera_enabled = false; b.pane_energy = true; b.pane_radio = true; b.pane_can_energy = true; b.pane_can_radio = true; b.energy_shown = true; b.radio_available = true;
            b.layout = compute(Mode::Pip, Prefs(), W, H, 640, strip ? 450 : 360, true, false, true, true); b.door_strip = strip;
            b.energy_big_a = "42.5 kW"; b.energy_big_a_label = "Power"; b.energy_big_b = "412"; b.energy_big_b_label = "Wh/mi (30 s)";
            const char* lb[4] = {"Average, last 5 mi", "Average, last 15 mi", "Average, last 30 mi", "Range at 15 mi average"}; const char* un[4] = {"Wh/mi", "Wh/mi", "Wh/mi", "mi"}; const char* vl[4] = {"389", "458", "458", "176"};
            for (int k = 0; k < 4; ++k) { Model::EnergyRow r; r.label = lb[k]; r.value = vl[k]; r.unit = un[k]; r.slot = k + 1; b.energy_rows.push_back(r); }
            if (door) { b.door_have = true; b.door_name = "cabin_garage"; b.door_state = st; b.door_ft = 212; }
            return b; };
        Model with = wm(true, true, "open"), without = wm(false, false, ""), off = wm(false, true, "open");   // a strip only while a door is shown; the window is shorter without it
        Menu m1(W, H), m2(W, H), m3(W, H); Canvas c1(W, H), c2(W, H), c3(W, H); m1.noteActivity(t); m2.noteActivity(t); m3.noteActivity(t); m1.render(c1, with, t); m2.render(c2, without, t); m3.render(c3, off, t);
        const Rect cam = with.layout.camera.rect, body = windowBody(cam, true), strip = windowStrip(cam); const PaneRects sub = stackPanes(body, true, true);
        CHECK(body.h + strip.h == cam.h && strip.h >= 40 && strip.y == body.y + body.h);
        CHECK(without.layout.camera.rect.h < with.layout.camera.rect.h && without.layout.camera.rect.w == with.layout.camera.rect.w);                    // no door: the window is shorter by the strip
        const UiButton *dt = findBtn(m1, ID_DOOR_TOGGLE), *p1 = findBtn(m1, ID_MEDIA_PLAY);
        CHECK(dt && p1 && !findBtn(m2, ID_DOOR_TOGGLE) && !findBtn(m3, ID_DOOR_TOGGLE));                  // no door reported / no strip: no button
        if (dt && p1) {
            CHECK(strip.contains(dt->rect.x, dt->rect.y) && strip.contains(dt->rect.x + dt->rect.w - 1, dt->rect.y + dt->rect.h - 1) && dt->rect.h >= 36);    // the button sits in the strip and is finger-sized
            CHECK(sub.radio.contains(p1->rect.x + p1->rect.w / 2, p1->rect.y + p1->rect.h / 2) && !p1->rect.intersects(dt->rect));                          // and the radio's buttons above it
            CHECK(m1.activate(ID_DOOR_TOGGLE, with).kind == Intent::DoorToggle);                                                                           // open: the button closes it
        }
        { Model sk = with; sk.door_auto = "close"; sk.in_park = false; Menu ms(W, H); Canvas cs(W, H); ms.noteActivity(t); ms.render(cs, sk, t);
          const UiButton *s1 = findBtn(ms, ID_DOOR_SKIP); CHECK(s1 && !findBtn(ms, ID_DOOR_TOGGLE) && dt && s1->rect.x == dt->rect.x && s1->rect.y == dt->rect.y && s1->rect.w == dt->rect.w && s1->rect.h >= 36); save("window-strip-skip", cs, bg); }   // the strip: Skip where Close was
        save("window-strip", c1, bg); save("window-strip-nodoor", c2, bg);
        // the Energy-only window: two rows of three, short labels
        Model en = wm(false, false, ""); en.pane_radio = false; en.layout = compute(Mode::Pip, Prefs(), W, H, 640, 360, true, false, true, true);
        Menu em(W, H); Canvas ec(W, H); em.render(ec, en, t); save("window-energy-grid", ec, bg);
    }
    // ---- Radio: controls along the bottom of the pane, and the Radio page (list, paging) ----
    {
        auto radioModel = [&](Mode md, int phase) {
            Model r = mk(md, true, false); r.camera_enabled = false; r.pane_radio = true; r.pane_can_radio = true; r.radio_available = true; r.radio_phase = phase;
            r.radio_name = "KXYZ Hits 101.5"; r.radio_title = "Artist - Song"; r.radio_has_station = true;
            r.radio_rows = {{"KXYZ Hits 101.5", true}, {"Jazz 24", false}, {"A very long station name that would run straight into the buttons beside it", false}};
            r.layout = compute(md, Prefs(), W, H, 640, 360, true, false, true, true);
            return r; };
        // pane controls: four buttons inside the pane, in the lower part, labelled by state; Prev/Next/Play give their intents
        for (Mode md : {Mode::Split, Mode::Pip}) {
            Menu rm(W, H); Canvas rc(W, H);
            Model rp = radioModel(md, 2); rm.render(rc, rp, t);
            const Rect pr = rp.layout.camera.rect;
            for (int id : {md == Mode::Pip ? ID_MEDIA_SWITCH : ID_MEDIA_PREV, ID_MEDIA_PLAY}) {
                const UiButton* b = findBtn(rm, id); CHECK(b != nullptr);
                if (b) { CHECK(b->rect.x >= pr.x && b->rect.y >= pr.y + pr.h / 2 && b->rect.x + b->rect.w <= pr.x + pr.w && b->rect.y + b->rect.h <= pr.y + pr.h); CHECK(b->rect.w >= 40 && b->rect.h >= (md == Mode::Pip ? 22 : 40)); if (md == Mode::Pip) CHECK(b->rect.h * 6 <= pr.h); }   // the overlay buttons are small: under a sixth of the pane
            }
            CHECK(rm.activate(ID_MEDIA_PLAY, rp).kind == Intent::RadioToggle);
            CHECK(alphaAt(rc, pr.x + pr.w / 2, pr.y + pr.h / 2) == 255);
            if (md == Mode::Split) save("radio-pane-split", rc, bg); else save("radio-pane-pip", rc, bg);
        }
        { Menu rm(W, H); Canvas rc(W, H); Model idle = radioModel(Mode::Split, 0); idle.radio_has_station = false; idle.radio_name.clear(); idle.radio_rows.clear();
          rm.render(rc, idle, t);                                                                                   // nothing to play: Play is disabled, the pane says so
          CHECK(findBtn(rm, ID_MEDIA_PLAY) && rm.activate(ID_MEDIA_PLAY, idle).kind == Intent::None); save("radio-pane-empty", rc, bg); }
        { Menu rm(W, H); Canvas rc(W, H); Model e = radioModel(Mode::Split, 3); e.radio_msg = "No internet: connect to Wi-Fi in Settings"; rm.render(rc, e, t); save("radio-pane-error", rc, bg);
          CHECK(rm.activate(ID_MEDIA_PLAY, e).kind == Intent::RadioToggle); }
        // nothing selected: the pane still has a way to pick one (List opens the page), and Play with no station is allowed when the list has rows
        { Menu rm(W, H); Canvas rc(W, H); Model none = radioModel(Mode::Split, 0); none.radio_has_station = false; none.radio_name.clear(); rm.render(rc, none, t);
          CHECK(!findBtn(rm, ID_RADIO_LIST));                                                                    // no List button: the logo opens the list
          Intent o = rm.activate(ID_RADIO_LIST, none); CHECK(o.kind == Intent::OpenRadio && rm.screen() == Screen::Radio); }
        // the slim bar (the phone keeps 5/6): two controls in one row at the right, text at the left, all inside a pane of about 1/6 of the height
        {
            Prefs sp; sp.split_ratio = 0.83;
            Model bar = radioModel(Mode::Split, 2); bar.prefs = sp; bar.layout = compute(Mode::Split, sp, W, H, 640, 360, true, false, true, true);
            const Rect pr = bar.layout.camera.rect; CHECK(pr.h <= H / 6 + 4 && pr.h >= H / 6 - 6 && pr.w == W);
            Menu rm(W, H); Canvas rc(W, H); rm.render(rc, bar, t);
            int y0 = -1, xmax = 0;
            for (int id : {ID_MEDIA_PREV, ID_MEDIA_PLAY, ID_MEDIA_NEXT, ID_MEDIA_SWITCH}) {
                const UiButton* b = findBtn(rm, id); CHECK(b != nullptr);
                if (b) { if (y0 < 0) y0 = b->rect.y; CHECK(b->rect.y == y0 && b->rect.x > pr.x + pr.h / 2 && b->rect.y >= pr.y && b->rect.y + b->rect.h <= pr.y + pr.h && b->rect.x + b->rect.w <= pr.x + pr.w); xmax = std::max(xmax, b->rect.x + b->rect.w); }
            }
            CHECK(xmax <= pr.x + pr.w * 4 / 5);                                                                     // the logo at the far left, then the four buttons, leave the text at least a fifth of the bar
            save("radio-bar", rc, bg);
            Model idle = bar; idle.radio_phase = 0; idle.radio_name.clear(); idle.radio_title.clear(); idle.radio_has_station = false; Menu rm2(W, H); Canvas rc2(W, H); rm2.render(rc2, idle, t); save("radio-bar-empty", rc2, bg);
            Model en = mk(Mode::Split, true, false); en.camera_enabled = false; en.pane_energy = true; en.energy_shown = true; en.prefs = sp;
            en.layout = compute(Mode::Split, sp, W, H, 640, 360, true, false, true, true);
            en.energy_big_a = "42.5 kW"; en.energy_big_a_label = "Power"; en.energy_big_b = "2.1"; en.energy_big_b_label = "mi/kWh (30 s)";
            for (int k = 0; k < 8; ++k) en.energy_rows.push_back({"Row " + std::to_string(k), std::to_string(k * 11), "V", k % 4});
            Menu em(W, H); Canvas ec(W, H); em.render(ec, en, t);
            const Rect er = en.layout.camera.rect; CHECK(er.h <= H / 6 + 4 && alphaAt(ec, er.x + er.w / 2, er.y + er.h / 2) == 255);
            save("energy-bar", ec, bg);
        }
        // a narrow bar: Prev / Next go (Play / Pause and Switch stay), so the text above the buttons keeps its room
        for (int w : {560, 420}) {
            Prefs sp; sp.split_ratio = 0.83; Model nb = radioModel(Mode::Split, 2); nb.prefs = sp; nb.layout = compute(Mode::Split, sp, W, H, 640, 360, true, false, true, true);
            nb.layout.camera.rect = {0, H - 120, w, 120};
            Menu rm(W, H); Canvas rc(W, H); rm.render(rc, nb, t);
            const Rect pr = nb.layout.camera.rect; int xmax = 0, cnt = 0;
            for (int id : {ID_MEDIA_PREV, ID_MEDIA_PLAY, ID_MEDIA_NEXT, ID_MEDIA_SWITCH}) if (const UiButton* b = findBtn(rm, id)) { ++cnt; xmax = std::max(xmax, b->rect.x + b->rect.w); CHECK(b->rect.x + b->rect.w <= pr.x + pr.w && b->rect.w >= 44); }
            CHECK(findBtn(rm, ID_MEDIA_PLAY) && findBtn(rm, ID_MEDIA_SWITCH) && (cnt == 4 || cnt == 2));
            if (w == 560) save("radio-bar-narrow", rc, bg);
        }
        // the window with the radio is half the height of a 16:9 picture (UiController gives it 640x180): logo tile at the left, the buttons right below the text and right of the tile
        {
            Model w = radioModel(Mode::Pip, 2); w.layout.camera.rect = {W - 370, 30, 360, 101};
            Menu rm(W, H); Canvas rc(W, H); rm.render(rc, w, t); const Rect pr = w.layout.camera.rect;
            const UiButton* l = findBtn(rm, ID_MEDIA_PLAY); const UiButton* p = findBtn(rm, ID_MEDIA_SWITCH); CHECK(l && p && !findBtn(rm, ID_MEDIA_PREV) && !findBtn(rm, ID_MEDIA_NEXT));   // the window: Play / Pause and Switch only
            if (l && p) { CHECK(l->rect.x >= pr.x + pr.w / 3 && l->rect.y >= pr.y + pr.h / 2 && p->rect.x + p->rect.w <= pr.x + pr.w && p->rect.y + p->rect.h <= pr.y + pr.h && l->rect.y == p->rect.y && l->rect.x + l->rect.w <= p->rect.x && l->rect.h >= 28); }
            save("radio-window-half", rc, bg);
        }
        // a small window (short but not wide, like the overlay on the truck): text on top, a row of small buttons below it, never text beside the buttons
        {
            Model sw = radioModel(Mode::Pip, 2); sw.layout.camera.rect = {W - 330, 30, 300, 190};
            Menu rm(W, H); Canvas rc(W, H); rm.render(rc, sw, t); const Rect pr = sw.layout.camera.rect; int cnt = 0;
            for (int id : {ID_MEDIA_SWITCH, ID_MEDIA_PLAY}) if (const UiButton* b = findBtn(rm, id)) {
                ++cnt; CHECK(b->rect.y >= pr.y + pr.h / 2 && b->rect.x >= pr.x && b->rect.x + b->rect.w <= pr.x + pr.w && b->rect.w >= 40 && b->rect.h * 3 <= pr.h);
            }
            CHECK(cnt == 2 && findBtn(rm, ID_MEDIA_PLAY));
            save("radio-window-small", rc, bg);
        }
        // the Radio quick link: in the pill whenever the radio exists, absent without it
        { Menu rm(W, H); Canvas rc(W, H); Model r = radioModel(Mode::FullAA, 0); r.pane_radio = false; rm.hide(); rm.open(); rm.render(rc, r, t);
          const UiButton* q = findBtn(rm, ID_RADIO_OPEN); CHECK(q != nullptr); if (q) CHECK(q->rect.x > W * 3 / 4);
          Menu rn(W, H); Canvas rc2(W, H); Model nr = r; nr.radio_available = false; rn.hide(); rn.open(); rn.render(rc2, nr, t); CHECK(!findBtn(rn, ID_RADIO_OPEN)); }
        { Menu rm(W, H); Canvas rc(W, H); Model cam = mk(Mode::Split, true, true); cam.radio_available = true; rm.render(rc, cam, t);              // not the Radio pane: no radio controls at all
          CHECK(!findBtn(rm, ID_MEDIA_PLAY) && !findBtn(rm, ID_MEDIA_PREV)); }
        // the Radio quick link in the pill opens the page (like the Energy bolt); the page shows the stations as two columns of buttons, pages, and a Nearby button; everything fits the window
        {
            Menu rm(W, H); Canvas rc(W, H); Model s = radioModel(Mode::Pip, 2); s.radio_pages = 3; s.radio_page = 1;
            rm.hide(); rm.open(); rm.render(rc, s, t);
            CHECK(findBtn(rm, ID_RADIO_OPEN)); Intent o = rm.activate(ID_RADIO_OPEN, s); CHECK(o.kind == Intent::OpenRadio && rm.screen() == Screen::Radio);
            rm.render(rc, s, t + 2); save("radio-page", rc, bg);
            for (int id : std::initializer_list<int>{ID_MEDIA_PLAY, ID_RADIO_NEARBY, ID_RADIO_ROW0, ID_RADIO_ROW0 + 1, ID_RADIO_ROW0 + 2, ID_RADIO_PAGE_PREV, ID_RADIO_PAGE_NEXT, ID_BACK}) {
                const UiButton* b = findBtn(rm, id); CHECK(b != nullptr);
                if (b) CHECK(b->rect.x >= 0 && b->rect.y >= 0 && b->rect.x + b->rect.w <= W && b->rect.y + b->rect.h <= H);
            }
            CHECK(!findBtn(rm, ID_RADIO_ROW0 + 3));                                                                  // only the three stations given
            Intent p0 = rm.activate(ID_RADIO_ROW0 + 1, s); CHECK(p0.kind == Intent::RadioPlayRow && p0.i == 1);
            Intent pp = rm.activate(ID_RADIO_PAGE_PREV, s); CHECK(pp.kind == Intent::RadioPage && pp.i == 0);
            Intent pn = rm.activate(ID_RADIO_PAGE_NEXT, s); CHECK(pn.kind == Intent::RadioPage && pn.i == 2);
            Intent nb = rm.activate(ID_RADIO_NEARBY, s); CHECK(nb.kind == Intent::RadioNearby);
            Intent tg = rm.activate(ID_MEDIA_PLAY, s); CHECK(tg.kind == Intent::RadioToggle);
            Intent bk = rm.activate(ID_BACK, s); CHECK(rm.screen() == Screen::Hidden);                             // back leaves the page
            // a full page of twelve stations (two columns of six) still fits, in two columns, with the names inside the buttons; an empty list says what to do instead of showing nothing
            Model five = s; five.radio_pages = 1; five.radio_page = 0; five.radio_rows.clear(); for (int i = 0; i < kRadioPerPage; ++i) five.radio_rows.push_back({"Station " + std::to_string(i) + (i == 3 ? " with a rather long name that must be cut" : ""), i == 0});
            Menu m5(W, H); Canvas c5(W, H); m5.hide(); m5.open(); m5.render(c5, five, t); m5.activate(ID_RADIO_OPEN, five); m5.render(c5, five, t + 3);
            for (int i = 0; i < kRadioPerPage; ++i) { const UiButton* b = findBtn(m5, ID_RADIO_ROW0 + i); CHECK(b != nullptr); if (b) CHECK(b->rect.y + b->rect.h <= H - 40 && b->rect.x >= 0 && b->rect.x + b->rect.w <= W); }
            { const UiButton* a = findBtn(m5, ID_RADIO_ROW0); const UiButton* b = findBtn(m5, ID_RADIO_ROW0 + 1); const UiButton* c2 = findBtn(m5, ID_RADIO_ROW0 + 2);
              CHECK(a && b && c2 && a->rect.y == b->rect.y && b->rect.x > a->rect.x + a->rect.w - 1 && c2->rect.x == a->rect.x && c2->rect.y > a->rect.y); }              // two columns, filled row by row
            CHECK(!findBtn(m5, ID_RADIO_PAGE_NEXT)); save("radio-page-five", c5, bg);
            Model none = s; none.radio_rows.clear(); none.radio_pages = 1; none.radio_has_station = false; none.radio_name.clear();
            Menu m0(W, H); Canvas c0(W, H); m0.hide(); m0.open(); m0.render(c0, none, t); m0.activate(ID_RADIO_OPEN, none); m0.render(c0, none, t + 4);
            CHECK(!findBtn(m0, ID_RADIO_ROW0) && findBtn(m0, ID_RADIO_NEARBY)); (void)bk;
        }
    }
    // ---- Settings: with everything on the page still fits; Phone Bluetooth is a two-tap button; the removed rows are gone ----
    {
        Menu sm(W, H); Canvas sc(W, H);
        Model s = mk(Mode::FullAA, true, true); s.camera_enabled = true; s.pane_can_energy = true; s.pane_can_radio = true; s.energy_shown = true; s.wifi_available = true; s.phones_available = true; s.radio_available = true;
        sm.hide(); sm.open(); sm.render(sc, s, t); sm.activate(ID_SETTINGS, s); sm.render(sc, s, t + 1);
        for (int id : {ID_THEME_AUTO, ID_PHONES_FORGET, ID_WIFI_OPEN, ID_OBD_OPEN}) { const UiButton* b = findBtn(sm, id); CHECK(b != nullptr); if (b) CHECK(b->rect.y + b->rect.h <= H - 40); }
        CHECK(sm.screen() == Screen::Settings && !findBtn(sm, ID_RADIO_OPEN));                                       // the Radio page has its own pill button now
        CHECK(sm.activate(ID_PHONES_FORGET, s).kind == Intent::None);                                               // first tap only arms
        CHECK(sm.activate(ID_PHONES_FORGET, s).kind == Intent::ForgetPhones);
        save("settings-full", sc, bg);
        Model n = s; n.phones_available = false; Menu nm(W, H); Canvas nc(W, H); nm.hide(); nm.open(); nm.render(nc, n, t); nm.activate(ID_SETTINGS, n); nm.render(nc, n, t + 1); CHECK(!findBtn(nm, ID_PHONES_FORGET));
    }
    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
