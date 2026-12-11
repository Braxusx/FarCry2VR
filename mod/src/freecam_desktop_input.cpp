#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <array>
#include <bitset>
#include "freecam_desktop_input.h"
#include "freecam.h"
#include "log.h"

namespace freecam::desktop {
namespace {
using Create=HRESULT (WINAPI*)(void*,REFGUID,void**,IUnknown*);
using State=HRESULT (WINAPI*)(void*,DWORD,void*);
using Data=HRESULT (WINAPI*)(void*,DWORD,DIDEVICEOBJECTDATA*,DWORD*,DWORD);
using Caps=HRESULT (WINAPI*)(void*,DIDEVCAPS*);
using Query=HRESULT (WINAPI*)(void*,REFIID,void**);
using Release=ULONG (WINAPI*)(void*);
using Format=HRESULT (WINAPI*)(void*,LPCDIDATAFORMAT);
constexpr GUID Mouse{0x6f1d2b60,0xd5a0,0x11cf,{0xbf,0xc7,0x44,0x45,0x53,0x54,0,0}};
constexpr GUID Keyboard{0x6f1d2b61,0xd5a0,0x11cf,{0xbf,0xc7,0x44,0x45,0x53,0x54,0,0}};
enum class Kind { Other, Keyboard, Mouse, Factory, Unknown };
struct Factory {void** table=nullptr;Create create=nullptr;};
struct Device {
    void** table=nullptr;State state=nullptr;Data data=nullptr;
    Format format=nullptr;Release release=nullptr;
};
// DirectInput allows custom layouts. Save the actual button byte offsets so
// an axis or padding byte can never hold the keyboard/mouse release latch.
struct Layout {
    DWORD size=0;
    std::bitset<256> buttons;
};
struct LiveDevice {
    void* aliases[4]{};Kind kind=Kind::Other;MouseLookGate mouseLook=nullptr;
    DWORD x=MAXDWORD,y=MAXDWORD;uint64_t serial=0,releasedGeneration=0;
    Layout layout{};
    bool Has(void* object) const {for(auto* alias:aliases)if(alias==object && object)return true;return false;}
};
static SRWLOCK lock=SRWLOCK_INIT;
static Factory factories[8];static Device devices[16];
static LiveDevice live[64];static uint64_t nextSerial=0;
static unsigned readyKinds=0;
static bool observationFailed=false;
static bool observedBlock=false;
static uint64_t generation=0;
static int Slot(Kind kind){return kind==Kind::Keyboard?0:kind==Kind::Mouse?1:-1;}
static void ObservationFailed() {
    AcquireSRWLockExclusive(&lock);observationFailed=true;ReleaseSRWLockExclusive(&lock);
}
static bool Equal(REFGUID a,REFGUID b){return !std::memcmp(&a,&b,sizeof(GUID));}
static void** Table(void* object,unsigned slots) {
    if(!object || IsBadReadPtr(object,sizeof(void*)))return nullptr;
    auto table=*reinterpret_cast<void***>(object);
    return table && !IsBadReadPtr(table,slots*sizeof(void*))?table:nullptr;
}
static Device Original(void* object) {
    const auto table=Table(object,3);Device result;
    AcquireSRWLockShared(&lock);
    for(const auto& entry:devices)if(entry.table==table){result=entry;break;}
    ReleaseSRWLockShared(&lock);return result;
}
static LiveDevice Tracked(void* object) {
    LiveDevice result;AcquireSRWLockShared(&lock);
    for(const auto& entry:live)if(entry.Has(object)){result=entry;break;}
    ReleaseSRWLockShared(&lock);return result;
}
static void RecomputeReady() {
    readyKinds=0;
    for(const auto& entry:live)if(entry.serial && Slot(entry.kind)>=0) {
        if(!entry.layout.size) {readyKinds=0;return;}
        readyKinds|=1u<<Slot(entry.kind);
    }
}
static Kind DeviceKind(void* object) {
    const auto table=Table(object,4);if(!table || !table[3])return Kind::Unknown;
    DIDEVCAPS caps{};caps.dwSize=sizeof caps;
    if(FAILED(reinterpret_cast<Caps>(table[3])(object,&caps)))return Kind::Unknown;
    const auto type=GET_DIDEVICE_TYPE(caps.dwDevType);
    // The DirectInput 8 SDK hides these two legacy dwDevType constants.
    constexpr DWORD legacyKeyboard=3,legacyMouse=2;
    if(type==DI8DEVTYPE_KEYBOARD || type==legacyKeyboard)return Kind::Keyboard;
    if(type==DI8DEVTYPE_MOUSE || type==legacyMouse)return Kind::Mouse;
    return Kind::Other;
}
struct Capture {bool suppress=false;uint64_t generation=0;};
static Capture Observe(const LiveDevice& device) {
    AcquireSRWLockExclusive(&lock);
    const bool blocked=freecam::FlightOwnsInput();
    if(blocked && !observedBlock) ++generation;
    observedBlock=blocked;
    // A newly applied, unsupported format cannot enter flight. If the format
    // changes underneath a live camera, keep it quiet until the camera exits.
    const bool waiting=device.layout.size && device.releasedGeneration!=generation;
    const Capture result{device.serial && (blocked || waiting),generation};
    ReleaseSRWLockExclusive(&lock);
    return result;
}
static bool Neutral(const Layout& layout,DWORD bytes,const void* value) {
    if(!layout.size || !value || bytes!=layout.size) return false;
    const auto* data=static_cast<const BYTE*>(value);
    for(DWORD i=0;i<bytes;++i) if(layout.buttons[i] && (data[i]&0x80)) return false;
    return true;
}
static void Released(const LiveDevice& device,uint64_t sampleGeneration,bool neutral) {
    if(!neutral || freecam::FlightOwnsInput()) return;
    AcquireSRWLockExclusive(&lock);
    if(generation==sampleGeneration && !freecam::FlightOwnsInput()) {
        for(auto& entry:live) if(entry.serial==device.serial) {
            entry.releasedGeneration=generation;
            break;
        }
    }
    ReleaseSRWLockExclusive(&lock);
}
static bool NeutralNow(void* object,const Device& original,const Layout& layout) {
    std::array<BYTE,256> state{};
    return layout.size && SUCCEEDED(original.state(object,layout.size,state.data()))
        && Neutral(layout,layout.size,state.data());
}
static void MouseState(const LiveDevice& device,DWORD bytes,void* value) {
    if(!device.mouseLook || !device.mouseLook() || !value || bytes<sizeof(LONG))return;
    for(auto offset:{device.x,device.y})if(offset<=bytes-sizeof(LONG))
        std::memset(static_cast<uint8_t*>(value)+offset,0,sizeof(LONG));
}
static void MouseData(const LiveDevice& device,DWORD bytes,DIDEVICEOBJECTDATA* values,DWORD count,DWORD capacity) {
    if(!device.mouseLook || !device.mouseLook() || !values || count>capacity
        || bytes<2*sizeof(DWORD) || bytes>sizeof(DIDEVICEOBJECTDATA) || count>65536/bytes)return;
    for(DWORD i=0;i<count;++i) {
        auto* event=reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<uint8_t*>(values)+size_t(i)*bytes);
        if(event->dwOfs==device.x || event->dwOfs==device.y)event->dwData=0;
    }
}
static HRESULT WINAPI GetState(void* object,DWORD bytes,void* value) {
    const auto original=Original(object);if(!original.state)return E_FAIL;
    const auto device=Tracked(object);
    if(!device.serial || DeviceKind(object)!=device.kind) return original.state(object,bytes,value);
    const auto before=Observe(device);
    const HRESULT result=original.state(object,bytes,value);
    const auto after=Observe(device);
    if(!before.suppress && !after.suppress) {
        if(SUCCEEDED(result) && device.kind==Kind::Mouse)MouseState(device,bytes,value);
        return result;
    }
    if(SUCCEEDED(result) && value) {
        if(before.generation==after.generation && !freecam::FlightOwnsInput()
            && Neutral(device.layout,bytes,value)) {
            // A state poll can see neutral while an older buffered press is
            // still queued. Drain it before returning this device to gameplay.
            DWORD discard=INFINITE;
            const HRESULT drained=original.data(object,sizeof(DIDEVICEOBJECTDATA),nullptr,&discard,0);
            Released(device,before.generation,SUCCEEDED(drained) || drained==DIERR_NOTBUFFERED);
        }
        std::memset(value,0,bytes); // The neutral release sample remains consumed.
    }
    return result;
}
static HRESULT WINAPI GetData(void* object,DWORD bytes,DIDEVICEOBJECTDATA* values,DWORD* count,DWORD flags) {
    const auto original=Original(object);if(!original.data || !original.state)return E_FAIL;
    const auto device=Tracked(object);
    if(!device.serial || DeviceKind(object)!=device.kind) return original.data(object,bytes,values,count,flags);
    const auto before=Observe(device);
    const DWORD capacity=count && !IsBadReadPtr(count,sizeof *count)?*count:0;
    const HRESULT result=original.data(object,bytes,values,count,flags);
    const auto after=Observe(device);
    if(!before.suppress && !after.suppress) {
        if(SUCCEEDED(result) && device.kind==Kind::Mouse && count)MouseData(device,bytes,values,*count,capacity);
        return result;
    }
    if(count && !IsBadWritePtr(count,sizeof *count)) {
        const DWORD returned=*count;
        if(values && returned<=capacity && bytes>=sizeof(DIDEVICEOBJECTDATA_DX3)
            && bytes<=sizeof(DIDEVICEOBJECTDATA) && returned<=65536/bytes
            && !IsBadWritePtr(values,returned*bytes))std::memset(values,0,returned*bytes);
        *count=0;
    }
    // NULL + INFINITE discards the queued DirectInput records. Do not leave
    // PEEKed or overflowed click events waiting to fire when camera mode ends.
    DWORD discard=INFINITE;
    const auto drained=original.data(object,bytes,nullptr,&discard,0);
    if(before.generation==after.generation && SUCCEEDED(drained) && !freecam::FlightOwnsInput())
        Released(device,before.generation,NeutralNow(object,original,device.layout));
    return result;
}
static HRESULT WINAPI SetFormat(void* object,LPCDIDATAFORMAT format) {
    const auto original=Original(object);if(!original.format)return E_FAIL;
    const auto tracked=Tracked(object);
    const HRESULT hr=original.format(object,format);
    if(SUCCEEDED(hr) && tracked.serial) {
        Layout layout;
        DWORD x=MAXDWORD,y=MAXDWORD;
        if(format && format->dwDataSize && format->dwObjSize>=sizeof(DIOBJECTDATAFORMAT)
            && format->dwObjSize<=4096 && format->dwNumObjs<=4096 && format->rgodf) {
            layout.size=format->dwDataSize<=layout.buttons.size()?format->dwDataSize:0;
            for(DWORD i=0;i<format->dwNumObjs;++i) {
                const auto* field=reinterpret_cast<const DIOBJECTDATAFORMAT*>(
                    reinterpret_cast<const BYTE*>(format->rgodf)+size_t(format->dwObjSize)*i);
                if(field->dwType&DIDFT_BUTTON) {
                    if(field->dwOfs<layout.size)layout.buttons.set(field->dwOfs);
                    else layout.size=0;
                }
                if(tracked.kind!=Kind::Mouse || !(format->dwFlags&DIDF_RELAXIS) || !field->pguid
                    || format->dwDataSize<sizeof(LONG) || field->dwOfs>format->dwDataSize-sizeof(LONG)) continue;
                if(Equal(*field->pguid,GUID_XAxis)) x=field->dwOfs;
                if(Equal(*field->pguid,GUID_YAxis)) y=field->dwOfs;
            }
        }
        AcquireSRWLockExclusive(&lock);
        for(auto& entry:live)if(entry.serial==tracked.serial){
            entry.x=x;entry.y=y;entry.layout=layout;break;
        }
        RecomputeReady();
        ReleaseSRWLockExclusive(&lock);
    }
    return hr;
}
static ULONG WINAPI ReleaseDevice(void* object) {
    const auto original=Original(object);if(!original.release)return 0;
    const auto tracked=Tracked(object);
    const ULONG count=original.release(object); // Native object/vptr remains untouched, even during Release.
    if(!count && tracked.serial) {
        AcquireSRWLockExclusive(&lock);
        for(auto& entry:live)if(entry.serial==tracked.serial){entry={};break;}
        RecomputeReady();ReleaseSRWLockExclusive(&lock);
    }
    return count;
}
static bool Replace(void** slot,void* expected,void* replacement) {
    DWORD protection=0;
    if(!VirtualProtect(slot,sizeof(void*),PAGE_READWRITE,&protection))return false;
    const bool replaced=InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(slot),replacement,expected)==expected;
    DWORD unused=0;VirtualProtect(slot,sizeof(void*),protection,&unused);
    return replaced;
}
static bool ObserveDeviceTable(void* object,bool full) {
    auto table=Table(object,full?12:3);if(!table || !table[2])return false;
    AcquireSRWLockExclusive(&lock);
    Device* entry=nullptr;
    for(auto& item:devices)if(item.table==table){entry=&item;break;}
    if(!entry)for(auto& item:devices)if(!item.table){entry=&item;break;}
    bool installed=false;
    if(entry) {
        if(!entry->table && table[2]!=(void*)&ReleaseDevice) {
            entry->table=table;entry->release=reinterpret_cast<Release>(table[2]);
        }
        if(entry->table==table && entry->release) {
            installed=table[2]==(void*)&ReleaseDevice || Replace(table+2,(void*)entry->release,(void*)&ReleaseDevice);
            if(full) {
                if(!entry->state && table[9]!=(void*)&GetState)entry->state=reinterpret_cast<State>(table[9]);
                if(!entry->data && table[10]!=(void*)&GetData)entry->data=reinterpret_cast<Data>(table[10]);
                if(!entry->format && table[11]!=(void*)&SetFormat)entry->format=reinterpret_cast<Format>(table[11]);
                const bool state=entry->state && (table[9]==(void*)&GetState || Replace(table+9,(void*)entry->state,(void*)&GetState));
                const bool data=entry->data && (table[10]==(void*)&GetData || Replace(table+10,(void*)entry->data,(void*)&GetData));
                const bool format=entry->format && (table[11]==(void*)&SetFormat || Replace(table+11,(void*)entry->format,(void*)&SetFormat));
                installed=installed && state && data && format;
            }
        }
    }
    ReleaseSRWLockExclusive(&lock);
    return installed;
}
static bool ObserveFactoryTable(void* object);
static void ObserveObject(void* object,Kind requested,MouseLookGate mouseLook) {
    const bool factory=requested==Kind::Factory;
    auto table=Table(object,factory?4:12);
    if(!table || (!factory && DeviceKind(object)!=requested)){ObservationFailed();return;}
    // Windows exposes A/W aliases at different addresses within one object.
    // Keep their format/ownership together and also see a final IUnknown release.
    void* aliases[4]{object};void* refs[3]{};bool full[4]{true};unsigned count=1;
    const GUID* ids[]{factory?&IID_IDirectInput8A:&IID_IDirectInputDevice8A,
        factory?&IID_IDirectInput8W:&IID_IDirectInputDevice8W,&IID_IUnknown};
    const auto query=reinterpret_cast<Query>(table[0]);
    if(query)for(unsigned i=0;i<3;++i) {
        void* value=nullptr;
        if(SUCCEEDED(query(object,*ids[i],&value)) && value) {
            refs[i]=value;unsigned at=0;while(at<count && aliases[at]!=value)++at;
            if(at==count){aliases[count]=value;full[count]=i<2;++count;}
            else if(i<2)full[at]=true;
        }
    }
    bool installed=true;
    for(unsigned i=0;i<count;++i) {
        installed=ObserveDeviceTable(aliases[i],full[i] && !factory) && installed;
        if(factory && full[i]) installed=ObserveFactoryTable(aliases[i]) && installed;
    }
    AcquireSRWLockExclusive(&lock);
    LiveDevice* tracked=nullptr;
    for(auto& entry:live)if(entry.Has(object)){tracked=&entry;break;}
    if(!tracked)for(auto& entry:live)if(!entry.serial){tracked=&entry;break;}
    if(installed && tracked) {
        // Each CreateDevice publication starts a fresh generation. An old
        // Release returning on another thread must not retire a reused address.
        *tracked={};tracked->serial=++nextSerial;tracked->kind=requested;
        tracked->releasedGeneration=generation;
        std::memcpy(tracked->aliases,aliases,sizeof aliases);tracked->mouseLook=mouseLook;
        RecomputeReady();
    } else {installed=false;observationFailed=true;}
    ReleaseSRWLockExclusive(&lock);
    for(auto* ref:refs)if(ref)reinterpret_cast<Release>(Table(ref,3)[2])(ref);
    if(factory) LOG("freecam desktop: native DirectInput factory guards %s",installed?"ready":"unavailable");
    else LOG("freecam desktop: %s state/buffer guard %s",requested==Kind::Keyboard?"keyboard":"mouse",installed?"ready":"unavailable");
}
static HRESULT WINAPI CreateDevice(void* object,REFGUID guid,void** result,IUnknown* outer) {
    const auto table=Table(object,4);Factory original;
    AcquireSRWLockShared(&lock);
    for(const auto& entry:factories)if(entry.table==table){original=entry;break;}
    ReleaseSRWLockShared(&lock);
    if(!original.create)return E_FAIL;
    const auto owner=Tracked(object);
    if(owner.kind!=Kind::Factory) return original.create(object,guid,result,outer);
    const HRESULT hr=original.create(object,guid,result,outer);
    if(SUCCEEDED(hr) && result && *result && !outer) {
        const auto kind=Equal(guid,Keyboard)?Kind::Keyboard:Equal(guid,Mouse)?Kind::Mouse:DeviceKind(*result);
        if(kind==Kind::Keyboard || kind==Kind::Mouse)ObserveObject(*result,kind,owner.mouseLook);
    }
    if(FAILED(hr))LOG("freecam desktop: CreateDevice %08lx failed hr=%08lx",guid.Data1,static_cast<unsigned long>(hr));
    return hr;
}
static bool ObserveFactoryTable(void* object) {
    auto table=Table(object,4);if(!table || !table[3]){ObservationFailed();return false;}
    AcquireSRWLockExclusive(&lock);
    Factory* entry=nullptr;
    for(auto& item:factories)if(item.table==table){entry=&item;break;}
    if(!entry)for(auto& item:factories)if(!item.table){entry=&item;break;}
    bool installed=false;
    if(entry) {
        if(!entry->table && table[3]!=(void*)&CreateDevice)*entry={table,reinterpret_cast<Create>(table[3])};
        if(entry->table==table && entry->create) {
            installed=table[3]==(void*)&CreateDevice || Replace(table+3,(void*)entry->create,(void*)&CreateDevice);
        }
    }
    if(!installed)observationFailed=true;
    ReleaseSRWLockExclusive(&lock);
    return installed;
}
}
void ObserveDirectInput(void* object,MouseLookGate mouseLook) {
    // Other clients can share Windows' dispatch tables. Only factories handed
    // to this game proxy, their A/W aliases and their devices own capture.
    ObserveObject(object,Kind::Factory,mouseLook);
}
bool Ready(){AcquireSRWLockShared(&lock);const bool ready=!observationFailed && readyKinds==3;ReleaseSRWLockShared(&lock);return ready;}
void RequireRelease(){AcquireSRWLockExclusive(&lock);++generation;ReleaseSRWLockExclusive(&lock);}
}
