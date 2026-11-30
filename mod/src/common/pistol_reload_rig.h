#pragma once
#include <cstdint>
// Exact shipped pistol skeletons: all hashes and parents, independent of animated lengths.
template<class BoneT> static std::uint32_t PistolRigKey(const BoneT* b,int n) {
    if(!b || (n!=8 && n!=9)) return 0;
    if(n==8 && b[0].hash==0x3a19956cu && b[0].parent==-1 && b[1].hash==0x85bb2cd2u && b[1].parent==0 && b[2].hash==0x9bb5f9d3u && b[2].parent==0 && b[3].hash==0x42acfe7du && b[3].parent==0 && b[4].hash==0xe5733bf3u && b[4].parent==0 && b[5].hash==0xaf2676dau && b[5].parent==0 && b[6].hash==0xd431b68eu && b[6].parent==0 && b[7].hash==0xf8365443u && b[7].parent==0)return 0x08c66af9u;
    if(n==8 && b[0].hash==0x1a16de5du && b[0].parent==-1 && b[1].hash==0x85bb2cd2u && b[1].parent==0 && b[2].hash==0x9bb5f9d3u && b[2].parent==0 && b[3].hash==0x42acfe7du && b[3].parent==0 && b[4].hash==0xe5733bf3u && b[4].parent==0 && b[5].hash==0xaf2676dau && b[5].parent==0 && b[6].hash==0xd431b68eu && b[6].parent==0 && b[7].hash==0xf8365443u && b[7].parent==0)return 0x4e25cb7bu;
    if(n==9 && b[0].hash==0x2a38e029u && b[0].parent==-1 && b[1].hash==0xe5733bf3u && b[1].parent==0 && b[2].hash==0x9bb5f9d3u && b[2].parent==0 && b[3].hash==0x42acfe7du && b[3].parent==0 && b[4].hash==0xd431b68eu && b[4].parent==0 && b[5].hash==0xaf2676dau && b[5].parent==0 && b[6].hash==0xde8c7427u && b[6].parent==0 && b[7].hash==0x85bb2cd2u && b[7].parent==0 && b[8].hash==0xf8365443u && b[8].parent==0)return 0x2fa6d47eu;
    if(n==8 && b[0].hash==0xb90c5734u && b[0].parent==-1 && b[1].hash==0x9bb5f9d3u && b[1].parent==0 && b[2].hash==0x42acfe7du && b[2].parent==0 && b[3].hash==0xe5733bf3u && b[3].parent==0 && b[4].hash==0x85bb2cd2u && b[4].parent==0 && b[5].hash==0xd431b68eu && b[5].parent==0 && b[6].hash==0xaf2676dau && b[6].parent==0 && b[7].hash==0xf8365443u && b[7].parent==0)return 0x1caea95cu;
    return 0;
}
template<class BoneT> static bool PistolReloadRig(const BoneT* b,int n) { return PistolRigKey(b,n)!=0; }
