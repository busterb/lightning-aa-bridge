#include "RadioPlayer.h"
#include "StreamUrl.h"
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <algorithm>
#include <chrono>
#include <vector>

namespace radio {

namespace {
const char* kTail = "audioconvert ! audioresample ! audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
                    "appsink name=sink sync=true max-buffers=16 drop=false";
using Clock = std::chrono::steady_clock;
}  // namespace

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
    if (test_head.empty()) {
        GstElement* src = gst_bin_get_by_name(GST_BIN(pipe), "src");
        if (src) { g_object_set(src, "uri", url.c_str(), nullptr); gst_object_unref(src); }   // a property, never spliced into the description: no quoting to get wrong
    }
    GstElement* sink = gst_bin_get_by_name(GST_BIN(pipe), "sink");
    GstBus* bus = gst_element_get_bus(pipe);
    bool played = false, started = false;
    std::vector<uint8_t> buf; size_t off = 0;
    const auto t0 = Clock::now();

    if (gst_element_set_state(pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) say("radio: could not start the pipeline");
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
            } else { say("radio: end of stream"); dead = true; }
            gst_message_unref(m);
        }
        if (dead) break;
        if (!started && Clock::now() - t0 > std::chrono::milliseconds(stall_ms)) { say("radio: no audio from the stream, giving up on this connection"); break; }
    }
    gst_element_set_state(pipe, GST_STATE_NULL);
    if (started && hooks.stop) {
        bool switching; { std::lock_guard<std::mutex> l(m_); switching = want_ && gen_ != gen; }
        if (switching) { held_stop_ = true; fill_t_ = Clock::now(); }                                       // another station follows at once: the truck's stream stays open (closing and reopening it stalled the truck)
        else hooks.stop();
    }
    gst_object_unref(bus);
    if (sink) gst_object_unref(sink);
    gst_object_unref(pipe);
    return played;
}

}  // namespace radio
