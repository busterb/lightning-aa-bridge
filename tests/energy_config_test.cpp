// Energy-insights config keys: defaults, parsing, clamping, and one bad value not taking the rest of the file down.
// Built by CMake as energy-config-test (Config.h is header-only).
#include <cstdio>
#include <fstream>
#include <string>
#include "../src/Config.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void put(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

int main() {
    {   // defaults are the documented ones and everything is inert
        Config d;
        CHECK(d.toast_enable && d.toast_ms == 6000 && d.toast_fault_ms == 8000 && d.toast_gap_ms == 1500 && d.charge_switch_s == 5 && d.unplug_clear_s == 60);
        CHECK(d.ev_pack_temp_hi_c == 45.0 && d.ev_lv_low_v == 11.8 && d.ev_batt_levels == "20,10,5" && d.ev_pack_sign == 1.0);
        CHECK(d.trip_log_dir == "/var/lib/aa-bridge" && d.trip_park_s == 120 && d.telemetry_conf == "/etc/aa-bridge/telemetry.conf");
    }
    const std::string f = "/tmp/energy-config-test.conf";
    put(f, "toast_enable=0\ntoast_ms=3000\nev_pack_temp_hi_c=50.5\nev_batt_levels=30,15\nev_pack_sign=-3\ntrip_log_dir=/tmp/x\ntelemetry_conf=/tmp/t.conf\n");
    {
        Config c = Config::load(f);
        CHECK(!c.toast_enable && c.toast_ms == 3000 && c.ev_pack_temp_hi_c == 50.5 && c.ev_batt_levels == "30,15");
        CHECK(c.ev_pack_sign == -1.0);                          // any negative value means -1
        CHECK(c.trip_log_dir == "/tmp/x" && c.telemetry_conf == "/tmp/t.conf");
    }
    put(f, "trip_park_s=1\ntoast_fault_ms=1\ncharge_switch_s=0\n");
    {
        Config c = Config::load(f);                              // clamped to a sane minimum; the removed keys are ignored (they are constants now)
        CHECK(c.trip_park_s == 10 && c.toast_fault_ms == 8000 && c.charge_switch_s == 5);
    }
    put(f, "toast_ms=abc\nev_lv_low_v=abc\nev_batt_levels=25\n");
    {
        Config c = Config::load(f);                              // bad numbers keep their defaults; the other lines still apply
        CHECK(c.toast_ms == 6000 && c.ev_lv_low_v == 11.8 && c.ev_batt_levels == "25");
    }
    std::printf(fails ? "ENERGY CONFIG TEST FAILED (%d)\n" : "ENERGY CONFIG TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
