// ClusterText: cuts only between UTF-8 characters, and splits long text into pages of whole words (at most 19 bytes each).
#include <cstdio>
#include <string>
#include <vector>
#include "../src/radio/ClusterText.h"
using namespace radio;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i]; int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > s.size()) return false;
        for (int k = 1; k < n; ++k) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}
int main() {
    CHECK(utf8Cut("hello", 19) == "hello" && utf8Cut("hello world", 5) == "hello" && utf8Cut("", 5).empty());
    const std::string jp = "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E";                   // 3 characters, 3 bytes each
    CHECK(utf8Cut(jp, 9) == jp && utf8Cut(jp, 8) == jp.substr(0, 6) && utf8Cut(jp, 7) == jp.substr(0, 6) && utf8Cut(jp, 6) == jp.substr(0, 6) && utf8Cut(jp, 2).empty());
    for (size_t m = 0; m < 12; ++m) CHECK(validUtf8(utf8Cut(jp + "a\xC3\xA9", m)));   // never a split character
    auto p = clusterPages("THIS STATION WILL CONTINUE AFTER THIS BREAK", 19);
    CHECK(p == (std::vector<std::string>{"THIS STATION WILL", "CONTINUE AFTER THIS", "BREAK"}));
    CHECK(clusterPages("short", 19) == std::vector<std::string>{"short"});
    CHECK(clusterPages("", 19).empty() && clusterPages("   ", 19).empty());
    CHECK(clusterPages("  a   b  ", 19) == std::vector<std::string>{"a b"});
    auto w = clusterPages("Supercalifragilisticexpialidocious ok", 19);                 // one word longer than a page: cut inside it, rest joins the next words
    CHECK(w.size() == 2 && w[0] == "Supercalifragilisti" && w[1] == "cexpialidocious ok");
    std::string cjk; for (int i = 0; i < 12; ++i) cjk += jp;                              // 36 characters, no spaces: pages of 6 characters (18 bytes)
    auto c = clusterPages(cjk, 19); CHECK(c.size() == 6);
    for (const auto& pg : c) CHECK(pg.size() == 18 && validUtf8(pg));
    auto mixed = clusterPages("Radio " + jp + jp + jp + jp + " Live", 19);               // words and characters mixed: still valid, still short
    for (const auto& pg : mixed) CHECK(!pg.empty() && pg.size() <= 19 && validUtf8(pg));
    std::string rebuilt; for (const auto& pg : mixed) rebuilt += pg; CHECK(rebuilt.find(jp + jp + jp + jp) != std::string::npos || mixed.size() > 1);
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
