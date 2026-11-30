#pragma once
#include <cstdint>

namespace fc2vr::dunia {
constexpr uint32_t Crc(const char* text) {
    uint32_t crc=~0u;
    while(*text) {
        crc^=static_cast<unsigned char>(*text++);
        for(int bit=0;bit<8;++bit) crc=(crc>>1)^(0xedb88320u & (0u-(crc&1u)));
    }
    return ~crc;
}
} // namespace fc2vr::dunia
