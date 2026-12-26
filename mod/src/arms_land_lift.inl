// Game thread, after the fully occupied local driver and wheeled physics
// ownership checks. Change only angular velocity around the transverse axis.
void LandNitroLift(uintptr_t havok,uintptr_t entity,uint64_t started) {
    static fc2vr::nitro::LandLift lift;
    const auto now=GetTickCount64();
    if(lift.start==started && lift.cancelled)return;
    if(!gameaddr::Verified() || !A(0x10B56190)
        || !entity || !havok || IsBadReadPtr((void*)entity,0x70) || IsBadReadPtr((void*)havok,0x1c))return;
    auto* rb=*reinterpret_cast<uint8_t**>(havok+0x18);
    if(!rb || IsBadReadPtr(rb,0x1c0) || !*reinterpret_cast<void**>(rb+8)
        || rb[0xd8]<1 || rb[0xd8]>5 || !(*reinterpret_cast<float*>(rb+0x19c)>0))return;
    auto* vt=*reinterpret_cast<uintptr_t**>(rb+0xd0);
    if(!vt || IsBadReadPtr(vt,0x48) || vt[17]<g_base+0x1000 || vt[17]>=g_base+0xd7a000)return;
    float w[3],f[3],v[3];
    memcpy(w,rb+0x1b0,sizeof w);memcpy(v,rb+0x1a0,sizeof v);memcpy(f,(void*)(entity+0x40),sizeof f);
    float h=std::hypot(f[0],f[1]);
    if(!(h>.75f && h<1.05f && std::fabs(Dot3(f,f)-1)<.05f && *reinterpret_cast<float*>(entity+0x58)>.75f
        && Dot3(v,v)<3600 && std::fabs(v[2])<7 && Dot3(w,w)<10)){
        lift.start=started;lift.cancelled=true;
        LOG("land nitro: lift skipped on attitude or impact");return;
    }
    const float x=f[0]/h,y=f[1]/h,pitch=std::atan2(f[2],h);
    float delta=0;
    const float rate=w[0]*y-w[1]*x;
    if(!lift.Step(started,now,pitch,rate,delta)){
        if(lift.cancelled)LOG("land nitro: lift cancelled by slope, rotation or timing");
        return;
    }
    w[0]+=delta*y;w[1]-=delta*x;
    if(delta!=0)RbSetVel(rb,w,true);
    static uint64_t report=0;
    if(now>=report){
        report=now+100;
        LOG("land nitro: elapsed=%u ms pitch=%.2f lift=%.2f deg rate=%.3f command=%.3f rad/s",unsigned(now-started),
            pitch*57.29578f,(pitch-lift.baseline)*57.29578f,rate,rate+delta);
    }
}
