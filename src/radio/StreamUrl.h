#pragma once
// What a station URL may be, in one place: the player, the prefs file and the station lists all go through this. A station list is a text file a user edits (and
// a directory service fills in), so it must not be able to name file://, device paths or a URL that breaks the one-line list format.
#include <string>

namespace radio {

// The one non-network station: Uniqlock's own music, played from the files in the config's uniqlock_dir. A fixed token, never a path: a station list cannot name a file.
inline constexpr const char* kUniqlockUrl = "uniqlock://clock";

// http:// or https:// with a host; no spaces, control characters or '|' (the list format's separator); at most 2048 bytes.
inline bool validStreamUrl(const std::string& u) {
    if (u == kUniqlockUrl) return true;
    const size_t p = u.rfind("http://", 0) == 0 ? 7 : u.rfind("https://", 0) == 0 ? 8 : 0;
    if (p == 0 || u.size() <= p || u.size() > 2048) return false;
    for (unsigned char c : u) if (c <= 0x20 || c == 0x7f || c == '|') return false;
    return u[p] != '/' && u[p] != '?' && u[p] != '#';                       // a host must follow the scheme
}

}  // namespace radio
