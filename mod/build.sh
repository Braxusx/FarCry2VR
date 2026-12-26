#!/bin/sh
set -e
# TC = the bin folder of llvm-mingw (https://github.com/mstorsjo/llvm-mingw), e.g. TC=$HOME/llvm-mingw/bin sh build.sh
TC=${TC:?set TC to the llvm-mingw bin folder}
cd "$(dirname "$0")"
CXX=$TC/i686-w64-mingw32-clang++
REPO_ROOT=$(cd .. && { pwd -W 2>/dev/null || pwd; })
BUILD_ID=$(git rev-parse --short=12 HEAD 2>/dev/null || printf source-archive)
NOTEBOOK_ASSETS=${NOTEBOOK_ASSETS:?set NOTEBOOK_ASSETS to the generated notebook header directory; see mod/assets/notebook/README.md}
test -f "$NOTEBOOK_ASSETS/notebook_assets_generated.h"
test -f "$NOTEBOOK_ASSETS/notebook_strings_generated.h"
mkdir -p build
TEST_FLAGS=""
if [ "$BODY_YAW_TESTING" = 1 ]; then TEST_FLAGS="-DFC2VR_BODY_YAW_TESTING=1"; fi
$TC/i686-w64-mingw32-windres -I . -i src/gear.rc -o build/gear.o
$CXX $TEST_FLAGS "-ffile-prefix-map=$REPO_ROOT=." "-DFC2VR_BUILD_ID=\"$BUILD_ID\"" -std=c++17 -O2 -Wall -Wno-unused-function -Wno-missing-braces \
  -I third_party/openxr_include -I "$NOTEBOOK_ASSETS" \
  -shared -o build/dinput8.dll src/main.cpp src/dxdiag_startup.cpp src/wristwatch.cpp build/gear.o src/xr.cpp src/perf.cpp src/hang.cpp src/controls.cpp src/arms.cpp src/dlss_fc2.cpp src/dlss_client.cpp src/dlss_publication.cpp src/afw_fc2.cpp src/gameaddr.cpp src/diag.cpp src/notebook.cpp src/notebook_package.cpp src/freecam.cpp src/freecam_desktop_input.cpp src/freecam_safety.cpp src/vehicle_player.cpp src/vehicle_speed.cpp src/vehicle_durability.cpp \
  src/radio.cpp src/radio_archives.cpp ../launcher/third_party/lzokay/lzokay.cpp src/driver_graph.cpp src/sprint_stick_turn.cpp src/crossbow_reload.cpp src/physical_scope_native.cpp src/physical_scope_draw.cpp \
  src/outposts.cpp src/outpost_content.cpp src/outposts_native.cpp src/outposts_saves_native.cpp src/outpost_storage.cpp \
  -static -static-libgcc -static-libstdc++ \
  -s -Wl,--no-insert-timestamp -Wl,--kill-at -Wl,--enable-stdcall-fixup \
  -ld3d11 -ldxgi -ldxguid -lwinmm -luuid -lgdi32 -lole32 -lshell32 -lbcrypt -lmfuuid
$TC/llvm-objdump -p build/dinput8.dll | grep -E "DLL Name|DirectInput8Create" 
ls -la build/dinput8.dll
# The optional 64-bit helper links the official NVIDIA DLSS SDK with llvm-mingw.
if [ -z "$NGX" ]; then echo "NGX not set - DLSS helper skipped"; exit 0; fi
NGX_SDK=$NGX
if [ ! -f "$NGX_SDK/include/nvsdk_ngx.h" ]; then NGX_SDK="$NGX/sdk"; fi
# The MSVC-built library requests these archives through /DEFAULTLIB directives.
# llvm-mingw's UCRT and msvc_shim.cpp provide the symbols the helper actually uses.
mkdir -p build/ngx-compat
for name in LIBCMT OLDNAMES libcpmt; do "$TC/llvm-ar" rcs "build/ngx-compat/lib$name.a"; done
TC64=$TC/x86_64-w64-mingw32-clang++
$TC64 "-ffile-prefix-map=$REPO_ROOT=." "-DFC2VR_BUILD_ID=\"$BUILD_ID\"" -std=c++17 -O2 -municode -mwindows -Wall -Wno-unused-function -Wno-unused-but-set-global -I "$NGX_SDK/include" \
  src/dlss_host/dlss_host.cpp src/dlss_host/msvc_shim.cpp "$NGX_SDK/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib" -Lbuild/ngx-compat \
  -s -Wl,--no-insert-timestamp -o build/fc2vr_dlss_host64.exe -ld3d12 -ldxgi -static -static-libgcc -static-libstdc++
ls -la build/fc2vr_dlss_host64.exe
