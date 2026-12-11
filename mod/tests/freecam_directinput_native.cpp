#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "freecam_desktop_input.h"
#include "freecam.h"

static unsigned mouseCreates=0, keyboardGuards=0, mouseGuards=0;
void LogWrite(const char* format,...) {
    if(std::strstr(format,"VR mouse: device"))++mouseCreates;
    char value[1024];va_list args;va_start(args,format);
    std::vsnprintf(value,sizeof value,format,args);va_end(args);
    if(std::strstr(value,"freecam desktop: keyboard state/buffer guard ready"))++keyboardGuards;
    if(std::strstr(value,"freecam desktop: mouse state/buffer guard ready"))++mouseGuards;
    std::printf("  LOG %s\n",value);
}
#define LOG(...) LogWrite(__VA_ARGS__)
#include "motion_mouse.h"

using CreateFactory=HRESULT (WINAPI*)(HINSTANCE,DWORD,REFIID,LPVOID*,LPUNKNOWN);
using Query=HRESULT (WINAPI*)(void*,REFIID,void**);
using Release=ULONG (WINAPI*)(void*);
using CreateDevice=HRESULT (WINAPI*)(void*,REFGUID,void**,IUnknown*);
static bool Gate() { return false; }
static void** Table(void* value) {return value?*static_cast<void***>(value):nullptr;}
static void Describe(const char* label,void* object,bool factory=true) {
    auto** table=Table(object);
    std::printf("%s object=%p vtable=%p QI=%p Release=%p CreateDevice=%p ready=%d\n",label,object,table,
        table?table[0]:nullptr,table?table[2]:nullptr,table&&factory?table[3]:nullptr,freecam::desktop::Ready());
}
static void Drop(void* value) {if(value)reinterpret_cast<Release>(Table(value)[2])(value);}
static void* Alias(void* source,REFIID iid,const char* label,std::vector<void*>& refs) {
    void* result=nullptr;
    auto hr=reinterpret_cast<Query>(Table(source)[0])(source,iid,&result);
    std::printf("QueryInterface %s hr=%08lx\n",label,static_cast<unsigned long>(hr));
    Describe(label,result,!IsEqualGUID(iid,IID_IUnknown));
    if(SUCCEEDED(hr)&&result)refs.push_back(result);
    return SUCCEEDED(hr)?result:nullptr;
}
int main(int argc,char** argv) {
    // Each invocation is deliberately one fresh process: a prior device can
    // install a shared Windows vtable guard and conceal a later factory bypass.
    const std::string base=argc>1?argv[1]:"A",via=argc>2?argv[2]:"direct";
    const std::string mode=argc>3?argv[3]:"both";
    std::printf("Native DirectInput probe base=%s via=%s mode=%s\n",base.c_str(),via.c_str(),mode.c_str());
    wchar_t path[MAX_PATH]{};UINT n=GetSystemDirectoryW(path,MAX_PATH);
    if(!n || n+13>=MAX_PATH)return 2;
    std::wcscat(path,L"\\dinput8.dll");
    auto module=LoadLibraryW(path);
    auto create=module?reinterpret_cast<CreateFactory>(GetProcAddress(module,"DirectInput8Create")):nullptr;
    if(!create){std::printf("System DirectInput unavailable error=%lu\n",GetLastError());return 2;}
    std::printf("System library=%ls\n",path);
    const auto& iid=base=="W"?IID_IDirectInput8W:IID_IDirectInput8A;
    void* factory=nullptr;
    auto hr=create(GetModuleHandleW(nullptr),DIRECTINPUT_VERSION,iid,&factory,nullptr);
    std::printf("DirectInput8Create hr=%08lx\n",static_cast<unsigned long>(hr));Describe("native",factory);
    if(FAILED(hr)||!factory)return 2;
    auto** nativeTable=Table(factory);
    // "motion" remains the legacy reproducer. "both" tests the fixed shared
    // production hook; "desktop" disables only its tracked-look gate.
    if(mode=="motion")motion_mouse::Attach(iid,factory,&Gate);
    if(mode=="both" || mode=="desktop")freecam::desktop::ObserveDirectInput(factory,mode=="both"?&Gate:nullptr);
    Describe("wrapped",factory);
    if((mode=="both" || mode=="desktop") && Table(factory)!=nativeTable) {
        std::puts("FAIL: production hook replaced native factory vptr");return 1;
    }
    std::vector<void*> refs;
    void* selected=factory;
    if(via=="A")selected=Alias(factory,IID_IDirectInput8A,"8A",refs);
    else if(via=="W")selected=Alias(factory,IID_IDirectInput8W,"8W",refs);
    else if(via=="7A")selected=Alias(factory,IID_IDirectInput7A,"7A",refs);
    else if(via=="unknownA" || via=="unknownW") {
        selected=Alias(factory,IID_IUnknown,"IUnknown",refs);
        if(selected)selected=Alias(selected,via=="unknownW"?IID_IDirectInput8W:IID_IDirectInput8A,
            via=="unknownW"?"IUnknown -> 8W":"IUnknown -> 8A",refs);
    }
    else if(via!="direct") {std::puts("Invalid path");return 2;}
    void* keyboard=nullptr;void* mouse=nullptr;HRESULT keyHr=E_NOINTERFACE,mouseHr=E_NOINTERFACE;
    if(selected) {
        Describe("selected",selected);
        auto createDevice=reinterpret_cast<CreateDevice>(Table(selected)[3]);
        keyHr=createDevice(selected,GUID_SysKeyboard,&keyboard,nullptr);
        std::printf("CreateDevice keyboard hr=%08lx\n",static_cast<unsigned long>(keyHr));Describe("keyboard",keyboard,false);
        mouseHr=createDevice(selected,GUID_SysMouse,&mouse,nullptr);
        std::printf("CreateDevice mouse hr=%08lx\n",static_cast<unsigned long>(mouseHr));Describe("mouse",mouse,false);
    }
    using SetFormat=HRESULT(WINAPI*)(void*,LPCDIDATAFORMAT);
    if(keyboard) reinterpret_cast<SetFormat>(Table(keyboard)[11])(keyboard,&c_dfDIKeyboard);
    if(mouse) reinterpret_cast<SetFormat>(Table(mouse)[11])(mouse,&c_dfDIMouse2);
    const bool ready=freecam::desktop::Ready();
    std::printf("RESULT selected=%d keyboard=%08lx mouse=%08lx mouseWrapperCreates=%u keyboardGuards=%u mouseGuards=%u desktopReady=%d\n",
        selected!=nullptr,static_cast<unsigned long>(keyHr),static_cast<unsigned long>(mouseHr),mouseCreates,
        keyboardGuards,mouseGuards,ready);
    std::fflush(stdout);
    // No acquisition, format changes, buffered reads, input polling or game.
    Drop(mouse);Drop(keyboard);
    const bool staleReady=freecam::desktop::Ready();
    for(auto it=refs.rbegin();it!=refs.rend();++it)Drop(*it);
    Drop(factory);
    std::puts("Released all COM references");
    std::printf("Ready after device release=%d\n",staleReady);
    FreeLibrary(module);
    if(selected && (FAILED(keyHr)||FAILED(mouseHr)||!keyboard||!mouse))return 1;
    if(selected && via=="direct" && (mode=="both" || mode=="desktop") && !ready)return 1;
    if(staleReady)return 1;
    return 0;
}
