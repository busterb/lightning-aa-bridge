// RawRelay: carries one AA channel between the two sessions untouched (id + payload), both directions, once both sides have the channel open.
// Used for the media playback status service (now-playing metadata the vehicle shows on its cluster / media screen). No Start/Stop semantics (that is NavRelay).
// Two things are done to that channel, both to fit the vehicle's cluster (one short song line, cut at 19 bytes): setOverride() lets the bridge's own radio now-playing replace
// the phone's, and setPaging() shows a phone song title that is too long in pieces of whole words, one every few seconds (everything else in the message is untouched).
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <condition_variable>
#include "radio/ClusterText.h"
#include "ui/MediaControl.h"

class RawRelay : public ui::MediaControl {
public:
    using Send = std::function<void(uint16_t id, const std::string& body)>;
    explicit RawRelay(std::string tag) : tag_(std::move(tag)) {}
    ~RawRelay() { { std::lock_guard<std::mutex> l(m_); quit_ = true; } cv_.notify_all(); if (th_.joinable()) th_.join(); }
    // Page a phone song title longer than `max_bytes` every `ms` (0 = off, the default). The pages are whole words (radio::clusterPages), cut between UTF-8 characters.
    void setPaging(int ms, size_t max_bytes = 19) { std::lock_guard<std::mutex> l(m_); page_ms_ = ms; page_max_ = max_bytes; if (ms <= 0) pages_.clear(); }
    void setTruckSend(Send s) {                                                                       // set when the vehicle's channel is open; {} when gone
        std::vector<std::pair<uint16_t, std::string>> replay; Send t;
        { std::lock_guard<std::mutex> l(m_); truck_send_ = std::move(s); t = truck_send_; if (t && override_) for (auto& kv : radio_last_) replay.push_back(kv); }   // a new vehicle session gets what the radio says now
        for (auto& kv : replay) t(kv.first, kv.second);
    }
    // Override: while on, the phone's now-playing status (0x8001) and metadata (0x8003) are kept but not forwarded, and the bridge's own are sent instead (sendOverride).
    // Turning it off sends the phone's latest of each, so the vehicle shows the phone again.
    void setOverride(bool on) {
        std::vector<std::pair<uint16_t, std::string>> replay; Send t;
        { std::lock_guard<std::mutex> l(m_); if (override_ == on) return; override_ = on; if (on) radio_last_.clear(); else { t = truck_send_; if (t) for (auto& kv : phone_last_) replay.push_back(kv); } }
        for (auto& kv : replay) { if (kv.first == 0x8003) forwardMeta(t, kv.second); else t(kv.first, kv.second); }
    }
    void sendOverride(uint16_t id, const std::string& body) {
        Send t; { std::lock_guard<std::mutex> l(m_); if (!override_) return; radio_last_[id] = body; t = truck_send_; }
        if (t) t(id, body);
    }
    void setPhoneSend(Send s) { std::lock_guard<std::mutex> l(m_); phone_send_ = std::move(s); if (!phone_send_) phone_open_ = false; }
    void phoneChannelOpen() { { std::lock_guard<std::mutex> l(m_); phone_open_ = true; } log("phone opened the channel"); }
    void fromPhone(uint16_t id, const std::string& body) {
        Send t; bool fwd; { std::lock_guard<std::mutex> l(m_); if (id == 0x8001 || id == 0x8003) { phone_last_[id] = body; if (id == 0x8003 ? ui::media::applyMetadata(pm_, body) : ui::media::applyStatus(pm_, body)) ++pm_.serial; if (override_) { ++from_phone_; return; } }
          t = truck_send_; fwd = (bool)t; ++from_phone_; if (!fwd) ++dropped_; }
        logMsg("phone->vehicle", id, body, fwd); if (fwd) { if (id == 0x8003) forwardMeta(t, body); else t(id, body); }
    }
    void fromTruck(uint16_t id, const std::string& body) {
        Send p; bool fwd; { std::lock_guard<std::mutex> l(m_); p = phone_send_; fwd = phone_open_ && p; ++from_truck_; }
        logMsg("vehicle->phone", id, body, fwd); if (fwd) p(id, body);
    }
    // ui::MediaControl: what the phone's player says (kept while a station overrides it) and the keys to it. The key path is set by main.cpp (the vehicle-to-phone input).
    ui::PhoneMedia now() override { std::lock_guard<std::mutex> l(m_); return pm_; }
    unsigned serial() override { std::lock_guard<std::mutex> l(m_); return pm_.serial; }
    void key(int keycode) override { Key k; { std::lock_guard<std::mutex> l(m_); k = key_; } if (k) k(keycode); }
    using Key = std::function<void(int)>;
    void setKeySend(Key k) { std::lock_guard<std::mutex> l(m_); key_ = std::move(k); }
    long fromPhoneCount() const { std::lock_guard<std::mutex> l(m_); return from_phone_; }
    long droppedCount() const { std::lock_guard<std::mutex> l(m_); return dropped_; }
private:
    // ---- the phone's metadata (MediaPlaybackMetadata: song = field 1, a string; art etc. in other fields), by hand: only field 1 is read and replaced, the rest is copied byte for byte
    static bool varint(const std::string& b, size_t& i, uint64_t& v) { v = 0; for (int sh = 0; i < b.size() && sh < 64; sh += 7) { const uint8_t c = (uint8_t)b[i++]; v |= (uint64_t)(c & 0x7f) << sh; if (!(c & 0x80)) return true; } return false; }
    static void putVarint(std::string& o, uint64_t v) { while (v >= 0x80) { o += (char)(v | 0x80); v >>= 7; } o += (char)v; }
    // The song of `b` (found = false when there is none or the message is malformed) and, given `repl`, `b` with the song replaced.
    static bool songOf(const std::string& b, std::string& song, const std::string* repl, std::string* out) {
        size_t i = 0; bool found = false; std::string o;
        while (i < b.size()) {
            const size_t start = i; uint64_t tag, len;
            if (!varint(b, i, tag)) return false;
            switch (tag & 7) {
                case 0: { uint64_t v; if (!varint(b, i, v)) return false; break; }
                case 1: if (b.size() - i < 8) return false; i += 8; break;
                case 5: if (b.size() - i < 4) return false; i += 4; break;
                case 2: if (!varint(b, i, len) || len > b.size() - i) return false; i += (size_t)len; break;
                default: return false;
            }
            if (!found && tag == 0x0a) {
                found = true; size_t k = start + 1; varint(b, k, len); song = b.substr(k, i - k);
                if (repl) { o += (char)0x0a; putVarint(o, repl->size()); o += *repl; continue; }
            }
            if (repl) o.append(b, start, i - start);
        }
        if (out) *out = std::move(o);
        return found;
    }
    // Send the phone's metadata: as it is, or - when its song is too long for the cluster - with the first page as the song and the timer turning the pages.
    void forwardMeta(const Send& t, const std::string& body) {
        std::string song; std::vector<std::string> pages; int ms; size_t max;
        { std::lock_guard<std::mutex> l(m_); ms = page_ms_; max = page_max_; }
        if (ms > 0 && songOf(body, song, nullptr, nullptr)) pages = radio::clusterPages(song, max);
        std::string first;
        if (pages.size() > 1) { std::string out; if (!songOf(body, song, &pages[0], &out)) pages.clear(); else first = std::move(out); }
        { std::lock_guard<std::mutex> l(m_); pages_ = pages.size() > 1 ? pages : std::vector<std::string>(); meta_ = body; page_ = 0;
          if (pages_.size() > 1 && !th_.joinable()) th_ = std::thread([this] { pageLoop(); }); }
        cv_.notify_all();
        t(0x8003, pages.size() > 1 ? first : body);
    }
    void pageLoop() {
        std::unique_lock<std::mutex> l(m_);
        while (!quit_) {
            if (pages_.size() < 2 || override_ || !truck_send_) { cv_.wait(l); continue; }
            const auto before = meta_;
            if (cv_.wait_for(l, std::chrono::milliseconds(page_ms_)) != std::cv_status::timeout) continue;     // something changed: look again
            if (quit_ || pages_.size() < 2 || override_ || !truck_send_ || meta_ != before) continue;
            page_ = (page_ + 1) % pages_.size();
            std::string song, out; Send t = truck_send_; const std::string page = pages_[page_], meta = meta_;
            l.unlock(); if (songOf(meta, song, &page, &out)) t(0x8003, out); l.lock();
        }
    }
    static std::string hex(const std::string& b, size_t max) { static const char* d = "0123456789abcdef"; std::string o; for (size_t i = 0; i < b.size() && i < max; ++i) { o += d[(uint8_t)b[i] >> 4]; o += d[(uint8_t)b[i] & 15]; } if (b.size() > max) o += "..."; return o; }
    void log(const std::string& s) { std::cout << "[" << tag_ << "] " << s << std::endl; }
    void logMsg(const char* dir, uint16_t id, const std::string& body, bool fwd) {
        { std::lock_guard<std::mutex> l(m_); if (logged_ >= 2000) return; ++logged_; }
        std::ostringstream o; o << dir << " id=0x" << std::hex << id << std::dec << " len=" << body.size() << (fwd ? "" : " (NOT forwarded)") << " raw=" << hex(body, 120); log(o.str());
    }
    mutable std::mutex m_; std::string tag_; Send truck_send_, phone_send_; int page_ms_ = 0; size_t page_max_ = 19; std::vector<std::string> pages_; size_t page_ = 0; std::string meta_; bool quit_ = false; std::condition_variable cv_; std::thread th_;
    ui::PhoneMedia pm_; Key key_;
    bool phone_open_ = false, override_ = false; std::map<uint16_t, std::string> phone_last_, radio_last_; long from_phone_ = 0, from_truck_ = 0, dropped_ = 0, logged_ = 0;
};
