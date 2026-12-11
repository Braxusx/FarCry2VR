#pragma once
#include <cmath>
#include <cstdint>
#include "common/scope_reticle.h"
#include "physical_scope_draw.h"
namespace fc2vr::physical_scope {
inline physical_scope_draw::ReticleView Reticle(uint32_t profileKey) {
    static constexpr auto vertices=[] {
        std::array<physical_scope_draw::ReticleVertex,Crosshair.size()> data{};
        for(size_t i=0;i<data.size();++i) {
            data[i].position[0]=Crosshair[i].x;data[i].position[1]=Crosshair[i].y;
            data[i].color[3]=1.f;
        }
        return data;
    }();
    physical_scope_draw::ReticleView result{};
    result.runCount=1;
    if(profileKey==0x754de9d0u) {
        // Generate the AR-16 dot once in collimated sight space.
        static const auto dot=[] {
            constexpr unsigned sides=12;
            std::array<physical_scope_draw::ReticleVertex,3*sides> data{};
            for(unsigned i=0;i<sides;++i) {
                for(unsigned j=0;j<3;++j) {
                    auto& v=data[3*i+j];
                    v.color[1]=v.color[3]=1;
                    if(j) {
                        const float angle=6.2831853f*(i+j-1)/sides;
                        v.position[0]=.023f*std::cos(angle);
                        v.position[1]=.023f*std::sin(angle);
                    }
                }
            }
            return data;
        }();
        result.key=2;
        result.runs[0]={dot.data(),unsigned(dot.size()),false};
        return result;
    }
    result.key=1;
    result.runs[0]={vertices.data(),unsigned(vertices.size()),false};
    return result;
}
}
