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

## 0006-mods-tab-for-host-cores.patch (mods_tab.cpp, mods_segments.cpp, cheats_tab.cpp)

The Mods tab for a host's own cores. A core that is not the 3DS with `has_mods` and
`has_texture_packs` gets the Textures segment after Cheats and Mods (Azahar VR's other cores
have `has_texture_packs` false, so their tab keeps Cheats and Mods). Preload, Add Cheat and
Install from Zip ask `HostLeavesOut`, as the drawn items of 0005 do: PSXR has no keyboard on the
menu yet, no zip browser and no preload behind them. Install from Zip's button is drawn without
the model, so it asks with an empty `CoreCaps` (the host's rule decides alone). Without host
rules `HostLeavesOut` is false everywhere, so nothing changes for Azahar VR.

## 0007-host-locks-texts-choices.patch (core_rows.h/.cpp, tab_menu.cpp)

The host rules can also word what Azahar's tables word for the 3DS:

- `lock_text`: a lock value from `kHostLock` (0x80) up is the host's own reason; `ExplainLock`
  asks for its text. Azahar's own locks keep their texts.
- `explain`, `explain_option`: a row's or a choice's tooltip, asked before Azahar's.
- `immersive_choices`: Immersive Mode's choices (PSXR: Off, On) instead of the 3DS games'.
- `shaders`: the Shader row's list for the core.
- `own_dynamic_resolution_lock`: the host decides Dynamic Resolution's lock itself, so
  `AtLowest` at 1x isn't set (PSXR's floor is Internal Resolution, any value).

Without host rules all of these are empty or false and nothing changes.

## 0008-dominant-eye-for-stereo-cores.patch (tab_menu.cpp)

The 3D block draws Dominant Eye after 3D Field of View for a core that isn't the 3DS. Azahar
VR's other cores don't draw the 3D block, so nothing changes there.

## 0009-host-console-button.patch (core_rows.h/.cpp, tab_menu.h/.cpp)

`HostRules::console_button` names a button of the host's own, drawn first in the Console section
as `Id::HostConsoleButton` (a new id before `Count`), with that name as its label. PSXR: the
DualShock's Analog on PS2, which lost its Main tile to PSXR's Window. The host's row rule shows it
and the host's `explain` gives its tooltip (it keeps its place while locked, so its lock's tooltip shows; a click on it then does nothing). Without host rules the name is empty and the row is
never added, so Azahar VR's Console section is unchanged.

## 0010-host-leaves-out-own-image.patch (games_tab.cpp)

A tile's Options leave out Use My Own Image when the host leaves out `Id::GameOption`: it has
no file picker for the image (PSXR has none in VR). Reset Cover then comes fourth, so the host
maps the items itself. Azahar VR sets no rules, so its menu is unchanged.

## 0011-host-edit-pad.patch (tab_menu.h, tab_menu.cpp)

Edit Controls for a host's own controller. `MenuModel::edit_pad` names its chips (the left and
right columns, the row under the drawing, each chip's text, by target) and `TabMenu::SetEditPad`
draws it: where the drawing goes in the room between the columns, where a target's control is,
the controller with its leaders and their dots, a chip's glyph. Azahar's own page code places
the chips (its columns, sizes and hits), draws them and keeps the title, Reset to Default, Done,
the snackbar and the device row; the host's state machine fills `MenuView::remap` as Azahar's
Remap does. PSXR: the DualShock and the PSP (src/vr/shared_menu/menu_edit.cpp). With
`edit_pad` empty the page is the 3DS as before, so nothing changes for Azahar VR.

## 0020-host-cheat-files.patch (core_rows.h, core_rows.cpp, cheats_tab.cpp)

`HostShows(id, core)`: the host's rules show an item Azahar draws only for some of its cores. The
Cheats segment's Install Cheat File uses it, so a host with cheat files of its own gets the button
in the same place; the cheat window beside it stays Azahar's. Without host rules `HostShows` is
false, so nothing changes for Azahar VR. PSXR: pnach, GameShark and CWCheat files
(src/vr/mods/cheat_codes.h).

## 0030-host-full-modes.patch (core_rows.h/.cpp, tab_menu.cpp)

`HostRules::full_mode_from`: the first Immersive Mode value that is a Full mode for the host's
console. The Settings rows of the Full modes (World Scale and the rest under `full()`) take
`FullOnly` below it. Azahar's modes are Off, Wide, then Full and its kinds, so its default stays 2.
PSXR's Immersive Mode is Off or On, and On is its only mode that moves the camera with the head,
so it sets 1; Off then shows PSXR's own lock and text (the host's `row` lock comes first). Without
host rules the value is 2 and nothing changes for Azahar VR.

## 0040-product-name-in-memory-texts.patch (frame_xr/mem_watch.h, tests/frame_xr/mem_watch.cpp)

The memory watch's dialog ("Azahar Is Almost Out of Memory", "...so Azahar isn't closed...") takes
the name from `common/frame_product.h` (`kShortName`), as 0004 does for the menu's texts; its test
builds the expected texts the same way. Azahar VR needs `kShortName` (0004's
`patches/azahar-side/frame_product.h.diff`); its texts stay as they were.

## 0050-host-texture-filters.patch (core_rows.h/.cpp, tab_menu.cpp)

`HostRules::texture_filters`: the Texture Filter row's choices for the host's console, by name; the
row's index is their order. PSXR: the filters DuckStation, PCSX2 and PPSSPP have
(src/vr/stereo/texture_filter.h). Without host rules the list is empty and the row keeps Azahar's
filters.

## 0060-ktx-form-for-host-readers.patch (core/custom_tex/ktx_encode.h/.cpp, convert.h/.cpp)

Optimize for Frame's converter writes the KTX Azahar's own reader takes. PCSX2's reader
(GSTextureKTX.h) wants more, and reads PNGs differently from stb_image. So the patch adds
`KtxForm` and `AstcEncoder::SetForm`. It also adds `Request::form` and
`Request::flip_default` (the flip of a pack with no pack.json; Azahar's is true):
- `orientation`: the key/value entry `KTXorientation` = `S=r,T=d` (`S=r,T=u` when flipped).
  PCSX2 refuses a KTX without it.
- `max_levels`: the base and at most that many levels in all. PCSX2 takes 7.
- `opaque_alpha`: the alpha of an 8-bit RGB PNG's texels. PCSX2's PNG reader gives 0x80, where
  stb_image gives 255.
- `rgb_only`: only 8-bit RGB and RGBA PNGs are encoded. Any other PNG fails its encode, so the
  converter keeps it as PNG (`kept_as_png`), and the host reads it as it did before.

The defaults are Azahar's KTX, so nothing changes for Azahar VR. PSXR sets all four for PS2
packs, plus `flip_default` false (src/vr/mods/optimize_packs.cpp `Pcsx2Request`).

## 0070-optimize-host-maximum.patch (frame_xr/optimize_probe.h/.cpp)

Optimize never set more than 8x, Azahar's highest Internal Resolution. DuckStation goes to 16x and
PPSSPP to 10x, so the cap is now `most` alone, which the host gives; above 8x the immersive modes add
no steps, so the setting is the factor. Azahar VR gives 8 at most, so nothing changes there.

## 0080-parts-host-names.patch (core/custom_tex/parts.h/.cpp)

A texture pack's parts were found by the 3DS's file names (`tex1_*`). `SetHostNames` gives a host's
own: which files are textures, the number two files for one texture share, and the default order.
PSXR's are PCSX2's and DuckStation's names, and the order PCSX2 finds folders in
(src/vr/mods/pack_parts.cpp), so an untouched pack's page shows what it loads. Without it nothing
changes for Azahar VR.

## 0090-host-screen-shapes.patch (menu/core_rows.h/.cpp, menu/tab_menu.cpp)

Aspect Ratio's choices are the 3DS's shape and the ones its games' mods use. `HostRules::screen_shapes`
gives a host's own; PSXR's are Automatic, Standard (4:3) and Widescreen (16:9). Without it nothing
changes for Azahar VR.



## 0160-fast-steps-at-run-time.patch (frame_xr/dynamic_resolution.h/.cpp)

FastRules (the steps for standalone headsets) were on by the build alone (`AZAHARVR_QUEST`). PSXR's
one Linux build runs on the Steam Frame and on PCs, and the Frame needs them: a picture there took
four times its time for 14 seconds. `SetFastSteps` lets the host say it (src/vr/dynamic_res.cpp).
Without the call `kFastSteps` decides as before, so nothing changes for Azahar VR.

## 0170-3d-depth-under-3d-conversion.patch (menu/tab_menu.cpp)

3D Depth leaves the top of Graphics for the 3D block, right under 3D Conversion (the owner,
2026-12-22). Azahar VR has the same change on its `lane/next`, hunk for hunk; this patch goes when
the copy is taken from a commit that has it. What PSXR adds is in its own code: 3D Depth above 0
turns 3D Conversion on again (src/vr/menu/menu_settings_3d.cpp `AfterThreeDWrite`), and a game shows
its layers' rows or its 3D rows, whichever it has (`ThreeDShown`, `DioramaShown`).

## 0171-host-game-type.patch (menu/tab_menu.h/.cpp)

`Id::HostGameType`, a new id before `HostItem`: Auto, 2D or 3D for the running game, over the layers'
rows or the 3D ones in Graphics (the owner's draft words). It draws only where the host's rules show it
(`HostShows`, 0020), so nothing changes for Azahar VR. PSXR shows it for PS1 games, whose core goes by
the picture and can take a while to settle on a game with 3D people on painted backgrounds.

## 0110-host-page.patch (menu/tab_menu.h/.cpp, menu/swkbd_model.h/.cpp, menu/swkbd_view.cpp)

A tab of the host's own: `Tab::Host`, on the rail between Homebrew and Stats while
`MenuModel::host_page` is set. `HostPage` has its name and symbol, draws the pane and says where
its items are (`Id::HostItem`, the index its own, each with its tooltip). PSXR's is Online
(src/vr/shared_menu/menu_online.cpp), the tab Boto VR's menu has. `Swkbd::Spec::secret`: the game
keyboard's field shows a dot for each character (SteamGridDB's key); `no_capital`: it starts without
Shift (that key, a server's address). Without a host page and with
both off nothing changes for Azahar VR.

## 0120-layers-host-packs.patch (core/custom_tex/layers.h/.cpp)

Azahar's Enabled Textures keeps a game's list under `texture-packs/<TITLEID>` and reads a pack by the
files in its folder. `SetHostPacks` gives a host's own: where the list is saved, and how a pack is read.
PSXR's (src/vr/mods/pack_layers.cpp) save it in `.psxr-packs/<GAME>`, and read `replacements/` or the
files `textures.ini` names. Without it nothing changes for Azahar VR.

## 0130-host-edge-fills.patch (menu/core_rows.h/.cpp, menu/tab_menu.cpp)

`HostRules::edge_fills`: Edge Fill's choices for the host, the row's index their order. Azahar's
Overscan shows what its cores have past the screen's edge; PSXR's cores hand over the shown picture
and nothing past it, so PSXR has Stretch, Crop and Black. Without it nothing changes for Azahar VR.

## 0131-host-custom-shader-in-layers.patch (menu/core_rows.h/.cpp, menu/tab_menu.cpp)

Azahar leaves a Custom shader out of the Diorama's layers, and Shader in Diorama off the menu under
it. PSXR draws it there; with `HostRules::custom_shader_in_layers` the row shows under Custom too.
Without it nothing changes for Azahar VR.

## 0180-rows-behind-pages.patch (menu/core_rows.h/.cpp, menu/tab_menu.h/.cpp)

The Graphics section as a short list with pages behind it. `HostRules::behind` names the row each
Graphics row is behind: More 3D Settings, Picture or Performance (`Id::More3dSettings`,
`PictureSettings`, `PerformanceSettings`, new ids before `HostItem`; draft names). Those end the list
while something is behind them, with the count of the game's own values there. Each opens its page as
Save State opens its slots: `MenuView::page`, with the same back arrow (`Id::SlotsBack`) in the place
of the section buttons, and Global / Per-Game beside it. The rows are the same rows on another page:
`RowIds` still has all of them, `DrawnRowIds` those of one page. A page has its own scroll
(`MenuView::page_scroll`), and Use Global Values for All on a page clears the page's rows. The list
draws its rows down to 60 dp apart (`kRowCloseH`) where that shows them all without scrolling. Without
`behind` there are no pages and nothing changes for Azahar VR. Which row goes where is PSXR's own
(src/vr/shared_menu/menu_rows.cpp `HostBehind`).

## 0181-ktx-keep-png.patch (core/custom_tex/ktx_encode.h/.cpp, convert.h/.cpp)

`KtxForm::keep_png`: the host says why a texture stays a PNG, asked with the PNG's texels before the
encoding and with the copy's decoded base level after it. The converter then keeps the PNG
(`kept_as_png`). DuckStation draws a replacement into the PS1's video memory, where all zero is
transparent and a texel can be four palette indices, which ASTC may change; PSXR keeps those
(src/vr/mods/optimize_packs.cpp `Ps1Request`). `KtxSize` takes `max_levels`, so the size said first is
right for a copy with fewer levels. Without them nothing changes for Azahar VR.

## 0182-ktx-keep-file.patch (core/custom_tex/ktx_encode.h/.cpp)

`KtxForm::keep_file`: the same question by the PNG's file, before it is decoded. PPSSPP reads a 16-bit
PNG and one with a gamma of its own another way than the converter, and a texture of textures.ini's
`[indexed]` has to stay a palette or grey PNG (src/vr/mods/optimize_packs.cpp `PspRequest`). Without it
nothing changes for Azahar VR.

## 0190-host-page-scrolls.patch (menu/tab_menu.h/.cpp)

A host's page (0110) taller than the pane: `HostPage::list_h`, `list_top`, `list_row_h` and `DrawList`
say what scrolls; the menu clips it, moves it in whole rows and draws the scrollbar as it does for the
Settings tab. PSXR's Online tab has RetroAchievements' rows and a game's achievements there. With
`list_h` 0 a page is as before.

## 0191-host-locks-tiles-and-cheats.patch (menu/tab_menu.cpp, menu/cheats_tab.cpp)

`MenuModel::locked` counts for the Main tab's tiles and, at `Id::Cheat`, for the cheat list's switches
too: greyed, with the lock's reason as the tooltip. PSXR locks Quick Load, Load State and the cheats
in RetroAchievements' Hardcore Mode. Azahar VR locks none of them, so nothing changes there.
