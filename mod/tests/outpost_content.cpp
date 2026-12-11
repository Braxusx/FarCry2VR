#include "outpost_content.h"
#include <atomic>
#include <cassert>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <cwchar>

std::atomic<bool> rejected{false};
void LogWrite(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char message[512]{};
    std::vsnprintf(message, sizeof message, fmt, args);
    if (std::strstr(message,"unverified; native respawns retained")) rejected.store(true);
    std::fputs(message,stdout);
    va_end(args);
    std::puts("");
}
volatile bool g_diagLog = false;
namespace fs = std::filesystem;

bool WaitVerified(unsigned timeout) {
    const auto start = GetTickCount64();
    while (!outpost_content::Verified() && GetTickCount64() - start < timeout) Sleep(10);
    return outpost_content::Verified();
}
void WaitRejected() {
    const auto start = GetTickCount64();
    while (!rejected.load() && GetTickCount64() - start < 120000) Sleep(10);
    assert(rejected.load() && !outpost_content::Verified());
}
int wmain(int argc, wchar_t** argv) {
    assert(argc == 2 || argc == 3);
    const auto dll = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    assert(dll);
    outpost_content::Configure(dll);
    assert(!outpost_content::Verified());
    outpost_content::SetEnabled(true);
    if (argc == 3 && !std::wcscmp(argv[2], L"--unsupported")) {
        WaitRejected();
    } else {
        assert(WaitVerified(120000));
        if (argc == 3) {
            // Only an explicitly supplied disposable fixture directory can be changed.
            const fs::path fixture = fs::path(argv[1]).parent_path().parent_path();
            assert(!std::wcscmp(argv[2], L"--private-fixture"));
            assert(fixture.filename() == L"outpost-content-fixture");
            const auto extra = fixture / L"Data_Win32" / L"unverified-outpost-test.xml";
            const HANDLE file = CreateFileW(extra.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            assert(file != INVALID_HANDLE_VALUE);
            CloseHandle(file);
            const auto now = GetTickCount64();
            while (outpost_content::Verified() && GetTickCount64() - now < 2000) Sleep(1);
            assert(!outpost_content::Verified());
            outpost_content::SetEnabled(false);
            outpost_content::SetEnabled(true);
            WaitRejected();
            assert(DeleteFileW(extra.c_str()));
        }
    }
    outpost_content::SetEnabled(false);
    assert(!outpost_content::Verified());
    std::puts("Campaign-content option, verification and stock fallback checks passed.");
}
