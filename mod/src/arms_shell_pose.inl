// Authored native Ithaca shell and left fingers from the same reload frame.
static fc2vr::presentation::NativePistolPoses g_nativeShellPoses;
static const fc2vr::presentation::NativePistolPose* NativeShellPose() {
    return g_nativeShellPoses.Find(fc2vr::weapons::IthacaWeaponKey);
}
static size_t ReadNativePoseFile(const char* basename,uint8_t* bytes,size_t capacity) {
    if(!g_ini[0])return 0;
    std::string path=g_ini;const auto slash=path.find_last_of("\\/");if(slash==std::string::npos)return 0;
    path.resize(slash+1);path+=basename;
    FILE* file=fopen(path.c_str(),"rb");if(!file)return 0;
    const size_t count=fread(bytes,1,capacity,file);const bool error=ferror(file)!=0;fclose(file);
    return error?0:count;
}
static bool LoadNativeHandPoses(const char* basename,fc2vr::presentation::NativePistolPoses& poses) {
    poses={};
    uint8_t bytes[fc2vr::presentation::NativePistolPoses::MaxBytes+1];
    return fc2vr::presentation::ParseNativePistolPoses(bytes,ReadNativePoseFile(basename,bytes,sizeof bytes),poses);
}
static void LoadNativeShellPose() {
    const bool valid=LoadNativeHandPoses("fc2vr_native_shell_pose.bin",g_nativeShellPoses)&&NativeShellPose();
    if(!valid)g_nativeShellPoses={};
    LOG("shell-162: authored native shell pose %s",valid?"loaded":"unavailable");
}
static bool ApplyAuthoredLeftFingers(const fc2vr::presentation::NativePistolPose* pose,Bone* bones,int n,M4* world,float blend=1) {
    using namespace fc2vr::presentation;
    PistolGripPose live;
    if(!pose || blend<=0 || !CapturePistolGrip(bones,n,g_slot[20],g_slot[12],live)
        ||!NativePistolFits(*pose,live.local))return false;
    const Matrix* fingers=pose->fingers;
    Matrix eased[15];
    if(blend<1) {
        M4 inverse;
        if(!Inv(world[g_slot[20]],inverse))return false;
        Matrix from[15];
        for(int i=0;i<15;++i) {
            const auto local=Mul(world[live.left[i]],inverse);
            memcpy(from[i].data(),local.m,64);
            if(!detail::Rigid(from[i]))return false;
        }
        if(!BlendGripFingers(from,pose->fingers,blend,eased))return false;
        fingers=eased;
    }
    for(int i=0;i<15;++i){M4 local;memcpy(local.m,fingers[i].data(),64);world[live.left[i]]=Mul(local,world[g_slot[20]]);}
    return true;
}
static void ApplyShellFingers(Bone* bones,int n,M4* world,const Frame& frame) {
    if(ManualShotgunLeftBusy()&&xr::InputCurrent(frame.source,0))ApplyAuthoredLeftFingers(NativeShellPose(),bones,n,world);
}
