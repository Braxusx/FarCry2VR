#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::input {
struct VehicleGripInput {
    std::uint64_t now=0,generation=0,handGeneration[2]{};
    int seat=0;
    bool allowed=false,current=false,wheelClaimed=false;
    float left=0,right=0;
};
struct VehicleGripOutput { bool use=false,pressed=false; };
// Release-to-use disambiguates a lone left squeeze from acquiring the wheel.
// A wheel/seat-change claim consumes the complete grip cycle, including its
// release. Require neutral after entering, tracking changes and UI transitions.
class VehicleGripUse {
    std::uint64_t generation=0,hands[2]{},until=0;
    int seat=0;
    bool armed=false,down=false;
public:
    void Reset() { *this=VehicleGripUse{}; }
    VehicleGripOutput Update(const VehicleGripInput& in) {
        if(!in.allowed || !in.current || in.seat<1 || in.seat>2
            || !std::isfinite(in.left) || !std::isfinite(in.right)) { Reset();return {}; }
        if(seat!=in.seat || generation!=in.generation || hands[0]!=in.handGeneration[0] || hands[1]!=in.handGeneration[1]) {
            Reset();seat=in.seat;generation=in.generation;
            hands[0]=in.handGeneration[0];hands[1]=in.handGeneration[1];
        }
        if(in.wheelClaimed || in.right>.35f) { armed=down=false;until=0;return {}; }
        if(until>in.now) return {true,false};
        until=0;
        if(in.left<=.35f) {
            if(down && armed) { down=armed=false;until=in.now+120;return {true,true}; }
            armed=true;down=false;
        } else if(in.left>.6f && armed) down=true;
        return {};
    }
};
}
