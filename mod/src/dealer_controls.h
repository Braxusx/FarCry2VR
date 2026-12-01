#pragma once
#include "common/dealer_page.h"
#include "common/notebook_controls.h"
#include <windows.h>
#include <xinput.h>
#include <cmath>
#include <cstdint>

namespace fc2vr::dealer {

// Give Magma a single direction. Small diagonal movements while browsing
// a list must not also switch the player's merchandise category.
class Stick {
    enum Direction { Center, Up, Down, Left, Right } direction=Center;

    Direction Read(float x,float y) {
        if(!std::isfinite(x) || !std::isfinite(y)) return Center;
        constexpr float release=.35f, engage=.60f;
        if((direction==Up && y>release) || (direction==Down && y<-release)
            || (direction==Right && x>release) || (direction==Left && x<-release)) return direction;
        if(std::fabs(x)>std::fabs(y) && std::fabs(x)>=engage) return x>0?Right:Left;
        if(std::fabs(y)>=engage) return y>0?Up:Down;
        return Center;
    }

public:
    void Apply(XINPUT_GAMEPAD& pad,Page page,float x,float y) {
        direction=Read(x,y);
        switch(direction) {
        case Up: pad.sThumbLY=32767;break;
        case Down: pad.sThumbLY=-32767;break;
        case Left:
            if(page==Page::Shop) pad.wButtons=XINPUT_GAMEPAD_LEFT_SHOULDER;
            else pad.sThumbLX=-32767;
            break;
        case Right:
            if(page==Page::Shop) pad.wButtons=XINPUT_GAMEPAD_RIGHT_SHOULDER;
            else pad.sThumbLX=32767;
            break;
        default: break;
        }
    }
};

struct Navigation {
    Page page=Page::None;
    bool prompt=false;
    Stick stick;
    std::uint64_t handGeneration[2]{};

    void Update(Page next,bool nextPrompt,const std::uint64_t (&generation)[2],notebook_controls::HandRearm (&rearm)[2]) {
        for(int side=0;side<2;++side) {
            if(page!=next || prompt!=nextPrompt || ((next!=Page::None || nextPrompt) && handGeneration[side]!=generation[side])) {
                rearm[side].Changed();
                if(side==0) stick={};
            }
            handGeneration[side]=generation[side];
        }
        page=next;
        prompt=nextPrompt;
    }

    void LostInput(notebook_controls::HandRearm (&rearm)[2]) {
        if(page==Page::None && !prompt) return;
        for(auto& hand:rearm) hand.Changed();
        stick={};
    }
};

// The retail Shop uses A to toggle a row and Y to open Checkout. Checkout
// uses Y for the actual purchase. Only Dunia changes the cart and diamonds.
template<class Hand>
inline XINPUT_GAMEPAD Pad(Navigation& nav,const Hand& left,const Hand& right) {
    XINPUT_GAMEPAD pad{};
    if(nav.page==Page::None && !nav.prompt) return pad;
    if(right.active && right.btn2) pad.wButtons=XINPUT_GAMEPAD_B;
    else if(!nav.prompt && left.active && left.menu) pad.wButtons=XINPUT_GAMEPAD_START;
    else if(!nav.prompt && left.active && (left.btn2 || (nav.page==Page::Shop && left.stickClick))) pad.wButtons=XINPUT_GAMEPAD_Y;
    else if(right.active && right.btn1) pad.wButtons=nav.page==Page::Checkout?XINPUT_GAMEPAD_Y:XINPUT_GAMEPAD_A;
    else if(nav.page==Page::Checkout && left.active && left.btn1) pad.wButtons=XINPUT_GAMEPAD_A;
    else nav.stick.Apply(pad,nav.page,left.active?left.stick.x:0,left.active?left.stick.y:0);
    return pad;
}

} // namespace fc2vr::dealer
