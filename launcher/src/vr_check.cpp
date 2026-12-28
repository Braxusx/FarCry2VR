// FC2VRCheck.exe <game pid> <reason> - the mod's messages for a start from Steam, GOG or the game folder, and for a headset that
// isn't there. It is a program of its own, so its windows never run inside the game.
//   reason 7: before the game's own code runs (the game waits). Nothing has been read yet, so a fix counts for this very start.
//   reason 5: the headset isn't there yet. The box closes itself when VR starts (event Local\FC2VR.Started.<pid>).
//   1, 2, 3, 4, 6: VR gave up. 0: the game was started in a way the mod can't prepare; repairs happen after it closes.
// Result: 0 go on, 1 don't start, 4 start without VR.
#include "vr_startup.h"
using namespace startup;
using vrsetup::Title;
namespace {
HANDLE game,started;
W bin;
bool closed(){return (started&&WaitForSingleObject(started,0)==WAIT_OBJECT_0)||WaitForSingleObject(game,0)==WAIT_OBJECT_0;}
bool usable(){auto r=vrsetup::CheckRuntime();return r.ok||!r.use.json.empty();}
void quit(){TerminateProcess(game,0);}

int before(){
    const Words words{L"Fix and start the game",L"Start without fixing",L"Quit"};
    if(!vrsetup::IniInt(bin,L"VR",L"SkipFileAdvice",0)){
        const auto files=vrsetup::CheckFiles(bin);
        if(!files.Ok()){
            bool skip=false;askbox::Extra x;if(files.needed.empty()){x.checkText=L"Don't show this again";x.checked=&skip;}
            int a=askbox::Ask(nullptr,nullptr,Title,L"Some of the VR mod's files are missing or damaged",
                files.Bullets()+L"\nHow to put this right:\n\n"+vrsetup::ReinstallSteps(),
                {{BtnQuit,L"Quit"},{BtnStart,files.needed.empty()?L"Start anyway":L"Start without VR"}},BtnQuit,BtnQuit,x);
            if(a==BtnQuit)return 1;
            if(!files.needed.empty())return 4;
            if(skip)WritePrivateProfileStringW(L"VR",L"SkipFileAdvice",L"1",(bin+L"\\fc2vr.ini").c_str());
        }
    }
    const auto answer=resolve(bin,nullptr,true,words,L"",nullptr);
    if(answer==Answer::Cancel)return 1;
    if(!vrsetup::IniInt(bin,L"VR",L"Enable",1))return 4;
    bool flat=false;
    if(!runtimeReady(nullptr,words,usable,flat))return 1;
    if(flat)return 4;
    const auto r=vrsetup::CheckRuntime();
    if(!r.ok&&vrsetup::Elevated()){   // the OpenXR loader ignores XR_RUNTIME_JSON in a program run as administrator
        int a=askbox::Ask(nullptr,nullptr,Title,L"Please don't run the game as administrator",vrsetup::AdminSteps(false),
            {{BtnQuit,L"Quit"},{BtnStart,L"Start without VR"}},BtnQuit,BtnQuit);
        return a==BtnQuit?1:4;
    }
    return 0;
}
int waiting(){
    const auto r=vrsetup::CheckRuntime();
    const wchar_t* prog=vrsetup::RuntimeProgram(r.ok?r.active.json:r.use.json);
    askbox::Extra x;x.closeWhen=closed;x.info=true;x.quiet=true;
    int a=askbox::Ask(nullptr,nullptr,Title,L"Waiting for your headset",
        W(L"The game is running, but it can't find your headset yet.\n\nWhat to do:\n\n1.  Turn your headset on and put it on.\n\n2.  ")+
        (prog?W(L"In the headset, open ")+prog+L" and connect to this PC.":W(L"Connect it to this PC with Virtual Desktop, SteamVR or Meta Quest Link."))+
        L" Wait until you can see your PC in the headset.\n\nThat's all. The game goes into VR by itself within a few seconds, and this message closes. You don't have to start the game again.",
        {{BtnStart,L"Hide this message"},{BtnQuit,L"Quit the game"}},BtnStart,BtnStart,x);
    if(a==BtnQuit){quit();return 1;}
    return a==0?0:4;
}
int failed(int reason){
    const auto r=vrsetup::CheckRuntime();
    const wchar_t* prog=vrsetup::RuntimeProgram(r.ok?r.active.json:r.use.json);
    const W logs=L"\n\nIf this message comes back, open the Far Cry 2 VR launcher, go to the Help page and click \"Collect logs\". Send that file with your report.";
    W text;
    if(reason==6)text=L"This copy of Far Cry 2 is a version the VR mod doesn't know. It needs the current Steam, GOG or Ubisoft Connect version.\n\nWhat to do:\n\n"
        L"1.  Click \"Quit the game\".\n\n2.  Let your store repair the game:\n      \x2022  Steam: right-click Far Cry 2, Properties, Installed Files, Verify integrity of game files\n"
        L"      \x2022  GOG Galaxy: the settings button next to Play, Manage installation, Verify / Repair\n\n3.  Open the Far Cry 2 VR launcher and click the big orange button.";
    else if(reason==1||reason==2)text=L"The game couldn't start in DirectX 10, which VR needs.\n\nWhat to do:\n\n1.  Click \"Quit the game\".\n\n2.  Update your graphics card's driver (NVIDIA app, AMD Software or Intel Graphics) and restart the PC.\n\n"
        L"3.  If you added other programs to the game folder that change its graphics (ReShade, DXVK, ENB), remove them.\n\n4.  Start the game again.";
    else if(reason==4)text=L"The VR picture couldn't be set up. Often there isn't enough free graphics memory for it.\n\nWhat to do:\n\n1.  Click \"Quit the game\".\n\n2.  Lower the headset's resolution in the program that connects it"+(prog?W(L" (")+prog+L")":W())+
        L", or open the Far Cry 2 VR launcher, go to Startup settings and choose \"Performance\" under Render quality.\n\n3.  Start the game again.";
    else text=L"What to do:\n\n1.  Click \"Quit the game\".\n\n2.  Restart the program that connects your headset"+(prog?W(L" (")+prog+L")":W())+L" and connect the headset to this PC.\n\n"
        L"3.  When you can see your PC in the headset, start the game again.";
    askbox::Extra x;x.closeWhen=closed;x.quiet=true;
    if(askbox::Ask(nullptr,nullptr,Title,L"VR couldn't start",text+logs,{{BtnQuit,L"Quit the game"},{BtnStart,L"Play without VR"}},BtnQuit,BtnStart,x)==BtnQuit){quit();return 1;}
    return 4;
}
// The mod couldn't get in front of the game's own code here, so the game's settings file has to be right. The game rewrites it on
// exit: the repair comes after that.
int afterExit(){
    Settings first;first.inspect(bin,profilePath());
    if(first.plan.fixes.empty())return 0;
    int a=askbox::Ask(nullptr,nullptr,Title,L"Far Cry 2 needs a small change for VR",L"What was found:\n"+first.plan.fixes+
        L"\nWhat to do:\n\n1.  Click \"Fix\".\n\n2.  Close Far Cry 2. The settings are changed as soon as it is closed.\n\n3.  Wait for the message that says it's done. Then start the game again.",
        {{BtnFix,L"Fix"},{BtnStart,L"Play without VR"}},BtnFix,BtnStart);
    if(a!=BtnFix)return 4;
    WaitForSingleObject(game,INFINITE);
    Settings now;now.inspect(bin,profilePath());
    now.plan.layers.keep=false;
    W error;
    if(!now.apply(error)){notify(L"The settings couldn't be changed",error);return 1;}
    notify(L"Done",L"Far Cry 2 is ready for VR. You can start the game again now.");
    return 1;
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR args,int){
    wchar_t* end=nullptr;
    const DWORD pid=wcstoul(args,&end,10);
    if(!pid||*end!=L' ')return 0;
    game=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_TERMINATE,FALSE,pid);
    if(!game)return 0;
    wchar_t exe[MAX_PATH]{},self[MAX_PATH]{};DWORD n=MAX_PATH;
    if(!QueryFullProcessImageNameW(game,0,exe,&n)||!GetModuleFileNameW(nullptr,self,MAX_PATH))return 0;
    auto leaf=wcsrchr(exe,L'\\'),here=wcsrchr(self,L'\\');
    if(!leaf||!here||(_wcsicmp(leaf+1,L"FarCry2VR.exe")&&_wcsicmp(leaf+1,L"FarCry2.exe")))return 0;
    *leaf=*here=0;if(_wcsicmp(exe,self))return 0;
    bin=self;
    started=OpenEventW(SYNCHRONIZE,FALSE,(L"Local\\FC2VR.Started."+std::to_wstring(pid)).c_str());
    typedef HRESULT(WINAPI*DpiFn)(HANDLE);
    if(auto dpi=(DpiFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"),"SetProcessDpiAwarenessContext"))dpi((HANDLE)-4);
    const int reason=_wtoi(end+1);
    return reason==7?before():reason==5?waiting():reason==0?afterExit():failed(reason);
}
