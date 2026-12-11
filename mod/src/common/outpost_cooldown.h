#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fc2vr::outposts {
constexpr uint64_t FourHoursMs=4ull*60*60*1000;
constexpr std::size_t MaxPosts=64,MaxGuards=64;
struct Roster {
    uint8_t world=0;
    const char* name=nullptr;
    const uint64_t* guards=nullptr;
    std::size_t count=0;
};
struct State {uint64_t dead=0,remainingMs=0;};
using Snapshot=std::array<State,MaxPosts>;

// Only consecutive live gameplay samples consume time. A paused/resumed,
// replaced or stalled clock establishes a new baseline without charging the gap.
class PlayClock {
    uint64_t last=0;
    bool sampled=false,wasActive=false;
public:
    void Reset(){last=0;sampled=wasActive=false;}
    uint64_t Sample(uint64_t now,bool active) {
        const bool forward=sampled && now>=last;
        const uint64_t elapsed=forward?now-last:0;
        const uint64_t result=active && wasActive && forward && elapsed<=1000?elapsed:0;
        last=now;sampled=true;wasActive=active;return result;
    }
};

class Policy {
    struct Guard {uint8_t world;uint64_t id;std::size_t post;uint64_t bit;};
    std::vector<Guard> guards;
    std::array<uint64_t,MaxPosts> masks{};
    Snapshot states{};
    std::size_t posts=0;
    static bool Less(const Guard& a,const Guard& b) {
        return a.world<b.world || (a.world==b.world && a.id<b.id);
    }
    const Guard* Find(uint8_t world,uint64_t id) const {
        const Guard key{world,id,0,0};
        const auto found=std::lower_bound(guards.begin(),guards.end(),key,Less);
        return found!=guards.end() && found->world==world && found->id==id?&*found:nullptr;
    }
public:
    bool Configure(const Roster* roster,std::size_t count) {
        guards.clear();masks={};states={};posts=0;
        if(!roster || !count || count>MaxPosts)return false;
        for(std::size_t p=0;p<count;++p) {
            const auto& row=roster[p];
            if((row.world!=1 && row.world!=2) || !row.name || !*row.name || !row.guards
                || !row.count || row.count>MaxGuards){guards.clear();return false;}
            masks[p]=row.count==64?UINT64_MAX:(uint64_t(1)<<row.count)-1;
            for(std::size_t i=0;i<row.count;++i) {
                if(!row.guards[i] || row.guards[i]==UINT64_MAX){guards.clear();return false;}
                guards.push_back({row.world,row.guards[i],p,uint64_t(1)<<i});
            }
        }
        std::sort(guards.begin(),guards.end(),Less);
        for(std::size_t i=1;i<guards.size();++i)
            if(guards[i].world==guards[i-1].world && guards[i].id==guards[i-1].id){guards.clear();return false;}
        posts=count;return true;
    }
    void Reset(){states={};}
    std::size_t Count()const{return posts;}
    bool Known(uint8_t world,uint64_t id)const{return Find(world,id)!=nullptr;}
    std::size_t PostIndex(uint8_t world,uint64_t id)const {
        const auto* guard=Find(world,id);
        return guard?guard->post:MaxPosts;
    }
    bool Suppress(uint8_t world,uint64_t id)const {
        const auto* guard=Find(world,id);return guard && states[guard->post].remainingMs!=0;
    }
    // A genuine respawn ends the previous life for this guard. Partial kills
    // from two different garrisons must never combine into a false full clear.
    bool Spawning(uint8_t world,uint64_t id) {
        const auto* guard=Find(world,id);if(!guard)return false;
        auto& state=states[guard->post];
        // A streamed candidate is not a confirmed new life. It may be seen
        // while changing scenes or racing the final death at another callback.
        // A confirmed timer expires only after the four hours of active play.
        if(state.remainingMs)return false;
        const auto previous=state.dead;state.dead&=~guard->bit;return previous!=state.dead;
    }
    // Called only for the native final Die event, never for downed-health or
    // map scouting. Duplicate notifications cannot extend an active cooldown.
    bool Died(uint8_t world,uint64_t id) {
        const auto* guard=Find(world,id);if(!guard)return false;
        auto& state=states[guard->post];if(state.remainingMs)return false;
        state.dead|=guard->bit;
        if(state.dead!=masks[guard->post])return false;
        state.remainingMs=FourHoursMs;return true;
    }
    bool Advance(uint64_t milliseconds) {
        if(!milliseconds)return false;
        bool changed=false;
        for(std::size_t p=0;p<posts;++p) {
            auto& state=states[p];if(!state.remainingMs)continue;
            changed=true;
            if(milliseconds>=state.remainingMs)state={};
            else state.remainingMs-=milliseconds;
        }
        return changed;
    }
    Snapshot Save()const{return states;}
    Snapshot CompletedClears()const {
        Snapshot completed=states;
        for(auto& state:completed)if(!state.remainingMs)state={};
        return completed;
    }
    void ForgetPartial() {
        for(auto& state:states)if(!state.remainingMs)state={};
    }
    bool Restore(const Snapshot& next) {
        for(std::size_t p=0;p<MaxPosts;++p) {
            const auto& state=next[p];
            if(p>=posts) {if(state.dead || state.remainingMs)return false;continue;}
            if((state.dead&~masks[p]) || state.remainingMs>FourHoursMs
                || (state.remainingMs && state.dead!=masks[p])
                || (!state.remainingMs && state.dead==masks[p]))return false;
        }
        states=next;return true;
    }
};
}
