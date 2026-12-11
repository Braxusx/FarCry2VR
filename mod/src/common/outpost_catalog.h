#pragma once
#include <cstddef>
#include <cstdint>

// Authored guard identities cross-checked against the identical stock GOG and Steam campaign sector resources.
// Trial includes isolated main-layer rosters; nearby ambiguous and mission actors exclude a post.
namespace fc2vr::outposts::catalog {
struct Guard { std::uint64_t entityId; std::uint32_t layerHash; std::uint16_t sector; std::uint8_t world, outpost; };
struct Outpost { std::uint32_t key; std::uint16_t begin, count; std::uint8_t world; const char* name; };
inline constexpr Guard kGuards[] = {
    {2054241962529138648ull, 0xbf28cd64u, 3090, 1, 0}, // Blue_Faction.Assault_Nubian_10
    {2054227537235551188ull, 0xbf28cd64u, 3090, 1, 0}, // Blue_Faction.Assault_Nubian_9
    {2054257376541811377ull, 0xbf28cd64u, 2216, 1, 1}, // Blue_Faction.ShotgunMan_Caucasian_0
    {2054257376181101227ull, 0xbf28cd64u, 2216, 1, 1}, // Blue_Faction.Assault_Nubian_25
    {2054324489503645809ull, 0xbf28cd64u, 2216, 1, 1}, // Blue_Faction.Assault_Caucasian_51
    {2053938690834569127ull, 0xbf28cd64u, 2438, 1, 2}, // Blue_Faction.Assault_Caucasian_43
    {2054324713271860116ull, 0xbf28cd64u, 2438, 1, 2}, // Blue_Faction.Assault_Nubian_6
    {2054063198813815859ull, 0xbf28cd64u, 2438, 1, 2}, // Blue_Faction.ShotgunMan_Caucasian_3
    {2055612263856883708ull, 0xbf28cd64u, 2438, 1, 2}, // Blue_Faction.ShotgunMan_Nubian_2
    {2053938690484344735ull, 0xbf28cd64u, 2438, 1, 2}, // Blue_Faction.Sniper_Caucasian_1
    {2057189413324095590ull, 0xbf28cd64u, 3715, 2, 3}, // Blue_Faction.Assault_Caucasian_32
    {2057189415058440342ull, 0xbf28cd64u, 3715, 2, 3}, // Blue_Faction.LightMachineGunner_Nubian_14
    {2053840562926136813ull, 0xbf28cd64u, 3715, 2, 3}, // Blue_Faction.Assault_Nubian_7
    {2053840562921942504ull, 0xbf28cd64u, 3715, 2, 3}, // Blue_Faction.Assault_Nubian_22
    {2053750138429513209ull, 0xbf28cd64u, 3715, 2, 3}, // Blue_Faction.Assault_Caucasian_1
    {2053840442929193718ull, 0xbf28cd64u, 4027, 1, 4}, // Blue_Faction.Assault_Caucasian_41
    {2053840442943873787ull, 0xbf28cd64u, 4028, 1, 4}, // Blue_Faction.Assault_Caucasian_42
    {2053840442948068096ull, 0xbf28cd64u, 4028, 1, 4}, // Blue_Faction.Assault_Caucasian_43
    {2053840442954359562ull, 0xbf28cd64u, 4107, 1, 4}, // Blue_Faction.Assault_Caucasian_44
    {2054033758924833660ull, 0xbf28cd64u, 4107, 1, 4}, // Blue_Faction.Sniper_Caucasian_5
    {2053788790299820836ull, 0xbf28cd64u, 3074, 2, 5}, // Blue_Faction.Assault_Caucasian_30
    {2053788905129378644ull, 0xbf28cd64u, 3074, 2, 5}, // Blue_Faction.Assault_Caucasian_31
    {2057189318149046067ull, 0xbf28cd64u, 3075, 2, 5}, // Blue_Faction.LightMachineGunner_Nubian_13
    {2057189320686600031ull, 0xbf28cd64u, 3075, 2, 5}, // Blue_Faction.ShotgunMan_Caucasian_7
    {2057189319013072707ull, 0xbf28cd64u, 3075, 2, 5}, // Blue_Faction.ShotgunMan_Caucasian_6
    {2053859791586992127ull, 0xbf28cd64u, 4932, 1, 6}, // Blue_Faction.Assault_Nubian_18
    {2054053611853317612ull, 0xbf28cd64u, 4932, 1, 6}, // Blue_Faction.ShotgunMan_Caucasian_0
    {2053772898587382654ull, 0xbf28cd64u, 4932, 1, 6}, // Blue_Faction.Assault_Nubian_17
    {2054780657380373325ull, 0xbf28cd64u, 3339, 1, 7}, // Faction_01.Grunt_146
    {2053619034083038298ull, 0xbf28cd64u, 3339, 1, 7}, // Blue_Faction.ShotgunMan_Nubian_3
    {2053619263157049408ull, 0xbf28cd64u, 3339, 1, 7}, // Faction_01.Grunt_145
    {2053619034091426919ull, 0xbf28cd64u, 3339, 1, 7}, // Faction_01.Grunt_142
    {2054102903053887116ull, 0xbf28cd64u, 3878, 1, 8}, // Blue_Faction.Assault_Caucasian_2
    {2054102895044863593ull, 0xbf28cd64u, 3959, 1, 8}, // Blue_Faction.Assault_Caucasian_16
    {2054050288328770433ull, 0xbf28cd64u, 3959, 1, 8}, // Blue_Faction.Assault_Nubian_12
    {2056067995754578001ull, 0xbf28cd64u, 2772, 1, 9}, // Blue_Faction.ShotgunMan_Caucasian_16
    {2056067996666839165ull, 0xbf28cd64u, 2772, 1, 9}, // Blue_Faction.ShotgunMan_Caucasian_15
    {2056067997172252827ull, 0xbf28cd64u, 2772, 1, 9}, // Blue_Faction.Assault_Caucasian_34
    {2056065634906686348ull, 0xbf28cd64u, 2772, 1, 9}, // Blue_Faction.Assault_Nubian_16
    {2054328008510020955ull, 0xbf28cd64u, 2037, 1, 10}, // Blue_Faction.Assault_Caucasian_50
    {2052858062475102728ull, 0xbf28cd64u, 2037, 1, 10}, // Blue_Faction.ShotgunMan_Nubian_3
    {2053272807837542224ull, 0xbf28cd64u, 2037, 1, 10}, // Blue_Faction.Assault_Nubian_19
    {2054107353770367606ull, 0xbf28cd64u, 2899, 2, 11}, // Blue_Faction.Assault_Caucasian_61
    {2054107350949698158ull, 0xbf28cd64u, 2899, 2, 11}, // Blue_Faction.ShotgunMan_Nubian_10
    {2054107349529926246ull, 0xbf28cd64u, 2899, 2, 11}, // Blue_Faction.LightMachineGunner_Nubian_2
    {2054120054892528569ull, 0xbf28cd64u, 2357, 2, 12}, // Blue_Faction.Assault_Nubian_28
    {2053909826733348149ull, 0xbf28cd64u, 2357, 2, 12}, // Blue_Faction.Assault_Nubian_11
    {2055475839190960004ull, 0xbf28cd64u, 2357, 2, 12}, // Blue_Faction.ShotgunMan_Caucasian_7
    {2055845252782098294ull, 0xbf28cd64u, 2349, 2, 13}, // Blue_Faction.Assault_Caucasian_63
    {2055805879023854910ull, 0xbf28cd64u, 2349, 2, 13}, // Blue_Faction.LightMachineGunner_Nubian_23
    {2054093724775876012ull, 0xbf28cd64u, 2429, 2, 13}, // Blue_Faction.RocketMan_Nubian_0
    {2054329033872643171ull, 0xbf28cd64u, 2429, 2, 13}, // Blue_Faction.ShotgunMan_Caucasian_19
    {2058278191096676622ull, 0xbf28cd64u, 4579, 2, 14}, // Blue_Faction.ShotgunMan_Nubian_1
    {2055113176952868181ull, 0xbf28cd64u, 4579, 2, 14}, // Blue_Faction.Assault_Nubian_6
    {2054133768924434421ull, 0xbf28cd64u, 4579, 2, 14}, // Blue_Faction.LightMachineGunner_Caucasian_1
    {2054133772726571009ull, 0xbf28cd64u, 4579, 2, 14}, // Blue_Faction.Assault_Caucasian_10
    {2058278189454606599ull, 0xbf28cd64u, 4659, 2, 14}, // Blue_Faction.ShotgunMan_Caucasian_3
    {2054298241597441132ull, 0xbf28cd64u, 1816, 1, 15}, // Blue_Faction.Assault_Caucasian_45
    {2054324489507840118ull, 0xbf28cd64u, 1816, 1, 15}, // Blue_Faction.Assault_Nubian_29
    {2054298241565983815ull, 0xbf28cd64u, 1816, 1, 15}, // Blue_Faction.ShotgunMan_Nubian_9
    {2054091242517562203ull, 0xbf28cd64u, 4518, 2, 16}, // Blue_Faction.ShotgunMan_Nubian_0
    {2054091244990104419ull, 0xbf28cd64u, 4518, 2, 16}, // Blue_Faction.RocketMan_Nubian_0
    {2058295027427181482ull, 0xbf28cd64u, 4598, 2, 16}, // Blue_Faction.Assault_Caucasian_76
    {2055873149511184288ull, 0xbf28cd64u, 2362, 1, 17}, // Blue_Faction.ShotgunMan_Caucasian_0
    {2055873148919787386ull, 0xbf28cd64u, 2362, 1, 17}, // Blue_Faction.Assault_Nubian_17
    {2055873151146962868ull, 0xbf28cd64u, 2362, 1, 17}, // Blue_Faction.Assault_Caucasian_60
    {2058323294488102735ull, 0xbf28cd64u, 3410, 2, 18}, // Blue_Faction.Assault_Nubian_8089
    {2055197567043516242ull, 0xbf28cd64u, 3410, 2, 18}, // Blue_Faction.LightMachineGunner_Caucasian_6
    {2058323295280826198ull, 0xbf28cd64u, 3410, 2, 18}, // Blue_Faction.Assault_Caucasian_39
    {2058323293219325768ull, 0xbf28cd64u, 3410, 2, 18}, // Blue_Faction.ShotgunMan_Caucasian_24
    {2054189410435466729ull, 0xbf28cd64u, 3410, 2, 18}, // Blue_Faction.ShotgunMan_Nubian_33
    {2056153487323974418ull, 0xbf28cd64u, 3958, 2, 19}, // Blue_Faction.ShotgunMan_Caucasian_12
    {2056165953948880780ull, 0xbf28cd64u, 3958, 2, 19}, // Blue_Faction.Assault_Nubian_54
    {2056153488167029538ull, 0xbf28cd64u, 3958, 2, 19}, // Blue_Faction.Assault_Nubian_55
    {2056153160879191152ull, 0xbf28cd64u, 3958, 2, 19}, // Blue_Faction.LightMachineGunner_Caucasian_15
    {2055679300115392601ull, 0xbf28cd64u, 3174, 1, 20}, // Blue_Faction.ShotgunMan_Nubian_15
    {2054119508972413043ull, 0xbf28cd64u, 3174, 1, 20}, // Blue_Faction.Sniper_Nubian_2
    {2054050622409278538ull, 0xbf28cd64u, 3175, 1, 20}, // Blue_Faction.Assault_Caucasian_16
    {2054050620683322412ull, 0xbf28cd64u, 3175, 1, 20}, // Blue_Faction.Assault_Caucasian_15
    {2054050623132795992ull, 0xbf28cd64u, 3175, 1, 20}, // Blue_Faction.ShotgunMan_Nubian_14
    {2056273407091148774ull, 0xbf28cd64u, 4282, 2, 21}, // Blue_Faction.ShotgunMan_Nubian_17
    {2055969583627532865ull, 0xbf28cd64u, 4282, 2, 21}, // Blue_Faction.LightMachineGunner_Caucasian_8
    {2056265717950477248ull, 0xbf28cd64u, 4282, 2, 21}, // Blue_Faction.ShotgunMan_Caucasian_14
    {2056070321135426082ull, 0xbf28cd64u, 4282, 2, 21}, // Blue_Faction.ShotgunMan_Nubian_18
    {2055969578801986097ull, 0xbf28cd64u, 4362, 2, 21}, // Blue_Faction.Assault_Caucasian_24
    {2056265834550035312ull, 0xbf28cd64u, 4362, 2, 21}, // Blue_Faction.Assault_Caucasian_67
    {2054301926253664526ull, 0xbf28cd64u, 3310, 2, 22}, // Blue_Faction.Assault_Caucasian_73
    {2054301925498689736ull, 0xbf28cd64u, 3310, 2, 22}, // Blue_Faction.Assault_Caucasian_25
    {2054301927407098216ull, 0xbf28cd64u, 3310, 2, 22}, // Blue_Faction.ShotgunMan_Caucasian_10
    {2054301937767029156ull, 0xbf28cd64u, 3230, 2, 22}, // Blue_Faction.Sniper_Caucasian_1
    {2054021845501359538ull, 0xbf28cd64u, 4040, 1, 23}, // Blue_Faction.Assault_Caucasian_14
    {2054021844385674664ull, 0xbf28cd64u, 4040, 1, 23}, // Blue_Faction.Assault_Caucasian_37
    {2054021889499608512ull, 0xbf28cd64u, 4040, 1, 23}, // Blue_Faction.Sniper_Caucasian_0
    {2054021844375188898ull, 0xbf28cd64u, 4040, 1, 23}, // Blue_Faction.Assault_Caucasian_27
    {2056662332517410911ull, 0xbf28cd64u, 3973, 2, 24}, // Blue_Faction.RocketMan_Caucasian_1
    {2055946075656753428ull, 0xbf28cd64u, 4053, 2, 24}, // Blue_Faction.Assault_Nubian_105
    {2055946053548576948ull, 0xbf28cd64u, 4053, 2, 24}, // Blue_Faction.Assault_Caucasian_25
    {2055946053567451370ull, 0xbf28cd64u, 4053, 2, 24}, // Blue_Faction.Sniper_Nubian_11
    {2055999165093171338ull, 0xbf28cd64u, 4917, 1, 25}, // Blue_Faction.Assault_Caucasian_82
    {2055969245818315487ull, 0xbf28cd64u, 4917, 1, 25}, // Blue_Faction.Assault_Caucasian_64
    {2055999163878920300ull, 0xbf28cd64u, 4917, 1, 25}, // Blue_Faction.Assault_Caucasian_81
    {2055969244727796417ull, 0xbf28cd64u, 4997, 1, 25}, // Blue_Faction.Assault_Caucasian_63
    {2055969310790181635ull, 0xbf28cd64u, 4997, 1, 25}, // Blue_Faction.Assault_Caucasian_65
    {2055969242525786789ull, 0xbf28cd64u, 4997, 1, 25}, // Blue_Faction.Assault_Caucasian_62
    {2054324806412670364ull, 0xbf28cd64u, 2045, 2, 26}, // Blue_Faction.ShotgunMan_Nubian_0
    {2054324808868435380ull, 0xbf28cd64u, 2045, 2, 26}, // Blue_Faction.ShotgunMan_Nubian_18
    {2054324807914231208ull, 0xbf28cd64u, 2045, 2, 26}, // Blue_Faction.Assault_Caucasian_47
    {2054324807108924834ull, 0xbf28cd64u, 2045, 2, 26}, // Blue_Faction.Assault_Caucasian_46
    {2054054225217848840ull, 0xbf28cd64u, 4539, 1, 27}, // Blue_Faction.Assault_Caucasian_34
    {2054054097325131262ull, 0xbf28cd64u, 4539, 1, 27}, // Blue_Faction.Assault_Nubian_45
    {2052762011500021783ull, 0xbf28cd64u, 4539, 1, 27}, // Faction_01.Grunt_103
    {2054271202140102581ull, 0xbf28cd64u, 4539, 1, 27}, // Blue_Faction.Sniper_Caucasian_5
    {2053666961165915719ull, 0xbf28cd64u, 2742, 1, 28}, // Faction_01.Grunt_109
    {2051618177684607012ull, 0xbf28cd64u, 2742, 1, 28}, // Faction_01.Grunt_30
    {2051618177537806362ull, 0xbf28cd64u, 2742, 1, 28}, // Faction_01.Grunt_29
    {2053647117930467704ull, 0xbf28cd64u, 2742, 1, 28}, // Faction_01.Grunt_105
    {2054301927197382991ull, 0xbf28cd64u, 2750, 2, 29}, // Blue_Faction.ShotgunMan_Caucasian_9
    {2054301927216257364ull, 0xbf28cd64u, 2750, 2, 29}, // Blue_Faction.Assault_Caucasian_41
    {2054301870062573638ull, 0xbf28cd64u, 2750, 2, 29}, // Blue_Faction.ShotgunMan_Nubian_11
    {2054301925270100153ull, 0xbf28cd64u, 2830, 2, 29}, // Blue_Faction.Assault_Caucasian_57
};
inline constexpr Outpost kOutposts[] = {
    {0x9432cfb0u, 0, 2, 1, "w1_c_4/MANUAL9"},
    {0xa9bfe2c4u, 2, 3, 1, "w1_d_4/HXSSlOb"},
    {0x4c65f2f8u, 5, 5, 1, "w1_d_3/GbiIMiI"},
    {0xde8c8162u, 10, 5, 2, "w2_c_3/LFhIFxs"},
    {0xff7c43b9u, 15, 5, 1, "w1_b_2/OIIhVVl"},
    {0xde7713f6u, 20, 5, 2, "w2_c_3/HwwkKoZ"},
    {0xf7d61e32u, 25, 3, 1, "w1_b_4/eRcBtXd"},
    {0x9ae94782u, 28, 4, 1, "w1_c_4/MANUAL1"},
    {0xe96a4030u, 32, 3, 1, "w1_b_3/gHDgrhW"},
    {0x79716b5au, 35, 4, 1, "w1_c_4/gjimGzh"},
    {0xa5c62668u, 39, 3, 1, "w1_d_3/NIVuGHw"},
    {0x3488f5ceu, 42, 3, 2, "w2_c_2/cLFWVlX"},
    {0xbbdca4a3u, 45, 3, 2, "w2_d_3/bQWEuCC"},
    {0xb57c3da2u, 48, 4, 2, "w2_d_2/jkVYWAD"},
    {0xc849346cu, 52, 5, 2, "w2_b_2/QJdOXIo"},
    {0x00a207b7u, 57, 3, 1, "w1_d_4/gvGVKfz"},
    {0xc3a08f57u, 60, 3, 2, "w2_b_3/xLhGJXW"},
    {0x4eba6e72u, 63, 3, 1, "w1_d_3/MANUAL2"},
    {0xb3f42eb0u, 66, 5, 2, "w2_c_4/OsCDvdO"},
    {0x521699e1u, 71, 4, 2, "w2_b_3/gHDgrh2"},
    {0xf795117au, 75, 5, 1, "w1_c_4/saMEwwJ"},
    {0xb0017536u, 80, 6, 2, "w2_b_3/XTcpkFE"},
    {0x2e145de3u, 86, 4, 2, "w2_c_2/pkgFLup"},
    {0xf359a1b8u, 90, 4, 1, "w1_b_3/iHKTEgk"},
    {0xe842cfadu, 94, 4, 2, "w2_b_4/KWNKSQv"},
    {0xd108bd46u, 98, 6, 1, "w1_b_3/YmdIQYu"},
    {0x0d207d53u, 104, 4, 2, "w2_d_3/NSGLSdR"},
    {0x2697ea24u, 108, 4, 1, "w1_b_4/oVnJwQD"},
    {0x64b68ebau, 112, 4, 1, "w1_c_2/LurHEEM"},
    {0xef68d26cu, 116, 4, 2, "w2_c_2/fGYTnZH"},
};
inline constexpr std::size_t kGuardCount=sizeof(kGuards)/sizeof(kGuards[0]);
inline constexpr std::size_t kOutpostCount=sizeof(kOutposts)/sizeof(kOutposts[0]);
static_assert(kGuardCount==120 && kOutpostCount==30, "Unexpected stock outpost catalog size");
// SHA256 of LE32 count, then each world byte, LE32 key/count and LE64 guard IDs.
inline constexpr std::uint8_t kLogicalSha256[32] = {0x7b,0x3d,0x47,0xda,0x10,0x26,0x6d,0x58,0x74,0x2e,0xe9,0x3c,0x5d,0xc0,0xf7,0x0c,0x06,0x60,0x57,0xdb,0xae,0xbd,0x36,0x5a,0x9d,0x0e,0x84,0x17,0x70,0x11,0x25,0xea};
} // namespace fc2vr::outposts::catalog
