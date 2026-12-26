#pragma once
#include "free_fingers.h"

namespace fc2vr::presentation::tiller {
// Trace11 rig 3222b9e6, part 8. The pivot is in the rider's reference
// frame (right, up, back). Grip centre and shaft length are estimated.
inline bool Pose(const FingerPose& sample, const tracking::GameBasis& game,float degrees,
                 Matrix& wrist,FingerPose& closed) {
    using namespace finger_detail;
    if(!Fits(sample) || !std::isfinite(degrees) || std::fabs(degrees)>20)return false;
    const HandAxes axes(sample);
    if(Length(axes.palm)<.99f)return false;
    const auto normal=Cross(axes.forward,axes.thumbSide);
    const float a=degrees*.01745329252f,c=std::cos(a),s=std::sin(a);
    // Estimated from the opposite glove offsets at full pull and push.
    // Keep the neutral palm fixed and swivel the entire hinge frame.
    constexpr float sn=.17364818f, cs=.98480775f;
    const auto up=game.Direction({-sn*s,c,cs*s});
    const auto ahead=game.Direction({sn*c,s,-cs*c});
    const auto right=game.Direction({cs,0,sn});
    auto rotate=[&](Vec3 v){
        return Add(Scale(up,-DotProduct(v,normal)),Add(Scale(right,DotProduct(v,axes.thumbSide)),Scale(ahead,DotProduct(v,axes.forward))));
    };
    closed=sample;
    const auto knuckles=Scale(Add(Position(sample[0]),Position(sample[9])),.5f);
    // Left palm down, thumb to the right. Drape fingers over the far edge.
    for(unsigned i=0;i<12;i+=3) {
        if(!AimDigit(closed,i,Add(Scale(axes.forward,.84f),Scale(normal,.54f)),
            Add(Scale(axes.forward,.08f),Scale(normal,.997f))))return false;
    }
    const auto thumb=Add(Add(knuckles,Scale(normal,.036f)),Add(Scale(axes.forward,-.010f),Scale(axes.thumbSide,.040f)));
    if(!AimTip(closed,12,thumb,axes.thumbSide))return false;
    // Final overhand calibration in the moving bar frame. The saved 18 mm
    // left trim adds to the original 46 mm left offset. Steering is independent.
    const auto grip=Add(game.Position({-.232f,-.864f,-.455f}),
        Add(Scale(up,.564f),Add(Scale(right,-.064f),Scale(ahead,-.048f))));
    const auto palm=Add(Subtract(knuckles,Scale(axes.forward,.018f)),Scale(normal,.020f));
    const Vec3 rows[]={rotate({1,0,0}),rotate({0,1,0}),rotate({0,0,1}),Subtract(grip,rotate(palm))};
    wrist={};wrist[15]=1;
    for(int i=0;i<4;i++){wrist[4*i]=rows[i].x;wrist[4*i+1]=rows[i].y;wrist[4*i+2]=rows[i].z;}
    return detail::Rigid(wrist) && Fits(closed);
}
}
