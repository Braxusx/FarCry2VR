#pragma once
#include "common/xr_layers.h"

namespace xrlayers {
inline W marker;
inline S active;
inline std::vector<std::pair<S,S>> faults;
inline volatile LONG creating=0;
inline bool writeMarker(const S& text){
    HANDLE h=CreateFileW(marker.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,0,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    DWORD n=0;
    bool ok=WriteFile(h,text.data(),DWORD(text.size()),&n,nullptr)&&n==text.size();
    CloseHandle(h);
    return ok;
}
// Called by Veh. All messages are prepared outside the exception handler.
inline void fault(const char* where){
    if(InterlockedCompareExchange(&creating,2,1)!=1)return;
    for(const auto& entry:faults){
        auto n=entry.first.size();
        if(!_strnicmp(where,entry.first.c_str(),n)&&where[n]=='+'){
            writeMarker(entry.second);break;
        }
    }
    InterlockedExchange(&creating,1);
}
inline void prepare(const W& bin){
    marker=session(bin);
    Choices prefs(bin);
    Names names,modules={"openxr_loader.dll"};
    auto rows=scan();
    for(auto& l:rows){
        LOG("%s",l.describe(prefs).c_str());
        if(!l.skip.empty()||!prefs.off.count(l.name)||present(l.disable))continue;
        if(disableForGame(l))LOG("XR layer %s: disabled for this game (%s=1)",l.name.c_str(),l.disable.c_str());
        else LOG("XR layer %s: could not disable for this game",l.name.c_str());
    }
    for(auto& l:rows){
        if(!l.skip.empty()||present(l.disable))continue;
        names.insert(l.name);
        auto file=l.library.substr(l.library.find_last_of(L"\\/")+1);
        char local[MAX_PATH]{};
        if(WideCharToMultiByte(CP_ACP,0,file.c_str(),-1,local,MAX_PATH,nullptr,nullptr))modules.insert(local);
    }
    active=join(names);
    faults.clear();
    for(auto& m:modules)faults.emplace_back(m,"vr=off reason=xr-layer-crash layers="+active+" module="+m+"\r\n");
}
inline void beginInstance(){
    LOG("XR layers active at instance creation: %s",active.empty()?"(none)":active.c_str());
    if(!writeMarker("vr=starting stage=xr-instance layers="+active+"\r\n"))LOG("XR: session marker unavailable");
    InterlockedExchange(&creating,1);
}
inline void endInstance(bool ok){
    while(InterlockedCompareExchange(&creating,0,1)==2)Sleep(0);
    if(!writeMarker(ok?"vr=on\r\n":"vr=off reason=xr-instance-failed\r\n"))LOG("XR: session marker update failed");
}
}
