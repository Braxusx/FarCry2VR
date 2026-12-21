#include "../src/common/play_setup.h"
#include "../src/notebook_persistence.h"
#include <cassert>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>

int main(int argc,char** argv) {
    using namespace notebook;
    struct Entry { Id id; Page page; };
    auto defaults=Defaults();
    assert(!defaults[Id::HidePrompts]);
    assert(defaults[Id::JackalFix] && Def(Id::JackalFix).page==Page::Picture);
    const char* jackalKey=Def(Id::JackalFix).key;
    std::string result;
    using fc2vr::notebook_settings::PatchIni;
    // A single notebook Apply spans two sections and must never touch saved holds.
    const std::string before="\xef\xbb\xbf[VR]\r\nEnabled=9\r\nTrailerMode=0\r\n[Holds]\r\nEnabled=7\r\n";
    assert(PatchIni(before,{{jackalKey,"0"},{"TrailerMode","1"}},result));
    assert(result=="\xef\xbb\xbf[VR]\r\nEnabled=9\r\nTrailerMode=1\r\n[Holds]\r\nEnabled=7\r\n[JackalFix]\r\nEnabled=0\r\n");
    assert(PatchIni("[jackalfix]\nEnabled = 0 ; keep\nenabled=0\n",{{jackalKey,"1"}},result));
    assert(result=="[jackalfix]\nEnabled = 1 ; keep\nenabled=1\n");
    assert(!PatchIni("[JackalFix]\n[JackalFix]\n",{{jackalKey,"1"}},result));
    assert(PatchIni("[JackalFix]\nEnabled=1\nNativeShadowFilter=1\n",{{jackalKey,"0"}},result));
    assert(result.find("NativeShadowFilter=1")!=std::string::npos);
    assert(PatchIni("[BeyondUltra]\nBeyondUltraGeometry = 2  // keep\nBeyondUltraShadows=1\n[Other]\nBeyondUltraTerrain=3\n",
        {{"BeyondUltra.BeyondUltraGeometry","0"},{"BeyondUltra.BeyondUltraTerrain","0"}},result));
    assert(result=="[BeyondUltra]\nBeyondUltraGeometry = 0  // keep\nBeyondUltraShadows=1\nBeyondUltraTerrain=0\n[Other]\nBeyondUltraTerrain=3\n");
    const auto immersive=setup::ApplyTo(defaults,setup::Suggested(setup::Style::Immersive));
    assert(!Changed(immersive,defaults));
    assert(std::wcscmp(setup::ContinueLabel(defaults),L"Continue with hands-on controls")==0);
    auto classic=setup::ApplyTo(defaults,setup::Suggested(setup::Style::Classic));
    assert(std::wcscmp(setup::ContinueLabel(classic),L"Continue with button controls")==0);
    classic[Id::PistolReload]=1;
    assert(std::wcscmp(setup::ContinueLabel(classic),L"Continue with my settings")==0);
    assert(defaults[Id::Turning]==0 && defaults[Id::TutorialCards] && defaults[Id::PhysicalScopes]);
    assert(!defaults[Id::CleanHud] && !defaults[Id::VehicleSpeedBoost] && !defaults[Id::VehicleDamageReduction]);
    assert(ReadConfiguredValues([](const char*,float fallback){return fallback;}).values==defaults.values);
    if(argc==2) {
        assert(GetFileAttributesA(argv[1])!=INVALID_FILE_ATTRIBUTES);
        auto shipped=ReadConfiguredValues([&](const char* key,float fallback) {
            char text[64]{};
            return GetPrivateProfileStringA("VR",key,"",text,sizeof text,argv[1]) ? std::stof(text) : fallback;
        });
        assert(shipped.values==defaults.values);
        assert(GetPrivateProfileIntA("JackalFix","Enabled",0,argv[1])==1);
        assert(GetPrivateProfileIntA("JackalFix","NativeShadowFilter",1,argv[1])==0);
    }
    const auto smoothing=Id::HandSmoothing;
    assert(Def(smoothing).kind==Kind::Slider && Def(smoothing).page==Page::Controls);
    assert(!(setup::SettingsMask() & Bit(smoothing)));
    for (int oldToggle : {0,1}) {
        auto migrated=ReadConfiguredValues([&](const char* key,float fallback){
            return std::strcmp(key,"HandSmoothing")==0 ? float(oldToggle) : fallback;
        });
        assert(migrated[smoothing]==100);
    }
    assert(DisplayValue(smoothing,0)==100 && DisplayValue(smoothing,201)==200);
    const Entry tested[] = {
        {Id::DriverSidearm, Page::Vehicles}, {Id::PhysicalScopes, Page::Sights},
        {Id::SniperVirtualGunstock, Page::Sights},
        {Id::ManualCrossbowReload, Page::Reloading}
    };
    for (size_t i=0; i<size_t(Page::Count); ++i) {
        const auto page=static_cast<Page>(i);
        size_t count=0;
        for (const auto& def : kDefinitions) if (def.page==page) ++count;
        // Bindings uses buttons with a separate note, other pages reserve a hint row.
        if(page==Page::Bindings) assert(count==std::size(kBindingIds) && count+2<=17);
        else assert(count<=14);
        assert(std::strlen(PageName(page))<=15 && *PageTitle(page));
    }
    bool seen[size_t(Page::Count)]{};
    for (auto page : kMenuPages) {
        assert(page!=Page::Root && !seen[size_t(page)]);
        seen[size_t(page)]=true;
    }
    for (auto page : kDirectOptionsPages) {
        assert(page!=Page::Root && !seen[size_t(page)] && DirectOptionsPage(page));
        seen[size_t(page)]=true;
    }
    for (size_t i=0;i<kSettingCount;++i) {
        const auto& def=kDefinitions[i];
        assert(size_t(def.id)==i && seen[size_t(def.page)]);
        for (size_t j=0;j<i;++j) assert(std::strcmp(def.key,kDefinitions[j].key));
        for (const char* retired : {"SteadyHands","FreezeReload","NoIdleAnimation","HoldLostTracking",
                                    "GrassHeadYawFix","MotionSteeringDirect","ThrowArc","ThrowArcRight"})
            assert(std::strcmp(def.key,retired));
    }
    for (bool enabled : {false,true}) for (bool right : {false,true}) {
        auto values=Defaults();
        values[Id::ThrowArc]=ArcThrowHands(enabled,right);
        assert((values[Id::ThrowArc]!=0)==enabled);
        assert((values[Id::ThrowArc]==2)==(enabled && right));
        auto immersive=setup::ApplyTo(values,setup::Suggested(setup::Style::Immersive));
        assert(immersive[Id::ThrowArc]==(enabled && !right ? 1 : 2));
    }
    char parent[MAX_PATH]{}, path[MAX_PATH]{};
    assert(GetTempPathA(MAX_PATH,parent) && GetTempFileNameA(parent,"vrs",0,path));
    const std::string old="[VR]\r\nSteadyHands=0\r\nFreezeReload=0\r\nThrowArc=1\r\nThrowArcRight=0\r\nPlayerVehicleDamageReduction=1\r\n[Holds]\r\nCustom=1\r\n";
    std::ofstream(path,std::ios::binary)<<old;
    for (const auto& e : tested) {
        auto original=Defaults();
        const auto& def=Def(e.id);
        const bool defaultOn=e.id==Id::PhysicalScopes || e.id==Id::ManualCrossbowReload;
        assert(original[e.id]==int(defaultOn) && def.id==e.id && def.kind==Kind::Toggle && def.page==e.page);
        assert(bool(setup::SettingsMask() & Bit(e.id))==(e.id==Id::ManualCrossbowReload));
        original[e.id]=!defaultOn;
        auto other=Defaults();
        assert(Changed(original,other,PageMask(e.page))==Bit(e.id));
        for (auto style : {setup::Style::Classic, setup::Style::Immersive}) {
            auto choices=setup::Suggested(style);
            for(unsigned reload : {0u,1u}) {
                choices[setup::Option::Reload]=reload;
                const auto applied=setup::ApplyTo(original,choices);
                assert(applied[e.id]==(e.id==Id::ManualCrossbowReload?int(reload):original[e.id]));
            }
        }
        DWORD error=0;
        for (int enabled : {1,0}) {
            assert(notebook_persistence::Save(path, {{def.key,IniValue(e.id,enabled)}},error));
            for (const auto& entry : tested)
                assert(GetPrivateProfileIntA("VR",Def(entry.id).key,0,path)==unsigned(e.id==entry.id && enabled));
        }
    }
    for(int percent : {100,150,200}) {
        DWORD error=0;
        assert(notebook_persistence::Save(path,{{Def(smoothing).key,IniValue(smoothing,percent)}},error));
        auto applied=ReadConfiguredValues([&](const char* key,float fallback){
            char text[64]{};
            return GetPrivateProfileStringA("VR",key,"",text,sizeof text,path) ? std::stof(text) : fallback;
        });
        for(auto style:{setup::Style::Classic,setup::Style::Immersive})
            assert(setup::ApplyTo(applied,setup::Suggested(style))[smoothing]==percent);
    }
    std::ifstream stream(path,std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(stream),{}};
    stream.close();
    for (const auto& entry : tested) {
        const std::string line=std::string(Def(entry.id).key)+"=0\r\n";
        const auto pos=bytes.find(line);
        assert(pos!=std::string::npos);
        bytes.erase(pos,line.size());
    }
    const std::string strength="HandSmoothingStrength=200\r\n";
    const auto row=bytes.find(strength); assert(row!=std::string::npos); bytes.erase(row,strength.size());
    assert(bytes==old);
    // Open an old INI, apply an occupied-button swap plus View, then read
    // through the same persisted choice conversion used at startup.
    namespace gb=fc2vr::gameplay_bindings;
    auto edited=gb::Defaults();
    assert(gb::Rebind(edited,gb::Action::Sprint,gb::Input::LeftBumper));
    assert(gb::Rebind(edited,gb::Action::Use,gb::Input::View));
    assert(gb::Rebind(edited,gb::Action::Map,gb::Input::Off));
    auto requested=defaults;WriteBindings(requested,edited);
    const auto dirty=Changed(defaults,requested,PageMask(Page::Bindings));
    fc2vr::notebook_settings::Edits edits;
    for(auto id:kBindingIds) if(dirty&Bit(id))
        edits.emplace_back(Def(id).key,IniValue(id,requested[id]));
    DWORD error=0;
    assert(edits.size()==4 && notebook_persistence::Save(path,edits,error));
    auto restored=ReadConfiguredValues([&](const char* key,float fallback){
        char text[64]{};
        return GetPrivateProfileStringA("VR",key,"",text,sizeof text,path) ? std::stof(text) : fallback;
    });
    assert(ReadBindings(restored).values==edited.values);
    assert(notebook_persistence::Save(path,{{jackalKey,"0"}},error));
    assert(GetPrivateProfileIntA("JackalFix","Enabled",1,path)==0);
    assert(GetPrivateProfileIntA("Holds","Custom",0,path)==1);
    assert(DeleteFileA(path));
    std::puts("Scope and reload defaults, reload presets, explicit preferences and notebook persistence passed.");
}
