// Rolling Wh/mi history for the Energy page (like Tesla's energy graph): one bar per half mile driven, the last 30 miles, plus a 30 s "instant" value.
// Fed once a second with the speed and the energy; independent of trips (it runs whenever the truck moves). Energy comes from the pack power when the OBD
// adapter delivers it, else from the drop in the battery energy (the truck's own sensor data), so it works without an adapter. Unknown stays unknown (NaN).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

namespace trip {

class Consumption {
public:
    static constexpr double kBarM = 804.672;            // half a mile per bar
    static constexpr size_t kBars = 60;                 // 30 miles
    struct View {
        std::vector<float> bars;                        // oldest first, Wh per mile (negative = net regen over that half mile)
        double inst = NAN;                              // Wh/mi over the last 30 s (NAN while stopped)
        double avg5 = NAN, avg15 = NAN, avg30 = NAN;    // Wh/mi over the last 5 / 15 / 30 miles (as far back as there are bars)
        bool have = false;
    };

    // pack_kw: positive = discharge (NAN when not fresh). energy_kwh: energy left in the pack (NAN when not fresh). Call with one snapshot per second.
    void tick(int64_t now_ms, double speed_mps, double pack_kw, double energy_kwh) {
        const double dt = last_ms_ ? (now_ms - last_ms_) / 1000.0 : 0;
        last_ms_ = now_ms;
        double wh = 0;
        if (!std::isnan(pack_kw)) wh = pack_kw * dt / 3.6;                               // kW * s -> Wh
        else if (!std::isnan(energy_kwh) && !std::isnan(last_kwh_)) {
            const double d = (last_kwh_ - energy_kwh) * 1000.0;                          // the pack lost this much
            if (std::fabs(d) < 3000) wh = d;                                             // a jump of kWh in a second is a re-calibration, not driving
        }
        last_kwh_ = energy_kwh;
        if (dt <= 0 || dt > 5) return;                                                   // first sample or a gap: nothing is attributed
        if (!(speed_mps >= 0.5)) { win_.clear(); win_m_ = win_wh_ = 0; return; }         // standing still: the heater and lights are not "per mile", and "now" is unknown
        const double m = speed_mps * dt;
        win_.push_back({m, wh}); win_m_ += m; win_wh_ += wh;
        while (win_.size() > 30) { win_m_ -= win_.front().m; win_wh_ -= win_.front().wh; win_.pop_front(); }
        cur_m_ += m; cur_wh_ += wh;
        if (cur_m_ >= kBarM) {                                                           // a bar is complete
            bars_.push_back((float)(cur_wh_ / (cur_m_ / 1609.344)));
            if (bars_.size() > kBars) bars_.pop_front();
            cur_m_ = cur_wh_ = 0;
        }
    }

    View view() const {
        View v; v.have = true; v.bars.assign(bars_.begin(), bars_.end());
        if (win_m_ >= 5.0) v.inst = win_wh_ / (win_m_ / 1609.344);
        v.avg5 = avg(10); v.avg15 = avg(30); v.avg30 = avg(60);
        return v;
    }

private:
    double avg(size_t n) const {
        if (bars_.empty()) return NAN;
        double s = 0; size_t k = std::min(n, bars_.size());
        for (size_t i = bars_.size() - k; i < bars_.size(); ++i) s += bars_[i];
        return s / (double)k;
    }
    struct S { double m, wh; };
    std::deque<S> win_; double win_m_ = 0, win_wh_ = 0;
    std::deque<float> bars_; double cur_m_ = 0, cur_wh_ = 0;
    int64_t last_ms_ = 0; double last_kwh_ = NAN;
};

}  // namespace trip
