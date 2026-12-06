// StallWatch: a window that stays full for 2 s triggers one re-open; an ack in between, or a recent re-open, does not.
#include <cstdio>
#include "../src/device/StallWatch.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
int main() {
    StallWatch w;
    CHECK(!w.onSend(0, false) && !w.onSend(20, true) && !w.onSend(1000, true) && !w.onSend(1999, true));
    CHECK(w.onSend(2020, true));                                   // full since 20 ms, now 2 s later
    CHECK(!w.onSend(2040, true) && !w.onSend(6000, true));         // the stream was just re-opened: no second one inside 10 s
    CHECK(!w.onSend(7000, false) && !w.onSend(7020, true) && !w.onSend(9000, true));   // an open window restarts the count
    CHECK(!w.onSend(11999, true));                                 // full for 4.98 s but 10 s have not passed since the re-open at 2020
    CHECK(w.onSend(12100, true));                                  // now both hold
    StallWatch v; v.onSend(0, true); v.reset(); CHECK(!v.onSend(2500, true));      // reset forgets the count
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails != 0;
}
