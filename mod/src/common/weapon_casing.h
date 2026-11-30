#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cmath>

namespace fc2vr::weapons {

// CPawnEvent SpawnParticleEvent helper. Cdecl, seven borrowed arguments.
// These six bytes end at an instruction boundary in both verified editions.
inline constexpr std::uint32_t CasingSpawnGog = 0x10139E80u;
inline constexpr std::uint32_t CasingSpawnSteam = 0x1013A800u;
inline constexpr unsigned char CasingSpawnPrologue[] = {0x55,0x8B,0xEC,0x83,0xE4,0xF0};

struct CasingArguments {
    std::uintptr_t pawn=0, particle=0, bone=0, position=0, rotation=0, eventName=0, part=0;
};

// Value data only: never retain an animation object, native string buffer, pawn
// reference or particle handle. The current pawn is revalidated at delivery.
struct CasingDescriptor {
    char text[4][64]{}; // particle, bone, native sTagName, part
    float position[3]{}, rotation[3]{};
};

template<class Reader>
bool ReadCasingString(std::uintptr_t address, Reader read, char (&value)[64]) {
    unsigned char native[0x1C]{};
    if (!address || address > UINTPTR_MAX-sizeof native || !read(address,native,sizeof native)) return false;
    std::uint32_t length=0,capacity=0;
    std::memcpy(&length,native+0x14,4);
    std::memcpy(&capacity,native+0x18,4);
    if (length>=sizeof value || capacity<length || capacity>INT32_MAX) return false;
    char copy[64]{};
    if (capacity<16) {
        // Shipped basic_string uses a 16-byte SSO array and capacity 15.
        if (capacity!=15 || length>=16) return false;
        std::memcpy(copy,native+4,length+1);
    } else {
        std::uint32_t pointer=0;
        std::memcpy(&pointer,native+4,4);
        const auto source=static_cast<std::uintptr_t>(pointer);
        if (!source || source>UINTPTR_MAX-length-1 || !read(source,copy,length+1)) return false;
    }
    if (copy[length]!='\0') return false;
    for (std::uint32_t i=0;i<length;++i) if (copy[i]=='\0') return false;
    std::memcpy(value,copy,sizeof value);
    return true;
}

enum class CasingKind { Ithaca, M1903 };
inline const char* CasingParticle(CasingKind kind) {
    return kind==CasingKind::M1903?"Weapons.Weapons.Brass_AK47":"Weapons.Weapons.Brass_Ithaca";
}
inline const char* CasingPart(CasingKind kind) {
    return kind==CasingKind::M1903?"Sniper_M1903":"Ithaca";
}
inline bool IsCasing(const CasingDescriptor& value,CasingKind kind) {
    // Bounded comparisons also make public replay fail closed for malformed
    // descriptors. Match the shipped CPawnEvent, not any generic shell effect.
    for (const auto& text:value.text) if (!std::memchr(text,0,sizeof text)) return false;
    if (std::strcmp(value.text[0],CasingParticle(kind))
        || std::strcmp(value.text[1],"FX_CASING") || std::strcmp(value.text[3],CasingPart(kind))) return false;
    for (int i=0;i<3;++i)
        if (!std::isfinite(value.position[i]) || !std::isfinite(value.rotation[i])) return false;
    return true;
}
inline bool IsIthacaCasing(const CasingDescriptor& value) {return IsCasing(value,CasingKind::Ithaca);}

// Caller establishes exact local manual-pump owner and excludes reload/jam.
// Reader(address,output,size) safely copies native memory. Failure preserves out.
template<class Reader>
bool CaptureCasing(const CasingArguments& args, Reader read, CasingDescriptor& out,CasingKind kind) {
    CasingDescriptor value;
    if (!args.pawn || !ReadCasingString(args.particle,read,value.text[0])
        || std::strcmp(value.text[0],CasingParticle(kind))
        || !ReadCasingString(args.bone,read,value.text[1])
        || std::strcmp(value.text[1],"FX_CASING")
        || !ReadCasingString(args.part,read,value.text[3])
        || std::strcmp(value.text[3],CasingPart(kind))
        || !ReadCasingString(args.eventName,read,value.text[2])
        || !args.position || args.position>UINTPTR_MAX-sizeof value.position
        || !args.rotation || args.rotation>UINTPTR_MAX-sizeof value.rotation
        || !read(args.position,value.position,sizeof value.position)
        || !read(args.rotation,value.rotation,sizeof value.rotation)
        || !IsCasing(value,kind)) return false;
    out=value;
    return true;
}
template<class Reader>
bool CaptureIthacaCasing(const CasingArguments& args,Reader read,CasingDescriptor& out) {
    return CaptureCasing(args,read,out,CasingKind::Ithaca);
}

// Native helper reads only +4 (SSO buffer or pointer), +14 length and +18
// capacity. It converts each string to a hash/resource ID, never copying the
// string object, retaining its buffer, mutating it, or destroying it. Therefore
// a borrowed view is valid for this synchronous helper only; never pass this
// representation to a native string assignment/destructor or other API.
struct BorrowedCasingString { alignas(4) unsigned char bytes[0x1C]{}; };
inline bool MakeBorrowedCasingString(const char (&text)[64], BorrowedCasingString& out) {
    const auto end=static_cast<const char*>(std::memchr(text,0,sizeof text));
    if (!end) return false;
    const auto length=static_cast<std::uint32_t>(end-text);
    BorrowedCasingString value;
    std::uint32_t capacity=15;
    if (length<16) std::memcpy(value.bytes+4,text,length+1);
    else {
        const auto address=reinterpret_cast<std::uintptr_t>(text);
        if (address>UINT32_MAX) return false;
        const auto pointer=static_cast<std::uint32_t>(address);
        std::memcpy(value.bytes+4,&pointer,4);
        capacity=length;
    }
    std::memcpy(value.bytes+0x14,&length,4);
    std::memcpy(value.bytes+0x18,&capacity,4);
    out=value;
    return true;
}

template<class Original>
bool ReplayCasing(const CasingDescriptor& value, std::uintptr_t pawn, Original original,CasingKind kind) {
    if (!pawn || !IsCasing(value,kind)) return false;
    BorrowedCasingString strings[4];
    for (int i=0;i<4;++i) if (!MakeBorrowedCasingString(value.text[i],strings[i])) return false;
    original(reinterpret_cast<void*>(pawn),static_cast<const void*>(strings[0].bytes),
             static_cast<const void*>(strings[1].bytes),value.position,value.rotation,
             static_cast<const void*>(strings[2].bytes),static_cast<const void*>(strings[3].bytes));
    return true;
}
template<class Original>
bool ReplayIthacaCasing(const CasingDescriptor& value,std::uintptr_t pawn,Original original) {
    return ReplayCasing(value,pawn,original,CasingKind::Ithaca);
}

// One exact native shot generation, serialized by the caller. Rear can arrive
// before or after the native animation event. Neither alone emits a casing.
// A provisional event observed inside native Fire must await confirmation.
class CasingCycle {
    std::uint64_t owner_=0,cycle_=0;
    bool confirmed_=false,captured_=false,rear_=false,delivered_=false;
    CasingKind kind_=CasingKind::Ithaca;
    CasingDescriptor descriptor_{};
    bool Matches(std::uint64_t owner,std::uint64_t cycle) const {
        return owner && cycle && owner==owner_ && cycle==cycle_;
    }
public:
    bool Active(std::uint64_t owner,std::uint64_t cycle) const { return Matches(owner,cycle); }
    void Reset() { *this={}; }
    void BeginShot(std::uint64_t owner,std::uint64_t cycle,CasingKind kind=CasingKind::Ithaca) {
        Reset();
        if (owner && cycle) { owner_=owner;cycle_=cycle;kind_=kind; }
    }
    bool ConfirmShot(std::uint64_t owner,std::uint64_t cycle) {
        if (!Matches(owner,cycle)) return false;
        confirmed_=true;
        return true;
    }
    void CancelShot(std::uint64_t owner,std::uint64_t cycle) {
        if (Matches(owner,cycle) && !confirmed_) Reset();
    }
    bool Capture(std::uint64_t owner,std::uint64_t cycle,const CasingDescriptor& value) {
        if (!Matches(owner,cycle) || !IsCasing(value,kind_)) return false;
        if (!captured_) { descriptor_=value;captured_=true; }
        // Matching duplicate/late events remain suppressed after delivery.
        return true;
    }
    bool Rear(std::uint64_t owner,std::uint64_t cycle) {
        if (!Matches(owner,cycle)) return false;
        rear_=true;
        return true;
    }
    bool Take(std::uint64_t owner,std::uint64_t cycle,CasingDescriptor& out) {
        if (!Matches(owner,cycle) || !confirmed_ || !captured_ || !rear_ || delivered_) return false;
        out=descriptor_;delivered_=true;
        return true;
    }
};

} // namespace fc2vr::weapons
