#pragma once
#include <windows.h>

namespace outpost_content {
// Configure during native startup. SetEnabled runs in ordinary gameplay context.
void Configure(HMODULE engine);
void SetEnabled(bool enabled);
// Uses a nonblocking Windows change notification after verification.
bool Verified();
enum class Verification { Pending, Verified, Unavailable };
Verification Status();
}
