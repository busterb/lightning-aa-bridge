#include "NmWifi.h"
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#define LOG(x) do { std::cout << "[Wifi] " << x << std::endl; } while (0)   // never the password

using ui::WifiNet;
using ui::WifiState;

std::vector<std::string> NmWifi::splitTerse(const std::string& line) {
    std::vector<std::string> f(1);
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) f.back() += line[++i];
        else if (line[i] == ':') f.emplace_back();
        else f.back() += line[i];
    }
    return f;
}

std::vector<WifiNet> NmWifi::parseList(const std::string& out) {
    std::vector<WifiNet> v;
    std::istringstream in(out); std::string line;
    while (std::getline(in, line)) {
        const auto f = splitTerse(line);
        if (f.size() < 4 || f[1].empty()) continue;                          // a hidden network has no name to show
        WifiNet n; n.active = f[0] == "*"; n.ssid = f[1]; n.signal = std::clamp(std::atoi(f[2].c_str()), 0, 100);
        n.secured = !f[3].empty() && f[3] != "--";
        auto dup = std::find_if(v.begin(), v.end(), [&](const WifiNet& o) { return o.ssid == n.ssid; });   // one row per network: several access points share a name
        if (dup == v.end()) v.push_back(n);
        else { dup->signal = std::max(dup->signal, n.signal); dup->active = dup->active || n.active; }
    }
    return v;
}

void NmWifi::sortNets(std::vector<WifiNet>& v) {
    std::stable_sort(v.begin(), v.end(), [](const WifiNet& a, const WifiNet& b) {
        if (a.active != b.active) return a.active;
        if (a.saved != b.saved) return a.saved;
        if (a.signal != b.signal) return a.signal > b.signal;
        return a.ssid < b.ssid;
    });
}

namespace {
// Run argv (no shell) and collect stdout; stderr is merged so an error line can be judged. Returns the exit code, -1 on a failed start, -2 on timeout (the child is killed).
int run(const std::vector<std::string>& argv, int timeout_s, std::string& out) {
    out.clear();
    int p[2]; if (pipe(p) != 0) return -1;
    const pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return -1; }
    if (pid == 0) {
        dup2(p[1], 1); dup2(p[1], 2); close(p[0]); close(p[1]);
        std::vector<char*> a; for (const auto& s : argv) a.push_back(const_cast<char*>(s.c_str())); a.push_back(nullptr);
        setenv("LC_ALL", "C", 1);
        execvp(a[0], a.data()); _exit(127);
    }
    close(p[1]);
    const auto t0 = std::chrono::steady_clock::now(); bool timed_out = false;
    for (;;) {
        const auto left = timeout_s * 1000 - (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        if (left <= 0) { timed_out = true; break; }
        pollfd pf{p[0], POLLIN, 0};
        const int r = poll(&pf, 1, left);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) continue;
        char buf[4096]; const ssize_t n = read(p[0], buf, sizeof buf);
        if (n <= 0) break;                                                   // EOF: the child closed its end
        if (out.size() < (1u << 20)) out.append(buf, (size_t)n);
    }
    close(p[0]);
    if (timed_out) kill(pid, SIGKILL);
    int st = 0; waitpid(pid, &st, 0);
    if (timed_out) return -2;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
}  // namespace

class NmWifi::Impl {
public:
    ~Impl() { std::lock_guard<std::mutex> l(th_m_); if (th_.joinable()) th_.join(); }

    void scan() {
        { std::lock_guard<std::mutex> l(m_); if (st_.phase == WifiState::Connecting) return; set(WifiState::Scanning, "Searching for networks..."); }
        spawn([this] { scanProc(); });
    }
    void connect(const std::string& ssid, const std::string& pw) {
        if (ssid.empty()) return;
        { std::lock_guard<std::mutex> l(m_); set(WifiState::Connecting, "Connecting to " + ssid + "..."); }
        spawn([this, ssid, pw] { connectProc(ssid, pw); });
    }
    void forget(const std::string& ssid) {
        if (ssid.empty()) return;
        spawn([this, ssid] { forgetProc(ssid); });
    }
    WifiState state() { std::lock_guard<std::mutex> l(m_); return st_; }

private:
    std::mutex m_, th_m_; WifiState st_; std::thread th_;

    void set(WifiState::Phase ph, const std::string& msg) { st_.phase = ph; st_.message = msg; ++st_.serial; }   // m_ held
    // One worker at a time: a new job waits for the previous one inside its own thread, so a tap never blocks the touch handler.
    template <class F> void spawn(F f) {
        std::lock_guard<std::mutex> l(th_m_);
        std::thread prev = std::move(th_);
        th_ = std::thread([prev = std::move(prev), f]() mutable { if (prev.joinable()) prev.join(); f(); });
    }

    // The Wi-Fi device NetworkManager manages (the AP interface is unmanaged, so this is the dongle). "" = none.
    std::string iface() {
        std::string o; if (run({"nmcli", "-t", "-f", "DEVICE,TYPE,STATE", "device", "status"}, 10, o) != 0) return "";
        std::istringstream in(o); std::string line;
        while (std::getline(in, line)) { const auto f = splitTerse(line); if (f.size() >= 3 && f[1] == "wifi" && f[2].rfind("unmanaged", 0) != 0 && f[2] != "unavailable") return f[0]; }
        return "";
    }

    // ssid -> profile names (a profile is not always named after its network)
    std::vector<std::pair<std::string, std::string>> profiles() {
        std::vector<std::pair<std::string, std::string>> v; std::string o;
        if (run({"nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"}, 10, o) != 0) return v;
        std::istringstream in(o); std::string line;
        while (std::getline(in, line)) {
            const auto f = splitTerse(line);
            if (f.size() < 2 || f[1] != "802-11-wireless") continue;
            std::string s; if (run({"nmcli", "-g", "802-11-wireless.ssid", "connection", "show", "id", f[0]}, 10, s) != 0) continue;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            auto u = splitTerse(s); v.push_back({u.empty() ? s : u[0], f[0]});
        }
        return v;
    }

    // Rescan (when asked) and publish the list. m_ is taken only to publish.
    void listProc(bool rescan, const std::string& msg_ok) {
        const std::string dev = iface();
        if (dev.empty()) { std::lock_guard<std::mutex> l(m_); st_.nets.clear(); st_.current.clear(); set(WifiState::Failed, "No Wi-Fi adapter found"); return; }
        std::string o;
        const int rc = run({"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "ifname", dev, "--rescan", rescan ? "yes" : "no"}, 20, o);
        if (rc != 0) { LOG("list failed (" << rc << ")"); std::lock_guard<std::mutex> l(m_); set(WifiState::Failed, "Could not scan for networks"); return; }
        auto nets = parseList(o);
        std::set<std::string> have; for (const auto& p : profiles()) have.insert(p.first);
        std::string cur;
        for (auto& n : nets) { n.saved = have.count(n.ssid) > 0; if (n.active) cur = n.ssid; }
        sortNets(nets);
        if (nets.size() > 12) nets.resize(12);
        std::lock_guard<std::mutex> l(m_);
        st_.nets = std::move(nets); st_.current = cur;
        set(WifiState::Idle, msg_ok.empty() ? (st_.nets.empty() ? "No networks found. Tap Scan to search again." : cur.empty() ? "Tap Connect next to a network" : "Connected to " + cur) : msg_ok);
    }

    void scanProc() { listProc(true, ""); }

    void forgetProc(const std::string& ssid) {
        bool any = false;
        for (const auto& p : profiles()) if (p.first == ssid) {
            std::string o; const int rc = run({"nmcli", "connection", "delete", "id", p.second}, 15, o); any = any || rc == 0;
            LOG("forget profile for " << ssid << (rc == 0 ? " ok" : " failed"));
        }
        listProc(false, any ? "Forgot " + ssid : "");
    }

    void connectProc(const std::string& ssid, const std::string& pw) {
        const std::string dev = iface();
        if (dev.empty()) { std::lock_guard<std::mutex> l(m_); set(WifiState::Failed, "No Wi-Fi adapter found"); return; }
        bool known = false; for (const auto& p : profiles()) if (p.first == ssid) known = true;
        // shortcut: the password is on nmcli's command line for a few seconds (visible to other local users in ps); this Pi has no other users. Upgrade: `nmcli --ask` on a pty.
        std::vector<std::string> a = {"nmcli", "-w", "40", "device", "wifi", "connect", ssid};
        if (!pw.empty()) { a.push_back("password"); a.push_back(pw); }
        a.push_back("ifname"); a.push_back(dev);
        LOG("connecting to " << ssid << (known ? " (saved)" : pw.empty() ? " (open)" : " (with a password)"));
        std::string o; const int rc = run(a, 50, o);
        if (rc == 0) { LOG("connected to " << ssid); listProc(false, "Connected to " + ssid); return; }
        LOG("connect failed (" << rc << "): " << (o.size() > 200 ? o.substr(0, 200) : o));
        if (!known) { std::string d; run({"nmcli", "connection", "delete", "id", ssid}, 15, d); }   // a failed attempt must not leave a profile with the wrong password behind
        const bool secrets = o.find("Secrets were required") != std::string::npos || o.find("802-1x") != std::string::npos || o.find("password") != std::string::npos;
        listProc(false, "");
        std::lock_guard<std::mutex> l(m_);
        set(WifiState::Failed, rc == -2 ? "Timed out connecting to " + ssid : secrets ? "Wrong password for " + ssid + "?" : "Could not connect to " + ssid);
    }
};

NmWifi::NmWifi() : impl_(std::make_unique<Impl>()) {}
NmWifi::~NmWifi() = default;
void NmWifi::scan() { impl_->scan(); }
void NmWifi::connect(const std::string& ssid, const std::string& password) { impl_->connect(ssid, password); }
void NmWifi::forget(const std::string& ssid) { impl_->forget(ssid); }
WifiState NmWifi::state() { return impl_->state(); }
