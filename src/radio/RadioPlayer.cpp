#include "RadioPlayer.h"
#include "StreamUrl.h"
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <dirent.h>
#include <random>
#include <vector>

namespace radio {

namespace {
const char* kTail = "audioconvert ! audioresample ! audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
                    "appsink name=sink sync=true max-buffers=16 drop=false";
using Clock = std::chrono::steady_clock;
}  // namespace

std::vector<std::string> RadioPlayer::listTracks(const std::string& dir) {
    std::vector<std::string> v;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.size() > 4 && n.compare(n.size() - 4, 4, ".mp3") == 0) v.push_back(dir + "/" + n); }
        closedir(d);
    }
    std::sort(v.begin(), v.end()); return v;
}

std::string RadioPlayer::pickTrack(const std::vector<std::string>& tracks, bool night, const std::string& last) {
    std::vector<std::string> pool;
    for (const auto& t : tracks) {
        const std::string n = t.substr(t.rfind('/') + 1);
        if (n.rfind("Special", 0) == 0) continue;                           // the hour jingles are not background music
        if ((n.rfind("Night", 0) == 0) == night) pool.push_back(t);
    }
    if (pool.empty()) for (const auto& t : tracks) pool.push_back(t);       // a folder with only day (or only night) tracks plays what it has
    if (pool.empty()) return "";
    static thread_local std::mt19937 rng(std::random_device{}());
    size_t i = rng() % pool.size(); if (pool.size() > 1 && pool[i] == last) i = (i + 1) % pool.size();
    return pool[i];
}

RadioPlayer::Segment RadioPlayer::plan(const std::vector<std::string>& tracks, int hour, int minute, double sec, const std::string& last) {
    Segment s;
    if (minute == 0 && sec < kJingleEnd) {
        std::vector<std::string> sp;
        for (const auto& t : tracks) if (t.substr(t.rfind('/') + 1).rfind("Special", 0) == 0) sp.push_back(t);
        if (!sp.empty()) { static thread_local std::mt19937 rng(std::random_device{}()); s.path = sp[rng() % sp.size()]; s.start = sec; s.stop = kJingleEnd; return s; }
    }
    s.path = pickTrack(tracks, hour >= 21 || hour < 6, last); s.start = std::min(sec, 59.5); s.stop = 60.0; return s;
}

RadioPlayer::RadioPlayer() = default;
RadioPlayer::~RadioPlayer() { stop(); }

bool RadioPlayer::validUrl(const std::string& u) { return validStreamUrl(u); }

const char* RadioPlayer::stateName(State s) {
    switch (s) { case State::Idle: return "idle"; case State::Connecting: return "connecting"; case State::Playing: return "playing"; case State::Error: return "error"; }
    return "?";
}

void RadioPlayer::setState(State s) {
    const State old = state_.exchange(s);
    if (old != s && hooks.state) hooks.state(s);
}

void RadioPlayer::setTitle(const std::string& t) {
    { std::lock_guard<std::mutex> l(m_); if (title_ == t) return; title_ = t; }
    if (hooks.title) hooks.title(t);
}

bool RadioPlayer::wanted(unsigned gen) const { std::lock_guard<std::mutex> l(m_); return want_ && gen_ == gen; }

bool RadioPlayer::sleepFor(int ms, unsigned gen) {
    std::unique_lock<std::mutex> l(m_);
    cv_.wait_for(l, std::chrono::milliseconds(ms), [&] { return !want_ || gen_ != gen; });
    return want_ && gen_ == gen;
}

void RadioPlayer::play(const std::string& url) {
    if (test_head.empty() && !validUrl(url)) {
        say("radio: refusing '" + url.substr(0, 80) + "' (only http:// and https:// stream URLs are played)");
        stop();
        setState(State::Error);
        return;
    }
    std::thread old;                                                            // a worker that already left (running_ false) but was never joined
    { std::lock_guard<std::mutex> l(m_); url_ = url; want_ = true; ++gen_; if (!running_) old = std::move(th_); }
    if (old.joinable()) old.join();
    std::lock_guard<std::mutex> l(m_);
    if (want_ && !running_) { running_ = true; th_ = std::thread([this] { loop(); }); }
    cv_.notify_all();
}

void RadioPlayer::releaseHeld() { if (held_stop_) { held_stop_ = false; if (hooks.stop) hooks.stop(); } }

void RadioPlayer::stop() {
    std::thread t;
    { std::lock_guard<std::mutex> l(m_); want_ = false; ++gen_; t = std::move(th_); cv_.notify_all(); }
    if (t.joinable()) t.join();
    releaseHeld();
    { std::lock_guard<std::mutex> l(m_); title_.clear(); }
    setState(State::Idle);
}

void RadioPlayer::loop() {
    int backoff = retry_min_ms;
    for (;;) {
        std::string url; unsigned gen;
        { std::lock_guard<std::mutex> l(m_); if (!want_) { running_ = false; return; } url = url_; gen = gen_; }
        setState(State::Connecting);
        setTitle("");
        const bool played = runOnce(url, gen);
        if (held_stop_ && !played) releaseHeld();                              // the next station never started: let the truck stream go
        if (track_end_ && wanted(gen)) { track_end_ = false; backoff = retry_min_ms; continue; }   // Uniqlock: that track finished, the next follows at once
        if (!wanted(gen)) {                                                     // stop() or another station: go round (or leave) with no delay
            std::lock_guard<std::mutex> l(m_); if (!want_) { running_ = false; return; } backoff = retry_min_ms; continue;
        }
        setState(State::Error);
        if (played) backoff = retry_min_ms;
        say("radio: stream lost, retrying in " + std::to_string(backoff) + " ms");
        sleepFor(backoff, gen);
        backoff = std::min(backoff * 2, retry_max_ms);
    }
}

bool RadioPlayer::runOnce(const std::string& url, unsigned gen) {
    const std::string desc = (test_head.empty() ? std::string("uridecodebin3 name=src") : test_head) + " ! " + kTail;
    GError* err = nullptr;
    GstElement* pipe = gst_parse_launch(desc.c_str(), &err);
    if (!pipe) { say(std::string("radio: pipeline: ") + (err ? err->message : "?")); if (err) g_error_free(err); return false; }
    if (err) g_error_free(err);
    const bool uniq = url == kUniqlockUrl;                                  // Uniqlock's music: one local track per pipeline, then the next (a track's end is not a dead stream)
    bool track_end = false; Segment seg;
    if (test_head.empty()) {
        std::string uri = url;
        if (uniq) {
            timespec ts{}; clock_gettime(CLOCK_REALTIME, &ts); const double lead = 0.3;       // the pipeline needs a moment to start: aim where the clock will be then
            const std::time_t tt = ts.tv_sec + (time_t)(lead); std::tm tm{}; localtime_r(&tt, &tm);
            const Segment g = plan(listTracks(music_dir), tm.tm_hour, tm.tm_min, tm.tm_sec + std::fmod(ts.tv_nsec / 1e9 + lead, 1.0), last_track_);
            if (g.path.empty()) { say("radio: no Uniqlock tracks in " + music_dir); gst_object_unref(pipe); return false; }
            seg = g; last_track_ = g.path; gchar* u = gst_filename_to_uri(g.path.c_str(), nullptr); uri = u ? u : ""; g_free(u);
            std::string n = g.path.substr(g.path.rfind('/') + 1); if (n.size() > 4) n.resize(n.size() - 4); setTitle("Uniqlock: " + n);
        }
        GstElement* src = gst_bin_get_by_name(GST_BIN(pipe), "src");
        if (src) { g_object_set(src, "uri", uri.c_str(), nullptr); gst_object_unref(src); }   // a property, never spliced into the description: no quoting to get wrong
    }
    GstElement* sink = gst_bin_get_by_name(GST_BIN(pipe), "sink");
    GstBus* bus = gst_element_get_bus(pipe);
    bool played = false, started = false;
    std::vector<uint8_t> buf; size_t off = 0;
    const auto t0 = Clock::now();

    bool ready = true;
    if (uniq && clock_sync && test_head.empty()) {                          // preroll, then seek to where the clock is in this track and stop where the segment ends
        ready = gst_element_set_state(pipe, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE && gst_element_get_state(pipe, nullptr, nullptr, 3 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
        if (ready) {
            timespec ts{}; clock_gettime(CLOCK_REALTIME, &ts); std::tm tm{}; const std::time_t tt = ts.tv_sec; localtime_r(&tt, &tm);
            double at = tm.tm_sec + ts.tv_nsec / 1e9 + (seg.stop == kJingleEnd ? 60 * tm.tm_min : 0); if (seg.stop != kJingleEnd && at < seg.start - 1) at = seg.start;   // (a rollover during the preroll: start the new minute's track at its beginning)
            at = std::clamp(at, 0.0, seg.stop - 0.5);
            ready = gst_element_seek(pipe, 1.0, GST_FORMAT_TIME, (GstSeekFlags)(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE), GST_SEEK_TYPE_SET, (gint64)(at * GST_SECOND), GST_SEEK_TYPE_SET, (gint64)(seg.stop * GST_SECOND));
            if (!ready) say("radio: could not seek the Uniqlock track");
        }
    }
    if (!ready || gst_element_set_state(pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) say("radio: could not start the pipeline");
    else while (wanted(gen)) {
        const bool filling = held_stop_ && !started;                            // a station switch: the truck's stream is still open, so keep it fed with silence (paced, timestamps unbroken) until the new station
        GstSample* s = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), (filling ? 20 : 100) * GST_MSECOND);   // sounds - a gap with no audio and no new Start made the truck play the next audio badly
        if (filling && hooks.pcm) {
            static const std::vector<uint8_t> kSilence(kChunkBytes, 0);
            for (const auto now = Clock::now(); fill_t_ + std::chrono::milliseconds(20) <= now; fill_t_ += std::chrono::milliseconds(20)) hooks.pcm(kSilence.data(), kChunkBytes);
        }
        if (s) {
            GstBuffer* b = gst_sample_get_buffer(s); GstMapInfo mi;
            if (b && gst_buffer_map(b, &mi, GST_MAP_READ)) { buf.insert(buf.end(), mi.data, mi.data + mi.size); gst_buffer_unmap(b, &mi); }
            gst_sample_unref(s);
            while (buf.size() - off >= kChunkBytes) {
                if (!started) { started = played = true; held_stop_ = false; setState(State::Playing); if (hooks.start) hooks.start(); }   // (a held stop is taken over by this stream's own)
                if (hooks.pcm) hooks.pcm(buf.data() + off, kChunkBytes);
                off += kChunkBytes;
            }
            if (off > (1u << 16)) { buf.erase(buf.begin(), buf.begin() + (long)off); off = 0; }
        }
        bool dead = false;
        while (GstMessage* m = gst_bus_pop_filtered(bus, (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS | GST_MESSAGE_TAG))) {
            if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_TAG) {
                GstTagList* tl = nullptr; gst_message_parse_tag(m, &tl); gchar* t = nullptr;
                if (tl && gst_tag_list_get_string(tl, GST_TAG_TITLE, &t) && t) { setTitle(t); g_free(t); }
                if (tl) gst_tag_list_unref(tl);
            } else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
                GError* e = nullptr; gst_message_parse_error(m, &e, nullptr); say(std::string("radio: ") + (e ? e->message : "error")); if (e) g_error_free(e); dead = true;
            } else if (uniq) { track_end = true; dead = true; }
            else { say("radio: end of stream"); dead = true; }
            gst_message_unref(m);
        }
        if (dead) break;
        if (!started && Clock::now() - t0 > std::chrono::milliseconds(stall_ms)) { say("radio: no audio from the stream, giving up on this connection"); break; }
    }
    gst_element_set_state(pipe, GST_STATE_NULL);
    if (started && hooks.stop) {
        bool switching; { std::lock_guard<std::mutex> l(m_); switching = want_ && (gen_ != gen || (track_end && played)); }
        if (switching) { held_stop_ = true; fill_t_ = Clock::now(); }                                       // another station follows at once: the truck's stream stays open (closing and reopening it stalled the truck)
        else hooks.stop();
    }
    track_end_ = track_end && played;
    gst_object_unref(bus);
    if (sink) gst_object_unref(sink);
    gst_object_unref(pipe);
    return played;
}

}  // namespace radio
