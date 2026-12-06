// Canvas::fillRoundRect fast path against the original per-pixel algorithm: random rectangles, radii (incl. 0 and bigger than the box), opaque and translucent colours, over a
// random background, clipped at the canvas edges. Built by CMake as gfx-fill-test.
#include <cmath>
#include <cstdio>
#include <random>
#include "../src/ui/Gfx.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static double sd(double px, double py, const Rect& r, double rad) {   // copy of the original
    double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0, qx = std::fabs(px - cx) - (r.w / 2.0 - rad), qy = std::fabs(py - cy) - (r.h / 2.0 - rad);
    double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - rad;
}
static void ref(Canvas& cv, const Rect& r, double rad, Color c) {       // the original fillRoundRect, through the public blendPixel
    rad = std::min(rad, std::min(r.w, r.h) / 2.0);
    for (int y = std::max(0, r.y - 1); y < std::min(cv.h(), r.y + r.h + 1); ++y)
        for (int x = std::max(0, r.x - 1); x < std::min(cv.w(), r.x + r.w + 1); ++x) cv.blendPixel(x, y, c, 0.5 - sd(x + 0.5, y + 0.5, r, rad));
}
static void refStroke(Canvas& cv, const Rect& r, double rad, double t, Color c) {   // the original strokeRoundRect
    rad = std::min(rad, std::min(r.w, r.h) / 2.0);
    for (int y = std::max(0, r.y - 2); y < std::min(cv.h(), r.y + r.h + 2); ++y)
        for (int x = std::max(0, r.x - 2); x < std::min(cv.w(), r.x + r.w + 2); ++x) {
            double d = std::fabs(sd(x + 0.5, y + 0.5, r, rad) + t / 2.0) - t / 2.0; cv.blendPixel(x, y, c, 0.5 - d);
        }
}
int main() {
    std::mt19937 g(12345);
    auto R = [&](int a, int b) { return (int)(g() % (unsigned)(b - a + 1)) + a; };
    long diffs = 0; int cases = 0;
    for (int i = 0; i < 400; ++i) {
        const int W = R(20, 120), H = R(20, 120);
        Canvas a(W, H), b(W, H);
        for (size_t k = 0; k < (size_t)W * H * 4; ++k) { uint8_t v = (uint8_t)g(); a.data()[k] = v; b.data()[k] = v; }
        for (int n = 0; n < 4; ++n) {
            Rect r{R(-20, W), R(-20, H), R(0, W + 20), R(0, H + 20)};
            const double rad = (g() % 4 == 0) ? 0.0 : (double)R(0, 60) / (g() % 3 == 0 ? 2.0 : 1.0);
            Color c{(uint8_t)g(), (uint8_t)g(), (uint8_t)g(), (g() % 2) ? (uint8_t)255 : (uint8_t)R(1, 254)};
            a.fillRoundRect(r, rad, c); ref(b, r, rad, c); ++cases;
        }
        for (size_t k = 0; k < (size_t)W * H * 4; ++k) if (a.data()[k] != b.data()[k]) ++diffs;
    }
    std::printf("%d fills compared, %ld differing bytes\n", cases, diffs);
    CHECK(diffs == 0);
    long sdiffs = 0; int scases = 0;
    for (int i = 0; i < 400; ++i) {
        const int W = R(20, 140), H = R(20, 140);
        Canvas a(W, H), b(W, H);
        for (size_t k = 0; k < (size_t)W * H * 4; ++k) { uint8_t v = (uint8_t)g(); a.data()[k] = v; b.data()[k] = v; }
        for (int n = 0; n < 4; ++n) {
            Rect r{R(-20, W), R(-20, H), R(0, W + 20), R(0, H + 20)};
            const double rad = (g() % 4 == 0) ? 0.0 : (double)R(0, 60) / (g() % 3 == 0 ? 2.0 : 1.0), t = (double)R(1, 12) / (g() % 2 ? 1.0 : 3.0);
            Color c{(uint8_t)g(), (uint8_t)g(), (uint8_t)g(), (g() % 2) ? (uint8_t)255 : (uint8_t)R(1, 254)};
            a.strokeRoundRect(r, rad, t, c); refStroke(b, r, rad, t, c); ++scases;
        }
        for (size_t k = 0; k < (size_t)W * H * 4; ++k) if (a.data()[k] != b.data()[k]) ++sdiffs;
    }
    std::printf("%d strokes compared, %ld differing bytes\n", scases, sdiffs);
    CHECK(sdiffs == 0);
    {   // text: Regular is narrower than Bold, joiners / variation selectors take no room, an unusable fallback list changes nothing, and a missing glyph still has a width
        Canvas c(400, 100); const std::string t = "Pack temperature";
        CHECK(c.textWidth(t, 24, Font::Regular) > 0 && c.textWidth(t, 24, Font::Regular) < c.textWidth(t, 24, Font::Bold));
        CHECK(c.textWidth(t, 24) == c.textWidth(t, 24, Font::Bold));                                   // Bold stays the default
        CHECK(c.textWidth("A\xEF\xB8\x8F", 24) == c.textWidth("A", 24) && c.textWidth("A\xE2\x80\x8D", 24) == c.textWidth("A", 24));
        setFallbackFonts({"/nonexistent/font.ttf", "/dev/null"});
        const int jp = c.textWidth("\xE6\x97\xA5", 24); CHECK(jp > 0);                                // no CJK anywhere: DejaVu's box, but it still takes room
        c.text(10, 50, "Ab\xE6\x97\xA5", 24, Color{255, 255, 255, 255}, Font::Regular); CHECK(c.contentBounds().w > 0);
    }
    std::printf(fails ? "GFX FILL TEST FAILED (%d)\n" : "GFX FILL TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
