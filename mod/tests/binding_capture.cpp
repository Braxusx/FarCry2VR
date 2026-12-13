#include "../src/common/binding_capture.h"
#include "../src/common/notebook_controls.h"
#include "../src/xr.h"
#include <cassert>
#include <string>

using namespace fc2vr::gameplay_bindings;
namespace nc=fc2vr::notebook_controls;

int main() {
    static_assert(kActionCount==15 && int(Input::Count)==17);
    const auto original=Defaults();
    const auto saved=notebook::Defaults();
    assert(Valid(original) && notebook::ReadBindings(saved).values==original.values);
    const auto mask=notebook::PageMask(notebook::Page::Bindings);
    assert(!(mask & ~nc::kMask));
    for(size_t i=0;i<kActionCount;++i) {
        for(int k=0;k<int(Input::Count);++k) {
            auto b=original;
            const auto key=Input(k);
            assert(Rebind(b,Action(i),key) && Valid(b) && b.values[i]==key);
            for(size_t j=0;j<kActionCount;++j) if(i!=j)
                assert(b.values[j]==(original.values[j]==key?original.values[i]:original.values[j]));
            auto staged=saved,applied=saved;
            notebook::WriteBindings(staged,b);
            assert(notebook::Valid(staged));
            notebook::Merge(applied,staged,notebook::Changed(staged,saved,mask));
            assert(notebook::ReadBindings(applied).values==b.values);
        }
    }
    assert(std::wstring(Label(Input::LeftY,true,false,false))==L"D-pad up");
    assert(std::wstring(Label(Input::LeftX,false,false,true))==L"Left A");
    assert(std::wstring(Label(Input::LeftX,false,false,false))==L"Left X");
    assert(std::wstring(Label(Input::RightX,false,true,true))==L"Right X");
    assert(std::wstring(Label(Input::RightX,true,false,false))==L"Frame X");
    xr::HandState l{},r{};
    xr::InputStamp stamp{};
    l.active=r.active=true;
    Capture c;
    auto map=original;
    uint64_t now=1;
    auto poll=[&] {return c.Update(c.Read(l,r,stamp),++now,map);};
    auto start=[&] {c.Start(Action::Use,now);};
    auto release=[&] { assert(poll()==Capture::None && !c.Active()); };
    start();
    r.btn1=true;r.trigger=1;
    assert(poll()==Capture::None);
    r.btn1=false;r.trigger=.4f;
    assert(poll()==Capture::None);
    r.trigger=0;
    assert(poll()==Capture::Armed);
    r.btn2=true;
    assert(poll()==Capture::Bound);
    assert(map[Action::Reload]==Input::RightA && map[Action::Use]==Input::RightB);
    now+=3000;
    assert(poll()==Capture::None && c.Active());
    r.btn2=false;release();
    start();l.squeeze=1;
    assert(poll()==Capture::Armed && poll()==Capture::None);
    l.squeeze=0;assert(poll()==Capture::None);
    l.squeeze=1;assert(poll()==Capture::Cleared && map[Action::Use]==Input::Off);
    l.squeeze=0;release();
    start();assert(poll()==Capture::Armed);
    r.btn1=true;assert(poll()==Capture::Bound && map[Action::Reload]==Input::Off);
    r.btn1=false;release();
    const auto before=map;
    start();assert(poll()==Capture::Armed);
    r.trigger=1;assert(poll()==Capture::Cancelled);
    r.trigger=0;release();
    start();assert(poll()==Capture::Armed);
    l.menu=true;assert(poll()==Capture::Cancelled);
    l.menu=false;release();
    start();assert(poll()==Capture::Armed);
    l.btn1=r.btn2=true;assert(poll()==Capture::Conflict);
    l.btn1=false;assert(poll()==Capture::None);
    r.btn2=false;assert(poll()==Capture::Armed);
    ++stamp.generation;r.btn1=true;assert(poll()==Capture::None);
    r.btn1=false;assert(poll()==Capture::Armed);
    ++stamp.handGeneration[0];l.btn2=true;assert(poll()==Capture::None);
    l.btn2=false;assert(poll()==Capture::Armed);
    ++stamp.publicationGaps;l.trigger=.9f;assert(poll()==Capture::None);
    l.trigger=.25f;assert(poll()==Capture::None);
    l.trigger=0;assert(poll()==Capture::Armed);
    r.active=l.active=false;assert(poll()==Capture::None);
    r.active=l.active=true;r.stick.y=-1;assert(poll()==Capture::None);
    r.stick.y=0;assert(poll()==Capture::Armed);
    now+=10000;assert(poll()==Capture::TimedOut && map.values==before.values);
    release();
    start();l.stick.x=.4f;
    assert(poll()==Capture::None);
    now+=10000;assert(poll()==Capture::TimedOut);
    now+=1200;release();l.stick.x=0;
    // Exercise every candidate through the actual XR-to-capture path.
    for(int k=1;k<int(Input::Count);++k) {
        auto key=Input(k);
        map=original;start();assert(poll()==Capture::Armed);
        l.btn1=key==Input::LeftX;l.btn2=key==Input::LeftY;
        r.btn1=key==Input::RightA;r.btn2=key==Input::RightB;
        l.trigger=key==Input::LeftTrigger;
        r.stick.y=key==Input::RightStickUp?1.f:key==Input::RightStickDown?-1.f:0.f;
        l.stickClick=key==Input::LeftStickClick;r.stickClick=key==Input::RightStickClick;
        l.extraButtons=FrameInputs(0,key==Input::DpadLeft,key==Input::DpadRight,key==Input::LeftBumper,key==Input::View);
        r.extraButtons=FrameInputs(1,key==Input::RightX,key==Input::RightY,key==Input::RightBumper,false);
        assert(Buttons(l,r,0)==Bit(key));
        assert(poll()==Capture::Bound && map[Action::Use]==key);
        l={};r={};l.active=r.active=true;release();
    }
    nc::HandRearm gate;
    gate.Changed();
    auto x=Bit(Input::RightX),y=Bit(Input::RightY);
    assert(!gate.FilterExtras(x,true) && !gate.FilterExtras(0,false));
    assert(gate.FilterExtras(x|y,true)==y);
    assert(!gate.FilterExtras(0,true) && gate.FilterExtras(x,true)==x);
    for(int i=0;i<4;++i) assert(DirectSlot(original,Bit(Input(10+i)))==i);
    assert(DirectSlot(original,x|y)==-1);
    CaptureLease(10,true);
    assert(Capturing(11) && !Capturing(500));
    CaptureLease(500,true);CaptureLease(501,false);
    assert(!Capturing(502));
}
