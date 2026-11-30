// Game-thread runtime preference bridge; included after interaction state.
static SRWLOCK g_notebookArmsLock=SRWLOCK_INIT;
static notebook::Values g_notebookArmsPending;
static notebook::Mask g_notebookArmsChanged=0,g_notebookArmsReady=0;
static constexpr notebook::Mask kNotebookArmsMask=notebook::Bit(notebook::Id::RoomScale) | notebook::Bit(notebook::Id::SteadyHands) | notebook::Bit(notebook::Id::FreezeReload) | notebook::Bit(notebook::Id::NoIdle) | notebook::Bit(notebook::Id::MacheteHits) | notebook::Bit(notebook::Id::ContactPush) | notebook::Bit(notebook::Id::Climbing) | notebook::Bit(notebook::Id::NpcGrab) | notebook::Bit(notebook::Id::NoColorFilter) | notebook::Bit(notebook::Id::NoRimLight) | notebook::Bit(notebook::Id::HeadsetBodyYaw) | notebook::Bit(notebook::Id::ChargingInput)
    | notebook::Bit(notebook::Id::PistolReload) | notebook::Bit(notebook::Id::RifleReload)
    | notebook::Bit(notebook::Id::ShotgunReload) | notebook::Bit(notebook::Id::PhysicalUnjam) | notebook::Bit(notebook::Id::ManualRepair);
static fc2vr::notebook_controls::ReleaseGate g_notebookPhysicalRearm[2];
static int g_defaultBodyFollow=0;
static void ConsumeNotebookArms();
static void ApplyRepairPreference(bool enabled);
bool NotebookSettingAvailable(notebook::Id id) {
    return !(kNotebookArmsMask&notebook::Bit(id)) || bool(g_notebookArmsReady&notebook::Bit(id));
}
void QueueNotebookSettings(const notebook::Values& value,notebook::Mask changed) {
    changed &= kNotebookArmsMask;
    if(!changed || !notebook::Valid(value,changed)) return;
    AcquireSRWLockExclusive(&g_notebookArmsLock);
    notebook::Merge(g_notebookArmsPending,value,changed);g_notebookArmsChanged|=changed;
    ReleaseSRWLockExclusive(&g_notebookArmsLock);
}
void ReadNotebookSettings(notebook::Values& value) {
    using notebook::Id;
    AcquireSRWLockShared(&g_notebookArmsLock);
    value[Id::RoomScale]=int(g_c.roomScale)!=0;
    value[Id::SteadyHands]=int(g_c.steadyHands)!=0;
    value[Id::FreezeReload]=int(g_c.freezeReload)!=0;
    value[Id::NoIdle]=int(g_c.noIdleBreak)!=0;
    value[Id::MacheteHits]=int(g_c.macheteHits)!=0;
    value[Id::ContactPush]=int(g_c.contactPush)!=0;
    value[Id::Climbing]=int(g_c.climbing)!=0;
    value[Id::NpcGrab]=int(g_c.npcGrab)!=0;
    value[Id::NoColorFilter]=int(g_c.noColorFilter)!=0;
    value[Id::NoRimLight]=int(g_c.noRimLight)!=0;
    value[Id::HeadsetBodyYaw]=int(g_c.headsetBodyYaw);
    value[Id::ChargingInput]=int(g_c.chargingWithTrigger);

    value[Id::PistolReload]=g_c.manualPistolReload;
    value[Id::RifleReload]=g_c.manualRifleReload;
    value[Id::ShotgunReload]=g_c.manualShotgunReload;
    value[Id::PhysicalUnjam]=g_c.physicalUnjam;
    value[Id::ManualRepair]=g_c.manualVehicleRepair;
    notebook::Merge(value,g_notebookArmsPending,g_notebookArmsChanged);
    ReleaseSRWLockShared(&g_notebookArmsLock);
}

static void ConsumeNotebookArms() {
    using notebook::Id;using notebook::Bit;
    AcquireSRWLockExclusive(&g_notebookArmsLock);
    const auto changed=g_notebookArmsChanged;const auto v=g_notebookArmsPending;
    g_notebookArmsChanged=0;
    if(changed&Bit(Id::RoomScale)) g_c.roomScale=v[Id::RoomScale];
    if(changed&Bit(Id::SteadyHands)) g_c.steadyHands=v[Id::SteadyHands];
    if(changed&Bit(Id::FreezeReload)) g_c.freezeReload=v[Id::FreezeReload];
    if(changed&Bit(Id::NoIdle)) g_c.noIdleBreak=v[Id::NoIdle];
    if(changed&Bit(Id::MacheteHits)) g_c.macheteHits=v[Id::MacheteHits];
    if(changed&Bit(Id::ContactPush)) g_c.contactPush=v[Id::ContactPush];
    if(changed&Bit(Id::Climbing)) g_c.climbing=v[Id::Climbing];
    if(changed&Bit(Id::NpcGrab)) g_c.npcGrab=v[Id::NpcGrab];
    if(changed&Bit(Id::NoColorFilter)) g_c.noColorFilter=v[Id::NoColorFilter];
    if(changed&Bit(Id::NoRimLight)) g_c.noRimLight=v[Id::NoRimLight];
    if(changed&Bit(Id::HeadsetBodyYaw)) g_c.headsetBodyYaw=v[Id::HeadsetBodyYaw];
    if(changed&Bit(Id::PistolReload)) g_c.manualPistolReload=v[Id::PistolReload];
    if(changed&Bit(Id::RifleReload)) g_c.manualRifleReload=v[Id::RifleReload];
    if(changed&Bit(Id::ShotgunReload)) g_c.manualShotgunReload=v[Id::ShotgunReload];
    if(changed&Bit(Id::PhysicalUnjam)) g_c.physicalUnjam=v[Id::PhysicalUnjam];
    if(changed&Bit(Id::ManualRepair)) ApplyRepairPreference(v[Id::ManualRepair]!=0);
    if(changed&Bit(Id::ChargingInput)) g_c.chargingWithTrigger=v[Id::ChargingInput];

    ReleaseSRWLockExclusive(&g_notebookArmsLock);
    if(changed&(Bit(Id::Climbing)|Bit(Id::NpcGrab)|Bit(Id::MacheteHits)|Bit(Id::ContactPush))) {
        ++g_notebookMotionGeneration;
        for(int i=0;i<2;++i) {g_notebookPhysicalRearm[i].Changed();g_hist[i].n=0;}
    }
    if((changed&Bit(Id::Climbing)) && !int(g_c.climbing)) for(auto& hand:g_climb) hand.on=false;
    if((changed&Bit(Id::NpcGrab)) && !int(g_c.npcGrab)) CancelNotebookNpcHolds();
    if(changed&Bit(Id::HeadsetBodyYaw)) {
        g_c.bodyFollowHead=int(g_c.headsetBodyYaw) && g_bodyYawSupported?0:g_defaultBodyFollow;
        AcquireSRWLockExclusive(&g_bodyYawLock);
        ++g_bodyYaw.reference;g_bodyYaw.consumed=0;
        g_bodyYaw.lastSampleMs=0;g_bodyYaw.following=g_bodyYaw.deepLook=false;
        // Keep compensation for rotations already transferred to the pawn.
        // Clearing it on disable would abruptly rotate the headset view.
        ReleaseSRWLockExclusive(&g_bodyYawLock);
    }
    if(changed&Bit(Id::FreezeReload)) {
        g_reloadOn=false;g_reloadState=nullptr;
        // Cancel the gesture and queued cues; native pose hooks restore any
        // owned slide lease, never the notebook or frame producer.
        ManualPumpLoading(true);ManualPumpLoading(false);
    }
}
