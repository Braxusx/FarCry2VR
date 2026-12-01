#pragma once
#include <windows.h>
#include <atomic>
#include <cstring>
#include "common/notebook_settings.h"

namespace notebook_persistence {
// The Windows profile APIs accept UTF-16LE with a BOM. Round-trip valid Unicode
// text before applying the same line-preserving patch used for byte-based INIs.
inline bool PatchFile(const std::string& source,const fc2vr::notebook_settings::Edits& edits,std::string& result) {
    if(source.compare(0,2,"\xff\xfe")!=0)
        return fc2vr::notebook_settings::PatchIni(source,edits,result);
    if((source.size()-2)%2) return false;
    std::wstring wide((source.size()-2)/2,L'\0');
    std::memcpy(wide.data(),source.data()+2,source.size()-2);
    const int bytes=wide.empty()?0:WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),int(wide.size()),nullptr,0,nullptr,nullptr);
    if(!wide.empty() && !bytes) return false;
    std::string utf8(bytes,'\0'),updated;
    if(bytes && !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),int(wide.size()),utf8.data(),bytes,nullptr,nullptr)) return false;
    if(!fc2vr::notebook_settings::PatchIni(utf8,edits,updated)) return false;
    if(utf8==updated) {result=source;return true;}
    const int units=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,updated.data(),int(updated.size()),nullptr,0);
    if(!units) return false;
    wide.resize(units);
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,updated.data(),int(updated.size()),wide.data(),units)) return false;
    result.assign("\xff\xfe",2);
    result.append(reinterpret_cast<const char*>(wide.data()),wide.size()*sizeof(wchar_t));
    return true;
}
// The notebook and desktop launcher can both have settings open. Serialize their
// read/modify/replace operations so unrelated changes are read from the latest file.
struct WriterLock {
    HANDLE handle=CreateMutexW(nullptr,FALSE,L"Local\\FarCry2VR.SettingsWriter");
    bool owned=false;
    bool Acquire(DWORD& error) {
        if(!handle) {error=GetLastError();return false;}
        const DWORD wait=WaitForSingleObject(handle,3000);
        owned=wait==WAIT_OBJECT_0 || wait==WAIT_ABANDONED;
        if(!owned) error=wait==WAIT_FAILED?GetLastError():ERROR_BUSY;
        return owned;
    }
    ~WriterLock() {if(owned) ReleaseMutex(handle);if(handle) CloseHandle(handle);}
};
// Only replace after a complete write and flush. A save error leaves the
// original INI and the caller's applied settings unchanged.
inline bool Save(const wchar_t* path,const fc2vr::notebook_settings::Edits& edits,DWORD& error) {
    error=ERROR_SUCCESS;
    WriterLock writer;
    if(!writer.Acquire(error)) return false;
    HANDLE input=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if(input==INVALID_HANDLE_VALUE) { error=GetLastError();return false; }
    LARGE_INTEGER size{};
    bool valid=GetFileSizeEx(input,&size) && size.QuadPart>=0 && size.QuadPart<=1024*1024;
    std::string original(valid?size_t(size.QuadPart):0,'\0');DWORD got=0;
    valid=valid && ReadFile(input,original.data(),DWORD(original.size()),&got,nullptr) && got==original.size();
    if(!valid) { error=ERROR_READ_FAULT;CloseHandle(input);return false; }
    std::string updated;
    if(!PatchFile(original,edits,updated)) { error=ERROR_INVALID_DATA;CloseHandle(input);return false; }
    if(updated==original) { CloseHandle(input);return true; }
    static std::atomic<unsigned> serial{0};
    const std::wstring temporary=std::wstring(path)+L".notebook-"+std::to_wstring(GetCurrentProcessId())
        +L"-"+std::to_wstring(++serial)+L".tmp";
    HANDLE output=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output==INVALID_HANDLE_VALUE) { error=GetLastError();CloseHandle(input);return false; }
    DWORD wrote=0;
    bool ok=WriteFile(output,updated.data(),DWORD(updated.size()),&wrote,nullptr) && wrote==updated.size() && FlushFileBuffers(output);
    if(!ok) error=GetLastError();
    CloseHandle(output);
    if(ok) { ok=ReplaceFileW(path,temporary.c_str(),nullptr,0,nullptr,nullptr)!=FALSE;if(!ok) error=GetLastError(); }
    CloseHandle(input);
    if(!ok) { DeleteFileW(temporary.c_str());if(!error) error=ERROR_WRITE_FAULT; }
    return ok;
}
inline bool Save(const char* path,const fc2vr::notebook_settings::Edits& edits,DWORD& error) {
    wchar_t wide[MAX_PATH];
    if(!MultiByteToWideChar(CP_ACP,0,path,-1,wide,MAX_PATH)) {error=GetLastError();return false;}
    return Save(wide,edits,error);
}
}
