// Event toasts: drawing in every layout without waking the pill (Menu), and the queue rules (UiController): order, gap, de-duplication, cap, faults kept,
// repaint only on appear and expiry. Built by CMake as toast-test.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <gst/gst.h>
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/ui/UiController.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static int alphaAt(Canvas& c, int x, int y) { return c.data()[((size_t)y * c.w() + x) * 4 + 3]; }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static int renders(const std::string& status, int ms) {      // distinct modification times of the status file = overlay renders
    std::set<long long> seen; const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        struct stat st; if (::stat(status.c_str(), &st) == 0) seen.insert((long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec);
        wait(20);
    }
    return (int)seen.size();
}
// what the toast shows over time: the distinct texts in order, polled every 40 ms, plus how long each stayed
struct Watch { std::vector<std::string> seq; std::vector<int> dur; std::vector<int64_t> start, end; };
static Watch watch(UiController& ui, int ms) {
    Watch w; const auto t0 = std::chrono::steady_clock::now(); std::string cur;
    auto el = [&] { return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
    while (el() < ms) {
        Model m = ui.modelSnapshot(); const std::string now = m.toast_on ? m.toast_text : std::string();
        if (now != cur) {
            if (!cur.empty()) { w.end.push_back(el()); w.dur.push_back((int)(w.end.back() - w.start.back())); }
            if (!now.empty()) { w.seq.push_back(now); w.start.push_back(el()); }
            cur = now;
        }
        wait(40);
    }
    if (!cur.empty()) { w.end.push_back(el()); w.dur.push_back((int)(w.end.back() - w.start.back())); }
    return w;
}

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    for (int W : {1280, 1920}) {   // ---- Menu: drawing
        const int H = W * 9 / 16; Menu mn(W, H); Canvas c(W, H); Prefs p;
        Model m; m.mode = Mode::FullAA; m.phone = true; m.camera_enabled = false; m.layout = compute(Mode::FullAA, p, W, H, 640, 480, true, false);
        mn.render(c, m, 1000);
        CHECK(!mn.needsPanel(m));                                            // live Android Auto, pill collapsed: only the edge strip layer
        m.toast_on = true; m.toast_text = "Charging  23.7 kW"; m.toast_icon = 1; m.toast_level = 0;
        mn.render(c, m, 1000);
        CHECK(mn.needsPanel(m));                                             // the toast is outside the strip: the full layer is needed while it is up
        const int strip = handleRect(W, H).w, cx = (W - strip) / 2, ty = (int)(28 * H / 720.0 + 28 * H / 720.0);
        CHECK(alphaAt(c, cx, ty) > 200);                                     // opaque chip, top centre
        CHECK(alphaAt(c, W / 2, H / 2) == 0);                                // the rest stays see-through (live video shows)
        bool pill = false; for (const auto& b : mn.buttons()) if (b.id == ID_MODE_AA) pill = true;
        CHECK(!pill);                                                        // no pill pop-up
        auto px = [&](int x, int y) { const uint8_t* d = c.data() + ((size_t)y * W + x) * 4; return (d[0] << 16) | (d[1] << 8) | d[2]; };
        const int base = px(cx, ty + 12);
        m.toast_level = 2; m.toast_icon = 3; m.toast_text = "Charging fault"; mn.render(c, m, 1000); CHECK(px(cx, ty + 12) != base);   // fault colour scheme differs
        m.toast_level = 1; m.toast_text = "Battery hot  115\xc2\xb0" "F"; mn.render(c, m, 1000); CHECK(alphaAt(c, (W - strip) / 2, ty) > 200);
        m.toast_text = std::string(300, 'x'); mn.render(c, m, 1000);        // absurdly long text shrinks to the available width and never runs into the strip
        bool inStrip = false; for (int y = 0; y < H / 8; ++y) for (int x = W - strip + 4; x < W; ++x) if (alphaAt(c, x, y) > 0) inStrip = true;
        CHECK(!inStrip);
        m.mode = Mode::Energy; m.energy_shown = true; m.energy_tabs = {"Energy", "Charging", "Vehicle"}; m.toast_text = "Plugged in"; m.toast_level = 0; m.toast_icon = 1;
        mn.render(c, m, 1000); CHECK(alphaAt(c, cx, (int)(H - 130 * H / 720.0 - 28 * H / 720.0)) > 200);   // on the Energy page the toast sits at the bottom (tabs are at the top)
        m.toast_on = false; mn.render(c, m, 1000);
        Model m2 = m; m2.mode = Mode::FullAA; m2.energy_shown = false; mn.render(c, m2, 1000); CHECK(!mn.needsPanel(m2));
    }
    // ---- UiController: queue rules
    const std::string pf = "/tmp/toast-test-prefs.conf", st = "/tmp/toast-test-status.json"; put(pf, "start_mode=aa\n");
    Config cfg; cfg.camera_enable = false; cfg.obd_enable = false; cfg.prefs_path = pf; cfg.status_path = st; cfg.control_fifo = "/tmp/toast-test-fifo";
    cfg.toast_ms = 800; cfg.toast_fault_ms = 1500; cfg.toast_gap_ms = 300;
    auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg));
    ui->start(); ui->command("mode aa"); wait(4800);                              // switching the mode wakes the pill for 4 s; start from a collapsed pill
    {   // one toast: appears promptly with its text/level/icon, goes away by itself, the pill never opens
        ui->pushToast("Charging  23.7 kW", 0, 1); wait(200);
        Model m = ui->modelSnapshot();
        CHECK(m.toast_on && m.toast_text == "Charging  23.7 kW" && m.toast_level == 0 && m.toast_icon == 1);
        CHECK(ui->buttonRect(ID_MODE_AA).w == 0 && ui->screen() == Screen::Hidden);
        wait(1000); CHECK(!ui->modelSnapshot().toast_on);
    }
    {   // order and gap
        ui->pushToast("B1"); ui->pushToast("B2");
        Watch w = watch(*ui, 3500);
        CHECK(w.seq.size() == 2 && w.seq[0] == "B1" && w.seq[1] == "B2");
        CHECK(w.dur.size() == 2 && w.dur[0] >= 650 && w.dur[0] <= 1100);                    // about toast_ms
        CHECK(w.start.size() == 2 && w.start[1] - w.end[0] >= 240);                          // toast_gap_ms between two toasts
    }
    {   // de-duplication: the same text queued twice, or pushed while it is showing, appears once
        ui->pushToast("D"); ui->pushToast("D"); wait(150); ui->pushToast("D");
        Watch w = watch(*ui, 2200); CHECK(w.seq.size() == 1 && w.seq[0] == "D");
    }
    {   // cap: a flood keeps the newest, never more than 1 showing + 4 queued
        for (int i = 1; i <= 8; ++i) ui->pushToast("F" + std::to_string(i));
        Watch w = watch(*ui, 6500);
        CHECK(w.seq.size() >= 4 && w.seq.size() <= 5 && w.seq.back() == "F8");
    }
    {   // a fault is not dropped by a flood of information, and stays up longer
        for (int i = 1; i <= 3; ++i) ui->pushToast("I" + std::to_string(i));
        ui->pushToast("Charging fault", 2, 3);
        for (int i = 4; i <= 9; ++i) ui->pushToast("I" + std::to_string(i));
        Watch w = watch(*ui, 9000);
        int idx = -1; for (size_t i = 0; i < w.seq.size(); ++i) if (w.seq[i] == "Charging fault") idx = (int)i;
        CHECK(idx >= 0 && w.dur[idx] >= 1300);
    }
    {   // repaint cost: one toast = a render when it appears and one when it expires, nothing in between; idle = nothing
        ui->command("mode aa"); wait(1500);
        const int idle = renders(st, 1500); CHECK(idle <= 1);
        ui->pushToast("R"); const int busy = renders(st, 2600);                              // appears (~50 ms), 800 ms on screen, expires
        CHECK(busy >= 2 && busy <= 4);
    }
    ui->stop();
    std::printf(fails ? "TOAST TEST FAILED (%d)\n" : "TOAST TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
