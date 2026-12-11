#include "../src/common/vr_tutorial.h"
#include <cassert>

int main() {
    using namespace fc2vr::tutorial;
    // Existing player histories already use bits 0 through 36.
    static_assert(unsigned(Lesson::Crossbow)==36 && unsigned(Lesson::VehicleRadio)==37);
    Session session;
    session.shown=(uint64_t(1)<<37)-1;
    assert(session.RadioFieldNote(-1)==Lesson::None);
    assert(session.Update(0,true,{session.RadioFieldNote(0)})==Lesson::RadioLibrary);
    IntroTiming timing;
    assert(!timing.Readable(session.active,0));
    timing.Frame(1000,true);
    assert(!timing.Readable(session.active,1500));
    assert(!session.Seen(session.active));
    assert(timing.Readable(session.active,4000) && session.Presented(session.active));
    assert(session.Update(9000,true,{session.RadioFieldNote(0)})==Lesson::None);

    Session nextDrive;
    nextDrive.shown=session.shown;
    assert(nextDrive.Update(0,true,{nextDrive.RadioFieldNote(0)})==Lesson::None);
    assert(nextDrive.Update(100,true,{nextDrive.RadioFieldNote(2)})==Lesson::VehicleRadio);
    assert(!timing.Readable(nextDrive.active,100));
    assert(timing.Readable(nextDrive.active,2600) && nextDrive.Presented(nextDrive.active));
    assert(nextDrive.RadioFieldNote(0)==Lesson::None);
    assert(nextDrive.Update(9000,true,{nextDrive.RadioFieldNote(2)})==Lesson::None);
    assert(nextDrive.shown==((uint64_t(1)<<39)-1));

    Settings settings;
    const auto card=Instructions(Lesson::VehicleRadio,settings);
    assert(HandedText(card.text,true)==card.text && card.text.find(L"right stick")!=std::wstring::npos);
    assert(card.text.find(L"GPS")!=std::wstring::npos);
    settings.radioDashboard=false;
    assert(Instructions(Lesson::VehicleRadio,settings).text.find(L"GPS")==std::wstring::npos);
    assert(Instructions(Lesson::RadioLibrary,settings).text.find(L"bin\\Radio")!=std::wstring::npos);
}
