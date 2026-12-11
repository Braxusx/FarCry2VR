#pragma once
#include "outpost_cooldown.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fc2vr::outposts::savecodec {
using Digest=std::array<uint8_t,32>;
using Bytes=std::vector<uint8_t>;
inline constexpr std::array<uint8_t,8> Magic{{'F','C','2','O','P','C','D',0}};
inline constexpr uint32_t Version=1;
inline constexpr std::size_t HeaderBytes=80,RecordBytes=16,ChecksumBytes=4;
inline constexpr std::size_t MaxEncodedBytes=HeaderBytes+MaxPosts*RecordBytes+ChecksumBytes;

// All wire integers are explicit little endian. No struct layout, padding,
// pointer, engine clock or native save data is serialized here.
inline uint32_t Crc32(const uint8_t* bytes,std::size_t size) {
    uint32_t crc=0xffffffffu;
    for(std::size_t i=0;i<size;++i) {
        crc^=bytes[i];
        for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^((crc&1)?0xedb88320u:0u);
    }
    return ~crc;
}
namespace detail {
inline void Put32(uint8_t* p,uint32_t n){for(unsigned i=0;i<4;++i)p[i]=uint8_t(n>>(i*8));}
inline void Put64(uint8_t* p,uint64_t n){for(unsigned i=0;i<8;++i)p[i]=uint8_t(n>>(i*8));}
inline uint32_t Get32(const uint8_t* p){uint32_t n=0;for(unsigned i=0;i<4;++i)n|=uint32_t(p[i])<<(i*8);return n;}
inline uint64_t Get64(const uint8_t* p){uint64_t n=0;for(unsigned i=0;i<8;++i)n|=uint64_t(p[i])<<(i*8);return n;}
}

// The caller supplies hashes of the exact native save bytes and catalog used.
// A rejected encode/decode never replaces an existing output. Policy::Restore
// remains the authority for roster masks and allowed cooldown durations.
inline bool Encode(const Snapshot& state,std::size_t count,const Digest& save,
                   const Digest& catalog,Bytes& out) {
    if(!count || count>MaxPosts)return false;
    // Do not silently discard state outside the declared roster.
    for(std::size_t i=count;i<MaxPosts;++i)if(state[i].dead || state[i].remainingMs)return false;
    Bytes encoded(HeaderBytes+count*RecordBytes+ChecksumBytes,0);
    std::memcpy(encoded.data(),Magic.data(),Magic.size());
    detail::Put32(encoded.data()+8,Version);
    detail::Put32(encoded.data()+12,uint32_t(count));
    std::memcpy(encoded.data()+16,save.data(),save.size());
    std::memcpy(encoded.data()+48,catalog.data(),catalog.size());
    for(std::size_t i=0;i<count;++i) {
        auto* record=encoded.data()+HeaderBytes+i*RecordBytes;
        detail::Put64(record,state[i].dead);detail::Put64(record+8,state[i].remainingMs);
    }
    detail::Put32(encoded.data()+encoded.size()-ChecksumBytes,Crc32(encoded.data(),encoded.size()-ChecksumBytes));
    out.swap(encoded);return true;
}

inline bool Decode(const uint8_t* bytes,std::size_t size,std::size_t expectedCount,
                   const Digest& save,const Digest& catalog,Snapshot& out) {
    if(!bytes || !expectedCount || expectedCount>MaxPosts || size<HeaderBytes+ChecksumBytes || size>MaxEncodedBytes)return false;
    if(std::memcmp(bytes,Magic.data(),Magic.size()) || detail::Get32(bytes+8)!=Version)return false;
    const uint32_t count=detail::Get32(bytes+12);
    if(!count || count>MaxPosts || count!=expectedCount || size!=HeaderBytes+std::size_t(count)*RecordBytes+ChecksumBytes)return false;
    if(std::memcmp(bytes+16,save.data(),save.size()) || std::memcmp(bytes+48,catalog.data(),catalog.size()))return false;
    if(detail::Get32(bytes+size-ChecksumBytes)!=Crc32(bytes,size-ChecksumBytes))return false;
    Snapshot decoded{};
    for(std::size_t i=0;i<count;++i) {
        const auto* record=bytes+HeaderBytes+i*RecordBytes;
        decoded[i]={detail::Get64(record),detail::Get64(record+8)};
    }
    out=decoded;return true;
}
}
