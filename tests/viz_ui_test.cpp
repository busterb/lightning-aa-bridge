// The visualiser through UiController: without clips it is not offered; with clips it replaces Android Auto as the main picture (full / window / split), the player runs
// while that picture is shown and stops when it is not. Built by CMake as viz-ui-test.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <gst/gst.h>
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/ui/UiController.h"
#include "png_fixture.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static void tap(UiController& ui, int id) { const Rect r = ui.buttonRect(id); if (r.w <= 0) { std::printf("  (no button %d)\n", id); return; } const int x = r.x + r.w / 2, y = r.y + r.h / 2; ui.onTouch(x, y, 0); wait(20); ui.onTouch(x, y, 1); wait(40); }
static void wake(UiController& ui) { ui.onTouch(300, 300, 0); wait(100); ui.onTouch(300, 300, 1); wait(300); }       // any touch brings the pill back

static bool makeClip(const std::string& path) {
    const std::string d = "videotestsrc num-buffers=30 ! video/x-raw,width=320,height=180,framerate=15/1 ! x264enc bframes=0 speed-preset=ultrafast ! h264parse ! mp4mux ! filesink location=" + path;
    GstElement* p = gst_parse_launch(d.c_str(), nullptr); if (!p) return false;
    gst_element_set_state(p, GST_STATE_PLAYING);
    GstMessage* m = gst_bus_timed_pop_filtered(GST_ELEMENT_BUS(p), 15 * GST_SECOND, (GstMessageType)(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ok = m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS; if (m) gst_message_unref(m);
    gst_element_set_state(p, GST_STATE_NULL); gst_object_unref(p); return ok;
}

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    char tmpl[] = "/tmp/viz-ui-test-XXXXXX"; const std::string dir = mkdtemp(tmpl);
    const std::string pf = dir + "/prefs.conf"; { std::ofstream f(pf); f << "start_mode=aa\n"; }
    Config cfg; cfg.camera_enable = true; cfg.obd_enable = false; cfg.prefs_path = pf;

    {   // no clips: not offered, asking for it does nothing
        cfg.viz_dir = dir + "/none";
        auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); ui->start(); wait(300);
        CHECK(!ui->modelSnapshot().viz_available);
        ui->setVizMain(true); wait(200); CHECK(!ui->modelSnapshot().viz_main && !ui->vizRunning());
        ui->stop();
    }
    CHECK(makeClip(dir + "/a.mp4"));
    {   // clips installed: the visualiser takes Android Auto's place in the full / window / split views
        cfg.viz_dir = dir;
        auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); ui->start(); wait(300);
        CHECK(ui->modelSnapshot().viz_available && !ui->modelSnapshot().viz_main && !ui->vizRunning());
        ui->command("mode aa"); ui->setVizMain(true); wait(500); CHECK(ui->modelSnapshot().viz_main && ui->vizRunning());
        ui->command("mode split"); wait(500); CHECK(ui->modelSnapshot().mode == Mode::Split && ui->vizRunning());        // splits with the second pane like Android Auto does
        ui->command("mode pip"); wait(500); CHECK(ui->modelSnapshot().mode == Mode::Pip && ui->vizRunning());
        ui->command("mode cam"); wait(300); CHECK(!ui->vizRunning());                                                 // the full-screen camera hides the main picture: the player stops
        ui->command("mode aa"); wait(500); CHECK(ui->vizRunning());                                                   // and comes back with it
        ui->setVizMain(false); wait(300); CHECK(!ui->modelSnapshot().viz_main && !ui->vizRunning());
        ui->setVizMain(true); wait(300); CHECK(ui->vizRunning());
        {   // the pill: whichever of Android Auto / the visualiser is the main picture is lit, and switching between them keeps Full / Window / Split
            ui->setVizMain(false); ui->command("mode split"); wait(300); wake(*ui);
            CHECK(ui->buttonSelected(ID_MODE_AA) && !ui->buttonSelected(ID_MODE_VIZ));                                       // Android Auto is lit in Split too, not only in full screen
            tap(*ui, ID_MODE_VIZ); CHECK(ui->modelSnapshot().viz_main && ui->mode() == Mode::Split && ui->vizRunning());
            CHECK(ui->buttonSelected(ID_MODE_VIZ) && !ui->buttonSelected(ID_MODE_AA));
            tap(*ui, ID_MODE_AA); CHECK(!ui->modelSnapshot().viz_main && ui->mode() == Mode::Split && !ui->vizRunning());     // back to Android Auto, still Split
            CHECK(ui->buttonSelected(ID_MODE_AA) && !ui->buttonSelected(ID_MODE_VIZ));
            ui->command("mode pip"); wait(300); wake(*ui); tap(*ui, ID_MODE_VIZ); CHECK(ui->mode() == Mode::Pip && ui->modelSnapshot().viz_main);   // Window too
            tap(*ui, ID_MODE_AA); CHECK(ui->mode() == Mode::Pip && !ui->modelSnapshot().viz_main);
            tap(*ui, ID_MODE_AA); CHECK(ui->mode() == Mode::FullAA);                                                         // Android Auto already main: its button still means full screen
            ui->command("mode cam"); wait(300); wake(*ui); CHECK(!ui->buttonSelected(ID_MODE_AA) && !ui->buttonSelected(ID_MODE_VIZ));   // the camera is up: neither is shown
        }
        ui->stop();                                                                      // leaving the process with the player up must not hang or crash
    }
    {   // the art gallery: not offered without pictures; with them it is a third main picture beside Android Auto and the visualiser, lit on the pill, and exclusive with the visualiser
        cfg.gallery_dir = dir + "/gallery";
        { auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); ui->start(); wait(300);
          CHECK(!ui->modelSnapshot().art_available); ui->setArtMain(true); wait(200); CHECK(!ui->modelSnapshot().art_main && !ui->galleryRunning()); ui->stop(); }
        (void)!system(("mkdir -p " + cfg.gallery_dir).c_str()); CHECK(writePng(cfg.gallery_dir + "/1-Red.png", 160, 90, 255, 0, 0));
        auto ui = std::make_shared<UiController>(cfg, std::make_shared<Compositor>(cfg)); ui->start(); wait(300);
        CHECK(ui->modelSnapshot().art_available && !ui->modelSnapshot().art_main && !ui->galleryRunning());
        ui->command("mode aa"); ui->setArtMain(true); wait(500); CHECK(ui->modelSnapshot().art_main && ui->galleryRunning() && !ui->vizRunning());
        ui->command("mode split"); wait(500); CHECK(ui->galleryRunning());
        ui->command("mode cam"); wait(300); CHECK(!ui->galleryRunning());                                           // the camera hides the main picture: the slideshow stops
        ui->command("mode pip"); wait(500); CHECK(ui->galleryRunning());
        ui->setVizMain(true); wait(400); CHECK(!ui->modelSnapshot().art_main && ui->modelSnapshot().viz_main && !ui->galleryRunning() && ui->vizRunning());   // one source at a time
        ui->setArtMain(true); wait(400); CHECK(!ui->modelSnapshot().viz_main && ui->galleryRunning() && !ui->vizRunning());
        ui->command("mode split"); wait(300); wake(*ui);
        CHECK(ui->buttonSelected(ID_MODE_ART) && !ui->buttonSelected(ID_MODE_AA) && !ui->buttonSelected(ID_MODE_VIZ));
        tap(*ui, ID_MODE_AA); CHECK(!ui->modelSnapshot().art_main && !ui->galleryRunning() && ui->mode() == Mode::Split);   // back to Android Auto, still Split
        tap(*ui, ID_MODE_ART); CHECK(ui->modelSnapshot().art_main && ui->galleryRunning() && ui->buttonSelected(ID_MODE_ART));
        ui->stop();
    }
    std::string rm = "rm -rf " + dir; (void)!system(rm.c_str());
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails); return fails ? 1 : 0;
}
