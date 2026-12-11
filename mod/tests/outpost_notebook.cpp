#include "../src/common/play_setup.h"
#include "../src/notebook_persistence.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

int main() {
    using namespace notebook;
    constexpr auto id=Id::OutpostCooldown;
    const auto def=Def(id);
    assert(def.page==Page::Gameplay && def.kind==Kind::Toggle && Defaults()[id]==0);
    assert(!(setup::SettingsMask() & Bit(id)));
    char folder[MAX_PATH]{}, path[MAX_PATH]{};
    assert(GetTempPathA(MAX_PATH,folder) && GetTempFileNameA(folder,"ops",0,path));
    const std::string existing="[VR]\r\nPlayerVehicleDamageReduction=1\r\nMalariaAttacks=0\r\n[Holds]\r\nCustom=1\r\n";
    std::ofstream(path,std::ios::binary) << existing;
    auto saved=Defaults();
    for(int enabled : {1,0}) {
        auto edited=saved;
        edited[id]=enabled;
        assert(Changed(saved,edited,PageMask(Page::Gameplay))==Bit(id));
        for(auto style : {setup::Style::Classic,setup::Style::Immersive})
            assert(setup::ApplyTo(edited,setup::Suggested(style))[id]==enabled);
        DWORD error=0;
        assert(notebook_persistence::Save(path,{{def.key,IniValue(id,enabled)}},error));
        assert(GetPrivateProfileIntA("VR",def.key,2,path)==unsigned(enabled));
        std::ifstream input(path,std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(input),{}};
        const std::string line=std::string(def.key)+"="+std::to_string(enabled)+"\r\n";
        assert(bytes.erase(bytes.find(line),line.size())==existing);
        saved=edited;
    }
    assert(DeleteFileA(path));
    std::puts("Outpost notebook defaults, independent live Apply, preset and configuration preservation passed.");
}
