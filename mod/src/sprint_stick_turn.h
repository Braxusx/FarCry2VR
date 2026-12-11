#pragma once
#include <windows.h>

namespace sprint_stick_turn {
using Owned = bool (*)(const void* pawn,float horizontal);
bool Install(HMODULE engine,Owned ownsTurn);
}
