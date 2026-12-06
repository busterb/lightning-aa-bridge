#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "third_party/stb_image.h"
#include "Image.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>
#include <tuple>

namespace ui {

Bitmap decodeImage(const unsigned char* data, size_t n) {
    Bitmap bm; int w = 0, h = 0, ch = 0;
    if (!data || n == 0 || n > (size_t)INT32_MAX || !stbi_info_from_memory(data, (int)n, &w, &h, &ch) || w <= 0 || h <= 0 || w > 4096 || h > 4096) return bm;   // files are untrusted: cap size before decoding
    unsigned char* px = stbi_load_from_memory(data, (int)n, &w, &h, &ch, 4);
    if (px) { bm.w = w; bm.h = h; bm.rgba.assign(px, px + (size_t)w * h * 4); stbi_image_free(px); }
    return bm;
}

Bitmap scaleFit(const Bitmap& src, int maxw, int maxh) {
    Bitmap out;
    if (src.w <= 0 || src.h <= 0 || maxw <= 0 || maxh <= 0) return out;
    const double s = std::min((double)maxw / src.w, (double)maxh / src.h);
    out.w = std::max(1, (int)std::lround(src.w * s)); out.h = std::max(1, (int)std::lround(src.h * s));
    out.rgba.assign((size_t)out.w * out.h * 4, 0);
    // shortcut: box average only (no bilinear), so enlarging looks blocky; art is meant to be at least as big as where it is drawn.
    for (int y = 0; y < out.h; ++y) for (int x = 0; x < out.w; ++x) {
        const int x0 = (int)((int64_t)x * src.w / out.w), x1 = std::max(x0 + 1, (int)(((int64_t)(x + 1) * src.w + out.w - 1) / out.w));
        const int y0 = (int)((int64_t)y * src.h / out.h), y1 = std::max(y0 + 1, (int)(((int64_t)(y + 1) * src.h + out.h - 1) / out.h));
        double acc[3] = {0, 0, 0}, asum = 0; int cnt = 0;
        for (int yy = y0; yy < y1 && yy < src.h; ++yy) for (int xx = x0; xx < x1 && xx < src.w; ++xx) {
            const uint8_t* p = &src.rgba[((size_t)yy * src.w + xx) * 4];
            for (int k = 0; k < 3; ++k) acc[k] += p[k] * (double)p[3];
            asum += p[3]; ++cnt;
        }
        uint8_t* o = &out.rgba[((size_t)y * out.w + x) * 4];
        if (asum > 0) for (int k = 0; k < 3; ++k) o[k] = (uint8_t)std::lround(acc[k] / asum);
        o[3] = (uint8_t)std::lround(asum / std::max(1, cnt));
    }
    return out;
}

std::string stationArtName(const std::string& station) {
    std::string slug; bool dash = false;
    for (unsigned char c : station) {
        if (std::isalnum(c) && c < 0x80) { if (dash && !slug.empty()) slug += '-'; slug += (char)std::tolower(c); dash = false; } else dash = true;
    }
    return slug.empty() ? std::string() : "station-" + slug;
}

static std::mutex g_mu;
static std::string g_dir;

void setArtDir(const std::string& dir) { std::lock_guard<std::mutex> l(g_mu); g_dir = dir; }

static Bitmap loadFile(const std::string& dir, const std::string& name) {
    for (const char* ext : {".png", ".jpg"}) {
        std::ifstream f(dir + "/" + name + ext, std::ios::binary);
        if (!f) continue;
        std::string d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (d.size() > (4u << 20)) continue;
        Bitmap b = decodeImage((const unsigned char*)d.data(), d.size());
        if (b.w > 0) return b;
    }
    return {};
}

const Bitmap* art(const std::string& name, int maxw, int maxh) {
    if (name.empty() || name.find('/') != std::string::npos || maxw <= 0 || maxh <= 0) return nullptr;
    struct Entry { std::tuple<std::string, int, int> key; Bitmap bm; };
    static std::deque<Entry> cache;                                   // misses are cached too (empty Bitmap): no disk access per frame
    std::lock_guard<std::mutex> l(g_mu);
    if (g_dir.empty()) return nullptr;
    const auto key = std::make_tuple(name, maxw, maxh);
    for (auto& e : cache) if (e.key == key) return e.bm.w > 0 ? &e.bm : nullptr;
    cache.push_back({key, scaleFit(loadFile(g_dir, name), maxw, maxh)});
    while (cache.size() > 48) cache.pop_front();
    return cache.back().bm.w > 0 ? &cache.back().bm : nullptr;
}

}  // namespace ui
