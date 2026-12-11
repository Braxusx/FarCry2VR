#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "freecam_desktop_input.h"
#include "freecam.h"

static void Flight(bool on) {
    freecam::detail::flags.store(on ? freecam::detail::Active : 0);
}
void LogWrite(const char*,...){}

// All devices deliberately share one native table. A mouse's format must
// belong to the object, not the table or device class.
struct Device {
    void** table;DWORD type;ULONG refs=1;
    Device(void** nativeTable,DWORD nativeType):table(nativeTable),type(nativeType){}
    std::array<BYTE,256> state{};
    std::vector<DIDEVICEOBJECTDATA> events;
    DWORD stateBytes=sizeof(DIMOUSESTATE2),lastFlags=0,lastCapacity=0;
    HRESULT stateResult=DI_OK,dataResult=DI_OK,formatResult=DI_OK;
    unsigned stateCalls=0,dataCalls=0,formatCalls=0,releaseCalls=0,drains=0;
};
struct Factory {void** table;Device* key;Device* mouse;ULONG refs=1;unsigned calls=0;};
static bool look=false;
static bool MotionGate(){return look;}
static ULONG WINAPI DeviceRelease(void* obj){auto& d=*static_cast<Device*>(obj);++d.releaseCalls;assert(d.refs);return --d.refs;}
static ULONG WINAPI FactoryRelease(void* obj){return --static_cast<Factory*>(obj)->refs;}
static HRESULT WINAPI Caps(void* obj,DIDEVCAPS* caps){caps->dwDevType=static_cast<Device*>(obj)->type;return DI_OK;}
static HRESULT WINAPI State(void* obj,DWORD bytes,void* result){
    auto& d=*static_cast<Device*>(obj);++d.stateCalls;
    if(FAILED(d.stateResult))return d.stateResult;
    if(bytes!=d.stateBytes || !result)return DIERR_INVALIDPARAM;
    std::memcpy(result,d.state.data(),bytes);return d.stateResult;
}
static HRESULT WINAPI Data(void* obj,DWORD bytes,DIDEVICEOBJECTDATA* values,DWORD* count,DWORD flags){
    auto& d=*static_cast<Device*>(obj);++d.dataCalls;d.lastFlags=flags;
    assert(count);d.lastCapacity=*count;
    if(FAILED(d.dataResult))return d.dataResult;
    assert(bytes==sizeof(DIDEVICEOBJECTDATA) || bytes==sizeof(DIDEVICEOBJECTDATA_DX3));
    if(!values && *count==INFINITE){++d.drains;*count=DWORD(d.events.size());d.events.clear();return d.dataResult;}
    const auto n=std::min<size_t>(*count,d.events.size());
    for(size_t i=0;i<n;++i)if(values)
        std::memcpy(reinterpret_cast<BYTE*>(values)+i*bytes,&d.events[i],bytes);
    *count=DWORD(n);
    if(!(flags&DIGDD_PEEK))d.events.erase(d.events.begin(),d.events.begin()+n);
    return d.dataResult;
}
static HRESULT WINAPI Format(void* obj,LPCDIDATAFORMAT format){
    auto& d=*static_cast<Device*>(obj);++d.formatCalls;
    if(FAILED(d.formatResult))return d.formatResult;
    if(!format)return DIERR_INVALIDPARAM;
    d.stateBytes=format->dwDataSize;return d.formatResult;
}
static HRESULT WINAPI Create(void* obj,REFGUID guid,void** result,IUnknown*){
    auto& f=*static_cast<Factory*>(obj);++f.calls;
    *result=IsEqualGUID(guid,GUID_SysKeyboard)?f.key:f.mouse;return DI_OK;
}
using CreateFn=HRESULT(WINAPI*)(void*,REFGUID,void**,IUnknown*);
using StateFn=HRESULT(WINAPI*)(void*,DWORD,void*);
using DataFn=HRESULT(WINAPI*)(void*,DWORD,DIDEVICEOBJECTDATA*,DWORD*,DWORD);
using FormatFn=HRESULT(WINAPI*)(void*,LPCDIDATAFORMAT);
using ReleaseFn=ULONG(WINAPI*)(void*);
static HRESULT Read(Device& d,void* result,DWORD bytes=sizeof(DIMOUSESTATE2)){
    const auto before=d.stateCalls;
    const HRESULT hr=reinterpret_cast<StateFn>(d.table[9])(&d,bytes,result);
    assert(d.stateCalls==before+1);return hr;
}
static HRESULT Events(Device& d,DIDEVICEOBJECTDATA* result,DWORD* count,DWORD flags=0,DWORD bytes=sizeof(DIDEVICEOBJECTDATA)){
    return reinterpret_cast<DataFn>(d.table[10])(&d,bytes,result,count,flags);
}
static HRESULT SetFormat(Device& d,const DIDATAFORMAT& format){
    const auto before=d.formatCalls;
    const HRESULT hr=reinterpret_cast<FormatFn>(d.table[11])(&d,&format);
    assert(d.formatCalls==before+1);return hr;
}
static void Put(Device& d,DWORD offset,LONG value){std::memcpy(d.state.data()+offset,&value,sizeof value);}
static LONG Get(const void* value,DWORD offset){LONG out;std::memcpy(&out,static_cast<const BYTE*>(value)+offset,sizeof out);return out;}
static bool Zero(const void* value,size_t bytes){const auto* p=static_cast<const BYTE*>(value);return std::all_of(p,p+bytes,[](BYTE b){return b==0;});}
static DIDEVICEOBJECTDATA Event(DWORD offset,DWORD value,DWORD sequence){return {offset,value,1000+sequence,sequence,ULONG_PTR(2000+sequence)};}

struct MouseFormat {
    DIOBJECTDATAFORMAT objects[5];DIDATAFORMAT value;
    MouseFormat(DWORD x,DWORD y,DWORD z,DWORD flags=DIDF_RELAXIS):objects{
        {&GUID_XAxis,x,DIDFT_RELAXIS|DIDFT_MAKEINSTANCE(0),0},
        {&GUID_YAxis,y,DIDFT_RELAXIS|DIDFT_MAKEINSTANCE(1),0},
        {&GUID_ZAxis,z,DIDFT_RELAXIS|DIDFT_MAKEINSTANCE(2),0},
        {&GUID_Button,12,DIDFT_BUTTON|DIDFT_MAKEINSTANCE(0),0},
        {&GUID_Button,19,DIDFT_BUTTON|DIDFT_MAKEINSTANCE(7),0}},
        value{sizeof(DIDATAFORMAT),sizeof(DIOBJECTDATAFORMAT),flags,sizeof(DIMOUSESTATE2),5,objects}{}
};
static void Make(Factory& f,Device& d,REFGUID guid){
    void* result=nullptr;const auto before=f.calls;
    assert(reinterpret_cast<CreateFn>(f.table[3])(&f,guid,&result,nullptr)==DI_OK);
    assert(result==&d && f.calls==before+1);
}
static void TestFormatsAndBuffers(Device& a,Device& b,Device& key){
    MouseFormat standard(0,4,8),swizzled(8,0,4);
    assert(SetFormat(a,standard.value)==DI_OK && SetFormat(b,swizzled.value)==DI_OK);
    Put(a,0,123);Put(a,4,-456);Put(a,8,7);a.state[12]=0x80;a.state[19]=0x80;
    Put(b,8,234);Put(b,0,-567);Put(b,4,9);b.state[12]=0x80;
    std::array<BYTE,20> sample{};
    look=false;
    assert(Read(a,sample.data())==DI_OK && !std::memcmp(sample.data(),a.state.data(),sample.size()));
    assert(Read(b,sample.data())==DI_OK && !std::memcmp(sample.data(),b.state.data(),sample.size()));
    look=true;
    assert(Read(a,sample.data())==DI_OK && Get(sample.data(),0)==0 && Get(sample.data(),4)==0);
    assert(Get(sample.data(),8)==7 && sample[12]==0x80 && sample[19]==0x80);
    assert(Read(b,sample.data())==DI_OK && Get(sample.data(),8)==0 && Get(sample.data(),0)==0);
    assert(Get(sample.data(),4)==9 && sample[12]==0x80);
    key.state[31]=0x80;std::array<BYTE,256> keySample{};
    assert(Read(key,keySample.data(),DWORD(keySample.size()))==DI_OK && keySample==key.state);
    // Native rejection must retain the HRESULT and the last accepted format.
    a.formatResult=DIERR_INVALIDPARAM;
    assert(SetFormat(a,swizzled.value)==DIERR_INVALIDPARAM);
    assert(Read(a,sample.data())==DI_OK && Get(sample.data(),8)==7 && Get(sample.data(),0)==0);
    a.formatResult=DI_OK;MouseFormat absolute(0,4,8,DIDF_ABSAXIS);
    assert(SetFormat(a,absolute.value)==DI_OK);
    assert(Read(a,sample.data())==DI_OK && !std::memcmp(sample.data(),a.state.data(),sample.size()));
    assert(SetFormat(a,standard.value)==DI_OK);
    a.stateResult=DIERR_INPUTLOST;sample.fill(0x5a);
    assert(Read(a,sample.data())==DIERR_INPUTLOST && std::all_of(sample.begin(),sample.end(),[](BYTE n){return n==0x5a;}));
    a.stateResult=DI_OK;

    const std::vector<DIDEVICEOBJECTDATA> events{Event(0,123,1),Event(4,DWORD(-456),2),Event(8,7,3),Event(12,0x80,4)};
    a.events=events;std::array<DIDEVICEOBJECTDATA,4> output{};DWORD count=4;
    look=false;auto calls=a.dataCalls;
    assert(Events(a,output.data(),&count,DIGDD_PEEK)==DI_OK && count==4 && a.dataCalls==calls+1);
    assert(a.lastFlags==DIGDD_PEEK && a.lastCapacity==4 && a.events.size()==4);
    assert(!std::memcmp(output.data(),events.data(),sizeof output));
    look=true;count=4;calls=a.dataCalls;a.dataResult=DI_BUFFEROVERFLOW;
    assert(Events(a,output.data(),&count,DIGDD_PEEK)==DI_BUFFEROVERFLOW && count==4 && a.dataCalls==calls+1);
    assert(a.lastFlags==DIGDD_PEEK && a.events.size()==4);
    for(size_t i=0;i<events.size();++i){auto expected=events[i];if(i<2)expected.dwData=0;assert(!std::memcmp(&output[i],&expected,sizeof expected));}
    a.dataResult=DI_OK;
    // DX3's 16-byte stride must retain timestamps/sequences and the caller tail.
    std::array<BYTE,4*sizeof(DIDEVICEOBJECTDATA_DX3)+8> dx3;dx3.fill(0xa5);count=4;calls=a.dataCalls;
    assert(Events(a,reinterpret_cast<DIDEVICEOBJECTDATA*>(dx3.data()),&count,0,sizeof(DIDEVICEOBJECTDATA_DX3))==DI_OK);
    assert(count==4 && a.dataCalls==calls+1 && a.events.empty());
    for(size_t i=0;i<events.size();++i){auto expected=events[i];if(i<2)expected.dwData=0;assert(!std::memcmp(dx3.data()+i*sizeof(DIDEVICEOBJECTDATA_DX3),&expected,sizeof(DIDEVICEOBJECTDATA_DX3)));}
    assert(std::all_of(dx3.end()-8,dx3.end(),[](BYTE n){return n==0xa5;}));
    // The second mouse uses a different format on the same native vtable.
    b.events=events;count=4;calls=b.dataCalls;
    assert(Events(b,output.data(),&count,DIGDD_PEEK)==DI_OK && b.dataCalls==calls+1);
    assert(output[0].dwData==0 && output[1].dwData==DWORD(-456) && output[2].dwData==0 && output[3].dwData==0x80);
    a.dataResult=DIERR_INPUTLOST;std::memset(output.data(),0x6b,sizeof output);count=4;calls=a.dataCalls;
    assert(Events(a,output.data(),&count,DIGDD_PEEK)==DIERR_INPUTLOST && count==4 && a.dataCalls==calls+1);
    assert(std::all_of(reinterpret_cast<BYTE*>(output.data()),reinterpret_cast<BYTE*>(output.data())+sizeof output,[](BYTE n){return n==0x6b;}));
    a.dataResult=DI_OK;key.state.fill(0);b.state.fill(0);b.events.clear();
}
static void TestCapture(Device& mouse,Device& key){
    MouseFormat standard(0,4,8);assert(SetFormat(mouse,standard.value)==DI_OK);
    Put(mouse,0,123);Put(mouse,4,456);Put(mouse,8,7);mouse.state[12]=0x80;
    std::array<BYTE,20> sample{};look=true;
    Flight(true);freecam::desktop::RequireRelease();
    assert(Read(mouse,sample.data())==DI_OK && Zero(sample.data(),sample.size()));
    mouse.events={Event(0,123,1),Event(12,0x80,2)};
    std::array<DIDEVICEOBJECTDATA,2> output{};DWORD count=2;
    auto calls=mouse.dataCalls,drains=mouse.drains;
    assert(Events(mouse,output.data(),&count,DIGDD_PEEK)==DI_OK && count==0 && Zero(output.data(),sizeof output));
    // One original request plus the intentional non-PEEK drain while captured.
    assert(mouse.dataCalls==calls+2 && mouse.drains==drains+1 && mouse.events.empty());
    Flight(false);
    assert(Read(mouse,sample.data())==DI_OK && Zero(sample.data(),sample.size()));
    mouse.state[12]=0;mouse.state[19]=0;
    assert(Read(mouse,sample.data())==DI_OK && Zero(sample.data(),sample.size()));
    mouse.state[12]=0x80;
    assert(Read(mouse,sample.data())==DI_OK && Get(sample.data(),0)==0 && Get(sample.data(),4)==0);
    assert(Get(sample.data(),8)==7 && sample[12]==0x80);
    std::array<BYTE,256> keySample{};
    assert(Read(key,keySample.data(),DWORD(keySample.size()))==DI_OK && Zero(keySample.data(),keySample.size()));
    // Entry/exit with no poll in flight must still consume a held click.
    freecam::desktop::RequireRelease();
    mouse.events={Event(12,0x80,1)};count=2;calls=mouse.dataCalls;
    assert(Events(mouse,output.data(),&count,DIGDD_PEEK)==DI_OK && count==0 && mouse.dataCalls==calls+2);
    mouse.state[12]=0;count=2;calls=mouse.dataCalls;
    assert(Events(mouse,output.data(),&count,DIGDD_PEEK)==DI_OK && count==0 && mouse.dataCalls==calls+2);
    mouse.state[12]=0x80;mouse.events={Event(0,17,1),Event(12,0x80,2)};count=2;calls=mouse.dataCalls;
    assert(Events(mouse,output.data(),&count,DIGDD_PEEK)==DI_OK && count==2 && mouse.dataCalls==calls+1);
    assert(output[0].dwData==0 && output[1].dwData==0x80);
    assert(Read(key,keySample.data(),DWORD(keySample.size()))==DI_OK && Zero(keySample.data(),keySample.size()));
}
int main(){
    void* deviceTable[32]{};deviceTable[2]=(void*)DeviceRelease;deviceTable[3]=(void*)Caps;
    deviceTable[9]=(void*)State;deviceTable[10]=(void*)Data;deviceTable[11]=(void*)Format;
    void* factoryTable[11]{};factoryTable[2]=(void*)FactoryRelease;factoryTable[3]=(void*)Create;
    // Reuse native tables and object addresses. Final release must retire format
    // state and readiness without filling up the per-object registry.
    for(unsigned generation=0;generation<64;++generation){
        Device key{deviceTable,DI8DEVTYPE_KEYBOARD},a{deviceTable,DI8DEVTYPE_MOUSE},b{deviceTable,DI8DEVTYPE_MOUSE};
        key.stateBytes=256;Factory factory{factoryTable,&key,&a};
        freecam::desktop::ObserveDirectInput(&factory,MotionGate);assert(factory.table==factoryTable);
        Make(factory,key,GUID_SysKeyboard);Make(factory,a,GUID_SysMouse);
        factory.mouse=&b;Make(factory,b,GUID_SysMouse);assert(!freecam::desktop::Ready());
        assert(key.table==deviceTable && a.table==deviceTable && b.table==deviceTable);
        // New objects must not inherit a prior occupant's accepted format.
        Put(a,0,123);Put(a,4,456);Put(a,8,7);look=true;std::array<BYTE,20> sample{};
        assert(Read(a,sample.data())==DI_OK && !std::memcmp(sample.data(),a.state.data(),sample.size()));
        assert(SetFormat(key,c_dfDIKeyboard)==DI_OK);
        MouseFormat both(0,4,8);
        assert(SetFormat(a,both.value)==DI_OK && SetFormat(b,both.value)==DI_OK && freecam::desktop::Ready());
        if(generation==0)TestFormatsAndBuffers(a,b,key);
        TestCapture(a,key);a.refs=2;
        assert(reinterpret_cast<ReleaseFn>(a.table[2])(&a)==1 && freecam::desktop::Ready());
        assert(reinterpret_cast<ReleaseFn>(a.table[2])(&a)==0 && freecam::desktop::Ready());
        assert(a.releaseCalls==2 && a.table==deviceTable);
        assert(reinterpret_cast<ReleaseFn>(b.table[2])(&b)==0 && !freecam::desktop::Ready());
        assert(reinterpret_cast<ReleaseFn>(key.table[2])(&key)==0 && !freecam::desktop::Ready());
        assert(reinterpret_cast<ReleaseFn>(factory.table[2])(&factory)==0 && factory.table==factoryTable);
    }
    freecam::desktop::ObserveDirectInput(nullptr,MotionGate);assert(!freecam::desktop::Ready());
    std::puts("Native vptrs, per-object mouse formats, exact X/Y filtering, buffered HRESULT/PEEK/stride, capture/rearm and 64 release/recreate cycles passed");
}
