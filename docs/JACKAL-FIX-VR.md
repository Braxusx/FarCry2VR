# Far Cry 2 VR with Jackal Fix V2

This experimental build combines Far Cry 2 VR 1.2.2 at c4b2495 with FC2 Jackal
Fix at e0012c2. It adds an in-game Jackal Fix Options page, anisotropic and
shadow filtering, grass and effect-sorting fixes, additional draw distance and
a selection of high-frame-rate and community fixes. Volumetric fog and clouds
default to off. The VR build retains its own display, headset pacing, inputs,
shadow map size, and content unlocks.

FC2 Jackal Fix is by Joshhhuaaa and TGP482. Thanks to Boggalog, scubrah,
FoxAhead, ThirteenAG and miru. See [third-party notices](../THIRD_PARTY_NOTICES.md).

Build the proxy as usual with llvm-mingw and the generated notebook assets.
Build the x86 ASI with Python 3, Premake and Visual Studio 2026 Build Tools
with the MSVC x86 component.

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
Console Gamma, SMAA and the 2×2 shadow atlas are outside this experiment.