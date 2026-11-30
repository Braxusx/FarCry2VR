#pragma once
#include <algorithm>
#include <cmath>

namespace fc2vr::frame_pacing {
struct Clock {
    double debt=0;
    bool recovering=false;

    // Keep the normal display-period step around a steady cadence. If the
    // accumulated phase error becomes large, follow measured time and pay
    // back at most 0.3 ms per frame until the two clocks agree again.
    bool Step(double raw,double period,double& result) {
        constexpr double limit=0.0003;
        result=raw;
        if (!std::isfinite(raw) || !std::isfinite(period) || raw<=0 || raw>0.25
            || period<0.004 || period>0.05) {
            *this={};
            return false;
        }
        const double periods=(std::max)(1.0,std::floor(raw/period+0.5));
        const double nominal=periods*period;
        if (std::fabs(raw-nominal)>0.3*period) {
            *this={};
            return false;
        }
        if (std::fabs(debt+(raw-nominal))>0.030) recovering=true;
        const double base=recovering ? raw : nominal;
        debt+=raw-base;
        const double repayment=std::clamp(recovering ? debt : 0.05*debt,-limit,limit);
        debt-=repayment;
        result=base+repayment;
        if (recovering && debt==0) recovering=false;
        return true;
    }
};
}
