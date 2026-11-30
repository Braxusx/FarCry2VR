// Render threads publish loading intent only. Native pointer retirement stays
// on the local player's camera/game owner, before body yaw publishes g_pawn.
static std::atomic<bool> g_loadingTransition{false};
static std::atomic<uint64_t> g_loadingEpoch{0};
static uint8_t* g_interactionPawn=nullptr;
static uint8_t* g_interactionPlayer=nullptr;
static uint64_t g_interactionEpoch=UINT64_MAX;
static void RetireInteractionOwner();
void SetLoadingTransition(bool loading) {
    if(loading && !g_loadingTransition.exchange(true))++g_loadingEpoch;
    else if(!loading)g_loadingTransition=false;
}
bool LoadingTransition(){return g_loadingTransition.load();}
static bool InteractionOwnerTick(uint8_t* pawn,uint8_t* entity) {
    const auto epoch=g_loadingEpoch.load();
    const bool changed=pawn!=g_interactionPawn || entity!=g_interactionPlayer || epoch!=g_interactionEpoch;
    if(changed) {
        RetireInteractionOwner();
        g_interactionPawn=pawn;g_interactionPlayer=entity;g_interactionEpoch=epoch;
    }
    // g_pawn is also published by native heading tracking; it must never be
    // the identity against which lifetime changes are detected.
    g_pawn=pawn;g_playerEntR=entity;
    return pawn && entity && !changed && !LoadingTransition();
}
