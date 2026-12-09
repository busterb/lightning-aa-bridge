#pragma once
// RadioController: the radio the UI talks to (ui::RadioControl). It owns the RadioPlayer, feeds its audio to the vehicle through the AvRelay gate (radioStart / radioData /
// radioStop: focus first, the phone's media held meanwhile), keeps the station list (the user's file plus the Nearby file), and runs the Nearby lookup as a separate
// process (scripts/aa-bridge-stations.py: the bridge has no network code of its own). When the vehicle takes the audio focus away the radio stops.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "../AvRelay.h"
#include "../Config.h"
#include "../RawRelay.h"
#include "../ui/RadioControl.h"
#include "ClusterText.h"
#include "RadioPlayer.h"

namespace radio {

class RadioController : public ui::RadioControl {
public:
    RadioController(const Config& cfg, std::shared_ptr<AvRelay> av);
    ~RadioController() override;
    void play(const std::string& url) override;
    void stop() override;
    void pause() override;
    void refreshNearby() override;
    ui::RadioState state() override;
    unsigned serial() override;

    // The radio and the phone's player take turns: starting a station pauses a phone that is streaming music (media key PAUSE), stopping resumes it (PLAY) - only if we paused it.
    void setPhoneKeys(std::function<void(int keycode)> f) { phone_key_ = std::move(f); }

    // What the vehicle's cluster shows while a station is on: the station (and the stream's own title, when it has one) instead of the phone's player. Optional.
    void setMediaRelay(std::shared_ptr<RawRelay> r) { media_ = std::move(r); }

    int page_ms = 3000;                         // a long title is shown in pieces of at most 19 bytes, one every page_ms (tests shorten it)

    void reloadStations();                      // re-read the user's list and the Nearby list
    RadioPlayer& player() { return player_; }   // tests set test_head / retry times before play()

private:
    void bump();                                // caller holds m_: the state changed
    void worker();                              // deferred stop (from the vehicle's thread) and the Nearby helper
    void runHelper();
    void publishNowPlaying();                   // the station / title to the vehicle (media status channel): builds the pages, shows the first
    void sendPage(bool with_status);            // the current page of the song line
    void resumePhone();                         // PLAY to the phone, if the radio paused it
    void say(const std::string& s) const;
    int64_t nowUs() const;

    Config cfg_;
    std::shared_ptr<AvRelay> av_;
    RadioPlayer player_;
    mutable std::mutex m_;
    ui::RadioState st_;
    std::condition_variable cv_;
    std::thread th_;
    std::shared_ptr<RawRelay> media_;
    std::vector<std::string> pages_; size_t page_ = 0; bool pages_changed_ = false;     // the song line's pages (more than one = the worker turns them over), guarded by m_
    std::function<void(int)> phone_key_;
    std::atomic<bool> phone_paused_{false};
    std::atomic<int64_t> pause_sent_ms_{0};          // when we last paused the phone: its stream flickers right after, which is not the user
    bool stop_req_ = false, nearby_req_ = false, quit_ = false;
};

}  // namespace radio
