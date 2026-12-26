#include "common/upright_pose.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::foliage;
using fc2vr::treeprobe::Branch;
static UprightCache cache;
int main(){
 // Trace25 tree 15, segment 5, samples 425 and 523. Length inferred from segment 6.
 Branch rest[6]{},live{};
 rest[5]={{.281f,-.293f,1.361f},{},{.461f,-.401f,.793f}};
 live={{-.064f,.078f,1.257f},{},{-.423f,.555f,.718f}};
 float len[6]={0,0,0,0,0,.33f};
 PoseKey key{15,6,345,{2394.6f,2955.8f,17.127f},150.52f};
 assert(!cache.record(key,2,1000,rest,len));
 assert(cache.record(key,12.8f,1000,rest,len));
 assert(!cache.record(key,1,5000,rest,len));
 auto p=cache.get(key,19000);
 assert(p);
 auto other=key;other.index++;assert(!cache.get(other,19000));
 other=key;other.root.y+=1;assert(!cache.get(other,19000));
 other=key;other.layout++;assert(!cache.get(other,19000));
 assert(!cache.get(key,93000));
 auto w=[&](Branch b){
  float yaw=key.yaw*.017453293f;
  return world(load(b.origin)+load(b.axis)*.165f,key.root,cosf(yaw),sinf(yaw));
 };
 Mapping m;
 assert(m.map(*p,5,live,.33f,w(live)));
 float error=sqrtf((m.point-w(rest[5])).sq());
 assert(error<.001f && m.shift>.3f);
 assert(!m.map(*p,5,rest[5],.33f,w(rest[5])));
 assert(!m.map(*p,5,live,.55f,w(live)));
 assert(!m.map(*p,6,live,.33f,w(live)));
 live.skip=1;assert(!m.map(*p,5,live,.33f,w(live)));
 printf("PASS recorded branch mapping error %.3f mm, identity, expiration, near capture exclusion, skips and fallback\n",1000*error);
}
