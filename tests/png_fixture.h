// Writes a plain-colour PNG (uncompressed deflate blocks), for tests that need a picture file without an encoder library.
#pragma once
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

inline bool writePng(const std::string& path, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    auto be32 = [](std::vector<uint8_t>& v, uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s)); };
    auto crc = [](const uint8_t* p, size_t n) { uint32_t c = 0xFFFFFFFFu; for (size_t i = 0; i < n; ++i) { c ^= p[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; };
    std::vector<uint8_t> raw; for (int y = 0; y < h; ++y) { raw.push_back(0); for (int x = 0; x < w; ++x) { raw.push_back(r); raw.push_back(g); raw.push_back(b); } }
    std::vector<uint8_t> z = {0x78, 0x01}; uint32_t a = 1, bb = 0;
    for (uint8_t c : raw) { a = (a + c) % 65521; bb = (bb + a) % 65521; }
    for (size_t off = 0; off < raw.size(); off += 65535) {                          // stored blocks of up to 65535 bytes
        const size_t n = std::min<size_t>(65535, raw.size() - off); z.push_back(off + n >= raw.size() ? 1 : 0);
        z.push_back(n & 255); z.push_back(n >> 8); z.push_back(~n & 255); z.push_back((~n >> 8) & 255); z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
    }
    be32(z, (bb << 16) | a);
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    auto chunk = [&](const char* type, const std::vector<uint8_t>& d) {
        be32(png, (uint32_t)d.size()); std::vector<uint8_t> td(type, type + 4); td.insert(td.end(), d.begin(), d.end());
        png.insert(png.end(), td.begin(), td.end()); be32(png, crc(td.data(), td.size())); };
    std::vector<uint8_t> ihdr; be32(ihdr, w); be32(ihdr, h); ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", ihdr); chunk("IDAT", z); chunk("IEND", {});
    std::ofstream f(path, std::ios::binary); f.write((const char*)png.data(), (std::streamsize)png.size()); return (bool)f;
}
