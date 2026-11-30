#include "reader.h"
#include <algorithm>
#include <cmath>

namespace fc2::assets {
void MakeSounds(Archive& archive, Files& files) {
    const auto& data = archive.Get("804b268f.spk");
    // Retail BAO leaf 004b269a contains a mono version-5 IMA stream at byte 72.
    Require(Read<uint32_t>(data, 0) == 0x53504b01 && Read<uint8_t>(data, 72) == 5 &&
                Read<uint16_t>(data, 86) == 10 && Read<uint32_t>(data, data.size() - 52) == 32000,
            "Unexpected reload audio format.");
    static const int steps[] = {
        7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
        31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
        130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
        544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
        2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
        9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    static const int changes[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    std::vector<int16_t> samples;
    for (int i = 0; i < 10; ++i)
        samples.push_back(Read<int16_t>(data, 100 + 2 * i));
    int predictor = Read<int16_t>(data, 88), index = std::clamp<int>(Read<int8_t>(data, 90), 0, 88);
    for (size_t pos = 120; samples.size() < 58560; ++pos) {
        int byte = Read<uint8_t>(data, pos);
        for (int nibble : {byte >> 4, byte & 15}) {
            int mag = nibble & 7, delta = ((2 * mag + 1) * steps[index]) >> 3;
            predictor = std::clamp(predictor + (nibble & 8 ? -delta : delta), -32768, 32767);
            samples.push_back(int16_t(predictor));
            index = std::clamp(index + changes[mag], 0, 88);
        }
    }
    struct Cue {
        const char* name;
        int first, last;
    };
    for (auto cue : {Cue{"mag_insert", 22400, 35200}, Cue{"slide_pull", 42560, 48960},
                     Cue{"slide_release", 48960, 58560}}) {
        Bytes wav;
        uint32_t size = 2 * (cue.last - cue.first);
        Append(wav, 0x46464952u);
        Append(wav, size + 36);
        Append(wav, 0x45564157u);
        Append(wav, 0x20746d66u);
        Append(wav, 16u);
        Append(wav, uint16_t(1));
        Append(wav, uint16_t(1));
        Append(wav, 32000u);
        Append(wav, 64000u);
        Append(wav, uint16_t(2));
        Append(wav, uint16_t(16));
        Append(wav, 0x61746164u);
        Append(wav, size);
        for (int i = cue.first; i < cue.last; ++i) {
            int fade = std::min({64, i - cue.first, cue.last - 1 - i});
            Append(wav, int16_t(std::nearbyint(samples[i] * fade / 64.)));
        }
        files.emplace("fc2vr_" + std::string(cue.name) + ".wav", std::move(wav));
    }
}
} // namespace fc2::assets
