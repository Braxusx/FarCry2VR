#include "gameaddr.h"
#include "log.h"
#include <windows.h>
#include <wincrypt.h>
#include <cstring>
#include "common/local_profile.h"

namespace gameaddr {
#include "gogmap.inc"
static volatile LONG g_build = -1;

int Detect() {
    if (g_build >= 0) return g_build;
    HMODULE m = GetModuleHandleA("Dunia.dll");
    if (!m) return Unknown;                       // not loaded yet: decide later
    const uint8_t* b = (const uint8_t*)m;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    DWORD ts = nt->FileHeader.TimeDateStamp, sz = nt->OptionalHeader.SizeOfImage;
    int v = ts == 0x4AAE9636 ? Steam : ts == 0x49FB4BF6 ? GOG : Unknown;
    if (v == Unknown) v = sz == 0x019E8000 ? Steam : sz == 0x0192A000 ? GOG : Unknown;   // fallback: image size
    InterlockedExchange(&g_build, v);
    LOG("Dunia.dll build: %s (timestamp %08x, image size %08x)%s", Name(), (unsigned)ts, (unsigned)sz,
        v == Unknown ? " - unknown version, using Steam addresses; patches check their bytes and skip on mismatch" : "");
    return v;
}
const char* Name() { return g_build == Steam ? "Steam" : g_build == GOG ? "GOG" : "unknown"; }

uint32_t Xlate(uint32_t va) {
    int b = g_build >= 0 ? (int)g_build : Detect();
    if (b != GOG) return va;
    int lo = 0, hi = (int)(sizeof kGogMap / sizeof kGogMap[0]) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (kGogMap[mid][0] == va) return kGogMap[mid][1];
        if (kGogMap[mid][0] < va) lo = mid + 1; else hi = mid - 1;
    }
    static uint32_t logged[32]; static int nl = 0;
    bool seen = false; for (int i = 0; i < nl; ++i) seen |= logged[i] == va;
    if (!seen && nl < 32) { logged[nl++] = va; LOG("GOG: no address for Steam %08x", (unsigned)va); }
    return 0;
}

static bool VerifyLocalImage() {
    wchar_t path[MAX_PATH];
    HMODULE module = GetModuleHandleW(L"Dunia.dll");
    const DWORD length=module?GetModuleFileNameW(module,path,MAX_PATH):0;
    if (!length || length>=MAX_PATH) return false;
    HANDLE file = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    HCRYPTPROV provider = 0; HCRYPTHASH hash = 0;
    bool ok = CryptAcquireContextW(&provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT)
        && CryptCreateHash(provider,CALG_SHA_256,0,0,&hash);
    BYTE buffer[16384]; DWORD count = 0;
    while (ok) {
        if (!ReadFile(file,buffer,sizeof buffer,&count,nullptr)) { ok=false; break; }
        if (!count) break;
        ok = CryptHashData(hash,buffer,count,0) != FALSE;
    }
    BYTE digest[32]{}; DWORD size=sizeof digest;
    if (ok) ok=CryptGetHashParam(hash,HP_HASHVAL,digest,&size,0) && size==sizeof digest;
    constexpr BYTE expected[]={0x63,0x53,0x93,0x6a,0x54,0xaa,0x84,0x13,0x50,0xbb,0x30,0xff,0x00,0x57,0x27,0x85,0x9c,0xde,0xf1,0xaa,0x10,0xc2,0x09,0x20,0x9b,0x22,0x0b,0x39,0x9e,0x86,0x27,0x65};
    // GOG's mapped character vtable 10DEAAE8 uses Set/GetOrientation at
    // 10536430/10536480 (thiscall, one pointer, ret 4), the same interface
    // already used by native snap turning. Unknown images remain disabled.
    constexpr BYTE gog[]={0x7b,0x82,0xf2,0x00,0x88,0xe5,0xc0,0x46,0xa9,0x9f,0xca,0xed,0x65,0xdc,0x8b,0xbb,0x82,0x02,0xfd,0x62,0x2a,0x69,0x73,0x7b,0xe8,0x3e,0x00,0x68,0x6b,0x17,0x2d,0x53};
    ok=ok && ((Detect()==Steam && memcmp(digest,expected,sizeof digest)==0) || (Detect()==GOG && memcmp(digest,gog,sizeof digest)==0));
    if(hash)CryptDestroyHash(hash);if(provider)CryptReleaseContext(provider,0);CloseHandle(file);
    return ok;
}
static INIT_ONCE g_localOnce=INIT_ONCE_STATIC_INIT;
static volatile LONG g_localVerified=-1;
static BOOL CALLBACK VerifyOnce(PINIT_ONCE,void*,void**) {
    InterlockedExchange(&g_localVerified,VerifyLocalImage()?1:0);
    LOG("parity-115: exact %s local native profile verified=%d",Name(),g_localVerified);
    return TRUE;
}
bool Verified() {
    const LONG cached=InterlockedCompareExchange(&g_localVerified,-1,-1);
    if(cached>=0) return cached!=0;
    if(!GetModuleHandleW(L"Dunia.dll")) return false;
    InitOnceExecuteOnce(&g_localOnce,VerifyOnce,nullptr,nullptr);
    return g_localVerified==1;
}
static fc2vr::native_profile::Build LocalBuild() {
    using B=fc2vr::native_profile::Build;
    return !Verified() ? B::Unknown : Detect()==Steam ? B::Steam : B::GOG;
}
uint32_t LocalRva(uint32_t gog) { return fc2vr::native_profile::Rva(LocalBuild(),gog); }
uintptr_t LocalAddress(uintptr_t base,uint32_t va) {
    if(va<0x10000000u || !base) return 0;
    const uint32_t rva=LocalRva(va-0x10000000u);
    return rva && base<=UINTPTR_MAX-rva ? base+rva : 0;
}
bool LocalExpected(uintptr_t base,uint32_t rva,const uint8_t* original,unsigned size,uint8_t* out) {
    return fc2vr::native_profile::Expected(LocalBuild(),uint32_t(base),rva,original,size,out);
}
bool LocalMatch(uintptr_t base,uint32_t rva,const uint8_t* original,unsigned size) {
    uint8_t expected[128],actual[128];SIZE_T read=0;
    const uintptr_t address=LocalAddress(base,0x10000000u+rva);
    return size<=sizeof(expected) && address && LocalExpected(base,rva,original,size,expected)
        && ReadProcessMemory(GetCurrentProcess(),(const void*)address,actual,size,&read)
        && read==size && std::memcmp(actual,expected,size)==0;
}
}
