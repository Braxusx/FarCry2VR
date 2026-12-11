static bool ReadDriverRoadSpeed(const NativeSteeringOwner& owner,uintptr_t entity,float& speed) {
    // The checked wheeled aero function reads world velocity at body+0x1a0.
    // Vehicle repair uses row 1 of this same entity transform as local forward.
    if(!owner.havok || !entity || owner.havok>UINTPTR_MAX-0x18 || entity>UINTPTR_MAX-0x70) return false;
    const auto read=[](uintptr_t at,void* data,size_t size) {
        SIZE_T got=0;
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(at),data,size,&got) && got==size;
    };
    uintptr_t body=0;
    float velocity[4]{},axes[8]{};
    if(!read(owner.havok+0x18,&body,sizeof body) || !body || (body&3) || body>UINTPTR_MAX-0x1b0
        || !read(body+0x1a0,velocity,sizeof velocity) || !read(entity+0x40,axes,sizeof axes)) return false;
    const float norm=axes[0]*axes[0]+axes[1]*axes[1]+axes[2]*axes[2];
    const float sq=velocity[0]*velocity[0]+velocity[1]*velocity[1]+velocity[2]*velocity[2];
    if(!std::isfinite(norm) || std::fabs(norm-1.f)>.1f || !std::isfinite(axes[6]) || axes[6]<.5f
        || !std::isfinite(sq) || sq>10000.f) return false;
    speed=velocity[0]*axes[0]+velocity[1]*axes[1]+velocity[2]*axes[2];
    return std::isfinite(speed);
}
