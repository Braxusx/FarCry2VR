#pragma once
#include <windows.h>
#include <atomic>
#include <cstdio>
#include "common/notebook_settings.h"

namespace notebook_persistence {
// Replace only after a complete write and flush. A save error leaves both the
// original INI and live settings unchanged. No startup/private keys are emitted.
inline bool Save(const char* path,const fc2vr::notebook_settings::Edits& edits,DWORD& error) {
    error=ERROR_SUCCESS;
    HANDLE input=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if(input==INVALID_HANDLE_VALUE) { error=GetLastError();return false; }
    LARGE_INTEGER size{};
    bool valid=GetFileSizeEx(input,&size) && size.QuadPart>=0 && size.QuadPart<=1024*1024;
    std::string original(valid?size_t(size.QuadPart):0,'\0');DWORD got=0;
    valid=valid && ReadFile(input,original.data(),DWORD(original.size()),&got,nullptr) && got==original.size();
    if(!valid) { error=ERROR_READ_FAULT;CloseHandle(input);return false; }
    std::string updated;
    if(!fc2vr::notebook_settings::PatchIni(original,edits,updated)) { error=ERROR_INVALID_DATA;CloseHandle(input);return false; }
    if(updated==original) { CloseHandle(input);return true; }
    static std::atomic<unsigned> serial{0};
    char temporary[MAX_PATH];
    if(std::snprintf(temporary,sizeof temporary,"%s.notebook-%lu-%u.tmp",path,GetCurrentProcessId(),++serial)>=int(sizeof temporary)) {
        error=ERROR_FILENAME_EXCED_RANGE;CloseHandle(input);return false;
    }
    HANDLE output=CreateFileA(temporary,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output==INVALID_HANDLE_VALUE) { error=GetLastError();CloseHandle(input);return false; }
    DWORD wrote=0;
    bool ok=WriteFile(output,updated.data(),DWORD(updated.size()),&wrote,nullptr) && wrote==updated.size() && FlushFileBuffers(output);
    if(!ok) error=GetLastError();
    CloseHandle(output);
    if(ok) { ok=ReplaceFileA(path,temporary,nullptr,0,nullptr,nullptr)!=FALSE;if(!ok) error=GetLastError(); }
    CloseHandle(input);
    if(!ok) { DeleteFileA(temporary);if(!error) error=ERROR_WRITE_FAULT; }
    return ok;
}
}
