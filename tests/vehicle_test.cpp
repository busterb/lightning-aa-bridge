// vehicle::applyBatch (SensorBatch -> Snapshot). No hardware, no truck: the 23/24 fixtures are bytes copied from a real truck session's log (first 24 bytes,
// cut off by the logger) and bytes built here.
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
#include "../src/vehicle/Merge.h"
namespace sm = aap_protobuf::service::sensorsource::message;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::string hex(const char* h) { std::string o; for (; h[0] && h[1]; h += 2) { unsigned v; std::sscanf(h, "%2x", &v); o += (char)v; } return o; }

int main() {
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
        b.mutable_unknown_fields()->AddLengthDelimited(23, hex("0a1b120308e7181a0408d6ba05220408cddb05350681a53f3d00005841"));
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
    CHECK(snap.raw23.ok && snap.raw23.v.size() == 29 && snap.raw24.ok && snap.raw24.v.size() == 2);
    CHECK(snap.batt_wh.ok && snap.batt_wh.v == 89430 && snap.batt_cap_wh.v == 93645 && std::fabs(snap.batt_pct.v - 95.50) < 0.01 && std::fabs(snap.ext_temp_c.v - 13.5) < 1e-6 && std::fabs(snap.air_density.v - 1.293) < 0.001);   // the Lightning's energy model: Wh level, Wh capacity, outside C, air density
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
        CHECK(e.gear.ok && !e.lat.ok && !e.fuel_level.ok && !e.raw23.ok);
    }
    {   // withVehicle: gaps in the OBD snapshot are filled from the truck's sensor data; fresh OBD values win
        vehicle::Snapshot v; v.batt_wh.set(89430, 1000); v.batt_pct.set(95.5, 1000); v.ext_temp_c.set(13.5, 1000); v.speed_mps.set(3, 1000);
        obd::Snapshot o; o.now_ms = 2000; const obd::Snapshot m = vehicle::withVehicle(o, &v);
        CHECK(m.soc.ok && std::fabs(m.soc.v - 95.5) < 1e-9 && std::fabs(m.energy_kwh.v - 89.43) < 1e-9 && m.t_ext.v == 13.5 && m.vehicle_awake);
        o.soc.v = 50; o.soc.at_ms = 1900; o.soc.ok = true; CHECK(vehicle::withVehicle(o, &v).soc.v == 50);             // OBD fresh: OBD wins
        o.now_ms = 200000; o.soc.ok = false; const obd::Snapshot old = vehicle::withVehicle(o, &v); CHECK(!old.soc.ok && !old.vehicle_awake);   // truck data 199 s old: not used
        CHECK(!vehicle::withVehicle(o, nullptr).soc.ok);
    }
    std::printf(fails ? "VEHICLE TEST FAILED (%d)\n" : "VEHICLE TEST PASSED (ALL PASSED)\n", fails);
    return fails ? 1 : 0;
}
