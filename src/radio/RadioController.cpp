#include "RadioController.h"
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>
#include <iostream>
#include "Stations.h"

extern char** environ;

namespace radio {

RadioController::RadioController(const Config& cfg, std::shared_ptr<AvRelay> av) : cfg_(cfg), av_(std::move(av)) {
    page_ms = cfg.cluster_page_ms;
    player_.music_dir = cfg.uniqlock_dir;
    reloadStations();
    player_.hooks.log = [this](const std::string& s) { say(s); };
    player_.hooks.start = [this] {                                          // the first audio of a connection: take the truck's MEDIA stream
        const bool ok = av_->radioStart();
        std::lock_guard<std::mutex> l(m_);
        st_.message = ok ? "" : "Not connected to the truck";
        bump();
    };
    av_->setRadioDuckPct(cfg.radio_duck_voice_pct);                                   // turned down while the phone listens for a voice command
    player_.hooks.pcm = [this](const uint8_t* p, size_t n) { av_->radioData((uint64_t)nowUs(), p, n); };
    player_.hooks.stop = [this] { av_->radioStop(); };
    player_.hooks.title = [this](const std::string& t) { { std::lock_guard<std::mutex> l(m_); if (st_.title == t) return; st_.title = t; bump(); } publishNowPlaying(); };
    player_.hooks.state = [this](RadioPlayer::State s) {
        std::lock_guard<std::mutex> l(m_);
        st_.phase = s == RadioPlayer::State::Connecting ? ui::RadioState::Connecting : s == RadioPlayer::State::Playing ? ui::RadioState::Playing
                  : s == RadioPlayer::State::Error ? ui::RadioState::Error : ui::RadioState::Idle;
        if (s == RadioPlayer::State::Error) st_.message = "Cannot play this station right now";
        else if (s == RadioPlayer::State::Playing || s == RadioPlayer::State::Connecting) st_.message.clear();
        if (s != RadioPlayer::State::Playing) st_.title.clear();
        bump();
    };
    // The vehicle took the audio away (or refused it): stop. This runs on the vehicle's receive thread, so the stop itself is handed to the worker.
    av_->setRadioFocusCallback([this](int state) {
        if (state != 3) return;                                            // AUDIO_FOCUS_STATE_LOSS only: ducking and transient losses are the vehicle's to handle
        std::lock_guard<std::mutex> l(m_); stop_req_ = true; st_.message = "The truck took the audio"; bump(); cv_.notify_all();
    });
    // The user pressed play on the phone: the phone's player takes over, the radio stops (and does not send PLAY back: the phone is already playing).
    av_->setPhoneMediaStartCallback([this] {
        if (nowUs() / 1000 - pause_sent_ms_.load() < 1500) return;
        std::lock_guard<std::mutex> l(m_);
        if (st_.phase == ui::RadioState::Idle && !st_.paused) return;
        phone_paused_ = false; stop_req_ = true; st_.message = "Phone music started"; bump(); cv_.notify_all();
    });
    th_ = std::thread([this] { worker(); });
}

RadioController::~RadioController() {
    av_->setRadioFocusCallback(nullptr); av_->setPhoneMediaStartCallback(nullptr);
    { std::lock_guard<std::mutex> l(m_); quit_ = true; cv_.notify_all(); }
    if (th_.joinable()) th_.join();
    player_.stop();
    av_->radioStop();                                                      // harmless if the player's stop hook already did it
}

void RadioController::say(const std::string& s) const { std::cout << "[Radio] " << s << std::endl; }
int64_t RadioController::nowUs() const { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void RadioController::bump() { ++st_.serial; }

constexpr int kKeyMediaPlay = 126, kKeyMediaPause = 127;   // Android KEYCODE_MEDIA_PLAY / _PAUSE
constexpr size_t kClusterChars = 19;                        // what the truck's cluster shows of the song line

// Protobuf by hand (two tiny messages): MediaPlaybackStatus {state=1, media_source=2, playback_seconds=3} and MediaPlaybackMetadata {song=1, artist=2, album=3}.
static std::string pbStr(int field, std::string v) {
    v = utf8Cut(v, 100);                                                        // short strings only (a one-byte length keeps this trivial), cut between characters
    return std::string(1, (char)(field << 3 | 2)) + std::string(1, (char)v.size()) + v;
}

void RadioController::publishNowPlaying() {
    if (!media_) return;
    {
        std::lock_guard<std::mutex> l(m_);
        if (st_.phase == ui::RadioState::Idle) return;                           // a late title after a stop must not bring the override back
        std::string station; for (const auto& s : st_.stations) if (s.url == st_.url) { station = s.name; break; }
        if (station.empty()) station = "Internet radio";
        // The cluster shows only the song line, at most kClusterChars bytes: the stream's title when it fits; otherwise pages of whole words, the station first, one every page_ms.
        const auto tp = clusterPages(st_.title, kClusterChars);
        if (st_.title.empty()) pages_ = clusterPages(station, kClusterChars);
        else if (tp.size() == 1) pages_ = tp;
        else { pages_ = clusterPages(station, kClusterChars); pages_.insert(pages_.end(), tp.begin(), tp.end()); }
        if (page_ms <= 0 && pages_.size() > 1) pages_.resize(1);                  // paging off: the first piece only
        page_ = 0; pages_changed_ = true; cv_.notify_all();                                          // the worker starts (or stops) turning pages
    }
    sendPage(true);
}

void RadioController::sendPage(bool with_status) {
    std::string station, title, song; bool paused = false;
    { std::lock_guard<std::mutex> l(m_);
      if (st_.phase == ui::RadioState::Idle && !st_.paused) return;
      paused = st_.paused;
      for (const auto& s : st_.stations) if (s.url == st_.url) { station = s.name; break; }
      if (station.empty()) station = "Internet radio";
      title = st_.title; song = pages_.empty() ? station : pages_[page_ % pages_.size()]; }
    media_->setOverride(true);
    if (with_status) media_->sendOverride(0x8001, std::string(paused ? "\x08\x03" : "\x08\x02", 2) + pbStr(2, "Internet radio") + std::string("\x18\x00", 2));   // PLAYING (or PAUSED)
    media_->sendOverride(0x8003, pbStr(1, song) + pbStr(2, station) + pbStr(3, title.empty() ? station : title));    // song line (paged), artist = station, album = the whole title
}

void RadioController::resumePhone() {
    if (media_) media_->setOverride(false);                                     // the vehicle shows the phone's player again
    if (phone_paused_.exchange(false) && phone_key_) { say("resuming the phone's player"); phone_key_(kKeyMediaPlay); }
}

void RadioController::play(const std::string& url) {
    if (!validStreamUrl(url)) { say("refusing a station URL that is not http(s)"); return; }
    if (phone_key_ && !phone_paused_.load() && av_->phoneMediaActive()) { phone_paused_ = true; pause_sent_ms_ = nowUs() / 1000; say("pausing the phone's player"); phone_key_(kKeyMediaPause); }
    { std::lock_guard<std::mutex> l(m_); st_.url = url; st_.phase = ui::RadioState::Connecting; st_.paused = false; st_.title.clear(); st_.message.clear(); bump(); }
    publishNowPlaying();
    player_.play(url);
}

void RadioController::stop() {
    player_.stop();
    resumePhone();
    std::lock_guard<std::mutex> l(m_); st_.phase = ui::RadioState::Idle; st_.paused = false; st_.title.clear(); st_.message.clear(); bump();
}

// Pause: the stream goes quiet but the radio stays the source: the phone's player stays paused, the vehicle keeps showing the station (as paused), and Play starts the station
// again (a live stream has no position to keep, it rejoins live).
void RadioController::pause() {
    player_.stop();
    { std::lock_guard<std::mutex> l(m_); st_.phase = ui::RadioState::Idle; st_.paused = true; st_.title.clear(); st_.message.clear(); bump(); }
    if (media_) sendPage(true);
}

ui::RadioState RadioController::state() { std::lock_guard<std::mutex> l(m_); return st_; }
unsigned RadioController::serial() { std::lock_guard<std::mutex> l(m_); return st_.serial; }

void RadioController::reloadStations() {
    std::vector<Station> own;
    if (!RadioPlayer::listTracks(cfg_.uniqlock_dir).empty()) own.push_back({"Uniqlock", kUniqlockUrl});   // first in the list when its music is installed
    auto list = mergeStations(std::move(own), mergeStations(loadStations(cfg_.radio_stations), loadStations(cfg_.radio_nearby)));
    std::lock_guard<std::mutex> l(m_);
    st_.stations.clear();
    for (const auto& s : list) st_.stations.push_back({s.name, s.url});
    bump();
}

void RadioController::refreshNearby() {
    std::lock_guard<std::mutex> l(m_);
    if (st_.searching) return;
    if (cfg_.radio_country.empty() && cfg_.radio_region.empty()) { st_.message = "Set radio_country and radio_region in the config file"; bump(); return; }
    st_.searching = true; st_.message = "Searching for stations..."; bump(); nearby_req_ = true; cv_.notify_all();
}

void RadioController::worker() {
    std::unique_lock<std::mutex> l(m_);
    for (;;) {
        const auto wake = [&] { return quit_ || stop_req_ || nearby_req_ || pages_changed_; };
        if (media_ && pages_.size() > 1 && st_.phase != ui::RadioState::Idle) {
            if (!cv_.wait_for(l, std::chrono::milliseconds(page_ms), wake)) { ++page_; l.unlock(); sendPage(false); l.lock(); continue; }       // time to turn the page
        } else cv_.wait(l, wake);
        if (quit_) return;
        if (pages_changed_) { pages_changed_ = false; if (!stop_req_ && !nearby_req_) continue; }               // new pages: look again whether the timer is needed
        if (stop_req_) { stop_req_ = false; l.unlock(); player_.stop(); resumePhone(); l.lock(); st_.phase = ui::RadioState::Idle; st_.paused = false; st_.title.clear(); bump(); }   // keeps the message set by whoever asked
        if (nearby_req_) { nearby_req_ = false; l.unlock(); runHelper(); l.lock(); }
    }
}

// The lookup runs as a child process, started without a shell (the region comes from a config file, but nothing is ever parsed as a command line), and is given a minute.
void RadioController::runHelper() {
    std::vector<std::string> args = {cfg_.radio_helper};
    if (!cfg_.radio_country.empty()) { args.push_back("--country"); args.push_back(cfg_.radio_country); }
    if (!cfg_.radio_region.empty()) { args.push_back("--region"); args.push_back(cfg_.radio_region); }
    args.push_back("--out"); args.push_back(cfg_.radio_nearby); args.push_back("--limit"); args.push_back("40");
    std::vector<char*> argv; for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str())); argv.push_back(nullptr);
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0); posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0; const int rc = posix_spawn(&pid, cfg_.radio_helper.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    int code = -1;
    if (rc == 0) {
        for (int waited = 0;; waited += 100) {
            int status = 0; const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid) { code = WIFEXITED(status) ? WEXITSTATUS(status) : -1; break; }
            bool quit; { std::lock_guard<std::mutex> l(m_); quit = quit_; }
            if (quit || waited >= 60000) { ::kill(pid, SIGKILL); ::waitpid(pid, &status, 0); break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    } else say(std::string("could not start the station lookup (") + cfg_.radio_helper + ")");
    std::string msg;
    if (code == 0) { reloadStations(); const size_t n = loadStations(cfg_.radio_nearby).size(); msg = "Found " + std::to_string(n) + (n == 1 ? " station" : " stations"); }
    else if (code == 1) msg = "No internet, or the station directory did not answer";
    else if (code == 3) msg = "No stations found for " + (cfg_.radio_region.empty() ? cfg_.radio_country : cfg_.radio_region);
    else if (code == 2) msg = "Check radio_country (two letters) and radio_region in the config file";
    else msg = rc == 0 ? "The station lookup failed" : "The station lookup is not installed";
    std::lock_guard<std::mutex> l(m_); st_.searching = false; st_.message = msg; bump();
}

}  // namespace radio
