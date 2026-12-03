#pragma once
// Which Dunia.dll build is loaded, and translation of upstream engine addresses. Upstream addresses are
// the Steam build's (Dunia.dll TimeDateStamp 0x4AAE9636, Sep 2009) virtual address at the preferred base 0x10000000.
// On the GOG build (0x49FB4BF6, May 2009) the same functions/data sit elsewhere; Xlate maps them through a table that
// was built offline by matching code bytes (relocations and branch displacements wildcarded) between the two DLLs.
// Local GOG-authored adapters instead use the explicit, exact-image-gated Local* API below.
#include <cstdint>
namespace gameaddr {
enum Build { Unknown = 0, Steam = 1, GOG = 2 };
int Detect();                        // identifies the mapped Dunia interfaces; returns Build
const char* Name();
uint32_t Xlate(uint32_t steamVa);    // Steam VA -> this build's VA (preferred base); unmapped on GOG -> 0 (logged)
bool Verified();                    // Cached native layout match for local adapters
uint32_t LocalRva(uint32_t gogRva); // Audited GOG-local seam -> selected image RVA; missing -> 0
uintptr_t LocalAddress(uintptr_t base,uint32_t gogVa);
bool LocalExpected(uintptr_t base,uint32_t gogRva,const uint8_t* original,unsigned size,uint8_t* out);
bool LocalMatch(uintptr_t base,uint32_t gogRva,const uint8_t* original,unsigned size);
}
