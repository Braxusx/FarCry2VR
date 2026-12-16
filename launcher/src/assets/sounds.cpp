#include "reader.h"
#include <algorithm>
#include <cmath>

namespace fc2::assets {
namespace {
std::vector<int16_t> DecodeMonoIma(const Bytes& data, size_t header, size_t nibbleEnd, bool oddSample = false) {
    constexpr size_t rawFrames = 10;
    const size_t rawStart = header + 28;
    const size_t nibbleStart = rawStart + rawFrames * sizeof(int16_t);
    Require(nibbleStart <= nibbleEnd && nibbleEnd <= data.size() && Read<uint8_t>(data, header) == 5 &&
                Read<uint8_t>(data, header + 12) == 0 && Read<uint16_t>(data, header + 14) == rawFrames,
            "Unexpected mono IMA audio format.");
    static const int steps[] = {
        7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
        31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
        130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
        544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
        2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
        9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static const int changes[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    std::vector<int16_t> samples;
    samples.reserve(rawFrames + 2 * (nibbleEnd - nibbleStart) + size_t(oddSample));
    for (size_t i = 0; i < rawFrames; ++i)
        samples.push_back(Read<int16_t>(data, rawStart + 2 * i));
    int predictor = Read<int16_t>(data, header + 16);
    int index = std::clamp<int>(Read<uint8_t>(data, header + 18), 0, 88);
    for (size_t pos = nibbleStart; pos < nibbleEnd; ++pos) {
        int byte = Read<uint8_t>(data, pos);
        for (int nibble : {byte >> 4, byte & 15}) {
            int mag = nibble & 7, delta = ((2 * mag + 1) * steps[index]) >> 3;
            predictor = std::clamp(predictor + (nibble & 8 ? -delta : delta), -32768, 32767);
            samples.push_back(int16_t(predictor));
            index = std::clamp(index + changes[mag], 0, 88);
        }
    }
    if (oddSample)
        samples.push_back(Read<int16_t>(data, header + 26));
    return samples;
}

Bytes MonoWaveHeader(uint32_t sampleRate, uint32_t frames) {
    Bytes wav;
    const uint32_t size = 2 * frames;
    Append(wav, 0x46464952u);
    Append(wav, size + 36);
    Append(wav, 0x45564157u);
    Append(wav, 0x20746d66u);
    Append(wav, 16u);
    Append(wav, uint16_t(1));
    Append(wav, uint16_t(1));
    Append(wav, sampleRate);
    Append(wav, 2 * sampleRate);
    Append(wav, uint16_t(2));
    Append(wav, uint16_t(16));
    Append(wav, 0x61746164u);
    Append(wav, size);
    return wav;
}
} // namespace

void MakeSounds(Archive& archive, Files& files) {
    const auto& data = archive.Get("804b268f.spk");
    // Retail BAO leaf 004b269a contains a mono version-5 IMA stream at byte 72.
    Require(Read<uint32_t>(data, 0) == 0x53504b01 && Read<uint32_t>(data, data.size() - 52) == 32000,
            "Unexpected reload audio format.");
    const auto samples = DecodeMonoIma(data, 72, 120 + (58560 - 10) / 2);
    struct Cue {
        const char* name;
        int first, last;
    };
    for (auto cue : {Cue{"mag_insert", 22400, 35200}, Cue{"slide_pull", 42560, 48960},
                     Cue{"slide_release", 48960, 58560}}) {
        auto wav = MonoWaveHeader(32000, cue.last - cue.first);
        for (int i = cue.first; i < cue.last; ++i) {
            int fade = std::min({64, i - cue.first, cue.last - 1 - i});
            Append(wav, int16_t(std::nearbyint(samples[i] * fade / 64.)));
        }
        files.emplace("fc2vr_" + std::string(cue.name) + ".wav", std::move(wav));
    }
}
void MakeNitroSound(Archive& archive, Files& files) {
    const auto& bank = archive.Get("00448e4f.spk");
    // The alternate LPO-50 start event's short attack layer, record 00448e49.
    constexpr size_t record = 40, header = record + 40;
    constexpr uint32_t recordSize = 26786;
    constexpr size_t descriptor = 26848 + 40;
    Require(Read<uint32_t>(bank, 0) == 0x53504b01 && Read<uint32_t>(bank, 8) == 0x00448e49 &&
                Read<uint32_t>(bank, record - 4) == recordSize &&
                Read<uint32_t>(bank, record + 32) == 0x30000000 &&
                Read<uint32_t>(bank, descriptor + 28) == 0x00448e49 &&
                Read<uint32_t>(bank, descriptor + 76) == 48000,
            "Unexpected nitro start audio bank.");
    const auto samples = DecodeMonoIma(bank, header, record + recordSize, Read<uint8_t>(bank, header + 24) == 1);
    auto wav = MonoWaveHeader(48000, static_cast<uint32_t>(samples.size()));
    for (auto sample : samples) Append(wav, sample);
    files.emplace("fc2vr_nitro_start.wav", std::move(wav));
}
} // namespace fc2::assets
