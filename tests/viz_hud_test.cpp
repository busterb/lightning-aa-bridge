// Hud: the badge changes pixels only inside its own box, keeps the chroma neutral, shows text (bright pixels), does nothing when empty, and never writes outside the frame.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>
#include "viz/Hud.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    const int W = 640, H = 360; const size_t n = (size_t)W * H * 3 / 2, pad = 64;
    std::vector<uint8_t> buf(n + 2 * pad, 0xAB), ref;                                   // canary bytes before and after the frame
    uint8_t* f = buf.data() + pad;
    auto reset = [&] { std::fill(f, f + (size_t)W * H, 100); std::fill(f + (size_t)W * H, f + n, 128); };
    reset(); ref.assign(f, f + n);
    viz::Hud hud; CHECK(hud.empty());
    hud.blend(f, W, H, 16, 16); CHECK(std::memcmp(f, ref.data(), n) == 0);               // empty: untouched
    hud.set("Dance  \xC2\xB7  120 BPM  \xC2\xB7  15 fps", 20); CHECK(!hud.empty());
    hud.blend(f, W, H, 16, 16);
    int changed = 0, outside = 0, bright = 0, minx = W, maxx = 0, miny = H, maxy = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) if (f[(size_t)y * W + x] != 100) { ++changed; minx = std::min(minx, x); maxx = std::max(maxx, x); miny = std::min(miny, y); maxy = std::max(maxy, y); if (f[(size_t)y * W + x] > 160) ++bright; }
    std::printf("badge box %d..%d x %d..%d, %d changed pixels, %d bright\n", minx, maxx, miny, maxy, changed, bright);
    CHECK(changed > 500 && bright > 100);                                                // a dark box with light text
    CHECK(minx >= 16 && miny >= 16 && maxy < 16 + 60 && maxx < 16 + 600);                // inside where it was placed
    for (size_t i = (size_t)W * H; i < n; ++i) if (f[i] < 120 || f[i] > 136) ++outside;
    CHECK(outside == 0);                                                                 // grey on grey: chroma stays neutral
    CHECK(std::all_of(buf.begin(), buf.begin() + pad, [](uint8_t b) { return b == 0xAB; }) && std::all_of(buf.begin() + pad + n, buf.end(), [](uint8_t b) { return b == 0xAB; }));
    reset(); hud.blend(f, W, H, W - 10, H - 6);                                          // half off the corner: clipped, no write past the frame
    CHECK(std::all_of(buf.begin(), buf.begin() + pad, [](uint8_t b) { return b == 0xAB; }) && std::all_of(buf.begin() + pad + n, buf.end(), [](uint8_t b) { return b == 0xAB; }));
    reset(); hud.blend(f, W, H, -4, 0); CHECK(std::memcmp(f, ref.data(), n) == 0);        // off the left edge: skipped
    hud.set("", 0); CHECK(hud.empty()); reset(); hud.blend(f, W, H, 16, 16); CHECK(std::memcmp(f, ref.data(), n) == 0);
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails); return fails ? 1 : 0;
}
