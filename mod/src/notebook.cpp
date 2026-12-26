// Native notebook page ABI/pattern adapted from jbebe/farcry-sdk, Unlicense:
// https://github.com/jbebe/farcry-sdk/tree/e3211ba3601854960ab3898005f519adb2fe9337/tools/FCSE/src/ui
// The FCSE concrete Game-page/private-vtable technique avoids inserting into
// Dunia's page hash table. Only our instance gets these overrides; stock pages
// and the native notebook's drawing, navigation and input ownership stay native.
//
// Each category has its own concrete page and authored Magma widgets. The
// private Back override below is necessary: the stock Back callback resolves
// its parent's type through the native page table, which does not own our pages.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <string>

#include "notebook.h"
#include "notebook_display.h"
#include "xr.h"
#include "common/binding_capture.h"
#include "gameaddr.h"
#include "common/mission_prompt.h"
#include "common/notebook_capture.h"
#include "notebook_package.h"
#include "log.h"

#include <atomic>
#include "common/controls_guide.h"
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <new>

namespace notebook {
namespace {

static_assert(sizeof(void*) == 4 && sizeof(wchar_t) == 2,
              "The notebook adapter is for the x86 MSVC game ABI");

constexpr size_t kPageSize = 0x210;
constexpr size_t kVtableSlots = 26;
constexpr size_t kSlotCount = 20;
constexpr uint32_t kOptionsRva = 0x0080e200;
constexpr uint32_t kVtableRva = 0x00e255b0;
constexpr uint8_t kOptionsPrologue[] = {0x83, 0xec, 0x40, 0x53, 0x55, 0x56, 0x57};
constexpr uint32_t kMenuClearRva = 0x001cf3f0;
constexpr uint32_t kMenuDestroyRva = 0x001cf570;
constexpr uint8_t kMenuClearPrologue[] = {0x56,0x33,0xc0,0x57,0x8b,0x79,0x14};
constexpr uint8_t kMenuDestroyPrologue[] = {0x56,0x8b,0xf1,0x8b,0x4e,0x34};

// Seven complete, position-independent bytes: sub esp,40h; push ebx; push
// ebp; push esi; push edi. PatchFn copies this prefix into its trampoline.
// The rest of this profile was checked against GOG Dunia.dll SHA-256
// 7b82f20088e5c046a99fcaed65dc8bbb8202fd622a69737be83e00686b172d53.
// Mapped RVAs originate in the pinned SDK's Steam->GOG table, then validated
// against that binary. They are GOG RVAs, not inputs to gameaddr translation.
struct Guard {
    uint32_t rva;
    uint8_t count;
    uint8_t bytes[80];
};
constexpr Guard kGuards[] = {
    {0x00ca2870,9, {0x8b,0x44,0x24,0x04,0x85,0xc0,0x57,0x8b,0xf9}},
    {0x0007ccc0,8, {0x53,0x55,0x56,0x8b,0xf1,0x8b,0x4e,0x18}},
    {kOptionsRva, 7, {0x83,0xec,0x40,0x53,0x55,0x56,0x57}},
    {0x00811c00, 7, {0x83,0xec,0x78,0x53,0x55,0x56,0x57}}, // concrete ctor
    {0x001086b0, 9, {0x51,0x56,0x8b,0xf1,0x83,0x7e,0x3c,0x00,0x57}}, // Init
    {0x00ca2920,10, {0x53,0x56,0x8b,0xd9,0x8b,0x73,0x0c,0x85,0xf6,0x57}}, // AddButton
    {0x001cf2b0, 9, {0x56,0x8b,0xf1,0x8b,0x4e,0x40,0x39,0x4e,0x3c}}, // SwitchPage
    {0x0007ce40, 9, {0x56,0x57,0x8b,0x7c,0x24,0x0c,0x57,0x8b,0xf1}}, // SetText
    {0x00ca4e80,13, {0x51,0x8b,0x44,0x24,0x20,0x8b,0x54,0x24,0x1c,0x53,0x55,0x56,0x57}}, // bool
    {0x008108a0,14, {0x8b,0x44,0x24,0x20,0x53,0x55,0x8b,0x6c,0x24,0x0c,0x56,0x57,0x8b,0xf9}}, // choice
    {0x00ca4da0,13, {0x8b,0x44,0x24,0x1c,0x53,0x56,0x8b,0x74,0x24,0x0c,0x57,0x8b,0xf9}}, // slider
    {0x00871ec0,15, {0x55,0x8b,0xec,0x83,0xe4,0xf8,0x83,0xec,0x18,0x53,0x55,0x56,0x57,0x8b,0xf9}}, // base Display
    {0x00107eb0, 4, {0x56,0x57,0x8b,0xf1}}, // base Update (followed by a relative call)
    {0x00aa0a90,15, {0x8a,0x41,0x34,0x32,0x44,0x24,0x04,0x24,0x01,0x30,0x41,0x34,0xc2,0x04,0x00}}, // visibility
    {0x00a85110,11, {0x8b,0x44,0x24,0x04,0x83,0x78,0x18,0x10,0x56,0x8b,0xf1}}, // UserData lookup
};
constexpr uint32_t kVtableTargets[kVtableSlots] = {
    0x00812690,0x007ca9d0,0x00814400,0x00ca26a0,0x00813340,0x00ca2be0,
    0x00669070,0x00ca2680,0x001083f0,0x008119e0,0x00767980,0x00ca1f00,
    0x00ca1f70,0x00ca2cd0,0x00ca2900,0x00669070,0x00ca4cd0,0x00ca29a0,
    0x00ca2a80,0x00813390,0x00813310,0x00813320,0x0080f4d0,0x0080f4d0,
    0x00811f30,0x00812050,
};

// Native Back evidence on the pinned GOG image. These bytes are read guards,
// never hook prefixes. Relative calls/jumps are invariant under image rebasing.
// 1. Private-page slot 10's stock thunk -> CMenuPage::Back, plain RET (no args).
// 2. Back checks owner +140 and parent +ec, queues its task at +8c.
// 3. The native Back input handler tail-dispatches primary vtable +28.
// 4. The queued callback calls parent slot 1, then the type-based page lookup.
// 5. That lookup finds in CGameMenu's table and stores the result in +3c.
// 6. SwitchPage hides +40, displays +3c, and never needs the table itself.
// Therefore direct parent pointers with a PRIVATE slot10 override are needed;
// leaving stock Back intact would resolve a cloned Game parent's stock type.
constexpr Guard kNavigationGuards[] = {
    {0x00767980,5, {0xe9,0xdb,0xa2,0x53,0x00}},
    {0x00ca1c60,38, {0x83,0xb9,0x40,0x01,0x00,0x00,0x00,0x74,0x1c,0x83,0xb9,0xec,0x00,0x00,0x00,0x00,0x74,0x13,0x8d,0x81,0x8c,0x00,0x00,0x00,0x50,0xc7,0x41,0x6c,0x01,0x00,0x00,0x00,0xe8,0xbb,0x61,0x46,0xff,0xc3}},
    {0x00ca1eee,14, {0x8b,0x43,0x90,0x8b,0x50,0x28,0x8d,0x4b,0x90,0x5f,0x5e,0x5b,0xff,0xe2}},
    {0x00ca1d70,59, {0x56,0x8b,0xf1,0x83,0xbe,0x40,0x01,0x00,0x00,0x00,0x74,0x75,0x8b,0x8e,0xec,0x00,0x00,0x00,0x85,0xc9,0x74,0x6b,0x8b,0x01,0x8b,0x50,0x04,0xff,0xd2,0x8b,0x48,0x04,0x8d,0x54,0x88,0x04,0x8b,0x8e,0x40,0x01,0x00,0x00,0x52,0xe8,0xb0,0xd6,0x52,0xff,0x8b,0x8e,0x40,0x01,0x00,0x00,0xe8,0x05,0xd5,0x52,0xff}},
    {0x001cf450,49, {0x8b,0x44,0x24,0x04,0x56,0x8b,0xf1,0x50,0x8d,0x4c,0x24,0x0c,0x51,0x8d,0x4e,0x04,0xe8,0x1b,0x67,0x3a,0x00,0x8b,0x44,0x24,0x08,0x3b,0x46,0x14,0x74,0x0a,0x8b,0x40,0x0c,0x89,0x46,0x3c,0x5e,0xc2,0x04,0x00,0x33,0xc0,0x89,0x46,0x3c,0x5e,0xc2,0x04,0x00}},
    {0x001cf2b0,70, {0x56,0x8b,0xf1,0x8b,0x4e,0x40,0x39,0x4e,0x3c,0x74,0x39,0x85,0xc9,0x74,0x11,0x8b,0x01,0x8b,0x50,0x0c,0xff,0xd2,0x8b,0x46,0x40,0xc7,0x40,0x20,0x00,0x00,0x00,0x00,0x8b,0x46,0x3c,0x85,0xc0,0x74,0x10,0x8b,0x4e,0x34,0x89,0x48,0x20,0x8b,0x4e,0x3c,0x8b,0x11,0x8b,0x42,0x08,0xff,0xd0,0x8b,0x4e,0x3c,0x89,0x4e,0x40,0xc7,0x46,0x3c,0x00,0x00,0x00,0x00,0x5e,0xc3}},
};

// Capture-only field/lifetime evidence; these do not gate notebook settings.
// Whole instruction prefixes for Clear and the non-deleting destructor have
// no relative instructions. Clear invalidates all page links before cleanup;
// the destructor invalidation also covers direct menu destruction.
constexpr Guard kCaptureGuards[] = {
    {0x001cf3f0,16,{0x56,0x33,0xc0,0x57,0x8b,0x79,0x14,0x89,0x41,0x38,0x89,0x41,0x40,0x89,0x41,0x3c}},
    {0x001cf570,8,{0x56,0x8b,0xf1,0x8b,0x4e,0x34,0x85,0xc9}},
    {0x001cf320,30,{0x8b,0x41,0x40,0x85,0xc0,0x74,0x16,0x83,0x78,0x6c,0x02,0x75,0x10,0x8b,0x51,0x34,0x89,0x50,0x20,0x8b,0x49,0x40,0x8b,0x01,0x8b,0x50,0x08,0xff,0xe2,0xc3}},
    {0x001cf340,31,{0x8b,0x41,0x40,0x85,0xc0,0x74,0x17,0x83,0x78,0x6c,0x02,0x74,0x11,0xc7,0x40,0x20,0x00,0x00,0x00,0x00,0x8b,0x49,0x40,0x8b,0x11,0x8b,0x42,0x0c,0xff,0xe0,0xc3}},
    {0x001087e7,7,{0xc7,0x46,0x6c,0x00,0x00,0x00,0x00}}, // Display -> active
    {0x001088d5,7,{0xc7,0x46,0x6c,0x02,0x00,0x00,0x00}}, // Hide -> closed
};

// No C++ standard library object crosses into the engine. Its MSVC narrow
// string has an allocator/proxy word and a 16-byte small-string buffer.
struct NarrowString {
    const void* proxy;
    char buffer[16];
    uint32_t size;
    uint32_t capacity;
};
static_assert(sizeof(NarrowString) == 28, "Unexpected engine string ABI");

using PageFn = void (__thiscall*)(void*);
using UpdateFn = void (__thiscall*)(void*, float);
using AddButtonFn = int (__thiscall*)(void*, const wchar_t*, char, void*);
using SetTextFn = void (__thiscall*)(void*, const wchar_t*);
using BoolFn = void* (__thiscall*)(void*, const wchar_t*, const char*, const char*,
                                  const wchar_t*, const wchar_t*, int, void*);
using ChoiceFn = void* (__thiscall*)(void*, const wchar_t*, const char*, const char*,
                                    unsigned, const wchar_t* const*, const unsigned*, int, void*);
using SliderFn = void* (__thiscall*)(void*, const wchar_t*, const char*, const char*,
                                    int, int, int, void*);
using VisibleFn = void (__thiscall*)(void*, int);
using LookupFn = char (__thiscall*)(void*, const NarrowString*, void**);

constexpr size_t kPageCount = static_cast<size_t>(Page::Count);
namespace binding=fc2vr::gameplay_bindings;
constexpr size_t kMaxControls = 14; // Native setting widgets plus Apply, Discard and a hint.
// The mapping page has action buttons and a separate help panel.
static_assert(binding::kActionCount+2<=17);
constexpr unsigned kChoiceValues[] = {0,1,2,3,4,5,6,7,8};

struct PageState;
std::atomic<int> guidePage{-1};
enum class Action { GuideNext, Open, Capture, Apply, Discard, HandFit, FitActor, Alignment, SaveAlignment, ReloadAlignment, LiveAlignment, OpenSetup, KeepSetup, Immersive, Classic, NextSetup, FinishSetup, Back };
struct Handler {
    void** table = nullptr;
    PageState* owner = nullptr;
    PageState* target = nullptr;
    Action action = Action::Open;
    binding::Action bindingAction=binding::Action::Count;
};
struct Control {
    Id id{};
    void* native = nullptr;
    int labelRow = -1;
    int displayedValue = -1;
};
struct PageState {
    Page kind = Page::Root;
    void* object = nullptr;
    void* cells[2][kSlotCount]{};
    void* note = nullptr;
    // Native choice widgets can retain the array as well as its strings.
    const wchar_t* translated[kMaxControls][std::size(kChoiceValues)]{};
    Control controls[kMaxControls]{};
    size_t count = 0;
    Values accepted{};
    Values staged{};
    notebook::Mask visibleMask = 0;
    Handler children[kPageCount - 1]{};
    Handler bindingHandlers[binding::kActionCount]{};
    int bindingRows[binding::kActionCount]{};
    binding::Capture capture{};
    bool frameLeft=false,frameRight=false,indexLayout=false;
    Handler actorButton{}, apply{}, discard{}, alignment{}, saveAlignment{}, reloadAlignment{}, liveAlignment{};
    bool showingAlignment=false, rebuild=false;
    Values returnEdits{};
    Mask returnMask{};
    fc2vr::alignment::Weapon alignmentWeapon{};
    std::array<void*,4> angles{};
    fc2vr::alignment::Sliders seededAngles{};
    wchar_t titleText[128]{};
    void* pendingPage = nullptr;
    void* resumeFitPage = nullptr;
    int actorRow = -1;
    bool ready = false;
    bool building = false;
    bool syncing = false;
    bool rowsValid = false;
};

uintptr_t g_base = 0;
std::atomic<std::uint32_t> g_magmaEngineSlot{0};
std::atomic<std::uint32_t> g_messageManagerSlot{0}, g_confirmationVtable{0};
Callbacks g_callbacks{};
std::atomic<uintptr_t> g_fitMenu{},g_fitPage{};
const wchar_t* g_fitNotice=nullptr;
PageFn g_originalOptions = nullptr;
PageFn g_originalMenuClear = nullptr, g_originalMenuDestroy = nullptr;
SRWLOCK g_captureLock = SRWLOCK_INIT;
capture::Menus g_captureMenus{};
bool g_captureReady = false;
bool g_optionsFooterReady = false;
constexpr uint32_t kPageTickRva=0x00107de0, kFooterActivateRva=0x00187990;
constexpr uint8_t kPageTickPrefix[]={0x56,0x8b,0xf1,0x83,0x7e,0x58,0x00};
constexpr uint8_t kFooterActivateGuard[]={0x56,0x8b,0xf1,0x8b,0x4e,0x04,0x85,0xc9,0x74,0x4f,
    0x8b,0x01,0x8b,0x15,0xa0,0xbf,0xe5,0x10,0x8b,0x40,0x08,0x52,0xff,0xd0,0x85,
    0xc0,0x74,0x3d,0x8b,0x10,0x8b,0xc8,0x8b,0x42,0x44,0xff,0xd0,0x84,0xc0};
PageFn g_originalPageTick=nullptr;
SRWLOCK g_optionsFooterLock=SRWLOCK_INIT;
struct OptionsFooterInput {
    uint32_t page=0;
    unsigned selected=0, pending=0;
    ULONGLONG requestedAt=0;
    bool gripArmed=false, acceptDown=false, stickArmed=false, leaving=false;
};
OptionsFooterInput g_optionsFooter;
void* g_vtable[kVtableSlots]{};
static const char* const fitActors[]={"Warren_Clyde","Andre_Hyppolite","Frank_Bilders","Hakim_Echebbi",
    "Josip_Idromeno","Marty_Alencar","Paul_Ferenc","Quarbani_Singh","Xianyong_Bai"};
static unsigned fitActor=0;
static bool fitActorChosen=false;

static const wchar_t* Text(const wchar_t* text) {
    return fc2vr::language::Translate(text, fc2vr::language::DisplayLanguage());
}

static const wchar_t* const* Choices(PageState& state, size_t row, const wchar_t* const* labels, size_t count) {
    if (fc2vr::language::DisplayLanguage() == fc2vr::language::Language::English || row >= kMaxControls || count > std::size(kChoiceValues)) return labels;
    for (size_t i = 0; i < count; ++i) state.translated[row][i] = Text(labels[i]);
    return state.translated[row];
}

static void FitActorLabel(wchar_t (&label)[64]) {
    swprintf(label,64,Text(L"Room character: %hs"),fitActors[fitActor]);
    if(auto* split=wcschr(label,L'_'))*split=L' ';
}

static unsigned LatestCampaignActor() {
    PWSTR documents=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_Documents,0,nullptr,&documents)))return 0;
    std::wstring folder=documents;
    CoTaskMemFree(documents);
    folder+=L"\\My Games\\Far Cry 2\\Saved Games\\";
    WIN32_FIND_DATAW entry{};
    HANDLE search=FindFirstFileW((folder+L"*.sav").c_str(),&entry);
    if(search==INVALID_HANDLE_VALUE)return 0;
    FILETIME newest{};
    unsigned selected=0;
    do {
        if((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || CompareFileTime(&entry.ftLastWriteTime,&newest)<=0)continue;
        HANDLE save=CreateFileW((folder+entry.cFileName).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(save==INVALID_HANDLE_VALUE)continue;
        // Stock campaign save header: world and avatar are adjacent length-prefixed names.
        uint8_t header[64]{};
        DWORD bytes=0;
        const bool read=ReadFile(save,header,sizeof header,&bytes,nullptr)!=0;
        CloseHandle(save);
        if(!read || bytes<34 || memcmp(header+20,"\x06\0\0\0world",9) || (header[29]!='1' && header[29]!='2'))continue;
        uint32_t length=0;memcpy(&length,header+30,4);
        if(length>15 || bytes<34+length)continue;
        for(unsigned i=0;i<sizeof(fitActors)/sizeof(*fitActors);++i) {
            if(strlen(fitActors[i])==length && !memcmp(header+34,fitActors[i],length)) {
                selected=i;newest=entry.ftLastWriteTime;break;
            }
        }
    } while(FindNextFileW(search,&entry));
    FindClose(search);
    return selected;
}
PageState g_pages[kPageCount]{};
bool g_installed = false;
bool g_attemptedPages = false;
bool g_ready = false;

unsigned __thiscall HandlerNoOp(Handler*, unsigned) { return 0; }
unsigned __thiscall ActivateHandler(Handler*, unsigned);
void* g_handlerTable[8] = {
    reinterpret_cast<void*>(&HandlerNoOp), reinterpret_cast<void*>(&ActivateHandler),
    reinterpret_cast<void*>(&HandlerNoOp), reinterpret_cast<void*>(&HandlerNoOp),
    reinterpret_cast<void*>(&HandlerNoOp), reinterpret_cast<void*>(&HandlerNoOp),
    reinterpret_cast<void*>(&HandlerNoOp), reinterpret_cast<void*>(&HandlerNoOp),
};

template <class T> T& At(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + offset);
}
template <class Fn> Fn Native(uint32_t rva) {
    return reinterpret_cast<Fn>(g_base + gameaddr::LocalRva(rva));
}
template <class Fn> Fn Virtual(void* object, size_t slot) {
    return reinterpret_cast<Fn>((*static_cast<void***>(object))[slot]);
}
PageState* State(void* page) {
    for (auto& state : g_pages) if (state.object == page) return &state;
    return nullptr;
}
PageState& Root() { return g_pages[static_cast<size_t>(Page::Root)]; }

bool Read(uintptr_t address, void* destination, size_t bytes) {
    SIZE_T count = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address),
                             destination, bytes, &count) && count == bytes;
}
template <size_t N> bool ValidateGuards(uintptr_t base, const Guard (&guards)[N]) {
    for (const auto& guard : guards) {
        uint8_t bytes[80]{};
        if (!Read(base + gameaddr::LocalRva(guard.rva), bytes, guard.count) ||
            !gameaddr::LocalMatch(base,guard.rva,guard.bytes,guard.count)) {
            LOG("notebook: native byte guard failed at RVA %08lX; dependent hook withheld",
                static_cast<unsigned long>(guard.rva));
            return false;
        }
    }
    return true;
}
bool ValidateProfile(uintptr_t base) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 nt{};
    if (!base || !Read(base, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < 0 || dos.e_lfanew > 0x1000 ||
        !Read(base + dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        !gameaddr::Verified()) {
        LOG("notebook: native interface layout unavailable");
        return false;
    }
    if (!ValidateGuards(base, kGuards) || !ValidateGuards(base, kNavigationGuards)) return false;
    uintptr_t table[kVtableSlots]{};
    if (!Read(base + gameaddr::LocalRva(kVtableRva), table, sizeof(table))) return false;
    for (size_t i = 0; i < kVtableSlots; ++i) {
        if (table[i] != base + gameaddr::LocalRva(kVtableTargets[i])) {
            LOG("notebook: Game-page vtable guard failed at slot %u", static_cast<unsigned>(i));
            return false;
        }
    }
    return true;
}

void SetTitle(PageState& state, const wchar_t* title = nullptr) {
    // Engine MSVC strings and our CRT strings never share ownership. The page
    // and title buffer live for the process and are outside its ownership table.
    // Short titles such as Comfort/Shadows MUST use the engine's wchar SSO form.
    title = Text(title ? title : PageTitle(state.kind));
    size_t length = 0;
    while (title[length] && length < 127) ++length;
    std::memmove(state.titleText, title, length * sizeof(wchar_t));
    state.titleText[length] = 0;
    if (length <= 7) {
        std::memcpy(static_cast<uint8_t*>(state.object) + 0xf4,
                    state.titleText, (length + 1) * sizeof(wchar_t));
        At<uint32_t>(state.object, 0x108) = 7;
    } else {
        At<const wchar_t*>(state.object, 0xf4) = state.titleText;
        At<uint32_t>(state.object, 0x108) = static_cast<uint32_t>(length);
    }
    At<uint32_t>(state.object, 0x104) = static_cast<uint32_t>(length);
    if (void* text = At<void*>(state.object, 0x10))
        Native<SetTextFn>(0x0007ce40)(text, state.titleText);
}

template <class T> void SetValue(void* control, T value) {
    Virtual<void (__thiscall*)(void*, const T*)>(control, 13)(control, &value);
}
template <class T> bool GetValue(void* control, T& out) {
    const T* value = Virtual<const T* (__thiscall*)(void*)>(control, 14)(control);
    if (!value) return false;
    out = *value;
    return true;
}
// Same list item text update used for the calibration actor. Keep the current
// focus, native handlers and scroll position intact when two labels swap.
bool SetRowLabel(PageState& state,int index,const wchar_t* label) {
    auto* list=At<void*>(state.object,0x0c);
    if(!list || index<0)return false;
    auto** rows=At<void**>(list,0x94);
    if(!rows || index>=At<void**>(list,0x98)-rows || !rows[index])return false;
    auto* row=rows[index];
    Native<void(__thiscall*)(void*,const wchar_t*,size_t)>(0x0007ccc0)(row,label,wcslen(label));
    At<short>(row,0x1c)=At<short>(row,0x1e)=At<short>(row,0x20)=-1;
    return true;
}
void RefreshNitroSliderLabels(PageState& state) {
    if (state.kind != Page::Nitro) return;
    for (size_t i = 0; i < state.count; ++i) {
        Control& slider = state.controls[i];
        if (slider.labelRow < 0) continue;
        int value = 0;
        if (!GetValue(slider.native, value) || value == slider.displayedValue) continue;
        wchar_t label[40]{};
        switch (slider.id) {
        case Id::FanPercent: std::swprintf(label, std::size(label), Text(L"Fan boat speed  +%d%%"), value); break;
        case Id::FanBurst: std::swprintf(label, std::size(label), Text(L"Fan boat duration  %d s"), value); break;
        case Id::NitroPercent: std::swprintf(label, std::size(label), Text(L"Speed increase  +%d%%"), value); break;
        case Id::NitroBurst: std::swprintf(label, std::size(label), Text(L"Burst duration  %d s"), value); break;
        case Id::NitroCooldown: std::swprintf(label, std::size(label), Text(L"Cooldown  %d s"), value); break;
        case Id::NitroSoundVolume: std::swprintf(label, std::size(label), Text(L"Sound volume  %d%%"), value); break;
        default: continue;
        }
        if (SetRowLabel(state, slider.labelRow, label)) slider.displayedValue = value;
    }
}
void BindingLabel(const PageState& state,size_t i,wchar_t (&label)[72]) {
    using I=binding::Input;
    const auto id=kBindingIds[i];
    const auto input=I(state.staged[id]);
    const bool listening=state.capture.target==binding::Action(i) &&
        (state.capture.phase==binding::Capture::Release || state.capture.phase==binding::Capture::Listen);
    const auto text=listening ? L"..." : binding::Label(input,state.frameLeft,state.frameRight,state.indexLayout);
    std::swprintf(label,std::size(label),L"%ls  -  %ls",Text(Def(id).label),Text(text));
}
void RefreshBindingLabels(PageState& state) {
    for(size_t i=0;i<binding::kActionCount;++i) if(state.visibleMask&Bit(kBindingIds[i])) {
        wchar_t label[72]{};
        BindingLabel(state,i,label);
        SetRowLabel(state,state.bindingRows[i],label);
    }
}
void UpdateCapture(PageState& state) {
    using C=binding::Capture;
    auto& capture=state.capture;
    const auto now=GetTickCount64();
    xr::HandState hands[2]{};XrPosef head{};bool valid=false;xr::InputStamp stamp{};
    const bool fresh=xr::InputSnapshot(hands,head,valid,&stamp);
    const bool leftChanged=hands[0].active && (state.frameLeft!=hands[0].frameLayout || state.indexLayout!=hands[0].indexLayout);
    const bool rightChanged=hands[1].active && state.frameRight!=hands[1].frameLayout;
    if(fresh && (leftChanged || rightChanged)) {
        if(leftChanged) {
            state.frameLeft=hands[0].frameLayout;
            state.indexLayout=hands[0].indexLayout;
        }
        if(rightChanged) state.frameRight=hands[1].frameLayout;
        RefreshBindingLabels(state);
    }
    if(!capture.Active())return;
    const auto sample=fresh?capture.Read(hands[0],hands[1],stamp):C::Sample{};
    auto previous=ReadBindings(state.staged),map=previous;
    const auto event=capture.Update(sample,now,map);
    binding::CaptureLease(now,capture.Active());
    if(event==C::Armed) SetTitle(state,L"Press a button");
    if(event==C::Conflict) SetTitle(state,L"One button at a time");
    if(event==C::Cancelled || event==C::TimedOut) {RefreshBindingLabels(state);SetTitle(state,L"Mapping canceled");}
    if(event==C::Bound || event==C::Cleared) {
        const auto action=capture.target;
        const bool swapped=map[action]!=previous[action] && binding::Assigned(previous,map[action]);
        WriteBindings(state.staged,map);
        RefreshBindingLabels(state);
        SetTitle(state,event==C::Cleared?L"Cleared - Apply to save":
            swapped?L"Swapped - Apply to save":L"Assigned - Apply to save");
    }
}
void SeedControls(PageState& state, const Values& values) {
    state.staged = values;
    if(state.kind==Page::Bindings) {RefreshBindingLabels(state);return;}
    for (size_t i = 0; i < state.count; ++i) {
        const Control& control = state.controls[i];
        const Definition& def = Def(control.id);
        const int value = values[control.id];
        if (def.kind == Kind::Toggle) SetValue(control.native, value != 0);
        else if (def.kind == Kind::Choice) SetValue(control.native, static_cast<unsigned>(value));
        else SetValue(control.native, value);
    }
    RefreshNitroSliderLabels(state);
}
bool ReadControls(PageState& state, Values& values) {
    if(state.kind==Page::Bindings) {
        Merge(values,state.staged,state.visibleMask);
        return Valid(values,state.visibleMask) && binding::Valid(ReadBindings(values));
    }
    for (size_t i = 0; i < state.count; ++i) {
        const Control& control = state.controls[i];
        // Availability normally stays fixed while the menu is open. If the
        // runtime mode changed, do not silently save an ineffective control.
        if (!g_callbacks.available(control.id)) return false;
        if (Def(control.id).kind == Kind::Toggle) {
            bool value = false; // The native bool list contains one-byte entries.
            if (!GetValue(control.native, value)) return false;
            values[control.id] = value ? 1 : 0;
        } else {
            int value = 0;
            if (!GetValue(control.native, value)) return false;
            values[control.id] = value;
        }
    }
    return Valid(values, state.visibleMask);
}
void ApplyControls(PageState& state) {
    if (!state.rowsValid || state.building || state.syncing || state.pendingPage) return;
    if (state.capture.Active()) return;
    state.syncing = true;
    // Only changes against this visit's displayed snapshot are user edits.
    // Merge those into a fresh read, preserving external hotkey changes to an
    // untouched visible control as well as hidden controls and sibling pages.
    const Values current = g_callbacks.read();
    Values shown = state.accepted;
    if (!ReadControls(state, shown)) {
        SetTitle(state, L"Settings unavailable - reopen this page");
    } else {
        const notebook::Mask dirty = Changed(state.accepted, shown, state.visibleMask);
        Values desired = current;
        Merge(desired, shown, dirty);
        if (state.kind == Page::Bindings && !fc2vr::gameplay_bindings::Valid(ReadBindings(desired))) {
            SetTitle(state, L"Bindings changed - reopen page");
        } else if (Changed(desired, current, dirty) && !g_callbacks.apply(state.kind, desired)) {
            SetTitle(state, L"Save failed - changes not applied");
            LOG("notebook: saving %s failed; staged controls retained", PageName(state.kind));
        } else {
            state.accepted = g_callbacks.read();
            SeedControls(state, state.accepted);
            SetTitle(state, L"Settings saved");
            LOG("notebook: %s settings applied", PageName(state.kind));
        }
    }
    state.syncing = false;
}
void DiscardControls(PageState& state) {
    if (!state.rowsValid || state.building || state.syncing || state.pendingPage) return;
    state.syncing = true;
    state.accepted = g_callbacks.read();
    SeedControls(state, state.accepted);
    SetTitle(state);
    state.syncing = false;
}

void HideCells(PageState& state) {
    for (auto& bank : state.cells)
        for (void* cell : bank)
            if (cell) Native<VisibleFn>(0x00aa0a90)(cell, 0);
}
void* LookupElement(void* magma,const char* binding) {
    NarrowString name{};
    const size_t length=std::strlen(binding);
    if(length>=sizeof name.buffer) return nullptr;
    name.proxy=reinterpret_cast<void*>(g_base+gameaddr::LocalRva(0x00f239d1));
    std::memcpy(name.buffer,binding,length+1);
    name.size=static_cast<uint32_t>(length);
    name.capacity=15;
    void* element=nullptr;
    return Native<LookupFn>(0x00a85110)(magma,&name,&element)?element:nullptr;
}
bool CacheCells(PageState& state) {
    void* magma = At<void*>(state.object, 0x14);
    if (!magma) return false;
    if(state.kind==Page::Root) state.note=LookupElement(magma,"FCVR_NOTE");
    const char* formats[] = {"FCSE_SLOT_%02u", "FCSE_SLIDER_%02u"};
    unsigned resolved = 0;
    for (size_t bank = 0; bank < 2; ++bank) {
        for (unsigned row = 0; row < kSlotCount; ++row) {
            char binding[16];
            std::snprintf(binding,sizeof binding,formats[bank],row+1);
            state.cells[bank][row]=LookupElement(magma,binding);
            if(state.cells[bank][row]) ++resolved;
        }
    }
    const bool complete = resolved == 2 * kSlotCount;
    LOG("notebook: %s cell bank binding %s (%u/40)", PageName(state.kind),
        complete ? "ready" : "failed", resolved);
    return complete;
}
bool BoundValue(void* control) {
    return control && At<void*>(control, 0x44) && At<void*>(control, 0x4c) &&
           At<uint32_t>(control, 0x50) != 0;
}
bool CellsDisjoint(const PageState& a, const PageState& b) {
    for (const auto& aBank : a.cells) for (void* aCell : aBank)
        for (const auto& bBank : b.cells) for (void* bCell : bBank)
            if (aCell && aCell == bCell) return false;
    return true;
}
bool BoundSlider(void* control) {
    return control && At<void*>(control, 0x48) && At<void*>(control, 0x4c);
}
bool AddControl(PageState& state, const Definition& def) {
    if (state.count >= kMaxControls) return false;
    const size_t row = state.count;
    char slot[16]{};
    const bool slider = def.kind == Kind::Slider;
    std::snprintf(slot, sizeof(slot), slider ? "FCSE_SLIDER_%02u" : "FCSE_SLOT_%02u",
                  static_cast<unsigned>(row + 1));
    constexpr const char* labels = "SETTING_LABEL_LIST";
    void* control = nullptr;
    int labelRow = -1;
    if (slider && state.kind == Page::Nitro) {
        if (auto* list = At<void*>(state.object, 0x0c)) {
            auto** first = At<void**>(list, 0x94);
            auto** end = At<void**>(list, 0x98);
            if (first && end >= first) labelRow = static_cast<int>(end - first);
            else if (!first && !end) labelRow = 0;
        }
    }
    if (slider) {
        control = Native<SliderFn>(0x00ca4da0)(state.object, Text(def.label), labels, slot,
                                            def.minimum, def.maximum, 1, nullptr);
    } else if (def.kind == Kind::Toggle) {
        control = Native<BoolFn>(0x00ca4e80)(state.object, Text(def.label), labels, slot,
                                          Text(L"ON"), Text(L"OFF"), 1, nullptr);
    } else {
        if (!def.choices || def.minimum != 0 || def.maximum < 0 ||
            unsigned(def.maximum) >= sizeof(kChoiceValues) / sizeof(kChoiceValues[0])) return false;
        control = Native<ChoiceFn>(0x008108a0)(state.object, Text(def.label), labels, slot,
            unsigned(def.maximum + 1), Choices(state, state.count, def.choices, def.maximum + 1), kChoiceValues, 1, nullptr);
    }
    if (!(slider ? BoundSlider(control) : BoundValue(control))) return false;
    state.controls[state.count++] = {def.id, control, labelRow};
    state.visibleMask |= Bit(def.id);
    return true;
}
int ActionButton(PageState& state, Handler& handler, Action action, const wchar_t* label) {
    handler={g_handlerTable,&state,nullptr,action};
    return Native<AddButtonFn>(0x00ca2920)(state.object,Text(label),1,&handler);
}
#include "notebook_setup.inl"
bool BuildAlignment(PageState& state) {
    SetTitle(state,L"Weapon alignment");
    state.alignmentWeapon={};
    state.angles={};
    if(g_callbacks.readAlignment && g_callbacks.readAlignment(state.alignmentWeapon)) {
        static constexpr const wchar_t* labels[]={L"Gun left / right",L"Gun down / up",L"Dot left / right",L"Dot down / up"};
        const auto values=fc2vr::alignment::Display(state.alignmentWeapon);
        for(size_t i=0;i<values.size();++i) {
            char slot[16];std::snprintf(slot,sizeof slot,"FCSE_SLIDER_%02u",unsigned(i+1));
            auto* slider=Native<SliderFn>(0x00ca4da0)(state.object,Text(labels[i]),"SETTING_LABEL_LIST",slot,-100,100,1,nullptr);
            if(!BoundSlider(slider)) return false;
            state.angles[i]=slider;SetValue(slider,values[i]);
            if(!GetValue(slider,state.seededAngles[i])) return false;
            Native<VisibleFn>(0x00aa0a90)(state.cells[1][i],1);
        }
        ActionButton(state,state.saveAlignment,Action::SaveAlignment,L"Save for this gun");
        ActionButton(state,state.reloadAlignment,Action::ReloadAlignment,L"Discard changes");
    } else SetTitle(state,L"Draw a gun to edit");
    ActionButton(state,state.liveAlignment,Action::LiveAlignment,L"Adjust while aiming");
    ActionButton(state,state.alignment,Action::Alignment,L"Back to weapons");
    return true;
}
void SaveAlignment(PageState& state) {
    fc2vr::alignment::Sliders values{};
    for(size_t i=0;i<values.size();++i)
        if(!state.angles[i] || !GetValue(state.angles[i],values[i])) return;
    const auto edits=fc2vr::alignment::Edits(state.alignmentWeapon,state.seededAngles,values);
    if(!g_callbacks.saveAlignment || !g_callbacks.saveAlignment(state.alignmentWeapon,edits)) {
        SetTitle(state,L"Could not save - reopen with the gun drawn");
        return;
    }
    g_callbacks.readAlignment(state.alignmentWeapon);
    state.seededAngles=values;
    SetTitle(state,L"Alignment saved for this gun");
}
void BuildRows(PageState& state) {
    state.building = true;
    state.rowsValid = false;
    state.pendingPage = nullptr;
    state.resumeFitPage=nullptr;
    state.actorRow=-1;
    state.count = 0;
    state.visibleMask = 0;
    HideCells(state);
    if(state.kind==Page::Controls)g_fitNotice=nullptr;
    if(state.kind==Page::Root && state.note)
        Native<VisibleFn>(0x00aa0a90)(state.note,g_setup.step==setup::Step::Style);
    Virtual<PageFn>(state.object, 16)(state.object);
    SetTitle(state);
    bool built = true;
    if(state.kind==Page::Root && GuidePage()>=0) {
        SetTitle(state,L"Controls Guide");
        SetupButton(state,0,Action::GuideNext,L"Next page");
    } else if(state.kind==Page::Root && g_setup.step!=setup::Step::Closed) {
        built=BuildSetup(state);
    } else if(state.showingAlignment) {
        built=BuildAlignment(state);
    } else if (state.kind == Page::Root) {
        SetupButton(state,0,Action::OpenSetup,L"Play style setup");
        for (size_t row = 0; row < kMenuPages.size(); ++row) {
            const auto i = size_t(kMenuPages[row]);
            Handler& handler = state.children[row];
            handler = {g_handlerTable, &state, &g_pages[i], Action::Open};
            Native<AddButtonFn>(0x00ca2920)(state.object, Text(PageTitle(g_pages[i].kind)), 1, &handler);
        }
    } else if(state.kind==Page::Bindings) {
        state.capture={};binding::CaptureLease(0,false);
        state.staged=state.accepted=g_callbacks.read();
        built=binding::Valid(ReadBindings(state.staged));
        for(size_t i=0;built && i<binding::kActionCount;++i) {
            if(!g_callbacks.available(kBindingIds[i])) {built=false;break;}
            wchar_t label[72]{};
            BindingLabel(state,i,label);
            auto& handler=state.bindingHandlers[i];
            state.bindingRows[i]=ActionButton(state,handler,Action::Capture,label);
            handler.bindingAction=binding::Action(i);
            state.visibleMask|=Bit(kBindingIds[i]);
        }
        if(built) {
            ActionButton(state,state.apply,Action::Apply,L"Apply changes");
            ActionButton(state,state.discard,Action::Discard,L"Discard changes");
        }
    } else if(state.kind==Page::BindingHelp) {
        ActionButton(state,state.discard,Action::Back,L"Back to VR Settings");
    } else {
        for (const Definition& def : kDefinitions) {
            if (def.page != state.kind || !g_callbacks.available(def.id)) continue;
            if (!AddControl(state, def)) { built = false; break; }
        }
        if (built) {
            state.accepted = g_callbacks.read();
            built = Valid(state.accepted, state.visibleMask);
        }
        if (built) {
            auto shown=state.accepted;
            Merge(shown,state.returnEdits,state.returnMask & state.visibleMask);state.returnMask={};
            SeedControls(state,shown);
            for (size_t i = 0; i < state.count; ++i) {
                const size_t bank = Def(state.controls[i].id).kind == Kind::Slider ? 1 : 0;
                Native<VisibleFn>(0x00aa0a90)(state.cells[bank][i], 1);
            }
            if(state.kind==Page::Controls && g_callbacks.requestHandFit) {
                ActionButton(state,state.alignment,Action::HandFit,L"Calibrate controllers");
                if(g_callbacks.titleFitContext && g_callbacks.titleFitContext()) {
                    if(!fitActorChosen)fitActor=LatestCampaignActor();
                    wchar_t label[64];FitActorLabel(label);
                    state.actorRow=ActionButton(state,state.actorButton,Action::FitActor,label);
                }
            }
            if(state.kind==Page::Weapons && g_callbacks.alignInPlay)
                ActionButton(state,state.alignment,Action::Alignment,L"Weapon alignment");
            state.apply = {g_handlerTable, &state, nullptr, Action::Apply};
            state.discard = {g_handlerTable, &state, nullptr, Action::Discard};
            if (state.count) {
                Native<AddButtonFn>(0x00ca2920)(state.object, Text(L"Apply changes"), 1, &state.apply);
                Native<AddButtonFn>(0x00ca2920)(state.object, Text(L"Discard changes"), 1, &state.discard);
            } else {
                SetTitle(state,L"No settings available here");
                ActionButton(state,state.discard,Action::Back,L"Back to VR Settings");
            }
        }
    }
    if (!built) {
        // Native ClearSettings owns failed/old controls. No unresolved value
        // array is left clickable, and the native Back route remains available.
        HideCells(state);
        Virtual<PageFn>(state.object, 16)(state.object);
        state.count = 0;
        state.visibleMask = 0;
        SetTitle(state,L"VR settings unavailable");
        LOG("notebook: %s control binding failed", PageName(state.kind));
    }
    state.rowsValid = built;
    if (void* list = At<void*>(state.object, 0x0c)) At<int>(list, 0xcc) = 0;
    At<uint8_t>(state.object, 0x1b8) = 0;
    state.building = false;
}

// These overrides are private to our page instances. Exact stack contracts:
// Display/Back/Apply/Refresh have no stack args; Update/Changed have one (RET 4).
void __thiscall Display(void* page) {
    PageState* state = State(page);
    if (state && state->ready) {state->showingAlignment=false;state->rebuild=false;state->returnMask={};BuildRows(*state);}
    At<uint32_t>(page, 0x200) = 0;
    Native<PageFn>(0x00871ec0)(page);
    if (state && state->ready)
        LOG("notebook: native %s displayed, controls=%u valid=%d", PageName(state->kind),
            static_cast<unsigned>(state->kind==Page::Bindings ? binding::kActionCount : state->count), state->rowsValid);
}
void __thiscall Back(void* page) {
    PageState* state = State(page);
    if (!state || !state->ready) return;
    if(state->kind==Page::Root && g_setup.step!=setup::Step::Closed) {
        BackFromSetup(*state);
        return;
    }
    if(state->capture.Active()) {
        if(state->capture.phase==binding::Capture::Drain)return;
        state->capture={};binding::CaptureLease(0,false);
        RefreshBindingLabels(*state);SetTitle(*state,L"Mapping canceled");return;
    }
    if(state->showingAlignment) {state->showingAlignment=false;state->rebuild=true;state->rowsValid=false;return;}
    void* parent = At<void*>(page, 0xec);
    if (!parent) return;
    if(state->kind==Page::Root) guidePage=-1;
    state->pendingPage = parent;
    state->rowsValid = false; // A later queued Apply cannot commit discarded edits.
    At<uint8_t>(page, 0x1b8) = 0;
}
void __thiscall Update(void* page, float deltaTime) {
    PageState* state = State(page);
    if(state && state->kind==Page::Controls && g_callbacks.handFitNotice) {
        if(const auto notice=g_callbacks.handFitNotice()) {g_fitNotice=notice;SetTitle(*state,notice);}
    }
    At<uint8_t>(page, 0x1b8) = 0;
    Native<UpdateFn>(0x00107eb0)(page, deltaTime);
    if (state && state->rowsValid && !state->pendingPage) RefreshNitroSliderLabels(*state);
    if(state && state->resumeFitPage) {
        // The stock single-player pause page builds PAUSE_RESUME as its first
        // row. Dispatch that action after the notebook's A handler has returned.
        void* pause=state->resumeFitPage;
        state->resumeFitPage=nullptr;
        auto* menu=At<void*>(page,0x140);
        if(menu && At<void*>(menu,0x40)==page && At<void*>(pause,0x140)==menu && !state->pendingPage) {
            At<void*>(menu,0x3c)=pause;
            Native<PageFn>(0x001cf2b0)(menu);
            if(At<void*>(menu,0x40)==pause && At<unsigned>(pause,0x16c)>0
                && At<void**>(pause,0x168) && At<void**>(pause,0x168)[0]) {
                g_callbacks.requestHandFit(false);
                Native<void(__thiscall*)(void*,int)>(0x00ca2870)(pause,0);
                LOG("controller calibration: requested native pause Resume");
            }
        }
        return;
    }
    if(state && state->rebuild) {state->rebuild=false;BuildRows(*state);Native<PageFn>(0x00871ec0)(page);return;}
    if (state && state->kind==Page::Bindings && state->ready && state->rowsValid && !state->building &&
        !state->syncing && !state->pendingPage) UpdateCapture(*state);
    // A row or Back event only queues a pointer. Change the active page after
    // native callback traversal has unwound, not while a row can still be used.
    if (!state || !state->pendingPage) return;
    void* target = state->pendingPage;
    state->pendingPage = nullptr;
    void* menu = At<void*>(page, 0x140);
    if (!menu || At<void*>(menu, 0x40) != page || At<void*>(target, 0x140) != menu) return;
    At<void*>(menu, 0x3c) = target;
    Native<PageFn>(0x001cf2b0)(menu);
}
void __thiscall OnChanged(void* page, void*) {
    PageState* state = State(page);
    if (state && state->ready && !state->building && !state->syncing) {
        if(state->kind==Page::Root && g_setup.step!=setup::Step::Closed) {
            At<uint8_t>(page,0x1b8)=0;
            return;
        }
        if(state->showingAlignment) {
            fc2vr::alignment::Sliders v{};
            bool valid=true;
            for(size_t i=0;i<v.size();++i) valid=valid && state->angles[i] && GetValue(state->angles[i],v[i]);
            if(valid) {
                v=fc2vr::alignment::Edits(state->alignmentWeapon,state->seededAngles,v);
                wchar_t title[96];
                std::swprintf(title,96,Text(L"Gun H %+.1f  V %+.1f    Dot H %+.1f  V %+.1f"),v[0]*.1,v[1]*.1,v[2]*.1,v[3]*.1);
                SetTitle(*state,title);
            }
        } else if(!state->capture.Active()) SetTitle(*state,state->kind==Page::Controls?g_fitNotice:nullptr);
    }
    At<uint8_t>(page, 0x1b8) = 0;
}
void __thiscall Apply(void* page) {
    // Stock Apply can fire on change paths. Only our explicit Apply row commits.
    At<uint8_t>(page, 0x1b8) = 0;
}
void __thiscall Refresh(void*) {
    // Display rereads accepted values; never enter the stock Game-tab ID paths.
}

bool EnsurePages(void* options) {
    if (g_attemptedPages) return g_ready;
    g_attemptedPages = true;
    std::memcpy(g_vtable, reinterpret_cast<void*>(g_base + gameaddr::LocalRva(kVtableRva)), sizeof(g_vtable));
    g_vtable[2] = reinterpret_cast<void*>(&Display);
    g_vtable[4] = reinterpret_cast<void*>(&Update);
    g_vtable[10] = reinterpret_cast<void*>(&Back);
    g_vtable[19] = reinterpret_cast<void*>(&OnChanged);
    g_vtable[20] = reinterpret_cast<void*>(&Apply);
    g_vtable[21] = reinterpret_cast<void*>(&Refresh);
    for (size_t i = 0; i < kPageCount; ++i) {
        PageState& state = g_pages[i];
        state.kind = static_cast<Page>(i);
        auto* page = new (std::nothrow) uint8_t[kPageSize]();
        if (!page) return false;
        state.object = page; // Init's Display callback can now identify this page.
        Native<PageFn>(0x00811c00)(page);
        const char* name = PageName(state.kind);
        const size_t length = std::strlen(name);
        if (length > 15) return false;
        std::memcpy(page + 0x2c, name, length + 1);
        At<uint32_t>(page, 0x3c) = static_cast<uint32_t>(length);
        At<uint32_t>(page, 0x40) = 15;
        At<void*>(page, 0x140) = At<void*>(options, 0x140);
        At<void*>(page, 0xec) = DirectOptionsPage(state.kind) ? options : Root().object;
        At<void**>(page, 0) = g_vtable;
        Native<PageFn>(0x001086b0)(page);
        if (!At<void*>(page, 0x14) || !At<void*>(page, 0x08) || !At<void*>(page, 0x0c) ||
            !At<void*>(page, 0x10) || !CacheCells(state)) {
            LOG("notebook: %s failed to bind; VR Settings entry withheld", name);
            return false;
        }
        // Each authored Magma page must be distinct, not an alias of another.
        for (size_t j = 0; j < i; ++j) {
            if (At<void*>(g_pages[j].object, 0x14) == At<void*>(page, 0x14) ||
                At<void*>(g_pages[j].object, 0x0c) == At<void*>(page, 0x0c) ||
                !CellsDisjoint(g_pages[j], state)) {
                LOG("notebook: %s shared native widgets; VR Settings entry withheld", name);
                return false;
            }
        }
        state.ready = true;
        HideCells(state);
        SetTitle(state);
    }
    g_ready = true;
    LOG("notebook: %u independent native pages initialized", static_cast<unsigned>(kPageCount));
    return true;
}

unsigned __thiscall ActivateHandler(Handler* handler, unsigned) {
    PageState& state = *handler->owner;
    if (!state.ready || !state.rowsValid || state.pendingPage || state.rebuild || state.building) return 0;
    if(state.capture.Active())return 0;
    if(handler->action==Action::GuideNext) {GuideStep(1);return 0;}
    if(handler->action==Action::Capture) {
        const auto now=GetTickCount64();
        state.capture.Start(handler->bindingAction,now);
        binding::CaptureLease(now,true);
        SetTitle(state,L"Release buttons");
        RefreshBindingLabels(state);
    } else if(handler->action==Action::OpenSetup || (state.kind==Page::Root && g_setup.step!=setup::Step::Closed)) {
        SelectSetupAction(state,handler->action);
    } else if(handler->action==Action::Back) {
        Back(state.object);
    } else if(handler->action==Action::FitActor) {
        fitActorChosen=true;
        fitActor=(fitActor+1)%(sizeof(fitActors)/sizeof(*fitActors));
        wchar_t label[64];FitActorLabel(label);
        SetRowLabel(state,state.actorRow,label);
        LOG("controller calibration: room character %s",fitActors[fitActor]);
    } else if(handler->action==Action::HandFit) {
        auto* menu=At<void*>(state.object,0x140);
        void* page=state.object;
        for(unsigned depth=0;depth<6 && page && menu && At<void*>(page,0x140)==menu;++depth,page=At<void*>(page,0xec)) {
            const auto* name=static_cast<const char*>(page)+0x2c;
            if(At<uint32_t>(page,0x40)!=15)continue;
            if(!memcmp(name,"PAUSE_MENU_PAGE",sizeof("PAUSE_MENU_PAGE"))) {
                state.resumeFitPage=page;
                SetTitle(state,L"Resuming for calibration");
                return 0;
            }
            if(!memcmp(name,"MAINMENU_PAGE",sizeof("MAINMENU_PAGE"))) {
                g_fitMenu=reinterpret_cast<uintptr_t>(menu);g_fitPage=reinterpret_cast<uintptr_t>(state.object);
                g_fitNotice=g_callbacks.requestHandFit(true);
                SetTitle(state,g_fitNotice);
                return 0;
            }
        }
        SetTitle(state,L"Open calibration from Story or the pause menu");
    } else if(handler->action==Action::Alignment) {
        if(!state.showingAlignment) {
            state.returnEdits=state.accepted;
            if(!ReadControls(state,state.returnEdits)) {SetTitle(state,L"Reopen the Weapons page");return 0;}
            state.returnMask=Changed(state.accepted,state.returnEdits,state.visibleMask);
        }
        state.showingAlignment=!state.showingAlignment;state.rebuild=true;state.rowsValid=false;
        LOG("notebook: weapon alignment page %s",state.showingAlignment?"open":"back");
    } else if(handler->action==Action::SaveAlignment) SaveAlignment(state);
    else if(handler->action==Action::ReloadAlignment) {state.rebuild=true;state.rowsValid=false;}
    else if(handler->action==Action::LiveAlignment && g_callbacks.alignInPlay)
        SetTitle(state,g_callbacks.alignInPlay()?L"Resume to align - A again cancels":L"Live alignment canceled");
    else if (handler->action == Action::Apply) ApplyControls(state);
    else if (handler->action == Action::Discard) DiscardControls(state);
    else if (handler->target && handler->target->ready) state.pendingPage = handler->target->object;
    return 0;
}

// One process-lived handler per native Options instance. Pointer reuse by a new
// game state must not suppress its entry, so no "seen Options addresses" set.
struct OptionsHandler { void** table; void* options; Page target; bool guide; };
unsigned __thiscall OptionsNoOp(OptionsHandler*, unsigned) { return 0; }
static void BindOptionsPages(void* menu,void* parent) {
    for(auto& state:g_pages) {
        At<void*>(state.object,0x140)=menu;
        At<void*>(state.object,0xec)=DirectOptionsPage(state.kind)?parent:Root().object;
        state.pendingPage=nullptr;
        state.rowsValid=false;
    }
}
static PageFn g_originalSwitch=nullptr,g_originalShow=nullptr;
static void OfferSetup(void* menu) {
    if(!g_ready || g_setup.offered || !g_callbacks.setupVersion || !g_callbacks.saveSetup) return;
    auto* page=At<void*>(menu,0x40);
    // Only the stock title notebook can offer first-run setup. Pause/load screens
    // have their own page names and use the same menu class.
    constexpr char title[]="MAINMENU_PAGE";
    if(!page || At<void*>(page,0x140)!=menu || At<uint32_t>(page,0x6c)!=0
        || At<uint32_t>(page,0x3c)!=sizeof(title)-1 || At<uint32_t>(page,0x40)!=15
        || std::memcmp(static_cast<uint8_t*>(page)+0x2c,title,sizeof title)!=0) return;
    if(!g_setup.Start(true,g_callbacks.setupVersion())) return;
    g_setupHand=g_callbacks.read()[Id::WeaponHand];
    BindOptionsPages(menu,page);
    At<void*>(menu,0x3c)=Root().object;
    LOG("notebook: opening first-run play setup from title");
    g_originalSwitch(menu);
}
static void __fastcall SwitchForSetup(void* menu,void*) {
    g_originalSwitch(menu);
    OfferSetup(menu);
}
static void __fastcall ShowForSetup(void* menu,void*) {
    g_originalShow(menu);
    OfferSetup(menu);
}
unsigned __thiscall OpenOptionsPage(OptionsHandler* handler, unsigned) {
    if (!g_ready || !handler->options) return 0;
    void* menu = At<void*>(handler->options, 0x140);
    if (!menu) return 0;
    g_setup.Close();
    guidePage=handler->guide ? 0 : -1;
    BindOptionsPages(menu,handler->options);
    At<void*>(menu,0x3c)=g_pages[size_t(handler->target)].object;
    Native<PageFn>(0x001cf2b0)(menu);
    return 0;
}
void* g_optionsHandlerTable[8] = {
    reinterpret_cast<void*>(&OptionsNoOp), reinterpret_cast<void*>(&OpenOptionsPage),
    reinterpret_cast<void*>(&OptionsNoOp), reinterpret_cast<void*>(&OptionsNoOp),
    reinterpret_cast<void*>(&OptionsNoOp), reinterpret_cast<void*>(&OptionsNoOp),
    reinterpret_cast<void*>(&OptionsNoOp), reinterpret_cast<void*>(&OptionsNoOp),
};
void (__cdecl* g_optionsExtension)(void*);

bool HasAvailableSettings(Page page) {
    for(const Definition& def:kDefinitions)
        if(def.page==page && g_callbacks.available(def.id)) return true;
    return false;
}
void __fastcall OptionsSetup(void* options, void*) {
    g_originalOptions(options);
    if (g_optionsExtension) g_optionsExtension(options);
    if (g_captureReady) {
        const auto owner = reinterpret_cast<uintptr_t>(At<void*>(options, 0x140));
        AcquireSRWLockExclusive(&g_captureLock);
        const bool added = g_captureMenus.Add(static_cast<uint32_t>(owner));
        ReleaseSRWLockExclusive(&g_captureLock);
        LOG("capture-menu-109: notebook owner %p registered=%d", reinterpret_cast<void*>(owner), added);
    }
    if (!notebook_package::Load() || !EnsurePages(options)) return;
    const auto addPage=[&](Page target,bool guide=false) {
        auto* handler=new (std::nothrow) OptionsHandler{g_optionsHandlerTable,options,target,guide};
        if(!handler) return;
        Native<AddButtonFn>(0x00ca2920)(options,guide ? L"Controls Guide" : Text(PageTitle(target)),1,handler);
        LOG("notebook: %s added to native Options page %p",guide ? "Controls Guide" : PageName(target),options);
    };
    addPage(Page::Root);
    addPage(Page::Root,true);
    for(const Page page:kDirectOptionsPages)
        if(HasAvailableSettings(page)) addPage(page);
}

uint32_t VisibleMenuOwner();

#include "notebook_pointer.inl"

struct NativeFooter {
    uint32_t page=0;
    uint32_t buttons[4]{};
    unsigned mask=0;
};

NativeFooter ReadOptionsFooter() {
    if (!g_optionsFooterReady) return {};
    const auto owner=VisibleMenuOwner();
    uint32_t page=0, widget=0, state=0, nameLength=0;
    char name[64]{};
    if (!owner || !Read(owner+0x40,&page,4) || !page ||
        !Read(page+0x14,&widget,4) || !widget ||
        capture::TopMagmaPage(g_magmaEngineSlot.load(std::memory_order_relaxed),Read)!=widget ||
        !Read(page+0x6c,&state,4) || state!=0 ||
        !Read(page+0x3c,&nameLength,4) || nameLength<19 || nameLength>=sizeof(name)) return {};
    uint32_t text=0;
    if (!Read(page+0x2c,&text,4) || !text || !Read(text,name,nameLength) ||
        std::strncmp(name,"MAINMENU_OPTION",15) || !std::strstr(name,"_PAGE") ||
        !std::strcmp(name,"MAINMENU_OPTION_PAGE")) return {};

    // CMenuPage contains its NavBar module at +10c on both retail editions.
    // The native slots run Apply, Default, Back. Controller selection runs left to right.
    uint32_t layout=0, slots[2]{};
    if (!Read(page+0x118,&layout,4) || !layout || !Read(layout+4,slots,sizeof slots) ||
        !slots[0] || slots[1]<2 || slots[1]>12) return {};
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    const unsigned stride=steam?0x54:0x3c, visible=steam?0x44:0x2c;
    const unsigned callback=steam?0x48:0x30, attached=steam?0x51:0x39;
    NativeFooter footer{};
    for (unsigned i=1;i<=3;++i) {
        const unsigned nativeSlot=4-i;
        if (nativeSlot>=slots[1]) continue;
        const uint32_t button=slots[0]+nativeSlot*stride;
        uint32_t object=0, handler=0;
        uint8_t shown=0, bound=0;
        if (Read(button+4,&object,4) && object && Read(button+callback,&handler,4) && handler &&
            Read(button+visible,&shown,1) && shown==1 && Read(button+attached,&bound,1) && bound==1) {
            footer.buttons[i]=button;
            footer.mask|=1u<<i;
        }
    }
    if (!(footer.mask&2u) || !(footer.mask&12u)) return {};
    footer.page=page;
    return footer;
}

void __fastcall PageTick(void* page,void*) {
    g_originalPageTick(page);
    if(!binding::Capturing(GetTickCount64())) DispatchPointer(page);
    AcquireSRWLockExclusive(&g_optionsFooterLock);
    auto& input=g_optionsFooter;
    const unsigned action=input.page==reinterpret_cast<uint32_t>(page) ? input.pending : 0;
    const auto requestedAt=input.requestedAt;
    if (action) input.pending=0;
    ReleaseSRWLockExclusive(&g_optionsFooterLock);
    if (!action || GetTickCount64()-requestedAt>200) return;
    const auto footer=ReadOptionsFooter();
    if (footer.page!=reinterpret_cast<uint32_t>(page) || !(footer.mask&(1u<<action))) return;
    using ActivateFn=bool (__thiscall*)(void*);
    const bool invoked=Native<ActivateFn>(kFooterActivateRva)(reinterpret_cast<void*>(footer.buttons[action]));
    LOG("notebook: options footer action %u invoked=%d",action,invoked);
}

void ForgetMenu(void* menu) {
    ResetOptionsFooter();
    if(g_ready && At<void*>(Root().object,0x140)==menu) {guidePage=-1;g_setup.Close();}
    AcquireSRWLockExclusive(&g_captureLock);
    g_captureMenus.Remove(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(menu)));
    ReleaseSRWLockExclusive(&g_captureLock);
}
void __fastcall MenuClear(void* menu, void*) {
    ForgetMenu(menu);
    g_originalMenuClear(menu);
}
void __fastcall MenuDestroy(void* menu, void*) {
    ForgetMenu(menu);
    g_originalMenuDestroy(menu);
}

} // namespace

const void* OptionsBuildSite() {
    return g_installed ? reinterpret_cast<const void*>(g_base + gameaddr::LocalRva(kOptionsRva)) : nullptr;
}

void SetOptionsExtension(void (__cdecl* append)(void*)) {
    g_optionsExtension = append;
}

bool Install(uintptr_t duniaBase, PatchFn patch, Callbacks callbacks) {
    if (g_installed) return true;
    if (!patch || !callbacks.read || !callbacks.apply || !callbacks.available ||
        !ValidateProfile(duniaBase)) return false;
    g_base = duniaBase;
    g_messageManagerSlot.store(static_cast<std::uint32_t>(
        gameaddr::LocalAddress(duniaBase,capture::kMessageManagerVa)),std::memory_order_relaxed);
    g_confirmationVtable.store(static_cast<std::uint32_t>(
        gameaddr::LocalAddress(duniaBase,capture::kConfirmationVtableVa)),std::memory_order_relaxed);
    g_magmaEngineSlot.store(static_cast<std::uint32_t>(gameaddr::LocalAddress(duniaBase,
        0x10000000u+notebook_package::kEngineSingleton)),std::memory_order_relaxed);
    g_callbacks = callbacks;
    if (!notebook_package::Install(duniaBase, patch)) {
        LOG("notebook: native package adapter unavailable; Options unchanged");
        return false;
    }
    g_installed = patch(duniaBase + gameaddr::LocalRva(kOptionsRva), kOptionsPrologue, sizeof(kOptionsPrologue),
                        reinterpret_cast<void*>(&OptionsSetup),
                        reinterpret_cast<void**>(&g_originalOptions));
    LOG("notebook: guarded native Options hook %s", g_installed ? "installed" : "failed");
    if (g_installed && ValidateGuards(duniaBase, kCaptureGuards)) {
        g_captureReady = patch(duniaBase + gameaddr::LocalRva(kMenuClearRva), kMenuClearPrologue,
            sizeof(kMenuClearPrologue), reinterpret_cast<void*>(&MenuClear),
            reinterpret_cast<void**>(&g_originalMenuClear)) &&
            patch(duniaBase + gameaddr::LocalRva(kMenuDestroyRva), kMenuDestroyPrologue,
            sizeof(kMenuDestroyPrologue), reinterpret_cast<void*>(&MenuDestroy),
            reinterpret_cast<void**>(&g_originalMenuDestroy));
    }
    if(g_captureReady && callbacks.setupVersion && callbacks.saveSetup && callbacks.setupVersion()<setup::Version) {
        // Both copied prologues end before their first relative branch.
        constexpr uint8_t change[]={0x56,0x8b,0xf1,0x8b,0x4e,0x40,0x39,0x4e,0x3c};
        constexpr uint8_t show[]={0x8b,0x41,0x40,0x85,0xc0};
        const bool switched=patch(duniaBase+gameaddr::LocalRva(0x001cf2b0),change,sizeof change,
            reinterpret_cast<void*>(&SwitchForSetup),reinterpret_cast<void**>(&g_originalSwitch));
        const bool shown=switched && patch(duniaBase+gameaddr::LocalRva(0x001cf320),show,sizeof show,
            reinterpret_cast<void*>(&ShowForSetup),reinterpret_cast<void**>(&g_originalShow));
        LOG("notebook: first-run title navigation switch=%d show=%d",switched,shown);
    }
    if (g_captureReady && gameaddr::LocalMatch(duniaBase,kFooterActivateRva,kFooterActivateGuard,sizeof kFooterActivateGuard) &&
        gameaddr::LocalMatch(duniaBase,kPageTickRva,kPageTickPrefix,sizeof kPageTickPrefix)) {
        g_optionsFooterReady=patch(duniaBase+gameaddr::LocalRva(kPageTickRva),kPageTickPrefix,sizeof kPageTickPrefix,
            reinterpret_cast<void*>(&PageTick),reinterpret_cast<void**>(&g_originalPageTick));
    }
    constexpr uint8_t move[]={0x56,0x8b,0x74,0x24,0x08,0x0f,0xb6,0x46,0x08,0x57,0x8b,0xf9};
    constexpr uint8_t button[]={0x6a,0xff,0x68,0xd8,0x1e,0xd2,0x10,0x64,0xa1,0,0,0,0,0x50,0x83,0xec};
    constexpr uint8_t cellHit[]={0x83,0xec,0x10,0x53,0x55,0x56,0x8b,0xf1,0x33,0xdb,0x39,0x5e,0x3c};
    constexpr uint8_t pageLocal[]={0x8b,0x01,0x8b,0x50,0x20,0x56,0x57,0xff,0xd2};
    constexpr uint8_t childPoint[]={0x8b,0x49,0x14,0x56,0x8b,0x74,0x24,0x08,0x8b,0x46,0x04};
    g_pointerReady=g_optionsFooterReady && gameaddr::LocalMatch(duniaBase,kMouseMove,move,sizeof move)
        && gameaddr::LocalMatch(duniaBase,kMouseDown,button,sizeof button)
        && gameaddr::LocalMatch(duniaBase,kMouseUp,button,sizeof button);
    g_pauseListReady=g_pointerReady && gameaddr::LocalMatch(duniaBase,0x00a8b450,cellHit,sizeof cellHit)
        && gameaddr::LocalMatch(duniaBase,0x00a906c0,pageLocal,sizeof pageLocal)
        && gameaddr::LocalMatch(duniaBase,0x00ac0a80,childPoint,sizeof childPoint);
    LOG("notebook: native pointer dispatch %s",g_pointerReady?"ready":"unavailable");
    LOG("notebook: options footer navigation %s",g_optionsFooterReady?"installed":"unavailable");
    LOG("capture-menu-109: native notebook observation %s", g_captureReady ? "installed" : "unavailable");
    return g_installed;
}

namespace { uint32_t VisibleMenuOwner() {
    if (!g_captureReady) return 0;
    AcquireSRWLockShared(&g_captureLock);
    const uint32_t owner = g_captureMenus.VisibleOwner([](uint32_t address, void* out, size_t count) {
        return Read(address, out, count);
    });
    ReleaseSRWLockShared(&g_captureLock);
    return owner;
}

} // namespace

int GuidePage() {return guidePage.load();}
void GuideStep(int direction) {
    constexpr int n=fc2vr::guide::count;
    int old=GuidePage();
    if(old>=0) guidePage.compare_exchange_strong(old,(old+n+direction)%n);
}

void ResetOptionsFooter() {
    if (!g_optionsFooterReady) return;
    AcquireSRWLockExclusive(&g_optionsFooterLock);
    g_optionsFooter={};
    ReleaseSRWLockExclusive(&g_optionsFooterLock);
}

bool RouteOptionsFooter(float grip,float horizontal,float vertical,bool accept,bool back) {
    if (!g_optionsFooterReady) return false;
    const auto footer=ReadOptionsFooter();
    AcquireSRWLockExclusive(&g_optionsFooterLock);
    auto& input=g_optionsFooter;
    if (input.page!=footer.page) {
        input={};
        input.page=footer.page;
        input.acceptDown=accept;
    }
    const bool gripPressed=input.gripArmed && grip>.6f;
    if (grip<.35f) input.gripArmed=true;
    if (gripPressed) input.gripArmed=false;
    const bool confirm=accept && !input.acceptDown;
    input.acceptDown=accept;
    bool consumes=false;
    if (footer.page) {
        const bool neutral=std::abs(horizontal)<.3f && std::abs(vertical)<.3f;
        if (input.leaving && neutral && !accept && !back) input.leaving=false;
        if (input.selected && !(footer.mask&(1u<<input.selected))) input.selected=1;
        if (!input.selected && gripPressed && !input.leaving) {
            input.selected=1;
            input.stickArmed=neutral;
            LOG("notebook: options footer focused mask=%u",footer.mask);
        } else if (input.selected) {
            if (back || (input.stickArmed && vertical>.65f && std::abs(horizontal)<.35f)) {
                input.selected=0;
                input.pending=0;
                input.leaving=true;
            } else if (input.stickArmed && std::abs(horizontal)>.65f && std::abs(vertical)<.35f) {
                const int direction=horizontal>0 ? 1 : -1;
                for (int next=int(input.selected)+direction;next>=1 && next<=3;next+=direction) {
                    if (footer.mask&(1u<<next)) { input.selected=unsigned(next); break; }
                }
                input.stickArmed=false;
            } else if (confirm && neutral) {
                input.pending=input.selected;
                input.requestedAt=GetTickCount64();
            }
            if (neutral) input.stickArmed=true;
        }
        consumes=input.selected || input.leaving;
    }
    ReleaseSRWLockExclusive(&g_optionsFooterLock);
    return consumes;
}

unsigned OptionsFooterSelection() {
    if (!g_optionsFooterReady) return 0;
    AcquireSRWLockShared(&g_optionsFooterLock);
    const auto page=g_optionsFooter.page;
    const auto selected=g_optionsFooter.selected;
    ReleaseSRWLockShared(&g_optionsFooterLock);
    if (!selected) return 0;
    const auto footer=ReadOptionsFooter();
    return footer.page==page && (footer.mask&(1u<<selected)) ? selected : 0;
}

void StartFitWorld(bool returnToTitle) {
    // The stock New Story page constructs CFCXGOSingleMatchNode. Its world and avatar strings are
    // copied by the engine. The title transition uses CFCXGOMainMenuNode on the same game thread.
    alignas(16) uint8_t node[0x120]{};
    using Init=void (__thiscall*)(void*,int);
    using Get=void* (__thiscall*)(void*);
    using Set=void (__thiscall*)(void*,const void*);
    using Create=void* (__thiscall*)(void*,void**);
    Native<Init>(returnToTitle?0x7063f0:0x706aa0)(node,0);
    if(!returnToTitle) {
        struct ShortString {uint32_t allocator;char text[16];uint32_t size,capacity;};
        const char* name=fitActors[fitActor];
        ShortString avatar{0,{},uint32_t(strlen(name)),15},world{0,"tmpla",5,15};
        memcpy(avatar.text,name,avatar.size);
        void* settings=Native<Get>(0x2e5bd0)(node);
        Native<Set>(0x721860)(settings,&avatar);
        Native<Set>(0xf2ad0)(settings,&world);
    }
    void* operation=nullptr;
    void* handle=Native<Create>(0xf1010)(node,&operation);
    if(operation) {
        auto* manager=Native<void*(*)()>(0x40620)();
        Native<Set>(0x41870)(manager,handle);
        Virtual<void(__thiscall*)(void*)>(operation,2)(operation);
    }
    Native<void(__thiscall*)(void*)>(returnToTitle?0xd4dd0:0x653f70)(node);
    LOG("controller calibration: native scene %s (%s)",returnToTitle?"return to title":"start Single/tmpla",fitActors[fitActor]);
}
bool FitPageVisible() {
    uintptr_t current=0;
    const auto menu=g_fitMenu.load();
    capture::Menus selected{};
    return selected.Add(menu) && selected.VisibleOwner(Read)==menu
        && Read(menu+0x40,&current,sizeof current) && current && current==g_fitPage.load();
}

bool TitlePageVisible() {
    const uint32_t owner=VisibleMenuOwner();
    uint32_t page=0,size=0;
    constexpr char title[]="MAINMENU_PAGE";
    char name[sizeof title]{};
    return owner && Read(owner+0x40,&page,sizeof page) && page
        && Read(page+0x3c,&size,sizeof size) && size==sizeof(title)-1
        && Read(page+0x2c,name,sizeof name) && !memcmp(name,title,sizeof title);
}

static bool IsSplash(uint32_t page) {
    constexpr char name[]="SPLASH_PAGE";
    char actual[sizeof name]{};
    uint32_t size=0;
    return page && Read(page+0x3c,&size,4) && size==sizeof(name)-1
        && Read(page+0x2c,actual,sizeof actual) && !memcmp(actual,name,sizeof name);
}
bool SplashOwnsInput() {return IsSplash(CurrentPointerPage());}
uint32_t PointerPage() {
    if(!g_pointerReady || binding::Capturing(GetTickCount64()))return 0;
    uint32_t page=CurrentPointerPage();
    return IsSplash(page)?0:page;
}
void SubmitPointer(uint32_t page,float u,float v,uint64_t generation,bool press) {
    AcquireSRWLockExclusive(&g_pointerLock);
    g_hover={page,u,v,GetTickCount64(),generation};
    if(!page || press || g_click.page!=page)g_click=press?g_hover:PointerSample{};
    ReleaseSRWLockExclusive(&g_pointerLock);
}

bool MenuOwnsInput() {
    return VisibleMenuOwner() != 0;
}

bool MissionPromptOwnsInput() {
    return capture::MissionPromptActive(g_messageManagerSlot.load(std::memory_order_relaxed),
        g_confirmationVtable.load(std::memory_order_relaxed),
        g_magmaEngineSlot.load(std::memory_order_relaxed),Read);
}

fc2vr::dealer::Page DealerPage() {
    return fc2vr::dealer::ReadPage(g_magmaEngineSlot.load(std::memory_order_relaxed), Read);
}

// Magma prepares the catalog before drawing the two eyes. Its shop PageInstance
// owns the list's visibility, including additive text visible through a modal.
void UpdateDealerAdvert(bool menu) {
    static uint32_t hiddenPage=0,hiddenShop=0;
    if(!menu && !hiddenPage) return;
    const auto slot=g_magmaEngineSlot.load(std::memory_order_relaxed);
    uint32_t engine=0,span[2]{},rows[64][2]{};
    if(!slot || !Read(slot,&engine,4) || !engine || !Read(engine+8,span,sizeof span)
        || !span[0] || span[1]<span[0] || span[1]-span[0]>sizeof rows || (span[1]-span[0])%8) return;
    const auto count=(span[1]-span[0])/8;
    if(count && !Read(span[0],rows,count*sizeof rows[0])) return;
    uint32_t topId=0;
    if(count && !Read(rows[count-1][0]+8,&topId,4)) return;
    constexpr uint32_t ads[]={0x1259c225,0x8b50939f,0xfc57a309,0x623336aa,0x1534063c,
        0x8c3d5786,0xfb3a6710,0x6b857a81,0x1c824a17}; // COMPUTER_ADVERT_01..09
    bool advert=menu && count>=2 && std::find(std::begin(ads),std::end(ads),topId)!=std::end(ads);
    const auto catalog=advert?rows[count-2][0]:hiddenPage;
    if(!catalog) return;
    // Restore only a still-attached instance. Discard a mask whose page was
    // destroyed on exit or load. A new shop may reuse the old address.
    bool attached=false;
    for(uint32_t i=0;i<count;++i) if(rows[i][0]==catalog) {attached=true;break;}
    uint32_t header[0x64/4]{},shop=0,element[0x38/4]{};
    if(!attached || !Read(catalog,header,sizeof header) || header[8/4]!=0xca8d256b
        || !header[0x28/4] || header[0x2c/4]-header[0x28/4]!=3*sizeof(uint32_t)
        || !Read(header[0x28/4],&shop,4) || !shop || !Read(shop,element,sizeof element)
        || element[4/4]!=catalog || element[8/4]!=0x8d8d67c6) {
        hiddenPage=hiddenShop=0;
        return;
    }
    auto* flag=reinterpret_cast<uint8_t*>(shop+0x34);
    if(IsBadWritePtr(flag,1)) return;
    if(advert) {
        if((*flag&1)!=0) {
            hiddenPage=catalog;hiddenShop=shop;
            *flag&=~1u;
        }
    } else {
        if(hiddenPage==catalog && hiddenShop==shop) *flag|=1u;
        hiddenPage=hiddenShop=0;
    }
}

bool MenuVisibleForCapture() {
    const uint32_t owner=VisibleMenuOwner();
    // Only the render thread records transitions.
    static uint32_t previous = 0;
    if (previous != owner) {
        LOG("capture-menu-109: visible notebook owner %p", reinterpret_cast<void*>(owner));
        previous = owner;
    }
    return owner != 0;
}

} // namespace notebook
