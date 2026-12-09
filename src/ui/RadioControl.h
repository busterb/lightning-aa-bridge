#pragma once
// What the Radio pane and page need from the radio: pick a stream, stop, look for nearby stations, and read the state. UiController only knows this interface
// (the real implementation, radio::RadioController, is linked into aa-bridge only), so the pane and page are testable with a fake. Same idea as WifiConnector.
#include <string>
#include <vector>

namespace ui {

struct RadioStation { std::string name, url; };

struct RadioState {
    enum Phase { Idle, Connecting, Playing, Error } phase = Idle;
    std::string url;                       // the stream selected: playing, being connected, or the last one played ("" = none)
    std::string title;                     // what the stream says is playing ("" = unknown)
    std::string message;                   // one line for the page footer and the pane: why it failed, "Searching...", "Found 12 stations"
    bool searching = false;                // a Nearby lookup is running
    std::vector<RadioStation> stations;    // the user's list, then the nearby list (each station once)
    bool paused = false;                   // the user paused the station: phase is Idle but the radio is still the source (the phone stays paused); Play starts the station again
    unsigned serial = 0;                   // bumps whenever anything above changes (the UI redraws only then)
};

class RadioControl {
public:
    virtual ~RadioControl() = default;
    virtual void play(const std::string& url) = 0;      // start or switch; returns at once
    virtual void stop() = 0;                            // leave the radio: the phone's player takes over again
    virtual void pause() { stop(); }                    // keep the radio as the source but silent; play(url) starts it again
    virtual void refreshNearby() = 0;                   // run the station lookup in the background; progress shows in state().message
    virtual RadioState state() = 0;                     // thread-safe snapshot
    virtual unsigned serial() = 0;                      // cheap: state().serial without the copy (polled by the UI tick)
};

}  // namespace ui
