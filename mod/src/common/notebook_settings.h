// Small, platform-independent policy for the first native notebook page.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fc2vr::notebook_settings {
constexpr int kAngles[] = {0, 30, 45, 60, 90};
enum Change : unsigned { Turning=1, Speed=2, Height=4, Cinematic=8 };
template<class V> bool Valid(const V& v) {
    return v.turning>=0 && v.turning<5 && v.smoothPercent>=20 && v.smoothPercent<=300
        && v.heightCm>=-30 && v.heightCm<=30;
}
template<class V> uint32_t Pack(const V& v) {
    return uint32_t(v.turning) | (uint32_t(v.smoothPercent)<<3)
        | (uint32_t(v.heightCm+30)<<12) | (uint32_t(v.cinematicPanel)<<18);
}
template<class V> V Unpack(uint32_t bits) {
    V v; v.turning=int(bits&7); v.smoothPercent=int((bits>>3)&511);
    v.heightCm=int((bits>>12)&63)-30; v.cinematicPanel=((bits>>18)&1)!=0; return v;
}
template<class V> unsigned Changed(const V& a,const V& b) {
    return (a.turning!=b.turning?Turning:0u) | (a.smoothPercent!=b.smoothPercent?Speed:0u)
        | (a.heightCm!=b.heightCm?Height:0u) | (a.cinematicPanel!=b.cinematicPanel?Cinematic:0u);
}
inline int NearestTurning(float degrees) {
    if(!std::isfinite(degrees)) return 2;
    int best=0; for(int i=1;i<5;++i) if(std::fabs(degrees-kAngles[i])<std::fabs(degrees-kAngles[best])) best=i;
    return best;
}
// A menu Apply must not turn the player merely because the adjustment stick is
// still held. Only neutral rearms it; elapsed time and repeated frames do not.
struct TurnRearm {
    bool waiting=false;
    void Changed() { waiting=true; }
    float Filter(float x) {
        if(!waiting) return x;
        if(std::isfinite(x) && std::fabs(x)<0.25f) waiting=false;
        return 0;
    }
};
inline std::string Trim(const std::string& s) {
    const auto first=s.find_first_not_of(" \t\r");
    return first==std::string::npos?std::string():s.substr(first,s.find_last_not_of(" \t\r")-first+1);
}
inline bool Same(const std::string& a,const std::string& b) {
    if(a.size()!=b.size()) return false;
    for(size_t i=0;i<a.size();++i) {
        const char x=a[i]>='A' && a[i]<='Z'?char(a[i]+32):a[i];
        const char y=b[i]>='A' && b[i]<='Z'?char(b[i]+32):b[i];
        if(x!=y) return false;
    }
    return true;
}
using Edits=std::vector<std::pair<std::string,std::string>>;
// Edit just selected values, keeping unrelated sections (notably Holds),
// spelling, comments, BOM and line endings byte-for-byte. Duplicate target keys
// are updated together so the loader cannot select an old duplicate value.
inline bool PatchSection(const std::string& source,const std::string& section,const Edits& edits,std::string& result) {
    if(source.find('\0')!=std::string::npos || source.size()>1024*1024) return false;
    if(source.size()>=2 && ((uint8_t(source[0])==0xff && uint8_t(source[1])==0xfe)
        || (uint8_t(source[0])==0xfe && uint8_t(source[1])==0xff))) return false;
    for(const auto& e:edits) if(e.first.empty() || e.first.find_first_of("\r\n=[]")!=std::string::npos
        || e.second.find_first_of("\r\n")!=std::string::npos) return false;
    std::vector<bool> found(edits.size(),false);
    result.clear(); bool inSection=false,foundSection=false;
    const std::string newline=source.find("\r\n")!=std::string::npos?"\r\n":"\n";
    size_t pos=0;
    if(source.compare(0,3,"\xef\xbb\xbf")==0) { result=source.substr(0,3); pos=3; }
    auto appendMissing=[&]() {
        for(size_t i=0;i<edits.size();++i) if(!found[i]) {
            if(!result.empty() && result.back()!='\n') result+=newline;
            result+=edits[i].first+"="+edits[i].second+newline; found[i]=true;
        }
    };
    while(pos<source.size()) {
        const auto end=source.find('\n',pos);
        const auto length=end==std::string::npos?source.size()-pos:end-pos+1;
        std::string line=source.substr(pos,length);
        std::string content=Trim(line.back()=='\n'?line.substr(0,line.size()-1):line);
        if(!content.empty() && content[0]=='[') {
            // Defer insertion until all sections have been checked.
            const auto close=content.find(']');
            inSection=close!=std::string::npos && Same(Trim(content.substr(1,close-1)),section);
            if(inSection && foundSection) return false; // ambiguous Windows profile lookup: do not silently save an ineffective value
            foundSection=foundSection || inSection;
        } else if(inSection && !content.empty() && content[0]!=';' && content[0]!='#') {
            const auto equals=line.find('=');
            if(equals!=std::string::npos) for(size_t i=0;i<edits.size();++i) {
                if(!Same(Trim(line.substr(0,equals)),edits[i].first)) continue;
                size_t begin=equals+1; while(begin<line.size() && (line[begin]==' ' || line[begin]=='\t')) ++begin;
                auto finish=line.find_first_of(";#\r\n",begin);
                if(section=="BeyondUltra") finish=(std::min)(finish,line.find("//",begin));
                if(finish==std::string::npos) finish=line.size();
                while(finish>begin && (line[finish-1]==' ' || line[finish-1]=='\t')) --finish;
                line.replace(begin,finish-begin,edits[i].second); found[i]=true; break;
            }
        }
        result+=line; pos+=length;
    }
    if(std::find(found.begin(),found.end(),false)!=found.end()) {
        // Append to the target block, never accidentally to Holds. A repeated
        // section is avoided because Windows profile APIs can stop at the first.
        if(foundSection) {
            size_t lastStart=std::string::npos,insertAt=result.size(),p=0;
            while(p<result.size()) {
                auto end=result.find('\n',p); if(end==std::string::npos) end=result.size();
                auto text=Trim(result.substr(p,end-p));
                if(p==0 && text.compare(0,3,"\xef\xbb\xbf")==0) text=text.substr(3);
                if(!text.empty() && text[0]=='[') {
                    auto close=text.find(']');
                    if(close!=std::string::npos && Same(Trim(text.substr(1,close-1)),section)) { lastStart=p;insertAt=result.size(); }
                    else if(lastStart!=std::string::npos && insertAt==result.size()) insertAt=p;
                }
                p=end==result.size()?end:end+1;
            }
            std::string tail=result.substr(insertAt);result.resize(insertAt);appendMissing();result+=tail;
        } else {
            if(!result.empty() && result.back()!='\n') result+=newline;
            result+="["+section+"]"+newline; appendMissing();
        }
    }
    return true;
}
// Bare keys belong to [VR]. Qualify other keys as Section.Key so one Apply
// can update multiple sections under the same writer lock and file replace.
inline bool PatchIni(const std::string& source,const Edits& edits,std::string& result) {
    std::map<std::string,Edits> sections;
    for(const auto& [key,value]:edits) {
        const auto dot=key.find('.');
        if(dot==std::string::npos) sections["VR"].emplace_back(key,value);
        else {
            const auto section=key.substr(0,dot);
            if(section.empty() || section.find_first_of("\r\n=[]")!=std::string::npos) return false;
            sections[section].emplace_back(key.substr(dot+1),value);
        }
    }
    std::string updated=source;
    for(const auto& [section,values]:sections) {
        std::string next;
        if(!PatchSection(updated,section,values,next)) return false;
        updated.swap(next);
    }
    result.swap(updated);
    return true;
}
}
