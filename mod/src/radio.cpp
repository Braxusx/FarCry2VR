// Vehicle radio (see radio.h). The input side (Update) runs on the controls poll and only
// stores atomics; the audio thread owns the library, decoder and output device.
#include "radio.h"
#include "radio_archives.h"
#include "log.h"
#include "common/radio_dial.h"
#include "common/radio_exterior.h"
#include "common/radio_spatial.h"
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <shobjidl.h>
#include <propsys.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <cwctype>
#include <vector>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

namespace radio {
namespace {
// Declared here so the build needs no extra import library for them.
const GUID kClsidEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const GUID kIidEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const GUID kIidAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID kIidRenderClient = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

// Media Foundation is loaded at run time: Windows "N" editions without the Media Feature Pack
// have no mfplat.dll, and a static import would stop the whole mod from loading there.
struct MediaFoundation {
    HRESULT (WINAPI* startup)(ULONG, DWORD) = nullptr;
    HRESULT (WINAPI* shutdown)() = nullptr;
    HRESULT (WINAPI* createType)(IMFMediaType**) = nullptr;
    HRESULT (WINAPI* createReader)(LPCWSTR, IMFAttributes*, IMFSourceReader**) = nullptr;
    bool Load() {
        HMODULE plat = LoadLibraryW(L"mfplat.dll"), rw = LoadLibraryW(L"mfreadwrite.dll");
        if (!plat || !rw) return false;
        startup = reinterpret_cast<decltype(startup)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFStartup")));
        shutdown = reinterpret_cast<decltype(shutdown)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFShutdown")));
        createType = reinterpret_cast<decltype(createType)>(reinterpret_cast<void*>(GetProcAddress(plat, "MFCreateMediaType")));
        createReader = reinterpret_cast<decltype(createReader)>(reinterpret_cast<void*>(GetProcAddress(rw, "MFCreateSourceReaderFromURL")));
        return startup && shutdown && createType && createReader;
    }
} g_mf;


std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
std::wstring Leaf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring MusicTitle(const std::wstring& path) {
    // PKEY_Title, queried on the audio thread only when opening a new song.
    static constexpr PROPERTYKEY titleKey{{0xF29F85E0,0x4FF9,0x1068,
        {0xAB,0x91,0x08,0x00,0x2B,0x27,0xB3,0xD9}},2};
    IPropertyStore* properties=nullptr;
    std::wstring title;
    if(SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(),nullptr,GPS_DEFAULT,
                                                    IID_PPV_ARGS(&properties)))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if(SUCCEEDED(properties->GetValue(titleKey,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
            title=value.pwszVal;
        PropVariantClear(&value);
        properties->Release();
    }
    if(title.find_first_not_of(L" \t\r\n")==std::wstring::npos) {
        title=Leaf(path);
        const auto extension=title.find_last_of(L'.');
        if(extension!=std::wstring::npos)title.resize(extension);
    }
    for(auto& character:title)if(character==L'\r' || character==L'\n' || character==L'\t')character=L' ';
    return title;
}

// ---- library: every music file under Radio (subfolders too), in name order ---------------
bool Music(const std::wstring& name) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = name.substr(dot);
    for (auto& c : ext) c = wchar_t(towlower(c));
    static const wchar_t* const kinds[] = {L".mp3", L".m4a", L".aac", L".flac", L".wav", L".alac"};
    for (auto k : kinds) if (ext == k) return true;
    return false;
}
void Collect(const std::wstring& dir, std::vector<std::wstring>& out, bool recurse, int depth = 0) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (recurse && depth < 4) Collect(dir + L"\\" + name, out, true, depth + 1);
        } else if (Music(name)) out.push_back(dir + L"\\" + name);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}
std::vector<std::wstring> Scan(const std::wstring& root) {
    std::vector<std::wstring> files;
    Collect(root, files, true);
    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return files;
}

// ---- output: shared-mode WASAPI, float stereo at the track's own rate -----------------
struct Output {
    IMMDeviceEnumerator* devices = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    UINT32 frames = 0, rate = 0;
    bool running = false;
    bool Open(UINT32 r) {
        Close();
        if (!devices && FAILED(CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, (void**)&devices))) return false;
        IMMDevice* device = nullptr;
        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return false;
        HRESULT hr = device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, (void**)&client);
        device->Release();
        if (FAILED(hr)) { client = nullptr; return false; }
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; wf.nChannels = 2; wf.nSamplesPerSec = r;
        wf.wBitsPerSample = 32; wf.nBlockAlign = 8; wf.nAvgBytesPerSec = r * 8;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, &wf, nullptr);
        if (FAILED(hr) || FAILED(client->GetBufferSize(&frames))
            || FAILED(client->GetService(kIidRenderClient, (void**)&render))) {
            LOG("radio: audio output could not be opened at %u Hz (0x%08lx)", r, (unsigned long)hr);
            Close();
            return false;
        }
        rate = r;
        return true;
    }
    void Close() {
        if (client && running) client->Stop();
        running = false;
        Release(render); Release(client);
        frames = rate = 0;
    }
    int Space() {
        UINT32 padding = 0;
        if (!client || FAILED(client->GetCurrentPadding(&padding))) return -1;
        return int(frames - padding);
    }
    float previousVolume=-1.f;
    fc2vr::radio::SpatialMix spatial;
    bool Write(const float* data, UINT32 n, float volume,bool outside,fc2vr::radio::Direction direction) {
        BYTE* p = nullptr;
        if (FAILED(render->GetBuffer(n, &p))) return false;
        float* out = reinterpret_cast<float*>(p);
        // Interpolate gain per stereo frame to avoid clicks between position samples.
        if(previousVolume<0) previousVolume=volume;
        spatial.Render(out,data,n,rate,outside,direction,previousVolume,volume);
        previousVolume=volume;
        return SUCCEEDED(render->ReleaseBuffer(n, 0));
    }
    void Pause() { if (client && running) { client->Stop(); running = false; } }
    void Flush() { if (client) { Pause(); client->Reset(); } spatial={}; }
};

// ---- decoder: Media Foundation source reader, any channel layout to stereo float ----------
struct Decoder {
    IMFSourceReader* reader = nullptr;
    const ArchivedAnnouncement* archived = nullptr;
    UINT32 rate = 0, channels = 0;
    LONGLONG duration = 0, start = 0;
    uint64_t frames = 0;
    std::vector<float> buffer;
    size_t at = 0;
    bool eof = false, cleanEnd = false;
    void Close() {
        Release(reader);
        archived = nullptr;
        buffer.clear(); at = 0; eof = cleanEnd = false; frames = 0; rate = channels = 0; duration = start = 0;
    }
    LONGLONG Position() const { return rate ? start + LONGLONG(frames * 10000000ull / rate) : start; }
    // from < 0: start at that fraction of the track (-0.7 = somewhere in the first 70%, chosen by the caller)
    bool Open(const std::wstring& path, LONGLONG from, float fraction = -1.f) {
        Close();
        if (FAILED(g_mf.createReader(path.c_str(), nullptr, &reader))) { reader = nullptr; return false; }
        reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        if (FAILED(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE))) { Close(); return false; }
        IMFMediaType* type = nullptr;
        if (FAILED(g_mf.createType(&type))) { Close(); return false; }
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        HRESULT hr = reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, type);
        type->Release();
        IMFMediaType* current = nullptr;
        if (FAILED(hr) || FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &current))) { Close(); return false; }
        current->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        current->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        current->Release();
        if (!channels || !rate) { Close(); return false; }
        PROPVARIANT value; PropVariantInit(&value);
        if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &value))
            && value.vt == VT_UI8) duration = LONGLONG(value.uhVal.QuadPart);
        PropVariantClear(&value);
        if (fraction >= 0.f && duration > 0) from = LONGLONG(double(duration) * fraction);
        if (from > 0 && (duration <= 0 || from < duration - 20000000)) {
            PROPVARIANT seek; PropVariantInit(&seek);
            seek.vt = VT_I8; seek.hVal.QuadPart = from;
            if (SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, seek))) start = from;
        }
        return true;
    }
    void Open(const ArchivedAnnouncement& clip) {
        Close();
        archived = &clip;
        rate = clip.rate;
        channels = 1;
    }
    bool Pull() {
        for (int empty = 0; empty < 64; ++empty) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &sample))) {
                Release(sample);
                return false;
            }
            if (flags & MF_SOURCE_READERF_ERROR) { Release(sample); return false; }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) eof = cleanEnd = true;
            if (sample) {
                IMFMediaBuffer* media = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&media))) {
                    BYTE* p = nullptr; DWORD length = 0;
                    if (SUCCEEDED(media->Lock(&p, nullptr, &length))) {
                        const float* f = reinterpret_cast<const float*>(p);
                        const size_t count = length / sizeof(float) / channels;
                        buffer.reserve(buffer.size() + count * 2);
                        for (size_t i = 0; i < count; ++i) {
                            const float* s = f + i * channels;
                            float l = s[0], r = channels > 1 ? s[1] : s[0];
                            if (channels > 2) { l += .7071f * s[2]; r += .7071f * s[2]; } // front centre into both
                            buffer.push_back(l); buffer.push_back(r);
                        }
                        media->Unlock();
                    }
                    media->Release();
                }
                sample->Release();
            }
            if (!buffer.empty() || eof) return !buffer.empty();
        }
        return false;
    }
    UINT32 Read(float* out, UINT32 n) {
        if(archived) {
            const auto& samples=archived->mono;
            const auto position=static_cast<size_t>(frames);
            const auto take=static_cast<UINT32>(std::min<size_t>(n,samples.size()-position));
            for(UINT32 i=0;i<take;++i)
                out[i*2]=out[i*2+1]=float(samples[position+i])/32768.f;
            frames+=take;
            cleanEnd=frames==samples.size();
            return take;
        }
        UINT32 done = 0;
        while (done < n) {
            if (at >= buffer.size()) {
                buffer.clear(); at = 0;
                if (eof || !reader) break;
                if (!Pull()) { eof = true; break; }
                continue;
            }
            const UINT32 take = UINT32(std::min<size_t>((buffer.size() - at) / 2, size_t(n - done)));
            memcpy(out + size_t(done) * 2, buffer.data() + at, size_t(take) * 2 * sizeof(float));
            at += size_t(take) * 2; done += take;
        }
        frames += done;
        return done;
    }
};

// ---- shared state --------------------------------------------------------------------
Settings g_settings;
std::wstring g_root, g_bin, g_announcementRoot;
std::atomic<int> g_count{-1};
SRWLOCK g_titleLock=SRWLOCK_INIT;
std::wstring g_title;
void PublishTitle(std::wstring title) {
    AcquireSRWLockExclusive(&g_titleLock);
    g_title.swap(title);
    ReleaseSRWLockExclusive(&g_titleLock);
}

// Keep the reset even when opposite requests cancel before the audio poll.
struct TrackChange { int steps = 0; bool requested = false; };
SRWLOCK g_trackChangeLock = SRWLOCK_INIT;
TrackChange g_trackChange;
void RequestTrackChange(int step) {
    AcquireSRWLockExclusive(&g_trackChangeLock);
    g_trackChange.steps += step;
    g_trackChange.requested = true;
    ReleaseSRWLockExclusive(&g_trackChangeLock);
}
TrackChange TakeTrackChange() {
    AcquireSRWLockExclusive(&g_trackChangeLock);
    const TrackChange change = g_trackChange;
    g_trackChange = {};
    ReleaseSRWLockExclusive(&g_trackChangeLock);
    return change;
}
std::atomic<bool> g_power{false}, g_quit{false}, g_claimed{false};
enum class Playback { Silent, Paused, Cabin, Exterior };
std::atomic<Playback> g_playback{Playback::Silent};
std::atomic<bool> g_controlsEnabled{true}, g_rearmStick{false};
std::atomic<float> g_volume{.6f};
std::atomic<bool> g_afterExit{false};
std::atomic<float> g_exteriorGain{0};
SRWLOCK g_sourceLock=SRWLOCK_INIT;
fc2vr::radio::Point g_car{};
std::atomic<float> g_pan{0},g_rear{0};
std::atomic<uint64_t> g_listenerTick{0};
std::atomic<uint64_t> g_sourceTick{0};
fc2vr::radio::ExteriorRoute g_route;
std::atomic<bool> g_musicPriority{false};
std::atomic<bool> g_nativeMusicWaiting{false};
std::atomic<uint64_t> g_lastUpdate{0};   // the game stopped polling input (alt-tab, freeze): fall silent
bool g_started = false;
// input-thread state
fc2vr::radio::Gestures g_gestures;
fc2vr::radio::Presence g_presence;

DWORD WINAPI Run(LPVOID) {
    const auto tracks=Scan(g_root);
    if(tracks.empty()) {
        g_count.store(0);
        LOG("radio: no music found in %s", Utf8(g_root).c_str());
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf = g_mf.Load() && SUCCEEDED(g_mf.startup(MF_VERSION, MFSTARTUP_LITE));
    if(!mf) {
        LOG("radio: Windows Media Foundation unavailable");
        CoUninitialize();
        return 0;
    }
    g_count.store(int(tracks.size()));
    LOG("radio: %u tracks in %s",unsigned(tracks.size()),Utf8(g_root).c_str());

    std::vector<ArchivedAnnouncement> gameAnnouncements;
    std::vector<std::wstring> extraAnnouncements;
    if (!g_settings.announceEvery) {
        LOG("radio: announcements disabled by configuration");
    } else {
        try {
            gameAnnouncements = LoadGameAnnouncements(g_bin);
        } catch (const std::exception& error) {
            LOG("radio: game announcements unavailable: %s", error.what());
        }
        // The optional player folder sits outside the recursive music scan.
        Collect(g_announcementRoot, extraAnnouncements, false);
        std::sort(extraAnnouncements.begin(), extraAnnouncements.end());
        LOG("radio: %u optional announcement files in %s", unsigned(extraAnnouncements.size()),
            Utf8(g_announcementRoot).c_str());
    }
    const size_t announcementCount=gameAnnouncements.size()+extraAnnouncements.size();
    const int count = int(tracks.size());
    Output out;
    Decoder dec;
    int index = 0;            // the current track
    bool loaded = false, draining = false, interrupted = false;
    bool announcementPlaying = false;
    unsigned completedTracks = 0;
    size_t announcementIndex = 0;
    ULONGLONG outputRetry = 0;
    std::vector<float> mix(4096 * 2);
    // Opens tracks[index], or the next playable one; false when none can be played.
    auto open = [&]() -> bool {
        for (int tries = 0; tries < count; ++tries) {
            if (dec.Open(tracks[size_t(index)], 0)) {
                PublishTitle(MusicTitle(tracks[size_t(index)]));
                LOG("radio: track %d of %d - %s", index + 1, count, Utf8(Leaf(tracks[size_t(index)])).c_str());
                return true;
            }
            LOG("radio: cannot play %s", Utf8(tracks[size_t(index)]).c_str());
            completedTracks = 0;
            index = (index + 1) % count;
        }
        return false;
    };

    auto openAnnouncement = [&]() -> bool {
        for(size_t tries=0;tries<announcementCount;++tries) {
            const bool fromGame=announcementIndex<gameAnnouncements.size();
            std::string name;
            if(fromGame) {
                const auto& clip=gameAnnouncements[announcementIndex];
                dec.Open(clip);
                name=clip.name;
            } else {
                const auto& path=extraAnnouncements[announcementIndex-gameAnnouncements.size()];
                name=Utf8(Leaf(path));
                if(!dec.Open(path,0)) {
                    LOG("radio: cannot play optional announcement %s",name.c_str());
                    announcementIndex=(announcementIndex+1)%announcementCount;
                    continue;
                }
            }
            PublishTitle({});
            LOG("radio: announcement %u of %u - %s (%s)", unsigned(announcementIndex+1),
                unsigned(announcementCount),name.c_str(),fromGame?"game archive":"player file");
            return true;
        }
        return false;
    };

    while (!g_quit.load()) {
        const TrackChange change = TakeTrackChange();
        if (change.requested) {
            completedTracks = 0;
            index = ((index + change.steps % count) % count + count) % count;
            out.Flush();
            PublishTitle({});
            loaded = draining = interrupted = announcementPlaying = false;
        }
        // Read the published tick first so a concurrent update cannot make
        // unsigned subtraction report a stale poll when it just happened.
        const uint64_t lastUpdate = g_lastUpdate.load();
        const uint64_t inputAge = GetTickCount64() - lastUpdate;
        const auto playback=g_playback.load();
        const auto sourceTick=g_sourceTick.load();
        const bool outside=playback==Playback::Exterior && g_afterExit.load() && sourceTick
            && GetTickCount64()-sourceTick<=750;
        const float gain=outside ? g_exteriorGain.load() : 1.f;
        const char* pauseReason = !ControlsEnabled() ? "radio controls disabled" :
            !g_power.load() ? "power off" :
            playback==Playback::Paused ? "menu, loading or cutscene" :
            playback!=Playback::Cabin && !outside ? "outside vehicle" :
            inputAge > 750 ? "input poll expired" : nullptr;
        if (pauseReason) {
            if (out.running)
                DLOG("radio: pause (%s, input age %llu ms)", pauseReason,
                    static_cast<unsigned long long>(inputAge));
            out.Pause();
            g_musicPriority.store(false);
            Sleep(30);
            continue;
        }
        if (!loaded) {
            loaded = open();
            if (!loaded) { g_musicPriority.store(false); Sleep(500); continue; }
        }
        if (out.rate != dec.rate) {
            if (GetTickCount64() < outputRetry) { Sleep(30); continue; }
            if (!out.Open(dec.rate)) {
                g_musicPriority.store(false);
                outputRetry = GetTickCount64() + 2000;
                Sleep(30);
                continue;
            }
        }
        const int space = out.Space();
        if (space < 0) {
            DLOG("radio: output device unavailable");
            interrupted = true;
            out.Close();
            g_musicPriority.store(false);
            continue;
        }
        const bool audible=gain>0.f;
        if(out.running) g_musicPriority.store(audible);
        if (!out.running && UINT32(space) < out.frames) {
            g_musicPriority.store(audible);
            if (audible && g_nativeMusicWaiting.load()) { Sleep(5); continue; }
            if (FAILED(out.client->Start())) {
                interrupted = true;
                out.Close();
                g_musicPriority.store(false);
                continue;
            }
            out.running = true;
        }
        if (draining) {
            if (UINT32(space) < out.frames) { Sleep(10); continue; }
            draining = false;
            loaded = false;
            PublishTitle({});
            if (announcementPlaying) {
                announcementPlaying = false;
                announcementIndex = (announcementIndex + 1) % announcementCount;
            } else {
                if (announcementCount && dec.cleanEnd && dec.frames && !interrupted) ++completedTracks;
                else completedTracks = 0;
                if (announcementCount && completedTracks >= g_settings.announceEvery) {
                    completedTracks = 0;
                    announcementPlaying = loaded = openAnnouncement();
                }
                if (announcementPlaying) { interrupted = false; continue; }
            }
            interrupted = false;
            index = (index + 1) % count;
            // A broken or empty file must not spin through the library.
            if (!dec.frames || !dec.cleanEnd) Sleep(30);
            continue;
        }
        UINT32 room = UINT32(space);
        // Limit queued audio during head tracking without resetting the device.
        if(g_afterExit.load()) {
            const UINT32 queued=out.frames-room;
            const UINT32 goal=std::max<UINT32>(1024,out.rate/20);
            room=std::min(room,goal>queued ? goal-queued : 0u);
        }
        fc2vr::radio::Direction direction{};
        if(outside && GetTickCount64()-g_listenerTick.load()<250)
            direction={g_pan.load(),g_rear.load()};
        const float volume = g_volume.load()*gain;
        while (room >= 256) {
            const UINT32 n = dec.Read(mix.data(), std::min<UINT32>(room, 4096));
            if (!n) { draining = true; break; }
            if (!out.Write(mix.data(), n, volume,outside,direction)) {
                interrupted = true;
                out.Close();
                g_musicPriority.store(false);
                break;
            }
            room -= n;
        }
        Sleep(10);
    }
    dec.Close();
    out.Close();
    g_musicPriority.store(false);
    Release(out.devices);
    if (mf) g_mf.shutdown();
    CoUninitialize();
    return 0;
}
}  // namespace

void Init(const char* modDir, const Settings& settings) {
    g_settings = settings;
    g_volume.store(std::max(0.f, std::min(1.f, settings.volume)));
    if (!settings.enabled || g_started) {
        if (!settings.enabled) LOG("radio: off (Radio=0)");
        return;
    }
    wchar_t wide[MAX_PATH] = {};
    MultiByteToWideChar(CP_ACP, 0, modDir ? modDir : "", -1, wide, MAX_PATH);
    g_root = wide;
    while (!g_root.empty() && (g_root.back() == L'\\' || g_root.back() == L'/')) g_root.pop_back();
    g_bin = g_root;
    g_announcementRoot = g_bin + L"\\Radio announcements";
    g_root += L"\\Radio";
    CreateDirectoryW(g_root.c_str(), nullptr);   // so players can find where the music goes
    g_started = true;
    if (HANDLE thread = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)) CloseHandle(thread);
    else { LOG("radio: could not start its thread"); return; }
    LOG("radio: ready (volume %.2f, hold %u ms; up = next, down = previous, two quick downs = on/off)",
        g_volume.load(), settings.holdMs);
}

void Shutdown() { g_quit.store(true); }

int Activate(Action action) {
    if(!ControlsEnabled() || g_count.load()<=0)return 0;
    if(action==Action::Power) {
        bool wasOn=g_power.load();
        while(!g_power.compare_exchange_weak(wasOn,!wasOn)) {}
        LOG("radio: %s",wasOn?"off":"on");
        return wasOn?3:2;
    }
    if(action==Action::Next) {
        bool wasOff=false;
        if(g_power.compare_exchange_strong(wasOff,true)) {
            LOG("radio: on");
            return 2;
        }
        RequestTrackChange(1);
        return 1;
    }
    if(!g_power.load())return 0;
    RequestTrackChange(-1);
    return -1;
}
bool ControlsEnabled() { return g_controlsEnabled.load(); }
void SetControlsEnabled(bool enabled) {
    if(enabled==ControlsEnabled())return;
    g_rearmStick.store(true);
    g_controlsEnabled.store(enabled);
}
bool Powered() { return ControlsEnabled() && g_power.load(); }
void SetAfterExit(bool enabled) {
    g_afterExit.store(enabled);
    if(!enabled) g_sourceTick.store(0);
    LOG("radio: after exit=%d",int(enabled));
}
bool TrackVehicle() { return g_afterExit.load() && Powered() && g_count.load()>0; }
void PublishVehicle(float metres,const float* position) {
    AcquireSRWLockExclusive(&g_sourceLock);
    g_car={position[0],position[1],position[2]};
    ReleaseSRWLockExclusive(&g_sourceLock);
    g_exteriorGain.store(fc2vr::radio::ExteriorGain(metres));
    g_sourceTick.store(GetTickCount64());
}
void UpdateListener(const float* head,const float* right,const float* forward) {
    if(!g_sourceTick.load()) return;
    AcquireSRWLockShared(&g_sourceLock);
    const auto car=g_car;
    ReleaseSRWLockShared(&g_sourceLock);
    auto point=[](const float* p){return fc2vr::radio::Point{p[0],p[1],p[2]};};
    const auto d=fc2vr::radio::Bearing(car,point(head),point(right),point(forward));
    g_pan.store(d.pan);
    g_rear.store(d.rear);
    const auto now=GetTickCount64();
    g_listenerTick.store(now);
}
void ClearVehicle(bool destroyed) {
    g_listenerTick.store(0);
    g_sourceTick.store(0);
    if(destroyed && g_afterExit.load() && g_power.exchange(false)) {
        RequestTrackChange(0); // flush buffered audio and reset the track
        LOG("radio: vehicle destroyed, power off");
    }
}
bool MusicPriorityRequested() { return g_musicPriority.load(); }
void SetMusicPriorityStatus(bool available, bool suppressed) {
    g_nativeMusicWaiting.store(available && !suppressed);
}
std::wstring CurrentTrackTitle() {
    if(!Powered())return {};
    AcquireSRWLockShared(&g_titleLock);
    std::wstring title=g_title;
    ReleaseSRWLockShared(&g_titleLock);
    return title;
}
float Volume() { return g_volume.load(); }
void SetVolume(float value) { g_volume.store(std::clamp(value,0.f,1.f)); }
int TrackCount() { return g_count.load(); }

bool StickClaimed() {
    return ControlsEnabled() && !g_rearmStick.load() && g_claimed.load(std::memory_order_relaxed);
}

int Update(int seatMode, bool vehicleSeat, bool paused, bool stickAllowed, float stickX, float stickY, uint64_t nowMs, bool transition) {
    if (!g_settings.enabled) return 0;
    // End cabin presence on foot. Exterior audio has its own vehicle source.
    if (!vehicleSeat && seatMode == 0 && (paused || g_playback.load()==Playback::Paused)) g_presence = {};
    const bool in = g_presence.Update(seatMode, vehicleSeat, nowMs);
    if (!ControlsEnabled()) stickAllowed = false;
    if (g_rearmStick.load()) {
        g_gestures = {};
        if (stickAllowed && std::abs(stickX)<.2f && std::abs(stickY)<.2f)
            g_rearmStick.store(false);
        stickAllowed = false;
    }
    const bool any = g_count.load() > 0;
    if (!stickAllowed || !any) g_gestures = {};  // loss of input is not a stick release
    const auto gesture = g_gestures.Update(stickAllowed && any, stickX, stickY, nowMs, g_settings.holdMs);
    g_claimed.store(g_gestures.hold.dir != 0, std::memory_order_relaxed);
    int event = 0;
    if(gesture==fc2vr::radio::Power)event=Activate(Action::Power);
    else if(gesture==fc2vr::radio::Next)event=Activate(Action::Next);
    else if(gesture==fc2vr::radio::Previous)event=Activate(Action::Previous);
    const bool outside=g_route.Update(vehicleSeat,transition,TrackVehicle() && g_sourceTick.load()!=0,nowMs);
    const Playback playback=paused && !(outside && transition) ? Playback::Paused :
        outside ? Playback::Exterior : in ? Playback::Cabin : Playback::Silent;
    const auto previous=g_playback.exchange(playback);
    if((previous==Playback::Exterior)!=(playback==Playback::Exterior))
        LOG("radio: exterior playback=%d transition=%d",int(playback==Playback::Exterior),int(transition));
    g_lastUpdate.store(nowMs);
    return event;
}
}  // namespace radio
