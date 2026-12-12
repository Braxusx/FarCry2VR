#include "../src/common/weapon_alignment.h"
#include <cassert>

using namespace fc2vr::alignment;

int main() {
    const Weapon opened{17,42,{.01f,-.03f,.12f},{.39f,-1.61f,0.f,2.22f}};
    const auto original=Display(opened);
    auto seeded=original;
    ++seeded[1]; // Native slider round-trip on a negative tick.
    auto shown=seeded;
    shown[2]=14;
    const auto edits=Edits(opened,seeded,shown);
    auto current=opened;
    assert(Apply(opened,edits,current));
    assert(current.origin==opened.origin && current.degrees[0]==opened.degrees[0]);
    assert(current.degrees[1]==opened.degrees[1] && current.degrees[3]==opened.degrees[3]);
    assert(std::abs(current.degrees[2]-1.4f)<.0001f);
    current.owner++;
    assert(!Apply(opened,edits,current));
    current=opened;
    current.key++;
    assert(!Apply(opened,edits,current));
    current=opened;
    auto invalid=edits;
    invalid[3]=101;
    assert(!Apply(opened,invalid,current) && current.degrees==opened.degrees);
}
