#pragma once
// A tiny JSON writer for the telemetry spool. Strings are escaped (quotes, backslashes, control characters, invalid UTF-8 replaced), numbers are written with
// snprintf so a decimal-comma locale cannot corrupt them, and NaN/inf become null. Not a parser: the receiver side is Python's json module.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace trip {
class Json {
public:
    Json& obj() { sep(); s_ += '{'; first_.push_back(true); return *this; }
    Json& endObj() { s_ += '}'; first_.pop_back(); return *this; }
    Json& arr() { sep(); s_ += '['; first_.push_back(true); return *this; }
    Json& endArr() { s_ += ']'; first_.pop_back(); return *this; }
    Json& key(const char* k) { sep(); str(k); s_ += ':'; after_key_ = true; return *this; }
    Json& val(const std::string& v) { sep(); str(v); return *this; }
    Json& val(const char* v) { return val(std::string(v)); }
    Json& val(bool v) { sep(); s_ += v ? "true" : "false"; return *this; }
    Json& val(int v) { return val((int64_t)v); }
    Json& val(unsigned v) { return val((int64_t)v); }
    Json& val(int64_t v) { sep(); s_ += std::to_string((long long)v); return *this; }
    Json& val(double v, int decimals = 3) {
        sep();
        if (!std::isfinite(v)) { s_ += "null"; return *this; }
        char b[48]; std::snprintf(b, sizeof b, "%.*f", decimals, v); s_ += b; return *this;
    }
    Json& null() { sep(); s_ += "null"; return *this; }
    template <class T> Json& kv(const char* k, T v) { key(k); return val(v); }
    Json& kv(const char* k, double v, int decimals) { key(k); return val(v, decimals); }
    const std::string& str() const { return s_; }
private:
    void sep() { if (after_key_) { after_key_ = false; return; } if (!first_.empty()) { if (!first_.back()) s_ += ','; first_.back() = false; } }
    void str(const std::string& v) {
        s_ += '"';
        for (size_t i = 0; i < v.size();) {
            const unsigned char c = (unsigned char)v[i];
            if (c == '"') { s_ += "\\\""; ++i; } else if (c == '\\') { s_ += "\\\\"; ++i; }
            else if (c == '\n') { s_ += "\\n"; ++i; } else if (c == '\r') { s_ += "\\r"; ++i; } else if (c == '\t') { s_ += "\\t"; ++i; }
            else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); s_ += b; ++i; }
            else if (c < 0x80) { s_ += (char)c; ++i; }
            else {                                                   // keep well-formed UTF-8 sequences, replace anything else
                const int n = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
                bool ok = n > 0 && i + n <= v.size();
                for (int k = 1; ok && k < n; ++k) ok = ((unsigned char)v[i + k] & 0xC0) == 0x80;
                if (ok) { s_.append(v, i, n); i += n; } else { s_ += "\xef\xbf\xbd"; ++i; }
            }
        }
        s_ += '"';
    }
    std::string s_; std::vector<bool> first_; bool after_key_ = false;
};
}  // namespace trip
