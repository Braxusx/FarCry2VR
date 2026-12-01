// Both retail profiles register CVehicle::Implementation::sEnterUsageString
// at +178h. The vehicle's successful seat response copies this exact string
// and returns the position of the accessible entry. Repair uses +194h.
static std::string_view VehicleEntryName(uint8_t* entity) {
    if(!entity || !g_useRecordSupported) return {};
    const auto type=gameaddr::LocalAddress(g_base,0x10f2f07c);
    if(!type || !*reinterpret_cast<const uint32_t*>(type)) return {};
    auto* vehicle=static_cast<uint8_t*>(RepairComponent(entity,0x10f2f090));
    if(!vehicle || IsBadReadPtr(vehicle+0x10,sizeof(void*))) return {};
    auto* impl=*reinterpret_cast<const uint8_t* const*>(vehicle+0x10);
    return impl?NativeUseName(impl+0x178):std::string_view{};
}
static bool NativeVehicleEntry(uint8_t* entity,std::string_view action) {
    return !action.empty() && action==VehicleEntryName(entity);
}
static bool VehicleReachPoint(const Handle& target,const float* seat,float* result) {
    if(!controls::InteractionControls() || controls::VehicleMode() || controls::MountedWeapon() ||
       controls::WeaponSwapAiming() || VehicleRepairOwnsHands() || ClimbOwnsHands()) return false;
    Frame f;Lock();f=g_frame;Unlock();
    if(!f.valid || !f.headValid || !f.headAuthority || !xr::HeadCurrent(f.source)) return false;
    const auto eyes=f.gameplay.Position(Read3(f.headO));
    float mn[3],mx[3];
    if(!seat && !PhysicsBounds(target.ent,mn,mx)) return false;
    // For an already approved seat, guard the path to its authored point.
    // During the candidate query the seat is still unknown. In that case we
    // require the eye-to-hand ray to actually touch this vehicle's near side.
    auto visible=[&](const float* point,const float* palm) {
        const float distance=Dist(&eyes.x,point);
        if(!std::isfinite(distance) || distance>2.2f) return false;
        if(distance<.01f) {if(seat) memcpy(result,point,12);return seat!=nullptr;}
        float direction[3]={(point[0]-eyes.x)/distance,(point[1]-eyes.y)/distance,(point[2]-eyes.z)/distance};
        float hit[3];uint32_t key=0;
        if(GroundRayEx(&eyes.x,direction,seat?std::max(.001f,distance-.025f):distance+.18f,hit,nullptr,&key,0x5bf,g_playerEntR)) {
            auto* h=HitEntity(key);
            const bool vehicle=h && h->idLo==target.idLo && h->idHi==target.idHi && h->ent==target.ent;
            HandleRelease(h);
            if(!vehicle || (!seat && Dist(palm,hit)>.32f)) return false;
            memcpy(result,seat?seat:hit,12);
            return true;
        }
        if(seat) memcpy(result,seat,12);
        return seat!=nullptr;
    };
    if(seat && Dist(&eyes.x,seat)<=.75f) return visible(seat,nullptr);
    for(int side=0;side<2;++side) {
        const bool tracked=side ? f.handValid && f.handAuthority && !f.handSynth
                                : f.leftValid && f.leftAuthority && !f.leftSynth;
        if(!tracked || !xr::InputCurrent(f.source,side)) continue;
        const auto hand=f.gameplay.Position(Read3(side?f.gripO:f.lgripO));
        if(seat) {
            if(Dist(&hand.x,seat)<=g_c.useReach) return visible(seat,&hand.x);
        } else {
            float palm[3],point[3]; Put3(palm,hand);
            for(int k=0;k<3;++k) point[k]=std::clamp(palm[k],mn[k],mx[k]);
            if(Dist(palm,point)<=.30f && visible(point,palm)) return true;
        }
    }
    return false;
}
static bool VehicleEntryAim(const Handle& target,float* result) {
    if(VehicleEntryName(target.ent).empty()) return false;
    GripUseTarget previous;Lock();previous=g_gripTarget;Unlock();
    const uint64_t id=(uint64_t(target.idHi)<<32)|target.idLo;
    if(previous.player==g_playerEntR && previous.vehicleEntry && previous.id==id && previous.havePoint &&
       GetTickCount64()-previous.tick<=250 && VehicleReachPoint(target,&previous.point.x,result)) return true;
    return VehicleReachPoint(target,nullptr,result);
}
static bool VehicleEntryWithinReach(void* candidate,const void* usage,const float* point) {
    if(!point || !candidate || IsBadReadPtr(candidate,sizeof(Handle*))) return false;
    const auto* handle=*static_cast<Handle**>(candidate);
    float result[3];
    return handle && !IsBadReadPtr(handle,sizeof *handle) && NativeVehicleEntry(handle->ent,NativeUseName(usage))
        && VehicleReachPoint(*handle,point,result);
}
