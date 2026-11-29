#pragma once
// RadioController: the radio the UI talks to (ui::RadioControl). It owns the RadioPlayer, feeds its audio to the vehicle through the AvRelay gate (radioStart / radioData /
// radioStop: focus first, the phone's media held meanwhile), keeps the station list (the user's file plus the Nearby file), and runs the Nearby lookup as a separate
// process (scripts/aa-bridge-stations.py: the bridge has no network code of its own). When the vehicle takes the audio focus away the radio stops.
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "../AvRelay.h"
#include "../Config.h"
#include "../ui/RadioControl.h"
#include "RadioPlayer.h"

namespace radio {

class RadioController : public ui::RadioControl {
public:
    RadioController(const Config& cfg, std::shared_ptr<AvRelay> av);
    ~RadioController() override;
    void play(const std::string& url) override;
    void stop() override;
    void refreshNearby() override;
    ui::RadioState state() override;
    unsigned serial() override;

    void reloadStations();                      // re-read the user's list and the Nearby list
    RadioPlayer& player() { return player_; }   // tests set test_head / retry times before play()

private:
    void bump();                                // caller holds m_: the state changed
    void worker();                              // deferred stop (from the vehicle's thread) and the Nearby helper
    void runHelper();
    void say(const std::string& s) const;
    int64_t nowUs() const;

    Config cfg_;
    std::shared_ptr<AvRelay> av_;
    RadioPlayer player_;
    mutable std::mutex m_;
    ui::RadioState st_;
    std::condition_variable cv_;
    std::thread th_;
    bool stop_req_ = false, nearby_req_ = false, quit_ = false;
};

}  // namespace radio
