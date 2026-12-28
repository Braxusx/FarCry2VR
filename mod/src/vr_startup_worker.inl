// The start-up check inside the game (messages: launcher/src/vr_check.cpp, a program of its own). StartGame below runs instead of
// Dunia's RunGame, outside the loader lock and before the game has read any of its files, so whatever is put right here counts for
// the same start. The worker never waits on the render thread.
namespace vr_startup {
static volatile LONG pending=-1,active=0,reported=0,isUp=0;
static HANDLE startedEvent;
static bool flat;   // the player chose to go on without VR
static bool Direct(){return !GetEnvironmentVariableW(L"FC2VR_PREFLIGHT_OK",nullptr,0);}
static bool Folder(std::wstring& bin,std::wstring* leafName=nullptr){
    wchar_t path[MAX_PATH]{};
    DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    auto leaf=n && n<MAX_PATH?wcsrchr(path,L'\\'):nullptr;
    if(!leaf||(_wcsicmp(leaf+1,L"FarCry2VR.exe")&&_wcsicmp(leaf+1,L"FarCry2.exe")))return false;
    if(leafName)*leafName=leaf+1;
    *leaf=0;bin=path;return true;
}
static HANDLE Launch(LONG reason){
    std::wstring bin;
    if(!Folder(bin))return nullptr;
    std::wstring file=bin+L"\\FC2VRCheck.exe";
    std::wstring cmd=L"\""+file+L"\" "+std::to_wstring(GetCurrentProcessId())+L" "+std::to_wstring(reason);
    STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};
    if(CreateProcessW(file.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,bin.c_str(),&si,&pi)){
        CloseHandle(pi.hThread);
        return pi.hProcess;
    }
    return nullptr;
}
static DWORD WINAPI Worker(void*){
    for(;;){
        const LONG reason=InterlockedExchange(&pending,-1);
        if(reason>=0&&!InterlockedCompareExchange(&reported,0,0)){
            HANDLE helper=Launch(reason);
            if(helper){
                if(reason!=5)InterlockedExchange(&reported,1);
                WaitForSingleObject(helper,INFINITE);
                DWORD result=0;GetExitCodeProcess(helper,&result);CloseHandle(helper);
                LOG("startup check: reason=%ld result=%lu%s",reason,result,result==4?" (message closed by the player)":reason==5&&!result?" (message closed itself)":"");
                // VR gave up while the player was told to wait: close that box first, then say so.
                if(reason==5&&!isUp&&startedEvent)ResetEvent(startedEvent);
            }else{
                LOG("startup check: helper unavailable (%lu)",GetLastError());
                if(reason!=0&&reason!=5){
                    InterlockedExchange(&reported,1);
                    MessageBoxW(nullptr,L"VR couldn't start.\n\nWhat to do:\n\n1.  Close the game.\n\n2.  Open the Far Cry 2 VR launcher and click the big orange button. It repairs the VR mod and starts the game.",L"Far Cry 2 VR",MB_ICONWARNING|MB_SETFOREGROUND);
                }
            }
        }
        InterlockedExchange(&active,0);
        if(InterlockedCompareExchange(&pending,-1,-1)<0||InterlockedCompareExchange(&active,1,0))return 0;
    }
}
static void Schedule(LONG reason){
    if(flat||InterlockedCompareExchange(&reported,0,0))return;
    if(!startedEvent)startedEvent=CreateEventW(nullptr,TRUE,FALSE,(L"Local\\FC2VR.Started."+std::to_wstring(GetCurrentProcessId())).c_str());
    InterlockedExchange(&pending,reason);
    if(InterlockedCompareExchange(&active,1,0)){if(reason!=5)SetEvent(startedEvent);return;}
    HANDLE h=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
    if(h)CloseHandle(h);else InterlockedExchange(&active,0);
}
// The headset shows the game: a "Waiting for your headset" box closes itself.
static void Started(){
    if(InterlockedExchange(&isUp,1))return;
    LOG("startup check: VR is running");
    if(startedEvent)SetEvent(startedEvent);
}
// Called while VR isn't up yet; the player hears about it once, after a few seconds.
static void Waiting(DWORD after){
    static DWORD first=0;
    const DWORD now=GetTickCount();
    if(!first)first=now?now:1;
    if(isUp||now-first<after)return;
    static bool told=false;
    if(!told){told=true;LOG("startup check: no headset for %lu ms, telling the player",now-first);Schedule(5);}
}
// Starts the same command line again in a fresh process. checked: it was already checked here, so that one doesn't ask again.
static bool Again(const std::wstring& exe,const char* why,bool checked){
    const wchar_t* line=GetCommandLineW();
    bool quoted=false;
    while(*line&&(quoted||(*line!=L' '&&*line!=L'\t'))){if(*line==L'"')quoted=!quoted;++line;}
    std::wstring cmd=L"\""+exe+L"\""+line;
    LOG("startup check: %s",why);
    if(checked)SetEnvironmentVariableW(L"FC2VR_PREFLIGHT_OK",L"1");
    SetEnvironmentVariableW(L"FC2VR_CONTINUES",L"1");
    STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};
    const bool ok=CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_SUSPENDED,nullptr,nullptr,&si,&pi)!=0;
    if(!ok){
        LOG("startup check: couldn't start it (%lu), going on in this one",GetLastError());
        SetEnvironmentVariableW(L"FC2VR_PREFLIGHT_OK",nullptr);SetEnvironmentVariableW(L"FC2VR_CONTINUES",nullptr);
        return false;
    }
    // Hand the log over before the other process opens it.
    EnterCriticalSection(&g_logCs);
    if(g_log){fclose(g_log);g_log=nullptr;}
    LeaveCriticalSection(&g_logCs);
    AllowSetForegroundWindow(pi.dwProcessId);
    ResumeThread(pi.hThread);CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    return true;
}
// Steam and GOG start FarCry2.exe, which gets only 2 GB of address space. The installer's FarCry2VR.exe is the same program with
// 4 GB: go on in that one. Not for Ubisoft Connect (it watches its own program) and not when the copy isn't of this very file.
static bool SwitchTo4GB(){
    std::wstring bin,leaf;
    if(!Folder(bin,&leaf)||_wcsicmp(leaf.c_str(),L"FarCry2.exe")||!vrsetup::IniInt(bin,L"VR",L"UseVrExe",1))return false;
    const std::wstring own=bin+L"\\FarCry2.exe",vr=bin+L"\\FarCry2VR.exe";
    if(vrsetup::LargeAddress(own)||!vrsetup::LargeAddress(vr))return false;
    const auto record=xrlayers::bytes(bin+L"\\fc2vr_install.txt");
    if(record.find("ubisoft-startup=1")!=std::string::npos||record.find("launch-exe=original")!=std::string::npos)return false;
    auto a=xrlayers::bytes(own),b=xrlayers::bytes(vr);
    if(a.size()<0x200||a.size()!=b.size())return false;
    size_t differ=0;
    for(size_t i=0;i<a.size();++i)differ+=a[i]!=b[i];   // the flag and the checksum
    if(differ>8){LOG("startup check: FarCry2VR.exe isn't a copy of this FarCry2.exe (%u bytes differ)",unsigned(differ));return false;}
    return Again(vr,"FarCry2.exe has only 2 GB, going on in FarCry2VR.exe",false);   // FarCry2VR.exe runs the check
}
// Before RunGame. False: this process ends here.
static bool AllowLaunch(){
    if(g_cfg.enable&&SwitchTo4GB())return false;
    HANDLE helper=Launch(7);
    if(!helper){
        LOG("startup check: helper unavailable (%lu)",GetLastError());
        return MessageBoxW(nullptr,L"Some of the VR mod's files are missing (FC2VRCheck.exe).\n\nHow to put this right:\n\n1.  Click \"Cancel\".\n\n"
            L"2.  Open the Far Cry 2 VR launcher (the program you installed the mod with).\n\n3.  Click the big orange button. It puts the files back and starts the game. Your settings are kept.\n\n"
            L"Click \"OK\" to start the game anyway.",L"Far Cry 2 VR",MB_OKCANCEL|MB_DEFBUTTON2|MB_ICONWARNING|MB_SETFOREGROUND|MB_TOPMOST)==IDOK;
    }
    WaitForSingleObject(helper,INFINITE);
    DWORD result=0;GetExitCodeProcess(helper,&result);
    CloseHandle(helper);
    LOG("startup check: before the game: %s",result==1?"the player quit":result==4?"starting without VR":"ready");
    if(result==1)return false;
    if(result==4){flat=true;return true;}
    std::wstring bin,leaf;
    if(!g_cfg.enable&&Folder(bin,&leaf)&&vrsetup::IniInt(bin,L"VR",L"Enable",1)){   // the mod loaded with VR off: begin again with it on
        const std::wstring vr=bin+L"\\FarCry2VR.exe";
        if(Again(vrsetup::LargeAddress(vr)&&xrlayers::bytes(bin+L"\\fc2vr_install.txt").find("ubisoft-startup=1")==std::string::npos?vr:bin+L"\\"+leaf,"VR was switched on",true))return false;
    }
    return true;
}
// The 32-bit OpenXR runtime for this process, when Windows has none or only a 64-bit one set.
static void PickRuntime(){
    const auto r=vrsetup::CheckRuntime();
    LOG("startup check: OpenXR runtime %s (%s)",r.active.json.empty()?"(none set)":xrprobe::N(r.active.json).c_str(),xrprobe::BitsText(r.active.bits));
    if(r.ok||r.use.json.empty())return;
    SetEnvironmentVariableW(L"XR_RUNTIME_JSON",r.use.json.c_str());
    LOG("startup check: using %s for this game instead%s",xrprobe::N(r.use.json).c_str(),vrsetup::Elevated()?" (run as administrator: the OpenXR loader will ignore it)":"");
}
// The game's own video settings for VR, as start options: they win over GamerProfile.xml and work without one (first start, where the
// game would pick DirectX 9). A renderer chosen in Steam (-3dplatform) is dropped, it would win over them.
static const char* Options(const char* args){
    static std::string line;
    line=args?args:"";
    if(line.find("-dedicated")!=std::string::npos||line.find("-editorpc")!=std::string::npos)return args;
    for(size_t at;(at=line.find("-3dplatform"))!=std::string::npos;){
        size_t end=line.find_first_not_of(' ',line.find_first_of(' ',at));
        end=end==std::string::npos||line[end]=='-'?end:line.find_first_of(' ',end);
        LOG("startup check: start option \"%s\" left out",line.substr(at,end==std::string::npos?end:end-at).c_str());
        line.erase(at,end==std::string::npos?end:end-at);
    }
    std::string file=xrlayers::bytes(vrsetup::ProfilePath());
    const auto row=file.find("<RenderProfile ");
    file=row==std::string::npos?std::string():file.substr(row,file.find('>',row)-row);
    auto value=[&](const char* key){const std::string k=std::string(" ")+key+"=\"";auto at=file.find(k);if(at==std::string::npos)return std::string("?");at+=k.size();return file.substr(at,file.find('"',at)-at);};
    LOG("startup check: GamerProfile.xml %s: Platform=%s MultiSampleMode=%s VSync=%s Quality=%s Fullscreen=%s",file.empty()?"not there yet or unreadable":"has",
        value("Platform").c_str(),value("MultiSampleMode").c_str(),value("VSync").c_str(),value("Quality").c_str(),value("Fullscreen").c_str());
    line+=" -RenderProfile_Platform d3d10a -RenderProfile_MultiSampleMode 0 -RenderProfile_VSync 0";
    if(value("Quality")=="custom")line+=" -RenderProfile_Quality customd3d10";   // "custom" holds the DirectX 9 choices
    LOG("startup check: the game starts with%s%s",line.empty()||line[0]!=' '?" ":"",line.c_str());
    return line.c_str();
}
}
