// game.h - Far Cry 2 discovery, mod install / uninstall, launch and launcher preferences.
#pragma once
#include <string>
#include <vector>
#include <utility>
#include <cstdint>
#include "runtime_selection.h"

namespace fc2 {

enum Store { StoreUnknown = 0, StoreSteam = 1, StoreGog = 2, StoreUbisoft = 3 };
enum Build { BuildUnknown = 0, BuildSteam = 1, BuildGog = 2 };

struct Game {
    std::wstring root;        // game folder (contains bin)
    std::wstring bin;         // root\bin
    Store store = StoreUnknown;
    Build build = BuildUnknown;   // from Dunia.dll's PE time stamp
    bool valid = false;       // bin\FarCry2.exe and bin\Dunia.dll present
};

inline constexpr wchar_t ProxyBackup[] = L"dinput8.dll.fc2vr-backup";
inline constexpr wchar_t SharedRuntimeLedger[] = L"fc2vr_shared_files.txt";
enum class DriverPatch { Stock, Installed, External, Recovery, Overridden, Unsupported };

inline bool SupportsUbisoft4GB(const Game& g) {
    return g.valid && g.store == StoreUbisoft && g.build == BuildSteam;
}

struct State {
    bool backup4GB = false, ready4GB = false, lastStartupLarge = false;
    std::string error4GB, lastStartup;
    DriverPatch driverPatch = DriverPatch::Unsupported;
    bool installed = false;       // verified Far Cry 2 VR proxy present
    bool foreignDinput = false;   // a dinput8.dll that isn't ours (another mod)
    bool unreadableDinput = false; // Windows couldn't read the proxy to verify ownership
    bool backupPresent = false;   // the original dinput8.dll we moved aside
    std::string layerWarning;
    bool iniExists = false;
    bool vrExe = false;           // FarCry2VR.exe present
    bool useOriginalExe = false;  // installer recorded that the copy could not be created
    bool needsElevation = false;  // the bin folder can't be written without admin rights
    bool outdated = false;        // the installed dinput8.dll is ours, but not the one this launcher carries
    std::string installedVersion;
};

struct Report {
    bool ok = true, accessDenied = false;
    std::vector<std::string> lines;   // "+ text" done, "! text" warning, "x text" failed
    bool reopenLauncher = false;
    std::vector<std::string> skippedAssets;
};

// Atomically replace a file, returning a Win32 error code on failure.
unsigned long WriteAtomic(const std::wstring& path, const void* data, size_t size);
bool SaveShortcutLauncher(const std::wstring& source, std::wstring& target);

// payload embedded in the launcher (RCDATA)
struct Blob { const void* data = nullptr; size_t size = 0; };
Blob Payload(int id);

std::vector<Game> FindGames();
Game Inspect(const std::wstring& dir);   // accepts the game folder or its bin folder
void ResetLayers(const Game& g);
State Check(const Game& g);
bool GameRunning();

Report Install(const Game& g, bool prepareUbisoft = false);
Report Uninstall(const Game& g, bool deleteIni);
// runs the operation in an elevated copy of the launcher when the folder needs admin rights
Report RunOperation(const Game& g, const char* op, bool deleteIni);
Report RunPackageInstaller(const Game& game, const std::wstring& package, bool elevate);

struct LaunchOptions {
    bool godMode = false, unlimitedAmmo = false, noJam = false;
    bool allWeapons = false, unlimitedDiamonds = false, skipIntro = true, originalExe = false;
    int coreLimit = 16;
    bool flat = false;            // this start only: the player chose to go on without VR
    vr::Preference runtime;
};
// What the big button has to do before the game can start.
struct Needs {
    bool install = false, update = false, repair = false, settings = false;
    std::vector<std::string> files;    // missing or damaged, for the repair
    std::vector<std::string> lines;    // everything found, in plain words
    bool Fix() const { return repair || settings; }
};
Needs FindNeeds(const Game& g, const State& s, const LaunchOptions& o);
enum class Ready { Go, Stop, Repair };   // Repair: the player said yes, the files have to be installed again first
// Finds what would keep VR from starting and asks once. repaired: the files were just installed again (never ask for that twice).
Ready StartupCheck(void* window, const Game& g, LaunchOptions& o, bool repaired);
bool Launch(const Game& g, const LaunchOptions& o, std::string& err);

// launcher preferences (%LOCALAPPDATA%\FarCry2VR\launcher.ini)
std::wstring PrefsDir();
std::wstring LauncherDataDir(); // shared by both editions
bool UseGameProfile(const Game& g); // explicit --game: isolated preferences/log; seeds existing launch preferences once
std::wstring GetPref(const wchar_t* section, const wchar_t* key, const wchar_t* def);
void SetPref(const wchar_t* section, const wchar_t* key, const std::wstring& value);

// the mod's ini in the game's bin folder
std::wstring IniPath(const Game& g);
std::wstring IniGet(const Game& g, const wchar_t* key, const wchar_t* def);
bool SetJackalEnabled(const Game& g, bool enabled, std::string& error);
bool UseLighterJackalSettings(const Game& g, std::string& error);
bool SaveIniSettings(const Game& g, const std::vector<std::pair<std::string,std::string>>& edits, std::string& error);

std::string Narrow(const std::wstring& w);
std::string SystemReport();   // sysreport.cpp: extended system report for the log zip
std::wstring Widen(const std::string& s);
void Log(const char* fmt, ...);
extern const char* kModVersion;

// Help: collects the logs into a zip on the desktop; returns its path (empty on failure)
std::wstring CollectLogs(const Game& g, std::string& err);
} // namespace fc2
