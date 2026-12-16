#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace fc2vr::nitro_audio {
constexpr int DefaultVolume=120, MaxVolume=200;
constexpr size_t HeaderSize=44;
constexpr size_t MaxWaveSize=128*1024;

inline bool ValidWave(const std::vector<uint8_t>& wave) {
    if(wave.size()<=HeaderSize || wave.size()>MaxWaveSize || wave.size()%2) return false;
    const uint8_t format[]={
        'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,
        0x80,0xbb,0,0,0x00,0x77,1,0,2,0,16,0,'d','a','t','a',
    };
    uint32_t riffSize=0,dataSize=0;
    std::memcpy(&riffSize,wave.data()+4,4);
    std::memcpy(&dataSize,wave.data()+40,4);
    return std::memcmp(wave.data(),"RIFF",4)==0 && riffSize==wave.size()-8 &&
        std::memcmp(wave.data()+8,format,sizeof(format))==0 && dataSize==wave.size()-HeaderSize;
}

inline int16_t ScaleSample(int16_t sample,int percent) {
    if(percent==100) return sample;
    float level=std::abs(int(sample))*(float(percent)/100.f);
    constexpr float fullScale=32767.f, knee=fullScale*.90f;
    if(percent>100 && level>knee) {
        const float excess=level-knee, headroom=fullScale-knee;
        // Keep the requested gain below the knee and compress peaks smoothly.
        level=knee+headroom*excess/(headroom+excess);
    }
    return static_cast<int16_t>(std::lround(sample<0 ? -level : level));
}

inline std::vector<uint8_t> WithVolume(const std::vector<uint8_t>& source,int percent) {
    if(!ValidWave(source)) return {};
    percent=std::clamp(percent,0,MaxVolume);
    auto wave=source;
    for(size_t pos=HeaderSize; pos<wave.size(); pos+=sizeof(int16_t)) {
        int16_t sample=0;
        std::memcpy(&sample,wave.data()+pos,sizeof(sample));
        sample=ScaleSample(sample,percent);
        std::memcpy(wave.data()+pos,&sample,sizeof(sample));
    }
    return wave;
}
} // namespace fc2vr::nitro_audio
