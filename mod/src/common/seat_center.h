#pragma once
#include <cstdint>
namespace fc2vr {
struct SeatCenter {
    uint64_t candidate=0,done=0;
    double since=0;
    bool Update(uint64_t seat,double now,bool ready,bool exited){
        if(exited){*this={};return false;}
        if(!ready || !seat){candidate=0;return false;}
        if(candidate!=seat){candidate=seat;since=now;}
        if(done==seat || now-since<150)return false;
        done=seat;
        return true;
    }
};
}
