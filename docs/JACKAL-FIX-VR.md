# Far Cry 2 VR with Jackal Fix V2

Far Cry 2 VR 1.2.3 includes FC2 Jackal Fix V2 at e0012c2. It adds an in-game Jackal Fix Options page, anisotropic and
shadow filtering, grass and effect-sorting fixes, additional draw distance and
a selection of high-frame-rate and community fixes. Volumetric fog and clouds
default to off. The VR build retains its own display, headset pacing, inputs,
shadow map size, and content unlocks.

FC2 Jackal Fix is by Joshhhuaaa and TGP482. Thanks to Boggalog, scubrah,
FoxAhead, ThirteenAG and miru. See [third-party notices](../THIRD_PARTY_NOTICES.md).

Build the proxy as usual with llvm-mingw and the generated notebook assets.
Build the x86 ASI with Python 3, Premake and Visual Studio 2026 Build Tools
with the MSVC x86 component. Install [Premake 5.0.0-beta8 for Windows](https://github.com/premake/premake-core/releases/tag/v5.0.0-beta8) and put `premake5.exe` on PATH. The official Windows ZIP SHA-256 is `e64ce2ed8778e0098f63674cca61fe33941b5f0c8d9a4afd651152bdea3758ab`. The tool used for the accepted build had executable SHA-256 `2301e3e23ff3074cb83a5ea6103d68c7ea81dad56b786807c84b0643cddea31b`.

```bat
tools\build_jackalfix_vr.bat path-to-new-staging-directory
```

The script stages the pinned target and dependencies, applies the VR build
overlay and builds Win32 Release. It creates no files in the game's directory.
For the launcher payload, use the staged ASI from bin/Release and its INI from
data/bin/plugins. Package with tools/pack_payload.py. Both files install under
the game's bin/plugins. The proxy reads [JackalFix] Enabled in bin/fc2vr.ini
at startup.

A manual rollback can restore the prior proxy and both INIs from their backup.
The installed [VR] FixBouncingNpcs value continues to govern existing
installations. Use auto to select Jackal Fix's support check when available.
Console Gamma, SMAA and the 2×2 shadow atlas are excluded from the VR integration.

## Shadow filtering in VR

The default uses Jackal Fix's Sharp or Soft shadow filter. If the first turn
towards a new part of town hitches, close the game, set `NativeShadowFilter=1`
in the `[JackalFix]` section of `bin/fc2vr.ini` and restart. This uses the game's
original sun shadow filter while retaining the VR shadow resolution, stereo
shadow sharing and other Jackal Fix features. Shadow edges and cascade transitions
can look different. Your saved Sharp or Soft selection takes effect again when
you set `NativeShadowFilter=0` and restart.

The launcher banner uses [Black Ops One](https://github.com/google/fonts/tree/main/ofl/blackopsone) by The Black-Ops Project Authors, licensed under the [SIL Open Font License 1.1](https://github.com/google/fonts/blob/main/ofl/blackopsone/OFL.txt). The launcher includes the rasterized title only.