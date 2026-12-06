#pragma once
// What the on-screen "Wi-Fi" page needs from the network: scan, list, connect (with a password typed on the screen), forget. UiController only knows this
// interface (the NetworkManager implementation, NmWifi, is linked into aa-bridge only), so the page is testable with a fake. This is the Pi's own uplink
// (the USB dongle), never the phone's access point.
#include <string>
#include <vector>

namespace ui {

struct WifiNet {
    std::string ssid;
    int signal = 0;             // 0..100
    bool secured = false;       // needs a password (WPA/WEP)
    bool saved = false;         // NetworkManager already has a profile for it: connecting needs no password
    bool active = false;        // the dongle is connected to it right now
};

struct WifiState {
    enum Phase { Idle, Scanning, Connecting, Done, Failed } phase = Idle;
    std::string message;                 // one line for the page footer ("Connecting to uno..." / why it failed)
    std::vector<WifiNet> nets;           // seen by the last scan: the active one first, then saved, then the strongest
    std::string current;                 // ssid the dongle is connected to ("" = none)
    unsigned serial = 0;                 // bumps whenever anything above changes (the UI redraws only then)
};

class WifiConnector {
public:
    virtual ~WifiConnector() = default;
    virtual void scan() = 0;                                                       // rescan in the background; no-op while connecting
    virtual void connect(const std::string& ssid, const std::string& password) = 0;   // empty password = open network or an already saved one
    virtual void forget(const std::string& ssid) = 0;                              // delete the saved profile(s) of that network
    virtual WifiState state() = 0;                                                 // thread-safe snapshot
};

}  // namespace ui
