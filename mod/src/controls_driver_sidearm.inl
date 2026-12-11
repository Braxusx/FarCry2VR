// The pad poll owns gestures and pedal feedback. Native graph and render
// consumers only borrow a fresh right-hand publication for the local driver.
static std::atomic<bool> g_driverGraph{false},g_driverRequested{false};
static std::atomic<uintptr_t> g_sidearmSeat{0};
static std::atomic<unsigned> g_driverOptionGeneration{0};
static fc2vr::driving_sidearm::Input g_driverGun;
static unsigned g_driverSampledGeneration=0;
static bool g_driverReloadGrip=false;
static bool g_driverGunHeld=false,g_driverReservedGrip=false,g_driverReloadConsumed=false;
struct DriverGunPublication {
    xr::InputStamp source{};
    void* pawn=nullptr;
    uintptr_t vehicle=0;
    unsigned actions=0,generation=0;
};
static SRWLOCK g_driverGunLock=SRWLOCK_INIT;
static DriverGunPublication g_driverGunPublication;
static std::atomic<bool> g_driverHasGun{false};

void SetDriverSidearmGraphReady(bool verified) { g_driverGraph.store(verified); }
bool DriverSidearmAvailable() { return g_driverGraph.load() && g_nativeSteeringOwnerReady && arms::NotebookWeaponGripAvailable(); }
void SetDriverSidearmEnabled(bool enabled) {
    if(g_driverRequested.exchange(enabled)!=enabled) ++g_driverOptionGeneration;
}
static bool DriverSidearmEnabled() { return g_driverRequested.load() && g_driverGraph.load(); }
uintptr_t DriverSidearmSeat() {
    return DriverSidearmEnabled() && g_active && g_vehMode==1 && !g_mounted && !g_loadingMap
        && !g_cinematicMap && !arms::LoadingTransition() ? g_sidearmSeat.load() : 0;
}
static void PublishDriverGun(const xr::InputStamp& source,void* pawn,uintptr_t vehicle,unsigned actions,unsigned generation) {
    if(!actions && !g_driverHasGun.load()) return;
    AcquireSRWLockExclusive(&g_driverGunLock);
    g_driverGunPublication={source,pawn,vehicle,actions,generation};
    g_driverHasGun.store(actions!=0);
    ReleaseSRWLockExclusive(&g_driverGunLock);
}
static void ResetDriverSidearmInput() {
    g_sidearmSeat.store(0);
    g_driverSampledGeneration=g_driverOptionGeneration.load();
    g_driverGun.Interrupt();
    g_driverGunHeld=false;g_driverReloadGrip=false;
    PublishDriverGun({},nullptr,0,0,g_driverOptionGeneration.load());
}
static DriverGunPublication CurrentDriverGun() {
    if(!g_driverHasGun.load() || !DriverSidearmEnabled() || g_vehMode!=1 || g_mounted || !g_active
        || g_menuMode || g_menuMap || g_loadingMap || g_cinematicMap || g_mapOpen || PhoneOut() || WeaponTestMenuActive()
        || MapControls() || freecam::BlocksGameplay() || arms::LoadingTransition()) return {};
    AcquireSRWLockShared(&g_driverGunLock);
    const auto state=g_driverGunPublication;
    ReleaseSRWLockShared(&g_driverGunLock);
    return state.generation==g_driverOptionGeneration.load() && state.pawn && state.vehicle
        && xr::InputCurrent(state.source,1) && xr::InputCurrent(state.source,0) ? state : DriverGunPublication{};
}
bool DrivingSidearm() { return (CurrentDriverGun().actions&fc2vr::driving_sidearm::Held)!=0; }
unsigned DriverSidearmInput(void* localPawn,uintptr_t& vehicle) {
    vehicle=0;
    const auto state=CurrentDriverGun();
    if(!state.actions || state.pawn!=localPawn) return 0;
    const auto current=ResolveDriver(localPawn);
    if(current.boat || current.vehicle!=state.vehicle) return 0;
    vehicle=state.vehicle;
    return state.actions;
}
#include "controls_driver_speed.inl"
