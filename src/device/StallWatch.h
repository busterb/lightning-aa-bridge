#pragma once
// Notices that the vehicle has stopped acknowledging an audio stream: the send window has been full for `stall_ms` without opening once. Then the stream is closed and opened
// again (seen on the F-150: after a very quick STOP -> START the Sync 4 took our audio but never acked it again, so nothing played). At most one re-open per `cooldown_ms`.
#include <cstdint>

struct StallWatch {
    int64_t full_since = -1, last_reopen = -((int64_t)1 << 40);
    bool onSend(int64_t now_ms, bool window_full, int64_t stall_ms = 2000, int64_t cooldown_ms = 10000) {
        if (!window_full) { full_since = -1; return false; }
        if (full_since < 0) full_since = now_ms;
        if (now_ms - full_since < stall_ms || now_ms - last_reopen < cooldown_ms) return false;
        last_reopen = now_ms; full_since = -1;
        return true;
    }
    void reset() { full_since = -1; }
};
