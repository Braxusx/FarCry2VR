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

// Marty, yellow sedan. Controller positions and rest radius from the
// recorded drive. Vary just the animated rim, which wasn't sampled every
// frame. The bump goes out on one grip and returns on the opposite grip.
static void SwitchHandsOnBump(float bump) {
    Steering steering;
    Input in=sample(1,0,0,0);
    const Vec3 center{-.173f,1.249f,-.347f};
    in.rim.radius=.204f;
    in.rim.right=RimUnit({.345f,0,-.216f});
    in.rim.up={0,1,0};
    in.rim.normal=RimCross(in.rim.right,in.rim.up);
    in.fullLockDegrees=45;
    unsigned frame=0;
    auto step=[&](unsigned mask,float shift,float lift) {
        in.sequence=++frame;in.seconds=frame/90.;
        in.rim.center=Add(center,Scale(in.rim.up,shift));
        in.hand[0]={-.344f,1.224f,-.239f};
        in.hand[1]={.001f,1.274f+lift,-.455f};
        for(int i=0;i<2;++i) in.squeeze[i]=(mask&(1u<<i))?1.f:0.f;
        const auto out=steering.Update(in);
        assert((unsigned(out.held[0]) | (unsigned(out.held[1])<<1))==mask);
        return out;
    };
    step(0,0,0);step(3,0,0);
    float peak=0;
    for(int i=0;i<=90;++i) {
        const auto turn=step(2,bump*i/90.f,.021f*(1-std::abs(i-45)/45.f));
        if(i==45) peak=turn.degrees;
    }
    step(3,bump,0);
    for(int i=90;i>=0;--i) step(1,bump*i/90.f,0);
    auto end=step(3,0,0);
    std::fprintf(stderr,"sedan bump %.3f m, lifted %.2f deg, returned %.2f deg (axis %.3f)\n",
        bump,peak,end.degrees,end.axis);
    assert(std::fabs(end.degrees)<.01f && end.axis==0);
    assert(peak<-4.f && peak>-7.f);
}

int main() {
    for(float bump:{0.f,-.12f,.12f}) SwitchHandsOnBump(bump);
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
    for(int good : {0,1}) for(float sign : {-1.f,1.f}) {
        Steering wheel;
        auto step=[&](unsigned frame,float degrees,unsigned offArc,unsigned grips=3) {
            auto in=sample(frame,sign*degrees,grips,good);
            for(int side=0;side<2;++side)
                if(offArc & (1u<<side)) in.hand[side].z=.27f;
            const auto out=wheel.Update(in);
            assert((unsigned(out.held[0]) | (unsigned(out.held[1])<<1))==grips);
            return sign*out.degrees;
        };
        const unsigned displaced=1u<<(1-good);
        assert(step(1,0,0,0)==0.f && step(2,0,0)==0.f);
        for(unsigned frame=3;frame<=11;++frame) {
            const float degrees=3.f*(frame-2);
            const bool bump=frame>=4 && frame<9;
            assert(std::fabs(step(frame,degrees,bump?displaced:0)-degrees)<.001f);
        }
        // No valid contacts means no turn. Returning at a new angle must
        // not apply the missing motion, even if only one contact returns.
        assert(std::fabs(step(12,40,3)-27.f)<.001f);
        assert(std::fabs(step(13,60,displaced)-27.f)<.001f);
        assert(std::fabs(step(14,57,0)-24.f)<.001f);
        assert(std::fabs(step(15,54,displaced,1u<<good)-21.f)<.001f);
        assert(step(16,54,0,0)==0.f);
    }
    std::puts("Rim steering follows the continuing grip through joins, bumps, releases and reversals.");
}
