// Rolling Wh/mi history for the Energy page (like Tesla's energy graph): one bar per half mile driven, the last 30 miles, plus a 30 s "instant" value.
// Fed once a second with the speed and the pack power; independent of trips (it runs whenever the truck moves). The energy comes ONLY from the pack power the
// OBD adapter delivers: the truck's own battery-energy sensor (AA type 23) is a latched estimate that jumps on braking (+0.9 kWh slowing from 64 mph, more than
// the kinetic energy there is) and does not fall under load, so differencing it gave nothing but negative bars. No adapter = no data (have stays false).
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
        bool have = false;                              // pack power has been seen: without it the Wh/mi display says "No data"
    };

    // pack_kw: positive = discharge (NAN when not fresh). Call with one snapshot per second.
    void tick(int64_t now_ms, double speed_mps, double pack_kw) {
        const double dt = last_ms_ ? (now_ms - last_ms_) / 1000.0 : 0;
        last_ms_ = now_ms;
        if (std::isnan(pack_kw)) return;                                                 // no power reading: nothing is attributed (never guessed)
        have_ = true;
        const double wh = pack_kw * dt / 3.6;                                            // kW * s -> Wh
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
        View v; v.have = have_; v.bars.assign(bars_.begin(), bars_.end());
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
    int64_t last_ms_ = 0; bool have_ = false;
};

}  // namespace trip
