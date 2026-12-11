#include "common/native_pistol_pose.h"
#include "common/free_fingers.h"
// Hash pairs and parent chains observed in the native 107-bone player capture.
// Never infer finger identity from array ordering (left thumb precedes index;
// right thumb follows the little finger). Unknown rigs retain native fingers.
struct PistolGripPose {
    int left[15]{},right[15]{};fc2vr::presentation::Matrix local[15]{};bool valid=false,native=false;
};
static bool CapturePistolGrip(Bone* bones,int n,int leftHand,int rightHand,PistolGripPose& out) {
    using namespace fc2vr::presentation;
    if(n<=0 || n>512 || leftHand<0 || rightHand<0 || leftHand>=n || rightHand>=n) return false;
    auto read=[&](int i) { Matrix m;memcpy(m.data(),bones[i].model,64);m[3]=m[7]=m[11]=0;m[15]=1;return m; };
    Matrix inverse[2];if(!Inverse(read(leftHand),inverse[0]) || !Inverse(read(rightHand),inverse[1])) return false;
    PistolGripPose pose;
    if(!MatchPlayerFingers(bones,n,leftHand,0,pose.left)||!MatchPlayerFingers(bones,n,rightHand,1,pose.right))return false;
    Matrix relative[2][15];
    for(int finger=0;finger<15;++finger) {
        relative[0][finger]=Multiply(read(pose.left[finger]),inverse[0]);
        relative[1][finger]=Multiply(read(pose.right[finger]),inverse[1]);
        if(!detail::Affine(relative[0][finger]) || !detail::Affine(relative[1][finger]))return false;
        pose.local[finger]=MirrorFinger(relative[1][finger]);
        const auto position=[](const Matrix& m) { return Vec3{m[12],m[13],m[14]}; };
        if(finger%3==0) {
            const auto d=fc2vr::tracking::Subtract(position(relative[0][finger]),position(pose.local[finger]));
            if(fc2vr::tracking::DotProduct(d,d)>.002f*.002f) return false;
        } else {
            float lengths[2];
            for(int side=0;side<2;++side) {
                const auto d=fc2vr::tracking::Subtract(position(relative[side][finger]),position(relative[side][finger-1]));
                lengths[side]=std::sqrt(fc2vr::tracking::DotProduct(d,d));
            }
            if(lengths[0]<.005f || lengths[0]>.1f || std::fabs(lengths[0]-lengths[1])>.002f) return false;
        }
    }
    pose.valid=true;out=pose;return true;
}
static bool ApplyNativePistolGrip(const fc2vr::presentation::NativePistolPoses& poses,uint32_t key,
    const fc2vr::presentation::Matrix& mainHand,PistolGripPose& grip,fc2vr::presentation::Matrix& hand) {
    using namespace fc2vr::presentation;
    const auto* pose=poses.Find(key);
    if(!grip.valid || !pose || !NativePistolFits(*pose,grip.local)) return false;
    const auto placed=Multiply(pose->wrist,mainHand);
    if(!detail::Rigid(placed)) return false;
    for(unsigned f=0;f<15;++f) grip.local[f]=pose->fingers[f];
    hand=placed;grip.native=true;return true;
}
