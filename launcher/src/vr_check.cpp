#include "vr_startup.h"
using namespace startup;
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR args,int){
    wchar_t* end=nullptr;
    const DWORD pid=wcstoul(args,&end,10);
    if(!pid||*end!=L' ')return 0;
    HANDLE game=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!game)return 0;
    wchar_t exe[MAX_PATH]{},self[MAX_PATH]{};DWORD n=MAX_PATH;
    if(!QueryFullProcessImageNameW(game,0,exe,&n)||!GetModuleFileNameW(nullptr,self,MAX_PATH))return 0;
    auto leaf=wcsrchr(exe,L'\\'),here=wcsrchr(self,L'\\');
    if(!leaf||!here||(_wcsicmp(leaf+1,L"FarCry2VR.exe")&&_wcsicmp(leaf+1,L"FarCry2.exe")))return 0;
    *leaf=*here=0;if(_wcsicmp(exe,self))return 0;
    const W bin=self;
    const int reason=_wtoi(end+1);
    Settings initial;initial.inspect(bin);
    auto& p=initial.plan;
    const bool intercept=reason==7;
    if(intercept && initial.firstRun && p.clean())return 2;
    if(initial.firstRun&&!intercept)p.fix(L"Prepare the new game profile for DirectX 10 with MSAA and VSync off after exit.");
    S image;
    if(read(bin+L"\\"+W(leaf+1),image)&&image.size()>=0x100){
        DWORD off=0;memcpy(&off,image.data()+0x3c,4);
        if(off<=image.size()-24 && !(image[off+22]&IMAGE_FILE_LARGE_ADDRESS_AWARE))
            p.warn(L"Only 2 GB of address space is enabled. Use the prepared VR executable or the 4 GB option in the launcher.");
    }
    if(xrprobe::DllBits(bin+L"\\openxr_loader.dll")!=xrprobe::Bits32)
        p.warn(L"OpenXR loader missing or incompatible. Use the VR launcher to repair the installation.");
    runtime({},p);
    switch(reason){
        case 1:p.warn(L"The game selected the wrong renderer. Choose DirectX 10 in the store launch options and remove any DirectX 9 override.");break;
        case 2:p.warn(L"DirectX 10 device unavailable. Check your display driver and choose the same GPU for the game and headset.");break;
        case 3:p.warn(L"OpenXR could not start a VR session. Check runtime support for Direct3D 11, GPU selection and fc2vr.log.");break;
        case 4:p.warn(L"OpenXR could not create the eye textures. Reduce headset resolution and check graphics memory.");break;
        case 5:p.warn(L"Waiting for OpenXR. Connect the headset and start its VR software. The game will keep retrying every five seconds.");break;
        case 6:p.warn(L"Unrecognized Dunia engine. Verify the game files and use a supported Far Cry 2 build.");break;
    }
    if(p.clean())return 0;
    if(!prompt(p,true,nullptr,intercept))return intercept && p.fixes.empty() && p.layers.manual.empty()?0:1;
    if(intercept){
        const W name=L"Local\\FC2VR.Startup.Stop."+std::to_wstring(pid);
        HANDLE stop=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str());
        bool sent=stop && SetEvent(stop);
        if(stop)CloseHandle(stop);
        if(!sent){notify(L"Unable to coordinate shutdown. Use the VR launcher to repair your settings.",true);return 1;}
    }
    if(WaitForSingleObject(game,INFINITE)!=WAIT_OBJECT_0)return 1;
    CloseHandle(game);
    Settings latest;latest.inspect(bin);
    // The game rewrites both settings and unrelated preferences on exit.
    // Only touch files for which the player accepted a fix.
    if(latest.firstRun&&!p.layers.pending()){notify(L"Far Cry 2 did not save GamerProfile.xml. Save the video settings once and try again.",true);return 1;}
    if(!initial.firstRun&&!initial.xml.changed())latest.xml={};
    latest.plan.layers=p.layers;
    if(!initial.ini.changed()){
        if(p.layers.pending())latest.ini.after=latest.ini.before;
        else latest.ini={};
    }
    W error;
    if(!latest.apply(error)){notify(error,true);return 1;}
    Settings check;check.inspect(bin);
    if(!check.plan.clean())notify(L"Please recheck the following settings before launch.\n"+check.plan.fixes+check.plan.help,true);
    else notify(L"VR settings verified for the next launch."+ (p.help.empty()?W():L"\nAlso check the items that require manual attention.\n"+p.help));
    return 1;
}
