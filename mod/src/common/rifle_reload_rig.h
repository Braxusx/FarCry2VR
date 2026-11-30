#pragma once
#include <cstdint>

inline constexpr std::uint32_t DragunovKey=0xd3f3fb35;
inline constexpr std::uint32_t AS50Key=0xdee682f4;
inline constexpr std::uint32_t M1903Key=0x3f2a9792;
inline constexpr std::uint32_t M16Key=0x754de9d0;
inline constexpr std::uint32_t Mp5Key=0x388ad603;

struct RifleReloadParts {
    std::uint32_t key=0;
    std::uint32_t handle=0, linked=0;
    float reach=.12f, stroke=.065f, linkedStroke=0, rackThreshold=.04f;
    bool seatByMagazine=false;
};

// Exact first-person XBG bone order and parent links. G3 and M16 motion
// comes from the shipped first-person reload clips.
template<class Bone>
RifleReloadParts RifleReloadRig(const Bone* bones,int count) {
    static constexpr std::uint32_t ak47[]={
        0x7db4d49d,0x42acfe7d,0x9bb5f9d3,0x85bb2cd2,0xde8c7427,
        0xaf2676da,0xd431b68e,0xe5733bf3,0xf8365443
    };
    static constexpr std::uint32_t fal[]={
        0xfe713383,0x9bb5f9d3,0x42acfe7d,0xd431b68e,
        0x85bb2cd2,0xaf2676da,0xe5733bf3,0xf8365443
    };
    static constexpr std::uint32_t g3[]={
        0x7a76ccdb,0xe5733bf3,0x9bb5f9d3,0x42acfe7d,0xd431b68e,
        0xaf2676da,0x85bb2cd2,0xd8d2cba5,0xf8365443
    };
    static constexpr std::uint32_t m16[]={
        0x8ee455aa,0x9bb5f9d3,0x42acfe7d,0xd431b68e,0xaf2676da,0x85bb2cd2,
        0xbc6294d0,0x4aebf7f3,0xe5733bf3,0xf8365443,0xf1ffce61
    };
    static constexpr std::uint32_t uzi[]={
        0x74887dc9,0x9bb5f9d3,0x42acfe7d,0xd431b68e,0xaf2676da,
        0x85bb2cd2,0xbc6294d0,0xd79e3b49,0xf8365443
    };
    static constexpr std::uint32_t mac10[]={
        0x4fceb9e4,0x9bb5f9d3,0x42acfe7d,0xd431b68e,0xaf2676da,
        0x85bb2cd2,0xd79e3b49,0xf8365443
    };
    static constexpr std::uint32_t mp5[]={
        0x0bae90cc,0xe5733bf3,0x9bb5f9d3,0x42acfe7d,0xd431b68e,
        0xaf2676da,0x85bb2cd2,0xd8d2cba5,0xf8365443
    };
    static constexpr std::uint32_t m1903[]={
        0x523f40fb,0x9bb5f9d3,0x42acfe7d,0xd431b68e,
        0xaf2676da,0xf1ffce61,0x85bb2cd2,0xf8365443
    };
    static constexpr std::uint32_t usas[]={
        0xd1ea747f,0xe5733bf3,0x85bb2cd2,0x9bb5f9d3,0x42acfe7d,
        0x4aebf7f3,0xaf2676da,0xd431b68e,0xd8d2cba5,0xf8365443
    };
    static constexpr std::uint32_t dragunov[]={
        0x1e13b03b,0x9bb5f9d3,0x42acfe7d,0x2365743e,0xaf2676da,
        0xf1ffce61,0x85bb2cd2,0xd8d2cba5,0xf8365443
    };
    static constexpr std::uint32_t as50[]={
        0xe8fe82b7,0xf1ffce61,0xaf2676da,0x9bb5f9d3,0x42acfe7d,
        0xd431b68e,0x85bb2cd2,0xd8d2cba5,0xf8365443
    };
    if(!bones||count<8||count>11)return {};
    const std::uint32_t* hashes=nullptr;
    RifleReloadParts parts;
    if(count==8 && bones[0].hash==mac10[0]) {hashes=mac10;parts={0x3a634882,0x85bb2cd2,0,.105f,.072f};}
    else if(count==8 && bones[0].hash==m1903[0]) {hashes=m1903;parts={M1903Key,0x85bb2cd2,0,.15f,.079f,0,.055f,true};}
    else if(count==8) {hashes=fal;parts={0x03c7fc2e,0x85bb2cd2};}
    else if(count==9 && bones[0].hash==g3[0]) {hashes=g3;parts={0x4d786da0,0xe5733bf3,0,.105f,.0895f};}
    else if(count==9 && bones[0].hash==uzi[0]) {hashes=uzi;parts={0x926f7164,0x85bb2cd2,0xd79e3b49,.105f,.086f,.086f};}
    else if(count==9 && bones[0].hash==mp5[0]) {
        // The stock reload moves the whole MP5. In VR, move the forward
        // ACCESSORY part along its own track and keep the chamber cover still.
        hashes=mp5;parts={Mp5Key,0xe5733bf3,0,.09f,.07f,0,.05f,true};
    }
    else if(count==9 && bones[0].hash==dragunov[0]) {hashes=dragunov;parts={DragunovKey,0x85bb2cd2,0,.11f,.0912f,0,.06f,true};}
    else if(count==9 && bones[0].hash==as50[0]) {hashes=as50;parts={AS50Key,0x85bb2cd2,0,.11f,.2304f,0,.13f,true};}
    else if(count==9) {hashes=ak47;parts={0x003d369c,0x85bb2cd2};}
    else if(count==10) {hashes=usas;parts={0xc27eac88,0xe5733bf3,0,.105f,.1478f,0,.10f,true};}
    else if(count==11) {
        // STOCK is the small rear handle on this XBG. SLIDE moves with it.
        hashes=m16;parts={M16Key,0xbc6294d0,0x85bb2cd2,.085f,.0447f,.077f};
    }
    if(!hashes)return {};
    for(int i=0;i<count;++i)
        if(bones[i].hash!=hashes[i]||bones[i].parent!=(i?0:-1))return {};
    return parts;
}
