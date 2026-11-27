#pragma once
// A tolerant protobuf wire-format walker for sensor payloads without a schema (types 23 and 24 on a Lightning: EV data, units not yet known). It never
// throws, bounds-checks every read, accepts a cut-off tail (the log lines we have are truncated), and descends into length-delimited fields that parse as a
// message so "1.2.1=3175" style paths come out. Header-only so every target that needs it just includes it.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "VehicleSnapshot.h"

namespace vehicle {
namespace detail {

inline bool varint(const uint8_t*& p, const uint8_t* e, uint64_t& out) {
    out = 0;
    for (int shift = 0; shift < 70 && p < e; shift += 7) {
        const uint8_t b = *p++;
        if (shift < 64) out |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

// Walks [p,e). Returns true if the whole range parsed cleanly (nothing cut off, no invalid wire type). `out` may be null for a dry run.
inline bool walk(const uint8_t* p, const uint8_t* e, const std::string& prefix, int depth, std::vector<RawItem>* out) {
    bool clean = true; int fields = 0;
    while (p < e) {
        uint64_t tag;
        if (!varint(p, e, tag)) return false;
        const uint64_t field = tag >> 3; const int wt = (int)(tag & 7);
        if (field == 0 || field > 536870911) return false;
        const std::string path = prefix.empty() ? std::to_string(field) : prefix + "." + std::to_string(field);
        ++fields;
        if (wt == 0) {
            uint64_t v; if (!varint(p, e, v)) return false;
            if (out) { RawItem it; it.path = path; it.kind = 'v'; it.i = (int64_t)v; out->push_back(it); }
        } else if (wt == 5) {
            if (e - p < 4) return false;
            uint32_t bits; std::memcpy(&bits, p, 4); p += 4;
            if (out) { RawItem it; it.path = path; it.kind = 'f'; it.i = bits; float f; std::memcpy(&f, &bits, 4); it.f = f; out->push_back(it); }
        } else if (wt == 1) {
            if (e - p < 8) return false;
            uint64_t bits; std::memcpy(&bits, p, 8); p += 8;
            if (out) { RawItem it; it.path = path; it.kind = 'd'; it.i = (int64_t)bits; double d; std::memcpy(&d, &bits, 8); it.f = d; out->push_back(it); }
        } else if (wt == 2) {
            uint64_t len; if (!varint(p, e, len)) return false;
            const bool cut = len > (uint64_t)(e - p);
            const uint8_t* sub_end = cut ? e : p + len;
            bool nested = false;
            if (depth < 3 && sub_end > p) {
                std::vector<RawItem> tmp;
                const bool ok = walk(p, sub_end, path, depth + 1, out ? &tmp : nullptr);
                if (ok || (cut && out && !tmp.empty())) { nested = true; if (out) out->insert(out->end(), tmp.begin(), tmp.end()); }
            }
            if (!nested && out) { RawItem it; it.path = path; it.kind = 'b'; it.i = (int64_t)(sub_end - p); out->push_back(it); }
            p = sub_end;
            if (cut) { clean = false; break; }
        } else return false;   // wire types 3/4 (groups) and 6/7 do not occur here
    }
    return clean && fields > 0;
}

}  // namespace detail

inline std::vector<RawItem> walkProtobuf(const std::string& bytes) {
    std::vector<RawItem> out;
    const uint8_t* p = (const uint8_t*)bytes.data();
    detail::walk(p, p + bytes.size(), "", 0, &out);
    return out;
}

// the value alone: "3175", "1.293f", "<4 bytes>"
inline std::string valueText(const RawItem& it) {
    char b[64];
    switch (it.kind) {
    case 'f': std::snprintf(b, sizeof b, "%.4gf", it.f); break;
    case 'd': std::snprintf(b, sizeof b, "%.6gd", it.f); break;
    case 'b': std::snprintf(b, sizeof b, "<%lld bytes>", (long long)it.i); break;
    default:  std::snprintf(b, sizeof b, "%lld", (long long)it.i);
    }
    return b;
}

// "1.2.1=3175", "1.6=1.293f", "1.9=<4 bytes>"
inline std::string describe(const RawItem& it) { return it.path + "=" + valueText(it); }

}  // namespace vehicle
