// Run from mod/ with src/ on the include path.
#include "common/gps_pursuit_layout.h"
#include "common/map_refine.h"
#include <cassert>
#include <fstream>
#include <iterator>
#include <string>
#include <cstdio>

int main() {
    using namespace fc2vr::gps;
    using namespace fc2vr::paper;
    using T=CombatTarget;
    for(unsigned army:{0u,1u}) {
        assert(GunFor(army,1,T::Missing,false)==Gun::Green);
        assert(GunFor(army,2,T::Missing,false)==Gun::Yellow);
        assert(GunFor(army,2,T::Other,false)==Gun::Yellow);
        assert(GunFor(army,2,T::Player,false)==Gun::Red);
        assert(GunFor(army,0,T::Missing,true)==Gun::Green);
        assert(GunFor(army,3,T::Missing,false)==Gun::Green);
        assert(GunFor(army,4,T::Player,false)==Gun::Red);
        for(unsigned s=3;s<=5;++s) {
            assert(GunFor(army,s,T::Missing,true)==Gun::Red);
            assert(GunFor(army,s,T::Other,true)==Gun::Green);
        }
        assert(GunFor(army,1,T::Missing,true)==Gun::Green);
        assert(GunFor(army,7,T::Player,true)==Gun::Hidden);
    }
    // Replay the short clears seen in GOG and verify independent soldier state.
    FootAlert first{}, second{};
    constexpr auto bit=FootAlert::Investigation;
    assert(first.Update(0,1,T::Missing,bit,644)==Gun::Yellow);
    assert(second.Update(0,1,T::Player,bit>>1,644)==Gun::Green);
    assert(first.Update(0,1,T::Missing,0,756)==Gun::Yellow);
    assert(first.Update(0,1,T::Missing,bit,895)==Gun::Yellow);
    assert(first.Update(0,1,T::Missing,0,1344)==Gun::Yellow);
    assert(first.Update(0,1,T::Missing,0,1345)==Gun::Green);
    assert(first.Update(1,1,T::Missing,bit,1500)==Gun::Yellow);
    assert(first.Update(1,4,T::Missing,0,2000)==Gun::Green);
    assert(first.Update(1,4,T::Player,bit,2100)==Gun::Red);
    assert(first.Update(1,4,T::Missing,0,3000)==Gun::Red);
    assert(first.Update(1,1,T::Missing,0,3100)==Gun::Green);
    assert(first.Update(1,1,T::Missing,bit,UINT32_MAX-99)==Gun::Yellow);
    assert(first.Update(1,1,T::Missing,0,349)==Gun::Yellow);
    assert(first.Update(1,1,T::Missing,0,350)==Gun::Green);
    assert(first.Update(1,1,T::Missing,bit,400)==Gun::Yellow);
    assert(first.Update(1,7,T::Missing,bit,410)==Gun::Hidden);
    assert(first.Update(1,1,T::Missing,0,420)==Gun::Green);
    assert(first.Update(2,1,T::Missing,bit,425)==Gun::Hidden);
    for(unsigned ally:{2u,3u,~0u})assert(GunFor(ally,4,T::Player,false)==Gun::Hidden);
    for(int id=0;id<20;++id) {
        assert(Matches(0,id)==(id%10==0));
        assert(Matches(1,id)==(id%10!=0));
        assert(!Matches(2,id));
        assert(Matches(-1,id));
    }
    assert(!Matches(0,-1));
    for(int district:{1,2})for(int overview:{0,1}) {
        std::ifstream file("assets/gear/map"+std::to_string(district)+"-"+std::to_string(overview)+".xbt",std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),{});
        assert(bytes.size()>160);
        unsigned offset;
        memcpy(&offset,&bytes[8],4);
        int n=overview?1024:552, pitch=overview?2048:4096;
        for(int i=0;i<(overview?1:9);++i) {
            int x=overview?0:196+552*(i%3),y=overview?0:196+552*(i/3);
            unsigned start=offset+128+pitch*(y/4)+2*x;
            assert(start+pitch*(n/4-1)+2*n<=bytes.size());
            auto src=bytes.data()+start;
            Refine job;
            while(!job.Step(src,pitch,n,32)){}
            assert(job.pixels.size()==size_t(4*n*n));
            std::vector<Pixel> line(n);
            unsigned changes=0;
            for(int row=0;row<n;++row) {
                decode(src+pitch*(row/4),row%4,line.data(),n);
                for(int col=0;col<n;++col) {
                    const auto* p=job.pixels.data()+4*n*row+2*col;
                    for(int c=0;c<3;++c) {
                        int avg=(p[0].c[c]+p[1].c[c]+p[2*n].c[c]+p[2*n+1].c[c]+2)/4;
                        assert(std::abs(avg-int(line[col].c[c]))<=70);
                        changes+=p[0].c[c]!=p[1].c[c];
                    }
                }
            }
            assert(changes);
        }
    }
    puts("GPS transitions and 20 map crops passed");
}
