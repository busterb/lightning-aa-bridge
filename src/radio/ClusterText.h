#pragma once
// Text for the truck's cluster: it shows one short line (about 19 bytes) and, when a string is longer, cuts it where the byte count ends - in the middle of a UTF-8
// character for Asian text, which shows as garbage. Everything sent to it goes through here: cut only between characters, and long text is split into pages at word breaks.
#include <string>
#include <vector>

namespace radio {

// The longest prefix of `s` that is at most `max` bytes and ends between UTF-8 characters.
inline std::string utf8Cut(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;          // s[n] is a continuation byte: it would split a character, so step back to the character's start
    return s.substr(0, n);
}

// `s` as pages of at most `max` bytes: whole words where they fit, spaces dropped at the breaks; a word longer than a page (or text without spaces, like Chinese or Japanese)
// is cut between characters. Never returns an empty page; an empty or all-space `s` gives no pages.
inline std::vector<std::string> clusterPages(const std::string& s, size_t max) {
    std::vector<std::string> pages; std::string cur;
    auto flush = [&] { if (!cur.empty()) { pages.push_back(cur); cur.clear(); } };
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t j = i; while (j < s.size() && s[j] != ' ') ++j;
        std::string word = s.substr(i, j - i); i = j;
        if (word.empty()) break;
        while (word.size() > max) {                                      // too long for any page: cut it between characters
            std::string head = utf8Cut(word, max);
            if (head.empty()) { word.erase(0, 1); continue; }            // max smaller than one character: drop a byte rather than loop (never with a sane max)
            flush(); pages.push_back(head); word.erase(0, head.size());
        }
        if (word.empty()) continue;
        if (!cur.empty() && cur.size() + 1 + word.size() > max) flush();
        cur += cur.empty() ? word : " " + word;
    }
    flush();
    return pages;
}

}  // namespace radio
