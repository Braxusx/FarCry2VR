#pragma once
#include <cstddef>
#include <cstdint>

namespace fc2vr {
inline std::uint32_t Crc32(const std::uint8_t* data, std::size_t length) {
    std::uint32_t crc=0xffffffffu;
    for(std::size_t i=0;i<length;++i) {
        crc^=data[i];
        for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    return ~crc;
}
} // namespace fc2vr
