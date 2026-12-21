#include "../src/common/interaction_prompt.h"
#include "../src/common/interaction_view.h"
#include <cassert>

int main() {
    using namespace fc2vr;
    assert(prompt::NativeIcon(",64x64x77v6#4b9ead2e,"));
    assert(prompt::NativeIcon(",64x64x77v6#95dcc98a,"));
    assert(!prompt::NativeIcon(",64x64x77v6#d8a4a289,"));
    assert(prompt::Left+.28f*prompt::PanelWidth>=0 && prompt::Left+.72f*prompt::PanelWidth<=prompt::Width);
    assert(prompt::Top+.64f*prompt::PanelHeight>=0 && prompt::Top+.82f*prompt::PanelHeight<=prompt::Height);
    interaction::GripOffer target;
    assert(!target.Current(true,100,100));
    target.id=0x1c82a546552003d3ULL;
    assert(target.Current(true,100,350));
    assert(!target.Current(true,100,351));
    assert(!target.Current(false,100,101));
    target.vehicleEntry=true;
    target.RememberVehicle({},target.id,100);
    interaction::GripOffer lost;
    lost.RememberVehicle(target,target.id,101);
    assert(lost.RecentVehicle(101)==target.id && !lost.Current(true,101,101));

    prompt::Pass pass;
    assert(!pass.NeedsOffer());
    pass.gameplay=true;
    assert(pass.NeedsOffer());
    pass.native=true;
    assert(!pass.NeedsOffer());
    pass.native=false;
    pass.hidden=true;
    assert(!pass.NeedsOffer());

    int solid=0;
    for(int y=0;y<prompt::Side;++y) for(int x=0;x<prompt::Side;++x) {
        const auto pixel=prompt::Pixel(x+.5f,y+.5f);
        const auto alpha=pixel>>24;
        assert((pixel&255)<=alpha);
        if(x==0 || y==0 || x==prompt::Side-1 || y==prompt::Side-1) assert(!pixel);
        if(alpha>200) ++solid;
    }
    assert(solid>2000 && solid<5000);
}
