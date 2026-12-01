#pragma once
#include <cstdint>
#include <cwctype>
#include <string>

namespace fc2::target {
struct Arguments { bool specified=false,valid=true;std::wstring directory; };
inline Arguments Parse(int argc,const wchar_t* const* argv) {
    Arguments result;
    for(int i=1;i<argc;++i) if(std::wstring(argv[i])==L"--game") {
        if(result.specified || i+1>=argc || !argv[i+1][0] || argv[i+1][0]==L'-') {
            result.valid=false;return result;
        }
        result.specified=true;result.directory=argv[++i];
    }
    return result;
}
// Pin shortcuts to the same game and preference directory on every launch.
inline std::wstring ShortcutArguments(const std::wstring& root) { return L"--game \""+root+L"\""; }
inline std::wstring ShortcutName(const std::wstring& edition,unsigned copy=1) {
    const auto suffix=copy>1?L" "+std::to_wstring(copy):L"";
    return L"Far Cry 2 VR ("+edition+L")"+suffix+L".lnk";
}
// Stable path identity for preference directories and launcher mutexes. This
// is not a security hash. Caller supplies a validated, absolute game root.
inline std::wstring ProfileId(std::wstring root) {
    for(auto& c:root) c=c==L'/'?L'\\':(wchar_t)std::towlower(c);
    while(root.size()>3 && root.back()==L'\\')root.pop_back();
    uint64_t hash=14695981039346656037ull;
    for(wchar_t c:root) { hash^=uint16_t(c);hash*=1099511628211ull; }
    std::wstring result=L"game-";
    for(int shift=60;shift>=0;shift-=4)result+=L"0123456789abcdef"[(hash>>shift)&15];
    return result;
}
}
