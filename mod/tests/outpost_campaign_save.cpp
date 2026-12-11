// Campaign callbacks use synthetic events. The policy, save fingerprint and sidecar I/O use production code.
#include "../src/outposts.h"
#include "../src/outpost_content.h"
#include "../src/outposts_native.h"
#include "../src/outposts_saves_native.h"
#include "../src/common/outpost_catalog.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
namespace catalog=fc2vr::outposts::catalog;
outposts_native::Callbacks actors;
outposts_saves_native::Callbacks saves;
bool contentVerified=false;
void Play() {
    const auto now=GetTickCount64();
    outposts::PublishPlayContext(true,now,1,1);
    outposts::Tick(now,false);
}
void Load(const std::string& path,bool accepted=true) {
    const auto token=saves.loading(path.c_str());
    saves.loadResult(token,accepted);
    outposts::ObserveCampaignLoading();
    Play();
}
}
namespace outpost_content {
void SetEnabled(bool on) { contentVerified=on; }
bool Verified() { return contentVerified; }
Verification Status() { return contentVerified ? Verification::Verified : Verification::Unavailable; }
}
namespace outposts_native {
bool Install(HMODULE,const Callbacks& callbacks,PatchFn) { actors=callbacks; return true; }
int QueryWorld() { return catalog::kOutposts[0].world; }
}
namespace outposts_saves_native {
bool Install(HMODULE,const Callbacks& callbacks,PatchFn) { saves=callbacks; return true; }
bool WriteIsUncontested() { return true; }
}
volatile bool g_diagLog=false;
void LogWrite(const char*,...) {}

int main(int argc,char** argv) {
    namespace fs=std::filesystem;
    assert(argc==2);
    const fs::path root=argv[1];
    assert(fs::is_directory(root) && fs::is_empty(root));
    const fs::path metadata=root/"fc2vr_outposts";
    const std::string a=(root/"A.sav").string(), b=(root/"B.sav").string();
    const std::string autosave=(root/"early-auto.sav").string();
    const std::string original="Synthetic native save bytes";
    for(const auto& path : {a,b}) std::ofstream(path,std::ios::binary)<<original;
    std::ofstream(autosave,std::ios::binary)<<"Native autosave bytes";
    assert(outposts::Install(nullptr,argv[1],nullptr));
    outposts::SetTimerHookReady(true);
    const auto post=catalog::kOutposts[0];
    const auto guard=catalog::kGuards[post.begin].entityId;
    Load(a);
    assert(!fs::exists(metadata) && !actors.suppress(post.world,guard));
    outposts::SetEnabled(true);
    Play();
    for(size_t i=0;i<post.count;++i) actors.died(post.world,catalog::kGuards[post.begin+i].entityId);
    assert(actors.suppress(post.world,guard));
    saves.capture(1);
    saves.completed(1,a.c_str(),true);
    assert(fs::is_directory(metadata) && !fs::is_empty(metadata));
    Load(b);
    assert(!actors.suppress(post.world,guard));
    // A selected save owns its ledger only after native acceptance and the
    // observed campaign loading screen. Before then streaming is passthrough.
    const auto loadToken=saves.loading(a.c_str());
    assert(!actors.suppress(post.world,guard));
    actors.spawning(post.world,guard);
    saves.loadResult(loadToken,true);
    assert(!actors.suppress(post.world,guard));
    actors.spawning(post.world,guard);
    outposts::ObserveCampaignLoading();
    assert(actors.suppress(post.world,guard));
    assert(!actors.suppress(0,guard));
    // The engine can stream and autosave before a pawn, poses or timer samples.
    saves.capture(2);
    saves.completed(2,autosave.c_str(),true);
    outposts::PublishPlayContext(false,GetTickCount64(),0,0);
    outposts::Tick(GetTickCount64(),true);
    assert(actors.suppress(post.world,guard));
    actors.spawning(post.world,guard);
    assert(actors.suppress(post.world,guard));
    outposts::SetSceneExcluded(true);
    assert(!actors.suppress(post.world,guard));
    actors.spawning(post.world,guard);
    outposts::SetSceneExcluded(false);
    assert(actors.suppress(post.world,guard));
    Load(autosave);
    assert(actors.suppress(post.world,guard));
    Load(a,false);
    assert(!actors.suppress(post.world,guard));
    for(const auto& path : {a,b}) {
        std::ifstream input(path,std::ios::binary);
        assert((std::string{std::istreambuf_iterator<char>(input),{}}==original));
    }
    std::ofstream(a,std::ios::binary)<<"Later save in the same slot";
    Load(a);
    assert(!actors.suppress(post.world,guard));
    outposts::SetEnabled(false);
    assert(!actors.enabled());
    std::puts("Campaign clear, save, exact-slot restore, rejected load, overwrite and native file preservation passed.");
}
