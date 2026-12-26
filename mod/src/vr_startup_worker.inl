// This worker never waits on the render thread or runs UI under the loader lock.
// One external checker can stay alive to repair the profile after a normal exit.
namespace vr_startup {
static volatile LONG pending=-1,active=0,reported=0;
static bool Direct(){return !GetEnvironmentVariableW(L"FC2VR_PREFLIGHT_OK",nullptr,0);}
static HANDLE Launch(LONG reason){
    wchar_t path[MAX_PATH]{};
    DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    auto leaf=n && n<MAX_PATH?wcsrchr(path,L'\\'):nullptr;
    if(!leaf||(_wcsicmp(leaf+1,L"FarCry2VR.exe")&&_wcsicmp(leaf+1,L"FarCry2.exe")))return 0;
    *leaf=0;
    std::wstring file=std::wstring(path)+L"\\FC2VRCheck.exe";
    std::wstring cmd=L"\""+file+L"\" "+std::to_wstring(GetCurrentProcessId())+L" "+std::to_wstring(reason);
    STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};
    if(CreateProcessW(file.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,path,&si,&pi)){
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
                WaitForSingleObject(helper,INFINITE);
                DWORD result=0;GetExitCodeProcess(helper,&result);CloseHandle(helper);
                if(result)InterlockedExchange(&reported,1);
                LOG("startup check: reason=%ld result=%lu",reason,result);
            }else{
                LOG("startup check: helper unavailable (%lu)",GetLastError());
                if(reason){
                    InterlockedExchange(&reported,1);
                    MessageBoxW(nullptr,L"VR could not start. Check DirectX 10 and your 32-bit OpenXR runtime. Repair FC2VRCheck.exe using the VR launcher.",L"Far Cry 2 VR",MB_ICONWARNING|MB_SETFOREGROUND);
                }
            }
        }
        InterlockedExchange(&active,0);
        if(InterlockedCompareExchange(&pending,-1,-1)<0||InterlockedCompareExchange(&active,1,0))return 0;
    }
}
static void Schedule(LONG reason){
    if(InterlockedCompareExchange(&reported,0,0))return;
    InterlockedExchange(&pending,reason);
    if(InterlockedCompareExchange(&active,1,0))return;
    HANDLE h=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
    if(h)CloseHandle(h);else InterlockedExchange(&active,0);
}
// Only from the EXE's RunGame call, outside loader lock. The checker signals
// before waiting for our exit so the two processes never wait on each other.
static bool AllowLaunch(){
    auto name=L"Local\\FC2VR.Startup.Stop."+std::to_wstring(GetCurrentProcessId());
    HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
    if(!stop || GetLastError()==ERROR_ALREADY_EXISTS){
        if(stop)CloseHandle(stop);
        Schedule(0);
        return true;
    }
    HANDLE helper=Launch(7);
    if(!helper){
        LOG("startup check: direct helper unavailable (%lu)",GetLastError());
        CloseHandle(stop);
        MessageBoxW(nullptr,L"Run the VR launcher to repair FC2VRCheck.exe before launching directly.",L"Far Cry 2 VR",MB_ICONWARNING|MB_SETFOREGROUND);
        return false;
    }
    HANDLE handles[]={stop,helper};
    DWORD wait=WaitForMultipleObjects(2,handles,FALSE,INFINITE),result=1;
    if(wait==WAIT_OBJECT_0+1)GetExitCodeProcess(helper,&result);
    CloseHandle(helper);
    CloseHandle(stop);
    if(wait==WAIT_OBJECT_0){
        LOG("startup check: direct FIX accepted, closing before RunGame");
        return false;
    }
    LOG("startup check: direct preflight result=%lu",result);
    if(result==2){Schedule(0);return true;} // First run needs the game to create its profile.
    return result==0;
}
}
