#include "Decode.h"
#include <aap_protobuf/service/sensorsource/message/SensorBatch.pb.h>
#include <aap_protobuf/service/sensorsource/message/LocationData.pb.h>
#include <aap_protobuf/service/sensorsource/message/SpeedData.pb.h>
#include <aap_protobuf/service/sensorsource/message/FuelData.pb.h>
#include <aap_protobuf/service/sensorsource/message/GearData.pb.h>
#include <aap_protobuf/service/sensorsource/message/ParkingBrakeData.pb.h>
#include <aap_protobuf/service/sensorsource/message/NightModeData.pb.h>
#include <aap_protobuf/service/sensorsource/message/DrivingStatusData.pb.h>
#include <aap_protobuf/service/sensorsource/message/GpsSatellite.pb.h>
#include <google/protobuf/unknown_field_set.h>
#include <cstring>

namespace vehicle {
namespace sm = aap_protobuf::service::sensorsource::message;

namespace {
using google::protobuf::UnknownField;
using google::protobuf::UnknownFieldSet;
// First field n of the wanted wire type, or null. The Ford energy model is not in our protobuf library, so it is read with the generic wire-format walker.
const UnknownField* find(const UnknownFieldSet& s, int n, UnknownField::Type t) {
    for (int i = 0; i < s.field_count(); ++i) if (s.field(i).number() == n && s.field(i).type() == t) return &s.field(i);
    return nullptr;
}
bool child(const UnknownFieldSet& s, int n, UnknownFieldSet& out) { const UnknownField* f = find(s, n, UnknownField::TYPE_LENGTH_DELIMITED); return f && out.ParseFromString(f->length_delimited()); }
bool varint(const UnknownFieldSet& s, int n, uint64_t& out) { const UnknownField* f = find(s, n, UnknownField::TYPE_VARINT); if (f) out = f->varint(); return f; }
bool fixed32f(const UnknownFieldSet& s, int n, double& out) { const UnknownField* f = find(s, n, UnknownField::TYPE_FIXED32); if (!f) return false; const uint32_t b = f->fixed32(); float x; std::memcpy(&x, &b, 4); out = x; return true; }

// Sensor 23 is Google's "vehicle energy model v1.2" (maps.automotive.vehicle_energy_model, https://docs.partner.android.com/gas/integrate/maps/maps_ev/vem_reference;
// a copy of the .proto: github.com/kangrio/CarService-AOSP proto/energy_model.proto). VehicleInfo is field 1: 2 mass kg, 3 battery level Wh, 4 capacity Wh (both
// IntWithUncertainty: the mean is field 1), 6 reference air density kg/m3, 7 outside temp C, 8 pack temp C (optional). Fields 2-10 are consumption tables: unused.
void applyEnergyModel(Snapshot& s, const std::string& raw, int64_t now) {
    UnknownFieldSet top, u1, u3, u4, u2; uint64_t wh = 0, cap = 0; double rho = 0, temp = 0;
    if (!top.ParseFromString(raw) || !child(top, 1, u1)) return;
    const bool have_wh = child(u1, 3, u3) && varint(u3, 1, wh), have_cap = child(u1, 4, u4) && varint(u4, 1, cap);
    if (have_wh) s.batt_wh.set((double)wh, now);
    if (have_cap) s.batt_cap_wh.set((double)cap, now);
    if (have_wh && have_cap && cap > 0) s.batt_pct.set(100.0 * (double)wh / (double)cap, now);
    if (fixed32f(u1, 6, rho)) s.air_density.set(rho, now);
    if (fixed32f(u1, 7, temp)) s.ext_temp_c.set(temp, now);
}
}  // namespace

void applyBatch(Snapshot& s, const sm::SensorBatch& b, int64_t now) {
    s.now_ms = now;
    if (b.speed_data_size()) {
        const auto& d = b.speed_data(b.speed_data_size() - 1);
        if (d.has_speed_e3()) s.speed_mps.set(d.speed_e3() / 1000.0, now);
        if (d.has_cruise_engaged()) s.cruise_engaged.set(d.cruise_engaged(), now);
        if (d.has_cruise_set_speed()) s.cruise_set_mps.set(d.cruise_set_speed() / 1000.0, now);
    }
    if (b.gear_data_size()) s.gear.set((int)b.gear_data(b.gear_data_size() - 1).gear(), now);
    if (b.parking_brake_data_size()) s.parking_brake.set(b.parking_brake_data(b.parking_brake_data_size() - 1).parking_brake(), now);
    if (b.night_mode_data_size()) s.night.set(b.night_mode_data(b.night_mode_data_size() - 1).night_mode(), now);
    if (b.driving_status_data_size()) s.driving_status.set((int)b.driving_status_data(b.driving_status_data_size() - 1).status(), now);
    if (b.fuel_data_size()) {
        const auto& d = b.fuel_data(b.fuel_data_size() - 1);
        if (d.has_fuel_level()) s.fuel_level.set((double)d.fuel_level(), now);
        if (d.has_range()) s.range_m.set((double)d.range(), now);
        if (d.has_low_fuel_warning()) s.low_fuel.set(d.low_fuel_warning(), now);
    }
    if (b.location_data_size()) {
        const auto& d = b.location_data(b.location_data_size() - 1);
        if (d.has_latitude_e7()) s.lat.set(d.latitude_e7() / 1e7, now);
        if (d.has_longitude_e7()) s.lon.set(d.longitude_e7() / 1e7, now);
        if (d.has_altitude_e2()) s.alt_m.set(d.altitude_e2() / 100.0, now);
        if (d.has_accuracy_e3()) s.accuracy_m.set(d.accuracy_e3() / 1000.0, now);
        if (d.has_speed_e3()) s.loc_speed_mps.set(d.speed_e3() / 1000.0, now);
        if (d.has_bearing_e6()) s.bearing_deg.set(d.bearing_e6() / 1e6, now);
        if (d.has_timestamp()) s.gps_time.set(d.timestamp(), now);
    }
    if (b.gps_satellite_data_size()) {
        const auto& d = b.gps_satellite_data(b.gps_satellite_data_size() - 1);
        if (d.has_number_in_use()) s.sats_in_use.set(d.number_in_use(), now);
        if (d.has_number_in_view()) s.sats_in_view.set(d.number_in_view(), now);
    }
    // sensor data our protobuf library has no schema for (types 23 and 24 on a Lightning): keep the bytes
    const auto& uf = b.unknown_fields();
    for (int u = 0; u < uf.field_count(); ++u) {
        const auto& f = uf.field(u);
        if (f.type() != google::protobuf::UnknownField::TYPE_LENGTH_DELIMITED) continue;
        if (f.number() == 23) { s.raw23.set(f.length_delimited(), now); applyEnergyModel(s, f.length_delimited(), now); }
        else if (f.number() == 24) { s.raw24.set(f.length_delimited(), now); }
    }
}

}  // namespace vehicle
