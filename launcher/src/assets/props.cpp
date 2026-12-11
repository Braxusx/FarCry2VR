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
    Bytes field;
    Append(field, uint32_t(name.size()));
    field.insert(field.end(), name.begin(), name.end());
    field.push_back(0);
    auto it = std::search(data.begin(), data.end(), field.begin(), field.end());
    return it == data.end() ? 0 : size_t(it - data.begin()) + field.size();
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
    Pixel At(size_t x, size_t y, Tiling tile, size_t outputSize = Size) const {
        auto coordinate = [outputSize](size_t point, double repeat, size_t dimension) {
            double value = (point + .5) / outputSize * repeat;
            return size_t((value - std::floor(value)) * dimension) % dimension;
        };
        return pixels[coordinate(y, tile[1], height) * width + coordinate(x, tile[0], width)];
    }
};
// The crossbow overlay writes to the finished eye image. Apply its stock color
// multipliers in linear space and store display-ready RGB beside the linear gloss.
double LinearColor(double encoded) {
    return encoded <= .04045 ? encoded / 12.92 : std::pow((encoded + .055) / 1.055, 2.4);
}
double DisplayColor(double linear) {
    return linear <= .0031308 ? 12.92 * linear : 1.055 * std::pow(linear, 1. / 2.4) - .055;
}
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
    void Bake(Bytes& out, const Material& material, size_t dimension = Size, const Texture* gloss = nullptr) {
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
        const auto specUV = gloss ? Property<2>(d, "SpecularTiling1", {1, 1}) : Tiling{1, 1};
        auto flag = Property(d, "AlphaTestEnabled");
        bool alpha = flag && Read<uint32_t>(d, flag) != 0;
        for (size_t y = 0; y < dimension; ++y)
            for (size_t x = 0; x < dimension; ++x) {
                Pixel p = diffuse ? diffuse->At(x, y, uv, dimension) : Pixel{255, 255, 255, 255};
                Pixel m = mask ? mask->At(x, y, maskUV, dimension) : Pixel{};
                Pixel over = overlay && mask ? overlay->At(x, y, uv2, dimension) : Pixel{};
                for (int i = 0; i < 3; ++i) {
                    double tint = mask ? base[i] + (primary[i] - base[i]) * (m[2] / 255.f) : primary[i];
                    const double metal = p[i] / 255.f;
                    double value = (gloss ? LinearColor(metal) : metal) * tint;
                    if (mask && overlay) {
                        float mix = m[1] / 255.f;
                        const double layer = over[i] / 255.f;
                        value = value * (1.f - mix) + (gloss ? LinearColor(layer) : layer) * secondary[i] * mix;
                    }
                    if (gloss) value = DisplayColor(value);
                    out.push_back(uint8_t(std::nearbyint(std::clamp(value, 0., 1.) * 255)));
                }
                // The shaft is opaque. Store its masked specular level beside the diffuse color.
                if (gloss && mask) {
                    const unsigned highlight = gloss->At(x, y, specUV, dimension)[0];
                    out.push_back(uint8_t((highlight * m[2] + 127) / 255));
                } else out.push_back(alpha ? p[3] : 255);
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
void MakeCrossbowBolt(Archive& archive, Files& files) {
    const auto& mesh = archive.Get("arrow.xbg");
    const Texture feather(archive.Get("crossbow_feather_d.xbt")), metal(archive.Get("metal_01_d.xbt"));
    Require(feather.width == 512 && feather.height == 64 && metal.width == 256 && metal.height == 256,
            "Unsupported bolt texture dimensions.");
    // Offsets in the digest-verified retail LOD0. All three materials use a shared
    // 32-byte vertex stream; index values are relative to the start of that stream.
    struct Segment { uint16_t first, count, indexOffset, indexCount; };
    constexpr Segment segments[] = {{0,80,9136,264}, {80,32,9664,84}, {112,118,9832,414}};
    const float positionScale = Read<float>(mesh,14634);
    const float uvOrigin = Read<float>(mesh,14658), uvScale = Read<float>(mesh,14662);
    Bytes out;
    Append(out,0x42433246u);
    Append(out,1u);
    Append(out,3u);
    for (const auto& segment : segments) {
        const auto& texture = segment.first == 0 ? feather : metal;
        Append(out,uint32_t(segment.indexCount));
        Append(out,uint32_t(texture.width));
        Append(out,uint32_t(texture.height));
        for (size_t i=0; i<segment.indexCount; ++i) {
            const auto index = Read<uint16_t>(mesh,segment.indexOffset + 2*i);
            Require(index >= segment.first && index < segment.first + segment.count, "Invalid bolt mesh index.");
            const auto vertex = 1760 + size_t(index)*32;
            for (size_t axis=0; axis<3; ++axis) {
                float position = Read<int16_t>(mesh,vertex+2*axis)*positionScale;
                if (axis==1) position = float(double(position)-0.22);
                Append(out,position);
            }
            for (size_t axis=0; axis<3; ++axis)
                Append(out,(Read<uint8_t>(mesh,vertex+18-axis)/255.f)*2.f-1.f);
            for (size_t axis=0; axis<2; ++axis)
                Append(out,uvOrigin+Read<int16_t>(mesh,vertex+8+2*axis)*uvScale);
        }
        for (const auto& pixel : texture.pixels) out.insert(out.end(),pixel.begin(),pixel.end());
    }
    files.emplace("fc2vr_crossbow_bolt.bin",std::move(out));
}

void MakeCrossbowShaft(Archive& archive, Files& files) {
    archive.Get("arrow.xbg"); // Only for installations with the matching DLC bolt.
    Materials materials{archive, {}};
    Bytes finish;
    Append(finish, 0x53423246u);
    Append(finish, 1u);
    Append(finish, 512u);
    const Material shaft{"sdore2-m-2008091064466581.xbm", "CROSSBOW_BLACK_METAL", "metal_01_d.xbt",
                         "dirtrust_03_d.xbt", "crossbow_metal_state01_m.xbt"};
    materials.Bake(finish, shaft, 512, materials.Get("infra_bridges_metal_s.xbt"));
    files.emplace("fc2vr_crossbow_shaft.bin", std::move(finish));
}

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
