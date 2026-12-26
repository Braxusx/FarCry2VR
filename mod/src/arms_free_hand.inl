// Keep a settled forearm-to-wrist relation as well as the fingers. Without this,
// the wrist is stable but draw animations still twist the solved forearm around it.
static bool KeepFreeLeftForearm(Bone* bones,int n,int hand,int fore,M4* world,bool capture) {
    using namespace fc2vr::presentation;
    static SettledPose<1> cache;
    static Bone* owner=nullptr;static int count=0,wrist=-1,forearm=-1;
    if(!bones || hand<0 || fore<0 || hand>=n || fore>=n) return false;
    if(owner!=bones || count!=n || wrist!=hand || forearm!=fore) {
        cache={};owner=bones;count=n;wrist=hand;forearm=fore;
    }
    auto read=[](const float* p) { Matrix m;memcpy(m.data(),p,64);m[3]=m[7]=m[11]=0;m[15]=1;return m; };
    Matrix inverse;if(!Inverse(read(bones[hand].model),inverse)) return false;
    const std::array<Matrix,1> sample{Multiply(read(bones[fore].model),inverse)};
    std::array<Matrix,1> pose;
    if(!cache.Update((uintptr_t)bones,QpcSec(),capture,sample,pose)) return false;
    const auto final=Multiply(pose[0],read(&world[hand].m[0][0]));
    memcpy(world[fore].m,final.data(),64);return true;
}
static void KeepFreeLeftFingers(Bone* bones,int n,int hand,M4* world,bool capture,bool monocular=false) {
    using namespace fc2vr::presentation;
    static FreeFingers cache;
    static Bone* owner=nullptr;static int count=0,wrist=-1,ids[15]{};static bool known=false;
    if(owner!=bones || count!=n || wrist!=hand) {
        owner=bones;count=n;wrist=hand;cache={};
        known=MatchPlayerFingers(bones,n,hand,0,ids);
    }
    if(!known) return; // unknown rigs retain all native finger animation
    auto read=[&](const float* p) { Matrix m;memcpy(m.data(),p,64);m[3]=m[7]=m[11]=0;m[15]=1;return m; };
    Matrix inverse;if(!Inverse(read(bones[hand].model),inverse)) return;
    FingerPose sample,posed;
    for(unsigned f=0;f<15;++f) sample[f]=Multiply(read(bones[ids[f]].model),inverse);
    const bool settled=cache.Update((uintptr_t)bones,QpcSec(),capture,sample,posed);
    if(monocular) {
        if(!RelaxMonocularFingers(settled?posed:sample,posed)) return;
    } else if(!settled) return;
    const auto finalWrist=read(&world[hand].m[0][0]);
    for(unsigned f=0;f<15;++f) {
        const auto final=Multiply(posed[f],finalWrist);memcpy(world[ids[f]].m,final.data(),64);
    }
    static Bone* logged=nullptr;
    if(logged!=bones) { logged=bones;LOG("motion-111: free left fingers retain settled native pose across equipment switches"); }
}

static inline void PresentFingerGestures(const Bone* bones,int n,const uint8_t* skeleton,M4* world,
    const Frame& f,unsigned freeHands,unsigned drivingHands) {
    using namespace fc2vr::presentation;
    struct Hand {
        FingerGestures gestures;
        FreeFingers driving;
        int ids[15]{};
        uint64_t generation=0,handGeneration=0;
        bool matched=false,native=false,footRest=false,reported=false;
    };
    // Apply is serialized for the local skeleton; the two eyes use this same
    // posed hierarchy and never consume buttons independently.
    static Hand hands[2];
    static const Bone* owner=nullptr;
    static const uint8_t* rig=nullptr;
    static int count=0;
    const int wrists[]{g_slot[20],g_slot[12]};
    static unsigned fingerRevision=0;
    if(PoseChanged(fingerRevision) || owner!=bones || rig!=skeleton || count!=n) {
        owner=bones;rig=skeleton;count=n;
        for(int side=0;side<2;++side) {
            hands[side]={};
            hands[side].matched=MatchPlayerFingers(bones,n,wrists[side],side,hands[side].ids);
        }
    }
    const double now=QpcSec();
    auto read=[](const float* ptr) {
        Matrix m;memcpy(m.data(),ptr,64);m[3]=m[7]=m[11]=0;m[15]=1;return m;
    };
    for(int side=0;side<2;++side) {
        auto& h=hands[side];
        const unsigned bit=1u<<side;
        const bool free=freeHands&bit;
        if(!free || h.generation!=f.source.generation || h.handGeneration!=f.source.handGeneration[side])h.gestures.Release();
        h.generation=f.source.generation;h.handGeneration=f.source.handGeneration[side];
        if(!h.matched)continue;
        const bool seated=drivingHands&bit;
        const bool learn=seated && !h.native;
        const bool learnRest=free && (!h.gestures.Ready() || (!seated && !h.footRest));
        if(learn || learnRest) {
            Matrix inverse;
            if(!Inverse(read(bones[wrists[side]].model),inverse))continue;
            FingerPose sample;
            for(unsigned i=0;i<sample.size();++i)sample[i]=Multiply(read(bones[h.ids[i]].model),inverse);
            if(learn) {
                FingerPose steady;
                if(h.driving.Update(reinterpret_cast<uintptr_t>(skeleton),now,true,sample,steady)) {
                    h.native=h.gestures.SetNativeFist(steady);
                    if(h.native)LOG("finger gestures: native driving fist captured for %s hand",side?"right":"left");
                    else h.driving={};
                }
            } else if(!h.native)h.driving={};
            if(learnRest) {
                FingerPose relaxed;
                if(seated && !RelaxMonocularFingers(sample,relaxed))continue;
                if(!h.gestures.SetRest(seated?relaxed:sample))continue;
                h.footRest=!seated;
            }
        } else if(!h.native)h.driving={};
        FingerPose posed;
        const bool barGrip=!side && f.tillerPinned;
        if(!free || !h.gestures.Apply(now,barGrip?1.f:side?f.rSqueeze:f.lSqueeze,barGrip?1.f:side?f.rTrigger:f.lTrigger,posed,seated))continue;
        const auto wrist=read(&world[wrists[side]].m[0][0]);
        for(unsigned i=0;i<posed.size();++i) {
            const auto placed=Multiply(posed[i],wrist);
            memcpy(world[h.ids[i]].m,placed.data(),64);
        }
        if(!h.reported) {
            h.reported=true;
            LOG("finger gestures: active on %s hand",side?"right":"left");
        }
    }
}
