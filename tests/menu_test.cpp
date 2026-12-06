// Host test for Menu: state machine + rendering.
// g++ -std=c++17 -O1 -pthread -DAA_BRIDGE_DEBUG_SENSORS -Isrc -Isrc/ui tests/menu_test.cpp src/ui/Menu.cpp src/ui/Gfx.cpp src/ui/FontData.cpp src/ui/IconData.cpp \
//     src/ui/Placeholder.cpp src/ui/PlaceholderData.cpp -o /tmp/menu_test && /tmp/menu_test 1042 1080 && /tmp/menu_test 1280 720
// Renders are saved as /tmp/menu-<name>.ppm.
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include "../src/ui/Menu.h"
#include "../src/ui/Image.h"
#include "png_fixture.h"
#include <unistd.h>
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
static int G(int a1080, int a720) { const double k = std::clamp((H - 720) / 360.0, 0.0, 1.0); return a720 + (int)std::lround((a1080 - a720) * k); }   // design token (same as Menu::G)
static const uint8_t* px(const Canvas& c, int x, int y) { return c.data() + ((size_t)y * c.w() + x) * 4; }
static bool near(const uint8_t* p, int r, int g, int b, int tol = 12) { return std::abs(p[0] - r) <= tol && std::abs(p[1] - g) <= tol && std::abs(p[2] - b) <= tol; }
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

    // ---- any touch anywhere wakes the top-centre control bar (5 tiles, inside the fixed bar region); the touch itself still goes to the phone ----
    CHECK(m.noteActivity(t) == true);                                                 // it woke something that needs drawing
    m.render(c, aa, t);
    CHECK(m.barOpen(aa) && findBtn(m, ID_MODE_AA) && findBtn(m, ID_MODE_CAM) && findBtn(m, ID_MODE_PIP) && findBtn(m, ID_MODE_SPLIT) && findBtn(m, ID_SETTINGS) && m.buttons().size() == 5);
    { Rect hr = handleRect(W, H), br = m.barRect();
      for (auto& b : m.buttons()) CHECK(b.rect.w == kBarTile && b.rect.h == kBarTile && b.rect.x >= hr.x && b.rect.y >= hr.y && b.rect.x + b.rect.w <= hr.x + hr.w && b.rect.y + b.rect.h <= hr.y + hr.h);
      CHECK(br.x >= hr.x && br.x + br.w <= hr.x + hr.w && br.y + br.h <= hr.y + hr.h);                                       // the bar lies inside the cheap layer's region
      CHECK(br.y == 12 && br.h == 66 && br.w == barWidth(5, 1) && std::abs(br.x - (W - br.x - br.w)) <= 1);                     // top 12 px, centred, 5 tiles + 1 separator
      for (auto& b : m.buttons()) CHECK(b.rect.y == br.y + 7);                                                                    // one row: 1 px border + 6 px padding
      const UiButton* sel = findBtn(m, ID_MODE_AA); const UiButton* rest = findBtn(m, ID_MODE_CAM);
      CHECK(near(px(c, sel->rect.x + sel->rect.w / 2, sel->rect.y + 3), 0x2F, 0x80, 0xFF));                                       // selected mode tile: filled blue
      CHECK(near(px(c, rest->rect.x + rest->rect.w / 2, rest->rect.y + 3), 0x14, 0x1A, 0x26) && px(c, rest->rect.x + rest->rect.w / 2, rest->rect.y + 3)[3] < 255); }   // others: bar background
    CHECK(!m.needsPanel(aa));                                                         // still the cheap small layer with live AA
    save("aa-bar", c, bg);
    CHECK(m.noteActivity(t + 500) == false);                                          // already awake: no redraw needed
    // touches outside the pill are NOT absorbed: the router sends them on to the phone
    { InputRouter r; r.configure(W, H, W, H, W, H); r.setButtons(m.buttons()); r.setLayout(aa.layout);
      auto hit = r.route(W / 2, H / 2, Action::Down); CHECK(hit.target == Target::Phone); r.route(W / 2, H / 2, Action::Up);
      Rect pb = findBtn(m, ID_MODE_CAM)->rect; hit = r.route(pb.x + 5, pb.y + 5, Action::Down); CHECK(hit.target == Target::Ui && hit.ui_id == ID_MODE_CAM); r.route(pb.x + 5, pb.y + 5, Action::Up); }
    // it disappears by itself a few seconds after the LAST touch (each touch restarts the timer)
    m.noteActivity(t + 2500);
    CHECK(!m.tick(t + 4500));                                                         // 2 s after the last touch: still there
    CHECK(m.tick(t + 7000));                                                          // 4.5 s after: time to redraw without it
    m.render(c, aa, t + 7000); CHECK(m.buttons().empty() && !m.barOpen(aa));
    // choosing a mode keeps the bar for the usual few seconds, then it goes
    Intent it = m.activate(ID_MODE_SPLIT, aa); CHECK(it.kind == Intent::SetMode && it.i == (int)Mode::Split && m.screen() == Screen::Home);
    m.noteActivity(t + 8000); CHECK(!m.tick(t + 10000)); CHECK(m.tick(t + 13000) && m.screen() == Screen::Hidden);
    // the bar never closes by itself in the full-screen camera; there it is simply always there (same rule as the old pill)
    Model cam = mk(Mode::FullCam, true, true);
    m.hide(); m.render(c, cam, t + 100000);                    // nobody touched for ages
    CHECK(m.screen() == Screen::Hidden && m.barOpen(cam) && findBtn(m, ID_MODE_AA) && !findBtn(m, ID_HANDLE));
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
      CHECK(cl->rect.x + cl->rect.w == cr.x + cr.w - 10 && cl->rect.y + cl->rect.h == cr.y + cr.h - 10 && mx->rect.x + mx->rect.w + 8 == cl->rect.x);   // bottom-right, inset 10, 8 apart
      CHECK(mx->rect.w == 52 && mx->rect.h == 52 && cl->rect.w == 52 && cl->rect.h == 52);
      { Prefs bp; bp.pip_py = 1.0; Model pr = mk(Mode::Pip, true, false, bp); pr.precond_shown = true; pr.precond = 1; pr.energy_shown = true;   // as the prototype's "pip" capture
        Menu mp(W, H); mp.noteActivity(t); mp.render(c, pr, t); save("pip", c, bg);                                                              // (camera art stands in for the video)
        const Rect r = pr.layout.camera.rect; CHECK(alphaAt(c, r.x, r.y + r.h - 1) < 255 && alphaAt(c, r.x + r.w / 2, r.y + r.h / 2) == 255);   // rounded corner
        CHECK(near(px(c, findBtn(mp, ID_PRECOND)->rect.x + 26, findBtn(mp, ID_PRECOND)->rect.y + 3), 0xF2, 0xB5, 0x3A)); }                    // Precondition on: amber tile
      CHECK(mm.activate(ID_PANE_MAX, pip).kind == Intent::SetMode && mm.activate(ID_PANE_MAX, pip).i == (int)Mode::FullCam);
      CHECK(mm.activate(ID_PANE_CLOSE, pip).i == (int)Mode::FullAA);                                                                // close -> full-screen Android Auto
      Model sp = mk(Mode::Split, true, true); mm.render(c, sp, t); save("split-live", c, bg);
      CHECK(!findBtn(mm, ID_PANE_PIP) && !findBtn(mm, ID_PANE_MAX) && !findBtn(mm, ID_PANE_CLOSE));                                // split has NO window buttons (by design)
      CHECK(!findBtn(mm, ID_SPLIT_HANDLE));                                                                                        // no grab band unless config split_drag
      { Model en = sp; en.split_drag_enabled = true; mm.render(c, en, t); CHECK(findBtn(mm, ID_SPLIT_HANDLE) && findBtn(mm, ID_SPLIT_HANDLE)->rect.w == W); }
      { Model dr = sp; dr.split_drag_enabled = true; dr.split_dragging = true; dr.split_edge = -1; mm.render(c, dr, t); save("split-dragging-top", c, bg);
        dr.split_edge = 0; dr.layout = compute(Mode::Split, dr.prefs, W, H, 1280, 720, true, true); mm.render(c, dr, t); save("split-dragging", c, bg); }
      { Model tm = sp; tm.mode_changed_ms = t; mm.noteActivity(t); mm.render(c, tm, t + 100); save("mode-toast", c, bg); }
      { // a small PiP dragged to the top centre sits under the control bar: its buttons must never be covered by it
        Prefs bp; bp.pip_frac = 0.30; bp.pip_px = 0.5; bp.pip_py = 0.0; Model top = mk(Mode::Pip, true, true, bp); Menu mb(W, H); mb.noteActivity(t); mb.render(c, top, t); save("pip-top-buttons", c, bg);
        for (int id : {ID_PANE_MAX, ID_PANE_CLOSE}) { Rect b = findBtn(mb, id)->rect; CHECK(!mb.barRect().intersects(b) && b.y + b.h <= H); }
        CHECK(findBtn(mb, ID_MODE_AA)); }                                           // the bar (awake) is there too, and the buttons dodge it
      Model pp = mk(Mode::Pip, false, false); mm.render(c, pp, t); CHECK(findBtn(mm, ID_PANE_MAX) && findBtn(mm, ID_PANE_CLOSE));   // also on a placeholder window
      Model ful = mk(Mode::FullAA, true, true); mm.render(c, ful, t); CHECK(!findBtn(mm, ID_PANE_MAX)); }

    // ---- full-screen camera bar: Fit/Fill, Mirror, Flip, Reset (zoomed only), Zone (live camera only) ----
    { Prefs p; Model fc = mk(Mode::FullCam, true, true, p); Menu mm(W, H); mm.render(c, fc, t); save("cam-bar", c, bg);
      for (int id : {ID_CAM_FIT, ID_CAM_MIRROR, ID_CAM_FLIP, ID_CAM_RESET, ID_CAM_ZONE}) CHECK(findBtn(mm, id));
      { Rect b = findBtn(mm, ID_CAM_FIT)->rect; CHECK(b.y + b.h <= H && b.h >= 52 && b.x >= 0); }
      it = mm.activate(ID_CAM_FIT, fc); CHECK(it.kind == Intent::SetCamFill && it.i == 1);
      it = mm.activate(ID_CAM_MIRROR, fc); CHECK(it.kind == Intent::SetCamMirror && it.i == 1);
      it = mm.activate(ID_CAM_FLIP, fc); CHECK(it.kind == Intent::SetCamFlip && it.i == 1);
      CHECK(mm.activate(ID_CAM_RESET, fc).kind == Intent::None);                                                                   // not zoomed -> disabled
      p.cam_fill = p.cam_mirror = p.cam_flip = true; p.cam_zoom = 2.5; Model on = mk(Mode::FullCam, true, true, p); mm.render(c, on, t); save("cam-bar-on", c, bg);
      CHECK(mm.activate(ID_CAM_FIT, on).i == 0 && mm.activate(ID_CAM_MIRROR, on).i == 0 && mm.activate(ID_CAM_FLIP, on).i == 0);   // toggles go back
      CHECK(mm.activate(ID_CAM_RESET, on).kind == Intent::ResetCamView);
      Model off = mk(Mode::FullCam, true, false); mm.render(c, off, t); CHECK(mm.activate(ID_CAM_ZONE, off).kind == Intent::None);   // no live camera: no zone editing
      mm.render(c, fc, t); it = mm.activate(ID_CAM_ZONE, fc); CHECK(it.kind == Intent::BeginZoneEdit && mm.zoneEditing()); }

    // ---- staged preconditioning toggle: 6 bar tiles inside the bar region; OFF and ON must look clearly different (ON = amber tile); a tap asks for the opposite state ----
    {   Menu pm(W, H); Model pa = mk(Mode::FullAA, true, true); pa.precond_shown = true;
        pm.noteActivity(t); pm.render(c, pa, t);
        CHECK(pm.buttons().size() == 6 && findBtn(pm, ID_PRECOND));
        { Rect hr = handleRect(W, H); for (auto& b : pm.buttons()) CHECK(b.rect.w == kBarTile && b.rect.h == kBarTile && b.rect.x >= hr.x && b.rect.x + b.rect.w <= hr.x + hr.w && b.rect.y + b.rect.h <= hr.y + hr.h);
          CHECK(pm.barRect().w == barWidth(6, 2)); }
        save("bar-precond-off", c, bg);
        Rect pr = findBtn(pm, ID_PRECOND)->rect; const int cx = pr.x + pr.w / 2, cy = pr.y + pr.h - 3;
        std::vector<uint8_t> offPx(c.data() + ((size_t)cy * c.w() + cx) * 4, c.data() + ((size_t)cy * c.w() + cx) * 4 + 4);
        Intent pi = pm.activate(ID_PRECOND, pa); CHECK(pi.kind == Intent::SetPrecond && pi.i == 1);
        pa.precond = 1; pm.render(c, pa, t); save("bar-precond-on", c, bg);
        const uint8_t* onPx = c.data() + ((size_t)cy * c.w() + cx) * 4;
        CHECK(onPx[3] == 255 && onPx[0] > 200 && onPx[2] < 60);                                    // solid orange fill when ON
        CHECK(!(offPx[3] == 255 && offPx[0] > 200 && offPx[2] < 60));                              // not orange when OFF
        pi = pm.activate(ID_PRECOND, pa); CHECK(pi.kind == Intent::SetPrecond && pi.i == 0);
        Model p5 = mk(Mode::FullAA, true, true); pm.render(c, p5, t); CHECK(pm.buttons().size() == 5 && !findBtn(pm, ID_PRECOND));   // feature off -> no Precondition tile
        // everything on (Energy + Precondition): 7 identical tiles, 2 separators, 436 px, centred (README: x 303 at 1042, 129 at 694)
        Model p7 = mk(Mode::FullAA, true, true); p7.precond_shown = true; p7.energy_shown = true; pm.render(c, p7, t); save("bar-full", c, bg);
        CHECK(pm.buttons().size() == 7 && pm.barRect().w == 436 && pm.barRect().x == (W - 436) / 2 && pm.barRect().y == 12);
        { std::vector<int> xs; for (auto& b : pm.buttons()) { CHECK(b.rect.w == 52 && b.rect.h == 52); xs.push_back(b.rect.x); }
          std::sort(xs.begin(), xs.end()); for (size_t i = 1; i < xs.size(); ++i) CHECK(xs[i] - xs[i - 1] == 56 || xs[i] - xs[i - 1] == 56 + 13 + 4);   // 4 px gap, or a separator group
          const Rect hr = handleRect(W, H); CHECK(pm.barRect().x >= hr.x && pm.barRect().x + pm.barRect().w <= hr.x + hr.w); }
        CHECK(!findBtn(pm, ID_CAM_FLIP) && !findBtn(pm, ID_CAM_MIRROR));                                               // no Flip / Mirror in the bar
    }

    // ---- Settings: opaque page, X left, Debug right, all five start screens, no auto-hide, no driving lock ----
    Model md = mk(Mode::Pip, true, true); md.moving = true; md.build = "buildroot-20250101";
    m.hide(); m.open(); m.render(c, md, t);
    it = m.activate(ID_SETTINGS, md); CHECK(m.screen() == Screen::Settings);
    md.prefs.start_mode = Mode::Pip; md.prefs.pip_corner = Corner::BR; md.prefs.pip_size = PipSize::M; md.prefs.split_ratio = 0.5;
    m.render(c, md, t); save("settings", c, bg);
    { const UiButton* x = findBtn(m, ID_CLOSE); const UiButton* dbg = findBtn(m, ID_DEBUG);
      CHECK(x && dbg && x->rect.x < dbg->rect.x && x->rect.x < W / 3 && dbg->rect.x > W / 2);                                       // X left, Debug right
      CHECK(alphaAt(c, 2, 2) == 255 && near(px(c, 2, H / 2), 0x1A, 0x21, 0x30, 2));                                                 // flat navy page (nothing shows through)
      CHECK(x->rect.w == 52 && x->rect.h == 52 && dbg->rect.h == 52 && x->rect.y + x->rect.h <= G(84, 64));                         // header 84 / 64
      CHECK(m.pageBottom() <= H - G(56, 48)); }                                                                                       // content ends above the footer band
    for (int id : {ID_START_AA, ID_START_CAM, ID_START_SPLIT, ID_START_PIP, ID_START_LAST, ID_THEME_AUTO, ID_THEME_DARK, ID_THEME_LIGHT}) CHECK(findBtn(m, id));
    CHECK(!findBtn(m, ID_START_SETTINGS));
    { const UiButton* v = findBtn(m, ID_GPS_VEHICLE); const UiButton* ph = findBtn(m, ID_GPS_PHONE); CHECK(v && ph && v->rect.y == ph->rect.y && v->rect.x < ph->rect.x);   // GPS source row, Vehicle selected by default
      it = m.activate(ID_GPS_PHONE, md); CHECK(it.kind == Intent::SetGpsSource && it.i == 1); }                                                                                            // "start on Settings" is no longer offered
    { const UiButton* a = findBtn(m, ID_START_AA); const UiButton* l = findBtn(m, ID_START_LAST); const UiButton* t3 = findBtn(m, ID_SPLIT_33);
      CHECK(a && l && a->rect.y == l->rect.y && a->rect.x < l->rect.x && a->rect.x == G(48, 24) && l->rect.x + l->rect.w == W - G(48, 24));   // full-width segmented control
      CHECK(a->rect.h == 52 && std::abs(a->rect.w - l->rect.w) <= 4);                                                              // equal segments
      CHECK(t3 && t3->rect.x == G(48, 24) && t3->rect.y > a->rect.y);                                                            // next block below, also full width
      it = m.activate(ID_THEME_LIGHT, md); CHECK(it.kind == Intent::SetTheme && it.i == 2);
      md.light = true; m.render(c, md, t); save("settings-light", c, bg);
      { int sum = 0; for (int dx = -20; dx <= 20; ++dx) sum += px(c, W / 2 + dx, H - G(140, 100))[0]; CHECK(sum / 41 > 200); }        // light page: bright background (empty band above the footer)
      md.light = false; }
    it = m.activate(ID_START_CAM, md); CHECK(it.kind == Intent::SetStart && it.i == (int)Mode::FullCam && m.screen() == Screen::Settings);
    it = m.activate(ID_START_AA, md); CHECK(it.kind == Intent::SetStart && it.i == (int)Mode::FullAA);
    it = m.activate(ID_CORNER_TL, md); CHECK(it.kind == Intent::SetCorner && it.i == (int)Corner::TL);
    it = m.activate(ID_SIZE_L, md); CHECK(it.kind == Intent::SetSize && it.i == (int)PipSize::L);
    it = m.activate(ID_REV_ON, md); CHECK(it.kind == Intent::SetAutoCam && it.i == 1);
    CHECK(!m.tick(t + 10 * 60 * 1000) && m.screen() == Screen::Settings);                                                            // no auto-close, ever
    // a settings page whose start screen is Settings highlights it (and not the mode)
    { Model ss = md; ss.prefs.start_settings = true; m.render(c, ss, t); save("settings-start-settings", c, bg); }
    { Model hw = md; hw.home_wifi = "192.0.2.10"; m.render(c, hw, t); save("settings-home-wifi", c, bg); }   // Home Wi-Fi chip green: on the home network
    { Model zn = md; zn.prefs.roi = {0.1, 0.1, 0.5, 0.5}; m.render(c, zn, t); save("settings-zone", c, bg);                         // a zone set: "Clear" in the safe-zone row
      CHECK(findBtn(m, ID_ZONE_RESET) && findBtn(m, ID_ZONE_EDIT) && m.activate(ID_ZONE_RESET, zn).kind == Intent::ResetRoi); }
    { Model np = md; np.phone = false; np.camera = false; m.render(c, np, t); save("settings-nophone", c, bg); }
    m.render(c, md, t);
    // ---- Settings > Experimental: HD calling, hardware video decode, Split divider drag (moved from Debug). X (ID_BACK) returns to Settings ----
    { const UiButton* exb = findBtn(m, ID_EXPERIMENTAL); const UiButton* dbg = findBtn(m, ID_DEBUG);
      CHECK(exb && dbg && exb->rect.x < dbg->rect.x && dbg->rect.x + dbg->rect.w >= exb->rect.x + exb->rect.w);                    // Debug stays rightmost
      it = m.activate(ID_EXPERIMENTAL, md); CHECK(it.kind == Intent::None && m.screen() == Screen::Experimental);
      m.render(c, md, t); save("experimental", c, bg);
      CHECK(findBtn(m, ID_BACK) && findBtn(m, ID_BACK)->rect.x < W / 3);
      // HD calling: 3 segments. The others are toggle rows: the whole row is one hit target carrying the id that asks for the opposite state.
      for (int id : {ID_EXP_HD_OFF, ID_EXP_HD_PROBE, ID_EXP_HD_ON, ID_EXP_HWDEC_ON, ID_EXP_HOMEWIFI_ON, ID_DBG_SPLITDRAG_ON}) CHECK(findBtn(m, id));
      for (int id : {ID_EXP_HWDEC_OFF, ID_EXP_HOMEWIFI_OFF, ID_DBG_SPLITDRAG_OFF}) CHECK(!findBtn(m, id));
      { const UiButton* o = findBtn(m, ID_EXP_HD_OFF); const UiButton* p = findBtn(m, ID_EXP_HD_PROBE); const UiButton* n = findBtn(m, ID_EXP_HD_ON); CHECK(o && p && n && o->rect.x < p->rect.x && p->rect.x < n->rect.x); }
      { const UiButton* r = findBtn(m, ID_EXP_HWDEC_ON); CHECK(r && r->rect.x == G(48, 24) && r->rect.w == W - 2 * G(48, 24) && r->rect.h >= 62); }
      { Model on = md; on.prefs.exp_hw_decode = true; on.prefs.exp_home_wifi = true; m.render(c, on, t); save("experimental-on", c, bg);
        CHECK(findBtn(m, ID_EXP_HWDEC_OFF) && !findBtn(m, ID_EXP_HWDEC_ON) && findBtn(m, ID_EXP_HOMEWIFI_OFF)); CHECK(m.pageBottom() <= H - G(56, 48)); }
      { Model ex = md; ex.prefs.exp_home_wifi = true; m.render(c, ex, t); save("experimental", c, bg); }                         // as the prototype: Home Wi-Fi on
      it = m.activate(ID_EXP_HD_PROBE, md); CHECK(it.kind == Intent::SetExpHdCalling && it.i == 1);
      it = m.activate(ID_EXP_HD_ON, md); CHECK(it.kind == Intent::SetExpHdCalling && it.i == 2);
      it = m.activate(ID_EXP_HD_OFF, md); CHECK(it.kind == Intent::SetExpHdCalling && it.i == 0);
      it = m.activate(ID_EXP_HWDEC_ON, md); CHECK(it.kind == Intent::SetExpHwDecode && it.i == 1);
      it = m.activate(ID_EXP_HWDEC_OFF, md); CHECK(it.kind == Intent::SetExpHwDecode && it.i == 0);
      it = m.activate(ID_EXP_HOMEWIFI_ON, md); CHECK(it.kind == Intent::SetExpHomeWifi && it.i == 1);
      CHECK(findBtn(m, ID_EXP_SPLITCOVER_ON)); it = m.activate(ID_EXP_SPLITCOVER_ON, md); CHECK(it.kind == Intent::SetExpSplitCover && it.i == 1);
      CHECK(findBtn(m, ID_EXP_WAKEZONE_ON)); it = m.activate(ID_EXP_WAKEZONE_ON, md); CHECK(it.kind == Intent::SetExpWakeZone && it.i == 1);
      it = m.activate(ID_DBG_SPLITDRAG_ON, md); CHECK(it.kind == Intent::SetSplitDrag && it.i == 1);
      it = m.activate(ID_DBG_SPLITDRAG_OFF, md); CHECK(it.kind == Intent::SetSplitDrag && it.i == 0);
      for (auto& b : m.buttons()) if (b.id != ID_NONE) CHECK(b.rect.x >= 0 && b.rect.x + b.rect.w <= W && b.rect.y >= 0 && b.rect.y + b.rect.h <= H);   // fits at both geometries
      // footer: left hint (fixed text) and the right-aligned build tag never overlap (footer band centre line)
      Model fe = md; fe.software_line = "buildroot-20250102d, slot B"; m.render(c, fe, t); save("experimental-fit", c, bg);
      auto light = [&](int x, int y) { const uint8_t* p = c.data() + (y * W + x) * 4; return p[0] > 140 && p[1] > 140 && p[2] > 140 && p[2] < 230; };
      int fy = H - G(56, 48) / 2, run = 0, best = 0, lit = 0; for (int x = 0; x < W; x++) lit += light(x, fy) || light(x, fy - 3);
      CHECK(lit > 0);                                                                                     // the probe line really crosses the footer text
      for (int x = G(48, 24) + 2; x < W - G(48, 24) - 2; x++) { if (light(x, fy) || light(x, fy - 3) || light(x, fy + 3)) run = 0; else run++; best = std::max(best, run); }
      CHECK(best >= 16);
      it = m.activate(ID_BACK, md); CHECK(m.screen() == Screen::Settings); }
    // ---- Settings > Connections: Bluetooth (phone radio, bonded phones with a two-tap Forget, the vehicle), Wi-Fi, Reset Bluetooth. Fixed height ----
    { m.render(c, md, t);
      const UiButton* cn = findBtn(m, ID_CONNECTIONS); const UiButton* exb = findBtn(m, ID_EXPERIMENTAL); const UiButton* dbg = findBtn(m, ID_DEBUG);
      CHECK(cn && exb && dbg && cn->rect.x + cn->rect.w <= exb->rect.x && exb->rect.x + exb->rect.w <= dbg->rect.x);     // Connections | Experimental | Debug, none overlapping
      CHECK(cn && cn->rect.h == 52 && cn->rect.y >= 0 && cn->rect.y + cn->rect.h <= G(84, 64));
      { const int titleEnd = G(48, 24) - 12 + 52 + 16 + c.textWidth("Settings", G(24, 20), true); CHECK(cn && titleEnd + 16 <= cn->rect.x); }   // clear of the title
      { int lit = 0; for (int x = G(48, 24) - 12 + 52 + 16 + c.textWidth("Settings", G(24, 20), true) + 2; x < cn->rect.x - 1; ++x) for (int y = 8; y < G(84, 64) - 8; ++y) { const uint8_t* q = px(c, x, y); lit += q[0] > 140 && q[1] > 140 && q[2] > 140; }
        CHECK(lit == 0); }                                                                                                  // nothing drawn between the title and the button
      it = m.activate(ID_CONNECTIONS, md); CHECK(it.kind == Intent::None && m.screen() == Screen::Connections);
      CHECK(m.needsPanel(md) && !m.tick(t + 600000) && m.screen() == Screen::Connections);                                  // opaque page, never times out
      Model cm = md; cm.software_line = "buildroot-20250102d, slot B"; cm.bt_phone_radio = "AA-Bridge"; cm.bt_vehicle_radio = "Pixel"; cm.bt_vehicle_paired = 0;
      { Model::BtDevice a; a.name = "Galaxy S24"; a.addr = "AA:BB:CC:00:11:22"; a.connected = true;
        Model::BtDevice b; b.name = "Phone"; b.addr = "AA:BB:CC:33:44:55"; b.refused = 5; cm.bt_phones = {a, b}; }
      auto light = [&](int x, int y) { const uint8_t* q = px(c, x, y); return q[0] > 140 && q[1] > 140 && q[2] > 140 && q[2] < 230; };
      auto checkPage = [&](const Model& pm, const char* name, int phones) {
        m.render(c, pm, t); save(name, c, bg);
        CHECK(findBtn(m, ID_BACK) && findBtn(m, ID_BACK)->rect.x < W / 3);
        CHECK(m.pageBottom() <= H - G(56, 48));                                                                             // fits above the footer band: no scrolling
        const UiButton* rs = findBtn(m, ID_BT_RESET);
        CHECK(rs && rs->rect.x == G(48, 24) && rs->rect.x + rs->rect.w == W - G(48, 24) && rs->rect.y >= G(84, 64) && rs->rect.y + rs->rect.h <= H - G(56, 48) && rs->rect.h == G(68, 56));
        for (int i = 0; i < phones; ++i) { const UiButton* f = findBtn(m, ID_BT_FORGET0 + i);
          CHECK(f && f->rect.h == 52 && f->rect.x + f->rect.w == W - G(48, 24) && f->rect.y >= G(84, 64) && f->rect.y + f->rect.h <= H - G(56, 48) && (!rs || f->rect.y + f->rect.h < rs->rect.y)); }
        CHECK(!findBtn(m, ID_BT_FORGET0 + phones));
        for (auto& b : m.buttons()) if (b.id != ID_NONE) CHECK(b.rect.x >= 0 && b.rect.x + b.rect.w <= W && b.rect.y >= 0 && b.rect.y + b.rect.h <= H);
        for (auto& a : m.buttons()) for (auto& b : m.buttons()) if (a.id != ID_NONE && b.id != ID_NONE && a.id < b.id) CHECK(!a.rect.intersects(b.rect));
        if (phones >= 2) {                                                                                                  // Forget is hit-testable through the router
          InputRouter r; r.configure(W, H, W, H, W, H); r.setButtons(m.buttons()); r.setLayout(pm.layout); const Rect fr = findBtn(m, ID_BT_FORGET0 + 1)->rect;
          auto hit = r.route(fr.x + fr.w / 2, fr.y + fr.h / 2, Action::Down); CHECK(hit.target == Target::Ui && hit.ui_id == ID_BT_FORGET0 + 1); r.route(fr.x + fr.w / 2, fr.y + fr.h / 2, Action::Up); }
        int fy = H - G(56, 48) / 2, run = 0, best = 0, seen = 0;                                                            // footer: left text and the tag never touch
        for (int x = G(48, 24) + 2; x < W - G(48, 24) - 2; x++) { const bool l = light(x, fy) || light(x, fy - 3) || light(x, fy + 3); seen += l; if (l) run = 0; else run++; best = std::max(best, run); }
        CHECK(seen > 0 && best >= 16);
      };
      checkPage(cm, "connections-unpaired", 2);
      { const Rect f0 = findBtn(m, ID_BT_FORGET0)->rect, f1 = findBtn(m, ID_BT_FORGET0 + 1)->rect;
        CHECK((f1.y + f1.h / 2) - (f0.y + f0.h / 2) > 64); }                                                               // the refused phone's row carries its advice (taller than a bare row)
      it = m.activate(ID_BT_FORGET0 + 1, cm); CHECK(it.kind == Intent::None);                                              // first tap arms only
      m.render(c, cm, t + 1000); save("connections-armed", c, bg);
      { const Rect f1 = findBtn(m, ID_BT_FORGET0 + 1)->rect; CHECK(near(px(c, f1.x + 4, f1.y + f1.h / 2), 0xE5, 0x48, 0x4D, 6)); }   // armed: the same rect, solid red
      CHECK(m.tick(t + 1200));                                                                                              // countdown redraws on this page too
      it = m.activate(ID_BT_FORGET0 + 1, cm); CHECK(it.kind == Intent::BtForget && it.i == 1);                              // second tap within 3 s fires, for that row
      it = m.activate(ID_BT_FORGET0, cm); CHECK(it.kind == Intent::None); m.render(c, cm, t + 5000);
      it = m.activate(ID_BT_FORGET0, cm); CHECK(it.kind == Intent::None);                                                  // late second tap re-arms only
      it = m.activate(ID_BT_RESET, cm); CHECK(it.kind == Intent::None);
      it = m.activate(ID_BT_RESET, cm); CHECK(it.kind == Intent::BtReset);
      CHECK(m.activate(ID_BT_FORGET0 + 3, cm).kind == Intent::None && m.activate(ID_BT_FORGET0 + 3, cm).kind == Intent::None);   // no such row: nothing
      m.render(c, cm, t + 9000); m.activate(ID_BT_RESET, cm); m.render(c, cm, t + 9500); save("connections-reset-armed", c, bg); CHECK(m.tick(t + 20000)); m.render(c, cm, t + 20000);   // the arm expires by itself
      { Model pd = cm; pd.bt_vehicle_paired = 1; pd.bt_vehicle_name = "Ford F-150 Lightning"; pd.bt_vehicle_connected = true; pd.home_wifi = "192.0.2.10";
        checkPage(pd, "connections-paired", 2);
        { const Rect f0 = findBtn(m, ID_BT_FORGET0)->rect, f1 = findBtn(m, ID_BT_FORGET0 + 1)->rect; CHECK((f1.y + f1.h / 2) - (f0.y + f0.h / 2) > 64); }
        pd.light = true; checkPage(pd, "connections-light", 2); }
      { Model nv = cm; nv.bt_vehicle_paired = -1; nv.bt_vehicle_radio.clear(); nv.bt_phones.clear(); checkPage(nv, "connections-empty", 0); }
      { Model mn = cm; mn.bt_vehicle_paired = 1; mn.bt_vehicle_name = "Ford F-150 Lightning";
        for (int i = 0; i < 3; ++i) { Model::BtDevice d; d.name = i == 0 ? "Pixel 9a" : i == 1 ? "Galaxy Z Fold6" : "Moto G Stylus"; d.addr = "AA:BB:CC:DD:EE:0" + std::to_string(i); d.refused = i == 1 ? 4 : 0; mn.bt_phones.push_back(d); }
        m.render(c, mn, t); int shown = 0; while (findBtn(m, ID_BT_FORGET0 + shown)) ++shown;
        CHECK(shown >= 1 && shown <= 3); checkPage(mn, "connections-many", shown); }
      it = m.activate(ID_BACK, cm); CHECK(m.screen() == Screen::Settings); }
    // Debug page: X left goes back to Settings
    it = m.activate(ID_DEBUG, md); CHECK(it.kind == Intent::OpenDebug && m.screen() == Screen::Debug);
    md.truck_line1 = "Gear P   Parking brake on   Speed 0 km/h"; md.truck_line2 = "Driving status 0   Night no   Sent to phone: 0 / day"; md.status = "Phone connected  |  Camera OK";
    md.vehicle_kv = {{"Gear", "P"}, {"Parking brake", "On"}, {"Speed", "0 km/h"}, {"Driving status", "0"}, {"Night", "No"}, {"Sent to phone", "0 / day"}, {"Camera", "1280x720"}, {"CPU", "44 \xc2\xb0" "C"}, {"Phone", "Session up"}};
    md.software_line = "buildroot-20250101, slot A";
    m.render(c, md, t); save("debug-plain", c, bg); CHECK(findBtn(m, ID_BACK) && findBtn(m, ID_BACK)->rect.x < W / 3);
    CHECK(m.pageBottom() <= H - G(56, 48));
#ifdef AA_BRIDGE_DEBUG_SENSORS   // bench/test builds: simulated gear + driving status rows
    for (int id : {ID_DBG_GEAR_T, ID_DBG_GEAR_P, ID_DBG_GEAR_R, ID_DBG_GEAR_D, ID_DBG_DRV_T, ID_DBG_DRV_PARKED, ID_DBG_DRV_MOVING, ID_DBG_NIGHT_T, ID_DBG_NIGHT_DAY, ID_DBG_NIGHT_NIGHT}) CHECK(findBtn(m, id));
    it = m.activate(ID_DBG_GEAR_R, md); CHECK(it.kind == Intent::SetDbgGear && it.i == 2);
    it = m.activate(ID_DBG_GEAR_T, md); CHECK(it.kind == Intent::SetDbgGear && it.i == 0);
    it = m.activate(ID_DBG_DRV_MOVING, md); CHECK(it.kind == Intent::SetDbgDriving && it.i == 2);
    it = m.activate(ID_DBG_DRV_T, md); CHECK(it.kind == Intent::SetDbgDriving && it.i == 0);
#else            // release builds: only the night row; the gear / driving rows and their intents do not exist
    for (int id : {ID_DBG_NIGHT_T, ID_DBG_NIGHT_DAY, ID_DBG_NIGHT_NIGHT}) CHECK(findBtn(m, id));
    for (int id : {ID_DBG_GEAR_T, ID_DBG_GEAR_P, ID_DBG_GEAR_R, ID_DBG_GEAR_D, ID_DBG_DRV_T, ID_DBG_DRV_PARKED, ID_DBG_DRV_MOVING}) { CHECK(!findBtn(m, id)); CHECK(m.activate(id, md).kind == Intent::None); }
#endif
    it = m.activate(ID_DBG_NIGHT_NIGHT, md); CHECK(it.kind == Intent::SetDbgNight && it.i == 2);
    { for (auto& b : m.buttons()) if (b.id >= ID_DBG_GEAR_T) CHECK(b.rect.x >= 0 && b.rect.x + b.rect.w <= W && b.rect.y + b.rect.h <= H - G(56, 48) && b.rect.h >= 52); }   // all above the footer, touch size
    { Model ov = md; ov.prefs.dbg_gear = 2; ov.prefs.dbg_driving = 2; ov.prefs.dbg_night = 2; m.render(c, ov, t); save("debug-overrides", c, bg); }
    m.render(c, md, t);
    CHECK(!m.tick(t + 600000) && m.screen() == Screen::Debug);
    // restart / reboot buttons: present, bottom of the page, two taps within 3 s to fire, a late second tap only re-arms
    { m.render(c, md, t); auto* rb = findBtn(m, ID_DBG_RESTART); auto* bb = findBtn(m, ID_DBG_REBOOT);
      CHECK(rb && bb && rb->rect.y > H / 2 && rb->rect.x < bb->rect.x && rb->rect.y == bb->rect.y && rb->rect.h == G(68, 56));
      const Rect before = rb->rect; const uint8_t* rest = px(c, before.x + 6, before.y + before.h / 2); const bool restDark = rest[0] < 100;
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::None);                                      // first tap arms only
      m.render(c, md, t + 1000); save("debug-armed", c, bg);
      { const Rect after = findBtn(m, ID_DBG_RESTART)->rect;                                                     // two-tap confirm IN PLACE: identical rectangle
        CHECK(after.x == before.x && after.y == before.y && after.w == before.w && after.h == before.h && findBtn(m, ID_DBG_REBOOT)->rect.x == bb->rect.x);
        CHECK(restDark && near(px(c, after.x + 6, after.y + after.h / 2), 0xE5, 0x48, 0x4D, 6));                // dark at rest, solid red when armed
        // countdown line along the bottom edge: ~2/3 of the width left after 1 s
        int line = 0; for (int x = after.x; x < after.x + after.w; ++x) line += px(c, x, after.y + after.h - 2)[1] > 200;
        CHECK(std::abs(line - after.w * 2 / 3) <= 6); }
      CHECK(m.tick(t + 1200));                                                                                   // the countdown asks for redraws while armed
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::SysRestart);                                // second tap within 3 s fires
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::None); m.render(c, md, t + 5000);
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::None);                                       // 4.5 s later: window expired -> re-armed, not fired
      it = m.activate(ID_DBG_REBOOT, md); CHECK(it.kind == Intent::SysReboot);
      it = m.activate(ID_DBG_RESTART, md); CHECK(it.kind == Intent::None); CHECK(m.tick(t + 9000));           // disarm after 3 s asks for a redraw
      m.render(c, md, t + 9000); }
    // full-screen camera bar must exist with the Energy page enabled too (regression: "&& !energy_shown" hid Fit/Mirror/Flip/Reset/Zone)
    { Menu mc(W, H); Model cm = mk(Mode::FullCam, false, true); cm.energy_shown = true; mc.render(c, cm, t);
      for (int id : {ID_CAM_FIT, ID_CAM_MIRROR, ID_CAM_FLIP, ID_CAM_RESET, ID_CAM_ZONE}) CHECK(findBtn(mc, id)); }
    // ---- Energy page (driving / plugged in): opaque navy page, bar on top (full page: it stays), hero from the "Battery" row, list rows above the footer ----
    {   const char* F = "\xc2\xb0" "F";
        auto row = [](const char* l, const char* v, const char* u, int lv = 0) { Model::EnergyRow r; r.label = l; r.value = v; r.unit = u; r.level = lv; return r; };
        Model ed = mk(Mode::Energy, true, true); ed.energy_shown = true; ed.precond_shown = true; ed.moving = true; ed.build = "buildroot-20250101";
        ed.energy_big_a_label = "Power"; ed.energy_big_a = "+12.3 kW"; ed.energy_big_b_label = "mi/kWh (30 s)"; ed.energy_big_b = "2.4";
        ed.energy_rows = {row("Battery", "64", "%"), row("Energy remaining", "62.0", "kWh"), row("Pack temperature", "88", F), row("Preconditioning", "off", ""), row("Thermal mode", "Off", ""),
            row("12 V battery", "12.41", "V"), row("12 V current", "+2", "A"), row("12 V charge", "56", "%", 2), row("Battery health", "98", "%"), row("Pack min / max", "86 / 90", F),
            row("Coolant inlet", "79", F), row("Heater", "Cabin  1.8 kW", "", 1), row("Pack voltage", "371", "V"), row("Pack current", "-34", "A"), row("Capacity", "218.6", "Ah"),
            row("Lifetime throughput", "9840", "Ah"), row("Module spread", "0.42", "%"), row("Module V min / avg", "3.81 / 3.83", "V"), row("Motor / inverter", "118 / 104", F),
            row("12 V age", "412", "days"), row("Outside / cabin", "44 / 61", F), row("Odometer", "14382", "mi"), row("Speed source", "vehicle link", "", -1)};
        ed.energy_link = "OBD: 3120 replies, 0 errors";
        Model ec = ed; ec.moving = false; ec.energy_big_a_label = "Charging"; ec.energy_big_a = "9.4 kW"; ec.energy_big_b_label = "Battery / target"; ec.energy_big_b = "62% to 90%";
        ec.energy_rows = {row("Charge state", "Charging", "", 1), row("Charger offers", "48 A", ""), row("Drawing", "39 A @ 240 V", ""), row("Into the pack", "25.6 A @ 365 V", ""),
            row("Pack allows", "9.6", "kW"), row("Charger max", "9.6", "kW"), row("Pack asks for", "26 A / 371 V", ""), row("Coupler temp", "68", F), row("Energy remaining", "81.2", "kWh"),
            row("Pack temperature", "75", F), row("Pack min / max", "73 / 77", F), row("Thermal mode", "Off", ""), row("Coolant inlet", "70", F), row("12 V battery", "13.62 V  +14 A", ""),
            row("Battery health", "98", "%"), row("Outside / cabin", "44 / 61", F)};
        ec.energy_link = "OBD: charging view, 1842 replies";
        for (int k = 0; k < 2; ++k) {
            const Model& em = k ? ec : ed; Menu me(W, H); me.render(c, em, t + 100000);                            // nobody touched: the bar still shows on this full page
            save(k ? "energy-charging" : "energy-driving", c, bg);
            CHECK(me.needsPanel(em) && alphaAt(c, 2, 2) == 255 && near(px(c, 2, H - 70), 0x1A, 0x21, 0x30, 2));
            CHECK(findBtn(me, ID_MODE_ENERGY) && near(px(c, findBtn(me, ID_MODE_ENERGY)->rect.x + 26, findBtn(me, ID_MODE_ENERGY)->rect.y + 3), 0x2F, 0x80, 0xFF));   // Energy tile selected
            CHECK(me.barRect().y + me.barRect().h <= G(84, 64) + 18);                                               // the bar stays in the header band (above the hero numbers)
            auto light = [&](int x, int y) { const uint8_t* p = px(c, x, y); return p[0] > 140 && p[1] > 140 && p[2] > 140 && p[2] < 230; };
            int fy = H - G(56, 48) / 2, run = 0, best = 0, seen = 0; for (int x = G(48, 24) + 2; x < W - G(48, 24) - 2; x++) { const bool l = light(x, fy) || light(x, fy - 3); seen += l; if (l) run = 0; else run++; best = std::max(best, run); }
            CHECK(seen > 0 && best >= 16);
            int rule = 0; for (int x = 0; x < W; ++x) rule += !near(px(c, x, H - G(56, 48) - 3), 0x1A, 0x21, 0x30, 3);  // nothing drawn in the 4 px above the footer rule
            CHECK(rule == 0);
        }
        { Model el = ed; el.light = true; Menu me(W, H); me.render(c, el, t); save("energy-light", c, bg); CHECK(px(c, 2, H / 2)[0] > 200); }
    }
    // text never runs under the segments / the build tag (Driving status hint; footer vs "buildroot-... slot B"): probe pixels for light text
    { Model up = md; up.software_line = "buildroot-20250102d, slot B"; m.render(c, up, t); save("debug-fit", c, bg);
      auto light = [&](int x, int y) { const uint8_t* p = c.data() + (y * W + x) * 4; return p[0] > 140 && p[1] > 140 && p[2] > 140 && p[2] < 230; };   // dim/white text, not the blue accent
      auto* v = findBtn(m, ID_DBG_DRV_T);
#ifdef AA_BRIDGE_DEBUG_SENSORS
      CHECK(v);
#else
      CHECK(!v); v = findBtn(m, ID_DBG_NIGHT_T); CHECK(v);   // vehicle builds: no driving-status row; probe the night row instead
#endif
      int lit = 0; for (int y = v->rect.y; y < v->rect.y + v->rect.h; y += 2) for (int x = v->rect.x - 14 * sc; x < v->rect.x - 2 * sc; x += 2) lit += light(x, y);
      CHECK(lit == 0);                                                                                   // the gap left of the first segment is empty
      auto* rb = findBtn(m, ID_DBG_RESTART); CHECK(rb && rb->rect.y + rb->rect.h <= H - G(56, 48));               // RECOVERY above the footer band
      // footer row: between the end of the left text and the right-aligned tag there must be a clear gap: scan for a run of >= 16 px without text
      int fy = H - G(56, 48) / 2, run = 0, best = 0, seen = 0; for (int x = G(48, 24) + 2; x < W - G(48, 24) - 2; x++) { const bool l = light(x, fy) || light(x, fy - 3) || light(x, fy + 3); seen += l; if (l) run = 0; else run++; best = std::max(best, run); }
      CHECK(seen > 0 && best >= 16); }
    // A/B image: build + slot in the footer; a staged update adds "Restart into <ver>" to the RECOVERY row; everything must still fit the page
    { Model up = md; up.software_line = "buildroot-20250101, slot A"; up.update_staged = "buildroot-20250115";
      m.render(c, up, t); save("debug-update", c, bg);
      auto* ap = findBtn(m, ID_DBG_APPLY_UPDATE); auto* rb = findBtn(m, ID_DBG_RESTART); auto* bb = findBtn(m, ID_DBG_REBOOT);
      CHECK(ap && rb && bb && ap->rect.y == rb->rect.y && ap->rect.x < rb->rect.x && rb->rect.x < bb->rect.x);        // same row: Restart into | Restart bridge | Reboot Pi
      CHECK(std::abs(ap->rect.w - bb->rect.w) <= 3 && ap->rect.x == G(48, 24) && bb->rect.x + bb->rect.w == W - G(48, 24));   // three equal buttons, full width
      { Model ar = up; ar.update_line = "Update ready: buildroot-20250115"; ar.update_hint = "Running buildroot-20250101, slot A. Nothing restarts by itself."; Menu mz(W, H); mz.setScreen(Screen::Debug); mz.render(c, ar, t); const Rect b0 = findBtn(mz, ID_DBG_RESTART)->rect;
        mz.activate(ID_DBG_RESTART, ar); mz.render(c, ar, t + 1000); save("debug-confirm", c, bg); const Rect b1 = findBtn(mz, ID_DBG_RESTART)->rect;
        CHECK(b0.x == b1.x && b0.y == b1.y && b0.w == b1.w && b0.h == b1.h); }
      { Model pr = up; pr.update_line = "Update ready: buildroot-20250115"; pr.update_hint = "Running buildroot-20250101, slot A. Nothing restarts by itself."; m.render(c, pr, t); save("debug", c, bg);
        CHECK(m.pageBottom() <= H - G(56, 48)); }
      for (auto& b : m.buttons()) if (b.id >= ID_DBG_GEAR_T) CHECK(b.rect.y + b.rect.h <= H && b.rect.x + b.rect.w <= W && b.rect.x >= 0);   // nothing pushed off the page (either edge)
      it = m.activate(ID_DBG_APPLY_UPDATE, up); CHECK(it.kind == Intent::None);                                     // first tap arms
      it = m.activate(ID_DBG_APPLY_UPDATE, up); CHECK(it.kind == Intent::SysApplyUpdate);                           // second tap fires
      up.update_staged.clear(); m.render(c, up, t); CHECK(!findBtn(m, ID_DBG_APPLY_UPDATE)); }                       // no update staged: no button
    // SOFTWARE row (replaces the old Debug EXPERIMENTS section): a live fetch/stage status from UiController, no segments; RECOVERY stays fully visible
    { Model up = md; m.render(c, up, t);                                                                            // no /run/aab-update-status: Menu's own default
      CHECK(findBtn(m, ID_DBG_RESTART) && findBtn(m, ID_DBG_REBOOT)); }
    { Model up = md; up.update_line = "Downloading 42 %"; up.update_hint = "110 of 260 MB - buildroot-20250115";
      m.render(c, up, t); save("debug-update-downloading", c, bg); CHECK(m.pageBottom() <= H - G(56, 48));
      for (auto& b : m.buttons()) if (b.id >= ID_DBG_GEAR_T) CHECK(b.rect.y + b.rect.h <= H && b.rect.x + b.rect.w <= W && b.rect.x >= 0 && b.rect.y >= 0);   // still fits
      auto* rb = findBtn(m, ID_DBG_RESTART); auto* bb = findBtn(m, ID_DBG_REBOOT); CHECK(rb && bb && rb->rect.y + rb->rect.h <= H && bb->rect.y + bb->rect.h <= H); }
    { Model up = md; up.update_line = "Ready: buildroot-20250115"; up.update_hint = "Restart into it below (two taps)"; up.update_staged = "buildroot-20250115";
      m.render(c, up, t); save("debug-update-staged", c, bg);
      auto* ap = findBtn(m, ID_DBG_APPLY_UPDATE); auto* rb = findBtn(m, ID_DBG_RESTART); auto* bb = findBtn(m, ID_DBG_REBOOT);
      CHECK(ap && rb && bb && ap->rect.y + ap->rect.h <= H && ap->rect.x + ap->rect.w <= W && ap->rect.x >= 0 && rb->rect.y + rb->rect.h <= H && rb->rect.x >= 0 && bb->rect.y + bb->rect.h <= H && bb->rect.x >= 0); }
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
        CHECK(nm.barOpen(nocam) && findBtn(nm, ID_MODE_AA) && findBtn(nm, ID_SETTINGS) && nm.buttons().size() == 2);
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
            { int n = 0; for (int id : {ID_MEDIA_PREV, ID_MEDIA_PLAY, ID_MEDIA_NEXT, ID_MEDIA_SWITCH}) if (findBtn(bm, id)) ++n; CHECK(md == Mode::Split ? n == 4 : n == 4 || n == 2); }   // the Split panes beside Energy have all four buttons, as the lone slim pane does (a narrow window keeps Play and Switch)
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
            if (md == Mode::Split) { const Rect mc = cm.layout.main_cam; CHECK(alphaAt(cc, mc.x > area.x ? area.x + 3 : area.x + area.w / 2, mc.x > area.x ? area.y + area.h / 2 : area.y + 3) == 255); }   // black bars at the sides or above (16:9 in another aspect): nothing of the phone shows
            const Rect pr = cm.layout.camera.rect; CHECK(alphaAt(cc, pr.x + pr.w / 4, pr.y + pr.h / 8) == 255);                 // the panel is still drawn
            int hits = 0; for (const auto& bt : mm.buttons()) if (bt.id == ID_CAM_MIN) { ++hits; if (md == Mode::Pip) CHECK(!bt.rect.intersects(cm.layout.camera.rect) || bt.rect.w <= 64); }
            CHECK(hits >= 2);                                                                                                   // the X and the tap area (Window: the strips round the floating window)
            save(md == Mode::Split ? "cam-main-split" : "cam-main-window", cc, bg);
        }
        { Model en = mk(Mode::Energy, true, false); en.energy_shown = true; en.energy_tabs = {"Energy", "Charging", "Trips", "Settings"};
          Menu em(W, H); Canvas ec(W, H); em.noteActivity(t); em.render(ec, en, t);
          const UiButton* mn = findBtn(em, ID_PANE_MIN); CHECK(mn != nullptr && em.activate(ID_PANE_MIN, en).kind == Intent::PaneMin);        // the full Energy page can go back to the window / pane
          const UiButton* t0 = findBtn(em, ID_ETAB0); const UiButton* t3 = findBtn(em, ID_ETAB0 + 3);
          CHECK(mn && t0 && t3 && mn->rect.x + mn->rect.w <= W / 4 && mn->rect.y + mn->rect.h <= t0->rect.y && t3->rect.x + t3->rect.w <= W);   // the X is at the left of the header, above the tabs
          save("energy-page-min", ec, bg); }
    }
    // ---- the gate countdown prompt ----
    {
        Model d = mk(Mode::FullAA, true, false); d.door_on = true; d.door_text = "Opening gate in 3 s";
        Menu dm(W, H); Canvas dc(W, H); dm.render(dc, d, t);
        const UiButton* cb = findBtn(dm, ID_DOOR_CANCEL); CHECK(cb != nullptr && dm.needsPanel(d));
        if (cb) { const Rect free{0, 0, W, H}; CHECK(cb->rect.x >= free.x && cb->rect.x + cb->rect.w <= free.w && cb->rect.y >= kBarTop + barHeight() && cb->rect.h >= 40);   // under the control bar, big enough for a finger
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
          CHECK(sk && !findBtn(bm, ID_DOOR_TOGGLE) && cb.door.contains(sk->rect.x, sk->rect.y) && cb.door.contains(sk->rect.x + sk->rect.w - 1, sk->rect.y + sk->rect.h - 1) && sk->rect.h >= 28 * H / 720 && sk->rect.h <= 44 * H / 720 + 1 && sk->rect.w <= 128 * H / 720 + 1);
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
        const int mg = G(48, 24);
        for (int i = 0; i < 4; ++i) {
            const UiButton* rb = findBtn(tmenu, ID_TRIP_ROW0 + i); CHECK(rb != nullptr);
            if (!rb) continue;
            const int top = rb->rect.y + (int)std::lround(10.0 * H / 720);                         // each row draws a small coloured bar at its left, 10 px below its top
            auto px = [&](int x, int y, int k) { return c_at(tc, x, y, k); };
            const int bx = mg + (int)std::lround(8.0 * H / 720);                                       // (the bar sits inside the row's card)
            const bool barHere = std::abs(px(bx + 2, top + 4, 0) - px(bx - 4, top + 4, 0)) + std::abs(px(bx + 2, top + 4, 1) - px(bx - 4, top + 4, 1)) + std::abs(px(bx + 2, top + 4, 2) - px(bx - 4, top + 4, 2)) > 30;
            const bool barNotAbove = std::abs(px(bx + 2, top - 8, 0) - px(bx - 4, top - 8, 0)) + std::abs(px(bx + 2, top - 8, 1) - px(bx - 4, top - 8, 1)) + std::abs(px(bx + 2, top - 8, 2) - px(bx - 4, top - 8, 2)) < 12;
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
                if (b) { CHECK(b->rect.x >= pr.x && b->rect.y >= pr.y + pr.h / 2 && b->rect.x + b->rect.w <= pr.x + pr.w && b->rect.y + b->rect.h <= pr.y + pr.h); CHECK(b->rect.w >= 40 && b->rect.h >= (md == Mode::Pip ? 22 : 40)); if (md == Mode::Pip) { if (b->rect.h * 6 > pr.h) std::printf("DBG h %d pane %dx%d\n", b->rect.h, pr.w, pr.h); CHECK(b->rect.h * 6 <= pr.h); } }   // the overlay buttons are small: under a sixth of the pane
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
          const UiButton* q = findBtn(rm, ID_RADIO_OPEN); CHECK(q != nullptr); if (q) CHECK(q->rect.y < H / 4);                                  // a tile in the control bar at the top
          Menu rn(W, H); Canvas rc2(W, H); Model nr = r; nr.radio_available = false; rn.hide(); rn.open(); rn.render(rc2, nr, t); CHECK(!findBtn(rn, ID_RADIO_OPEN)); }
        { Menu rm(W, H); Canvas rc(W, H); Model cam = mk(Mode::Split, true, true); cam.radio_available = true; rm.render(rc, cam, t);              // not the Radio pane: no radio controls at all
          CHECK(!findBtn(rm, ID_MEDIA_PLAY) && !findBtn(rm, ID_MEDIA_PREV)); }
        // the Radio quick link in the pill opens the page (like the Energy bolt); the page shows the stations as two columns of buttons, pages, and a Nearby button; everything fits the window
        {
            Menu rm(W, H); Canvas rc(W, H); Model s = radioModel(Mode::Pip, 2); s.radio_page = 1; for (int i = 3; i < 100; ++i) s.radio_rows.push_back({"Filler " + std::to_string(i), false});
            rm.hide(); rm.open(); rm.render(rc, s, t);
            CHECK(findBtn(rm, ID_RADIO_OPEN)); Intent o = rm.activate(ID_RADIO_OPEN, s); CHECK(o.kind == Intent::OpenRadio && rm.screen() == Screen::Radio);
            rm.render(rc, s, t + 2); save("radio-page", rc, bg);
            for (int id : std::initializer_list<int>{ID_MEDIA_PLAY, ID_RADIO_NEARBY, ID_RADIO_ROW0, ID_RADIO_ROW0 + 1, ID_RADIO_ROW0 + 2, ID_RADIO_PAGE_PREV, ID_RADIO_PAGE_NEXT, ID_BACK}) {
                const UiButton* b = findBtn(rm, id); CHECK(b != nullptr);
                if (b) CHECK(b->rect.x >= 0 && b->rect.y >= 0 && b->rect.x + b->rect.w <= W && b->rect.y + b->rect.h <= H);
            }
            int per = 0; while (findBtn(rm, ID_RADIO_ROW0 + per)) ++per;
            CHECK(per >= 6 && per % 2 == 0 && per < 100);                                                            // as many as fit the page, in pairs, the rest on other pages
            Intent p0 = rm.activate(ID_RADIO_ROW0 + 1, s); CHECK(p0.kind == Intent::RadioPlayRow && p0.i == per + 1);   // page 2: an index into the whole list
            Intent pp = rm.activate(ID_RADIO_PAGE_PREV, s); CHECK(pp.kind == Intent::RadioPage && pp.i == 0);
            Intent pn = rm.activate(ID_RADIO_PAGE_NEXT, s); CHECK(pn.kind == Intent::RadioPage && pn.i == 2);
            Intent nb = rm.activate(ID_RADIO_NEARBY, s); CHECK(nb.kind == Intent::RadioNearby);
            Intent tg = rm.activate(ID_MEDIA_PLAY, s); CHECK(tg.kind == Intent::RadioToggle);
            Intent bk = rm.activate(ID_BACK, s); CHECK(rm.screen() == Screen::Hidden);                             // back leaves the page
            // a short list of eight stations fits, in two columns, with the names inside the buttons; an empty list says what to do instead of showing nothing
            Model five = s; five.radio_page = 0; five.radio_rows.clear(); for (int i = 0; i < 8; ++i) five.radio_rows.push_back({"Station " + std::to_string(i) + (i == 3 ? " with a rather long name that must be cut" : ""), i == 0});
            Menu m5(W, H); Canvas c5(W, H); m5.hide(); m5.open(); m5.render(c5, five, t); m5.activate(ID_RADIO_OPEN, five); m5.render(c5, five, t + 3);
            for (int i = 0; i < 8; ++i) { const UiButton* b = findBtn(m5, ID_RADIO_ROW0 + i); CHECK(b != nullptr); if (b) CHECK(b->rect.y + b->rect.h <= H - 40 && b->rect.x >= 0 && b->rect.x + b->rect.w <= W); }
            { const UiButton* a = findBtn(m5, ID_RADIO_ROW0); const UiButton* b = findBtn(m5, ID_RADIO_ROW0 + 1); const UiButton* c2 = findBtn(m5, ID_RADIO_ROW0 + 2);
              CHECK(a && b && c2 && a->rect.y == b->rect.y && b->rect.x > a->rect.x + a->rect.w - 1 && c2->rect.x == a->rect.x && c2->rect.y > a->rect.y); }              // two columns, filled row by row
            CHECK(!findBtn(m5, ID_RADIO_PAGE_NEXT)); save("radio-page-five", c5, bg);
            {   // a station button shows its logo (station-<slug>.png in the art dir) in the tile at its left
                char tmpl[] = "/tmp/menu-art-XXXXXX"; const std::string dir = mkdtemp(tmpl);
                CHECK(writePng(dir + "/" + stationArtName("Station 1") + ".png", 64, 64, 255, 0, 0));
                setArtDir(dir); Canvas ca(W, H); m5.render(ca, five, t + 6); setArtDir("");
                const UiButton* b1 = findBtn(m5, ID_RADIO_ROW0 + 1); const UiButton* b2 = findBtn(m5, ID_RADIO_ROW0 + 2);
                auto px = [&](const UiButton* b) { const uint8_t* q = ca.data() + ((size_t)(b->rect.y + b->rect.h / 2) * W + b->rect.x + b->rect.h * 3 / 4) * 4; return q[0] > 200 && q[1] < 80 && q[2] < 80; };
                CHECK(b1 && b2 && px(b1) && !px(b2));
                (void)!system(("rm -rf " + dir).c_str());
            }
            {   // Split: the station list sits in the main picture's area, the bar and the other panes stay; the bar's tiles close it, Back closes it
                Model ra = five; ra.radio_area = {0, 0, W, H * 2 / 3};
                Menu mr(W, H); Canvas cr(W, H); mr.setScreen(Screen::Radio); mr.noteActivity(t); mr.render(cr, ra, t);
                bool in = true; for (int i = 0; i < 8; ++i) { const UiButton* b = findBtn(mr, ID_RADIO_ROW0 + i); in = in && b && b->rect.y >= 0 && b->rect.y + b->rect.h <= ra.radio_area.h && b->rect.x >= 0 && b->rect.x + b->rect.w <= W; }
                save("radio-split-list", cr, bg);
                CHECK(in && findBtn(mr, ID_BACK) && findBtn(mr, ID_MODE_AA) && mr.barRect().w > 0 && alphaAt(cr, W / 2, ra.radio_area.h / 2) == 255);
                Intent q = mr.activate(ID_RADIO_ROW0 + 1, ra); CHECK(q.kind == Intent::RadioPlayRow && mr.screen() == Screen::Radio);
                q = mr.activate(ID_MODE_AA, ra); CHECK(q.kind == Intent::SetMode && mr.screen() != Screen::Radio);
                mr.setScreen(Screen::Radio); mr.render(cr, ra, t + 1); mr.activate(ID_BACK, ra); CHECK(mr.screen() == Screen::Hidden);
                mr.setScreen(Screen::Radio); mr.render(cr, ra, t + 2); mr.activate(ID_RADIO_OPEN, ra); CHECK(mr.screen() == Screen::Home);
            }
            Model none = s; none.radio_rows.clear(); none.radio_has_station = false; none.radio_name.clear();
            Menu m0(W, H); Canvas c0(W, H); m0.hide(); m0.open(); m0.render(c0, none, t); m0.activate(ID_RADIO_OPEN, none); m0.render(c0, none, t + 4);
            CHECK(!findBtn(m0, ID_RADIO_ROW0) && findBtn(m0, ID_RADIO_NEARBY)); (void)bk;
        }
    }
    // ---- Settings: with everything on the page still fits; Phone Bluetooth is a two-tap button; the removed rows are gone ----
    {
        Menu sm(W, H); Canvas sc(W, H);
        Model s = mk(Mode::FullAA, true, true); s.camera_enabled = true; s.pane_can_energy = true; s.pane_can_radio = true; s.energy_shown = true; s.wifi_available = true; s.phones_available = true; s.radio_available = true;
        sm.hide(); sm.open(); sm.render(sc, s, t); sm.activate(ID_SETTINGS, s); sm.render(sc, s, t + 1);
        for (int id : {ID_THEME_AUTO, ID_SPLIT_83}) { const UiButton* b = findBtn(sm, id); CHECK(b != nullptr); if (b) { if (b->rect.y + b->rect.h > H - 40) std::printf("DBG id %d bottom %d H %d\n", id, b->rect.y + b->rect.h, H); CHECK(b->rect.y + b->rect.h <= H - 40); } }
        CHECK(sm.screen() == Screen::Settings && !findBtn(sm, ID_RADIO_OPEN));                                       // the Radio page has its own pill button now
        save("settings-full", sc, bg);
        sm.activate(ID_CONNECTIONS, s); sm.render(sc, s, t + 2);          // the OBD adapter and Pi Wi-Fi rows live on Connections
        for (int id : {ID_WIFI_OPEN, ID_OBD_OPEN, ID_BT_RESET}) { const UiButton* b = findBtn(sm, id); CHECK(b != nullptr); if (b) CHECK(b->rect.y + b->rect.h <= H - 40); }
    }
    std::printf(fails ? "%d FAILED\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
