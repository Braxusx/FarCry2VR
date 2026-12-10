// Vehicle radio (see radio.h). The input side (Update) runs on the controls poll and only
// stores atomics; the audio thread owns the library, decoder and output device.
#include "radio.h"
#include "log.h"
#include "common/radio_dial.h"
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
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

// ---- library ------------------------------------------------------------------------
struct Station {
    std::wstring name;
    std::vector<std::wstring> files;
    std::vector<size_t> order;
    size_t index = 0;
    LONGLONG position = 0;  // 100 ns into the current track when the player left
    ULONGLONG leftAt = 0;   // tick count when the player left (the station "plays on")
    bool started = false;
};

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
std::vector<Station> Scan(const std::wstring& root) {
    std::vector<Station> stations;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            Station s; s.name = name;
            Collect(root + L"\\" + name, s.files, true);
            if (!s.files.empty()) stations.push_back(std::move(s));
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(stations.begin(), stations.end(), [](const Station& a, const Station& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0; });
    Station loose; loose.name = L"Radio";
    Collect(root, loose.files, false);
    if (!loose.files.empty()) stations.insert(stations.begin(), std::move(loose));
    for (auto& s : stations) {
        std::sort(s.files.begin(), s.files.end());
        s.order.resize(s.files.size());
        for (size_t i = 0; i < s.order.size(); ++i) s.order[i] = i;
    }
    return stations;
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
    bool Write(const float* data, UINT32 n, float volume) {
        BYTE* p = nullptr;
        if (FAILED(render->GetBuffer(n, &p))) return false;
        float* out = reinterpret_cast<float*>(p);
        for (UINT32 i = 0; i < n * 2; ++i) out[i] = data[i] * volume;
        if (FAILED(render->ReleaseBuffer(n, 0))) return false;
        if (!running) { if (FAILED(client->Start())) return false; running = true; }
        return true;
    }
    void Pause() { if (client && running) { client->Stop(); running = false; } }
    void Flush() { if (client) { Pause(); client->Reset(); } }
};

// ---- decoder: Media Foundation source reader, any channel layout to stereo float ----------
struct Decoder {
    IMFSourceReader* reader = nullptr;
    UINT32 rate = 0, channels = 0;
    LONGLONG duration = 0, start = 0;
    uint64_t frames = 0;
    std::vector<float> buffer;
    size_t at = 0;
    bool eof = false;
    void Close() {
        Release(reader);
        buffer.clear(); at = 0; eof = false; frames = 0; rate = channels = 0; duration = start = 0;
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
    bool Pull() {
        for (int empty = 0; empty < 64; ++empty) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, nullptr, &sample))) {
                Release(sample);
                return false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) eof = true;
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
std::wstring g_root;
std::atomic<int> g_count{-1}, g_position{0};
std::atomic<bool> g_inVehicle{false}, g_paused{false}, g_quit{false}, g_claimed{false};
std::atomic<float> g_volume{.6f};
std::atomic<uint64_t> g_lastUpdate{0};   // the game stopped polling input (alt-tab, freeze): fall silent
bool g_started = false;
// input-thread state
fc2vr::radio::StickHold g_hold;
fc2vr::radio::Dial g_dial;
fc2vr::radio::Presence g_presence;

DWORD WINAPI Run(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool mf = g_mf.Load() && SUCCEEDED(g_mf.startup(MF_VERSION, MFSTARTUP_LITE));
    std::vector<Station> stations;
    if (mf) stations = Scan(g_root);
    else LOG("radio: Windows Media Foundation is not available (Windows N without the Media Feature Pack?); the radio is off");
    g_count.store(int(stations.size()));
    if (stations.empty()) LOG("radio: no music found in %s (each subfolder is a station)", Utf8(g_root).c_str());
    for (auto& s : stations) LOG("radio: station \"%s\" - %u tracks", Utf8(s.name).c_str(), unsigned(s.files.size()));

    std::mt19937 rng(GetTickCount());
    auto shuffle = [&](Station& s) { std::shuffle(s.order.begin(), s.order.end(), rng); s.index = 0; };
    auto next = [&](Station& s) { if (++s.index >= s.order.size()) shuffle(s); };
    Output out;
    Decoder dec;
    int current = 0;
    UINT32 staticLeft = 0, staticTotal = 0, noise = 0x9E3779B9u;
    float low = 0.f;
    ULONGLONG outputRetry = 0;
    std::vector<float> mix(4096 * 2);

    auto open = [&](Station& s, LONGLONG from, float fraction) -> bool {
        for (size_t tries = 0; tries < s.files.size(); ++tries) {
            const auto& path = s.files[s.order[s.index]];
            if (dec.Open(path, from, fraction)) {
                LOG("radio: %s - %s", Utf8(s.name).c_str(), Utf8(Leaf(path)).c_str());
                return true;
            }
            LOG("radio: cannot play %s", Utf8(path).c_str());
            next(s); from = 0; fraction = -1.f;
        }
        return false;
    };
    // Tuning in: the first time at a random point of a random track; later as if the
    // station had played on while the player was away.
    auto tune = [&](Station& s) -> bool {
        if (!s.started) {
            s.started = true; shuffle(s);
            return open(s, 0, std::uniform_real_distribution<float>(0.f, .7f)(rng));
        }
        LONGLONG from = s.position + LONGLONG(GetTickCount64() - s.leftAt) * 10000;
        for (size_t hops = 0; hops <= s.files.size(); ++hops) {
            if (!open(s, from, -1.f)) return false;
            if (dec.duration <= 0 || from < dec.duration) return true;
            from -= dec.duration; next(s);
        }
        return open(s, 0, -1.f);
    };
    auto leave = [&]() {
        if (current > 0 && current <= int(stations.size())) {
            auto& s = stations[size_t(current - 1)];
            s.position = dec.Position(); s.leftAt = GetTickCount64();
        }
        dec.Close();
        out.Flush();
        staticLeft = 0;
    };

    while (!g_quit.load()) {
        const int want = g_inVehicle.load() ? std::min(g_position.load(), int(stations.size())) : 0;
        if (want != current) {
            const bool hop = current > 0 && want > 0;
            leave();
            current = want;
            if (current > 0 && !tune(stations[size_t(current - 1)])) {
                LOG("radio: nothing playable on station %d", current);
            } else if (hop && dec.rate) {
                staticTotal = staticLeft = dec.rate * 35 / 100;   // a short burst of tuning static
            }
        }
        if (current == 0 || !dec.rate) { Sleep(30); continue; }
        if (g_paused.load() || GetTickCount64() - g_lastUpdate.load() > 750) { out.Pause(); Sleep(30); continue; }
        if (out.rate != dec.rate) {
            if (GetTickCount64() < outputRetry) { Sleep(30); continue; }
            if (!out.Open(dec.rate)) { outputRetry = GetTickCount64() + 2000; Sleep(30); continue; }
        }
        const int space = out.Space();
        if (space < 0) { out.Close(); continue; }        // device gone: reopen on the current default
        UINT32 room = UINT32(space);
        const float volume = g_volume.load();
        while (room >= 256) {
            const UINT32 chunk = std::min<UINT32>(room, 4096);
            UINT32 n = 0;
            if (staticLeft) {
                n = std::min(chunk, staticLeft);
                for (UINT32 i = 0; i < n; ++i) {
                    noise ^= noise << 13; noise ^= noise >> 17; noise ^= noise << 5;
                    const float white = float(int32_t(noise)) / 2147483648.f;
                    low += .35f * (white - low);
                    const UINT32 k = staticTotal - staticLeft + i, edge = dec.rate / 40;
                    float env = 1.f;
                    if (k < edge) env = float(k) / float(edge);
                    else if (staticTotal - k < edge) env = float(staticTotal - k) / float(edge);
                    mix[size_t(i) * 2] = mix[size_t(i) * 2 + 1] = low * .3f * env;
                }
                staticLeft -= n;
            } else {
                n = dec.Read(mix.data(), chunk);
                if (!n) {
                    auto& s = stations[size_t(current - 1)];
                    next(s);
                    const UINT32 rate = dec.rate;
                    if (!open(s, 0, -1.f)) { LOG("radio: nothing playable on station %d", current); dec.Close(); break; }
                    if (dec.rate != rate) break;   // the output reopens at the new rate
                    continue;
                }
            }
            if (!out.Write(mix.data(), n, volume)) { out.Close(); break; }
            room -= n;
        }
        Sleep(10);
    }
    leave();
    out.Close();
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
        if (!settings.enabled) { g_count.store(0); LOG("radio: off (Radio=0)"); }
        return;
    }
    wchar_t wide[MAX_PATH] = {};
    MultiByteToWideChar(CP_ACP, 0, modDir ? modDir : "", -1, wide, MAX_PATH);
    g_root = wide;
    while (!g_root.empty() && (g_root.back() == L'\\' || g_root.back() == L'/')) g_root.pop_back();
    g_root += L"\\Radio";
    CreateDirectoryW(g_root.c_str(), nullptr);   // so players can find where the music goes
    g_started = true;
    if (HANDLE thread = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)) CloseHandle(thread);
    else { g_count.store(0); LOG("radio: could not start its thread"); return; }
    LOG("radio: on (volume %.2f, station hold %u ms)", g_volume.load(), settings.holdMs);
}

void Shutdown() { g_quit.store(true); }

int StationCount() { return g_count.load(); }

bool StickClaimed() { return g_claimed.load(std::memory_order_relaxed); }

int Update(int seatMode, bool vehicleSeat, bool paused, bool stickAllowed, float stickX, float stickY, uint64_t nowMs) {
    if (!g_settings.enabled) return 0;
    const bool in = g_presence.Update(seatMode, vehicleSeat, nowMs);
    const int stations = g_count.load();
    const int step = g_hold.Update(stickAllowed && stations > 0, stickX, stickY, nowMs, g_settings.holdMs);
    g_claimed.store(g_hold.dir != 0, std::memory_order_relaxed);
    int moved = 0;
    if (step) {
        const int before = g_dial.position;
        g_dial.Step(step, stations);
        if (g_dial.position != before) {
            moved = step;
            g_position.store(g_dial.position);
            if (g_dial.position) LOG("radio: dial to station %d of %d", g_dial.position, stations);
            else LOG("radio: dial off");
        }
    }
    g_inVehicle.store(in);
    g_paused.store(paused);
    g_lastUpdate.store(nowMs);
    return moved;
}
}  // namespace radio
