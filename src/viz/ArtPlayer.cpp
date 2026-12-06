#include "viz/ArtPlayer.h"
#include "ui/Image.h"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <dirent.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>

namespace viz {

static bool isPicture(const std::string& n) {
    const size_t dot = n.rfind('.'); if (dot == std::string::npos || n[0] == '.') return false;
    std::string e = n.substr(dot + 1); for (char& c : e) c = (char)std::tolower((unsigned char)c);
    return e == "jpg" || e == "jpeg" || e == "png";
}

std::vector<std::string> ArtPlayer::listImages(const std::string& dir) {
    std::vector<std::string> v;
    if (DIR* d = opendir(dir.c_str())) { while (const dirent* e = readdir(d)) if (isPicture(e->d_name)) v.push_back(dir + "/" + e->d_name); closedir(d); }
    std::sort(v.begin(), v.end()); return v;
}

std::string ArtPlayer::captionOf(const std::string& path) {
    std::string n = path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1);
    if (const size_t dot = n.rfind('.'); dot != std::string::npos) n.resize(dot);
    size_t i = 0; while (i < n.size() && std::isdigit((unsigned char)n[i])) ++i;
    if (i > 0 && i < n.size() && (n[i] == '-' || n[i] == ' ' || n[i] == '_')) { ++i; while (i < n.size() && n[i] == ' ') ++i; n.erase(0, i); }   // "12-Name", "1 Name"
    return n;
}

ArtPlayer::ArtPlayer(std::string dir, int w, int h, Frame cb, double hold_s, double fade_s)
    : dir_(std::move(dir)), w_(w & ~1), h_(h & ~1), cb_(std::move(cb)), hold_s_(hold_s), fade_s_(fade_s), files_(listImages(dir_)) {}

void ArtPlayer::start() { if (run_.exchange(true)) return; if (files_.empty()) { run_ = false; return; } th_ = std::thread([this] { run(); }); }
void ArtPlayer::stop() { run_ = false; if (th_.joinable()) th_.join(); }

std::vector<uint8_t> ArtPlayer::render(const std::string& path) const {
    std::ifstream f(path, std::ios::binary); std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const ui::Bitmap src = ui::decodeImage(data.data(), data.size()); if (src.w <= 0) return {};
    const ui::Bitmap fit = ui::scaleFit(src, w_, h_); if (fit.w <= 0) return {};
    const int ox = (w_ - fit.w) / 2 & ~1, oy = (h_ - fit.h) / 2 & ~1;          // even offsets keep the chroma samples aligned
    std::vector<uint8_t> out((size_t)w_ * h_ * 3 / 2, 128); std::fill(out.begin(), out.begin() + (size_t)w_ * h_, 16);       // black bars, limited range
    uint8_t* Y = out.data(); uint8_t* U = Y + (size_t)w_ * h_; uint8_t* V = U + (size_t)w_ * h_ / 4;
    auto px = [&](int x, int y) { return &fit.rgba[((size_t)y * fit.w + x) * 4]; };
    for (int y = 0; y < fit.h; ++y) for (int x = 0; x < fit.w; ++x) {
        const uint8_t* p = px(x, y); Y[(size_t)(oy + y) * w_ + ox + x] = (uint8_t)(16 + ((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8));
    }
    for (int y = 0; y + 1 < fit.h; y += 2) for (int x = 0; x + 1 < fit.w; x += 2) {
        int r = 0, g = 0, b = 0; for (int k = 0; k < 4; ++k) { const uint8_t* p = px(x + (k & 1), y + (k >> 1)); r += p[0]; g += p[1]; b += p[2]; }
        r /= 4; g /= 4; b /= 4; const size_t i = (size_t)((oy + y) / 2) * (w_ / 2) + (ox + x) / 2;
        U[i] = (uint8_t)(128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8)); V[i] = (uint8_t)(128 + ((112 * r - 94 * g - 18 * b + 128) >> 8));
    }
    return out;
}

void ArtPlayer::run() {
    using clk = std::chrono::steady_clock;
    std::vector<size_t> order; std::mt19937 rng(std::random_device{}());
    auto next_file = [&]() -> const std::string& { if (order.empty()) { for (size_t i = 0; i < files_.size(); ++i) order.push_back(i); std::shuffle(order.begin(), order.end(), rng); } const size_t i = order.back(); order.pop_back(); return files_[i]; };
    auto nap = [&](double s) { const auto end = clk::now() + std::chrono::duration<double>(s); while (run_ && clk::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(20)); };
    auto show = [&](const std::vector<uint8_t>& f) { if (run_) { cb_(f.data()); ++shown_; } };
    std::vector<uint8_t> cur; int bad = 0;
    while (run_) {
        const std::string path = next_file(); std::vector<uint8_t> nxt = render(path);
        if (nxt.empty()) { std::cout << "[Gallery] cannot show " << path << std::endl; if (++bad >= (int)files_.size()) { bad = 0; nap(1.0); } continue; }
        bad = 0;
        {   std::lock_guard<std::mutex> l(m_); caption_ = captionOf(path); }
        if (!cur.empty()) {                                                      // cross-fade the old picture into the new one (about 15 frames a second)
            const int steps = std::max(1, (int)(fade_s_ * 15)); std::vector<uint8_t> mix(cur.size());
            for (int s = 1; s < steps && run_; ++s) {
                const int a = 256 * s / steps; for (size_t i = 0; i < mix.size(); ++i) mix[i] = (uint8_t)((cur[i] * (256 - a) + nxt[i] * a) >> 8);
                show(mix); nap(1.0 / 15);
            }
        }
        cur = std::move(nxt); show(cur);
        const auto end = clk::now() + std::chrono::duration<double>(hold_s_);
        while (run_ && clk::now() < end) { nap(0.5); if (run_ && clk::now() < end) show(cur); }      // re-sent twice a second so the caption badge (blended by the receiver) follows
    }
}

}  // namespace viz
