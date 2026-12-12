#include "../src/common/handedness.h"
#include "../src/common/stowed_graphics.h"
#include "../src/common/late_pose.h"
#include "../src/common/body_gear.h"
#include "../src/common/vr_tutorial.h"
#include "../src/common/wheel_pose.h"
#include <cassert>
#include <cmath>

int main() {
    using namespace fc2vr;
    struct Sample { int grip,trigger,tracking,stick,stickClick,btn1,btn2,menu; };
    const Sample hands[]={{1,2,3,4,5,6,7,8},{11,12,13,14,15,16,17,18}};
    for(bool left:{false,true}) for(int role:{0,1}) {
        const auto actual=handedness::ForRole(hands,role,left);
        const auto& controller=hands[role^int(left)];
        assert(actual.grip==controller.grip && actual.trigger==controller.trigger && actual.tracking==controller.tracking);
        assert(actual.stick==hands[role].stick && actual.stickClick==hands[role].stickClick);
        assert(actual.btn1==hands[role].btn1 && actual.btn2==hands[role].btn2 && actual.menu==hands[role].menu);
    }
    stowed_graphics::Publish({123,456});
    assert(stowed_graphics::Contains(reinterpret_cast<void*>(456)) && !stowed_graphics::Contains(nullptr));
    stowed_graphics::Publish({123});
    assert(!stowed_graphics::Contains(reinterpret_cast<void*>(456)));
    stowed_graphics::Publish({});
    using namespace presentation;
    // The right edge of a readable map meets the reflected grip on the right
    // controller. A wrist turn carries both corners and preserves front winding.
    auto trackedWrist=Identity();trackedWrist[0]=0;trackedWrist[1]=1;trackedWrist[4]=-1;trackedWrist[5]=0;trackedWrist[12]=.4f;trackedWrist[13]=.2f;
    const auto swapEdge=GripReflection({.15f,0,0},{1,0,0});
    const auto socket=Multiply(Multiply(swapEdge,trackedWrist),GripReflection({.4f,.2f,0},{0,1,0}));
    assert(detail::Rigid(socket) && std::fabs(socket[13]+.1f)<.0001f);
    assert(std::fabs(.3f*socket[1]+socket[13]-trackedWrist[13])<.0001f && socket[10]>.99f);
    // A grip at the usual right-hand spoke has a half-turn role offset when
    // left-handed. Its actual right-hand wheel animation needs almost no turn.
    assert(std::fabs(AnatomicalWheelAngle(3.02f,-3.01f,.13f,0.f)+.12f)<.0001f);
    assert(std::fabs(AnatomicalWheelAngle(3.05f,.13f,-3.01f,0.f)+.0931853f)<.0001f);
    const Vec3 pivot{3,7,-4},lateral{.6f,0,.8f};
    auto joint=Identity();joint[12]=3.1f;joint[13]=7.3f;joint[14]=-4.2f;
    const auto other=MirrorSkinJoint(joint,pivot,lateral);
    assert(detail::Rigid(other));
    const auto twice=MirrorSkinJoint(other,pivot,lateral);
    for(unsigned i=0;i<16;++i)assert(std::fabs(twice[i]-joint[i])<.00001f);
    joint[12]=pivot.x;joint[13]=pivot.y;joint[14]=pivot.z;
    const auto wrist=MirrorSkinJoint(joint,pivot,lateral);
    assert(wrist[12]==pivot.x && wrist[13]==pivot.y && wrist[14]==pivot.z);
    body_gear::Space gear;gear.chest=Identity();
    const holsters::Point saved{-.32f,-.42f,.11f};
    const auto right=gear.Place(saved);
    gear.leftHanded=true;
    const auto left=gear.Place(saved);
    assert(right.center.right==-left.center.right && right.world[14]==-left.world[14]);
    assert(right.world[12]==left.world[12] && right.world[13]==left.world[13]);
    gear.leftHanded=false;
    assert(gear.Place(saved).world==right.world);
    const std::wstring input=L"Right grip, left hand, right stick, Menu on your left controller.";
    assert(tutorial::HandedText(input,false)==input);
    assert(tutorial::HandedText(input,true)==L"Left grip, right hand, right stick, Menu on your left controller.");
}
