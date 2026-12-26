#pragma once
#include "dlss_skin_shader.h"
#include <bcrypt.h>
#include <atomic>

// GOG DX10 captures 6368 and 8603. Only the matched road programs use
// this patch. LayerOffset is also present in unrelated decal programs.
namespace road_vertex {
struct Profile {
    size_t bytes, instruction;
    const char* name;
    const char* sha256;
};
inline constexpr Profile profiles[]={
    {4320,114,"depth","ddc069c244d1a19d7f29e3c6b5a4c00c119ab6b42ac3b29a6f10c47ce9829098"},
    {7712,150,"colour","4c407114070fdc7354d046d5abff75503e0432b52eadfa51caeceed7be82a3c0"},
    {7264,147,"colour-alt","22030eba48dd970aafed3577aba5888a506ebf2b5af466edc17ba6fb01381805"}
};
inline bool enabled=true;
inline std::atomic<unsigned> applied{0},rejected{0};
inline const Profile* Match(const void* data,size_t n){
    if(!enabled || !data)return nullptr;
    const Profile* p=nullptr;
    for(const auto& item:profiles)if(item.bytes==n)p=&item;
    if(!p || memcmp(data,"DXBC",4))return nullptr;
    BCRYPT_ALG_HANDLE provider=nullptr;
    if(BCryptOpenAlgorithmProvider(&provider,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return nullptr;
    BCRYPT_HASH_HANDLE h=nullptr;
    unsigned char sum[32];
    bool ok=BCryptCreateHash(provider,&h,nullptr,0,nullptr,0,0)>=0 &&
        BCryptHashData(h,(PUCHAR)data,ULONG(n),0)>=0 && BCryptFinishHash(h,sum,sizeof sum,0)>=0;
    if(h)BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(provider,0);
    if(!ok)return nullptr;
    constexpr char hex[]="0123456789abcdef";
    for(unsigned i=0;i<32;i++)if(hex[sum[i]>>4]!=p->sha256[2*i] || hex[sum[i]&15]!=p->sha256[2*i+1])return nullptr;
    return p;
}
inline dlss_skin_shader::Words RemoveFixedOffset(const void* bytes,size_t n,const Profile& profile){
    using namespace dlss_skin_shader;
    auto chunks=Parse(bytes,n);auto* w=Find(chunks,Code);
    const size_t k=profile.instruction;
    if(!w || w->size()<k+19)return {};
    auto a=w->data()+k;
    // Require scalar MAD(distanceFactor, 3, cb0[11].x) followed by
    // position = offset * unitEyeRay + decodedVertex.
    if(a[0]!=0x0a000032 || a[5]!=0x4001 || a[6]!=0x40400000 ||
       a[7]!=0x20800a || a[8]!=0 || a[9]!=11 || a[10]!=0x09000032 ||
       a[11]!=0x100072 || a[14]!=a[2] || a[17]!=0x100246 || a[18]!=1)return {};
    // Trace14 Mode 1. MUL retains 3 * min(distance / 128, 1).
    // Keep offsets of subsequent instructions unchanged.
    a[0]=0x07000038;std::fill_n(a+7,3,0x0100003au);
    return Assemble(chunks);
}
}
