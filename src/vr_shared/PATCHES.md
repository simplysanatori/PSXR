# Patches on the shared files

Azahar VR's files here are byte for byte what `git show c00087c07:src/<path>` gives, except
these patches. `refresh.py` applies them in name order every time it copies; MANIFEST keeps
both hashes. Each one is small enough for Azahar VR to take as is, and changes nothing for
Azahar VR's own menu.

## 0001-host-rules.patch (core_rows.h, core_rows.cpp)

A host can say which rows and tabs show (`HostRules`, `SetHostRules`, `HostLeavesOut`).
`RowApplies` and `TabApplies` ask it first. PSXR shows only rows with a PSXR setting behind
them (src/vr/shared_menu/menu_rows.cpp); Azahar VR sets no rules, so its menu is unchanged.

## 0002-3d-rows-for-stereo-cores.patch (tab_menu.cpp)

The 3D Conversion block (3D Conversion, HUD Depth, Convergence and the rows with them) also
shows for a core with `has_stereo_3d`, not only for 3DS games. Azahar VR's other cores all
have `has_stereo_3d` false, so nothing changes there. PSXR's PS1 and PSP cores draw 3D.

## 0003-game-system-names-from-host.patch (games_snapshot.cpp)

`ChipName` and `SystemName` take their words from `common/game_system.h`
(`Common::FilterName`, `Common::GameSystemName`) instead of a 3DS/DS/GBA/GB list in the file.
PSXR's game_system.h (src/vr/shared_menu/host) says PS1, PS2, PSP.

Azahar VR needs the two functions in its own `src/common/game_system.h`:
`patches/azahar-side/game_system.h.diff`. Its words are the ones the file had.

## 0004-product-name-in-texts.patch (tab_menu.cpp)

"Azahar's Window", "About Azahar VR" and two tooltips that name Azahar take the name from
`common/frame_product.h` (`kShortName`, `kName`). PSXR's frame_product.h says PSXR.

Azahar VR needs `kShortName` in its `src/common/frame_product.h`:
`patches/azahar-side/frame_product.h.diff`.

## 0005-host-leaves-out-drawn-items.patch (tab_menu.cpp, games_tab.cpp)

Items drawn outside the settings rows ask `HostLeavesOut` too: the Main tab's tiles (the place
stays empty), the Controls tab's pages, Edit Controls and its rows, the Games tab's Search,
Add Folder and a tile's Options. Without host rules `HostLeavesOut` is false everywhere.

## 0006-host-locks-texts-choices.patch (core_rows.h/.cpp, tab_menu.cpp)

The host rules can also word what Azahar's tables word for the 3DS:

- `lock_text`: a lock value from `kHostLock` (0x80) up is the host's own reason; `ExplainLock`
  asks for its text. Azahar's own locks keep their texts.
- `explain`, `explain_option`: a row's or a choice's tooltip, asked before Azahar's.
- `immersive_choices`: Immersive Mode's choices (PSXR: Off, On) instead of the 3DS games'.
- `shaders`: the Shader row's list for the core.
- `own_dynamic_resolution_lock`: the host decides Dynamic Resolution's lock itself, so
  `AtLowest` at 1x isn't set (PSXR's floor is Internal Resolution, any value).

Without host rules all of these are empty or false and nothing changes.

## 0007-dominant-eye-for-stereo-cores.patch (tab_menu.cpp)

The 3D block draws Dominant Eye after 3D Field of View for a core that isn't the 3DS. Azahar
VR's other cores don't draw the 3D block, so nothing changes there.
