#pragma once
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <tlhelp32.h>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#include <map>
#include "common/xr_runtime_probe.h"
#include "common/vr_setup.h"
#include "common/askbox.h"
#include "notebook_persistence.h"
#include "xr_layer_prompt.h"

namespace startup {
using W=std::wstring;
using S=std::string;
inline W profilePath(){return vrsetup::ProfilePath();}
inline bool running(){
    HANDLE h=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(h==INVALID_HANDLE_VALUE)return true;
    PROCESSENTRY32W p{}; p.dwSize=sizeof p;
    bool busy=false;
    for(BOOL b=Process32FirstW(h,&p);b;b=Process32NextW(h,&p))
        if(!_wcsicmp(p.szExeFile,L"FarCry2.exe")||!_wcsicmp(p.szExeFile,L"FarCry2VR.exe")){busy=true;break;}
    CloseHandle(h);return busy;
}
inline bool read(const W& file,S& bytes){
    HANDLE h=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER length{};DWORD got=0;
    bool ok=GetFileSizeEx(h,&length)&&length.QuadPart>=0&&length.QuadPart<=8*1024*1024;
    if(ok){bytes.resize(size_t(length.QuadPart));ok=ReadFile(h,bytes.data(),DWORD(bytes.size()),&got,nullptr)&&got==bytes.size();}
    CloseHandle(h);return ok;
}
// Validate the entire file before changing byte ranges. Never serialize the rest of the document.
inline bool validXml(const S& x){
    auto stream=SHCreateMemStream(reinterpret_cast<const BYTE*>(x.data()),UINT(x.size()));
    if(!stream)return false;
    IXmlReader* reader=nullptr;
    HRESULT hr=CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(&reader),nullptr);
    bool root=false;int tags=0;
    if(SUCCEEDED(hr)){
        hr=reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit);
        if(SUCCEEDED(hr))hr=reader->SetInput(stream);
        XmlNodeType type;
        while(hr==S_OK && (hr=reader->Read(&type))==S_OK){
            if(type!=XmlNodeType_Element)continue;
            const WCHAR* name=nullptr; UINT depth=0;
            if(FAILED(reader->GetQualifiedName(&name,nullptr))||FAILED(reader->GetDepth(&depth))){hr=E_FAIL;break;}
            if(depth==0)root=!wcscmp(name,L"GamerProfile");
            if(!wcscmp(name,L"RenderProfile"))tags+=depth==1?1:2;
        }
        reader->Release();
    }
    stream->Release();return hr==S_FALSE && root && tags==1;
}
struct Plan {
    xrlayers::Review layers;
    W fixes,help;
    void fix(const W& s){fixes+=L"\u2022  "+s+L"\n";}
    void warn(const W& s){help+=L"\u2022  "+s+L"\n";}
    bool clean()const{return fixes.empty()&&help.empty();}
};
struct File { W path; S before,after; bool changed()const{return !path.empty() && before!=after;} };
inline bool patchProfile(const S& raw,S& result,Plan& plan){
    if(!validXml(raw))return false;
    const bool wide=raw.compare(0,2,"\xff\xfe")==0;
    S x=raw;
    if(wide){
        if(raw.size()%2)return false;
        W w((raw.size()-2)/2,0);memcpy(w.data(),raw.data()+2,raw.size()-2);
        x=xrprobe::N(w);
    }
    const char* spaces=" \t\n\r";
    size_t i=0;
    for(;;){
        i=x.find('<',i);
        if(i==S::npos)return false;
        if(!x.compare(i,14,"<RenderProfile") && i+14<x.size() && strchr(" \t\r\n/>",x[i+14]))break;
        const char* end=!x.compare(i,4,"<!--")?"-->":!x.compare(i,9,"<![CDATA[")?"]]>":!x.compare(i,2,"<?")?"?>":">";
        i=x.find(end,i+1);if(i==S::npos)return false;i+=strlen(end);
    }
    i+=14;
    struct Span{size_t start,len;};
    std::map<S,Span> attrs;
    while(true){
        i=x.find_first_not_of(spaces,i);if(i==S::npos)return false;
        if(x[i]=='/'||x[i]=='>')break;
        const auto eq=x.find('=',i);if(eq==S::npos)return false;
        const auto key=x.substr(i,x.find_first_of(" \t\r\n=",i)-i);
        const auto q=x.find_first_not_of(spaces,eq+1);if(q==S::npos || (x[q]!='"'&&x[q]!='\''))return false;
        auto end=x.find(x[q],q+1);if(end==S::npos)return false;
        attrs[key]={q+1,end-q-1};i=end+1;
    }
    auto get=[&](const S& key){auto it=attrs.find(key);return it==attrs.end()?S():x.substr(it->second.start,it->second.len);};
    std::map<size_t,std::pair<size_t,S>,std::greater<size_t>> edits;
    S additions;
    auto set=[&](S key,S value){
        auto it=attrs.find(key);
        if(it==attrs.end())additions+=" "+key+"=\""+value+"\"";
        else edits[it->second.start]={it->second.len,value};
    };
    if(get("Platform")!="d3d10a"&&get("Platform")!="d3d10"){
        set("Platform","d3d10a");plan.fix(L"The game is set to DirectX 9. VR needs DirectX 10.");
        if(get("Quality")=="custom")set("Quality","customd3d10");
    }
    if(get("MultiSampleMode")!="0"){set("MultiSampleMode","0");plan.fix(L"The game's own anti-aliasing (MSAA) is on. VR needs it off.");}
    if(get("VSync")!="0"){set("VSync","0");plan.fix(L"V-Sync is on. It makes VR stutter.");}
    if(edits.empty()&&additions.empty()){result=raw;return true;}
    x.insert(i,additions);
    for(const auto& e:edits)x.replace(e.first,e.second.first,e.second.second);
    if(wide){
        auto w=xrprobe::W(x);x.assign("\xff\xfe",2);x.append(reinterpret_cast<const char*>(w.data()),w.size()*2);
    }
    if(!validXml(x))return false;
    result=std::move(x);return true;
}
inline bool profile(File& f,Plan& plan){
    f.after=f.before;
    Plan changes;
    if(!read(f.path,f.before)||!patchProfile(f.before,f.after,changes)){
        f.after=f.before;
        plan.warn(L"The game's settings file (GamerProfile.xml) can't be read.");
        return false;
    }
    plan.fixes+=changes.fixes;return true;
}
inline bool replace(const File& f,W& error){
    if(!f.changed())return true;
    S live;
    if(!read(f.path,live)||live!=f.before){error=L"The settings file was changed by another program in the meantime. Try again.\n"+f.path;return false;}
    static LONG sequence=0;
    const W suffix=std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(InterlockedIncrement(&sequence));
    W backup=f.path+L".fc2vr-backup";
    if(GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES)backup+=L"."+suffix;
    W tmp=f.path+L".vr-"+suffix+L".tmp";
    HANDLE out=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(out==INVALID_HANDLE_VALUE){error=L"Windows didn't allow the settings file to be changed. Right-click it, choose Properties and remove the tick at \"Read-only\" if there is one.\n"+f.path;return false;}
    DWORD n=0;
    bool ok=WriteFile(out,f.after.data(),DWORD(f.after.size()),&n,nullptr)&&n==f.after.size()&&FlushFileBuffers(out);
    CloseHandle(out);
    if(ok)ok=CopyFileW(f.path.c_str(),backup.c_str(),TRUE)&&read(backup,live)&&live==f.before
        && ReplaceFileW(f.path.c_str(),tmp.c_str(),nullptr,0,nullptr,nullptr);
    if(!ok){DeleteFileW(tmp.c_str());error=L"The settings file couldn't be saved. Right-click it, choose Properties and remove the tick at \"Read-only\" if there is one.\n"+f.path;return false;}
    if(!read(f.path,live)||live!=f.after){error=L"The settings file didn't stay changed. Another program may be changing it back.\n"+f.path;return false;}
    return true;
}
struct Settings{
    File xml,ini;
    W folder;
    bool missingIni=false;
    bool firstRun=false;
    Plan plan;
    // gameProfile: only for a start the mod can't add its own start options to (see common/vr_setup.h); empty leaves the file alone.
    void inspect(const W& bin,const W& gameProfile={}){
        folder=bin;
        plan.layers.inspect(plan,xrlayers::Choices(bin),xrlayers::scan(),xrlayers::bytes(xrlayers::session(bin)));
        xml.path=gameProfile;
        if(!xml.path.empty()&&GetFileAttributesW(xml.path.c_str())==INVALID_FILE_ATTRIBUTES){
            DWORD code=GetLastError();
            firstRun=code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND;
        }
        if(!firstRun&&!xml.path.empty())profile(xml,plan);
        ini.path=bin+L"\\fc2vr.ini";
        if(GetFileAttributesW(ini.path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND){missingIni=true;return;} // defaults enable VR
        if(!read(ini.path,ini.before)){plan.warn(L"The mod's settings file (fc2vr.ini) can't be read.");return;}
        ini.after=ini.before;
        fc2vr::notebook_settings::Edits edits;
        auto check=[&](const char* key,const char* expected,const wchar_t* message){
            wchar_t v[100]{};W expectedW=xrprobe::W(expected);
            GetPrivateProfileStringW(L"VR",xrprobe::W(key).c_str(),expectedW.c_str(),v,100,ini.path.c_str());
            if(auto comment=wcschr(v,L';'))*comment=0;
            wchar_t* end=nullptr;double number=wcstod(v,&end);
            while(end && end!=v && iswspace(*end))++end;
            if(end==v||*end||number!=expected[0]-'0'){edits.emplace_back(key,expected);plan.fix(message);}
        };
        check("Enable","1",L"VR is switched off in the mod's settings.");
        check("DesktopVsync","0",L"Desktop V-Sync is on in the mod's settings. It makes VR stutter.");
        if(!edits.empty()&&!notebook_persistence::PatchFile(ini.before,edits,ini.after)){
            ini.after=ini.before;plan.warn(L"The mod's settings file (fc2vr.ini) is damaged. Delete it, then click the big button in the launcher to get a new one.");
        }
    }
    // held: the only running copy is the one waiting for this check, before it has read anything.
    bool apply(W& error,bool held=false){
        if(!held&&running()){error=L"Close Far Cry 2 first.";return false;}
        notebook_persistence::WriterLock lock;DWORD code=0;
        if(!lock.Acquire(code)){error=L"The settings are in use by another program. Try again.";return false;}
        auto& r=plan.layers;
        if(!r.pending())return replace(xml,error)&&replace(ini,error);
        if(r.keep||r.reset){xml={};ini.after=ini.before;}
        auto session=xrlayers::session(folder);
        if(!r.previous.empty()&&xrlayers::bytes(session)!=r.previous){
            error=L"The game was started again in the meantime. Try again.";return false;
        }
        xrlayers::Choices prefs(folder);
        r.update(prefs);
        S patched;
        if(!notebook_persistence::PatchFile(ini.after,{{"XR.DisabledLayers",xrlayers::join(prefs.off)},
                {"XR.KeptLayers",xrlayers::join(prefs.kept)}},patched)){
            error=L"The add-on choice couldn't be written to fc2vr.ini.";return false;
        }
        ini.after.swap(patched);
        if(!replace(xml,error))return false;
        if(missingIni){
            HANDLE h=CreateFileW(ini.path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);
            if(h==INVALID_HANDLE_VALUE){error=L"fc2vr.ini couldn't be created.";return false;}
            DWORD n=0;
            bool ok=WriteFile(h,ini.after.data(),DWORD(ini.after.size()),&n,nullptr)&&n==ini.after.size();
            CloseHandle(h);
            if(!ok){error=L"fc2vr.ini couldn't be saved.";return false;}
        }else if(!replace(ini,error))return false;
        xrlayers::Choices verify(folder);
        if(prefs.off!=verify.off||prefs.kept!=verify.kept){error=L"The add-on choice didn't stay saved.";return false;}
        if(!r.previous.empty()){
            HANDLE h=CreateFileW(session.c_str(),GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,0,nullptr);
            if(h==INVALID_HANDLE_VALUE){error=L"The settings were saved, but the note about the last crash couldn't be cleared.";return false;}
            CloseHandle(h);
        }
        return true;
    }
};

// ---------------------------------------------------------------- messages
enum { BtnFix=101, BtnStart=102, BtnQuit=103 };
enum class Answer { Fixed, Anyway, Cancel };
struct Words { const wchar_t *fix,*start,*cancel; };   // the button names differ a little between the launcher and a direct start
// Everything that can be put right, in one question. A fix is made on the spot and the game goes on in the same start.
// extra: bullets the caller fixes itself after "Fixed" (files, the saved runtime).
inline Answer resolve(const W& bin,HWND owner,bool held,const Words& words,const W& extra,const std::function<void(const char*)>& log){
    W failed;
    for(;;){
        Settings s;s.inspect(bin);auto& p=s.plan;
        if(p.clean()&&extra.empty())return Answer::Fixed;
        const bool fix=!p.fixes.empty()||!extra.empty(),noVr=p.fixes.find(L"VR is switched off")!=W::npos;
        W t=L"What was found:\n"+extra+p.fixes+p.help;
        if(!failed.empty())t+=L"\nThe fix didn't work:\n"+failed+L"\n";
        else if(fix)t+=W(L"\nWhat to do:\n\n1.  Click \"")+words.fix+L"\". Everything above is put right for you. Your other settings and save games are kept.\n\n"
            L"2.  The game then starts by itself. You don't have to press Play again.\n\n3.  Put your headset on.";
        else t+=W(L"\nYou can still click \"")+words.start+L"\". If VR doesn't start, open the Far Cry 2 VR launcher and click the big orange button.";
        int a;
        if(!p.layers.suspects.empty()){
            W d=L"Last time, the game closed while VR was starting. One of these add-ons from other programs may be the cause.\n\nWhat to do:\n\n"
                L"1.  Leave the ticks as they are and click \""+W(words.fix)+L"\". The ticked add-ons are switched off for Far Cry 2 only. Nothing is uninstalled and other games keep them.\n\n"
                L"2.  The game then starts by itself. You don't have to press Play again.\n\n"
                L"If you are sure an add-on is fine, remove its tick, or click \"Keep them on\".";
            if(!extra.empty())d+=L"\n\nThis is fixed too:\n"+extra;
            if(!p.help.empty())d+=L"\n\nAlso found:\n"+p.help;
            if(!failed.empty())d=L"The fix didn't work:\n"+failed+L"\n\n"+d;
            for(size_t i=0;(i=d.find(L'\n',i))!=W::npos;i+=2)d.insert(i,1,L'\r');
            a=xrlayers::Dialog{p.layers,d,words.fix,words.cancel}.show(owner)?BtnFix:BtnQuit;
        }else{
            std::vector<askbox::Button> b;
            if(fix)b.push_back({BtnFix,failed.empty()?words.fix:L"Try again"});
            b.push_back({BtnStart,noVr&&fix?L"Play without VR":words.start});b.push_back({BtnQuit,words.cancel});
            a=askbox::Ask(owner,nullptr,vrsetup::Title,fix?L"A few things need fixing before you play":L"Something needs your attention",t,b,fix?BtnFix:BtnStart,BtnQuit);
        }
        if(log)log(a==BtnFix?"player chose Fix":a==BtnStart?"player chose to start without fixing":"player cancelled");
        if(a==BtnQuit)return Answer::Cancel;
        if(a==BtnStart)return Answer::Anyway;
        failed.clear();
        if(!s.apply(failed,held)){if(failed.empty())failed=L"Unknown error.";continue;}
        Settings check;check.inspect(bin);
        if(check.plan.fixes.empty())return Answer::Fixed;
    }
}
// No program that connects a headset. Returns false when the player gives up; start: play anyway.
inline bool runtimeReady(HWND owner,const Words& words,const std::function<bool()>& usable,bool& start){
    while(!usable()){
        int a=askbox::Ask(owner,nullptr,vrsetup::Title,L"This PC isn't ready for VR yet",
            L"The game couldn't find the program that connects your headset to this PC. (It looks for an \"OpenXR runtime\" for 32-bit games.)\n\nWhat to do:\n\n"+vrsetup::RuntimeSteps(),
            {{BtnFix,L"Check again"},{BtnStart,L"Start without VR"},{BtnQuit,words.cancel}},BtnFix,BtnQuit);
        if(a==BtnQuit)return false;
        if(a==BtnStart){start=true;return true;}
    }
    return true;
}
inline void notify(const W& headline,const W& text,HWND owner=nullptr){
    askbox::Ask(owner,nullptr,vrsetup::Title,headline,text,{{BtnFix,L"OK"}},BtnFix,BtnFix);
}
// The player can still go on, but shouldn't: Cancel is the default.
inline bool askAgain(HWND owner,const W& headline,const W& text){
    return askbox::Ask(owner,nullptr,vrsetup::Title,headline,text,{{BtnQuit,L"Cancel"},{BtnStart,L"Play anyway"}},BtnQuit,BtnQuit)==BtnStart;
}
}
