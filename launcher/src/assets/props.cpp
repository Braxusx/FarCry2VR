#include "animation.h"
#include <algorithm>
#include <string_view>

namespace fc2::assets {
namespace {
struct Part {
    size_t buffer, count, indices, indexCount, material;
    const char* bone;
};
struct Material {
    const char *file, *name, *diffuse, *secondary, *mask;
};
struct Mesh {
    int kind;
    const char* file;
    size_t posScale, uvTransform;
    std::vector<Part> parts;
    std::vector<Material> materials;
};
const Mesh meshes[] = {
#include "prop_layout.inc"
};
using Pixel = std::array<uint8_t, 4>;
using Tiling = std::array<double, 2>;
constexpr size_t Size = 256;

size_t Property(const Bytes& data, std::string_view name) {
    const auto* first = reinterpret_cast<const uint8_t*>(name.data());
    auto it = std::search(data.begin(), data.end(), first, first + name.size());
    if (it == data.end())
        return 0;
    size_t start = it - data.begin(), end = start + name.size();
    Require(start >= 4 && Read<uint32_t>(data, start - 4) == name.size() && Read<uint8_t>(data, end) == 0,
            "Invalid material property.");
    return end + 1;
}
template <size_t N>
std::array<double, N> Property(const Bytes& data, std::string_view name, std::array<double, N> fallback) {
    size_t offset = Property(data, name);
    if (offset)
        for (size_t i = 0; i < N; ++i)
            fallback[i] = Read<float>(data, offset + 4 * i);
    return fallback;
}
Pixel Color565(uint16_t c) {
    auto expand = [](int n, int max) { return uint8_t((n * 255 + max / 2) / max); };
    return {expand(c >> 11, 31), expand((c >> 5) & 63, 63), expand(c & 31, 31), 255};
}
struct Texture {
    size_t width, height;
    std::vector<Pixel> pixels;
    explicit Texture(const Bytes& data) {
        const std::string magic = "DDS ";
        auto found = std::search(data.begin(), data.end(), magic.begin(), magic.end());
        Require(found != data.end(), "Missing DDS texture.");
        size_t base = found - data.begin(), pos = base + 128;
        height = Read<uint32_t>(data, base + 12);
        width = Read<uint32_t>(data, base + 16);
        uint32_t type = Read<uint32_t>(data, base + 84);
        bool alpha = type == 0x35545844;
        Require((alpha || type == 0x31545844) && width && height && width <= 4096 && height <= 4096 &&
                    width % 4 == 0 && height % 4 == 0,
                "Unsupported prop texture layout.");
        pixels.resize(width * height);
        for (size_t y = 0; y < height; y += 4)
            for (size_t x = 0; x < width; x += 4) {
                std::array<uint8_t, 8> opacity{};
                uint64_t alphaIndex = 0;
                if (alpha) {
                    opacity[0] = Read<uint8_t>(data, pos);
                    opacity[1] = Read<uint8_t>(data, pos + 1);
                    int denominator = opacity[0] > opacity[1] ? 7 : 5;
                    for (int i = 1; i < denominator; ++i)
                        opacity[i + 1] =
                            uint8_t(((denominator - i) * opacity[0] + i * opacity[1] + 1) / denominator);
                    if (denominator == 5) {
                        opacity[6] = 0;
                        opacity[7] = 255;
                    }
                    alphaIndex = Read<uint64_t>(data, pos) >> 16;
                    pos += 8;
                }
                uint16_t a = Read<uint16_t>(data, pos), b = Read<uint16_t>(data, pos + 2);
                Pixel palette[] = {Color565(a), Color565(b), {0, 0, 0, 255}, {0, 0, 0, 255}};
                for (int k = 0; k < 3; ++k) {
                    int first = palette[0][k], second = palette[1][k];
                    if (a > b || alpha) {
                        palette[2][k] = uint8_t((2 * first + second + 1) / 3);
                        palette[3][k] = uint8_t((first + 2 * second + 1) / 3);
                    } else {
                        palette[2][k] = uint8_t((first + second + 1) / 2);
                        palette[3][3] = 0;
                    }
                }
                uint32_t indices = Read<uint32_t>(data, pos + 4);
                pos += 8;
                for (size_t i = 0; i < 16; ++i) {
                    Pixel p = palette[(indices >> (2 * i)) & 3];
                    if (alpha)
                        p[3] = opacity[(alphaIndex >> (3 * i)) & 7];
                    pixels[(y + i / 4) * width + x + i % 4] = p;
                }
            }
    }
    Pixel At(size_t x, size_t y, Tiling tile) const {
        auto coordinate = [](size_t point, double repeat, size_t dimension) {
            double value = (point + .5) / Size * repeat;
            return size_t((value - std::floor(value)) * dimension) % dimension;
        };
        return pixels[coordinate(y, tile[1], height) * width + coordinate(x, tile[0], width)];
    }
};
struct Materials {
    Archive& archive;
    std::map<std::string, Texture> textures;
    const Texture* Get(const char* name) {
        if (!*name)
            return nullptr;
        auto it = textures.find(name);
        if (it == textures.end())
            it = textures.try_emplace(name, archive.Get(name)).first;
        return &it->second;
    }
    void Bake(Bytes& out, const Material& material) {
        const auto& d = archive.Get(material.file);
        auto diffuse = Get(material.diffuse), overlay = Get(material.secondary), mask = Get(material.mask);
        auto primary = Property<3>(d, "DiffuseColor1", {1, 1, 1}),
             base = Property(d, "DiffuseColorBase", primary);
        auto secondary = Property(d, "DiffuseColor2", primary);
        if (std::string_view(material.name) == "FLARE_SHELL")
            primary = secondary;
        if (std::string_view(material.name) == "ICONICWHITETORED")
            primary = {.47058827, .43921572, .35294119};
        Tiling uv = Property<2>(d, "DiffuseTiling1", {1, 1}), uv2 = Property<2>(d, "DiffuseTiling2", {1, 1});
        auto maskUV = Property<2>(d, "MaskTiling1", {1, 1});
        auto flag = Property(d, "AlphaTestEnabled");
        bool alpha = flag && Read<uint32_t>(d, flag) != 0;
        for (size_t y = 0; y < Size; ++y)
            for (size_t x = 0; x < Size; ++x) {
                Pixel p = diffuse ? diffuse->At(x, y, uv) : Pixel{255, 255, 255, 255};
                Pixel m = mask ? mask->At(x, y, maskUV) : Pixel{};
                Pixel over = overlay && mask ? overlay->At(x, y, uv2) : Pixel{};
                for (int i = 0; i < 3; ++i) {
                    double tint = mask ? base[i] + (primary[i] - base[i]) * (m[2] / 255.f) : primary[i];
                    double value = (p[i] / 255.f) * tint;
                    if (mask && overlay) {
                        float mix = m[1] / 255.f;
                        value = value * (1.f - mix) + (over[i] / 255.f) * secondary[i] * mix;
                    }
                    out.push_back(uint8_t(std::nearbyint(std::clamp(value, 0., 1.) * 255)));
                }
                out.push_back(alpha ? p[3] : 255);
            }
    }
};
void PutVertex(Bytes& data, Point p, Point normal, double u, double v) {
    for (auto x : p)
        Append(data, static_cast<float>(x));
    for (auto x : normal)
        Append(data, static_cast<float>(x));
    Append(data, static_cast<float>(u));
    Append(data, static_cast<float>(v));
}
void Vertices(Bytes& out, const Bytes& data, const Part& part, const Mesh& mesh, const Matrix* bind) {
    double posScale = Read<float>(data, mesh.posScale), bias = Read<float>(data, mesh.uvTransform);
    double uvScale = Read<float>(data, mesh.uvTransform + 4);
    for (size_t j = 0; j < part.indexCount; ++j) {
        uint16_t index = Read<uint16_t>(data, part.indices + 2 * j);
        Require(index < part.count, "Invalid prop mesh index.");
        size_t v = part.buffer + 32 * index;
        Point pos, normal;
        for (int k = 0; k < 3; ++k) {
            pos[k] = Read<int16_t>(data, v + 2 * k) * posScale;
            normal[k] = Read<uint8_t>(data, v + 18 - k) / 255. * 2 - 1;
        }
        if (bind)
            pos = TransformPoint(pos, *bind);
        if (mesh.kind == 6 || mesh.kind == 9) {
            pos = {pos[0], pos[2], -pos[1]};
            normal = {normal[0], normal[2], -normal[1]};
        }
        PutVertex(out, pos, normal, bias + Read<int16_t>(data, v + 8) * uvScale,
                  bias + Read<int16_t>(data, v + 10) * uvScale);
    }
}
void Component(Bytes& target, const Bytes& vertices, uint32_t dimension) {
    Append(target, uint32_t(vertices.size() / 32));
    Append(target, dimension);
    Append(target, dimension);
    target.insert(target.end(), vertices.begin(), vertices.end());
}
} // namespace
void MakeProps(Archive& archive, Files& files) {
    Bytes rounds, tool;
    Append(rounds, 0x524d3246u);
    Append(rounds, 2u);
    Append(rounds, 5u);
    Append(tool, 0x54523246u);
    Append(tool, 2u);
    Materials materials{archive, {}};
    for (const auto& mesh : meshes) {
        const auto& source = archive.Get(mesh.file);
        if (mesh.kind) {
            Append(rounds, uint32_t(mesh.kind));
            Append(rounds, uint32_t(mesh.parts.size()));
            for (const auto& part : mesh.parts) {
                Bytes vertices;
                Vertices(vertices, source, part, mesh, nullptr);
                Component(rounds, vertices, Size);
                materials.Bake(rounds, mesh.materials.at(part.material));
            }
        } else {
            auto binds = RatchetBasis(ReadRig(source)).second;
            for (size_t i = 0; i < mesh.materials.size(); ++i) {
                Bytes vertices;
                for (const auto& part : mesh.parts)
                    if (part.material == i)
                        Vertices(vertices, source, part, mesh, &binds.at(part.bone));
                Component(tool, vertices, Size);
                materials.Bake(tool, mesh.materials[i]);
            }
        }
    }
    Bytes ring;
    for (int i = 0; i < 32; ++i) {
        auto dot = [&](double radius, int step) {
            double angle = step * 3.14159265358979323846 / 16;
            double x = (step % 16 == 8) ? 0. : radius * std::cos(angle);
            double y = (step % 16 == 0) ? 0. : radius * std::sin(angle);
            PutVertex(ring, {x, y, 0}, {0, 0, 1}, 0, 0);
        };
        dot(.038, i);
        dot(.056, i);
        dot(.056, i + 1);
        dot(.038, i);
        dot(.056, i + 1);
        dot(.038, i + 1);
    }
    Component(tool, ring, 1);
    tool.insert(tool.end(), {86, 242, 219, 255});
    files.emplace("fc2vr_native_reload_rounds.bin", std::move(rounds));
    files.emplace("fc2vr_native_repair_tool.bin", std::move(tool));
}
} // namespace fc2::assets
