// vehicle::walkProtobuf (types 23/24 without a schema) and vehicle::applyBatch (SensorBatch -> Snapshot). No hardware, no truck: the 23/24 fixtures are bytes
// copied from a real truck session's log (first 24 bytes, cut off by the logger) and bytes built here.
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <aap_protobuf/service/sensorsource/message/SensorBatch.pb.h>
#include <aap_protobuf/service/sensorsource/message/LocationData.pb.h>
#include <aap_protobuf/service/sensorsource/message/SpeedData.pb.h>
#include <aap_protobuf/service/sensorsource/message/FuelData.pb.h>
#include <aap_protobuf/service/sensorsource/message/GearData.pb.h>
#include <aap_protobuf/service/sensorsource/message/ParkingBrakeData.pb.h>
#include <aap_protobuf/service/sensorsource/message/NightModeData.pb.h>
#include <aap_protobuf/service/sensorsource/message/DrivingStatusData.pb.h>
#include <aap_protobuf/service/sensorsource/message/GpsSatellite.pb.h>
#include "../src/vehicle/Decode.h"
#include "../src/vehicle/Type23.h"
namespace sm = aap_protobuf::service::sensorsource::message;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::string hex(const char* h) { std::string o; for (; h[0] && h[1]; h += 2) { unsigned v; std::sscanf(h, "%2x", &v); o += (char)v; } return o; }
static const vehicle::RawItem* find(const std::vector<vehicle::RawItem>& v, const std::string& path) { for (auto& i : v) if (i.path == path) return &i; return nullptr; }

int main() {
    // ---- walker: the real type-23 payload, cut off after 24 bytes (the outer length says 27 but only 22 bytes follow)
    {
        auto it = vehicle::walkProtobuf(hex("0a1b120308e7181a0408d6ba05220408cddb05350681a53f"));
        CHECK(find(it, "1.2.1") && find(it, "1.2.1")->kind == 'v' && find(it, "1.2.1")->i == 3175);
        CHECK(find(it, "1.3.1") && find(it, "1.3.1")->i == 89430);
        CHECK(find(it, "1.4.1") && find(it, "1.4.1")->i == 93645);
        const auto* f = find(it, "1.6");
        CHECK(f && f->kind == 'f' && std::fabs(f->f - 1.293) < 0.01);       // 0x3fa58106 as a float
        CHECK(vehicle::describe(*find(it, "1.2.1")) == "1.2.1=3175");
        CHECK(vehicle::describe(*f).find("1.6=1.29") == 0);
    }
    {   // type 24: payload 08 00 = field 1, varint 0
        auto it = vehicle::walkProtobuf(hex("0800"));
        CHECK(it.size() == 1 && it[0].path == "1" && it[0].kind == 'v' && it[0].i == 0);
    }
    {   // a complete nested message, fixed64, a leaf blob, and an unknown wire type stopping the walk
        auto it = vehicle::walkProtobuf(hex("0a0508e7011801") + std::string("\x11", 1) + std::string("\0\0\0\0\0\0\xf0\x3f", 8) + hex("1a03616263"));
        CHECK(find(it, "1.1") && find(it, "1.1")->i == 231 && find(it, "1.3") && find(it, "1.3")->i == 1);   // field 1 is a nested message holding fields 1 and 3
        CHECK(find(it, "2") && find(it, "2")->kind == 'd' && std::fabs(find(it, "2")->f - 1.0) < 1e-9);
        CHECK(find(it, "3") && find(it, "3")->kind == 'b' && find(it, "3")->i == 3);
        CHECK(vehicle::describe(*find(it, "3")) == "3=<3 bytes>");
    }
    {   // never crashes: empty, truncated varint, absurd length, groups, deep nesting, random bytes
        CHECK(vehicle::walkProtobuf("").empty());
        vehicle::walkProtobuf(hex("08"));  vehicle::walkProtobuf(hex("80"));  vehicle::walkProtobuf(hex("0aff"));  vehicle::walkProtobuf(hex("0affffffff0f00"));
        vehicle::walkProtobuf(hex("0b0c")); vehicle::walkProtobuf(hex("0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a"));
        std::mt19937 rng(7);
        for (int n = 0; n < 5000; ++n) { std::string s; const int len = rng() % 64; for (int i = 0; i < len; ++i) s += (char)(rng() & 0xff); vehicle::walkProtobuf(s); }
        CHECK(true);
    }
    // ---- applyBatch
    const int64_t T = 100000;
    vehicle::Snapshot snap;
    {
        sm::SensorBatch b;
        auto* l = b.add_location_data(); l->set_latitude_e7(377749000); l->set_longitude_e7(-1224194000); l->set_altitude_e2(1234); l->set_accuracy_e3(5000);
        l->set_speed_e3(13889); l->set_bearing_e6(90000000); l->set_timestamp(1700000000000ull);
        auto* sp = b.add_speed_data(); sp->set_speed_e3(12500); sp->set_cruise_engaged(true); sp->set_cruise_set_speed(13000);
        auto* fu = b.add_fuel_data(); fu->set_fuel_level(78); fu->set_range(312000); fu->set_low_fuel_warning(false);
        b.add_gear_data()->set_gear(sm::GEAR_PARK);
        b.add_parking_brake_data()->set_parking_brake(true);
        b.add_night_mode_data()->set_night_mode(true);
        b.add_driving_status_data()->set_status(0);
        auto* g = b.add_gps_satellite_data(); g->set_number_in_use(7); g->set_number_in_view(11);
        b.mutable_unknown_fields()->AddLengthDelimited(23, hex("0a1b120308e7181a0408d6ba05220408cddb05350681a53f"));
        b.mutable_unknown_fields()->AddLengthDelimited(24, hex("0800"));
        vehicle::applyBatch(snap, b, T);
    }
    CHECK(snap.now_ms == T);
    CHECK(snap.lat.ok && std::fabs(snap.lat.v - 37.7749) < 1e-9 && std::fabs(snap.lon.v + 122.4194) < 1e-9);
    CHECK(std::fabs(snap.alt_m.v - 12.34) < 1e-9 && std::fabs(snap.accuracy_m.v - 5.0) < 1e-9 && std::fabs(snap.loc_speed_mps.v - 13.889) < 1e-9 && std::fabs(snap.bearing_deg.v - 90.0) < 1e-9);
    CHECK(snap.gps_time.ok && snap.gps_time.v == 1700000000000ull);
    CHECK(std::fabs(snap.speed_mps.v - 12.5) < 1e-9 && snap.cruise_engaged.v && std::fabs(snap.cruise_set_mps.v - 13.0) < 1e-9);
    CHECK(snap.fuel_level.v == 78 && snap.range_m.v == 312000 && snap.low_fuel.ok && !snap.low_fuel.v);
    CHECK(snap.gear.v == (int)sm::GEAR_PARK && snap.parking_brake.v && snap.night.v && snap.driving_status.ok && snap.driving_status.v == 0);
    CHECK(snap.sats_in_use.v == 7 && snap.sats_in_view.v == 11);
    CHECK(snap.raw23.ok && snap.raw23.v.size() == 24 && snap.raw24.ok && snap.raw24.v.size() == 2);
    CHECK(find(snap.items23, "1.2.1") && find(snap.items23, "1.2.1")->i == 3175 && find(snap.items24, "1") && find(snap.items24, "1")->i == 0);
    CHECK(snap.lat.fresh(T + 1000, 2000) && !snap.lat.fresh(T + 5000, 2000));
    {   // merge: a later batch with only speed leaves everything else (and its timestamp) alone; the last of several samples wins; absent fields stay unset
        sm::SensorBatch b; b.add_speed_data()->set_speed_e3(1000); b.add_speed_data()->set_speed_e3(2000);
        vehicle::applyBatch(snap, b, T + 3000);
        CHECK(std::fabs(snap.speed_mps.v - 2.0) < 1e-9 && snap.speed_mps.at_ms == T + 3000);
        CHECK(snap.cruise_engaged.at_ms == T && snap.cruise_engaged.v);                   // cruise_engaged was not in this speed sample
        CHECK(snap.lat.at_ms == T && std::fabs(snap.lat.v - 37.7749) < 1e-9);
        CHECK(snap.now_ms == T + 3000);
    }
    {   // a fresh snapshot stays empty for types never sent
        vehicle::Snapshot e; sm::SensorBatch b; b.add_gear_data()->set_gear(sm::GEAR_DRIVE); vehicle::applyBatch(e, b, 5);
        CHECK(e.gear.ok && !e.lat.ok && !e.fuel_level.ok && !e.raw23.ok && e.items23.empty());
    }
    std::printf(fails ? "VEHICLE TEST FAILED (%d)\n" : "VEHICLE TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
