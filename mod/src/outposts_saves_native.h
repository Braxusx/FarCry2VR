#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace outposts_saves_native {
struct Callbacks {
    void (*capture)(uintptr_t file)=nullptr;
    // A null path/false result retires the pending snapshot when a worker's
    // path or outcome cannot be validated. Never attach that snapshot.
    void (*completed)(uintptr_t file,const char* fullPath,bool success)=nullptr;
    // Null invalidates the previous branch before an unidentifiable load.
    uint64_t (*loading)(const char* fullPath)=nullptr;
    // A true result means the native world transition was accepted/queued.
    // It is not a notification that the new world has finished loading.
    void (*loadResult)(uint64_t token,bool accepted)=nullptr;
    void (*newGame)()=nullptr;
    bool (*observing)()=nullptr; // Skip native save inspection while the option is off.
};
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
// Install before gameplay. Callbacks run synchronously, may run on native I/O
// threads, must not throw, and must not write native objects or save files.
// Path pointers are borrowed only for the duration of the callback.
bool Install(HMODULE,const Callbacks&,PatchFn);
bool Ready();
// Recheck after fingerprinting and before associating a snapshot with the saved bytes.
bool WriteIsUncontested();
}
