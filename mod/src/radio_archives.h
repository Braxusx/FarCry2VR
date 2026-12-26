#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace radio {
struct ArchivedAnnouncement {
    const char* name = nullptr;
    uint32_t rate = 0;
    std::vector<int16_t> mono;
};
std::vector<ArchivedAnnouncement> LoadGameAnnouncements(const std::wstring& bin);
bool LoadWatchAssets(const std::wstring& bin,std::vector<uint8_t>& mesh,
                     std::vector<uint8_t>& dial,std::vector<uint8_t>& strap);
} // namespace radio
