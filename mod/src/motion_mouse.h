#pragma once
#include <dinput.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>

// Wrap only the factory returned by this game's dinput8 proxy and its system
// mouse. All other devices, formats, COM calls and ownership stay with Windows.
namespace motion_mouse {
using Gate=bool(*)();
template<size_t N> struct Interface {
    void* entries[N];
    void** original;
    Gate gate;
    DWORD x=MAXDWORD,y=MAXDWORD;
    static Interface* Table(void* object) {return reinterpret_cast<Interface*>(*static_cast<void***>(object));}
    template<typename T> T Method(size_t slot) const {return reinterpret_cast<T>(original[slot]);}
    static ULONG WINAPI Release(void* object) {
        auto* table=Table(object);
        const auto count=table->template Method<ULONG(WINAPI*)(void*)>(2)(object);
        if(!count)delete table;
        return count;
    }
    static Interface* Copy(void* object, Gate gate) {
        auto** original=*static_cast<void***>(object);
        if(original[2]==reinterpret_cast<void*>(Release))return nullptr;
        auto* table=new(std::nothrow) Interface;
        if(!table)return nullptr;
        std::copy_n(original,N,table->entries);
        table->original=original;table->gate=gate;
        table->entries[2]=reinterpret_cast<void*>(Release);
        return table;
    }
};
using Mouse=Interface<32>;
using Factory=Interface<11>;
inline HRESULT WINAPI SetFormat(void* obj,LPCDIDATAFORMAT format) {
    auto* table=Mouse::Table(obj);
    auto result=table->Method<decltype(&SetFormat)>(11)(obj,format);
    if(SUCCEEDED(result)) {
        table->x=table->y=MAXDWORD;
        if((format->dwFlags&DIDF_RELAXIS) && format->dwObjSize>=sizeof(DIOBJECTDATAFORMAT)) {
            for(DWORD i=0;i<format->dwNumObjs;++i) {
                const auto* field=reinterpret_cast<const DIOBJECTDATAFORMAT*>(
                    reinterpret_cast<const BYTE*>(format->rgodf)+size_t(i)*format->dwObjSize);
                if(!field->pguid || format->dwDataSize<sizeof(LONG) || field->dwOfs>format->dwDataSize-sizeof(LONG))continue;
                if(IsEqualGUID(*field->pguid,GUID_XAxis))table->x=field->dwOfs;
                if(IsEqualGUID(*field->pguid,GUID_YAxis))table->y=field->dwOfs;
            }
            LOG("VR mouse: relative format bytes=%lu x=%lu y=%lu",format->dwDataSize,table->x,table->y);
        }
    }
    return result;
}
inline HRESULT WINAPI State(void* obj,DWORD size,void* data) {
    auto* table=Mouse::Table(obj);
    auto hr=table->Method<decltype(&State)>(9)(obj,size,data);
    if(SUCCEEDED(hr) && data && size>=sizeof(LONG) && table->gate()) {
        for(auto offset:{table->x,table->y})if(offset<=size-sizeof(LONG))std::memset(static_cast<BYTE*>(data)+offset,0,sizeof(LONG));
    }
    return hr;
}
inline HRESULT WINAPI Events(void* obj,DWORD size,LPDIDEVICEOBJECTDATA data,LPDWORD count,DWORD flags) {
    auto* table=Mouse::Table(obj);
    auto hr=table->Method<decltype(&Events)>(10)(obj,size,data,count,flags);
    if(SUCCEEDED(hr) && data && count && size>=2*sizeof(DWORD) && table->gate()) {
        // Keep the event count/sequence and peek semantics identical. A look
        // event with zero relative motion cannot accumulate a focus-return turn.
        for(DWORD i=0;i<*count;++i) {
            auto* event=reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<BYTE*>(data)+size_t(i)*size);
            if(event->dwOfs==table->x || event->dwOfs==table->y)event->dwData=0;
        }
    }
    return hr;
}
inline HRESULT WINAPI Create(void* obj,REFGUID id,void** device,IUnknown* outer) {
    auto* factory=Factory::Table(obj);
    auto hr=factory->Method<decltype(&Create)>(3)(obj,id,device,outer);
    if(SUCCEEDED(hr) && !outer && device && *device) {
        DIDEVCAPS caps{};caps.dwSize=sizeof caps;
        auto** vtable=*static_cast<void***>(*device);
        using Caps=HRESULT (WINAPI*)(void*,LPDIDEVCAPS);
        const bool isMouse=IsEqualGUID(id,GUID_SysMouse) ||
            (SUCCEEDED(reinterpret_cast<Caps>(vtable[3])(*device,&caps)) && GET_DIDEVICE_TYPE(caps.dwDevType)==DI8DEVTYPE_MOUSE);
        LOG("VR mouse: device %08lx type=%lu mouse=%d",id.Data1,caps.dwDevType,isMouse);
        if(!isMouse)return hr;
        if(auto* table=Mouse::Copy(*device,factory->gate)) {
            table->entries[9]=reinterpret_cast<void*>(State);
            table->entries[10]=reinterpret_cast<void*>(Events);
            table->entries[11]=reinterpret_cast<void*>(SetFormat);
            *static_cast<void***>(*device)=table->entries;
            LOG("VR mouse: system mouse identified");
        }
    }
    return hr;
}
inline void Attach(REFIID iid,void* obj,Gate gate) {
    LOG("VR mouse: DirectInput factory %08lx",iid.Data1);
    if(!obj || (!IsEqualGUID(iid,IID_IDirectInput8A) && !IsEqualGUID(iid,IID_IDirectInput8W)))return;
    if(auto* table=Factory::Copy(obj,gate)) {
        table->entries[3]=reinterpret_cast<void*>(Create);
        *static_cast<void***>(obj)=table->entries;
    }
}
}
