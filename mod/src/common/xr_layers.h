#pragma once
#include "xr_runtime_probe.h"
#include <set>
#include <map>
#include <algorithm>

namespace xrlayers {
using S=std::string;
using W=std::wstring;
using Names=std::set<S>;
using xrprobe::N;
constexpr wchar_t key[]=LR"(SOFTWARE\Khronos\OpenXR\1\ApiLayers\Implicit)";
inline bool known(const S& name){
    static const Names bad={"XR_APILAYER_reshade"};
    return bad.count(name)!=0;
}
inline bool valid(const S& s){
    return !s.empty() && s.size()<256 && s.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")==S::npos;
}
inline Names split(S text){
    Names out;
    text=text.substr(0,text.find_first_of(";#\r\n"));
    for(size_t pos=0;pos<text.size();){
        size_t end=text.find(',',pos);
        S item=text.substr(pos,end-pos);
        item.erase(0,item.find_first_not_of(" \t"));
        item.resize(item.find_last_not_of(" \t")+1);
        if(valid(item))out.insert(item);
        if(end==S::npos)break;
        pos=end+1;
    }
    return out;
}
inline S join(const Names& names){
    S out;
    for(auto& name:names){if(!out.empty())out+=',';out+=name;}
    return out;
}
inline W session(const W& bin){return bin+L"\\fc2vr_session.txt";}
inline S bytes(const W& path){
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                         nullptr,OPEN_EXISTING,0,nullptr);
    if(f==INVALID_HANDLE_VALUE)return {};
    DWORD size=GetFileSize(f,nullptr),got=0;
    S text(size<=1024*1024?size:0,0);
    if(!text.empty()&&(!ReadFile(f,text.data(),size,&got,nullptr)||got!=size))text.clear();
    CloseHandle(f);
    return text;
}
inline Names crashed(const S& text){
    if(text.find("vr=starting stage=xr-instance layers=")!=0 &&
       text.find("vr=off reason=xr-layer-crash layers=")!=0)return {};
    auto start=text.find("layers=")+7;
    return split(text.substr(start,text.find_first_of(" \r\n",start)-start));
}
struct Choices {
    Names off,kept;
    explicit Choices(const W& bin){
        auto path=bin+L"\\fc2vr.ini";
        auto get=[&](const wchar_t* k){
            W value(32768,0);
            DWORD n=GetPrivateProfileStringW(L"XR",k,L"",value.data(),DWORD(value.size()),path.c_str());
            value.resize(n);
            return split(N(value));
        };
        off=get(L"DisabledLayers");kept=get(L"KeptLayers");
    }
};
inline bool present(const S& var){
    if(var.empty())return false;
    SetLastError(ERROR_SUCCESS);
    return GetEnvironmentVariableW(xrprobe::W(var).c_str(),nullptr,0)!=0 || GetLastError()==ERROR_SUCCESS;
}
struct Layer {
    W source,path,library;
    S name,disable,enable,skip;
    bool automatic()const{
        // Never overwrite unrelated inherited process settings from a manifest.
        return valid(disable) && !present(disable);
    }
    S describe(const Choices& prefs)const{
        return "XR layer "+name+" "+N(source)+" "+N(path)+" library="+N(library)+
            " disable_environment="+(disable.empty()?"(none)":disable)+" enable_environment="+enable+
            " state="+(!skip.empty()?skip:prefs.off.count(name)&&automatic()?"off for game":"on");
    }
};
inline Layer inspect(W source,W path){
    Layer l{source,path};
    auto j=bytes(path);
    if(j.empty()){l.skip="missing or unreadable manifest";return l;}
    // Only collect direct string members of api_layer, ignoring nested extension names.
    std::map<S,S> fields;
    int depth=0;bool layer=false;S member;
    for(size_t i=0;i<j.size();++i){
        char c=j[i];
        if(c=='{'||c=='['){
            if(depth==1)layer=c=='{'&&member=="api_layer";
            ++depth;member.clear();
        }else if(c=='}'||c==']'){if(--depth<2)layer=false;}
        else if(c=='"'){
            size_t a=i;
            while(++i<j.size()&&j[i]!='"')if(j[i]=='\\')++i;
            if(i>=j.size()){depth=-1;break;}
            auto next=j.find_first_not_of(" \t\r\n",i+1);
            if(next!=S::npos&&j[next]==':')member=j.substr(a+1,i-a-1);
            else if(layer&&depth==2&&!member.empty()){
                fields[member]=j.substr(a,i-a+1);
                member.clear();
            }
        }else if(c==',')member.clear();
    }
    if(depth!=0||fields["name"].empty()||fields["library_path"].empty()){
        l.skip="invalid manifest";return l;
    }
    auto field=[&](const char* k){return xrprobe::JsonString(S("\"v\":")+fields[k],"v");};
    l.name=field("name");l.disable=field("disable_environment");l.enable=field("enable_environment");
    auto lib=xrprobe::W(field("library_path"));
    std::replace(lib.begin(),lib.end(),L'/',L'\\');
    if(!valid(l.name)||lib.empty()){l.skip="invalid name or library";return l;}
    if(lib[0]!=L'\\'&&(lib.size()<2||lib[1]!=L':'))lib=path.substr(0,path.find_last_of(L"\\/")+1)+lib;
    l.library=lib;
    if(xrprobe::DllBits(lib)!=xrprobe::Bits32)l.skip="missing or incompatible library";
    else if(!l.enable.empty()&&!present(l.enable))l.skip="off (enable variable absent)";
    else if(present(l.disable))l.skip="off (environment)";
    return l;
}
using Rows=std::vector<Layer>;
inline Rows scan(){
    Rows rows;
    for(auto root:{HKEY_LOCAL_MACHINE,HKEY_CURRENT_USER}){
        HKEY h;
        if(RegOpenKeyExW(root,key,0,KEY_QUERY_VALUE|KEY_WOW64_32KEY,&h)!=ERROR_SUCCESS)continue;
        W name(16384,0);
        for(DWORD i=0;;++i){
            DWORD len=DWORD(name.size()),size=4,type=0,value=1;
            auto rc=RegEnumValueW(h,i,name.data(),&len,nullptr,&type,(BYTE*)&value,&size);
            if(rc==ERROR_MORE_DATA)continue;
            if(rc!=ERROR_SUCCESS)break;
            if(type==REG_DWORD&&size==4&&!value)
                rows.push_back(inspect(W(root==HKEY_LOCAL_MACHINE?L"HKLM\\":L"HKCU\\")+key,name.substr(0,len)));
        }
        RegCloseKey(h);
    }
    return rows;
}
inline bool disableForGame(const Layer& l){
    return l.skip.empty()&&l.automatic()&&SetEnvironmentVariableW(xrprobe::W(l.disable).c_str(),L"1")&&present(l.disable);
}
}
