#pragma once

#include "game_language.h"
#include "common/notebook_language.h"
#include "common/crc32.h"
#include <cstring>
#include <vector>

namespace fc2vr::language {
inline Language SelectLanguage(const std::string& requested, const std::string& game, LANGID windows) {
    const auto& name = requested.empty() ? game : requested;
    if (!name.empty()) {
        for (std::size_t i = 0; i < languageCount; ++i)
            if (!_stricmp(name.c_str(), languageNames[i])) return static_cast<Language>(i);
        return Language::English; // An explicit unsupported game language still takes priority.
    }
    switch (PRIMARYLANGID(windows)) {
        case LANG_FRENCH: return Language::French;
        case LANG_GERMAN: return Language::German;
        case LANG_ITALIAN: return Language::Italian;
        case LANG_SPANISH: return Language::Spanish;
        case LANG_RUSSIAN: return Language::Russian;
        case LANG_CZECH: return Language::Czech;
        case LANG_HUNGARIAN: return Language::Hungarian;
        case LANG_POLISH: return Language::Polish;
        case LANG_CHINESE:
            if (SUBLANGID(windows) == SUBLANG_CHINESE_SIMPLIFIED ||
                SUBLANGID(windows) == SUBLANG_CHINESE_SINGAPORE) return Language::Chinese;
            break;
    }
    return Language::English;
}

// Match only the verified Western common index. Regional editions and custom
// font packs keep the full translations. Never write to the game archives.
inline bool WesternIndex(const std::wstring& bin) {
    constexpr DWORD length = 54868;
    const auto path = bin + L"..\\Data_Win32\\common.fat";
    std::vector<std::uint8_t> data(length);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    DWORD read = 0;
    const bool complete = GetFileSizeEx(file, &size) && size.QuadPart == length &&
                          ReadFile(file, data.data(), length, &read, nullptr) && read == length;
    CloseHandle(file);
    return complete && fc2vr::Crc32(data.data(), data.size()) == 0x41b9f79cu;
}

inline Language ForInstalledFont(Language selected, const std::wstring& bin) {
    Language fallback;
    switch (selected) {
        case Language::Polish:    fallback = Language::PolishWestern; break;
        case Language::Czech:     fallback = Language::CzechWestern; break;
        case Language::Hungarian: fallback = Language::HungarianWestern; break;
        case Language::Chinese:
        case Language::Russian:   fallback = Language::English; break;
        default: return selected;
    }
    return !bin.empty() && WesternIndex(bin) ? fallback : selected;
}

// A notebook package and all the controls it owns use one language throughout
// the session. The voice-only override remains separate in radio_archives.cpp.
inline Language DisplayLanguage() {
    static const auto language = [] {
        wchar_t path[MAX_PATH];
        const auto n = GetModuleFileNameW(nullptr, path, std::size(path));
        std::wstring bin;
        if (n && n < std::size(path)) {
            const std::wstring exe(path, n);
            bin = exe.substr(0, exe.find_last_of(L"\\/")+1);
        }
        const auto game = bin.empty() ? std::string{} : InitLanguage(bin + L"FC2Init.ini");
        return ForInstalledFont(SelectLanguage(CommandLanguage(false), game, GetUserDefaultUILanguage()), bin);
    }();
    return language;
}
} // namespace fc2vr::language
