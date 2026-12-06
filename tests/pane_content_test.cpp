// resolvePane: what the second pane of Window / Split shows. The automatic choice must be exactly what the bridge did before the choice existed (camera if there is one, else the
// Energy panel when OBD is on), a saved choice is honoured only when available, and nothing can leave the pane empty while something is available. Header-only (Layout.h).
// Built by CMake as pane-content-test; prints ALL PASSED.
#include <cstdio>
#include "../src/ui/Layout.h"
using namespace ui;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    for (int bits = 0; bits < 8; ++bits) {
        const bool cam = bits & 1, obd = bits & 2, radio = bits & 4;
        // before the choice existed: camera, else Energy with OBD (radio did not exist)
        const PaneContent legacy = cam ? PaneContent::Camera : obd ? PaneContent::Energy : PaneContent::None;
        if (!radio) CHECK(resolvePane(cam, obd, radio, -1) == legacy);
        // automatic with radio: the same, and Radio only when nothing else exists
        const PaneContent autoWant = cam ? PaneContent::Camera : obd ? PaneContent::Energy : radio ? PaneContent::Radio : PaneContent::None;
        CHECK(resolvePane(cam, obd, radio, -1) == autoWant);
        for (int pref : {-1, 0, 1, 2, 3, -2, 99, -2147483647 - 1, 2147483647}) {
            const PaneContent got = resolvePane(cam, obd, radio, pref);
            const bool wantable = (pref == 0 && cam) || (pref == 1 && obd) || (pref == 2 && radio) || (pref == 3 && obd && radio);
            if (wantable) CHECK(got == (pref == 0 ? PaneContent::Camera : pref == 1 ? PaneContent::Energy : pref == 2 ? PaneContent::Radio : PaneContent::Both));   // an available choice is honoured
            else CHECK(got == autoWant);                                                                                       // anything else falls back to automatic
            CHECK((got == PaneContent::None) == !(cam || obd || radio));                                                          // empty only when nothing could be shown
            CHECK(got != PaneContent::Camera || cam); CHECK(got != PaneContent::Energy || obd); CHECK(got != PaneContent::Radio || radio); CHECK(got != PaneContent::Both || (obd && radio));   // never something unavailable
        }
    }
    Prefs p; CHECK(p.pane_content == -1);                                                                                         // default: automatic
    std::printf(fails ? "FAILED: %d\n" : "ALL PASSED\n", fails);
    return fails ? 1 : 0;
}
