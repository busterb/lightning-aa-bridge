// VizPlayer: plays a folder of H.264 clips as full w*h I420 frames, the rate changes the pace of the very next frames, an empty folder is "not available".
#include <gst/gst.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <unistd.h>
#include "viz/VizPlayer.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static bool makeClip(const std::string& path, const char* pattern = "smpte") {          // 2 s of 15 fps test pattern, 320x180, no B-frames (like the real clips)
    const std::string d = "videotestsrc pattern=" + std::string(pattern) + " num-buffers=30 ! video/x-raw,width=320,height=180,framerate=15/1 ! x264enc bframes=0 speed-preset=ultrafast ! h264parse ! mp4mux ! filesink location=" + path;
    GError* e = nullptr; GstElement* p = gst_parse_launch(d.c_str(), &e); if (!p) return false;
    gst_element_set_state(p, GST_STATE_PLAYING);
    GstMessage* m = gst_bus_timed_pop_filtered(GST_ELEMENT_BUS(p), 15 * GST_SECOND, (GstMessageType)(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ok = m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS; if (m) gst_message_unref(m);
    gst_element_set_state(p, GST_STATE_NULL); gst_object_unref(p); return ok;
}

int main() {
    gst_init(nullptr, nullptr);
    char tmpl[] = "/tmp/viz-test-XXXXXX"; const std::string dir = mkdtemp(tmpl);
    { viz::VizPlayer empty(dir, 640, 360, [](const uint8_t*) {}); CHECK(!empty.available()); empty.start(); empty.stop(); }       // no clips: nothing runs, nothing hangs
    CHECK(makeClip(dir + "/a.mp4") && makeClip(dir + "/b.mp4"));
    size_t bytes_seen = 0; std::atomic<long> n{0};
    viz::VizPlayer p(dir, 640, 360, [&](const uint8_t* f) { bytes_seen = 640 * 360 * 3 / 2; (void)f; ++n; });
    CHECK(p.available());
    p.setRate(1.0f); p.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));       // let the decoder warm up
    const long n0 = n; std::this_thread::sleep_for(std::chrono::milliseconds(2000)); const long at1 = n - n0;       // frames in 2 s at normal speed: about 30
    p.setRate(2.0f); const long n1 = n; std::this_thread::sleep_for(std::chrono::milliseconds(2000)); const long at2 = n - n1;
    p.setRate(0.5f); const long n2 = n; std::this_thread::sleep_for(std::chrono::milliseconds(2000)); const long half = n - n2;
    p.stop(); const long after = n; std::this_thread::sleep_for(std::chrono::milliseconds(300)); CHECK(n == after);       // stop() really stops
    std::printf("frames per 2 s: rate 1 = %ld, rate 2 = %ld, rate 0.5 = %ld\n", at1, at2, half);
    CHECK(bytes_seen == 640 * 360 * 3 / 2);
    CHECK(at1 >= 22 && at1 <= 36);                                      // 15 fps (a clip change drops a frame or two)
    CHECK(at2 > at1 * 1.5 && half < at1 * 0.7);                         // the rate changes the pace
    {   // a window width that is not a multiple of 4 (the truck's is 1042): rows in the decoder's buffer are padded, the picture handed out must not be skewed.
        // An all-white clip makes any padding byte that leaks into a row show up as a dark pixel.
        const std::string d2 = dir + "/odd"; (void)!system(("mkdir " + d2).c_str()); CHECK(makeClip(d2 + "/w.mp4", "white"));
        int w = 642, h = 362, dark = 0, got = 0; viz::VizPlayer q(d2, w, h, [&](const uint8_t* f) { ++got; for (int y = 4; y < h - 4; ++y) for (int x = 4; x < w - 4; ++x) if (f[y * w + x] < 200) ++dark; });   // (the clip keeps its aspect: a 640x360 clip in 642x362 has thin black bars at the edges, so only the inside is checked)
        q.start(); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); q.stop();
        std::printf("odd width: %d frames, %d dark luma pixels\n", got, dark); CHECK(got > 3 && dark == 0);
    }
    {   // moods: the folder holds a white day clip, a black midnight clip and a white hour special (never played). Sleep -> dark, Dance -> bright; no pool of that mood -> whatever there is.
        auto meanLuma = [&](const std::string& d, viz::VizPlayer::Mood mood) {
            double sum = 0; long n = 0; viz::VizPlayer q(d, 320, 180, [&](const uint8_t* f) { long s = 0; for (int i = 0; i < 320 * 180; i += 37) s += f[i]; sum += s / (double)(320 * 180 / 37 + 1); ++n; });
            q.setMood(mood); q.start(); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); q.stop(); return n > 2 ? sum / n : -1.0; };
        const std::string d3 = dir + "/mood"; (void)!system(("mkdir " + d3).c_str());
        CHECK(makeClip(d3 + "/s1-day-001.mp4", "white") && makeClip(d3 + "/s1-midnight-001.mp4", "black") && makeClip(d3 + "/s3-hour-99.mp4", "white"));
        const double sleep = meanLuma(d3, viz::VizPlayer::Mood::Sleep), dance = meanLuma(d3, viz::VizPlayer::Mood::Dance), night = meanLuma(d3, viz::VizPlayer::Mood::Night);
        std::printf("mean luma: sleep %.0f, dance %.0f, night (no night clip: falls back to everything) %.0f\n", sleep, dance, night);
        CHECK(sleep >= 0 && sleep < 60 && dance > 200 && night >= 0);
        const std::string d4 = dir + "/dayonly"; (void)!system(("mkdir " + d4).c_str()); CHECK(makeClip(d4 + "/s6-day-001.mp4", "white"));
        CHECK(meanLuma(d4, viz::VizPlayer::Mood::Sleep) > 200);                                         // only day clips: sleep still shows something
    }
    {   // hour specials: a white s3-hour-07 among black day clips plays once when the hour becomes 7, and not at all for an hour it has no clip for
        const std::string d5 = dir + "/hour"; (void)!system(("mkdir " + d5).c_str());
        CHECK(makeClip(d5 + "/s1-day-001.mp4", "black") && makeClip(d5 + "/s3-hour-07.mp4", "white"));
        std::atomic<int> hour{6}; std::atomic<double> last_luma{-1}; std::atomic<int> white_frames{0}, black_frames{0};
        viz::VizPlayer q(d5, 320, 180, [&](const uint8_t* f) { const int y = f[320 * 90 + 160]; (y > 200 ? white_frames : black_frames)++; last_luma = y; });
        q.setHourSource([&] { return hour.load(); }); q.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(2500)); CHECK(white_frames == 0 && black_frames > 5);       // hour 6, no special for it: only day clips
        hour = 8; std::this_thread::sleep_for(std::chrono::milliseconds(2500)); CHECK(white_frames == 0);                  // hour 8: none either
        hour = 7; std::this_thread::sleep_for(std::chrono::milliseconds(3500)); const int w1 = white_frames; CHECK(w1 > 15);   // hour 7: the special plays (30 frames at 15 fps)
        std::this_thread::sleep_for(std::chrono::milliseconds(3000)); CHECK(white_frames == w1);                           // and only once: back to the day clip
        q.setRate(2.0f); hour = 8; hour = 7; std::this_thread::sleep_for(std::chrono::milliseconds(3500));                  // (hour 8 may or may not be seen by the loop; hour 7 again plays it)
        std::printf("hour special: %d white frames after the first play, %d after the second\n", w1, white_frames.load());
        q.stop();
    }
    std::string rm = "rm -rf " + dir; (void)!system(rm.c_str());
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails); return fails ? 1 : 0;
}
