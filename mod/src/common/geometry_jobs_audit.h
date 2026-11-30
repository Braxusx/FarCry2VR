#pragma once
#include <cstdint>
namespace fc2vr::geometry_jobs {
// Full-body guards from tools/audit_geometry_jobs.py, pinned GOG/Steam images.
struct Routine { uint32_t gog,steam,size,constant; uint64_t gogHash,steamHash; };
constexpr Routine kRoutines[]={
    {0x365e40,0x373f80,514,0,0x87f428f1faa9c42dULL,0x87f428f1faa9c42dULL}, // classifier
    {0x365600,0x373550,684,0x8,0xb94d0b7d7bbb06a3ULL,0x738db6e556959515ULL}, // refine
    {0x3658b0,0x373800,74,0,0x6881bff7f18d11c7ULL,0x6881bff7f18d11c7ULL}, // boxes
    {0x365b70,0x373b40,171,0x24,0xa640a11fe1976f9aULL,0xc0962a2483387dfcULL}, // clipBox
    {0x366050,0x374190,101,0,0x96349c8fda0e87c9ULL,0xf5b9816cf880e9dfULL}, // sphereGroups
    {0x47b930,0x4894c0,544,0,0x4a9139a0c2366724ULL,0x56a680aa2fbcd90aULL}, // jobA
    {0x47bb50,0x4896e0,662,0,0x4bf05b282f98d3ecULL,0x55c215609b800247ULL}, // jobB
};
} // namespace fc2vr::geometry_jobs
