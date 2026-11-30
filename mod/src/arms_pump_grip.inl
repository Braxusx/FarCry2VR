// Keep the shotgun's authored fore-end wrist and settled fingers while held.
static bool PrepareManualPumpGrip(Bone* bones,int count,int right,int left,M4* world,bool gripping,M4& target) {
    using namespace fc2vr::presentation;
    if(!bones || !world || count<=0 || count>512 || right<0 || left<0 || right>=count || left>=count) return false;
    struct Cache {
        Bone* bones=nullptr;void* weapon=nullptr;int count=0,left=-1,right=-1;
        bool tried=false,haveWrist=false,knownFingers=false;
        Matrix wrist{};SettledPose<1> nativeWrist;FreeFingers fingers;
        int ids[15]{};
    };
    static Cache cache;
    if(cache.bones!=bones || cache.weapon!=g_curWeapon || cache.count!=count || cache.left!=left || cache.right!=right) {
        cache={};cache.bones=bones;cache.weapon=g_curWeapon;cache.count=count;cache.left=left;cache.right=right;
    }
    auto read=[](const float* data) { Matrix m;memcpy(m.data(),data,64);m[3]=m[7]=m[11]=0;m[15]=1;return m; };
    if(!cache.tried) {
        cache.tried=true;M4 savedRight,savedLeft;
        cache.haveWrist=LoadHold(g_typeKey,savedRight,savedLeft,nullptr,nullptr)
            && CapturePumpHold(read(&savedRight.m[0][0]),read(&savedLeft.m[0][0]),cache.wrist);
        static const uint32_t hashes[]={0x708401f6,0xe98d504c,0x9e8a60da,
            0x07e83889,0x9ee16933,0xe9e659a5,0x1930e6cb,0x8039b771,0xf73e87e7,
            0x346aedf6,0xad63bc4c,0xda648cda,0x2951af9e,0xb058fe24,0xc75fceb2};
        cache.knownFingers=true;
        for(int f=0;f<15;++f) {
            cache.ids[f]=-1;
            for(int b=0;b<count;++b) if(bones[b].hash==hashes[f]) {
                if(cache.ids[f]>=0) cache.knownFingers=false;cache.ids[f]=b;
            }
            if(cache.ids[f]<0 || bones[cache.ids[f]].parent!=(f%3?cache.ids[f-1]:left)) cache.knownFingers=false;
        }
    }
    const auto now=GetTickCount64();
    const bool capture=g_onHandSince && now-g_onHandSince>1000 && now>g_diagUntil+300 && !ReloadActive();
    const auto currentRight=read(&world[right].m[0][0]);
    if(!cache.haveWrist) {
        Matrix sample;std::array<Matrix,1> settled;
        if(CapturePumpHold(currentRight,read(&world[left].m[0][0]),sample)
            && cache.nativeWrist.Update(reinterpret_cast<uintptr_t>(bones),QpcSec(),capture,{sample},settled)) {
            cache.wrist=settled[0];cache.haveWrist=true;
        }
    }
    FingerPose sample{},fingers{};bool haveFingers=false;
    Matrix inverse;
    if(cache.knownFingers && Inverse(read(bones[left].model),inverse)) {
        for(int f=0;f<15;++f) sample[f]=Multiply(read(bones[cache.ids[f]].model),inverse);
        haveFingers=cache.fingers.Update(reinterpret_cast<uintptr_t>(bones),QpcSec(),capture,sample,fingers);
    }
    Matrix posed;
    if(!cache.haveWrist || !PosePumpHold(cache.wrist,currentRight,{},posed)) return false;
    memcpy(target.m,posed.data(),64);
    M4 oldInverse;
    if(gripping && Inv(world[left],oldInverse)) {
        SubtreeXform(world,bones,count,left,Mul(oldInverse,target));
        if(haveFingers) for(int f=0;f<15;++f) {
            const auto finger=Multiply(fingers[f],posed);memcpy(world[cache.ids[f]].m,finger.data(),64);
        }
    }
    return true;
}
