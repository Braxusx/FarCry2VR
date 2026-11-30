// Included by arms.cpp and the native-owner fixture. All calls stay on the
// game owner; controller polling only publishes intent, never native pointers.
static bool g_throwHolsterLifted=false;
static bool g_vehicleHolsterReturn=false;
static void UpdateHoldHolster(uint8_t* playerEnt,fc2vr::holsters::Intent intent,bool mapLifted,bool throwRequested=false,bool turretExit=false) {
    using fc2vr::holsters::Intent;
    if(!playerEnt) return;
    const bool riding=controls::VehicleMode()!=0 || (controls::PassiveRide() && !turretExit);
    // A ride suspends the grip, so returning from it requires a fresh draw.
    // Reclaim the inventory lock during the observed exit transition, before
    // native default controls can automatically draw the old weapon. Unrelated
    // cinematics, loading, maps and phones retain their native ownership.
    if(intent==Intent::Disabled || controls::LoadingControls()) g_vehicleHolsterReturn=false;
    else if(riding) g_vehicleHolsterReturn=true;
    else if(controls::MapOpen() || controls::PhoneOut() || mapLifted
        || (!controls::NormalControls() && !controls::CinematicControls())) g_vehicleHolsterReturn=false;
    if(!riding && controls::NormalControls() && intent==Intent::Held) g_vehicleHolsterReturn=false;
    const bool returning=(g_vehicleHolsterReturn || (turretExit && controls::CinematicControls()))
        && intent!=Intent::Disabled && !riding && !controls::LoadingControls()
        && !controls::MapOpen() && !controls::PhoneOut() && !mapLifted;
    if(returning && !g_climbWas) {
        if(!g_holdHolster) {g_holdHolster=true;HolsterLock(playerEnt,true);}
        if(!controls::NormalControls() || intent==Intent::Suspended) return;
        g_vehicleHolsterReturn=false; // Away keeps the lock; an explicit draw releases it below.
    }
    const bool nativeItem=riding
        || (!controls::NormalControls() && !controls::WalkingBriefing()) || controls::LoadingControls()
        || controls::MapOpen() || controls::PhoneOut() || mapLifted;
    if(!nativeItem) {
        if(!g_climbWas && throwRequested && (g_userHolster || g_holdHolster || intent==Intent::Away)) {
            if(intent==Intent::Away)g_holdHolster=true;
            if(!g_throwHolsterLifted) {HolsterLock(playerEnt,false,false);g_throwHolsterLifted=true;}
            return; // logically keep empty-hand ownership while native throw runs
        }
        if(g_throwHolsterLifted) {
            g_throwHolsterLifted=false;
            if(!g_climbWas && (g_userHolster || (g_holdHolster && intent!=Intent::Held && intent!=Intent::Disabled)))
                HolsterLock(playerEnt,true);
        }
    }
    if(intent==Intent::Disabled || nativeItem) {
        if(g_holdHolster) {
            g_holdHolster=false;
            // Let native items/vehicles take over without drawing a weapon.
            if(!g_userHolster && !g_climbWas) HolsterLock(playerEnt,false,false);
        }
        return;
    }
    if(intent==Intent::Suspended) return; // loss of tracking is not a release
    if(intent==Intent::Away) {
        if(!g_holdHolster) {g_holdHolster=true;HolsterLock(playerEnt,true);}
    } else if(intent==Intent::Held) {
        if(g_holdHolster) {
            g_holdHolster=false;
            // Selection is sent after controls receives the unlocked state.
            if(!g_userHolster && !g_climbWas) HolsterLock(playerEnt,false,false);
        }
    }
}
