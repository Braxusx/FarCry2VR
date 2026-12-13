#include "../src/common/controller_bindings.h"
#include "../src/common/controller_anchor.h"
#include "../src/common/hand_stabilizer.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
using namespace fc2vr::controllers;

int main(int argc,char**) {
    using A=Action;
    ProfileExtensions extensions;
    extensions.Offer("XR_not_supported");
    assert(extensions.count==0 && extensions.Has(nullptr));
    unsigned core=0;
    for(auto& p:profiles) {
        assert(FindProfile(p.path)==&p);
        if(p.extension) {
            extensions.Offer(p.extension);
            auto n=extensions.count;
            extensions.Offer(p.extension);
            assert(extensions.count==n && extensions.Has(p.extension));
        } else ++core;
        for(bool palms:{false,true}) {
            std::map<std::string,A> binding[2];
            bool end=false;
            Bindings(p,palms,[&](A a,int h,const char* path) {
                assert(h==0 || h==1);
                assert(!strstr(path,"system") && (!end || a==A::Palm));
                assert(binding[h].emplace(path,a).second);
                end=a==A::Palm;
                if(argc>1 && palms)std::printf("%s %s %s %s %d\n",p.path,p.extension?p.extension:"core",
                    h?"right":"left",path,int(a));
            });
            for(int h=0;h<2;++h) {
                const auto& b=binding[h];
                assert(b.at("input/grip/pose")==A::Grip && b.at("input/aim/pose")==A::Aim);
                assert(b.at("output/haptic")==A::Haptic && b.at("input/trigger/value")==A::Trigger);
                if(p.digitalGrip)assert(b.at("input/squeeze/click")==A::GripClick);
                else assert(b.at("input/squeeze/value")==A::Squeeze);
                if(p.layout!=Layout::Wand)assert(b.at("input/thumbstick")==A::Stick && b.at("input/thumbstick/click")==A::StickClick);
                if(p.layout==Layout::Frame) {
                    assert(b.at(h?"input/a/click":"input/dpad_down/click")==A::Lower);
                    assert(b.at(h?"input/b/click":"input/dpad_up/click")==A::Upper);
                    assert(b.at(h?"input/x/click":"input/dpad_left/click")==A::ExtraLower);
                    assert(b.at(h?"input/y/click":"input/dpad_right/click")==A::ExtraUpper);
                    assert(b.at("input/bumper/click")==A::Bumper);
                    assert(b.at(h?"input/menu/click":"input/view/click")== (h?A::Menu:A::View));
                } else if(p.layout==Layout::Generic) {
                    assert(p.NeedsChord() && b.at("input/primary/click")==A::Lower && b.at("input/secondary/click")==A::Upper);
                } else if(p.layout==Layout::Wand || p.layout==Layout::Motion) {
                    assert(b.at("input/trackpad")==A::Pad && b.at("input/trackpad/click")==A::PadClick);
                    assert(b.at("input/menu/click")== (p.layout==Layout::Motion?A::Menu:A::Upper));
                } else {
                    const bool ab=h || p.layout!=Layout::Touch;
                    assert(b.at(ab?"input/a/click":"input/x/click")==A::Lower);
                    assert(b.at(ab?"input/b/click":"input/y/click")==A::Upper);
                    if(!h && !p.NeedsChord())assert(b.at("input/menu/click")==A::Menu);
                }
                assert(b.count("input/palm_ext/pose")+b.count("input/grip_surface/pose")==size_t(palms && p.layout!=Layout::Frame));
            }
        }
    }
    for(const auto& link:LinkTouchProfiles) {
        auto p=FindProfile(link.path);
        assert(p && p->layout==Layout::Touch && LinkTouchOutline(p->path)==link.outline);
    }
    assert(core==4+std::size(LinkTouchProfiles) && !FindProfile("/interaction_profiles/unknown/controller"));
    PadPress key;
    assert(key.Update(Layout::Wand,true,.1f,.1f)==PadPress::Lower);
    assert(key.Update(Layout::Wand,true,.8f,.1f)==PadPress::Lower);
    assert(key.Update(Layout::Wand,false,0,0)==PadPress::None);
    assert(key.Update(Layout::Wand,true,0,.95f)==PadPress::Stick);
    key={};
    assert(key.Update(Layout::Motion,true,.2f,.5f)==PadPress::Upper);
    assert(key.Update(Layout::Motion,true,.2f,-.6f)==PadPress::Upper);
    assert(key.Update(Layout::Motion,false,0,0)==PadPress::None);
    assert(key.Update(Layout::Motion,true,0,-.1f)==PadPress::Lower);

    // Both installed SteamVR render models, including mirrored hands and a
    // rotated LOCAL reference. An emulated Index binding is not a handle ID.
    for(int h=0;h<2;++h) {
        const float m=h?-1.f:1.f;
        XrPosef g{{0,.70710678f,0,.70710678f},{.12f,1.4f,-.5f}};
        XrPosef a{Compose(g.orientation,{-.464771165f,-m*.024408040f,-m*.008024781f,.885057973f}),
            {.12f-.106185924f,1.4f-.029265436f,-.5f-m*.002020828f}};
        assert(IndexGeometry(h,g,a));
        a.position.x+=.05f;
        assert(!IndexGeometry(h,g,a));
        const XrPosef frameGrip{{.02451172f,0,0,.99969953f},{-m*.003117f,-.004277f,.099501f}};
        const XrPosef frameAim{{-.34202014f,0,0,.93969262f},{m*.012694f,-.02522f,.020687f}};
        assert(!IndexGeometry(h,frameGrip,frameAim));
        assert(!IndexGeometry(h,g,g));
    }
    if(argc==1)std::printf("PASS: %u profiles, %u extensions, pad latching, Valve controller geometry\n",
        unsigned(profileCount),unsigned(extensions.count));
}
