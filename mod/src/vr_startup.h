#pragma once
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <tlhelp32.h>
#include <algorithm>
#include <string>
#include <vector>
#include <map>
#include "common/xr_runtime_probe.h"
#include "notebook_persistence.h"
#include "xr_layer_prompt.h"

namespace startup {
using W=std::wstring;
using S=std::string;
inline W profilePath(){
    PWSTR docs=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_Documents,0,nullptr,&docs)))return {};
    W out=W(docs)+L"\\My Games\\Far Cry 2\\GamerProfile.xml";
    CoTaskMemFree(docs);return out;
}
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
    void fix(const W& s){fixes+=L"\u2022 "+s+L"\n";}
    void warn(const W& s){help+=L"\u2022 "+s+L"\n";}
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
        set("Platform","d3d10a");plan.fix(L"Select DirectX 10 for VR.");
        if(get("Quality")=="custom")set("Quality","customd3d10");
    }
    if(get("MultiSampleMode")!="0"){set("MultiSampleMode","0");plan.fix(L"Turn off in-game anti-aliasing (MSAA).");}
    if(get("VSync")!="0"){set("VSync","0");plan.fix(L"Turn off game VSync for headset pacing.");}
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
        plan.warn(L"Cannot read a valid GamerProfile.xml. Run Far Cry 2 once, save the video settings and exit, or restore a valid profile.");
        return false;
    }
    plan.fixes+=changes.fixes;return true;
}
inline bool replace(const File& f,W& error){
    if(!f.changed())return true;
    S live;
    if(!read(f.path,live)||live!=f.before){error=L"Settings changed. Check again before repairing.\n"+f.path;return false;}
    static LONG sequence=0;
    const W suffix=std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(InterlockedIncrement(&sequence));
    W backup=f.path+L".fc2vr-backup";
    if(GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES)backup+=L"."+suffix;
    W tmp=f.path+L".vr-"+suffix+L".tmp";
    HANDLE out=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(out==INVALID_HANDLE_VALUE){error=L"Cannot write settings. Check folder permissions.\n"+f.path;return false;}
    DWORD n=0;
    bool ok=WriteFile(out,f.after.data(),DWORD(f.after.size()),&n,nullptr)&&n==f.after.size()&&FlushFileBuffers(out);
    CloseHandle(out);
    if(ok)ok=CopyFileW(f.path.c_str(),backup.c_str(),TRUE)&&read(backup,live)&&live==f.before
        && ReplaceFileW(f.path.c_str(),tmp.c_str(),nullptr,0,nullptr,nullptr);
    if(!ok){DeleteFileW(tmp.c_str());error=L"Backup or repair failed. Check write access.\n"+f.path;return false;}
    if(!read(f.path,live)||live!=f.after){error=L"Could not verify the repaired file.\n"+f.path;return false;}
    return true;
}
struct Settings{
    File xml,ini;
    W folder;
    bool missingIni=false;
    bool firstRun=false;
    Plan plan;
    void inspect(const W& bin,const W& gameProfile=profilePath()){
        folder=bin;
        plan.layers.inspect(plan,xrlayers::Choices(bin),xrlayers::scan(),xrlayers::bytes(xrlayers::session(bin)));
        xml.path=gameProfile;
        if(!xml.path.empty()&&GetFileAttributesW(xml.path.c_str())==INVALID_FILE_ATTRIBUTES){
            DWORD code=GetLastError();
            firstRun=code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND;
        }
        if(!firstRun)profile(xml,plan);
        ini.path=bin+L"\\fc2vr.ini";
        if(GetFileAttributesW(ini.path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND){missingIni=true;return;} // defaults enable VR
        if(!read(ini.path,ini.before)){plan.warn(L"Cannot read fc2vr.ini. Check permissions.");return;}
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
        check("Enable","1",L"Enable VR rendering in fc2vr.ini.");
        check("DesktopVsync","0",L"Turn off desktop VSync in fc2vr.ini.");
        if(!edits.empty()&&!notebook_persistence::PatchFile(ini.before,edits,ini.after)){
            ini.after=ini.before;plan.warn(L"Repair the [VR] section in fc2vr.ini manually.");
        }
    }
    bool apply(W& error){
        if(running()){error=L"Close Far Cry 2 before changing its settings.";return false;}
        notebook_persistence::WriterLock lock;DWORD code=0;
        if(!lock.Acquire(code)){error=L"Settings are busy. Try again.";return false;}
        auto& r=plan.layers;
        if(!r.pending())return replace(xml,error)&&replace(ini,error);
        if(r.keep||r.reset){xml={};ini.after=ini.before;}
        auto session=xrlayers::session(folder);
        if(!r.previous.empty()&&xrlayers::bytes(session)!=r.previous){
            error=L"The last session changed. Check again.";return false;
        }
        xrlayers::Choices prefs(folder);
        r.update(prefs);
        S patched;
        if(!notebook_persistence::PatchFile(ini.after,{{"XR.DisabledLayers",xrlayers::join(prefs.off)},
                {"XR.KeptLayers",xrlayers::join(prefs.kept)}},patched)){
            error=L"Could not merge OpenXR settings into fc2vr.ini.";return false;
        }
        ini.after.swap(patched);
        if(!replace(xml,error))return false;
        if(missingIni){
            HANDLE h=CreateFileW(ini.path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr);
            if(h==INVALID_HANDLE_VALUE){error=L"Could not create fc2vr.ini. Check again.";return false;}
            DWORD n=0;
            bool ok=WriteFile(h,ini.after.data(),DWORD(ini.after.size()),&n,nullptr)&&n==ini.after.size();
            CloseHandle(h);
            if(!ok){error=L"Could not save fc2vr.ini.";return false;}
        }else if(!replace(ini,error))return false;
        xrlayers::Choices verify(folder);
        if(prefs.off!=verify.off||prefs.kept!=verify.kept){error=L"Could not verify OpenXR settings.";return false;}
        if(!r.previous.empty()){
            HANDLE h=CreateFileW(session.c_str(),GENERIC_WRITE,0,nullptr,TRUNCATE_EXISTING,0,nullptr);
            if(h==INVALID_HANDLE_VALUE){error=L"Settings saved but the crash notice could not be cleared.";return false;}
            CloseHandle(h);
        }
        return true;
    }
};
inline bool runtime(const W& choice,Plan& plan){
    if(!choice.empty()&&xrprobe::Inspect(choice).bits==xrprobe::Bits32)return true;
    if(xrprobe::Active32().bits==xrprobe::Bits32)return true;
    plan.warn(L"No usable 32-bit OpenXR runtime. Choose a 32-bit runtime in the VR launcher or install support from your headset provider.");
    return false;
}
inline bool prompt(Plan& p,bool direct,HWND owner=nullptr,bool intercept=false){
    if(p.clean())return false;
    const bool fix=!p.fixes.empty();
    W body;
    if(fix)body=L"FIX will make these changes\n"+p.fixes;
    if(!p.layers.required.empty())body+=L"Switch off ReShade's 32-bit OpenXR add-on for Far Cry 2 only.\n";
    if(!p.help.empty())body+=L"\nNeeds your attention\n"+p.help;
    if(fix && intercept)body+=L"\nFIX closes Far Cry 2 automatically, backs up your settings and repairs them after exit. Wait for confirmation before launching again. Cancel closes this launch without changes.";
    else if(fix)body+=direct?L"\nClose Far Cry 2 normally after clicking FIX. Changes will be applied after exit. Existing settings files will be backed up.":L"\nExisting settings files will be backed up. Press Play again after repair.";
    if(!p.layers.suspects.empty()){
        for(size_t i=0;(i=body.find(L'\n',i))!=W::npos;i+=2)body.insert(i,1,L'\r');
        return xrlayers::Dialog{p.layers,body}.show(owner);
    }
    TASKDIALOG_BUTTON button{101,L"FIX"};
    TASKDIALOGCONFIG d{};d.cbSize=sizeof d;d.hwndParent=owner;d.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW;
    d.pszWindowTitle=L"Far Cry 2 VR - Startup Requirements";
    d.pszMainInstruction=L"Check your VR setup";d.pszMainIcon=TD_WARNING_ICON;d.pszContent=body.c_str();
    d.dwCommonButtons=fix?TDCBF_CANCEL_BUTTON:TDCBF_OK_BUTTON;
    if(fix){d.cButtons=1;d.pButtons=&button;d.nDefaultButton=IDCANCEL;}
    int result=0;
    if(FAILED(TaskDialogIndirect(&d,&result,nullptr,nullptr))){
        result=MessageBoxW(owner,body.c_str(),d.pszWindowTitle,MB_ICONWARNING|(fix?MB_OKCANCEL|MB_DEFBUTTON2:MB_OK));
        return fix&&result==IDOK;
    }
    return fix&&result==101;
}
inline void notify(const W& text,bool error=false){
    MessageBoxW(nullptr,text.c_str(),L"Far Cry 2 VR - Startup Requirements",MB_SETFOREGROUND|(error?MB_ICONWARNING:MB_ICONINFORMATION));
}
}
