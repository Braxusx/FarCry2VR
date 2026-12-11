#include "outpost_storage.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

namespace outpost_storage {
namespace {
namespace codec=fc2vr::outposts::savecodec;
constexpr uint64_t MaxSaveBytes=256ull*1024*1024;
constexpr DWORD MaxDirectoryChars=32768;
SRWLOCK initLock=SRWLOCK_INIT;
std::string directory;
std::atomic<bool> initialized{false};
std::atomic<uint64_t> temporarySequence{0};
struct Handle {
    HANDLE value=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE h):value(h){}
    ~Handle(){Close();}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    void Close(){if(value!=INVALID_HANDLE_VALUE){CloseHandle(value);value=INVALID_HANDLE_VALUE;}}
    explicit operator bool()const{return value!=INVALID_HANDLE_VALUE;}
};
class Sha256 {
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    std::vector<uint8_t> object;
public:
    ~Sha256(){if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);}
    bool Begin() {
        DWORD objectSize=0,digestSize=0,got=0;
        if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0
            || BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objectSize),sizeof objectSize,&got,0)<0
            || got!=sizeof objectSize || !objectSize || objectSize>1024*1024
            || BCryptGetProperty(algorithm,BCRYPT_HASH_LENGTH,reinterpret_cast<PUCHAR>(&digestSize),sizeof digestSize,&got,0)<0
            || got!=sizeof digestSize || digestSize!=Digest{}.size())return false;
        object.resize(objectSize);
        return BCryptCreateHash(algorithm,&hash,object.data(),objectSize,nullptr,0,0)>=0;
    }
    bool Add(const uint8_t* bytes,std::size_t size) {
        if(!bytes && size)return false;
        while(size) {
            const ULONG amount=static_cast<ULONG>(std::min<std::size_t>(size,0x7fffffffu));
            if(BCryptHashData(hash,const_cast<PUCHAR>(bytes),amount,0)<0)return false;
            bytes+=amount;size-=amount;
        }
        return true;
    }
    bool Finish(Digest& out) {
        Digest result{};
        if(BCryptFinishHash(hash,result.data(),static_cast<ULONG>(result.size()),0)<0)return false;
        out=result;return true;
    }
};
bool FileSize(HANDLE file,uint64_t& out) {
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    if(GetFileType(file)!=FILE_TYPE_DISK || !GetFileInformationByHandle(file,&info)
        || (info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || !GetFileSizeEx(file,&size) || size.QuadPart<0)return false;
    out=static_cast<uint64_t>(size.QuadPart);return true;
}
std::string Path(const Digest& hash) {
    static constexpr char hex[]="0123456789abcdef";
    std::string path=directory;path+='\\';
    for(uint8_t n:hash){path+=hex[n>>4];path+=hex[n&15];}
    path+=".bin";return path;
}
bool DirectoryUsable(const std::string& path, bool create) {
    DWORD attributes=GetFileAttributesA(path.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES && create && GetLastError()==ERROR_FILE_NOT_FOUND) {
        if(!CreateDirectoryA(path.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS)return false;
        attributes=GetFileAttributesA(path.c_str());
    }
    return attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_DIRECTORY)
        && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
}
bool SameGeneration(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber
        && a.nFileIndexLow==b.nFileIndexLow && a.nFileIndexHigh==b.nFileIndexHigh
        && a.nFileSizeLow==b.nFileSizeLow && a.nFileSizeHigh==b.nFileSizeHigh
        && CompareFileTime(&a.ftCreationTime,&b.ftCreationTime)==0
        && CompareFileTime(&a.ftLastWriteTime,&b.ftLastWriteTime)==0;
}
bool WriteAll(HANDLE file,const uint8_t* data,std::size_t size) {
    while(size) {
        const DWORD amount=static_cast<DWORD>(std::min<std::size_t>(size,0x7fffffffu));
        DWORD written=0;
        if(!WriteFile(file,data,amount,&written,nullptr) || !written || written>amount)return false;
        data+=written;size-=written;
    }
    return true;
}
}

bool Initialize(const char* supplied) {
    if(!supplied || !*supplied)return false;
    const DWORD needed=GetFullPathNameA(supplied,0,nullptr,nullptr);
    if(!needed || needed>=MaxDirectoryChars)return false;
    std::vector<char> full(needed);
    const DWORD got=GetFullPathNameA(supplied,needed,full.data(),nullptr);
    if(!got || got>=needed)return false;
    std::string candidate(full.data(),got);
    while(candidate.size()>3 && (candidate.back()=='\\' || candidate.back()=='/'))candidate.pop_back();
    const DWORD attributes=GetFileAttributesA(candidate.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES) {
        if(GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
        const auto separator=candidate.find_last_of("\\\\/");
        if(separator==std::string::npos || !DirectoryUsable(candidate.substr(0,separator+1),false))return false;
    } else if(!DirectoryUsable(candidate,false))return false;
    AcquireSRWLockExclusive(&initLock);
    bool success=false;
    if(initialized.load(std::memory_order_relaxed))success=_stricmp(directory.c_str(),candidate.c_str())==0;
    else {directory=std::move(candidate);initialized.store(true,std::memory_order_release);success=true;}
    ReleaseSRWLockExclusive(&initLock);return success;
}

bool HashBytes(const uint8_t* bytes,std::size_t size,Digest& out) {
    if(!bytes && size)return false;
    Sha256 hash;return hash.Begin() && hash.Add(bytes,size) && hash.Finish(out);
}

bool HashSave(const char* fullSavePath,Digest& out) {
    if(!fullSavePath || !*fullSavePath)return false;
    // Allow native writes and replacements. Discard the result when the slot
    // path or observed generation changes while these bytes are read.
    constexpr DWORD share=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
    Handle file(CreateFileA(fullSavePath,GENERIC_READ,share,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    uint64_t size=0;
    if(!file || !FileSize(file.value,size) || !size || size>MaxSaveBytes)return false;
    BY_HANDLE_FILE_INFORMATION before{};
    if(!GetFileInformationByHandle(file.value,&before))return false;
    const DWORD pathSize=GetFinalPathNameByHandleW(file.value,nullptr,0,FILE_NAME_NORMALIZED);
    if(!pathSize || pathSize>MaxDirectoryChars)return false;
    std::vector<wchar_t> slot(pathSize);
    const DWORD chars=GetFinalPathNameByHandleW(file.value,slot.data(),pathSize,FILE_NAME_NORMALIZED);
    if(!chars || chars>=pathSize)return false;
    // Same-byte copies in another slot and subsequent overwrites of this slot
    // must never inherit a previous campaign's metadata.
    const DWORD generation[]={before.dwVolumeSerialNumber,before.nFileIndexHigh,before.nFileIndexLow,
        before.nFileSizeHigh,before.nFileSizeLow,before.ftCreationTime.dwHighDateTime,
        before.ftCreationTime.dwLowDateTime,before.ftLastWriteTime.dwHighDateTime,before.ftLastWriteTime.dwLowDateTime};
    Sha256 hash;
    if(!hash.Begin() || !hash.Add(reinterpret_cast<const uint8_t*>(slot.data()),(chars+1)*sizeof(wchar_t))
        || !hash.Add(reinterpret_cast<const uint8_t*>(generation),sizeof generation))return false;
    std::vector<uint8_t> buffer(64*1024);
    uint64_t left=size;
    while(left) {
        const DWORD request=static_cast<DWORD>(std::min<uint64_t>(left,buffer.size()));
        DWORD read=0;
        if(!ReadFile(file.value,buffer.data(),request,&read,nullptr) || !read || read>request || !hash.Add(buffer.data(),read))return false;
        left-=read;
    }
    uint8_t extra=0;DWORD read=0;uint64_t finalSize=0;
    if(!ReadFile(file.value,&extra,1,&read,nullptr) || read || !FileSize(file.value,finalSize) || finalSize!=size)return false;
    Handle current(CreateFileA(fullSavePath,0,share,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    BY_HANDLE_FILE_INFORMATION after{};
    if(!current || !GetFileInformationByHandle(current.value,&after) || !SameGeneration(before,after))return false;
    return hash.Finish(out);
}

ReadResult Load(const Digest& saveHash,const Digest& catalogHash,std::size_t count,Snapshot& out) {
    if(!initialized.load(std::memory_order_acquire))return ReadResult::Unavailable;
    if(!count || count>fc2vr::outposts::MaxPosts)return ReadResult::Invalid;
    const DWORD attributes=GetFileAttributesA(directory.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES) {
        const DWORD error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND?ReadResult::Missing:ReadResult::Unavailable;
    }
    if(!(attributes&FILE_ATTRIBUTE_DIRECTORY) || (attributes&FILE_ATTRIBUTE_REPARSE_POINT))return ReadResult::Unavailable;
    const auto path=Path(saveHash);
    Handle file(CreateFileA(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!file) {
        const DWORD error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND?ReadResult::Missing:ReadResult::Unavailable;
    }
    uint64_t size=0;
    if(!FileSize(file.value,size))return ReadResult::Unavailable;
    if(size>codec::MaxEncodedBytes || size<codec::HeaderBytes+codec::ChecksumBytes)return ReadResult::Invalid;
    codec::Bytes bytes(static_cast<std::size_t>(size));DWORD read=0;
    if(!ReadFile(file.value,bytes.data(),static_cast<DWORD>(bytes.size()),&read,nullptr) || read!=bytes.size())return ReadResult::Unavailable;
    uint8_t extra=0;
    if(!ReadFile(file.value,&extra,1,&read,nullptr))return ReadResult::Unavailable;
    if(read)return ReadResult::Invalid;
    return codec::Decode(bytes.data(),bytes.size(),count,saveHash,catalogHash,out)?ReadResult::Loaded:ReadResult::Invalid;
}

bool Store(const Digest& saveHash,const Digest& catalogHash,std::size_t count,const Snapshot& state) {
    if(!initialized.load(std::memory_order_acquire))return false;
    codec::Bytes bytes;
    if(!codec::Encode(state,count,saveHash,catalogHash,bytes))return false;
    if(!DirectoryUsable(directory,true))return false;
    const auto destination=Path(saveHash);
    for(unsigned attempt=0;attempt<32;++attempt) {
        char suffix[96];
        std::snprintf(suffix,sizeof suffix,"\\.fc2vr-%lu-%llu-%llu.tmp",static_cast<unsigned long>(GetCurrentProcessId()),
            static_cast<unsigned long long>(GetTickCount64()),static_cast<unsigned long long>(temporarySequence.fetch_add(1,std::memory_order_relaxed)));
        const auto temporary=directory+suffix;
        Handle file(CreateFileA(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(!file) {if(GetLastError()==ERROR_FILE_EXISTS || GetLastError()==ERROR_ALREADY_EXISTS)continue;return false;}
        const bool written=WriteAll(file.value,bytes.data(),bytes.size()) && FlushFileBuffers(file.value);
        file.Close();
        if(written && MoveFileExA(temporary.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return true;
        // This name was created successfully by this call. Never enumerate or
        // delete unrelated temporary files, saves, or an existing destination.
        DeleteFileA(temporary.c_str());return false;
    }
    return false;
}
}
