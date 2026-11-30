#pragma once
#include "body_gear.h"
namespace fc2vr::presentation {
struct ReloadAmmoPresentation {
    Matrix grip{};
    body_gear::Pouch pouch{};
    bool active=false,held=false,visible=false;
    bool magazinePouch=false,launcherBack=false,specialBack=false,beltBox=false;
};
}
