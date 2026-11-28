#pragma once
// NetworkManager implementation of ui::WifiConnector for the Pi's own Wi-Fi uplink (the USB dongle; the phone's access point is unmanaged, so it never shows
// up here). Runs `nmcli` (never through a shell, so an SSID or password cannot inject anything) in a background thread; the passwords are kept by
// NetworkManager (root-only files), not by us.
#include <memory>
#include <string>
#include <vector>
#include "../ui/WifiConnector.h"

class NmWifi : public ui::WifiConnector {
public:
    NmWifi();
    ~NmWifi() override;
    void scan() override;
    void connect(const std::string& ssid, const std::string& password) override;
    void forget(const std::string& ssid) override;
    ui::WifiState state() override;

    // Pure helpers (unit-tested without NetworkManager)
    static std::vector<std::string> splitTerse(const std::string& line);                         // nmcli -t: fields split on ':', "\:" and "\\" unescaped
    static std::vector<ui::WifiNet> parseList(const std::string& out);                          // `-t -f IN-USE,SSID,SIGNAL,SECURITY device wifi list`
    static void sortNets(std::vector<ui::WifiNet>& v);                                          // active, saved, then the strongest signal, then name
private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};
