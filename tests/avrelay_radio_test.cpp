// AvRelay radio gate: the bridge's own radio as a second, exclusive source for the vehicle's MEDIA stream. A recording fake stands in for the vehicle session.
// What is checked: who owns the stream, what the vehicle is told and in which order (focus request before START), that the phone's MEDIA is held (and handed back)
// while GUIDANCE is not, that the vehicle's answer to the radio's focus request never reaches the phone, that a phone focus RELEASE cannot silence the radio,
// and that a replaced vehicle session picks the radio up again.
// Built by CMake as avrelay-radio-test (AvRelay.h is header-only). Prints ALL PASSED.
#include <cstdio>
#include <string>
#include <vector>
#include "../src/AvRelay.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Truck {                                    // one vehicle session as the relay sees it
    std::vector<std::string> ev; int data[2] = {0, 0};
    void attach(AvRelay& r) {
        r.setTruck([this](int s, int sess) { char b[64]; std::snprintf(b, sizeof b, "start %d %x", s, sess); ev.push_back(b); },
                   [this](int s) { ev.push_back("stop " + std::to_string(s)); },
                   [this](int s, uint64_t, const uint8_t*, size_t) { ++data[s]; },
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

    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
