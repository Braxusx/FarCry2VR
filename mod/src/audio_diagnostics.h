#pragma once
// Temporary candidate diagnostics. Native creation arguments/results and all
// audio settings remain untouched. Session inspection runs on its own worker,
// twelve times in the first minute; never enumerate COM devices on a game tick.
#include <windows.h>
#include <dsound.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include "log.h"

namespace fc2vr::audio_diag {
using Create=HRESULT (WINAPI*)(LPCGUID,LPDIRECTSOUND8*,LPUNKNOWN);
static Create dsCreate=nullptr,eaxCreate=nullptr;
static volatile LONG creationReports=0,started=0;
template<class T> static void Release(T*& p) { if(p) { p->Release();p=nullptr; } }
static HRESULT Observe(Create original,const char* name,LPCGUID guid,LPDIRECTSOUND8* out,LPUNKNOWN outer) {
    const HRESULT hr=original(guid,out,outer);const DWORD error=GetLastError();
    if(InterlockedIncrement(&creationReports)<=8) {
        wchar_t id[64]=L"default";if(guid) StringFromGUID2(*guid,id,64);
        DSCAPS caps{};caps.dwSize=sizeof caps;
        const HRESULT query=SUCCEEDED(hr) && out && *out ? (*out)->GetCaps(&caps) : E_POINTER;
        LOG("audio-116: %s device=%ls hr=%08lx capsHr=%08lx flags=%08lx",name,id,(unsigned long)hr,(unsigned long)query,caps.dwFlags);
    }
    SetLastError(error);return hr;
}
static HRESULT WINAPI DirectCreate(LPCGUID g,LPDIRECTSOUND8* o,LPUNKNOWN u) { return Observe(dsCreate,"DirectSoundCreate8",g,o,u); }
static HRESULT WINAPI EaxCreate(LPCGUID g,LPDIRECTSOUND8* o,LPUNKNOWN u) { return Observe(eaxCreate,"EAXDirectSoundCreate8",g,o,u); }
static void Install(HMODULE module) {
    auto base=(BYTE*)module;if(!base) return;
    auto dos=(IMAGE_DOS_HEADER*)base;if(dos->e_magic!=IMAGE_DOS_SIGNATURE) return;
    auto nt=(IMAGE_NT_HEADERS32*)(base+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR32_MAGIC) return;
    const auto table=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if(!table.VirtualAddress || table.Size<sizeof(IMAGE_IMPORT_DESCRIPTOR)) return;
    auto descriptor=(IMAGE_IMPORT_DESCRIPTOR*)(base+table.VirtualAddress);
    unsigned count=0;
    for(unsigned d=0;d<table.Size/sizeof(*descriptor) && descriptor[d].Name;++d) {
        const char* dll=(char*)base+descriptor[d].Name;
        const bool eax=_stricmp(dll,"eax.dll")==0;
        if(!eax && _stricmp(dll,"dsound.dll")!=0) continue;
        if(!descriptor[d].OriginalFirstThunk || !descriptor[d].FirstThunk) continue;
        auto names=(IMAGE_THUNK_DATA32*)(base+descriptor[d].OriginalFirstThunk);
        auto iat=(IMAGE_THUNK_DATA32*)(base+descriptor[d].FirstThunk);
        for(unsigned i=0;names[i].u1.AddressOfData;++i) {
            const DWORD token=names[i].u1.Ordinal;
            bool match=IMAGE_SNAP_BY_ORDINAL32(token) && IMAGE_ORDINAL32(token)==(eax?6:11);
            if(!IMAGE_SNAP_BY_ORDINAL32(token)) {
                auto name=(IMAGE_IMPORT_BY_NAME*)(base+names[i].u1.AddressOfData);
                match=strcmp((char*)name->Name,eax?"EAXDirectSoundCreate8":"DirectSoundCreate8")==0;
            }
            if(!match) continue;
            DWORD previous=0;
            if(!VirtualProtect(&iat[i].u1.Function,4,PAGE_READWRITE,&previous)) continue;
            auto& original=eax?eaxCreate:dsCreate;
            original=(Create)(uintptr_t)iat[i].u1.Function;
            InterlockedExchange((LONG*)&iat[i].u1.Function,(LONG)(uintptr_t)(eax?EaxCreate:DirectCreate));
            DWORD ignored;VirtualProtect(&iat[i].u1.Function,4,previous,&ignored);++count;
        }
    }
    LOG("audio-116: native audio creation observers=%u (arguments/results unchanged)",count);
}
static void Snapshot(IMMDeviceEnumerator* enumerator,unsigned sample) {
    IMMDevice* defaultDevice=nullptr;LPWSTR defaultId=nullptr;
    if(SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender,eConsole,&defaultDevice))) defaultDevice->GetId(&defaultId);
    IMMDeviceCollection* devices=nullptr;
    if(FAILED(enumerator->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices))) { CoTaskMemFree(defaultId);Release(defaultDevice);return; }
    UINT count=0;devices->GetCount(&count);unsigned matches=0;
    for(UINT i=0;i<count && i<32;++i) {
        IMMDevice* device=nullptr;if(FAILED(devices->Item(i,&device))) continue;
        LPWSTR id=nullptr;device->GetId(&id);
        wchar_t name[256]=L"unknown";IPropertyStore* properties=nullptr;
        if(SUCCEEDED(device->OpenPropertyStore(STGM_READ,&properties))) {
            PROPVARIANT value{};
            if(SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
                wcsncpy_s(name,value.pwszVal,_TRUNCATE);
            PropVariantClear(&value);Release(properties);
        }
        const bool isDefault=id && defaultId && wcscmp(id,defaultId)==0;
        IAudioSessionManager2* manager=nullptr;IAudioSessionEnumerator* sessions=nullptr;
        if(SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_INPROC_SERVER,nullptr,(void**)&manager))) manager->GetSessionEnumerator(&sessions);
        int length=0;if(sessions) sessions->GetCount(&length);
        for(int j=0;j<length && j<256;++j) {
            IAudioSessionControl* control=nullptr;IAudioSessionControl2* detail=nullptr;
            if(FAILED(sessions->GetSession(j,&control))) continue;
            control->QueryInterface(__uuidof(IAudioSessionControl2),(void**)&detail);
            DWORD pid=0;if(detail) detail->GetProcessId(&pid);
            if(pid==GetCurrentProcessId()) {
                ISimpleAudioVolume* volume=nullptr;
                control->QueryInterface(__uuidof(ISimpleAudioVolume),(void**)&volume);
                BOOL muted=-1;float gain=-1;AudioSessionState state=AudioSessionStateExpired;
                if(volume) { volume->GetMute(&muted);volume->GetMasterVolume(&gain); }
                control->GetState(&state);
                LOG("audio-116: sample=%u output=%ls default=%d sessionState=%d mute=%d volume=%.3f",sample,name,isDefault,int(state),int(muted),gain);
                ++matches;Release(volume);
            }
            Release(detail);Release(control);
        }
        if(isDefault && sample==1) LOG("audio-116: default playback output=%ls",name);
        Release(sessions);Release(manager);CoTaskMemFree(id);Release(device);
    }
    DWORD foreground=0;GetWindowThreadProcessId(GetForegroundWindow(),&foreground);
    LOG("audio-116: sample=%u matchingSessions=%u gameForeground=%d",sample,matches,foreground==GetCurrentProcessId());
    Release(devices);CoTaskMemFree(defaultId);Release(defaultDevice);
}
static DWORD WINAPI Worker(void*) {
    const HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if(FAILED(init)) { LOG("audio-116: COM init failed=%08lx",(unsigned long)init);return 0; }
    IMMDeviceEnumerator* enumerator=nullptr;
    const HRESULT hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,__uuidof(IMMDeviceEnumerator),(void**)&enumerator);
    if(SUCCEEDED(hr)) for(unsigned sample=1;sample<=12;++sample) { Sleep(5000);Snapshot(enumerator,sample); }
    else LOG("audio-116: endpoint enumeration unavailable=%08lx",(unsigned long)hr);
    Release(enumerator);CoUninitialize();return 0;
}
static void Tick() {
    if(InterlockedCompareExchange(&started,1,0)!=0) return;
    HANDLE thread=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
    if(thread) CloseHandle(thread);else LOG("audio-116: diagnostic worker unavailable=%lu",GetLastError());
}
}
