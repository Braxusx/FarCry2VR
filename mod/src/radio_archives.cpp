#include "radio_archives.h"
#include "common/radio_archive.h"
#include "log.h"
#include "../../launcher/third_party/lzokay/lzokay.hpp"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>
#include <cwctype>
#include <stdexcept>
#include <memory>

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
namespace {
// Adapt the decoder's typed sort calls without adding a CRT DLL import.
template <typename T, typename Compare>
void SortVorbis(T* data, size_t count, size_t, Compare compare)
{
    std::sort(data, data + count, [compare](const T& a, const T& b) {
        return compare(&a, &b) < 0;
    });
}
}

#define qsort SortVorbis
#include "../third_party/stb/stb_vorbis.c"
#undef qsort

namespace radio {
namespace {
using namespace archive;

struct ClipSpec {
    const char* name;
    const char* entry;
    uint32_t hash, audio, subtitle, compressedCrc;
    Fingerprint pcm;
};
// CRCs use signed 16-bit little-endian mono decoded by the pinned stb_vorbis.
constexpr ClipSpec clips[]={
    {"This Is Liberation Radio","404e7c25.spk",0x566f0f5e,0x004e7c25,4559561,0xbe124892,{22050,39601,0xea1f99df}},
    {"The Enemy Is Everywhere","404e7c0b.spk",0x9194bd8e,0x004e7c0b,4559552,0x74ed4774,{22050,230672,0xb4fa993d}},
    {"Lake Road Preserve","404e7bf8.spk",0x9f978aba,0x004e7bf8,4559557,0x3be5cfe1,{22050,347184,0x0834753c}},
    {"We Play This Music","404e7c18.spk",0x286bb941,0x004e7c18,4559565,0x8ab07189,{22050,142648,0xe4a3c20f}},
    {"This Is Your Country","004aee0c.sbao",0x78164f74,0x004aee0c,4910612,0xd1d9701e,{32000,446165,0xc54dc422}},
};

std::wstring Parent(const std::wstring& path) {
    const auto slash=path.find_last_of(L"\\/");
    return slash==std::wstring::npos?L"":path.substr(0,slash);
}
std::wstring Wide(const std::string& ascii) { return {ascii.begin(),ascii.end()}; }
struct ReadOnlyFile {
    HANDLE handle;
    uint64_t length=0;
    explicit ReadOnlyFile(const std::wstring& path):
        handle(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,nullptr)) {
        LARGE_INTEGER size{};
        if(handle!=INVALID_HANDLE_VALUE && GetFileSizeEx(handle,&size) && size.QuadPart>0)
            length=static_cast<uint64_t>(size.QuadPart);
    }
    ~ReadOnlyFile(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);}
    ReadOnlyFile(const ReadOnlyFile&)=delete;
    ReadOnlyFile& operator=(const ReadOnlyFile&)=delete;
    bool Read(uint64_t offset,Bytes& bytes) const {
        LARGE_INTEGER position{};
        position.QuadPart=static_cast<LONGLONG>(offset);
        DWORD read=0;
        return SetFilePointerEx(handle,position,nullptr,FILE_BEGIN) &&
            ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr) &&
            read==bytes.size();
    }
};
Bytes ReadSmall(const std::wstring& path,size_t maximum) {
    const ReadOnlyFile file(path);
    if(!file.length || file.length>maximum)return {};
    Bytes bytes(static_cast<size_t>(file.length));
    return file.Read(0,bytes)?std::move(bytes):Bytes{};
}
std::string ReadText(const std::wstring& path) {
    const auto bytes=ReadSmall(path,1024*1024);
    if(bytes.empty())return {};
    if(bytes.size()>2 && bytes[0]==0xff && bytes[1]==0xfe) {
        std::string text;
        for(size_t i=2;i+1<bytes.size();i+=2)text.push_back(bytes[i+1]? '?':char(bytes[i]));
        return text;
    }
    return {bytes.begin(),bytes.end()};
}
std::string NormalizeLanguage(std::string name) {
    for(auto& ch:name)if(ch>='A' && ch<='Z')ch+=32;
    const auto separator=name.find_first_of("-_");
    if(separator!=std::string::npos)name.resize(separator);
    struct Alias { const char* code; const char* name; };
    constexpr Alias aliases[]={{"en","english"},{"fr","french"},{"de","german"},{"it","italian"},
        {"es","spanish"},{"pl","polish"},{"ru","russian"},{"ja","japanese"},{"cz","czech"},
        {"cs","czech"},{"ko","korean"},{"pt","portuguese"},{"hu","hungarian"}};
    for(const auto& alias:aliases)if(name==alias.code)return alias.name;
    return !name.empty() && name.size()<=24 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz")==std::string::npos ? name : "";
}
std::string DetectLanguage(const std::wstring& game) {
    int argc=0;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    std::string requested;
    for(int i=1;argv && i<argc;++i) {
        std::wstring option=argv[i];
        const auto equal=option.find(L'=');
        std::wstring key=option.substr(0,equal);
        for(auto& ch:key)ch=std::towlower(ch);
        if(key!=L"-language" && key!=L"-audiolanguage" && key!=L"-gameprofile_language")continue;
        const std::wstring value=equal!=std::wstring::npos ? option.substr(equal+1)
            : i+1<argc ? argv[++i] : L"";
        requested=NormalizeLanguage({value.begin(),value.end()});
    }
    if(argv)LocalFree(argv);
    if(!requested.empty())return requested;

    wchar_t documents[MAX_PATH]{};
    if(SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_PERSONAL,nullptr,SHGFP_TYPE_CURRENT,documents))) {
        auto profile=ReadText(std::wstring(documents)+L"\\My Games\\Far Cry 2\\GamerProfile.xml");
        for(auto& ch:profile)if(ch>='A' && ch<='Z')ch+=32;
        for(const auto* field:{"audiolanguage=\"","voicelanguage=\"","language=\""}) {
            const size_t at=profile.find(field);
            if(at==std::string::npos)continue;
            const size_t start=at+std::strlen(field), end=profile.find('"',start);
            if(end==std::string::npos)continue;
            requested=NormalizeLanguage(profile.substr(start,end-start));
            if(!requested.empty())return requested;
        }
    }
    const auto common=Parent(game),steamapps=Parent(common);
    if(!steamapps.empty() && _wcsicmp(common.c_str()+steamapps.size()+1,L"common")==0) {
        const auto manifest=ReadText(steamapps+L"\\appmanifest_19900.acf");
        const size_t at=manifest.find("\"language\"");
        if(at!=std::string::npos) {
            const auto start=manifest.find('"',at+10);
            const auto end=start==std::string::npos?start:manifest.find('"',start+1);
            if(end!=std::string::npos) {
                requested=NormalizeLanguage(manifest.substr(start+1,end-start-1));
                if(!requested.empty())return requested;
            }
        }
    }

    // Some standalone copies have no language field. Infer it only from an
    // unambiguous pair of installed localized archives.
    const auto data=game+L"\\Data_Win32";
    WIN32_FIND_DATAW item{};
    const HANDLE files=FindFirstFileW((data+L"\\sound_*.fat").c_str(),&item);
    if(files!=INVALID_HANDLE_VALUE) {
        do {
            const std::wstring file=item.cFileName;
            if(item.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY || file.size()<11)continue;
            const auto lang=file.substr(6,file.size()-10);
            const auto name=NormalizeLanguage({lang.begin(),lang.end()});
            if(name.empty())continue;
            const auto world=data+L"\\worlds\\worlds_"+Wide(name)+L".fat";
            const DWORD attributes=GetFileAttributesW(world.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES || attributes&FILE_ATTRIBUTE_DIRECTORY)continue;
            if(!requested.empty() && requested!=name) { requested="english"; break; }
            requested=name;
        } while(FindNextFileW(files,&item));
        FindClose(files);
    }
    return requested.empty()?"english":requested;
}

class GameArchive {
    std::string label;
    Bytes index;
    ReadOnlyFile data;
public:
    GameArchive(const std::wstring& directory,const std::string& name):
        label(name),index(ReadSmall(directory+L"\\"+Wide(name)+L".fat",32*1024*1024)),
        data(directory+L"\\"+Wide(name)+L".dat") {
        if(index.empty() || !data.length)LOG("radio: %s FAT/DAT pair missing or unreadable",label.c_str());
    }
    Bytes Read(uint32_t hash,const char* name) {
        if(index.empty() || !data.length)return {};
        Entry entry;
        const auto result=FindEntry(ViewOf(index),hash,entry);
        if(result!=Lookup::Found) {
            const char* reason=result==Lookup::Missing?"entry missing":
                result==Lookup::UnsupportedEntry?"unsupported entry encoding or size":"invalid FAT2 index";
            LOG("radio: %s/%s: %s",label.c_str(),name,reason);
            return {};
        }
        if(!Fits(entry,data.length)) {
            LOG("radio: %s/%s: entry is outside DAT bounds",label.c_str(),name);
            return {};
        }
        Bytes packed(entry.stored);
        if(!data.Read(entry.offset,packed)) {
            LOG("radio: %s/%s: read failed",label.c_str(),name);
            return {};
        }
        if(!entry.scheme)return packed;
        Bytes expanded(entry.expanded);
        size_t written=0;
        if(lzokay::decompress(packed.data(),packed.size(),expanded.data(),expanded.size(),written)
           !=lzokay::EResult::Success || written!=expanded.size()) {
            LOG("radio: %s/%s: LZO decode failed",label.c_str(),name);
            return {};
        }
        return expanded;
    }
};

ArchivedAnnouncement LoadClip(const ClipSpec& spec,GameArchive& worlds,GameArchive& sound,
                              const std::string& language) {
    Bytes bytes;
    View ogg;
    if(spec.audio==0x004aee0c) {
        const auto bank=worlds.Read(0x14f57ef6,"1430040.spk");
        if(bank.empty())return {};
        if(!HasBarkLink(ViewOf(bank))) {
            LOG("radio: worlds_%s/1430040.spk: DJ event-to-stream link differs",language.c_str());
            return {};
        }
        bytes=sound.Read(spec.hash,spec.entry);
        ogg=SbaoOgg(ViewOf(bytes));
    } else {
        bytes=worlds.Read(spec.hash,spec.entry);
        ogg=SpkOgg(ViewOf(bytes),spec.audio,spec.subtitle);
    }
    if(bytes.empty())return {};
    // Verify the stock compressed stream before parsing any Vorbis packets.
    if(!ogg || ogg.U32(0)!=0x5367674f || Crc32(ogg)!=spec.compressedCrc) {
        LOG("radio: %s/%s: Ogg fingerprint differs from verified English source",
            language.c_str(),spec.entry);
        return {};
    }
    int channels=0, rate=0;
    short* samples=nullptr;
    const int frames=stb_vorbis_decode_memory(ogg.data,static_cast<int>(ogg.size),&channels,&rate,&samples);
    const std::unique_ptr<short,decltype(&std::free)> pcm(samples,&std::free);
    if(channels!=1 || !pcm || frames<=0 || !Matches(spec.pcm,uint32_t(rate),size_t(frames),
            {reinterpret_cast<const uint8_t*>(pcm.get()),size_t(frames)*sizeof(short)})) {
        LOG("radio: %s/%s: decoded PCM fingerprint failed",language.c_str(),spec.entry);
        return {};
    }
    LOG("radio: %s - %s/%s%s - %.2f s, %d Hz, %d samples, fingerprint OK",
        spec.name,language.c_str(),spec.audio==0x004aee0c?"1430040.spk -> ":"",spec.entry,
        double(frames)/rate,rate,frames);
    return {spec.name,uint32_t(rate),std::vector<int16_t>(pcm.get(),pcm.get()+frames)};
}
} // namespace

std::vector<ArchivedAnnouncement> LoadGameAnnouncements(const std::wstring& bin) {
    const auto game=Parent(bin);
    const auto data=game+L"\\Data_Win32";
    const auto language=DetectLanguage(game);
    std::array<ArchivedAnnouncement,5> ordered;
    const auto read=[&](const std::string& lang) {
        GameArchive worlds(data+L"\\worlds","worlds_"+lang),sound(data,"sound_"+lang);
        for(size_t i=0;i<ordered.size();++i)
            if(ordered[i].mono.empty())ordered[i]=LoadClip(clips[i],worlds,sound,lang);
    };
    read(language);
    if(language!="english" && std::any_of(ordered.begin(),ordered.end(),
            [](const auto& clip){return clip.mono.empty();})) {
        LOG("radio: trying English fallback for unverified or missing %s announcements",language.c_str());
        read("english");
    }
    std::vector<ArchivedAnnouncement> found;
    for(auto& clip:ordered)if(!clip.mono.empty())found.push_back(std::move(clip));
    LOG("radio: announcements from game archives (%s%s): %u of 5 found",
        language.c_str(),language=="english"?"":" with English fallback",unsigned(found.size()));
    return found;
}
} // namespace radio
