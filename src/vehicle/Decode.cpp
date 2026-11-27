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
#include "Type23.h"

namespace vehicle {
namespace sm = aap_protobuf::service::sensorsource::message;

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
    // sensor data our protobuf library has no schema for (types 23 and 24 on a Lightning): keep the bytes and what the walker finds
    const auto& uf = b.unknown_fields();
    for (int u = 0; u < uf.field_count(); ++u) {
        const auto& f = uf.field(u);
        if (f.type() != google::protobuf::UnknownField::TYPE_LENGTH_DELIMITED) continue;
        if (f.number() == 23) { s.raw23.set(f.length_delimited(), now); s.items23 = walkProtobuf(f.length_delimited()); }
        else if (f.number() == 24) { s.raw24.set(f.length_delimited(), now); s.items24 = walkProtobuf(f.length_delimited()); }
    }
}

}  // namespace vehicle
