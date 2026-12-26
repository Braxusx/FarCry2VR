#pragma once
#include <cstdint>

namespace fc2vr::input {
// A scripted door crosses between default and walking briefing controls.
// Only the continuous movement axis may cross that boundary.
enum class WalkContext { Other, Outside, Inside, Seat, Animation };
struct WalkResume {
    WalkContext origin=WalkContext::Other;
    std::uint64_t hand=0;
    bool animation=false;

    bool Update(WalkContext context, std::uint64_t generation, bool current, bool waiting) {
        using C=WalkContext;
        if(!current || context==C::Other) { *this={}; return false; }
        if(hand!=generation) *this={};
        if(context==C::Animation) {
            // Only ignore a gate created by entering this animation. Earlier
            // settings, menu and tracking gates still require neutral input.
            if(waiting && !animation) *this={};
            animation=true;
            return false;
        }
        const bool door=animation && ((origin==C::Inside && context==C::Outside)
                                  || (origin==C::Outside && context==C::Inside));
        const bool exit=origin==C::Seat && context==C::Outside;
        const bool resume=(door || exit) && (animation || !waiting);
        origin=(!waiting || resume) ? context : C::Other;
        hand=generation;
        animation=false;
        return resume;
    }
};
}
