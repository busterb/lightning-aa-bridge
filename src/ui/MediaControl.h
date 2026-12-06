#pragma once
// The phone's player as the UI sees it: what it is playing (artist, track, album, cover) and the transport keys. UiController only knows this interface (main.cpp
// links it to the media-status RawRelay and the vehicle-to-phone key path), so the pane, the Radio page and the Drive tab are testable with a fake. Like RadioControl.
// The parsers read the AA media-playback messages by hand (MediaPlaybackMetadata 0x8003: song 1, artist 2, album 3, album_art 4; MediaPlaybackStatus 0x8001: state 1).
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace ui {

struct PhoneMedia {
    enum State { Unknown = 0, Stopped = 1, Playing = 2, Paused = 3 };      // MediaPlaybackStatus.State, as sent
    std::string song, artist, album;
    std::shared_ptr<const std::string> art;                                // the cover as sent (PNG or JPEG bytes); null = none. Replaced, never changed, so a pointer compare finds a new cover
    int state = Unknown;
    unsigned serial = 0;                                                   // bumps when anything above changes
};

class MediaControl {
public:
    virtual ~MediaControl() = default;
    virtual PhoneMedia now() = 0;                      // thread-safe snapshot
    virtual unsigned serial() = 0;                     // cheap: now().serial without the copy (polled by the UI tick)
    virtual void key(int keycode) = 0;                 // media key to the phone: 85 play/pause, 87 next, 88 previous, 126 play, 127 pause
};

namespace media {
inline bool varint(const std::string& b, size_t& i, uint64_t& v) { v = 0; for (int sh = 0; i < b.size() && sh < 64; sh += 7) { const uint8_t c = (uint8_t)b[i++]; v |= (uint64_t)(c & 0x7f) << sh; if (!(c & 0x80)) return true; } return false; }
// Walk the top-level fields of a protobuf message: f(field, wire type, varint value, bytes). False when the message is malformed (what was seen before is still reported).
template <class F> bool fields(const std::string& b, F f) {
    size_t i = 0;
    while (i < b.size()) {
        uint64_t tag, v = 0; if (!varint(b, i, tag)) return false;
        std::string s;
        switch (tag & 7) {
            case 0: if (!varint(b, i, v)) return false; break;
            case 1: if (b.size() - i < 8) return false; i += 8; break;
            case 5: if (b.size() - i < 4) return false; i += 4; break;
            case 2: { uint64_t len; if (!varint(b, i, len) || len > b.size() - i) return false; s = b.substr(i, (size_t)len); i += (size_t)len; break; }
            default: return false;
        }
        f((int)(tag >> 3), (int)(tag & 7), v, s);
    }
    return true;
}
// Metadata (0x8003) into `p`: a message replaces the song, artist, album and cover as a whole (a field it leaves out is cleared). Returns true if anything shown changed.
inline bool applyMetadata(PhoneMedia& p, const std::string& body) {
    std::string song, artist, album, art;
    fields(body, [&](int f, int w, uint64_t, const std::string& s) { if (w != 2) return; if (f == 1) song = s; else if (f == 2) artist = s; else if (f == 3) album = s; else if (f == 4) art = s; });
    const bool art_same = p.art ? *p.art == art : art.empty();
    if (song == p.song && artist == p.artist && album == p.album && art_same) return false;
    p.song = song; p.artist = artist; p.album = album; if (!art_same) p.art = art.empty() ? nullptr : std::make_shared<const std::string>(art);
    return true;
}
// Status (0x8001): the playing / paused state only (the position ticks every second and is ignored). True if the state changed.
inline bool applyStatus(PhoneMedia& p, const std::string& body) {
    int st = PhoneMedia::Unknown;
    fields(body, [&](int f, int w, uint64_t v, const std::string&) { if (f == 1 && w == 0) st = (int)v; });
    if (st == p.state) return false;
    p.state = st; return true;
}
}  // namespace media
}  // namespace ui
