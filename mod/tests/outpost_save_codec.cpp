#include "common/outpost_save_codec.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::outposts;
namespace codec=fc2vr::outposts::savecodec;
static bool Same(const Snapshot& a,const Snapshot& b){for(std::size_t i=0;i<MaxPosts;++i)if(a[i].dead!=b[i].dead || a[i].remainingMs!=b[i].remainingMs)return false;return true;}
static void FixCrc(codec::Bytes& bytes){const auto crc=codec::Crc32(bytes.data(),bytes.size()-4);for(unsigned i=0;i<4;++i)bytes[bytes.size()-4+i]=uint8_t(crc>>(8*i));}
static void Set32(codec::Bytes& b,std::size_t offset,uint32_t value){for(unsigned i=0;i<4;++i)b[offset+i]=uint8_t(value>>(8*i));}
int main(){
    static_assert(codec::MaxEncodedBytes==1108);
    const uint8_t known[]{'1','2','3','4','5','6','7','8','9'};
    assert(codec::Crc32(known,sizeof known)==0xcbf43926u && codec::Crc32(nullptr,0)==0);
    codec::Digest save{},catalog{};for(unsigned i=0;i<32;++i){save[i]=uint8_t(i);catalog[i]=uint8_t(255-i);}
    const uint64_t north[]{11,12,13},south[]{11,21};
    const Roster roster[]{{1,"north",north,3},{2,"south",south,2}};
    Policy source;assert(source.Configure(roster,2));
    assert(!source.Died(1,11) && !source.Died(2,11) && source.Died(2,21));
    source.Advance(1234);const auto original=source.Save();
    codec::Bytes encoded;assert(codec::Encode(original,2,save,catalog,encoded));
    assert(encoded.size()==116 && encoded[8]==1 && encoded[9]==0 && encoded[12]==2 && encoded[13]==0);
    assert(std::equal(save.begin(),save.end(),encoded.begin()+16) && std::equal(catalog.begin(),catalog.end(),encoded.begin()+48));
    assert(encoded[80]==1 && std::all_of(encoded.begin()+81,encoded.begin()+96,[](uint8_t n){return n==0;}));
    codec::Bytes again;assert(codec::Encode(original,2,save,catalog,again) && again==encoded);
    Snapshot decoded;for(auto& s:decoded)s={99,99};
    assert(codec::Decode(encoded.data(),encoded.size(),2,save,catalog,decoded) && Same(decoded,original));
    Policy restored;assert(restored.Configure(roster,2) && restored.Restore(decoded));
    assert(!restored.Suppress(1,11) && restored.Suppress(2,11));
    assert(!restored.Died(1,12) && restored.Died(1,13)); // Partial mask survived exactly.
    const Snapshot sentinel=decoded;
    const auto reject=[&](const codec::Bytes& bad,std::size_t count=2){
        Snapshot out=sentinel;assert(!codec::Decode(bad.data(),bad.size(),count,save,catalog,out) && Same(out,sentinel));
    };
    // Every single-byte corruption, including either hash and checksum, fails.
    for(std::size_t i=0;i<encoded.size();++i){auto bad=encoded;bad[i]^=0x40;reject(bad);}
    // Every truncation and an appended byte fail exact-length validation.
    for(std::size_t length=0;length<encoded.size();++length){Snapshot out=sentinel;assert(!codec::Decode(encoded.data(),length,2,save,catalog,out) && Same(out,sentinel));}
    auto extra=encoded;extra.push_back(0);reject(extra);
    // Semantic header checks must reject even when CRC is deliberately valid.
    for(uint32_t version:{0u,2u,UINT32_MAX}){auto bad=encoded;Set32(bad,8,version);FixCrc(bad);reject(bad);}
    for(uint32_t count:{0u,1u,3u,65u,UINT32_MAX}){auto bad=encoded;Set32(bad,12,count);FixCrc(bad);reject(bad);}
    auto magic=encoded;magic[0]='X';FixCrc(magic);reject(magic);
    reject(encoded,1);reject(encoded,0);reject(encoded,65);
    auto different=save;different[31]^=1;Snapshot out=sentinel;
    assert(!codec::Decode(encoded.data(),encoded.size(),2,different,catalog,out) && Same(out,sentinel));
    different=catalog;different[0]^=1;
    assert(!codec::Decode(encoded.data(),encoded.size(),2,save,different,out) && Same(out,sentinel));
    auto embedded=encoded;embedded[16]^=1;FixCrc(embedded);reject(embedded);
    embedded=encoded;embedded[48]^=1;FixCrc(embedded);reject(embedded);
    assert(!codec::Decode(nullptr,encoded.size(),2,save,catalog,out));
    assert(!codec::Decode(encoded.data(),std::numeric_limits<std::size_t>::max(),2,save,catalog,out));

    // Invalid encode calls cannot destroy a previously encoded result.
    const auto savedBytes=encoded;assert(!codec::Encode(original,0,save,catalog,encoded) && encoded==savedBytes);
    assert(!codec::Encode(original,65,save,catalog,encoded) && encoded==savedBytes);
    auto outside=original;outside[63]={1,0};assert(!codec::Encode(outside,2,save,catalog,encoded) && encoded==savedBytes);

    // Codec preserves all64 bits; the actual policy, not a narrowing conversion,
    // rejects oversized masks/durations and incomplete active-cooldown records.
    for(const State bad: {State{UINT64_MAX,0},State{1,UINT64_MAX},State{7,FourHoursMs+1},State{1,1},State{7,0}}){
        auto invalid=original;invalid[0]=bad;codec::Bytes wire;
        assert(codec::Encode(invalid,2,save,catalog,wire));
        Snapshot parsed{};assert(codec::Decode(wire.data(),wire.size(),2,save,catalog,parsed) && Same(parsed,invalid));
        const auto before=restored.Save();assert(!restored.Restore(parsed) && Same(before,restored.Save()));
    }
    // Capacity boundary, mixed byte order and all records: no native layout.
    Snapshot maximum{};for(std::size_t i=0;i<MaxPosts;++i)maximum[i]={0x0102030405060708ull+i,0x8877665544332211ull-i};
    codec::Bytes full;assert(codec::Encode(maximum,MaxPosts,save,catalog,full) && full.size()==1108);
    const uint8_t first[]{8,7,6,5,4,3,2,1,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88};
    assert(std::equal(std::begin(first),std::end(first),full.begin()+80));
    assert(codec::Decode(full.data(),full.size(),MaxPosts,save,catalog,out) && Same(out,maximum));
    std::puts("Outpost sidecar: exact little-endian format, save/catalog identity,CRC, bounds, transactional decode and Policy semantic rejection passed");
}
