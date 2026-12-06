#pragma once
// "Phone audio in the truck" (Settings page) is a saved choice that overrides the config file at start-up, so it can be changed from the truck screen when
// nobody can reach the Pi over ssh: -1 = follow the config file, 0 = off, 1 = on. On means relay_audio (music, navigation voice, microphone) plus bt_call_aa
// (the Pi is the phone's hands-free unit and call audio rides the same channels). Returns true when the config was changed.
#include "Config.h"

inline bool applyAudioPref(Config& c, int pref) {
    if (pref < 0 || pref > 1) return false;
    const bool on = pref == 1;
    if (c.relay_audio == on && c.bt_call_aa == on) return false;
    c.relay_audio = on;
    c.bt_call_aa = on;
    return true;
}
