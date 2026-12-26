// Local skin only. Native animation, cameras, weapon sockets and the skeleton
// used by the game remain untouched. Both eyes use the same worker result.
namespace comfort_skin {
struct Pose {
    Bone* worker=nullptr;
    unsigned count=0;
    std::bitset<512> body;
    fc2vr::prone::Joint clothing[512]{};
    bool low=false;
    M4 model[512];
    bool hidden=false;
    DWORD tick=0;
};
static Pose published;
static std::atomic<Bone*> owner{nullptr};

static bool Flatten(Pose& pose,const Bone* bones,const M4* animated,const M4* tracked,
                    const M4& root,const M4& inverse,const Frame& f,const float* origin) {
    using namespace fc2vr::tracking;
    static constexpr uint32_t keys[2][3]={{0x04B99707,0xA5B4F2B2,0x40600D01},
                                          {0x33587094,0x9C689159,0x79BC6EEA}};
    int leg[2][3];
    M4 joint[2][3];
    for(int s=0;s<2;++s) for(int j=0;j<3;++j) {
        int id=-1;
        for(unsigned i=0;i<pose.count;++i) if(bones[i].hash==keys[s][j]) {id=int(i);break;}
        if(id<0 || !pose.body[id] || (j && bones[id].parent!=leg[s][j-1])) return false;
        leg[s][j]=id;
        joint[s][j]=Mul(MountBone(bones[id]),root);
    }
    auto point=[](const M4& a){return Read3(a.m[3]);};
    auto middle=[&](const M4& a,const M4& b){return Scale(Add(point(a),point(b)),.5f);};
    const int left=g_slot[18],right=g_slot[14];
    const auto shoulders=middle(tracked[left],tracked[right]);
    const auto upright=middle(animated[left],animated[right]);
    const auto pelvis=middle(joint[0][0],joint[1][0]);
    Vec3 forward{},lateral{};
    if(!HeadFacing(f.game.Direction(fc2vr::body_yaw::TorsoForward(
        f.bodyHeadingValid,f.TorsoYaw(),f.headF)),forward,lateral))return false;
    const float length=fc2vr::walking::Length(Subtract(upright,pelvis));
    if(!(length>.22f && length<.95f) || !fc2vr::walking::Finite(shoulders))return false;
    // Rotate from hips-down to hips-back about the actual IK shoulder line.
    auto target=Subtract(shoulders,Scale(forward,length));
    target.z-=.065f;
    const auto pivot=Translate(upright.x,upright.y,upright.z);
    const auto body=Mul(Translate(-upright.x,-upright.y,-upright.z),
        AimSegment(pivot,&upright.x,&pelvis.x,&shoulders.x,&target.x));
    static thread_local Vec3 previous{};
    static thread_local float phase=0;
    const auto position=Add(point(root),Read3(origin));
    static thread_local unsigned crawlRevision=0;
    if(PoseChanged(crawlRevision)) { previous=position;phase=0; }
    const auto travel=Subtract(position,previous);
    previous=position;
    const float distance=std::hypot(travel.x,travel.y);
    if(distance<.15f) phase=std::fmod(phase+distance*6.28f,6.283185f);
    M4 limb[2][2];
    for(int s=0;s<2;++s) {
        const float stroke=.5f+.5f*std::sin(phase)*(s?1.f:-1.f);
        const auto hip=point(Mul(joint[s][0],body));
        auto outward=Scale(lateral,DotProduct(Subtract(hip,target),lateral)>0?1.f:-1.f);
        Vec3 start=hip;
        for(int j=0;j<2;++j) {
            const auto& old=joint[s][j];
            const auto& child=joint[s][j+1];
            const float size=fc2vr::walking::Length(Subtract(point(child),point(old)));
            if(!(size>.18f && size<.7f))return false;
            const float spread=j ? -.38f*stroke : .12f+.48f*stroke;
            const float lift=j ? .10f+.12f*stroke : -.08f;
            auto direction=Add(Scale(forward,-std::sqrt(1-spread*spread-lift*lift)),Scale(outward,spread));
            direction.z+=lift;
            const auto end=Add(start,Scale(direction,size));
            M4 inv;
            if(!Inv(old,inv))return false;
            limb[s][j]=Mul(inv,AimSegment(old,old.m[3],child.m[3],&start.x,&end.x));
            start=end;
        }
    }
    for(unsigned i=0;i<pose.count;++i) if(pose.body[i]) {
        const M4* delta=&body;
        for(int b=int(i),g=0;b>=0 && unsigned(b)<pose.count && g<64;b=bones[b].parent,++g) {
            for(int s=0;s<2;++s) for(int j=0;j<2;++j) if(b==leg[s][j])delta=&limb[s][j];
            if(delta!=&body)break;
        }
        pose.model[i]=Mul(Mul(Mul(MountBone(bones[i]),root),*delta),inverse);
    }
    return true;
}

static void Prepare(Bone* worker,Bone* bones,int n,const M4* animated,const M4* tracked,
                    const M4& root,const M4& inverse,const Frame& f,const float* origin) {
    const bool hide=fc2vr::prone::hideBody;
    const bool low=fc2vr::prone::Active();
    if(!hide && !low) {if(owner.load())owner=nullptr;return;}
    if(!worker || g_slot[18]<0 || g_slot[18]>=n || g_slot[14]<0 || g_slot[14]>=n
        || !g_armMask[g_slot[18]] || !g_armMask[g_slot[14]]) {
        owner=nullptr;return;
    }
    static thread_local Pose next;
    next.worker=worker;next.count=n;next.body.reset();
    for(int i=0;i<n;++i) if(!g_armMask[i] && g_follow[i]<0 && i!=g_slot[0])next.body.set(i);
    next.hidden=hide || !Flatten(next,bones,animated,tracked,root,inverse,f,origin);
    next.low=low;
    if(low) {
        using fc2vr::prone::Joint;
        for(int i=0;i<n;++i) {
            auto& part=next.clothing[i];
            part=fc2vr::prone::ShoulderJoint(bones[i].hash);
            if(g_armMask[i]) for(int b=i,g=0;b>=0 && b<n && g<32;b=bones[b].parent,++g) {
                // Glove cuffs also use the forearm twist joints.
                if(b==g_slot[17] || b==g_slot[13] || b==g_slot[20] || b==g_slot[12]) {part=Joint::Hand;break;}
            }
            if(next.body[i]) {
                if(g_collar.weight[i]>0) part=Joint::Collar;
                else if(i==g_chestBone || bones[i].hash==0x8f39fa4eu) part=Joint::Chest; // Spine2 / Spine1
            }
        }
        // A collar can also share a mesh with the jacket. Pull that branch
        // inside the posed chest, keeping the spine, camera and sleeves intact.
        if(!next.hidden && g_chestBone>=0 && g_chestBone<n && next.body[g_chestBone]) {
            M4 anchor{};
            for(int k=0;k<4;++k)anchor.m[3][k]=next.model[g_chestBone].m[3][k];
            for(int i=0;i<n;++i)if(next.clothing[i]==Joint::Collar)next.model[i]=anchor;
        }
    }
    if(next.hidden) {
        // Degenerate body-only triangles at one shared point between the
        // shoulders. Never offset them far away from mixed sleeve vertices.
        const auto l=Mul(tracked[g_slot[18]],inverse),r=Mul(tracked[g_slot[14]],inverse);
        M4 collapsed{};collapsed.m[3][3]=1;
        for(int k=0;k<3;++k)collapsed.m[3][k]=(l.m[3][k]+r.m[3][k])*.5f;
        for(int i=0;i<n;++i)if(next.body[i])next.model[i]=collapsed;
    }
    next.tick=GetTickCount();
    Lock();published=next;owner=worker;Unlock();
    static thread_local int last=0;
    const int mode=hide?1:next.hidden?2:3;
    if(mode!=last) {last=mode;LOG("comfort: local body %s",hide?"hidden":next.hidden?"prone fallback hidden":"prone articulated");}
}
}
