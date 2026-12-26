#!/bin/sh
# Far Cry 2 VR launcher: llvm-mingw, 32-bit, static, payload embedded as RCDATA from ./payload
set -e
# TC = the bin folder of llvm-mingw; payload_lzma/ must be filled first (tools/pack_payload.py)
TC=${TC:?set TC to the llvm-mingw bin folder}
cd "$(dirname "$0")"
CXX=$TC/i686-w64-mingw32-clang++
RC=$TC/i686-w64-mingw32-windres
# Windows reads the assembly identity separately from VERSIONINFO.
version=$(awk '/^#define FC2VR_FILE_VERSION / {print $3}' ../version.h | tr ',' '.' | tr -d '\r')
if [ -z "$version" ] || ! grep -Fq "name=\"Braxus.FarCry2VR.Launcher\" version=\"$version\"" src/launcher.manifest; then
  echo "Update launcher/src/launcher.manifest to match FC2VR_FILE_VERSION ($version)" >&2
  exit 1
fi
IM=third_party/imgui
mkdir -p build/obj
printf '1 24 "launcher.manifest"\n' > build/obj/check.rc
$RC -I src build/obj/check.rc -O coff -o build/obj/check.res
$CXX -std=c++17 -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00 -I ../mod/src -static -O2 -s -mwindows -municode src/vr_check.cpp build/obj/check.res -ladvapi32 -lcomctl32 -lshell32 -lole32 -luuid -lxmllite -lshlwapi -o payload/FC2VRCheck.exe
python3 ../tools/pack_payload.py
$RC -I src -I payload_lzma src/launcher.rc -O coff -o build/obj/launcher.res
TCC=$TC/i686-w64-mingw32-clang
[ build/obj/LzmaDec.o -nt src/lzma/LzmaDec.c ] || $TCC -O2 -c src/lzma/LzmaDec.c -o build/obj/LzmaDec.o
[ build/obj/lzokay.o -nt third_party/lzokay/lzokay.cpp ] && [ build/obj/lzokay.o -nt third_party/lzokay/lzokay.hpp ] || \
  "$CXX" -std=c++17 -O2 -c third_party/lzokay/lzokay.cpp -o build/obj/lzokay.o
for f in imgui imgui_draw imgui_tables imgui_widgets; do
  [ build/obj/$f.o -nt $IM/$f.cpp ] || $CXX -std=c++17 -O2 -I $IM -c $IM/$f.cpp -o build/obj/$f.o
done
for f in imgui_impl_win32 imgui_impl_dx11; do
  [ build/obj/$f.o -nt $IM/backends/$f.cpp ] || $CXX -std=c++17 -O2 -I $IM -c $IM/backends/$f.cpp -o build/obj/$f.o
done
$CXX -std=c++17 -O2 -Wall -Wno-unused-function -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNOMINMAX -I $IM -I $IM/backends -I src \
  -ffp-contract=off src/assets/*.cpp build/obj/lzokay.o src/app.cpp src/bindings.cpp src/game.cpp src/updates.cpp src/release_info.cpp src/theme.cpp src/zip.cpp src/sysreport.cpp build/obj/LzmaDec.o build/obj/imgui*.o build/obj/launcher.res \
  -s -mwindows -municode -static -static-libgcc -static-libstdc++ \
  -ld3d11 -ldxgi -ld3dcompiler -ldwmapi -lshcore -lole32 -loleaut32 -luuid -lshell32 -ladvapi32 -lgdi32 -luser32 -lpowrprof -lversion -lbcrypt -lwinhttp -lwindowscodecs -lcomctl32 -lxmllite -lshlwapi \
  -o build/FarCry2VR-Launcher.exe
ls -la build/FarCry2VR-Launcher.exe
