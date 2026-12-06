// AvRelay radio gate: the bridge's own radio as a second, exclusive source for the vehicle's MEDIA stream. A recording fake stands in for the vehicle session.
// What is checked: who owns the stream, what the vehicle is told and in which order (focus request before START), that the phone's MEDIA is held (and handed back)
// while GUIDANCE is not, that the vehicle's answer to the radio's focus request never reaches the phone, that a phone focus RELEASE cannot silence the radio,
// and that a replaced vehicle session picks the radio up again.
// Built by CMake as avrelay-radio-test (AvRelay.h is header-only). Prints ALL PASSED.
#include <cstdio>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>
#include "../src/AvRelay.h"
#include "../src/DoorChime.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Truck {                                    // one vehicle session as the relay sees it
    std::vector<std::string> ev; int data[2] = {0, 0}; int peak = 0;        // peak: the loudest sample of the last MEDIA chunk
    void attach(AvRelay& r) {
        r.setTruck([this](int s, int sess) { char b[64]; std::snprintf(b, sizeof b, "start %d %x", s, sess); ev.push_back(b); },
                   [this](int s) { ev.push_back("stop " + std::to_string(s)); },
                   [this](int s, uint64_t, const uint8_t* p, size_t n) { ++data[s]; if (s == 0) { peak = 0; for (size_t i = 0; i + 1 < n; i += 2) peak = std::max(peak, std::abs((int)(int16_t)(p[i] | (p[i + 1] << 8)))); } },
                   [](bool) {},
                   [this](uint16_t id, const std::string& b) { ev.push_back("ctl " + std::to_string(id) + " " + AvRelay::focusName(b)); });
    }
    std::string joined() const { std::string s; for (auto& e : ev) s += (s.empty() ? "" : "|") + e; return s; }
};
struct Phone { std::vector<std::string> ctl; void attach(AvRelay& r) { r.setPhone([](uint64_t, const uint8_t*, size_t) {}, [this](uint16_t id, const std::string& b) { ctl.push_back(std::to_string(id) + ":" + AvRelay::focusName(b)); }); } };
static const std::string GAIN("\x08\x01", 2), DUCK("\x08\x03", 2), RELEASE("\x08\x04", 2);
static const uint8_t pcm[16] = {0};
static const std::string RSESS = "52444f01";

int main() {
    // 1. Idle phone: the radio asks for focus, then opens the stream; phone MEDIA is dropped, GUIDANCE is not; the vehicle's answer stays away from the phone; stop closes and releases
    {
        AvRelay r; Truck t; Phone ph; t.attach(r); ph.attach(r);
        std::vector<int> states; r.setRadioFocusCallback([&](int s) { states.push_back(s); });
        CHECK(r.radioStart());
        CHECK(t.joined() == "ctl 18 GAIN|start 0 " + RSESS);                          // focus first, like a phone
        r.radioData(1, pcm, sizeof pcm); CHECK(t.data[0] == 1);
        r.phoneAudioData(AvRelay::MEDIA, 2, pcm, sizeof pcm); CHECK(t.data[0] == 1 && r.radioMutedBytes() == (long)sizeof pcm);
        r.phoneAudioData(AvRelay::GUIDANCE, 3, pcm, sizeof pcm); CHECK(t.data[1] == 1);
        r.controlFromTruck(19, GAIN);                                                 // the answer to the radio's request
        CHECK(ph.ctl.empty() && states.size() == 1 && states[0] == 1);
        r.controlFromTruck(19, std::string("\x08\x03", 2));                           // a later notification (focus lost) is the phone's business too
        CHECK(ph.ctl.size() == 1 && states.size() == 2 && states[1] == 3);
        t.ev.clear(); r.radioStop();
        CHECK(t.joined() == "stop 0|ctl 18 RELEASE");
        CHECK(!r.radioActive());
        r.controlFromTruck(19, GAIN); CHECK(states.size() == 2);                      // not playing: the callback is quiet
        r.phoneAudioData(AvRelay::MEDIA, 4, pcm, sizeof pcm); CHECK(t.data[0] == 2);  // the gate is off again: phone MEDIA flows as it always did
    }
    // 2. The phone is already playing and holds GAIN: the radio takes over the open stream without any focus or start/stop traffic, and gives it back the same way
    {
        AvRelay r; Truck t; Phone ph; t.attach(r); ph.attach(r);
        r.controlFromPhone(18, GAIN); r.phoneAudioStart(AvRelay::MEDIA, 7); t.ev.clear();
        CHECK(r.radioStart()); CHECK(t.ev.empty());
        r.radioData(1, pcm, sizeof pcm); r.phoneAudioData(AvRelay::MEDIA, 2, pcm, sizeof pcm); CHECK(t.data[0] == 1);
        r.controlFromTruck(19, GAIN); CHECK(ph.ctl.size() == 1);                      // no request of ours is pending: forwarded as before
        r.radioStop(); CHECK(t.ev.empty());
        r.phoneAudioData(AvRelay::MEDIA, 3, pcm, sizeof pcm); CHECK(t.data[0] == 2);
    }
    // 2b. The phone was paused (its stream closed) but never released focus: its GAIN is still on record, yet the vehicle needs our own request or the radio is silent
    {
        AvRelay r; Truck t; Phone ph; t.attach(r); ph.attach(r);
        r.controlFromPhone(18, GAIN); r.phoneAudioStart(AvRelay::MEDIA, 7); r.phoneAudioStop(AvRelay::MEDIA); t.ev.clear();
        CHECK(r.radioStart()); CHECK(t.joined() == "ctl 18 GAIN|start 0 " + RSESS);
    }
    // 3. The phone starts, and stops, while the radio owns the stream: held. When the radio ends and the phone is playing, the stream is reopened for it with its own session
    {
        AvRelay r; Truck t; t.attach(r);
        r.radioStart(); t.ev.clear();
        r.phoneAudioStart(AvRelay::MEDIA, 9); CHECK(t.ev.empty());
        r.phoneAudioStop(AvRelay::MEDIA); CHECK(t.ev.empty());                        // and the radio's stream is not closed under it
        r.phoneAudioStart(AvRelay::MEDIA, 9);
        r.radioStop(); CHECK(t.joined() == "stop 0|start 0 9|ctl 18 RELEASE");
    }
    // 4. The phone holds a navigation (MAY_DUCK) request: the radio asks for GAIN; a phone RELEASE (prompt over) becomes GAIN, not a release; stop puts the phone's request back
    {
        AvRelay r; Truck t; t.attach(r);
        r.controlFromPhone(18, DUCK); t.ev.clear();
        r.radioStart(); CHECK(t.joined() == "ctl 18 GAIN|start 0 " + RSESS);
        t.ev.clear(); r.controlFromPhone(18, RELEASE); CHECK(t.joined() == "ctl 18 GAIN");   // never a RELEASE while the radio plays
        r.controlFromPhone(18, DUCK); t.ev.clear();                                   // another prompt
        r.radioStop(); CHECK(t.joined() == "stop 0|ctl 18 GAIN_TRANSIENT_MAY_DUCK");  // the phone's current request is back
    }
    // 5. No vehicle session: nothing to play into
    {
        AvRelay r; CHECK(!r.radioStart() && !r.radioActive());
        r.radioData(1, pcm, sizeof pcm); r.radioStop();                               // harmless
    }
    // 6. The vehicle session is replaced while the radio plays: the new one gets the focus request and the stream; stop later closes it there
    {
        AvRelay r; Truck a, b; a.attach(r);
        r.radioStart(); b.attach(r);
        CHECK(b.joined() == "start 0 " + RSESS + "|ctl 18 GAIN" || b.joined() == "ctl 18 GAIN|start 0 " + RSESS);
        b.ev.clear(); r.radioStop(); CHECK(b.joined() == "stop 0|ctl 18 RELEASE");
        CHECK(a.joined() == "ctl 18 GAIN|start 0 " + RSESS);                          // the old session was left alone
    }
    // 7. With the phone's stream open on a replaced session the phone's START is what is replayed (the radio does not start a second one)
    {
        AvRelay r; Truck a, b; a.attach(r);
        r.controlFromPhone(18, GAIN); r.phoneAudioStart(AvRelay::MEDIA, 5); r.radioStart(); b.attach(r);
        CHECK(b.joined() == "start 0 5|ctl 18 GAIN");
        b.ev.clear(); r.radioStop(); CHECK(b.ev.empty());
    }

    // 6. The door chime: transient focus first, then GUIDANCE start, 20 ms chunks, stop, then the focus given back; never over the phone's own guidance audio
    {
        const std::string snd = doorChime(true, 50);                                                       // 0.36 s of 48 kHz mono s16
        CHECK(snd.size() == 2 * 17280 && doorChime(false, 50) != snd && doorChime(true, 100) != snd);
        { const int16_t* v = (const int16_t*)snd.data(); int peak = 0; for (size_t i = 0; i < snd.size() / 2; ++i) peak = std::max(peak, std::abs((int)v[i]));
          CHECK(peak > 3000 && peak < 20000 && std::abs(v[0]) < 400 && std::abs(v[snd.size() / 2 - 1]) < 400); }   // audible, not loud, starts and ends near zero (no click)
        AvRelay r; CHECK(!r.chime(snd));                                                                    // no vehicle session: nothing happens
        Truck t; Phone ph; t.attach(r); ph.attach(r);
        CHECK(r.chime(snd));
        const std::string j = t.joined();
        CHECK(j == "ctl 18 GAIN_TRANSIENT_MAY_DUCK|start 1 43484d01|stop 1|ctl 18 RELEASE" && t.data[1] == 18);   // 17280 samples = 18 chunks of 20 ms
        r.controlFromTruck(19, DUCK); CHECK(ph.ctl.size() == 1);                                            // an answer that arrives after the end is the phone's business again
        { AvRelay r6; Truck t6; Phone p6; t6.attach(r6); p6.attach(r6); std::thread th([&] { r6.chime(snd); });
          std::this_thread::sleep_for(std::chrono::milliseconds(60)); r6.controlFromTruck(19, DUCK); th.join(); CHECK(p6.ctl.empty()); }   // the vehicle's answer while it plays never reaches the phone
        // the phone's focus request is put back, and the radio's GAIN wins over it
        AvRelay r2; Truck t2; Phone p2; t2.attach(r2); p2.attach(r2); r2.controlFromPhone(18, DUCK); t2.ev.clear();
        CHECK(r2.chime(snd)); CHECK(t2.ev.back() == "ctl 18 GAIN_TRANSIENT_MAY_DUCK");
        AvRelay r3; Truck t3; Phone p3; t3.attach(r3); p3.attach(r3); CHECK(r3.radioStart()); t3.ev.clear(); CHECK(r3.chime(snd)); CHECK(t3.ev.back() == "ctl 18 GAIN");
        // the phone is using GUIDANCE (navigation voice, a call): the chime stays out of the way
        AvRelay r4; Truck t4; Phone p4; t4.attach(r4); p4.attach(r4); r4.phoneAudioStart(AvRelay::GUIDANCE, 7); t4.ev.clear(); t4.data[1] = 0;
        CHECK(!r4.chime(snd) && t4.ev.empty() && t4.data[1] == 0);
        // ... and one that starts mid-chime cuts it short and keeps its stream
        AvRelay r5; Truck t5; Phone p5; t5.attach(r5); p5.attach(r5);
        std::thread th([&] { std::this_thread::sleep_for(std::chrono::milliseconds(70)); r5.phoneAudioStart(AvRelay::GUIDANCE, 7); });
        CHECK(r5.chime(snd)); th.join(); CHECK(t5.data[1] < 18 && t5.joined().find("stop 1") == std::string::npos);
    }

    // 7. A voice command: the radio is turned down while the phone listens (voice session or open microphone) and comes back, with a ramp, never with a click
    {
        std::vector<int16_t> loud(1920, 10000); const uint8_t* pcmL = (const uint8_t*)loud.data(); const size_t nL = loud.size() * 2;      // 960 stereo frames = 20 ms
        auto feed = [&](AvRelay& r, int chunks) { for (int k = 0; k < chunks; ++k) r.radioData(k, pcmL, nL); };
        AvRelay r; Truck t; Phone ph; t.attach(r); ph.attach(r); r.setRadioDuckPct(15); CHECK(r.radioStart());
        feed(r, 2); CHECK(t.peak == 10000 && !r.radioDucked());                                   // normal: untouched
        r.controlFromTruck(17, std::string("\x08\x01", 2)); CHECK(r.radioDucked() && ph.ctl.size() == 1);   // VoiceSessionNotification START: still goes on to the phone
        feed(r, 1); CHECK(t.peak > 1500 && t.peak < 10000);                                       // ramping down: not a step
        feed(r, 6); CHECK(t.peak >= 1490 && t.peak <= 1510);                                      // ducked to 15 %
        r.controlFromTruck(17, std::string("\x08\x02", 2)); CHECK(!r.radioDucked());            // END
        feed(r, 8); CHECK(t.peak == 10000);                                                       // back to full
        r.phoneMicRequest(true); feed(r, 8); CHECK(r.radioDucked() && t.peak >= 1490 && t.peak <= 1510);   // the phone holding the microphone open ducks it too
        r.phoneMicRequest(false); feed(r, 8); CHECK(!r.radioDucked() && t.peak == 10000);
        r.setRadioDuckPct(100); r.phoneMicRequest(true); feed(r, 4); CHECK(!r.radioDucked() && t.peak == 10000); r.phoneMicRequest(false);   // 100 = off
        r.setRadioDuckPct(0); r.controlFromTruck(17, std::string("\x08\x01", 2)); feed(r, 10); CHECK(t.peak == 0);                          // 0 = muted
        r.clearTruck(); CHECK(!r.radioDucked());                                                  // a lost vehicle session ends the voice session
        AvRelay r2; Truck t2; r2.setRadioDuckPct(15); t2.attach(r2); r2.controlFromTruck(17, std::string("\x08\x01", 2)); r2.radioData(1, pcmL, nL); CHECK(t2.data[0] == 0);   // no radio playing: nothing sent
    }

    // 8. The Debug page line: source, format, rate (the rate needs two samples)
    {
        std::vector<int16_t> pcm(1920, 100); const uint8_t* p = (const uint8_t*)pcm.data(); const size_t n = pcm.size() * 2;
        AvRelay r; Truck t; t.attach(r);
        CHECK(r.streamLine().find("Audio none") == 0 && r.streamLine().find("Mic off") != std::string::npos);
        CHECK(r.radioStart()); r.streamLine(); for (int k = 0; k < 50; ++k) r.radioData(k, p, n); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const std::string l = r.streamLine(); CHECK(l.find("Audio radio 48 kHz stereo") == 0 && l.find(" 0 kB/s") == std::string::npos);
        r.phoneMicRequest(true); CHECK(r.streamLine().find("Mic open") != std::string::npos);
    }

    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
