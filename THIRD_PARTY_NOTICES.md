# Third-party components

| Component | Where | License |
|---|---|---|
| OpenXR SDK headers (The Khronos Group) | `mod/third_party/openxr_include` | Apache-2.0 OR MIT |
| OpenXR loader `openxr_loader.dll` (The Khronos Group) | shipped in the release / launcher payload | Apache-2.0 |
| Dear ImGui (Omar Cornut) | `launcher/third_party/imgui` | MIT (see `LICENSE.txt` there) |
| jsmn JSON parser (Serge Zaitsev) | `launcher/third_party/jsmn/jsmn.h` | MIT (included in the header and the standalone launcher's resources) |
| WebXR Input Profiles controller models (Immersive Web Community Group) | Stereo calibration outlines in the mod | MIT, copyright 2019 Amazon. [License](mod/assets/controllers/LICENSE.md) and [source revision and hashes](mod/assets/controllers/provenance.json) |
| stb_vorbis (Sean Barrett and contributors) | `mod/third_party/stb/stb_vorbis.c` | MIT OR public domain, license included in the source. [Pinned revision](https://github.com/nothings/stb/blob/033efa1bcb750136ac98e997d53833b758e0089b/stb_vorbis.c) |
| LZMA SDK decoder (Igor Pavlov) | `launcher/src/lzma` | Public domain |
| FCSE native menu ABI/layout reference (jbebe/farcry-sdk, BÃ¡lint JuhÃ¡sz) | adapted in `mod/src/notebook*.cpp` and `mod/assets/notebook` | Unlicense; see `mod/assets/notebook/UNLICENSE.txt` |
| NVIDIA DLSS (NGX) runtime `nvngx_dlss.dll` | shipped in the release / launcher payload, not in this repository | Proprietary - NVIDIA RTX SDKs License (copy: `docs/NVIDIA-RTX-SDKs-License.txt`); not covered by the GPL |

NVIDIA, the NVIDIA logo and DLSS are trademarks and/or registered trademarks of NVIDIA Corporation in the U.S. and other countries.
This product uses NVIDIA DLSS technology. The NGX SDK itself (headers and static library) is not included; get it from https://github.com/NVIDIA/DLSS.

The native notebook reference is pinned to farcry-sdk commit
`e3211ba3601854960ab3898005f519adb2fe9337`. Its separate JackAll converter is an
external build prerequisite under CC BY-NC-SA 4.0, not bundled source or runtime
code. See `mod/assets/notebook/README.md` for provenance and reproduction. The
authored layouts reference existing game widgets/textures; they include no
extracted game graphics, fonts or packages.

The launcher and the in-game radio use lzokay by Jack Andersen to read LZO-compressed game assets.
The included version is pinned to commit `db2df1fcbebc2ed06c10f727f72567d40f06a2be`.
The standalone executable includes the MIT license as a Windows resource.
[Source](https://github.com/AxioDL/lzokay/tree/db2df1fcbebc2ed06c10f727f72567d40f06a2be) · [License](launcher/third_party/lzokay/LICENSE)

Far Cry® 2 is a trademark of Ubisoft Entertainment. This is an unofficial fan mod.
