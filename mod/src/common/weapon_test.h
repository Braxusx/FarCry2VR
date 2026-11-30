#pragma once
#include <cstdint>
#include <cstddef>
#include <cmath>

namespace fc2vr::weapon_test {
enum class Command { Other, Invalid, Status, Condition };
inline bool Space(char c) { return c==' ' || c=='\t' || c=='\r' || c=='\n'; }
inline Command Parse(const char* s,int& percent) {
    percent=0;if(!s)return Command::Other;
    while(Space(*s))++s;
    for(const char* p="fc2vr_condition";*p;++p,++s) {
        const char c=*s>='A'&&*s<='Z'?char(*s+'a'-'A'):*s;
        if(c!=*p)return Command::Other;
    }
    if(*s&&!Space(*s))return Command::Other;
    while(Space(*s))++s;
    if(!*s)return Command::Status;
    if(*s<'0'||*s>'9')return Command::Invalid;
    while(*s>='0'&&*s<='9') {
        percent=percent*10+(*s++-'0');if(percent>100)return Command::Invalid;
    }
    while(Space(*s))++s;
    return !*s&&percent>=1&&percent<=100?Command::Condition:Command::Invalid;
}
struct Owner {
    uintptr_t weapon=0,pawn=0;uint64_t epoch=0,revision=0;
    bool operator==(const Owner& o) const {return weapon==o.weapon&&pawn==o.pawn&&epoch==o.epoch&&revision==o.revision;}
};
struct Request {
    Owner owner{};uint64_t at=0;int percent=0;bool pending=false;
    bool Matches(const Owner& current,uint64_t now) const {
        return pending&&owner.weapon&&owner.pawn&&owner==current&&now>=at&&now-at<=30000;
    }
};
struct State {uint32_t controller=0,properties=0;float condition=0,maximum=0;int jam=0,clip=0;};
// Native CWeapon -> CWeaponController -> properties, checked afresh on the
// camera/game owner. The constructor default is 1000, but actual weapon maximums
// vary (the owner's Makarov was 240). Percentages use this weapon's maximum.
template<class Reader> bool Read(uintptr_t weapon,Reader read,State& s) {
    s={};uint32_t back=0;
    if(!weapon||weapon>UINT32_MAX-0x28||!read(weapon+0x24,&s.controller,4)
       ||!s.controller||s.controller>UINT32_MAX-0x60
       ||!read(s.controller,&back,4)||back!=weapon
       ||!read(s.controller+4,&s.properties,4)||!s.properties||s.properties>UINT32_MAX-0xC6
       ||!read(s.controller+0x0C,&s.condition,4)||!read(s.controller+0x10,&s.maximum,4)
       ||!read(s.controller+0x18,&s.jam,4)||!read(s.controller+0x20,&s.clip,4))return false;
    int capacity=0;
    return read(s.properties+0x8C,&capacity,4)&&capacity>0&&capacity<=1000
        &&std::isfinite(s.condition)&&std::isfinite(s.maximum)&&s.maximum>0
        &&s.condition>=0&&s.condition<=s.maximum&&s.jam>=0&&s.jam<=100&&s.clip>=0&&s.clip<=capacity;
}
inline bool CanSet(const State& s,int percent) {
    return percent>=1&&percent<=100&&s.condition>0&&s.jam==0;
}
inline float RequestedCondition(int percent,float maximum) {return maximum*(float(percent)/100.f);}
inline float ConditionPercent(const State& s) {return s.maximum>0?s.condition/s.maximum*100.f:0.f;}
}
