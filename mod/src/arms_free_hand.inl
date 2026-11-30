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
        owner=bones;count=n;wrist=hand;cache={};known=true;
        static const uint32_t hashes[]={0x708401f6,0xe98d504c,0x9e8a60da,
            0x07e83889,0x9ee16933,0xe9e659a5,0x1930e6cb,0x8039b771,0xf73e87e7,
            0x346aedf6,0xad63bc4c,0xda648cda,0x2951af9e,0xb058fe24,0xc75fceb2};
        for(int f=0;f<15;++f) {
            ids[f]=-1;
            for(int b=0;b<n;++b) if(bones[b].hash==hashes[f]) {
                if(ids[f]>=0) known=false;ids[f]=b;
            }
            if(ids[f]<0 || bones[ids[f]].parent!=(f%3?ids[f-1]:hand)) known=false;
        }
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
