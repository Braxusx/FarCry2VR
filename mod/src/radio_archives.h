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
} // namespace radio
