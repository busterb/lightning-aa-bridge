#pragma once
// SensorBatch (what the truck sends on the sensor channel) -> vehicle::Snapshot. Pure: no I/O, the caller supplies the clock. A batch may hold several samples
// of a type; the last one wins. Fields absent from the batch keep their previous value and timestamp.
#include <cstdint>
#include "VehicleSnapshot.h"

namespace aap_protobuf { namespace service { namespace sensorsource { namespace message { class SensorBatch; } } } }

namespace vehicle {
void applyBatch(Snapshot& s, const aap_protobuf::service::sensorsource::message::SensorBatch& b, int64_t now_ms);
}
