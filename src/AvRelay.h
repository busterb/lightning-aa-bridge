// AvRelay: audio + control-channel hub between the two AA sessions (phone <-> vehicle).
//   audio  : phone -> vehicle PCM for MEDIA and GUIDANCE (start/stop/data), vehicle microphone -> phone (open request / PCM)
//   control: raw control-channel messages that are not ours to answer: phone->vehicle {18 AudioFocusRequest, 23 BatteryStatus, 24 CallAvailability},
//            vehicle->phone {17 VoiceSessionNotification, 19 AudioFocusNotification}
// Nothing here parses audio: PCM is carried as it arrives (both sides are configured to the same format; the vehicle's own advertised format decides it).
// Senders are always called OUTSIDE the lock. Counters are logged by the owner.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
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

    static bool phoneToTruckControl(uint16_t id) { return id == 18 || id == 23 || id == 24; }
    static bool truckToPhoneControl(uint16_t id) { return id == 17 || id == 19; }

    // ---- vehicle side registrations (set when the vehicle session is up, {} when it is gone)
    // A new vehicle session (e.g. after a USB re-attach) is told what the phone is already doing: active audio streams and an open microphone are replayed to it.
    void setTruck(Start s, Stop e, Data d, MicOpen m, Raw ctl) {
        bool act[kStreams]; int sess[kStreams]; bool mic; Start fs; MicOpen fm; bool radio;
        { std::lock_guard<std::mutex> l(m_); t_start_ = std::move(s); t_stop_ = std::move(e); t_data_ = std::move(d); t_mic_ = std::move(m); t_ctl_ = std::move(ctl);
          for (int i = 0; i < kStreams; ++i) { act[i] = active_[i]; sess[i] = session_[i]; } mic = mic_active_; fs = t_start_; fm = t_mic_;
          // A radio that was playing on the old vehicle session carries on on the new one: it opens the MEDIA stream itself unless the phone's stream already does.
          radio = radio_active_; radio_started_truck_ = radio && !active_[MEDIA]; radio_sent_focus_ = false; radio_focus_wait_ = false; }
        for (int i = 0; i < kStreams; ++i) if ((act[i] || (radio && i == MEDIA)) && fs) { log("replaying active audio stream " + std::to_string(i) + " to the new vehicle session"); fs(i, act[i] ? sess[i] : kRadioSession); }
        if ((mic || call_mic_) && fm) { log("replaying open microphone to the new vehicle session"); fm(true); }
        // The phone's audio focus request is state too: without it the vehicle never grants focus to the relayed stream (ui51a: Sync acked every
        // audio chunk of a whole drive and played none, and showed no now-playing, because the request had gone to a vehicle session that died).
        Raw fc; std::string focus; bool ours = false;
        { std::lock_guard<std::mutex> l(m_); fc = t_ctl_; focus = focus_req_;
          if (radio_active_ && focusType(focus) != 1) { focus = gainBody(); ours = true; radio_sent_focus_ = true; radio_focus_wait_ = true; } }     // the radio needs GAIN itself
        if (fc && !focus.empty()) { log(std::string(ours ? "replaying the radio's" : "replaying the phone's") + " audio focus request (" + focusName(focus) + ") to the new vehicle session"); fc(18, focus); } }
    void clearTruck() { std::lock_guard<std::mutex> l(m_); voice_ = false; t_start_ = nullptr; t_stop_ = nullptr; t_data_ = nullptr; t_mic_ = nullptr; t_ctl_ = nullptr; }
    // ---- phone side registrations
    void setPhone(MicData mic, Raw ctl) { std::lock_guard<std::mutex> l(m_); p_mic_ = std::move(mic); p_ctl_ = std::move(ctl); }
    void clearPhone() { std::lock_guard<std::mutex> l(m_); p_mic_ = nullptr; p_ctl_ = nullptr; }

    // ---- phone -> vehicle
    // While the radio plays (radioStart..radioStop) the phone's MEDIA stream is held: its start / stop / data are tracked but not sent, so the truck hears only the radio.
    // GUIDANCE (navigation voice, calls) is never held. When the radio ends, a phone stream that is still active is handed back (see radioStop).
    ui::BpmTracker& tempo() { return bpm_; }                                    // tempo of the same stream, folded into 60..120 (0 = no steady beat)
    ui::Spectrum& spectrum() { return spec_; }                                  // what the MEDIA stream sounds like (phone or radio), for the pane visualiser
    void phoneAudioStart(int s, int session) { Start f; MediaCb mcb; bool held = false; { std::lock_guard<std::mutex> l(m_); f = t_start_; if (s == MEDIA) mcb = phone_media_cb_; if (s >= 0 && s < kStreams) { active_[s] = true; session_[s] = session; held = s == MEDIA && radio_active_; } } log("phone audio START stream " + std::to_string(s) + (held ? " (held: the radio is playing)" : f ? "" : " (no vehicle session: dropped)")); if (mcb) mcb(); if (f && !held) f(s, session); }
    void phoneAudioStop(int s) { Stop f; bool held = false; { std::lock_guard<std::mutex> l(m_); f = t_stop_; if (s >= 0 && s < kStreams) { active_[s] = false; held = s == MEDIA && radio_active_; } } log("phone audio STOP stream " + std::to_string(s) + (held ? " (held: the radio is playing)" : "")); if (f && !held) f(s); }
    void phoneAudioData(int s, uint64_t ts, const uint8_t* p, size_t n) {
        Data f; bool held = false; { std::lock_guard<std::mutex> l(m_); f = t_data_; if (s >= 0 && s < kStreams) { bytes_in_[s] += n; held = s == MEDIA && radio_active_; if (held) radio_muted_ += n; else if (!f) ++no_truck_[s]; } }
        if (s == MEDIA && !held) { spec_.feed(p, n); bpm_.feed(p, n); }
        if (f && !held) f(s, ts, p, n); }
    void phoneMicRequest(bool open) { MicOpen f; bool want; { std::lock_guard<std::mutex> l(m_); f = t_mic_; mic_active_ = open; want = open || call_mic_; } log(std::string("phone microphone ") + (open ? "OPEN" : "CLOSE") + (f ? "" : " (no vehicle session: dropped)")); if (f) f(want); }
    // a phone call carried over this link (bt_call_aa): the call bridge needs the vehicle microphone too; while it does, the microphone goes to the call, not to the phone
    void setCallMic(bool open, MicData tap) { MicOpen f; bool want; { std::lock_guard<std::mutex> l(m_); call_mic_ = open; call_tap_ = open ? std::move(tap) : MicData(); f = t_mic_; want = open || mic_active_; } log(std::string("call microphone ") + (open ? "OPEN" : "CLOSE") + (f ? "" : " (no vehicle session: dropped)")); if (f) f(want); }
    // AudioFocusRequest body: field 1 varint = audio_focus_type (1 GAIN, 2 GAIN_TRANSIENT, 3 GAIN_TRANSIENT_MAY_DUCK, 4 RELEASE)
    static int focusType(const std::string& b) { if (b.size() >= 2 && (uint8_t)b[0] == 0x08) return (uint8_t)b[1] & 0x7f; return -1; }
    static std::string gainBody() { return std::string("\x08\x01", 2); }       // AudioFocusRequest{GAIN}
    static std::string releaseBody() { return std::string("\x08\x04", 2); }    // AudioFocusRequest{RELEASE}
    static std::string focusName(const std::string& b) { const int t = focusType(b); return t == 1 ? "GAIN" : t == 2 ? "GAIN_TRANSIENT" : t == 3 ? "GAIN_TRANSIENT_MAY_DUCK" : t == 4 ? "RELEASE" : "type " + std::to_string(t); }
    std::string focusRequest() const { std::lock_guard<std::mutex> l(m_); return focus_req_; }
    void controlFromPhone(uint16_t id, const std::string& b) {
        Raw f; bool regain = false; { std::lock_guard<std::mutex> l(m_); f = t_ctl_; ++ctl_to_truck_;
          if (id == 18) focus_req_ = focusType(b) == 4 ? std::string() : b;           // remembered until released: replayed to a new vehicle session
          if (id == 18 && radio_active_ && focusType(b) == 4) { regain = true; radio_sent_focus_ = true; radio_focus_wait_ = true; } }   // the radio now holds the focus alone
        if (!phoneToTruckControl(id)) return;
        // The phone letting go of focus (e.g. a navigation prompt ended) must not take it from the radio: ask for GAIN instead, so a ducked radio comes back up.
        if (regain) { log("control phone->vehicle id=18: the phone released audio focus while the radio plays; asking the vehicle for GAIN instead"); if (f) f(18, gainBody()); return; }
        log("control phone->vehicle id=" + std::to_string(id) + " len=" + std::to_string(b.size()) + (f ? "" : " (no vehicle session: dropped)")); if (f) f(id, b); }
    // ---- the bridge's own radio (src/radio/RadioPlayer): a second source for the vehicle's MEDIA stream, exclusive with the phone's
    // radioStart asks the vehicle for audio focus (GAIN) unless the phone already holds a GAIN, and opens the MEDIA stream unless the phone's is already open (the vehicle
    // then just hears a different source on the same stream). radioData is 48 kHz stereo s16le like the phone's. radioStop closes what radioStart opened, hands the stream
    // back to a phone that is still playing, and gives the focus back (RELEASE, or the phone's own request restored). Returns false when there is no vehicle session.
    // The callback gets the vehicle's AudioFocusNotification state (1 GAIN .. 3 LOSS ..) while the radio plays; it runs on the vehicle's receive thread: do not block in it.
    using FocusCb = std::function<void(int state)>;
    using MediaCb = std::function<void()>;
    // The phone opened its MEDIA stream (it started playing music): the radio hands over. Runs on the vehicle's receive thread: do not block in it.
    void setPhoneMediaStartCallback(MediaCb cb) { std::lock_guard<std::mutex> l(m_); phone_media_cb_ = std::move(cb); }
    static constexpr int kRadioSession = 0x52444f01;
    void setRadioFocusCallback(FocusCb cb) { std::lock_guard<std::mutex> l(m_); radio_focus_cb_ = std::move(cb); }
    bool radioActive() const { std::lock_guard<std::mutex> l(m_); return radio_active_; }
    bool phoneMediaActive() const { std::lock_guard<std::mutex> l(m_); return active_[MEDIA]; }   // the phone is streaming music (held while the radio plays)
    long radioMutedBytes() const { std::lock_guard<std::mutex> l(m_); return radio_muted_; }
    bool radioStart() {
        Start fs; Raw fc; bool open_stream = false, focus = false;
        { std::lock_guard<std::mutex> l(m_); if (!t_start_) { return false; } if (radio_active_) return true;
          radio_active_ = true; fs = t_start_; fc = t_ctl_;
          if (focusType(focus_req_) != 1 || !active_[MEDIA]) { focus = true;                    // a paused phone keeps its old GAIN on record but is not playing: ask for our own
            radio_sent_focus_ = true; radio_focus_wait_ = true; }
          if (!active_[MEDIA]) { open_stream = true; radio_started_truck_ = true; } }
        log(std::string("radio START (focus request ") + (focus ? "sent" : "not needed") + ", MEDIA stream " + (open_stream ? "opened by the radio" : "already open: the phone's") + ")");
        if (focus && fc) fc(18, gainBody());                                  // before the START, like a phone: the vehicle plays nothing without focus
        if (open_stream) fs(MEDIA, kRadioSession);
        return true; }
    // The radio is the bridge's own audio, so the truck never ducks it for a voice session the way it ducks the phone's music: it would go on at full volume into the microphone. While the phone
    // listens (VoiceSessionNotification START .. END from the truck, or the phone holding the microphone open) the radio is turned down to duck_pct percent, with a ~80 ms ramp each way
    // so it does not click. 100 = off. radioData is 48 kHz stereo s16le; it is the only thing here that touches the samples.
    void setRadioDuckPct(int pct) { std::lock_guard<std::mutex> l(m_); duck_pct_ = std::clamp(pct, 0, 100); }
    bool radioDucked() const { std::lock_guard<std::mutex> l(m_); return (voice_ || mic_active_) && duck_pct_ < 100; }
    void radioData(uint64_t ts, const uint8_t* p, size_t n) {
        Data f; float g, tgt; bool changed = false;
        { std::lock_guard<std::mutex> l(m_); if (!radio_active_) return; radio_bytes_ += n; f = t_data_; g = duck_gain_; tgt = (voice_ || mic_active_) ? duck_pct_ / 100.0f : 1.0f;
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
        Stop fe; Start fs; Raw fc; bool close_stream = false, hand_back = false, give_focus = false; int phone_session = 0; std::string phone_focus;
        { std::lock_guard<std::mutex> l(m_); if (!radio_active_) return; radio_active_ = false; radio_focus_wait_ = false;
          fe = t_stop_; fs = t_start_; fc = t_ctl_;
          close_stream = radio_started_truck_; radio_started_truck_ = false; if (close_stream && active_[MEDIA]) { hand_back = true; phone_session = session_[MEDIA]; }
          give_focus = radio_sent_focus_; radio_sent_focus_ = false; phone_focus = focus_req_; }
        log(std::string("radio STOP") + (close_stream ? ", MEDIA stream closed" : ", MEDIA stream left to the phone") + (hand_back ? " and reopened for the phone" : ""));
        if (close_stream && fe) fe(MEDIA);
        if (hand_back && fs) fs(MEDIA, phone_session);
        if (give_focus && fc) fc(18, phone_focus.empty() ? releaseBody() : phone_focus); }                  // release it, or put the phone's request back

    // ---- a short sound of the bridge's own (the door prompt's chime) on the vehicle's GUIDANCE stream: 48 kHz mono s16le, paced like live audio, with a transient (duck) focus request
    // around it so the vehicle turns down what is playing. Skipped (false) with no vehicle session, while the phone uses GUIDANCE (navigation voice, a call: it wins, even mid-sound)
    // or while another chime plays. The vehicle's answers to our focus requests are not the phone's business (nor the radio's) and are dropped. Blocks for the length of the
    // sound: call it from its own thread.
    static constexpr int kChimeSession = 0x43484d01;
    static std::string duckBody() { return std::string("\x08\x03", 2); }     // AudioFocusRequest{GAIN_TRANSIENT_MAY_DUCK}
    bool chime(const std::string& pcm) {
        Start fs; Stop fe; Data fd; Raw fc;
        { std::lock_guard<std::mutex> l(m_);
          if (!t_start_ || !t_stop_ || !t_data_ || !t_ctl_ || active_[GUIDANCE] || chime_active_) return false;
          chime_active_ = true; fs = t_start_; fc = t_ctl_; }
        log("chime START (" + std::to_string(pcm.size()) + " bytes)");
        fc(18, duckBody()); fs(GUIDANCE, kChimeSession);
        const size_t chunk = 1920;                                                     // 20 ms
        uint64_t ts = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        bool aborted = false;
        for (size_t off = 0; off < pcm.size(); off += chunk) {
            { std::lock_guard<std::mutex> l(m_); if (active_[GUIDANCE] || !t_data_) { aborted = true; break; } fd = t_data_; }
            fd(GUIDANCE, ts, (const uint8_t*)pcm.data() + off, std::min(chunk, pcm.size() - off)); ts += 20000;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::string restore; bool radio;
        { std::lock_guard<std::mutex> l(m_); chime_active_ = false; fe = t_stop_; fc = t_ctl_; radio = radio_active_; restore = focus_req_;
          if (radio) radio_focus_wait_ = true; }                                       // the answer to the focus we give back to the radio is not the phone's either
        if (!aborted && fe) fe(GUIDANCE);
        if (fc) fc(18, radio ? gainBody() : restore.empty() ? releaseBody() : restore);   // the radio's GAIN, the phone's own request, or nothing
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
private:
    void log(const std::string& s) { std::lock_guard<std::mutex> l(lm_); if (++logged_ <= 600) std::cout << "[Av] " << s << std::endl; }
    ui::Spectrum spec_; ui::BpmTracker bpm_;
    mutable std::mutex m_, lm_;
    std::string focus_req_;                      // the phone's current audio focus request (empty = none / released)
    MediaCb phone_media_cb_; FocusCb radio_focus_cb_; long radio_muted_ = 0;
    bool voice_ = false; int duck_pct_ = 15; float duck_gain_ = 1.0f; bool duck_on_ = false;   // a voice session is on; how far the radio is turned down for it; where the ramp is; logged state
    bool chime_active_ = false;                  // chime(): the door sound is playing on GUIDANCE
    bool radio_active_ = false, radio_started_truck_ = false, radio_sent_focus_ = false, radio_focus_wait_ = false;   // radio_*: see radioStart/radioStop
    Start t_start_; Stop t_stop_; Data t_data_; MicOpen t_mic_; Raw t_ctl_; MicData p_mic_; Raw p_ctl_; MicData call_tap_; bool call_mic_ = false;
    bool active_[kStreams] = {false, false}; int session_[kStreams] = {0, 0}; bool mic_active_ = false;
    std::chrono::steady_clock::time_point rate_t_{}; long rate_m_ = 0, rate_g_ = 0, rate_r_ = 0, radio_bytes_ = 0;   // streamLine(): the previous sample
    long bytes_in_[kStreams] = {0, 0}, no_truck_[kStreams] = {0, 0}, mic_bytes_ = 0, ctl_to_truck_ = 0, ctl_to_phone_ = 0, logged_ = 0;
};
