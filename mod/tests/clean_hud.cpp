// Build with the Win32 SDK or llvm-mingw and run in a writable temporary directory.
#include "../src/common/notebook_model.h"
#include "../src/notebook_persistence.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

static void check(bool ok, const char* scenario) {
    if (!ok) { std::fprintf(stderr, "Clean HUD: %s\n", scenario); std::exit(1); }
}

static void checkToggle(notebook::Id id, notebook::Id other) {
    using namespace notebook;
    const auto& setting=Def(id);
    check(setting.page==Page::Picture && setting.kind==Kind::Toggle && Defaults()[id]==0,
        "visible as an opt-in toggle on the Picture page");
    auto saved=Defaults(), edited=saved;
    saved[Id::ReticleDot]=edited[Id::ReticleDot]=0;
    saved[other]=edited[other]=1;
    edited[id]=1;
    check(Changed(saved,edited,PageMask(Page::Picture))==Bit(id),
        "the changed mask includes only the edited toggle");

    wchar_t directory[MAX_PATH]{}, filename[MAX_PATH]{};
    check(GetTempPathW(MAX_PATH,directory) && GetTempFileNameW(directory,L"hud",0,filename),
        "create isolated settings file");
    const std::string original=std::string("[VR]\r\n")+Def(other).key+"=1\r\nReticleDot=0\r\nAmmoPanel=1\r\n[Holds]\r\nCustom=untouched\r\n";
    const std::filesystem::path path(filename);
    { std::ofstream file(path,std::ios::binary); file<<original; check(bool(file),"write fixture"); }
    const std::wstring key(setting.key,setting.key+std::strlen(setting.key));
    check(GetPrivateProfileIntW(L"VR",key.c_str(),Defaults()[id],filename)==0,"missing setting defaults to off");
    DWORD error=0;
    for (int on : {1,0}) {
        check(notebook_persistence::Save(filename,{{setting.key,IniValue(id,on)}},error),"apply setting");
        check(GetPrivateProfileIntW(L"VR",key.c_str(),2,filename)==unsigned(on),"restart reads saved choice");
        std::ifstream file(path,std::ios::binary);
        const std::string result{std::istreambuf_iterator<char>(file),{}};
        auto remaining=result;
        const std::string line=std::string(setting.key)+"="+std::to_string(on)+"\r\n";
        const auto pos=remaining.find(line);
        check(pos!=std::string::npos,"one toggle key persisted");
        remaining.erase(pos,line.size());
        check(remaining==original,"the other toggle, custom HUD settings and saved holds survive both edits");
    }
    check(DeleteFileW(filename)!=0,"remove temporary settings file");
}

int main() {
    using namespace notebook;
    Id previous=Id::Count;
    for (const auto& definition : kDefinitions) {
        if (definition.page!=Page::Picture) continue;
        if (definition.id==Id::RemoveRescueFilter)
            check(previous==Id::CleanHud,"rescue filter appears directly below Clean HUD");
        previous=definition.id;
    }
    checkToggle(Id::CleanHud,Id::RemoveRescueFilter);
    checkToggle(Id::RemoveRescueFilter,Id::CleanHud);
    std::puts("Clean HUD and buddy rescue filter defaults, order, independent Apply and restart persistence passed.");
}
