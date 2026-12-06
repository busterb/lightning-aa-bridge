// Settings > Phone audio in the truck: the saved choice overrides relay_audio/bt_call_aa at start-up (AudioPref.h), round-trips through the prefs file,
// and the Settings row shows On/Off plus a "Restart bridge" button only while a change is pending. The restart button is never tapped here (it would
// really run systemctl).
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <gst/gst.h>
#include "../src/AudioPref.h"
#include "../src/Config.h"
#include "../src/compositor/Compositor.h"
#include "../src/ui/UiController.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void wait(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static std::string slurp(const std::string& p) { std::ifstream f(p); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void tap(UiController& ui, int id) {
    const Rect r = ui.buttonRect(id);
    if (r.w <= 0) return;
    const int x = r.x + r.w / 2, y = r.y + r.h / 2;
    ui.onTouch(x, y, 0); wait(120); ui.onTouch(x, y, 1); wait(350);
}

int main(int argc, char** argv) {
    gst_init(&argc, &argv);
    {   // applyAudioPref: -1 follows the config, 0/1 override both switches, and it says whether it changed anything
        Config c; c.relay_audio = false; c.bt_call_aa = false;
        CHECK(!applyAudioPref(c, -1) && !c.relay_audio && !c.bt_call_aa);
        CHECK(applyAudioPref(c, 1) && c.relay_audio && c.bt_call_aa);
        CHECK(!applyAudioPref(c, 1));                                     // already on: no change reported
        CHECK(applyAudioPref(c, 0) && !c.relay_audio && !c.bt_call_aa);
        CHECK(!applyAudioPref(c, 7) && !applyAudioPref(c, -9));          // junk is ignored
        Config d; d.relay_audio = true; d.bt_call_aa = false; CHECK(applyAudioPref(d, 1) && d.bt_call_aa);   // a half-on config is completed
    }
    const std::string pf = "/tmp/audio-toggle-test-prefs.conf";
    {   // prefs round trip, and junk values are clamped
        Prefs p; p.audio_relay = 1; CHECK(UiController::savePrefs(pf, p));
        Prefs q; CHECK(UiController::loadPrefs(pf, q) && q.audio_relay == 1);
        Prefs n; CHECK(UiController::savePrefs(pf, n) && slurp(pf).find("audio_relay") == std::string::npos);   // unset is not written
        put(pf, "audio_relay=9\n"); Prefs j; CHECK(UiController::loadPrefs(pf, j) && j.audio_relay == 1);
        put(pf, "audio_relay=-5\n"); Prefs k; CHECK(UiController::loadPrefs(pf, k) && k.audio_relay == -1);
    }
    for (int running = 0; running <= 1; ++running) {   // the bridge was started with audio off (0) / on (1)
        put(pf, "start_mode=aa\n");
        Config c; c.camera_enable = false; c.obd_enable = false; c.prefs_path = pf; c.relay_audio = running == 1;
        auto ui = std::make_shared<UiController>(c, std::make_shared<Compositor>(c));
        ui->start();
        ui->command("menu settings"); wait(300);
        CHECK(ui->buttonRect(ID_AUDIO_ON).w > 0 && ui->buttonRect(ID_AUDIO_OFF).w > 0);
        CHECK(ui->buttonRect(ID_AUDIO_RESTART).w == 0);                   // nothing pending yet
        tap(*ui, running ? ID_AUDIO_OFF : ID_AUDIO_ON);                    // choose the opposite of what is running
        CHECK(ui->prefs().audio_relay == (running ? 0 : 1));
        CHECK(ui->buttonRect(ID_AUDIO_RESTART).w > 0);                    // pending: a restart applies it
        tap(*ui, running ? ID_AUDIO_ON : ID_AUDIO_OFF);                    // back to what is running
        CHECK(ui->prefs().audio_relay == (running ? 1 : 0));
        CHECK(ui->buttonRect(ID_AUDIO_RESTART).w == 0);                   // nothing pending any more
        ui->command("save"); wait(300);
        CHECK(slurp(pf).find(std::string("audio_relay=") + (running ? "1" : "0")) != std::string::npos);
        ui->stop();
    }
    std::printf(fails ? "AUDIO TOGGLE TEST FAILED (%d)\n" : "AUDIO TOGGLE TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
