#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace radio::archive {
using Bytes = std::vector<uint8_t>;
struct View {
    const uint8_t* data = nullptr;
    size_t size = 0;
    explicit operator bool() const { return data != nullptr; }
    View Slice(size_t offset, size_t length) const {
        return data && offset <= size && length <= size - offset ? View{data + offset,length} : View{};
    }
    uint32_t U32(size_t offset) const {
        if (!Slice(offset,4)) return 0;
        const uint8_t* p=data+offset;
        return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
    }
};
inline View ViewOf(const Bytes& bytes) { return {bytes.data(),bytes.size()}; }
struct Entry { uint64_t offset=0; uint32_t stored=0, expanded=0, scheme=0; };
enum class Lookup { Found, InvalidIndex, Missing, UnsupportedEntry };
inline Lookup FindEntry(View index,uint32_t nameHash,Entry& entry) {
    const uint32_t count=index.U32(12);
    if(index.size<16 || index.U32(0)!=0x46415432 || index.U32(4)!=5
       || count>2000000 || count>(index.size-16)/16) return Lookup::InvalidIndex;
    bool found=false;
    for(uint32_t i=0;i<count;++i) {
        const size_t at=16+size_t(i)*16;
        if(index.U32(at)!=nameHash)continue;
        if(found)return Lookup::InvalidIndex;
        found=true;
        const uint32_t meta=index.U32(at+4), size=index.U32(at+8);
        entry={uint64_t(index.U32(at+12))<<2 | (size>>30),size&0x3fffffffu,meta>>2,meta&3};
        if(!entry.scheme && !entry.expanded)entry.expanded=entry.stored;
        constexpr uint32_t maxClipBytes=8*1024*1024;
        if(entry.scheme>1 || !entry.expanded || !entry.stored || entry.expanded>maxClipBytes
           || entry.stored>maxClipBytes || (!entry.scheme && entry.expanded!=entry.stored))
            return Lookup::UnsupportedEntry;
    }
    return found ? Lookup::Found : Lookup::Missing;
}
inline bool Fits(const Entry& entry,uint64_t dataSize) {
    return entry.offset<=dataSize && entry.stored<=dataSize-entry.offset;
}
inline View SpkRecord(View bank,uint32_t id) {
    // SPK v1: ID table, then records with independent preambles and aligned payloads.
    const uint32_t count=bank.U32(4);
    if(bank.U32(0)!=0x53504b01 || !count || count>4096 || !bank.Slice(8,size_t(count)*4))return {};
    size_t at=8+size_t(count)*4;
    for(uint32_t i=0;i<count;++i) {
        if(!bank.Slice(at,4))return {};
        const uint32_t words=bank.U32(at);
        if(words>4096 || !bank.Slice(at,8+size_t(words)*4))return {};
        at+=4+size_t(words)*4;
        const uint32_t bytes=bank.U32(at);
        at+=4;
        const View record=bank.Slice(at,bytes);
        if(!record)return {};
        if(bank.U32(8+size_t(i)*4)==id)return record;
        at=(at+bytes+3)&~size_t(3);
    }
    return {};
}
inline View SpkOgg(View bank,uint32_t id,uint32_t subtitle) {
    if(!bank.Slice(16,8) || bank.U32(16)<1 || bank.U32(20)!=subtitle)return {};
    const auto record=SpkRecord(bank,id);
    if(record.U32(32)!=0x30000000 || record.U32(4)!=40 || record.size<=40)return {};
    return record.Slice(40,record.size-40);
}
inline bool HasBarkLink(View bank) {
    const auto event=SpkRecord(bank,0x004aee14);
    if(event.U32(32)!=0x10000000 || event.U32(48)!=0x004aee12)return false;
    const auto sample=SpkRecord(bank,0x004aee12);
    return sample.U32(32)==0x20000000 && sample.U32(44)==1 && sample.U32(68)==0x004aee0c;
}
inline View SbaoOgg(View entry) {
    const size_t offset=entry.U32(4);
    if(offset<40 || offset>=entry.size)return {};
    const auto ogg=entry.Slice(offset,entry.size-offset);
    return ogg.U32(0)==0x5367674f ? ogg : View{};
}
inline uint32_t Crc32(View bytes) {
    uint32_t crc=0xffffffffu;
    for(size_t i=0;i<bytes.size;++i) {
        crc^=bytes.data[i];
        for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    return ~crc;
}
struct Fingerprint { uint32_t rate; size_t frames; uint32_t crc; };
inline bool Matches(Fingerprint expected,uint32_t rate,size_t frames,View pcm) {
    return rate==expected.rate && frames==expected.frames && pcm.size%2==0 &&
        pcm.size/2==frames && Crc32(pcm)==expected.crc;
}
} // namespace radio::archive
