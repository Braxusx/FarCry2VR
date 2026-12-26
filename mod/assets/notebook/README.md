# Native VR notebook layouts

These XML files author sixteen native Magma pages: VR Settings, Comfort, Hands,
HUD and notebook, Reloading, Button mapping, Movement, Vehicles, Weapons and holsters, Picture and capture, Gameplay modifiers,
Button guide, Sights and scopes, Enemy Alert Detection On GPS, Nitro Boost and Mods. They contain widget declarations, layout, links, and texture **paths**.
They do not contain extracted game textures, fonts, packages, or executable code.
The native page adapter supplies the title, row labels, values, and callbacks.

The layouts adapt the Unlicensed FCSE settings-page templates from
[jbebe/farcry-sdk at e3211ba3601854960ab3898005f519adb2fe9337](https://github.com/jbebe/farcry-sdk/tree/e3211ba3601854960ab3898005f519adb2fe9337/tools/FCSE/assets).
The original templates use layout geometry and common-widget identities measured
from the game's notebook. Our changes rename the package/page registry to
`fc2vr`/`FC2VR_PAGE`, remove the unused text-entry bank, and give each submenu its
own copy of the page widgets. The accepted layout geometry is unchanged. The Unlicense is
included in [UNLICENSE.txt](UNLICENSE.txt). Attribution is retained for provenance;
this does not imply endorsement by FCSE's author.

## Native adapter contract

- Engine package identity: `UI\fc2vr.mgb`, even though bytes come from the DLL.
  This is needed for the game's UI-relative texture paths to resolve.
- Package UserData and GenericObjectTable name: `fc2vr`.
- Page registries: `FC2VR_PAGE` (root), `FC2VR_COMFORT`, `FC2VR_CONTROLS`,
  `FC2VR_HUD`, `FC2VR_RELOAD`, `FC2VR_BINDINGS`, `FC2VR_MOVEMENT`,
  `FC2VR_VEHICLES`, `FC2VR_WEAPONS`, `FC2VR_PICTURE`, `FC2VR_GAMEPLAY`,
  `FC2VR_BTNHELP`, `FC2VR_SIGHTS`, `FC2VR_GPS`, and `FC2VR_NITRO`. The legacy `MAINMENU_FC2VR_PAGE_PC` registry
  remains an alias for the root only. All sixteen names fit in 15 bytes.
- Each page has its own authored elements, label-list FullLink, and value/slider
  FullLinks. Control instances duplicate their `common.mgb` templates rather
  than sharing live controls with another page. This gives each submenu its own
  native widget storage; the runtime adapter still owns navigation and values.
- Pool reservations scale with the sixteen authored pages to preserve the original
  per-page allocation headroom during native package construction.
- Each page also owns a plain `FCVR_NOTE` text element. It uses the installed notebook font and sits outside the focus list for instructions and the button guide.
- Label list: `SETTING_LABEL_LIST`, resolving through `p_menu_nav` to the game's
  `common.mgb` navigation list. The native page template also supplies its title.
- Value/choice banks: `FCSE_SLOT_01` through `FCSE_SLOT_20`.
- Slider banks: `FCSE_SLIDER_01` through `FCSE_SLIDER_20`.
- Both banks share each row's position. Authored cells must remain visible;
  the runtime hides unused cells. Authoring `HIDDEN=true` cannot be undone by the
  runtime's visibility bit and breaks native widget initialization.
- There are 20 addressable rows, but only **17 visibly usable** rows within the
  notebook frame. Button mapping uses 15 action buttons plus Apply and Discard.
  Instructions sit on the facing page so they stay clear of the bottom edge. Check both layouts with
  `python tools/check_button_layout.py`. The longer explanations have a
  separate two-column Button guide, with text below the Back button.
- Normal canvas: 1024 by 768, display offset 32,24. Widescreen: 1280 by 800,
  display offset 160,40. The loader selects the same aspect as the game's UI.
- Fonts, navigation, sliders, value widgets, and chrome are supplied by the game
  through `common.mgb`. The three local materials only reference the game's
  existing cursor, notebook paper, and frame scratch textures.

## Reproducible generation

Requirements: Python 3.9 or newer, Git, .NET SDK 10, and an **external** checkout
of `jbebe/farcry-sdk` at the pinned revision. JackAll is a build tool, not a runtime
dependency. It is separately licensed **CC BY-NC-SA 4.0**, copyright Bálint Juhász;
read its [license](https://github.com/jbebe/farcry-sdk/blob/e3211ba3601854960ab3898005f519adb2fe9337/tools/JackAll/LICENSE)
before using or redistributing that tool. No JackAll source or compiler binaries
are bundled in this repository or the mod DLL. Its license is distinct from the
FCSE asset templates' Unlicense.

From the repository root, with the compiler checked out outside this repository:

```powershell
py -3 tools/notebook_assets/build.py --verify-only
py -3 tools/notebook_assets/build.py --jackall-sdk ..\farcry-sdk --output ..\generated-notebook
```

The compiler checkout must match the pin and have no tracked JackAll edits. The
generator does not download tools or install software. All generated files must
stay outside this Git working tree:

- `fc2vr.mgb` and `fc2vr_widescreen.mgb` contain the English packages. Each
  translation adds a pair with a language suffix such as `_fr` or `_pl`.
- `notebook_strings_generated.h` defines the language IDs and sorted label table.
- `notebook_assets_generated.h` embeds the packages. `GetPackage(wide, language)`
  returns the matching bytes for the current session.
- `manifest.json` records the compiler revision, sixteen page names, the label
  table hash and the source and binary hashes of every layout.

## Updating a translation

Each UTF-8 JSON file in this directory contains dynamic `labels` keyed by
the exact English text and static `notes` for the authored pages. Keep the keys,
format fields and controller button names intact. Keep the single-line footer
short. The button guide has two narrow columns and uses explicit line breaks.

The Western edition's font lacks several Central European characters. The
generator derives alternate Czech, Hungarian and Polish labels and notes from
the same catalogs. Only an exact match for the known Western archive index
selects those variants or falls back to English for Chinese and Russian. Other
installations receive the full translation. Always check a screenshot with the
target fonts when adding a language.

Run `--verify-only` to check the dictionaries and authored layouts. Then rebuild
the assets using the pinned compiler. The generator checks bindings and decoded
text for both aspects. Compile `mod/tests/notebook_language.cpp` with `mod/src`
and the generated directory on the include path. The test checks every page,
setting and value, plus setup options, locale precedence and package selection.

Add the generated directory to the native mod's include search path. The header
uses C++17 inline constants; nothing is loaded from disk when opening the page.

Validation covers the authored widget ABI on every page, independent page-local
control links, both layout variants, all sixteen page registries, local link
resolution, format parsing, and byte-identical binary/XML/binary
roundtrips. This establishes package integrity, **not** actual in-headset layout,
native Back behavior, slider/controller navigation, or compatibility with every
game build. Those still need a runtime test.
