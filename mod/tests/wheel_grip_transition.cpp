#include "../src/common/motion_steering.h"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace fc2vr::wheel;

static Input sample(unsigned frame, float degrees, unsigned grips, int firstHand) {
    Input in{};
    in.allowed = in.headTracked = in.useRim = true;
    in.tracked[0] = in.tracked[1] = true;
    in.generation = in.handGeneration[0] = in.handGeneration[1] = 1;
    in.seconds = frame / 90.0;
    in.sequence = frame;
    in.rim.right = {1,0,0};
    in.rim.up = {0,1,0};
    in.rim.normal = {0,0,1};
    in.rim.radius = .20f;
    for (int side = 0; side < 2; ++side) {
        const float rest = side ? 0.f : 180.f;
        // Pick up the second hand well away from its initial resting point.
        const float offset = side == firstHand || frame < 4 ? 0.f : 35.f;
        const float phase = (rest + offset - degrees) * .01745329252f;
        in.rim.nativePhase[side] = rest * .01745329252f;
        in.hand[side] = {.2f * std::cos(phase), .2f * std::sin(phase), 0};
        in.squeeze[side] = (grips & (1u << side)) ? 1.f : 0.f;
    }
    return in;
}

int main() {
    for (int firstHand : {0,1}) for (float sign : {-1.f,1.f}) {
        const unsigned first = 1u << firstHand;
        const unsigned second = 3u ^ first;
        Steering wheel;
        auto check = [&](unsigned frame, float degrees, unsigned grips) {
            const auto out = wheel.Update(sample(frame, sign * degrees, grips, firstHand));
            assert(out.engaged == (grips != 0));
            assert((unsigned(out.held[0]) | (unsigned(out.held[1]) << 1)) == grips);
            assert(std::fabs(out.degrees - sign * degrees) < .001f);
        };
        check(1,0,0);
        check(2,0,first);
        check(3,3,first);
        check(4,6,3);       // second hand joins while the first continues turning
        check(5,9,3);
        check(6,12,second); // first hand releases while the second continues turning
        check(7,8,second);  // immediate reversal
        check(8,4,3);
        check(9,0,first);
        check(10,0,0);
    }
    std::puts("Rim steering follows the continuing grip through joins, releases and reversals.");
}
