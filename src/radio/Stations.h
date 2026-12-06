#pragma once
// Station lists: plain text, one station per line, "Name | https://stream.example.com/live". '#' starts a comment; a line that is only a URL is named after its host.
// Two files use this format: the one the user edits (config radio_stations) and the one the "Nearby" helper writes (scripts/aa-bridge-stations.py, config
// radio_nearby). Everything read from either is untrusted: URLs go through validStreamUrl, names are cleaned and cut, the count is capped.
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "StreamUrl.h"

namespace radio {

struct Station { std::string name, url; };

constexpr size_t kMaxStations = 500, kMaxNameBytes = 60;

// Control characters and the separator become spaces, runs of spaces collapse, the ends are trimmed, and the result is cut to kMaxNameBytes without splitting a UTF-8 character.
inline std::string cleanName(const std::string& in) {
    std::string o; bool sp = true;
    for (unsigned char c : in) {
        const bool bad = c < 0x20 || c == 0x7f || c == '|' || c == ' ';
        if (bad) { if (!sp) o += ' '; sp = true; } else { o += (char)c; sp = false; }
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    if (o.size() > kMaxNameBytes) { size_t n = kMaxNameBytes; while (n > 0 && ((unsigned char)o[n] & 0xC0) == 0x80) --n; o.resize(n); while (!o.empty() && o.back() == ' ') o.pop_back(); }
    return o;
}

inline std::string hostOf(const std::string& url) {
    const size_t p = url.find("://") + 3; size_t e = url.find_first_of("/:?#", p);
    return url.substr(p, e == std::string::npos ? std::string::npos : e - p);
}

inline std::vector<Station> parseStations(const std::string& text, size_t max = kMaxStations) {
    std::vector<Station> out; std::set<std::string> seen; std::istringstream in(text); std::string line;
    while (out.size() < max && std::getline(in, line)) {
        const size_t a = line.find_first_not_of(" \t\r");
        if (a == std::string::npos || line[a] == '#') continue;
        const size_t bar = line.find('|');
        std::string name = bar == std::string::npos ? "" : cleanName(line.substr(0, bar));
        std::string url = line.substr(bar == std::string::npos ? 0 : bar + 1);
        const size_t u0 = url.find_first_not_of(" \t"), u1 = url.find_last_not_of(" \t\r");
        if (u0 == std::string::npos) continue;
        url = url.substr(u0, u1 - u0 + 1);
        if (!validStreamUrl(url) || !seen.insert(url).second) continue;
        if (name.empty()) name = cleanName(hostOf(url));
        out.push_back({name, url});
    }
    return out;
}

// `a` first, then whatever of `b` is not already there (by URL), capped.
inline std::vector<Station> mergeStations(std::vector<Station> a, const std::vector<Station>& b, size_t max = kMaxStations) {
    std::set<std::string> seen; for (const auto& s : a) seen.insert(s.url);
    for (const auto& s : b) { if (a.size() >= max) break; if (seen.insert(s.url).second) a.push_back(s); }
    if (a.size() > max) a.resize(max);
    return a;
}

inline std::vector<Station> loadStations(const std::string& path) {          // a missing or unreadable file is an empty list
    std::ifstream f(path, std::ios::binary); if (!f) return {};
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (text.size() > (1u << 20)) text.resize(1u << 20);                      // nothing legitimate is a megabyte of stations
    return parseStations(text);
}

inline std::string formatStation(const Station& s) { return s.name + " | " + s.url; }

}  // namespace radio
