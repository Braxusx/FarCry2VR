#pragma once

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <iterator>
#include <string>

namespace fc2vr::language {
inline std::string NormalizeLanguage(std::string name) {
    for(auto& ch:name)if(ch>='A' && ch<='Z')ch+=32;
    if(name=="zh-tw" || name=="zh_tw" || name=="zh-hk" || name=="zh_hk" ||
       name.rfind("zh-hant",0)==0 || name.rfind("zh_hant",0)==0) return "tchinese";
    const auto separator=name.find_first_of("-_");
    if(separator!=std::string::npos)name.resize(separator);
    struct Alias { const char* code; const char* name; };
    constexpr Alias aliases[]={{"en","english"},{"fr","french"},{"de","german"},{"it","italian"},
        {"es","spanish"},{"pl","polish"},{"ru","russian"},{"ja","japanese"},{"cz","czech"},
        {"cs","czech"},{"ko","korean"},{"pt","portuguese"},{"hu","hungarian"},
        {"eng","english"},{"fre","french"},{"fra","french"},{"ger","german"},{"deu","german"},
        {"ita","italian"},{"spa","spanish"},{"rus","russian"},{"cze","czech"},{"ces","czech"},
        {"pol","polish"},{"hun","hungarian"},{"chs","chinese"},{"zh","chinese"},{"schinese","chinese"},{"simplifiedchinese","chinese"},{"chinesesimplified","chinese"}};
    for(const auto& alias:aliases)if(name==alias.code)return alias.name;
    return !name.empty() && name.size()<=24 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz")==std::string::npos ? name : "";
}

inline std::string ParseLanguage(int argc, const wchar_t* const* argv, bool audio) {
    std::string requested;
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring option = argv[i];
        const auto equal = option.find(L'=');
        const auto key = option.substr(0, equal);
        const bool voice = !_wcsicmp(key.c_str(), L"-audiolanguage");
        if (!voice && _wcsicmp(key.c_str(), L"-language") && _wcsicmp(key.c_str(), L"-gameprofile_language")) continue;
        const auto value = equal != std::wstring::npos ? option.substr(equal+1)
            : i+1 < argc && argv[i+1][0] != L'-' ? std::wstring(argv[++i]) : L"";
        if ((voice && !audio) || value.empty() || value.find_first_not_of(
                L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_0123456789") != std::wstring::npos) continue;
        const auto name = NormalizeLanguage({value.begin(), value.end()});
        if (!name.empty()) requested = name;
    }
    return requested;
}

inline std::string CommandLanguage(bool audio) {
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    auto requested = ParseLanguage(argc, argv, audio);
    if (argv) LocalFree(argv);
    return requested;
}

inline std::string InitLanguage(const std::wstring& path) {
    wchar_t value[64]{};
    const auto n = GetPrivateProfileStringW(L"FC2_INIT", L"language", L"", value,
                                            std::size(value), path.c_str());
    if (!n || n >= std::size(value)-1 || !std::all_of(value,value+n,[](wchar_t ch){return ch < 128;})) return {};
    return NormalizeLanguage({value, value+n});
}

} // namespace fc2vr::language
