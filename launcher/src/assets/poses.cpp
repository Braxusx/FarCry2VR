#include "animation.h"
#include <algorithm>

namespace fc2::assets {
namespace {
struct Hand {
    uint32_t key;
    Matrix wrist;
    std::vector<Matrix> fingers;
};
using Hands = std::vector<Hand>;
void PutMatrix(Bytes& out, const Matrix& m) {
    for (const auto& row : m.v)
        for (double value : row) {
            Require(std::isfinite(value), "Non-finite sampled pose.");
            // Affine inverses and retargeting can leave roundoff in logical zeros.
            Append(out, static_cast<float>(std::abs(value) < 1e-14 ? 0 : value));
        }
}
Bytes Pack(const Hands& hands) {
    Bytes out;
    Append(out, 0x504e3246u);
    Append(out, 1u);
    Append(out, uint32_t(hands.size()));
    for (const auto& hand : hands) {
        Require(hand.fingers.size() == 15, "Invalid hand joint count.");
        Append(out, hand.key);
        PutMatrix(out, hand.wrist);
        for (const auto& finger : hand.fingers)
            PutMatrix(out, finger);
    }
    return out;
}
struct Reload {
    const char *tag, *model;
    uint32_t key;
    const char* handle;
    int magazine, charge;
};
const Reload reloads[] = {{"prak4", "ak47", 0x003d369c, "SLIDE", 24, 64},
                          {"prfal", "fn_fal", 0x03c7fc2e, "SLIDE", 40, 64},
                          {"prg3k", "g3ka4", 0x4d786da0, "ACCESSORY", 40, 64},
                          {"prm16", "m16", 0x754de9d0, "STOCK", 40, 72},
                          {"se6p9", "6p9", 0x08c66af9, "SLIDE", 28, 40},
                          {"semak", "makarov", 0x4e25cb7b, "SLIDE", 28, 40},
                          {"sep45", "star_model_p", 0x1caea95c, "SLIDE", 40, 48},
                          {"sedea", "deserteagle", 0x2fa6d47e, "SLIDE", 24, 32},
                          {"seuzi", "uzi", 0x926f7164, "SLIDE", 24, 64},
                          {"semac", "mac10", 0x3a634882, "SLIDE", 24, 56},
                          {"prusa", "usas12", 0xc27eac88, "ACCESSORY", 24, 56},
                          {"spas5", "as50", 0xdee682f4, "SLIDE", 64, 104},
                          {"spdra", "dragunov", 0xd3f3fb35, "SLIDE", 48, 72},
                          {"spm19", "sniper_m1903", 0x3f2a9792, "SLIDE", 36, 16},
                          {"semp5", "mp5_sd3", 0x388ad603, "ACCESSORY", 40, 65}};
struct Special {
    const char *model, *tag, *action;
    int frame, block, part;
    bool anchored;
};
const Special special[] = {
    {"spas12", "prspa", "reloadcycle", 6, 0, 2, false}, {"spas12", "prspa", "reloadend", 30, 0, 1, true},
    {"dart_rifle", "sp389", "reload", 38, 2, 0, false}, {"dart_rifle", "sp389", "reload", 17, 0, 3, true},
    {"pkm", "sppkm", "reload", 52, 0, 2, false},        {"pkm", "sppkm", "reload", 23, 0, 4, true},
    {"m249", "spsaw", "reload", 54, 0, 12, false},      {"m249", "spsaw", "reload", 24, 0, 11, true},
    {"mgl140", "prmgl", "reload", 96, 0, 3, false},     {"mgl140", "prmgl", "reload", 53, 0, 2, true},
    {"mortar", "spmrt", "reload", 10, 1, 0, false},     {"flare_gun", "eqflar", "reload", 41, 1, 0, false},
    {"flare_gun", "eqflar", "reload", 22, 0, 2, true},  {"lpo_50", "splpo", "aimcycle", 0, 0, 5, false}};
const Rig loose = {{"", -1, {0, 0, 0, 1}, {0, 0, 0}}};
const Matrix mirror = Axes(1, 1, -1);
std::vector<Matrix> MirrorFingers(std::vector<Matrix> fingers) {
    for (auto& m : fingers)
        m = mirror * m * mirror;
    return fingers;
}
size_t FindBone(const Rig& rig, const std::string& name) {
    auto at = std::find_if(rig.begin(), rig.end(), [&](const Bone& b) { return b.name == name; });
    Require(at != rig.end(), "Missing prop component.");
    return at - rig.begin();
}
class Sampler {
    Archive& archive;
    Rig character;
    std::vector<std::string> order;
    std::map<std::string, Rig> rigs;
    std::map<std::string, Clip> clips;

  public:
    explicit Sampler(Archive& a)
        : archive(a), character(ReadRig(a.Get("warren_avatar.xbg"))),
          order(ReadAnimationOrder(a.Get("pelvis_ref.skeleton"))) {}
    const Rig& Model(const std::string& name) {
        auto it = rigs.find(name);
        if (it == rigs.end())
            it = rigs.emplace(name, ReadRig(archive.Get(name + ".xbg"))).first;
        return it->second;
    }
    Pose At(const std::string& name, int frame) {
        auto it = clips.find(name);
        if (it == clips.end())
            it = clips.try_emplace(name, archive.Get(name)).first;
        return Pose(character, order, it->second, frame);
    }
    Pose Weapon(const std::string& tag, int frame, const std::string& action = "reload") {
        std::string suffix = tag == "eqflar" ? "nowep_i1_eqflar" : tag + "_i1";
        return At("1stge_uppb_" + action + "_+000fw_" + suffix + ".mab", frame);
    }
    Matrix Component(const Pose& pose, const char* model, const char* part) {
        const auto& rig = Model(model);
        return pose.InHand(pose.Parts(rig).at(FindBone(rig, part)));
    }
};
void Add(Files& files, const std::string& name, const Hands& hands) {
    files.emplace("fc2vr_native_" + name + ".bin", Pack(hands));
}
Hands Select(const Hands& hands, std::initializer_list<int> indices) {
    Hands selected;
    for (auto i : indices)
        selected.push_back(hands.at(i));
    return selected;
}
void ReloadPoses(Sampler& sample, Files& files) {
    Hands magazines, charges, tracked, pickup;
    for (const Reload& r : reloads) {
        const std::string tag = r.tag;
        Pose mag = sample.Weapon(tag, r.magazine, tag == "spm19" ? "reloadempty" : "reload");
        magazines.push_back({r.key, sample.Component(mag, r.model, "CLIP"), mag.Fingers()});
        Pose pose = sample.Weapon(tag, r.charge, tag == "spm19" ? "reloadregular" : "reload");
        Matrix part = sample.Component(pose, r.model, r.handle), wrist = Inverse(part);
        auto fingers = pose.Fingers();
        if (tag == "prm16") {
            auto right = pose.Fingers('R');
            fingers = MirrorFingers(right);
            Matrix rightWrist = Inverse(part * pose.Wrist());
            wrist = Axes(1, -1, -1) * rightWrist;
            auto contact = [](const std::vector<Matrix>& joints, const Matrix& m) {
                Point p;
                for (int i = 0; i < 3; ++i)
                    p[i] = (joints[2][3][i] + joints[14][3][i]) * .5;
                return TransformPoint(p, m);
            };
            Point a = contact(right, rightWrist), b = contact(fingers, wrist);
            for (int i = 0; i < 3; ++i)
                wrist[3][i] += a[i] - b[i];
        }
        charges.push_back({r.key, wrist, fingers});
        tracked.push_back({r.key, {}, fingers});
    }
    for (auto i : {5, 4, 6, 7}) {
        const auto& r = reloads[i];
        auto pose = sample.Weapon(r.tag, r.magazine - 8);
        pickup.push_back({r.key, sample.Component(pose, r.model, "CLIP"), pose.Fingers()});
    }
    Add(files, "charging_grips", Hands(charges.begin(), charges.begin() + 8));
    Add(files, "charging_grips_extended", charges);
    Add(files, "charging_poses", Select(tracked, {0, 1, 2, 3, 4, 7, 5, 6}));
    Add(files, "magazine_poses", Hands(magazines.begin(), magazines.begin() + 4));
    Add(files, "magazine_poses_extended",
        Select(magazines, {0, 1, 2, 3, 8, 9, 10, 11, 12, 13, 14, 5, 4, 6, 7}));
    Add(files, "pistol_magazine_pickup", pickup);
    Hands support;
    auto addSupport = [&](const char* tag, uint32_t key, const char* action) {
        auto p = sample.Weapon(tag, 0, action);
        support.push_back({key, p.Wrist(), p.Fingers()});
    };
    for (int i : {4, 5, 6, 8, 9})
        addSupport(reloads[i].tag, reloads[i].key, "aimironcycle");
    addSupport("eqflar", 0xb689f8be, "aimironcycle");
    addSupport("sedea", reloads[7].key, "recoil2aimironsight");
    Add(files, "pistol_pose", support);
}
void SpecialPoses(Sampler& sample, Files& files) {
    Hands hands;
    for (const auto& s : special) {
        auto pose = sample.Weapon(s.tag, s.frame, s.action);
        auto& rig = s.block ? loose : sample.Model(s.model);
        Matrix obj =
            pose.InHand(pose.Parts(rig, s.block, -1, std::string(s.model) == "m249").at(s.part), s.block);
        uint32_t key = uint32_t(hands.size() + 1);
        Point center = {.071, .022, s.anchored ? 0. : .002};
        double norm = std::hypot(obj[3][0] - center[0], obj[3][1] - center[1], obj[3][2] - center[2]);
        if (s.anchored) {
            if (norm > .17)
                for (int j = 0; j < 3; ++j)
                    obj[3][j] = center[j] + (obj[3][j] - center[j]) * .17 / norm;
            obj = Inverse(obj);
        } else {
            if (key == 12 || key == 14 || norm > .19) {
                obj[3][0] = .075;
                obj[3][1] = .027;
                obj[3][2] = 0;
            }
            if (key == 3 || key == 9 || key == 11 || key == 12) {
                Matrix axes = {{{0, 1, 0, 0}, {-1, 0, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
                for (int i = 0; i < 3; ++i)
                    std::copy_n(axes[i], 3, obj[i]);
            }
        }
        hands.push_back({key, obj, pose.Fingers()});
    }
    Add(files, "special_reload_pose", hands);
}
size_t Element(const Clip& clip, const std::string& name, const std::string& parent) {
    for (size_t i = 0; i < clip.elements.size(); ++i)
        if ((name.empty() || clip.elements[i].first == name) && clip.elements[i].second == parent)
            return i;
    throw std::runtime_error("Missing prop attachment.");
}
void RocketPoses(Sampler& sample, Files& files) {
    auto rpg = sample.Weapon("sprpg", 68);
    size_t block = Element(rpg.clip, "", "R Hand");
    Hands hands = {{1, rpg.InHand(rpg.Parts(loose, block).front(), block), rpg.Fingers()}};
    for (uint32_t key : {2u, 3u}) {
        auto pose = sample.Weapon("spgus", key == 2 ? 120 : 56);
        auto prop = key == 2 ? pose.Parts(loose, 1).front() : pose.Parts(sample.Model("carl_gustaf")).at(2);
        auto relative =
            Axes(-1, 1, 1) * prop * pose.body.at("Camera") * Inverse(pose.body.at("R Hand")) * mirror;
        hands.push_back({key, key == 2 ? relative : Inverse(relative), MirrorFingers(pose.Fingers('R'))});
    }
    auto round = sample.Weapon("sem79", 48);
    auto muzzle =
        round.Parts(loose, 1, 10).front() * round.body.at("R Hand") * Inverse(round.body.at("L Hand"));
    hands.push_back({4, muzzle, round.Fingers()});
    auto grasp = sample.Weapon("sem79", 8);
    Matrix wrist = grasp.body.at("L Hand") * Inverse(grasp.body.at("R Hand"));
    hands.push_back({5, wrist, grasp.Fingers()});
    hands.push_back({6, wrist * Inverse(grasp.Parts(sample.Model("m79")).at(2)), grasp.Fingers()});
    Add(files, "rocket_pose", hands);
}
} // namespace
void MakeCrossbowGrip(Archive& archive, Files& files) {
    Sampler sampler(archive);
    const auto idle = sampler.At("dlc1_1stge_uppb_aimcycle_+000fw_spcrb_i1.mab", 0);
    const auto block = Element(idle.clip, "dlc1_crossbow", "R Hand");
    const auto mount = idle.Parts(sampler.Model("dlc1_crossbow"), block).front();
    Add(files, "crossbow_grip", {{1, mount, idle.Fingers('R')}, {2, idle.Wrist(), idle.Fingers('L')}});
}
void MakePoses(Archive& archive, Files& files) {
    Sampler sample(archive);
    ReloadPoses(sample, files);
    SpecialPoses(sample, files);
    RocketPoses(sample, files);
    auto grenade = sample.At("3rdge_fulb_throwstand_+000fw_grfra_i1.mab", 0);
    auto grip = MirrorFingers(grenade.Fingers('R'));
    Add(files, "throw_pose", {{1, {}, grip}, {2, {}, grip}});
    auto shell = sample.Weapon("prith", 8, "reloadcycle");
    Add(files, "shell_pose",
        {{0x29630135, shell.InHand(shell.Parts(sample.Model("ithaca")).at(1)), shell.Fingers()}});
    auto repair = sample.At("ratchet-datsun.mab", 16);
    auto basis = RatchetBasis(sample.Model("ratchet")).first;
    auto wrist = Inverse(basis * repair.Parts(loose).front());
    wrist[3][0] += .155;
    wrist[3][2] += .300;
    Add(files, "repair_pose", {{0x79b18f6c, wrist, repair.Fingers('R')}});

    auto deploy = sample.At("1stge_uppb_aimironcycle_nodir_spmrt_i1.mab", 0);
    auto parts = deploy.Parts(sample.Model("mortar"));
    Matrix turn = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}}};
    Matrix base = parts.front() * deploy.body.at("Pelvis") * turn;
    std::fill_n(base[3], 3, 0.);
    Bytes mortar;
    Append(mortar, 0x504d4346u);
    Append(mortar, 2u);
    PutMatrix(mortar, base);
    for (const auto& part : parts)
        PutMatrix(mortar, part * Inverse(parts.front()));
    auto plant = sample.At("3rdge_uppb_plant_+000fw_spmrt_i1.mab", 10);
    size_t block = Element(plant.clip, "shell", "L Hand");
    // Store the planted right wrist relative to the moving tube, in the same
    // character frame as the original deployed hand animation.
    const Matrix rightWrist = deploy.body.at("R Hand") * Inverse(parts.at(4) * deploy.body.at("Pelvis"));
    auto hand = Pack({{11, plant.Parts(loose, block).front(), plant.Fingers()},
                      {12, rightWrist, deploy.Fingers('R')}});
    mortar.insert(mortar.end(), hand.begin(), hand.end());
    files.emplace("fc2vr_native_mortar_pose.bin", std::move(mortar));
}
} // namespace fc2::assets
