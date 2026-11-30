#include "animation.h"
#include <algorithm>
#include <cctype>
#include <numeric>

namespace fc2::assets {
Matrix operator*(const Matrix& a, const Matrix& b) {
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            r[i][j] = 0;
            for (int k = 0; k < 4; ++k)
                r[i][j] += a[i][k] * b[k][j];
        }
    return r;
}
Matrix Inverse(const Matrix& a) {
    Matrix r;
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i)
            r[i][j] = a[j][i];
        r[3][j] = -(a[3][0] * r[0][j] + a[3][1] * r[1][j] + a[3][2] * r[2][j]);
    }
    return r;
}
static Quat Unit(Quat q) {
    double norm = std::sqrt(std::inner_product(q.begin(), q.end(), q.begin(), 0.));
    Require(norm > 0, "Invalid game rotation.");
    for (auto& value : q)
        value /= norm;
    return q;
}
Matrix Transform(Quat q, Point p) {
    auto [x, y, z, w] = Unit(q);
    return {{{1 - 2 * y * y - 2 * z * z, 2 * x * y + 2 * w * z, 2 * x * z - 2 * w * y, 0},
             {2 * x * y - 2 * w * z, 1 - 2 * x * x - 2 * z * z, 2 * y * z + 2 * w * x, 0},
             {2 * x * z + 2 * w * y, 2 * y * z - 2 * w * x, 1 - 2 * x * x - 2 * y * y, 0},
             {p[0], p[1], p[2], 1}}};
}
Point TransformPoint(Point p, const Matrix& m) {
    Point r;
    for (int i = 0; i < 3; ++i)
        r[i] = p[0] * m[0][i] + p[1] * m[1][i] + p[2] * m[2][i] + m[3][i];
    return r;
}
Matrix Axes(double x, double y, double z) {
    Matrix m;
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
    return m;
}
static Point Vec3(const Bytes& d, size_t p) {
    return {Read<float>(d, p), Read<float>(d, p + 4), Read<float>(d, p + 8)};
}
Rig ReadRig(const Bytes& d) {
    Require(Read<uint32_t>(d, 0) == 0x4d455348 && Read<uint16_t>(d, 4) == 42, "Invalid mesh header.");
    for (size_t p = 32; p + 20 <= d.size();) {
        auto length = Read<uint32_t>(d, p + 8);
        Require(length >= 20 && length <= d.size() - p, "Invalid mesh chunk.");
        if (Read<uint32_t>(d, p) == 0x4e4f4445) {
            Rig rig;
            auto count = Read<uint32_t>(d, p + 20);
            size_t bone = p + 24;
            for (uint32_t i = 0; i < count; ++i) {
                auto n = Read<uint32_t>(d, bone + 68);
                auto parent = Read<int32_t>(d, bone + 12);
                Require(parent >= -1 && parent < int(i) && bone + 73 + n <= p + length, "Invalid bone.");
                auto q = Read<std::array<float, 4>>(d, bone + 16);
                rig.push_back({std::string(reinterpret_cast<const char*>(d.data() + bone + 72), n),
                               parent,
                               {q[0], q[1], q[2], q[3]},
                               Vec3(d, bone + 32)});
                bone += 73 + n;
            }
            return rig;
        }
        p += length;
    }
    throw std::runtime_error("Missing mesh skeleton.");
}
static uint32_t NameCrc(const uint8_t* data, size_t n) {
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return ~crc;
}
std::vector<std::string> ReadAnimationOrder(const Bytes& d) {
    uint16_t count = Read<uint16_t>(d, 16);
    std::vector<std::string> names;
    // Variable-size LKS bone records end with name CRC, length and ASCII name.
    for (size_t i = 70; i + 9 <= d.size() && names.size() < count; ++i) {
        uint32_t n = Read<uint32_t>(d, i + 4);
        if (!n || n > 64 || n > d.size() - i - 8)
            continue;
        if (NameCrc(d.data() + i + 8, n) == Read<uint32_t>(d, i)) {
            names.emplace_back(reinterpret_cast<const char*>(d.data() + i + 8), n);
            i += 7 + n;
        }
    }
    Require(names.size() == count, "Invalid animation skeleton.");
    return names;
}

static Quat Packed(const Bytes& d, size_t p) {
    auto a = Read<uint16_t>(d, p), b = Read<uint16_t>(d, p + 2);
    int omitted = (a >> 15) + 2 * (b >> 15);
    int words[3] = {a & 32767, b & 32767, Read<int16_t>(d, p + 4)};
    Quat q{};
    double rest = 1;
    for (int i = 0, j = 0; i < 4; ++i)
        if (i != omitted) {
            q[i] = words[j++] * .00004315969 - .7071068;
            rest -= q[i] * q[i];
        }
    q[omitted] = std::sqrt(std::max(0., rest));
    return q;
}
Tracks::Tracks(const Bytes& d, size_t mask, size_t sections) : data(&d) {
    size_t offset[4];
    std::vector<size_t> bones[4];
    for (int channel = 0; channel < 4; ++channel) {
        offset[channel] = mask + Read<uint32_t>(d, sections + channel * 4);
        for (size_t i = 0; i < 160; ++i)
            if (Read<uint8_t>(d, mask + 20 * channel + i / 8) & (1u << (i % 8)))
                bones[channel].push_back(i);
    }
    for (size_t i = 0; i < bones[0].size(); ++i)
        rotations[bones[0][i]][0] = Packed(d, offset[0] + 8 + 6 * i);
    for (size_t i = 0; i < bones[2].size(); ++i)
        positions[bones[2][i]] = Vec3(d, offset[2] + 8 + 12 * i);
    count = Read<uint16_t>(d, offset[3]);
    frames = Read<uint16_t>(d, offset[3] + 2);
    for (size_t i = 0; i < bones[3].size(); ++i)
        moving[bones[3][i]] = offset[3] + 8 + 12 * i;
    auto joints = Read<uint16_t>(d, offset[1]), samples = Read<uint16_t>(d, offset[1] + 2);
    Require(joints == bones[1].size() && size_t(count) == moving.size(),
            "Invalid animation channel routing.");
    for (int first = 0; first < samples; first += 8) {
        size_t block = offset[1] + Read<uint32_t>(d, offset[1] + 8 + 4 * (first / 8));
        size_t bits = block + 6 * joints, extra = bits + ((joints + 1) & ~1);
        for (size_t i = 0; i < joints; ++i) {
            auto& keys = rotations[bones[1][i]];
            keys[first] = Packed(d, block + i * 6);
            for (int sub = 1; sub < 8; ++sub)
                if (Read<uint8_t>(d, bits + i) & (128 >> sub)) {
                    if (first + sub < samples)
                        keys[first + sub] = Packed(d, extra);
                    extra += 6;
                }
        }
    }
}
Quat Tracks::Rotation(size_t bone, int frame, Quat fallback) const {
    auto found = rotations.find(bone);
    if (found == rotations.end())
        return fallback;
    const auto& keys = found->second;
    auto hi = keys.lower_bound(frame);
    if (hi == keys.end())
        return keys.rbegin()->second;
    if (hi == keys.begin() || hi->first == frame)
        return hi->second;
    auto lo = std::prev(hi);
    Quat q = lo->second, next = hi->second;
    double sign = std::inner_product(q.begin(), q.end(), next.begin(), 0.) < 0 ? -1. : 1.;
    double t = double(frame - lo->first) / (hi->first - lo->first);
    for (size_t i = 0; i < 4; ++i)
        q[i] += (sign * next[i] - q[i]) * t;
    return Unit(q);
}
Point Tracks::Position(size_t bone, int frame, Point fallback, bool animated) const {
    auto track = moving.find(bone);
    if (animated && track != moving.end()) {
        Require(frames > 0, "Missing animation frames.");
        return Vec3(*data, track->second + 12 * count * std::min(frame, frames - 1));
    }
    auto fixed = positions.find(bone);
    return fixed == positions.end() ? fallback : fixed->second;
}
Clip::Clip(const Bytes& d) : data(d), body(d, 16, 144) {
    Require(Read<uint32_t>(d, 128) == 0x1a446e41, "Invalid animation header.");
    size_t events = 16 + Read<uint32_t>(d, 160);
    if (events != 16)
        for (size_t i = 0, n = Read<uint32_t>(d, events); i < n; ++i) {
            size_t row = events + 4 + 172 * i;
            auto field = [&](size_t pos) {
                auto bytes = Read<std::array<char, 32>>(d, row + pos);
                return std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), '\0'));
            };
            elements.emplace_back(field(28), field(64));
        }
    size_t start = 16 + Read<uint32_t>(d, 168);
    if (start != 16)
        for (size_t pos = start; pos + 4 <= d.size(); ++pos)
            if (Read<uint32_t>(d, pos) == 0x1a446e41) {
                Require(pos >= 112, "Invalid scene animation offset.");
                scene.emplace_back(d, pos - 112, pos + 16);
            }
}
Pose::Pose(const Rig& rig, const std::vector<std::string>& order, const Clip& c, int at)
    : clip(c), frame(at) {
    for (const auto& b : rig) {
        auto atBone = std::find(order.begin(), order.end(), b.name);
        size_t i = atBone == order.end() ? size_t(-1) : size_t(atBone - order.begin());
        auto rotation = c.body.Rotation(i, at, b.rotation);
        Matrix m = Transform(rotation, c.body.Position(i, at, b.pos, false));
        body[b.name] = b.parent < 0 ? m : m * body.at(rig.at(b.parent).name);
        handLocal[b.name] = Transform(rotation, b.pos);
    }
}
std::vector<Matrix> Pose::Fingers(char side) const {
    std::vector<Matrix> result;
    for (const char* finger : {"Index", "Middle", "Ring", "Pinky", "Thumb"}) {
        Matrix m;
        for (char i = '1'; i <= '3'; ++i) {
            m = handLocal.at(std::string(1, side) + " " + finger + "0" + i) * m;
            result.push_back(m);
        }
    }
    return result;
}
Matrix Pose::Wrist() const {
    auto arm = [&](char side) {
        Matrix m;
        for (const char* joint : {"Clavicle", "UpperArm", "Forearm", "Hand"})
            m = handLocal.at(std::string(1, side) + " " + joint) * m;
        return m;
    };
    return arm('L') * Inverse(arm('R'));
}
std::vector<Matrix> Pose::Parts(const Rig& rig, size_t block, int at, bool belt) const {
    const auto& tracks = clip.scene.at(block);
    std::vector<Matrix> out;
    for (size_t i = 0; i < rig.size(); ++i) {
        const auto& b = rig[i];
        size_t index = i + (belt && i >= 11);
        int t = at < 0 ? frame : at;
        Matrix m = Transform(tracks.Rotation(index, t, b.rotation), tracks.Position(index, t, b.pos, true));
        out.push_back(b.parent < 0 ? m : m * out.at(b.parent));
    }
    return out;
}
Matrix Pose::InHand(const Matrix& part, size_t block) const {
    return part * body.at(clip.elements.at(block).second) * Inverse(body.at("L Hand"));
}
std::pair<Matrix, std::map<std::string, Matrix>> RatchetBasis(const Rig& rig) {
    std::map<std::string, Matrix> binds;
    for (const auto& b : rig) {
        std::string key = b.name;
        for (char& c : key)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        binds[key] = Transform(b.rotation, b.pos);
    }
    Matrix basis = Axes(-1, -1, 1) * binds.at("RATCHETARM");
    for (auto& entry : binds)
        entry.second = entry.second * Inverse(basis);
    return {basis, binds};
}
} // namespace fc2::assets
