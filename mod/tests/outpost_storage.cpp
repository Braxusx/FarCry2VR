#include "outpost_storage.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
namespace store=outpost_storage;
namespace codec=fc2vr::outposts::savecodec;
using fc2vr::outposts::Snapshot;
static bool Same(const Snapshot& a,const Snapshot& b){for(std::size_t i=0;i<a.size();++i)if(a[i].dead!=b[i].dead || a[i].remainingMs!=b[i].remainingMs)return false;return true;}
static std::string Hex(const store::Digest& hash){const char* alphabet="0123456789abcdef";std::string text;for(uint8_t v:hash){text+=alphabet[v>>4];text+=alphabet[v&15];}return text;}
static void Write(const std::string& path,const codec::Bytes& data){
    HANDLE file=CreateFileA(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);assert(file!=INVALID_HANDLE_VALUE);
    DWORD written=0;assert(WriteFile(file,data.data(),static_cast<DWORD>(data.size()),&written,nullptr) && written==data.size());assert(CloseHandle(file));
}
static codec::Bytes Read(const std::string& path){
    HANDLE file=CreateFileA(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);assert(file!=INVALID_HANDLE_VALUE);
    LARGE_INTEGER size{};assert(GetFileSizeEx(file,&size) && size.QuadPart>=0 && size.QuadPart<=1024*1024);
    codec::Bytes data(static_cast<std::size_t>(size.QuadPart));DWORD read=0;assert(ReadFile(file,data.data(),static_cast<DWORD>(data.size()),&read,nullptr) && read==data.size());assert(CloseHandle(file));return data;
}
static BY_HANDLE_FILE_INFORMATION Info(const std::string& path){
    HANDLE file=CreateFileA(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);assert(file!=INVALID_HANDLE_VALUE);
    BY_HANDLE_FILE_INFORMATION result{};assert(GetFileInformationByHandle(file,&result));CloseHandle(file);return result;
}
static void NoOwnedTemps(const std::string& directory){
    WIN32_FIND_DATAA found{};HANDLE scan=FindFirstFileA((directory+"\\.fc2vr-*.tmp").c_str(),&found);
    assert(scan==INVALID_HANDLE_VALUE && GetLastError()==ERROR_FILE_NOT_FOUND);
}
int main(int argc,char** argv){
    // Test runner supplies only a workspace-owned temporary base directory.
    assert(argc==2);
    std::string base=argv[1];assert(GetFileAttributesA(base.c_str())&FILE_ATTRIBUTE_DIRECTORY);
    const auto directory=base+"\\run-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64());
    assert(CreateDirectoryA(directory.c_str(),nullptr));
    const auto sidecars=directory+"\\sidecars",other=directory+"\\other";
    assert(CreateDirectoryA(other.c_str(),nullptr));
    const auto savePath=directory+"\\fake.sav",emptyPath=directory+"\\empty.sav",largePath=directory+"\\oversize.sav";
    const codec::Bytes original{'a','b','c'};Write(savePath,original);Write(emptyPath,{});
    assert(SetFileAttributesA(savePath.c_str(),FILE_ATTRIBUTE_READONLY));const auto saveBefore=Info(savePath);
    store::Digest save{},catalog{},sentinel{};sentinel.fill(0x67);
    assert(store::HashBytes(original.data(),original.size(),save));
    assert(Hex(save)=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    assert(store::HashBytes(nullptr,0,catalog) && Hex(catalog)=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    auto result=sentinel;assert(!store::HashBytes(nullptr,1,result) && result==sentinel);
    assert(store::HashSave(savePath.c_str(),result) && result!=save);save=result;
    result=sentinel;assert(!store::HashSave(nullptr,result) && result==sentinel);
    assert(!store::HashSave(emptyPath.c_str(),result) && result==sentinel);
    assert(!store::HashSave(directory.c_str(),result) && result==sentinel);
    assert(!store::HashSave((directory+"\\missing.sav").c_str(),result) && result==sentinel);
    HANDLE shared=CreateFileA(savePath.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);assert(shared!=INVALID_HANDLE_VALUE);
    assert(store::HashSave(savePath.c_str(),result) && result==save);CloseHandle(shared);
    HANDLE exclusive=CreateFileA(savePath.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);assert(exclusive!=INVALID_HANDLE_VALUE);
    result=sentinel;assert(!store::HashSave(savePath.c_str(),result) && result==sentinel);CloseHandle(exclusive);
    // Sparse fixture exercises the size guard without writing 256 MB of data.
    HANDLE huge=CreateFileA(largePath.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);assert(huge!=INVALID_HANDLE_VALUE);
    DWORD ignored=0;assert(DeviceIoControl(huge,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&ignored,nullptr));
    LARGE_INTEGER length{};length.QuadPart=256ll*1024*1024+1;assert(SetFilePointerEx(huge,length,nullptr,FILE_BEGIN) && SetEndOfFile(huge));CloseHandle(huge);
    assert(!store::HashSave(largePath.c_str(),result) && result==sentinel);

    Snapshot first{};first[0]={1,0};first[1]={7,fc2vr::outposts::FourHoursMs-12000};
    Snapshot second=first;second[0]={2,0};second[1].remainingMs-=1000;
    Snapshot untouched{};untouched[5]={123,456};auto loaded=untouched;
    assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Unavailable && Same(loaded,untouched));
    assert(!store::Store(save,catalog,2,first));
    assert(!store::Initialize(nullptr) && !store::Initialize(savePath.c_str()));
    assert(!store::Initialize((directory+"\\missing-parent\\nested").c_str()));

    assert(store::Initialize(sidecars.c_str()) && store::Initialize((sidecars+"\\").c_str()));
    assert(!store::Initialize(other.c_str()));
    assert(GetFileAttributesA(sidecars.c_str())==INVALID_FILE_ATTRIBUTES);
    assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Missing && Same(loaded,untouched));
    const auto target=sidecars+"\\"+Hex(save)+".bin";
    const auto foreign=sidecars+"\\unrelated.tmp";
    assert(store::Store(save,catalog,2,first));Write(foreign,original);
    assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Loaded && Same(loaded,first));
    codec::Bytes canonical;assert(codec::Encode(first,2,save,catalog,canonical) && Read(target)==canonical);
    auto wrong=catalog;wrong[3]^=1;loaded=untouched;
    assert(store::Load(save,wrong,2,loaded)==store::ReadResult::Invalid && Same(loaded,untouched));
    assert(store::Load(save,catalog,1,loaded)==store::ReadResult::Invalid && Same(loaded,untouched));
    assert(store::Load(save,catalog,0,loaded)==store::ReadResult::Invalid && Same(loaded,untouched));
    wrong=save;wrong[0]^=1;assert(store::Load(wrong,catalog,2,loaded)==store::ReadResult::Missing && Same(loaded,untouched));
    const auto invalid=[&](const codec::Bytes& bytes){Write(target,bytes);loaded=untouched;assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Invalid && Same(loaded,untouched));};
    auto corrupt=canonical;corrupt[85]^=1;invalid(corrupt);
    corrupt=canonical;corrupt.pop_back();invalid(corrupt);
    corrupt=canonical;corrupt.push_back(0);invalid(corrupt);
    invalid(codec::Bytes(codec::MaxEncodedBytes+1,0));invalid({});
    assert(codec::Encode(first,2,wrong,catalog,corrupt));invalid(corrupt); // Valid CRC, wrong saved-game identity.
    assert(store::Store(save,catalog,2,first));
    exclusive=CreateFileA(target.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);assert(exclusive!=INVALID_HANDLE_VALUE);
    loaded=untouched;assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Unavailable && Same(loaded,untouched));CloseHandle(exclusive);

    // A non-delete-sharing reader makes replacement fail. The previous valid
    // sidecar and a foreign temporary file must survive, with our temp removed.
    shared=CreateFileA(target.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);assert(shared!=INVALID_HANDLE_VALUE);
    assert(!store::Store(save,catalog,2,second));assert(Read(target)==canonical);CloseHandle(shared);
    NoOwnedTemps(sidecars);assert(Read(foreign)==original);
    assert(store::Store(save,catalog,2,second));
    assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Loaded && Same(loaded,second));
    const auto replaced=Read(target);auto outside=second;outside[63]={1,0};
    assert(!store::Store(save,catalog,2,outside) && Read(target)==replaced);
    assert(!store::Store(save,catalog,0,second) && Read(target)==replaced);

    std::atomic<bool> done{false};std::atomic<unsigned> replacements{0},observations{0};
    std::thread writer([&]{for(unsigned i=0;i<200;++i){if(store::Store(save,catalog,2,(i&1)?first:second))++replacements;SwitchToThread();}done=true;});
    do {
        Snapshot current=untouched;const auto status=store::Load(save,catalog,2,current);
        assert(status==store::ReadResult::Loaded || status==store::ReadResult::Unavailable);
        if(status==store::ReadResult::Loaded){assert(Same(current,first) || Same(current,second));++observations;}
        else assert(Same(current,untouched));
        SwitchToThread();
    }while(!done.load());writer.join();
    assert(replacements && observations);NoOwnedTemps(sidecars);assert(Read(foreign)==original);
    assert(Read(savePath)==original);store::Digest finalHash{};assert(store::HashSave(savePath.c_str(),finalHash) && finalHash==save);
    // The same bytes copied to a second slot must start with an empty ledger.
    const auto otherSlot=directory+"\\other-slot.sav";Write(otherSlot,original);
    store::Digest secondKey{},overwritten{};
    assert(store::HashSave(otherSlot.c_str(),secondKey) && secondKey!=save);
    assert(store::Load(secondKey,catalog,2,loaded)==store::ReadResult::Missing);
    assert(store::Store(secondKey,catalog,2,second));
    Write(otherSlot,{'a','b','d'});
    assert(store::HashSave(otherSlot.c_str(),overwritten) && overwritten!=secondKey);
    assert(store::Load(overwritten,catalog,2,loaded)==store::ReadResult::Missing);
    assert(store::Load(save,catalog,2,loaded)==store::ReadResult::Loaded);
    const auto saveAfter=Info(savePath);
    assert(saveBefore.dwFileAttributes==saveAfter.dwFileAttributes && saveBefore.nFileSizeLow==saveAfter.nFileSizeLow
        && saveBefore.nFileSizeHigh==saveAfter.nFileSizeHigh && !CompareFileTime(&saveBefore.ftLastWriteTime,&saveAfter.ftLastWriteTime)
        && !CompareFileTime(&saveBefore.ftCreationTime,&saveAfter.ftCreationTime));
    // Removal is by the exact test-created name only; no wildcard deletion.
    assert(DeleteFileA(largePath.c_str()));
    std::printf("Outpost Win32 storage passed: readonly SHA256, bounds, immutable directory, identity/CRC rejection, atomic replace, failure cleanup, %u concurrent replacements/%u valid reads, native save unchanged.\n",replacements.load(),observations.load());
}
