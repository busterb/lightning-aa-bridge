#pragma once
// RadioPlayer: plays one internet-radio stream (HTTP/HTTPS Icecast/Shoutcast, HLS, anything uridecodebin handles) and hands it out as 48 kHz stereo s16le PCM in
// 20 ms chunks - the exact format of the truck's MEDIA sink - so the owner can feed it to AvRelay (start / data / stop), the same way the call bridge feeds GUIDANCE.
//
//   url --uridecodebin3--> audioconvert --> audioresample --> S16LE 48000 2ch --> appsink --(rechunk 20 ms)--> hooks.pcm
//
// One worker thread owns the pipeline: it builds it, pulls samples, watches the bus (errors, end of stream, ICY title tags) and rebuilds it with a backoff when the
// stream dies (a truck drives through dead spots: the hotspot drops and comes back). play() and stop() never block on the network.
// Only http:// and https:// URLs are accepted (a station list is a text file a user edits: it must not be able to open file:// or device paths).
// Hooks are called from the worker thread, outside the player's lock.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace radio {

class RadioPlayer {
public:
    enum class State { Idle, Connecting, Playing, Error };
    struct Hooks {
        std::function<void()> start;                                        // first audio of a (re)connect: open the truck's MEDIA stream
        std::function<void(const uint8_t* pcm, size_t n)> pcm;              // exactly kChunkBytes of 48 kHz stereo s16le (20 ms)
        std::function<void()> stop;                                         // that audio ended (stop(), station change, or the stream died): close it
        std::function<void(State)> state;
        std::function<void(const std::string&)> title;                      // stream title (ICY StreamTitle), "" when the stream changes
        std::function<void(const std::string&)> log;
    };
    Hooks hooks;                                                            // set before play()
    static constexpr size_t kChunkBytes = 960 * 2 * 2;                     // 20 ms at 48 kHz, 2 channels, 16 bit
    int retry_min_ms = 1000, retry_max_ms = 15000;                          // reconnect backoff (doubles, resets after the first audio of a connection)
    int stall_ms = 15000;                                                   // no audio this long after connecting = dead: rebuild
    std::string music_dir;                                                  // where the Uniqlock station (kUniqlockUrl) finds its .mp3 tracks
    std::string test_head;                                                  // tests only: a pipeline head ("audiotestsrc ...") used instead of uridecodebin

    RadioPlayer();
    ~RadioPlayer();
    RadioPlayer(const RadioPlayer&) = delete;
    RadioPlayer& operator=(const RadioPlayer&) = delete;

    void play(const std::string& url);                                      // start, or switch to, this stream; returns at once
    void stop();                                                            // stop and join the worker (bounded: ~100 ms)
    State state() const { return state_.load(); }
    std::string title() const { std::lock_guard<std::mutex> l(m_); return title_; }
    std::string url() const { std::lock_guard<std::mutex> l(m_); return url_; }

    static std::vector<std::string> listTracks(const std::string& dir);    // the .mp3 files in dir, sorted
    static std::string pickTrack(const std::vector<std::string>& tracks, bool night, const std::string& last);   // night: "Night - ..." files; else the plain ones (never "Special - ..."); never `last` twice running
    // What Uniqlock plays at this wall-clock moment (hour 0-23, minute, seconds with fraction). Like the original clock: a track is a minute long and plays from its
    // offset of the current second to its end, so the music is always at the clock's position; in the first 30 s of an hour the "Special - Hour" jingle plays instead.
    struct Segment { std::string path; double start = 0, stop = 0; };      // seconds into the file; path "" = no tracks
    static Segment plan(const std::vector<std::string>& tracks, int hour, int minute, double sec, const std::string& last);
    static constexpr double kJingleEnd = 30.056;                            // the original plays the first 30 s of the jingle (15 s for a short hour video: the clips here are 30 s)
    bool clock_sync = true;                                                 // false (tests): play each track whole, from its start
    static bool validUrl(const std::string& url);                           // http(s) with a host, no spaces or control characters
    static const char* stateName(State s);

private:
    void loop();
    bool runOnce(const std::string& url, unsigned gen);                    // one pipeline lifetime; true = it played audio
    bool wanted(unsigned gen) const;
    void setState(State s);
    void setTitle(const std::string& t);
    void say(const std::string& s) const { if (hooks.log) hooks.log(s); }
    bool sleepFor(int ms, unsigned gen);                                    // interruptible; false if the request changed or stop() was called

    mutable std::mutex m_;
    std::condition_variable cv_;
    std::thread th_;
    std::string url_, title_;
    unsigned gen_ = 0;                                                      // bumps on every play() / stop(): the worker abandons a pipeline built for an older one
    bool want_ = false, running_ = false;
    std::chrono::steady_clock::time_point fill_t_{};                                             // when the silence that bridges a switch is next due
    bool track_end_ = false; std::string last_track_;                       // Uniqlock: the track that just ended asks for the next at once; the one before it is not repeated (worker thread)
    bool held_stop_ = false;                                                 // a station switch skipped hooks.stop (worker thread; stop() after its join)
    void releaseHeld();
    std::atomic<State> state_{State::Idle};
};

}  // namespace radio
