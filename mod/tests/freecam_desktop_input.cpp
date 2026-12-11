#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "freecam_desktop_input.h"
#include "freecam.h"

static void Flight(bool on) {
    freecam::detail::flags.store(on ? freecam::detail::Active : 0);
}
void LogWrite(const char*,...){}
static void require(bool v,const char* text){if(!v){std::fprintf(stderr,"Freecam desktop: %s\n",text);std::exit(1);}}
static constexpr GUID Keyboard{0x6f1d2b61,0xd5a0,0x11cf,{0xbf,0xc7,0x44,0x45,0x53,0x54,0,0}};
static constexpr GUID Mouse{0x6f1d2b60,0xd5a0,0x11cf,{0xbf,0xc7,0x44,0x45,0x53,0x54,0,0}};
struct FakeDevice {
    void** table=nullptr;DWORD type=0,size=0;
    std::array<unsigned char,256> state{};
    std::array<DIDEVICEOBJECTDATA,4> events{};
    DWORD count=0,lastFlags=0;unsigned stateCalls=0,dataCalls=0,drains=0;
    HRESULT stateResult=DI_OK,dataResult=DI_OK;
};
struct FakeFactory {void** table;FakeDevice* keyboard;FakeDevice* mouse;unsigned creates=0;};
static HRESULT WINAPI Caps(void* self,DIDEVCAPS* result){result->dwDevType=static_cast<FakeDevice*>(self)->type;return DI_OK;}
static ULONG WINAPI Release(void*){return 0;}
static HRESULT WINAPI Format(void*,LPCDIDATAFORMAT){return DI_OK;}
static HRESULT WINAPI State(void* self,DWORD size,void* output){
    auto& d=*static_cast<FakeDevice*>(self);++d.stateCalls;
    if(size!=d.size)return DIERR_INVALIDPARAM;
    if(SUCCEEDED(d.stateResult))std::memcpy(output,d.state.data(),size);
    return d.stateResult;
}
static HRESULT WINAPI Data(void* self,DWORD size,DIDEVICEOBJECTDATA* output,DWORD* count,DWORD flags){
    auto& d=*static_cast<FakeDevice*>(self);++d.dataCalls;d.lastFlags=flags;
    if(!count || size!=sizeof(DIDEVICEOBJECTDATA))return DIERR_INVALIDPARAM;
    if(!output && *count==INFINITE){*count=d.count;d.count=0;++d.drains;return DI_OK;}
    if(!output){*count=d.count;return d.dataResult;}
    const auto n=std::min(*count,d.count);std::memcpy(output,d.events.data(),n*size);*count=n;
    if(!(flags&DIGDD_PEEK)){std::memmove(d.events.data(),d.events.data()+n,(d.count-n)*size);d.count-=n;}
    return d.dataResult;
}
static HRESULT WINAPI Create(void* self,REFGUID guid,void** output,IUnknown*){
    auto& f=*static_cast<FakeFactory*>(self);++f.creates;
    *output=std::memcmp(&guid,&Keyboard,sizeof(GUID))?f.mouse:f.keyboard;return DI_OK;
}
using StateFn=HRESULT (WINAPI*)(void*,DWORD,void*);
using DataFn=HRESULT (WINAPI*)(void*,DWORD,DIDEVICEOBJECTDATA*,DWORD*,DWORD);
using CreateFn=HRESULT (WINAPI*)(void*,REFGUID,void**,IUnknown*);
static HRESULT Read(FakeDevice& d,void* out){return reinterpret_cast<StateFn>(d.table[9])(&d,d.size,out);}
static HRESULT Buffered(FakeDevice& d,DIDEVICEOBJECTDATA* out,DWORD& n,DWORD flags=0){return reinterpret_cast<DataFn>(d.table[10])(&d,sizeof *out,out,&n,flags);}
static void Event(FakeDevice& d,DWORD ofs,DWORD value){d.events[0]={ofs,value,123,456,789};d.count=1;}
int main(){
    void* deviceTable[12]{};deviceTable[2]=(void*)&Release;deviceTable[3]=(void*)&Caps;
    deviceTable[9]=(void*)&State;deviceTable[10]=(void*)&Data;deviceTable[11]=(void*)&Format;
    FakeDevice key{deviceTable,DI8DEVTYPE_KEYBOARD,256},mouse{deviceTable,DI8DEVTYPE_MOUSE,sizeof(DIMOUSESTATE2)};
    void* factoryTable[4]{};factoryTable[2]=(void*)&Release;factoryTable[3]=(void*)&Create;FakeFactory factory{factoryTable,&key,&mouse};
    freecam::desktop::ObserveDirectInput(&factory);freecam::desktop::ObserveDirectInput(&factory);
    require(!freecam::desktop::Ready(),"factory alone cannot promise keyboard and mouse guards");
    void* created=nullptr;auto create=reinterpret_cast<CreateFn>(factory.table[3]);
    require(SUCCEEDED(create(&factory,Keyboard,&created,nullptr))&&created==&key,"original keyboard creation retained");
    require(!freecam::desktop::Ready(),"mouse adapter also required");
    require(SUCCEEDED(create(&factory,Mouse,&created,nullptr))&&created==&mouse,"shared mouse vtable creation retained");
    require(!freecam::desktop::Ready(),"unconfigured devices cannot capture");
    auto setFormat=[](FakeDevice& d,const DIDATAFORMAT& format) {
        return reinterpret_cast<HRESULT(WINAPI*)(void*,LPCDIDATAFORMAT)>(d.table[11])(&d,&format);
    };
    require(SUCCEEDED(setFormat(key,c_dfDIKeyboard)) && SUCCEEDED(setFormat(mouse,c_dfDIMouse2)),"native format installed");
    require(freecam::desktop::Ready()&&factory.creates==2,"both adapters ready without recursive originals");
    std::array<unsigned char,256> out{};key.state[20]=0x80;key.stateResult=S_FALSE;
    require(Read(key,out.data())==S_FALSE&&out==key.state&&key.stateCalls==1,"off-mode state bytes HRESULT and call count unchanged");
    Event(key,20,0x80);DWORD n=4;DIDEVICEOBJECTDATA records[4]{};key.dataResult=DI_BUFFEROVERFLOW;
    require(Buffered(key,records,n,DIGDD_PEEK)==DI_BUFFEROVERFLOW&&n==1&&key.count==1&&records[0].uAppData==789,
        "off-mode buffered flags count records and HRESULT unchanged");
    Flight(true);freecam::desktop::RequireRelease();out.fill(99);
    require(Read(key,out.data())==S_FALSE&&out==std::array<unsigned char,256>{},"active keyboard zeroed with original HRESULT");
    mouse.state[0]=40;mouse.state[12]=0x80;out.fill(0);
    require(Read(mouse,out.data())==DI_OK&&out[0]==0&&out[12]==0,"active mouse axes and buttons zeroed");
    Event(key,20,0x80);n=4;
    require(Buffered(key,records,n,DIGDD_PEEK)==DI_BUFFEROVERFLOW&&n==0&&key.count==0&&key.drains==1,
        "active PEEK events discarded and queue drained");
    FakeDevice joystick{deviceTable,DI8DEVTYPE_JOYSTICK,256};joystick.state[20]=0x80;
    require(Read(joystick,out.data())==DI_OK&&out==joystick.state,"unrelated device sharing vtable passes through");
    Flight(false);freecam::desktop::RequireRelease();out.fill(99);
    Read(key,out.data());require(out==std::array<unsigned char,256>{},"held key remains blocked after exit");
    key.state.fill(0);Read(key,out.data());key.state[20]=0x80;Read(key,out.data());
    require(out[20]==0x80,"new key press after neutral is delivered");
    Read(mouse,out.data());require(out[12]==0,"mouse button independently waits for release");
    mouse.state[12]=0;Read(mouse,out.data());mouse.state[0]=9;Read(mouse,out.data());
    require(out[0]==9,"mouse resumes after neutral button sample");
    freecam::desktop::RequireRelease();Event(key,20,0x80);n=4;Buffered(key,records,n);
    require(n==0,"buffer-only caller also waits for physical key release");
    key.state.fill(0);Event(key,20,0);n=4;Buffered(key,records,n);require(n==0,"buffer release sample consumed");
    key.state[20]=0x80;Event(key,20,0x80);n=4;Buffered(key,records,n);require(n==1,"buffer-only fresh key press resumes");
    setFormat(mouse,c_dfDIMouse);mouse.size=sizeof(DIMOUSESTATE);mouse.state[12]=0x80;freecam::desktop::RequireRelease();
    Event(mouse,12,0x80);n=4;Buffered(mouse,records,n);require(n==0,"four-button mouse buffer waits for release");
    mouse.state[12]=0;Event(mouse,12,0);n=4;Buffered(mouse,records,n);require(n==0,"four-button mouse fallback accepts neutral sample");
    mouse.state[12]=0x80;Event(mouse,12,0x80);n=4;Buffered(mouse,records,n);require(n==1,"four-button mouse resumes fresh press");
    // A mixed state/buffer backend can leave a press queued throughout
    // flight, then poll its state before asking for queued events again.
    Event(key,20,0x80);key.state.fill(0);freecam::desktop::RequireRelease();
    Read(key,out.data());n=4;Buffered(key,records,n);
    require(n==0 && key.count==0,"state-first exit drains stale buffered actions");

    // Custom data layout with a button at byte 1 and unrelated high-bit data
    // at byte 28. Recognize only the buttons the device actually configured.
    DIOBJECTDATAFORMAT button{&GUID_Button,1,DIDFT_BUTTON|DIDFT_MAKEINSTANCE(0),0};
    DIDATAFORMAT custom{sizeof(DIDATAFORMAT),sizeof(DIOBJECTDATAFORMAT),DIDF_RELAXIS,32,1,&button};
    mouse.size=32;setFormat(mouse,custom);
    require(freecam::desktop::Ready(),"supported custom mouse format");
    mouse.state.fill(0);mouse.state[1]=mouse.state[28]=0x80;
    freecam::desktop::RequireRelease();Read(mouse,out.data());
    require(!out[1] && !out[28],"held custom button remains captured");
    mouse.state[1]=0;Read(mouse,out.data());Read(mouse,out.data());
    require(out[28]==0x80,"non-button data cannot keep a custom device captured");
    custom.dwDataSize=300;setFormat(mouse,custom);
    require(!freecam::desktop::Ready(),"unsupported layout cannot enter flight");
    setFormat(mouse,c_dfDIMouse);mouse.size=sizeof(DIMOUSESTATE);
    require(freecam::desktop::Ready(),"valid layout restores availability");

    FakeDevice otherClientKey{deviceTable,DI8DEVTYPE_KEYBOARD,256};
    FakeFactory otherClient{factoryTable,&otherClientKey,&mouse};
    require(SUCCEEDED(create(&otherClient,Keyboard,&created,nullptr)),"unrelated factory sharing native table");
    otherClientKey.state[20]=0x80;Flight(true);Read(otherClientKey,out.data());Flight(false);
    require(out[20]==0x80,"other DirectInput clients keep their own devices during flight");
    // A neutral keyboard cannot release another keyboard's held key.
    FakeDevice alternate{deviceTable,DI8DEVTYPE_KEYBOARD,256};
    FakeFactory alternateFactory{factoryTable,&alternate,&mouse};
    freecam::desktop::ObserveDirectInput(&alternateFactory);
    require(SUCCEEDED(create(&alternateFactory,Keyboard,&created,nullptr)),"second keyboard created");
    setFormat(alternate,c_dfDIKeyboard);key.state[20]=0x80;
    freecam::desktop::RequireRelease();Read(alternate,out.data());Read(key,out.data());
    require(!out[20],"release belongs to each device");
    key.state[20]=0;Read(key,out.data());key.state[20]=0x80;Read(key,out.data());
    require(out[20]==0x80,"second keyboard cannot block a fresh first-keyboard press");
    FakeFactory second{factoryTable,&key,&mouse};freecam::desktop::ObserveDirectInput(&second);
    require(SUCCEEDED(create(&second,Keyboard,&created,nullptr))&&second.creates==1,"new COM object sharing factory calls original once");
    key.type=DI8DEVTYPE_JOYSTICK;Flight(true);Read(key,out.data());
    require(out==key.state,"reused device address classified by current capabilities, not stale identity");
    Flight(false);joystick.stateResult=E_FAIL;out.fill(77);const auto sentinel=out;
    require(Read(joystick,out.data())==E_FAIL&&out==sentinel,"off-mode failed native state leaves buffer untouched");
    std::puts("Freecam desktop COM, buffer draining and release regressions passed");
}
