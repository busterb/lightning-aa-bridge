#pragma once
// The OBD snapshot with its gaps filled from what the truck itself reports on the Android Auto sensor channel, so the Energy page and the trip log still work
// (battery %, energy remaining, outside temperature, "the truck is awake") when no OBD adapter is connected. OBD values that are fresh always win.
#include "../obd/Obd.h"
#include "VehicleSnapshot.h"

namespace vehicle {
inline obd::Snapshot withVehicle(const obd::Snapshot& s, const Snapshot* v) {
    obd::Snapshot o = s; if (!v) return o;
    const int64_t now = s.now_ms; const int age = 60000;
    auto fill = [&](obd::Field& f, const Val<double>& x, double scale) { if (!f.fresh(now, age) && x.fresh(now, age)) { f.v = x.v * scale; f.at_ms = now; f.ok = true; } };
    fill(o.soc, v->batt_pct, 1.0); fill(o.energy_kwh, v->batt_wh, 0.001); fill(o.t_ext, v->ext_temp_c, 1.0);
    if (!o.vehicle_awake && (v->speed_mps.fresh(now, 5000) || v->batt_wh.fresh(now, age))) o.vehicle_awake = true;     // sensor data is flowing: the truck is up
    return o;
}
}  // namespace vehicle
