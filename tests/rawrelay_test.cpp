// RawRelay's media-channel jobs: a phone song title too long for the cluster is paged (the song field only; artist and art stay byte for byte), a short one is untouched,
// the radio override holds the phone back and brings it back (paged again), and malformed messages pass as they are.
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
#include "../src/RawRelay.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::string pbs(int f, const std::string& v) { std::string o(1, (char)(f << 3 | 2)); size_t n = v.size(); while (n >= 0x80) { o += (char)(n | 0x80); n >>= 7; } o += (char)n; return o + v; }
static std::string song(const std::string& b) {                  // field 1 of a message built with pbs()
    size_t i = 1, n = 0; int sh = 0; while (true) { uint8_t c = b[i++]; n |= (size_t)(c & 0x7f) << sh; sh += 7; if (!(c & 0x80)) break; } return b.substr(i, n);
}
int main() {
    const std::string art(300, '\x89'), artist = "Some Artist";
    auto meta = [&](const std::string& s) { return pbs(1, s) + pbs(2, artist) + pbs(4, art); };
    RawRelay r("Media"); std::mutex m; std::vector<std::string> got;
    r.setTruckSend([&](uint16_t id, const std::string& b) { std::lock_guard<std::mutex> l(m); if (id == 0x8003) got.push_back(b); });
    auto n = [&] { std::lock_guard<std::mutex> l(m); return got.size(); };
    auto at = [&](size_t i) { std::lock_guard<std::mutex> l(m); return got[i]; };
    r.fromPhone(0x8003, meta("A very long title indeed"));                            // paging off by default: untouched
    CHECK(n() == 1 && at(0) == meta("A very long title indeed"));
    r.setPaging(60); got.clear();
    r.fromPhone(0x8003, meta("Crazy (Re-Make)"));                                      // fits: untouched, no timer
    std::this_thread::sleep_for(std::chrono::milliseconds(250)); CHECK(n() == 1 && at(0) == meta("Crazy (Re-Make)"));
    got.clear(); r.fromPhone(0x8003, meta("A very long title indeed"));                // 24 bytes: pages "A very long title" / "indeed"
    CHECK(n() == 1 && song(at(0)) == "A very long title" && at(0) == meta("A very long title"));      // artist and art intact (a 2-byte length for the art)
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    { bool seen2 = false, again = false; for (size_t i = 1; i < n(); ++i) { if (song(at(i)) == "indeed") seen2 = true; if (seen2 && song(at(i)) == "A very long title") again = true; CHECK(at(i) == meta(song(at(i)))); } CHECK(seen2 && again); }   // pages turn over and wrap
    r.setOverride(true); std::this_thread::sleep_for(std::chrono::milliseconds(100)); const size_t held = n();
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); CHECK(n() == held);                                    // the radio override: no phone pages
    r.setOverride(false); CHECK(n() == held + 1 && song(at(held)) == "A very long title");                           // the phone is back, from page one
    got.clear(); r.fromPhone(0x8003, meta("Short")); std::this_thread::sleep_for(std::chrono::milliseconds(300)); CHECK(n() == 1);   // a short title stops the paging
    const std::string bad = std::string("\x0a\xff\xff\xff", 4);                                                         // malformed (length runs off the end): passed untouched
    got.clear(); r.fromPhone(0x8003, bad); CHECK(n() == 1 && at(0) == bad);
    const std::string cjk = pbs(1, std::string("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E")) + pbs(2, artist);   // 27 bytes, no spaces
    got.clear(); r.fromPhone(0x8003, cjk); CHECK(n() == 1 && song(at(0)).size() == 18);                                // 6 whole characters, not 19 bytes
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
