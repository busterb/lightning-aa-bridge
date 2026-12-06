// AvRelay: audio + control-channel hub between the two AA sessions (phone <-> vehicle).
//   audio  : phone -> vehicle PCM for MEDIA and GUIDANCE (start/stop/data), vehicle microphone -> phone (open request / PCM)
//   control: raw control-channel messages that are not ours to answer: phone->vehicle {18 AudioFocusRequest, 23 BatteryStatus, 24 CallAvailability},
//            vehicle->phone {17 VoiceSessionNotification, 19 AudioFocusNotification}
// Nothing here parses audio: PCM is carried as it arrives (both sides are configured to the same format; the vehicle's own advertised format decides it).
// Senders are always called OUTSIDE the lock. Counters are logged by the owner.
//
// STATE RECONCILIATION: the relay keeps two pictures: what the PHONE wants (wish_*) and what the VEHICLE has been told (veh_*).
// Only differences are sent to the vehicle. Why: every Sync 4 grey screen in the logs (8 of 8) followed the same second: the phone's Wi-Fi link
// to the Pi stalled, the phone dropped its AA session and reconnected, and the Pi relayed the raw teardown + re-setup into Sync's live session:
// audio STOP, microphone CLOSE, focus RELEASE, focus GAIN 50 ms later. A real phone never does that, and Sync's AA stack hangs on it (USB stays
// configured, Sync never pings again, only a Sync reboot recovers). So now:
//   - phoneGone(): the vehicle keeps its audio streams, microphone and focus; a reconcile runs after grace_ms (default 45 s). A phone that returns
//     in time and asks for what the vehicle already has gets nothing sent to the vehicle at all.
//   - START/STOP/mic that would repeat the vehicle's current state are suppressed.
//   - focus RELEASE is held focus_hold_ms (default 1.5 s): a GAIN inside the window cancels both (net state unchanged). Focus requests to the
//     vehicle are never sent closer than focus_gap_ms apart (default 1 s).
//   - reconcile sends the remaining differences one message at a time, step_ms (default 500) apart.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cmath>
#include "ui/AudioLevels.h"
#include "ui/Bpm.h"

class AvRelay {
public:
    enum Stream { MEDIA = 0, GUIDANCE = 1, kStreams = 2 };
    using Raw = std::function<void(uint16_t id, const std::string& body)>;
    using Start = std::function<void(int stream, int session)>;
    using Stop = std::function<void(int stream)>;
    using Data = std::function<void(int stream, uint64_t ts_us, const uint8_t* pcm, size_t n)>;
    using MicOpen = std::function<void(bool open)>;
    using MicData = std::function<void(uint64_t ts_us, const uint8_t* pcm, size_t n)>;
    using FocusCb = std::function<void(int state)>;
    using MediaCb = std::function<void()>;
    static constexpr int kRadioSession = 0x52444f01;   // the session id the radio's MEDIA stream is opened with

    static bool phoneToTruckControl(uint16_t id) { return id == 18 || id == 23 || id == 24; }
    static bool truckToPhoneControl(uint16_t id) { return id == 17 || id == 19; }

    AvRelay() { worker_ = std::thread([this] { workerLoop(); }); }
    ~AvRelay() { { std::lock_guard<std::mutex> l(m_); quit_ = true; } cv_.notify_all(); if (worker_.joinable()) worker_.join(); }
    AvRelay(const AvRelay&) = delete; AvRelay& operator=(const AvRelay&) = delete;

    // timing knobs (ms); tests shorten them
    void setTiming(int grace_ms, int focus_hold_ms, int focus_gap_ms, int step_ms) { std::lock_guard<std::mutex> l(m_); grace_ms_ = grace_ms; focus_hold_ms_ = focus_hold_ms; focus_gap_ms_ = focus_gap_ms; step_ms_ = step_ms; }

    // ---- vehicle side registrations (set when the vehicle session is up, {} when it is gone)
    // A new vehicle session (e.g. after a USB re-attach) is told what the phone wants right now: active audio streams, an open microphone and the
    // phone's audio focus request (observed: without the focus replay Sync acked every chunk of a whole drive and played none).
    void setTruck(Start s, Stop e, Data d, MicOpen m, Raw ctl) {
        bool act[kStreams]; int sess[kStreams]; bool mic; Start fs; MicOpen fm; Raw fc; std::string focus; bool ours = false;
        { std::lock_guard<std::mutex> l(m_); t_start_ = std::move(s); t_stop_ = std::move(e); t_data_ = std::move(d); t_mic_ = std::move(m); t_ctl_ = std::move(ctl);
          // A radio that was playing on the old vehicle session carries on on the new one (effective wish = the phone's plus the radio's).
          for (int i = 0; i < kStreams; ++i) { act[i] = effActive(i); sess[i] = effSession(i); veh_active_[i] = act[i]; } mic = wish_mic_ || call_mic_; veh_mic_ = mic;
          radio_started_truck_ = radio_active_ && !wish_active_[MEDIA];
          fs = t_start_; fm = t_mic_; fc = t_ctl_; focus = effFocus(); ours = radio_active_ && wish_focus_.empty(); radio_focus_wait_ = ours && !focus.empty(); veh_focus_ = focus; release_due_ms_ = 0; deferred_focus_.clear(); reconcile_due_ms_ = 0; last_focus_sent_ms_ = 0; for (auto& p : pending_start_) p = false; }
        for (int i = 0; i < kStreams; ++i) if (act[i] && fs) { log("replaying active audio stream " + std::to_string(i) + " to the new vehicle session"); fs(i, sess[i]); }
        if (mic && fm) { log("replaying open microphone to the new vehicle session"); fm(true); }
        if (fc && !focus.empty()) { log(std::string("replaying ") + (ours ? "the radio's" : "the phone's") + " audio focus request (" + focusName(focus) + ") to the new vehicle session"); fc(18, focus); { std::lock_guard<std::mutex> l(m_); last_focus_sent_ms_ = nowMs(); } } }
    void clearTruck() { std::lock_guard<std::mutex> l(m_); voice_ = false; t_start_ = nullptr; t_stop_ = nullptr; t_data_ = nullptr; t_mic_ = nullptr; t_ctl_ = nullptr;
        for (int i = 0; i < kStreams; ++i) veh_active_[i] = false; veh_mic_ = false; veh_focus_.clear(); release_due_ms_ = 0; deferred_focus_.clear(); reconcile_due_ms_ = 0; for (auto& p : pending_start_) p = false; }
    // ---- phone side registrations
    void setPhone(MicData mic, Raw ctl) { std::lock_guard<std::mutex> l(m_); p_mic_ = std::move(mic); p_ctl_ = std::move(ctl); }
    void clearPhone() { std::lock_guard<std::mutex> l(m_); p_mic_ = nullptr; p_ctl_ = nullptr; }
    // The phone's session ended (link lost or closed). The vehicle is told NOTHING now: its streams, microphone and focus stay as they are until the
    // reconcile after the grace period, by which time the phone is usually back and wanting the same things.
    void phoneGone() {
        int grace; { std::lock_guard<std::mutex> l(m_); for (int i = 0; i < kStreams; ++i) wish_active_[i] = false; wish_mic_ = false; wish_focus_.clear(); release_due_ms_ = 0; deferred_focus_.clear(); for (auto& p : pending_start_) p = false;
          grace = grace_ms_; reconcile_due_ms_ = nowMs() + grace_ms_; ++phone_gone_; }
        log("phone gone: the vehicle keeps its audio streams, microphone and focus for " + std::to_string(grace / 1000) + " s (reconcile then)"); cv_.notify_all(); }

    // ---- phone -> vehicle
    ui::BpmTracker& tempo() { return bpm_; }                                    // tempo of the same stream, folded into 60..120 (0 = no steady beat)
    ui::Spectrum& spectrum() { return spec_; }                                  // what the MEDIA stream sounds like (phone or radio), for the pane visualiser
    void phoneAudioStart(int s, int session) {
        // ORDER RULE: the vehicle must hold the phone's focus BEFORE a stream starts. A START that reaches Sync ahead of a deferred/held GAIN leaves
        // a started stream it never plays (observed: silence after every lag-guard restart until Sync was rebooted). So any pending focus
        // request goes out first, right now, pacing or not.
        // The focus PACING still holds (a RELEASE and a GAIN close together are what hung Sync): if the gap since the last focus request has not
        // passed, the START waits with the GAIN, and the worker sends GAIN then START together once it has.
        // While the radio plays the phone's MEDIA stream is held: tracked, not sent. The phone starting music hands the radio over (callback).
        { MediaCb mcb; bool radio_held = false;
          { std::lock_guard<std::mutex> l(m_); if (s == MEDIA && radio_active_) { wish_active_[s] = true; session_[s] = session; mcb = phone_media_cb_; radio_held = true; } }
          if (radio_held) { log("phone audio START stream 0 while the radio plays: held"); if (mcb) mcb(); return; } }
        Start f; Raw fc; std::string focus_first; bool dup = false, held = false;
        { std::lock_guard<std::mutex> l(m_); f = t_start_; fc = t_ctl_;
          if (s >= 0 && s < kStreams) { wish_active_[s] = true; session_[s] = session; }
          if (f && fc && !wish_focus_.empty() && (veh_focus_ != wish_focus_ || !deferred_focus_.empty())) {
              const int64_t now = nowMs();
              if (now - last_focus_sent_ms_ >= focus_gap_ms_) { focus_first = wish_focus_; veh_focus_ = wish_focus_; deferred_focus_.clear(); release_due_ms_ = 0; last_focus_sent_ms_ = now; }
              else if (s >= 0 && s < kStreams) { deferred_focus_ = wish_focus_; release_due_ms_ = 0; pending_start_[s] = true; held = true; }
          }
          if (!held && s >= 0 && s < kStreams) { dup = veh_active_[s]; if (f) veh_active_[s] = true; } }
        if (held) { log("phone audio START stream " + std::to_string(s) + " held: it follows the focus request when the focus pacing allows"); cv_.notify_all(); return; }
        if (!focus_first.empty()) { log("control phone->vehicle id=18 (" + focusName(focus_first) + ", flushed ahead of the audio START)"); fc(18, focus_first); }
        if (dup) { log("phone audio START stream " + std::to_string(s) + ": the vehicle already has it (suppressed)"); return; }
        log("phone audio START stream " + std::to_string(s) + (f ? "" : " (no vehicle session: dropped)")); if (f) f(s, session); }
    void phoneAudioStop(int s) {
        { bool radio_held = false; { std::lock_guard<std::mutex> l(m_); if (s == MEDIA && radio_active_) { wish_active_[s] = false; radio_held = true; } }
          if (radio_held) { log("phone audio STOP stream 0 while the radio plays: held"); return; } }
        Stop f; bool had = false; { std::lock_guard<std::mutex> l(m_); f = t_stop_; if (s >= 0 && s < kStreams) { wish_active_[s] = false; had = veh_active_[s]; veh_active_[s] = false;
            if (pending_start_[s]) { pending_start_[s] = false; log_q_ = "phone audio STOP stream " + std::to_string(s) + ": its START was still held (nothing sent)"; } } }
        if (!log_q_.empty()) { std::string q; std::swap(q, log_q_); log(q); return; }
        if (f && !had) { log("phone audio STOP stream " + std::to_string(s) + ": the vehicle has no such stream (suppressed)"); return; }
        log("phone audio STOP stream " + std::to_string(s)); if (f) f(s); }
    void phoneAudioData(int s, uint64_t ts, const uint8_t* p, size_t n) {
        Data f; bool held = false; { std::lock_guard<std::mutex> l(m_); f = t_data_; if (s >= 0 && s < kStreams) { bytes_in_[s] += n; held = s == MEDIA && radio_active_; if (held) radio_muted_ += n; else if (!f) ++no_truck_[s]; } }
        if (s == MEDIA && !held) { spec_.feed(p, n); bpm_.feed(p, n); }
        if (f && !held) f(s, ts, p, n); }
    void phoneMicRequest(bool open) {
        MicOpen f; bool want, same; { std::lock_guard<std::mutex> l(m_); f = t_mic_; wish_mic_ = open; want = open || call_mic_; same = (want == veh_mic_); if (f) veh_mic_ = want; }
        if (f && same) { log(std::string("phone microphone ") + (open ? "OPEN" : "CLOSE") + ": the vehicle is already there (suppressed)"); return; }
        log(std::string("phone microphone ") + (open ? "OPEN" : "CLOSE") + (f ? "" : " (no vehicle session: dropped)")); if (f) f(want); }
    // a phone call carried over this link (bt_call_aa): the call bridge needs the vehicle microphone too; while it does, the microphone goes to the call, not to the phone
    void setCallMic(bool open, MicData tap) {
        MicOpen f; bool want, same; { std::lock_guard<std::mutex> l(m_); call_mic_ = open; call_tap_ = open ? std::move(tap) : MicData(); f = t_mic_; want = open || wish_mic_; same = (want == veh_mic_); if (f) veh_mic_ = want; }
        if (f && same) { log(std::string("call microphone ") + (open ? "OPEN" : "CLOSE") + ": the vehicle is already there (suppressed)"); return; }
        log(std::string("call microphone ") + (open ? "OPEN" : "CLOSE") + (f ? "" : " (no vehicle session: dropped)")); if (f) f(want); }
    // AudioFocusRequest body: field 1 varint = audio_focus_type (1 GAIN, 2 GAIN_TRANSIENT, 3 GAIN_TRANSIENT_MAY_DUCK, 4 RELEASE)
    static int focusType(const std::string& b) { if (b.size() >= 2 && (uint8_t)b[0] == 0x08) return (uint8_t)b[1] & 0x7f; return -1; }
    static std::string focusName(const std::string& b) { const int t = focusType(b); return t == 1 ? "GAIN" : t == 2 ? "GAIN_TRANSIENT" : t == 3 ? "GAIN_TRANSIENT_MAY_DUCK" : t == 4 ? "RELEASE" : "type " + std::to_string(t); }
    std::string focusRequest() const { std::lock_guard<std::mutex> l(m_); return wish_focus_; }       // the phone's current wish (empty = none / released)
    std::string vehicleFocus() const { std::lock_guard<std::mutex> l(m_); return veh_focus_; }        // what the vehicle has been asked for
    void controlFromPhone(uint16_t id, const std::string& b) {
        if (id == 18) { focusFromPhone(b); return; }
        Raw f; { std::lock_guard<std::mutex> l(m_); f = t_ctl_; ++ctl_to_truck_; }
        if (!phoneToTruckControl(id)) return;
        log("control phone->vehicle id=" + std::to_string(id) + " len=" + std::to_string(b.size()) + (f ? "" : " (no vehicle session: dropped)")); if (f) f(id, b); }
    // ---- the bridge's own radio (src/radio/RadioPlayer): a second source for the vehicle's MEDIA stream, exclusive with the phone's.
    // It joins the wish/vehicle reconciliation as one more wisher: while it plays the effective wish is "MEDIA active" and "focus GAIN" (unless the phone asks for
    // something of its own, e.g. a ducking prompt), the phone's MEDIA stream is tracked but held, and every change to the vehicle goes through the same focus pacing.
    // radioStart returns false when there is no vehicle session. radioData is 48 kHz stereo s16le like the phone's. radioStop closes the MEDIA stream the radio opened
    // (reopened for a phone that is still playing) and lets the focus go back to what the phone wants (RELEASE, held like any other).
    // The focus callback gets the vehicle's AudioFocusNotification state (1 GAIN .. 3 LOSS ..) while the radio plays; it runs on the vehicle's receive thread: do not block in it.
    void setPhoneMediaStartCallback(MediaCb cb) { std::lock_guard<std::mutex> l(m_); phone_media_cb_ = std::move(cb); }
    void setRadioFocusCallback(FocusCb cb) { std::lock_guard<std::mutex> l(m_); radio_focus_cb_ = std::move(cb); }
    bool radioActive() const { std::lock_guard<std::mutex> l(m_); return radio_active_; }
    bool phoneMediaActive() const { std::lock_guard<std::mutex> l(m_); return wish_active_[MEDIA]; }   // the phone is streaming music (held while the radio plays)
    long radioMutedBytes() const { std::lock_guard<std::mutex> l(m_); return radio_muted_; }
    static std::string gainBody() { return std::string("\x08\x01", 2); }       // AudioFocusRequest{GAIN}
    static std::string releaseBody() { return std::string("\x08\x04", 2); }    // AudioFocusRequest{RELEASE}
    bool radioStart() {
        Start fs; Raw fc; std::string focus_first; bool open_stream = false, held = false;
        { std::lock_guard<std::mutex> l(m_); if (!t_start_) return false; if (radio_active_) return true;
          radio_active_ = true; fs = t_start_; fc = t_ctl_;
          const std::string ef = effFocus(); const bool ours = wish_focus_.empty();
          if (fc && veh_focus_ != ef) { const int64_t now = nowMs();
              if (now - last_focus_sent_ms_ >= focus_gap_ms_) { focus_first = ef; veh_focus_ = ef; deferred_focus_.clear(); release_due_ms_ = 0; last_focus_sent_ms_ = now; radio_focus_wait_ = ours; }
              else { deferred_focus_ = ef; release_due_ms_ = 0; radio_focus_wait_ = ours; if (!veh_active_[MEDIA]) { pending_start_[MEDIA] = true; held = true; } } }   // the worker sends GAIN, then START
          if (!held && !veh_active_[MEDIA]) { open_stream = true; veh_active_[MEDIA] = true; radio_started_truck_ = true; } else if (held) radio_started_truck_ = true; }
        log(std::string("radio START (focus request ") + (!focus_first.empty() ? "sent" : held ? "deferred" : "not needed") + ", MEDIA stream " + (open_stream || held ? "opened by the radio" : "already open: the phone's") + ")");
        if (!focus_first.empty()) fc(18, focus_first);                          // before the START, like a phone: the vehicle plays nothing without focus
        if (open_stream) fs(MEDIA, kRadioSession);
        if (held) cv_.notify_all();
        return true; }
    // The radio is the bridge's own audio, so the truck never ducks it for a voice session the way it ducks the phone's music: it would go on at full volume into the microphone. While the phone
    // listens (VoiceSessionNotification START .. END from the truck, or the phone holding the microphone open) the radio is turned down to duck_pct percent, with a ~80 ms ramp each way
    // so it does not click. 100 = off. radioData is 48 kHz stereo s16le; it is the only thing here that touches the samples.
    void setRadioDuckPct(int pct) { std::lock_guard<std::mutex> l(m_); duck_pct_ = std::clamp(pct, 0, 100); }
    bool radioDucked() const { std::lock_guard<std::mutex> l(m_); return (voice_ || wish_mic_ || call_mic_) && duck_pct_ < 100; }
    // One line for the Debug page: what is streaming to the truck and how fast. Keeps the previous sample for the rate, so call it from one place (about once a second).
    std::string streamLine() {
        long m, g, r; bool am, ag, radio, mic;
        { std::lock_guard<std::mutex> l(m_); m = bytes_in_[MEDIA]; g = bytes_in_[GUIDANCE]; r = radio_bytes_; am = wish_active_[MEDIA]; ag = wish_active_[GUIDANCE]; radio = radio_active_; mic = wish_mic_ || call_mic_; }
        const auto now = std::chrono::steady_clock::now(); const double dt = std::chrono::duration<double>(now - rate_t_).count(); double km = 0, kg = 0;
        if (rate_t_.time_since_epoch().count() != 0 && dt > 0.2) { km = ((radio ? r - rate_r_ : m - rate_m_)) / dt / 1000.0; kg = (g - rate_g_) / dt / 1000.0; }
        rate_t_ = now; rate_m_ = m; rate_g_ = g; rate_r_ = r;
        std::ostringstream o; o << std::fixed << std::setprecision(0);
        o << "Audio " << (radio ? "radio" : am ? "phone" : "none");
        if (radio || am) o << " 48 kHz stereo " << km << " kB/s"; if (radio && am) o << " (phone held)";
        o << "   Guidance " << (ag ? std::to_string((int)std::lround(kg)) + " kB/s" : std::string("idle")) << "   Mic " << (mic ? "open" : "off");
        return o.str(); }
    void radioData(uint64_t ts, const uint8_t* p, size_t n) {
        Data f; float g, tgt; bool changed = false;
        { std::lock_guard<std::mutex> l(m_); if (!radio_active_ || !veh_active_[MEDIA]) return; radio_bytes_ += n; f = t_data_; g = duck_gain_; tgt = (voice_ || wish_mic_ || call_mic_) ? duck_pct_ / 100.0f : 1.0f;
          if ((tgt < 1.0f) != duck_on_) { duck_on_ = tgt < 1.0f; changed = true; } }
        spec_.feed(p, n); bpm_.feed(p, n);
        if (changed) log(tgt < 1.0f ? "radio ducked for the voice session" : "radio back to full volume");
        if (!f) return;
        if (g == tgt && tgt == 1.0f) { f(MEDIA, ts, p, n); return; }
        std::vector<uint8_t> buf(p, p + n); int16_t* s = (int16_t*)buf.data(); const size_t cnt = n / 2; const float inc = 1.0f / (0.08f * 96000.0f);
        for (size_t i = 0; i < cnt; ++i) { g += std::clamp(tgt - g, -inc, inc); s[i] = (int16_t)std::lround(s[i] * g); }
        { std::lock_guard<std::mutex> l(m_); duck_gain_ = g; }
        f(MEDIA, ts, buf.data(), n); }
    void radioStop() {
        Stop fe; Start fs; bool close_stream = false, hand_back = false; int phone_session = 0;
        { std::lock_guard<std::mutex> l(m_); if (!radio_active_) return; radio_active_ = false; radio_focus_wait_ = false;
          fe = t_stop_; fs = t_start_; pending_start_[MEDIA] = false;
          close_stream = radio_started_truck_ && veh_active_[MEDIA]; radio_started_truck_ = false;
          if (close_stream) { if (wish_active_[MEDIA]) { hand_back = true; phone_session = session_[MEDIA]; } else veh_active_[MEDIA] = false; }
          // focus: back to what the phone wants; nothing wanted = a RELEASE, held like any other
          if (wish_focus_.empty()) { if (!veh_focus_.empty() && t_ctl_) release_due_ms_ = nowMs() + focus_hold_ms_; }
          else if (veh_focus_ != wish_focus_ && t_ctl_) { deferred_focus_ = wish_focus_; release_due_ms_ = 0; } }
        log(std::string("radio STOP") + (close_stream ? ", MEDIA stream closed" : ", MEDIA stream left to the phone") + (hand_back ? " and reopened for the phone" : ""));
        if (close_stream && fe) fe(MEDIA);
        if (hand_back && fs) fs(MEDIA, phone_session);
        cv_.notify_all(); }

    // ---- a short sound of the bridge's own (the door prompt's chime) on the vehicle's GUIDANCE stream: 48 kHz mono s16le, paced like live audio, with a transient (duck) focus request
    // around it so the vehicle turns down what is playing. Skipped (false) with no vehicle session, while the phone uses GUIDANCE (navigation voice, a call: it wins, even mid-sound)
    // or while another chime plays. The vehicle's answers to our focus requests are not the phone's business (nor the radio's) and are dropped. Blocks for the length of the
    // sound: call it from its own thread.
    static constexpr int kChimeSession = 0x43484d01;
    static std::string duckBody() { return std::string("\x08\x03", 2); }     // AudioFocusRequest{GAIN_TRANSIENT_MAY_DUCK}
    bool chime(const std::string& pcm) {
        Start fs; Stop fe; Data fd; Raw fc;
        { std::lock_guard<std::mutex> l(m_);
          if (!t_start_ || !t_stop_ || !t_data_ || !t_ctl_ || wish_active_[GUIDANCE] || chime_active_) return false;
          chime_active_ = true; fs = t_start_; fc = t_ctl_; }
        log("chime START (" + std::to_string(pcm.size()) + " bytes)");
        fc(18, duckBody()); fs(GUIDANCE, kChimeSession);
        const size_t chunk = 1920;                                                     // 20 ms
        uint64_t ts = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        bool aborted = false;
        for (size_t off = 0; off < pcm.size(); off += chunk) {
            { std::lock_guard<std::mutex> l(m_); if (wish_active_[GUIDANCE] || !t_data_) { aborted = true; break; } fd = t_data_; }
            fd(GUIDANCE, ts, (const uint8_t*)pcm.data() + off, std::min(chunk, pcm.size() - off)); ts += 20000;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::string restore; bool radio;
        { std::lock_guard<std::mutex> l(m_); chime_active_ = false; fe = t_stop_; fc = t_ctl_; radio = radio_active_; restore = veh_focus_;
          if (radio) radio_focus_wait_ = true; }                                       // the answer to the focus we give back to the radio is not the phone's either
        if (!aborted && fe) fe(GUIDANCE);
        if (fc) fc(18, restore.empty() ? releaseBody() : restore);   // what the vehicle had been told before the chime: the radio's or the phone's request, or nothing
        log(std::string("chime END") + (aborted ? " (cut short: the phone started guidance audio)" : ""));
        return true; }

    // ---- vehicle -> phone
    void micDataFromTruck(uint64_t ts, const uint8_t* p, size_t n) { MicData f, tap; { std::lock_guard<std::mutex> l(m_); f = p_mic_; tap = call_tap_; mic_bytes_ += n; } if (tap) tap(ts, p, n); else if (f) f(ts, p, n); }
    void controlFromTruck(uint16_t id, const std::string& b) {
        Raw f; FocusCb rf; bool mine = false;
        { std::lock_guard<std::mutex> l(m_); f = p_ctl_; ++ctl_to_phone_;
          if (id == 17 && b.size() >= 2 && (uint8_t)b[0] == 0x08) voice_ = (uint8_t)b[1] == 1;      // VoiceSessionNotification: 1 START, 2 END
          if (id == 19 && chime_active_) mine = true;                                   // the answer to the chime's focus request: nobody else's
          else if (id == 19 && radio_active_) { rf = radio_focus_cb_; if (radio_focus_wait_) { radio_focus_wait_ = false; mine = true; } } }
        if (!truckToPhoneControl(id)) return;
        if (rf) rf(focusType(b));                                                 // AudioFocusNotification.focus_state is field 1, the same varint layout as the request
        // The answer to the radio's own focus request is not the phone's business: a phone that gets an unasked GAIN may resume its music.
        if (mine) { log("control vehicle->phone id=19: the answer to our own focus request (state " + std::to_string(focusType(b)) + "), not forwarded"); return; }
        log("control vehicle->phone id=" + std::to_string(id) + " len=" + std::to_string(b.size()) + (f ? "" : " (no phone session: dropped)")); if (f) f(id, b); }

    // One line for the Debug page: what is streaming to the truck and how fast. Keeps the previous sample for the rate, so call it from one place (about once a second).
    std::string streamLine() {
        long m, g, r; bool am, ag, radio, mic;
        { std::lock_guard<std::mutex> l(m_); m = bytes_in_[MEDIA]; g = bytes_in_[GUIDANCE]; r = radio_bytes_; am = active_[MEDIA]; ag = active_[GUIDANCE]; radio = radio_active_; mic = mic_active_; }
        const auto now = std::chrono::steady_clock::now(); const double dt = std::chrono::duration<double>(now - rate_t_).count(); double km = 0, kg = 0;
        if (rate_t_.time_since_epoch().count() != 0 && dt > 0.2) { km = ((radio ? r - rate_r_ : m - rate_m_)) / dt / 1000.0; kg = (g - rate_g_) / dt / 1000.0; }
        rate_t_ = now; rate_m_ = m; rate_g_ = g; rate_r_ = r;
        std::ostringstream o; o << std::fixed << std::setprecision(0);
        o << "Audio " << (radio ? "radio" : am ? "phone" : "none");
        if (radio || am) o << " 48 kHz stereo " << km << " kB/s"; if (radio && am) o << " (phone held)";
        o << "   Guidance " << (ag ? std::to_string((int)std::lround(kg)) + " kB/s" : std::string("idle")) << "   Mic " << (mic ? "open" : "off");
        return o.str(); }
    long bytesIn(int s) const { std::lock_guard<std::mutex> l(m_); return bytes_in_[s]; }
    long micBytes() const { std::lock_guard<std::mutex> l(m_); return mic_bytes_; }
    long phoneGoneCount() const { std::lock_guard<std::mutex> l(m_); return phone_gone_; }
    long suppressedToVehicle() const { std::lock_guard<std::mutex> l(m_); return suppressed_; }
private:
    // effective wishes (callers hold m_): the phone's plus the radio's
    bool effActive(int i) const { return wish_active_[i] || (radio_active_ && i == MEDIA); }
    int effSession(int i) const { return wish_active_[i] ? session_[i] : (radio_active_ && i == MEDIA ? kRadioSession : session_[i]); }
    std::string effFocus() const { return radio_active_ && wish_focus_.empty() ? gainBody() : wish_focus_; }
    static int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    void log(const std::string& s) { std::lock_guard<std::mutex> l(lm_); if (++logged_ <= 600) std::cout << "[Av] " << s << std::endl; }
    // focus from the phone: RELEASE is held; a gain inside the hold window cancels both; a gain equal to what the vehicle holds is suppressed; otherwise paced.
    void focusFromPhone(const std::string& b) {
        int t = focusType(b); Raw f; std::string send, msg; std::string req = b; bool regain = false;
        { std::lock_guard<std::mutex> l(m_); ++ctl_to_truck_; f = t_ctl_;
          // The phone letting go of focus (e.g. a navigation prompt ended) must not take it from the radio: the vehicle is asked for GAIN instead, so a ducked radio comes back up.
          if (t == 4 && radio_active_) { regain = true; req = gainBody(); t = 1; wish_focus_.clear(); radio_focus_wait_ = true; }
          if (t == 4) { wish_focus_.clear(); deferred_focus_.clear();
              if (!f) return;
              if (veh_focus_.empty()) { ++suppressed_; msg = "focus RELEASE: the vehicle holds no focus for us (suppressed)"; }
              else { release_due_ms_ = nowMs() + focus_hold_ms_; msg = "focus RELEASE held " + std::to_string(focus_hold_ms_) + " ms (a GAIN inside the window cancels both)"; }
          } else { if (!regain) wish_focus_ = b;
              if (!f) { msg = "focus " + focusName(req) + " remembered (no vehicle session)"; }
              else if (release_due_ms_ && veh_focus_ == req) { release_due_ms_ = 0; ++suppressed_; deferred_focus_.clear(); msg = "focus " + focusName(req) + " right after a RELEASE: both cancelled, the vehicle keeps " + focusName(veh_focus_); }
              else if (veh_focus_ == req) { ++suppressed_; deferred_focus_.clear(); msg = "focus " + focusName(req) + ": the vehicle already holds it (suppressed)"; }
              else { release_due_ms_ = 0; const int64_t now = nowMs();
                  if (now - last_focus_sent_ms_ < focus_gap_ms_) { deferred_focus_ = req; msg = "focus " + focusName(req) + " deferred (last request to the vehicle " + std::to_string(now - last_focus_sent_ms_) + " ms ago)"; }
                  else { send = req; veh_focus_ = req; last_focus_sent_ms_ = now; } } } }
        if (!msg.empty()) log(msg);
        if (!send.empty()) { log("control phone->vehicle id=18 (" + focusName(send) + ")"); f(18, send); }
        cv_.notify_all(); }
    // timer thread: held RELEASE, deferred focus, reconcile after the grace period
    void workerLoop() {
        std::unique_lock<std::mutex> l(m_);
        while (!quit_) {
            const int64_t now = nowMs();
            int64_t next = now + 1000;
            if (release_due_ms_) next = std::min(next, release_due_ms_);
            if (!deferred_focus_.empty()) next = std::min(next, last_focus_sent_ms_ + focus_gap_ms_);
            if (reconcile_due_ms_) next = std::min(next, reconcile_due_ms_);
            if (next > now) { cv_.wait_for(l, std::chrono::milliseconds(next - now)); continue; }
            Raw fc = t_ctl_; Stop fs = t_stop_; MicOpen fm = t_mic_;
            if (release_due_ms_ && now >= release_due_ms_) { release_due_ms_ = 0;
                if (fc && !veh_focus_.empty()) { veh_focus_.clear(); last_focus_sent_ms_ = now; l.unlock(); log("control phone->vehicle id=18 (RELEASE, held window passed)"); fc(18, std::string("\x08\x04", 2)); l.lock(); }
                continue; }
            if (!deferred_focus_.empty() && now - last_focus_sent_ms_ >= focus_gap_ms_) { std::string b = deferred_focus_; deferred_focus_.clear();
                if (fc && veh_focus_ != b) { veh_focus_ = b; last_focus_sent_ms_ = now; l.unlock(); log("control phone->vehicle id=18 (" + focusName(b) + ", deferred)"); fc(18, b); l.lock(); }
                for (int i = 0; i < kStreams; ++i) if (pending_start_[i]) { pending_start_[i] = false;   // held STARTs go right behind their focus request
                    Start st = t_start_; const int se = effSession(i); if (!st || !effActive(i) || veh_active_[i]) continue; veh_active_[i] = true;
                    l.unlock(); log("phone audio START stream " + std::to_string(i) + " (held for the focus request)"); st(i, se); l.lock(); }
                continue; }
            if (reconcile_due_ms_ && now >= reconcile_due_ms_) {   // one difference per pass, step_ms_ apart
                bool done = true;
                for (int i = 0; i < kStreams && done; ++i) if (veh_active_[i] && !effActive(i)) { done = false; veh_active_[i] = false; reconcile_due_ms_ = now + step_ms_;
                    if (fs) { l.unlock(); log("reconcile: the phone no longer streams " + std::to_string(i) + " -> audio STOP to the vehicle"); fs(i); l.lock(); } }
                if (done) { const bool want = wish_mic_ || call_mic_; if (veh_mic_ != want) { done = false; veh_mic_ = want; reconcile_due_ms_ = now + step_ms_;
                    if (fm) { l.unlock(); log(std::string("reconcile: microphone ") + (want ? "OPEN" : "CLOSE") + " to the vehicle"); fm(want); l.lock(); } } }
                if (done) { const std::string ef = effFocus(); if (!veh_focus_.empty() && ef.empty()) { done = false; veh_focus_.clear(); last_focus_sent_ms_ = now; reconcile_due_ms_ = now + step_ms_;
                    if (fc) { l.unlock(); log("reconcile: the phone holds no focus -> RELEASE to the vehicle"); fc(18, std::string("\x08\x04", 2)); l.lock(); } }
                    else if (!ef.empty() && veh_focus_ != ef) { done = false; veh_focus_ = ef; last_focus_sent_ms_ = now; reconcile_due_ms_ = now + step_ms_; std::string b = veh_focus_;
                    if (fc) { l.unlock(); log("reconcile: focus " + focusName(b) + " to the vehicle"); fc(18, b); l.lock(); } } }
                if (done) { reconcile_due_ms_ = 0; l.unlock(); log("reconcile: the vehicle matches the phone (nothing to send)"); l.lock(); }
                continue; }
        }
    }
    MediaCb phone_media_cb_; FocusCb radio_focus_cb_; long radio_muted_ = 0;
    bool radio_active_ = false, radio_started_truck_ = false, radio_focus_wait_ = false;   // radio_*: see radioStart/radioStop
    ui::Spectrum spec_; ui::BpmTracker bpm_;
    std::chrono::steady_clock::time_point rate_t_{}; long rate_m_ = 0, rate_g_ = 0, rate_r_ = 0, radio_bytes_ = 0;   // streamLine(): the previous sample
    mutable std::mutex m_, lm_; std::condition_variable cv_; std::thread worker_; bool quit_ = false;
    int grace_ms_ = 45000, focus_hold_ms_ = 1500, focus_gap_ms_ = 1000, step_ms_ = 500;
    int64_t release_due_ms_ = 0, reconcile_due_ms_ = 0, last_focus_sent_ms_ = 0; std::string deferred_focus_;
    std::string wish_focus_, veh_focus_;                                         // phone's current focus wish / what the vehicle has been asked for
    bool voice_ = false; int duck_pct_ = 15; float duck_gain_ = 1.0f; bool duck_on_ = false;   // a voice session is on; how far the radio is turned down for it; where the ramp is; logged state
    bool chime_active_ = false;                  // chime(): the door sound is playing on GUIDANCE
    Start t_start_; Stop t_stop_; Data t_data_; MicOpen t_mic_; Raw t_ctl_; MicData p_mic_; Raw p_ctl_; MicData call_tap_; bool call_mic_ = false;
    bool wish_active_[kStreams] = {false, false}, veh_active_[kStreams] = {false, false}, pending_start_[kStreams] = {false, false}; std::string log_q_; int session_[kStreams] = {0, 0}; bool wish_mic_ = false, veh_mic_ = false;
    long bytes_in_[kStreams] = {0, 0}, no_truck_[kStreams] = {0, 0}, mic_bytes_ = 0, ctl_to_truck_ = 0, ctl_to_phone_ = 0, logged_ = 0, phone_gone_ = 0, suppressed_ = 0;
};
