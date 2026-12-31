# PSXR

PS1, PS2 and PSP games in VR, on the Valve Steam Frame, PC VR, Meta Quest and Vive XR Elite.

It's my own project, built on [ARMSX2](https://github.com/ARMSX2/ARMSX2) (the PCSX2 fork with ARM64 recompilers) for PS2, DuckStation's GPL-3.0 code from September 2024 for PS1, and [PPSSPP](https://github.com/hrydgard/ppsspp) for PSP. I also make [Azahar VR](https://github.com/simplysanatori/AzaharVR) for 3DS, DS, GBA and GBC games and [Boto VR](https://github.com/simplysanatori/BotoVR) for GameCube, Wii and N64.

![PSXR](docs/images/cover.png)

**[Download PSXR](https://github.com/simplysanatori/PSXR/releases)**

0.1.0 is a pre-release for testing and feature suggestions. I've only done major tests on the Steam Frame so far. PC VR, Quest and XR Elite still need in-headset tests. The Linux version passes headless tests.

[Bug reports and feature requests](https://github.com/simplysanatori/PSXR/issues) would be greatly appreciated.

## Features

- Stereoscopic 3D on all three consoles, with **Geometry 3D** or **Z-Buffer 3D**
- **Diorama** and **Layer Separation** for 2D games
- **Immersive Mode**, where the game's camera follows your head: 3D PS1 and PSP games, and a few PS2 games such as Dragon Quest VIII
- VR menu with global and per-game settings, covers, save states and **Edit Controls**
- Start another game, or switch between VR and Flat, without closing PSXR
- Mods, cheats and texture packs from [PlayStation Game Fixes](https://github.com/simplysanatori/ps-game-fixes), downloaded in the app
- **Super Resolution**, **Frame Generation** (with your own copy of Lossless Scaling), **Dynamic Resolution** and shaders
- **RetroAchievements**, and games from your own RomM server

## How it works

- The game runs on the headset itself, or on your PC for PC VR.
- One app holds all three emulators.
- You supply your own games and the BIOS from your own consoles.

## Requirements

- A Steam Frame, Meta Quest 2, 3, 3S or Pro, Vive XR Elite, or a PC with an OpenXR headset
- Your own PS1, PS2 and PSP games
- The BIOS from your own PS1 and PS2 (PSP games don't need one)

On a PC, it needs Windows (64-bit) or Linux as new as Ubuntu 24.04.

## Controls

One drawing covers the PS1 and PS2 controllers. The PSP has its own.

<img src="docs/images/controls.png" width="49%" alt="Steam Frame"> <img src="docs/images/controls-quest.png" width="49%" alt="Quest and XR Elite">

L3 and R3 always go to the game. Shortcuts sit behind **View** on the Frame and **Menu** on Quest and XR Elite.

| Steam Frame | Quest and XR Elite | What it does |
|---|---|---|
| **View**, **Menu** | **Menu** then **A**, **Menu** | Select, Start |
| Hold **Menu** for 1 second | Hold **Menu** for 1 second | VR menu |
| **View**, then right bumper | **Menu**, then right grip | Quick Save |
| **View**, then left bumper held | **Menu**, then left grip held | Quick Load |
| **View**, then right trigger | **Menu**, then right trigger | Fast Forward on or off |
| **View**, then **L3** | **Menu**, then **B** | Immersive Mode on or off |
| **View**, then **R3** | **Menu**, then **R3** | Reset the screen or view |
| D-Pad | Left stick after **Menu**, then **L3**. On PSP the right stick | D-Pad |
| Hold **View** for 1.5 seconds | VR menu | Stop the game |
| Hold a grip | | Move the screen |
| Hold a grip and push its stick | VR menu, **Position** | Bring the screen closer (Frame only), or resize it |

On the Frame and a PC a gamepad (DualSense, Xbox, Switch Pro and others) works beside these, with the Frame's shortcuts on the same buttons.

These are the defaults. The full list is in [docs/CONTROLS.md](docs/CONTROLS.md).

## More

- [Controls](docs/CONTROLS.md)
- [ARMSX2's README](README.upstream.md)

## Support

https://ko-fi.com/sana748653

## Credits

- [ARMSX2](https://github.com/ARMSX2/ARMSX2) team: PS2 emulation, ARM64 recompilers, the desktop app
- [PCSX2](https://pcsx2.net): the base of ARMSX2
- [DuckStation](https://github.com/stenzek/duckstation) by Connor McLaughlin: PS1 emulation, from its last GPL-3.0 code
- [PPSSPP](https://github.com/hrydgard/ppsspp) by Henrik Rydgård and contributors: PSP emulation and its VR support
- [pcsx2-stereoscopic](https://github.com/AndrewGDX/pcsx2-stereoscopic) by AndrewGDX: PS2 stereo 3D
- [Azahar VR](https://github.com/simplysanatori/AzaharVR): the VR layer and menu
- [lsfg-vk](https://lsfg-vk.dev) and the Eden emulator: Frame Generation's compute chain and Lossless.dll reader (GPL-3.0-or-later), by way of Azahar VR. The DXBC translator beside them is my own (`src/vr/framegen/lsfg/lsfg_dxbc.c`, GPL-2.0-or-later)
- [Exo 2](https://github.com/google/fonts/tree/main/ofl/exo2) (SIL OFL 1.1): the PSXR wordmark

## Licence

GPL-3.0 ([COPYING.GPLv3](COPYING.GPLv3)). PSXR is not affiliated with or endorsed by Sony Interactive Entertainment.

## How this was made

I started this project and used AI (Claude) to speed up development. I write, review and fix code by hand all the way through, keep the AI's work checked and reined in, and aim to keep the port as lightweight as possible. I test it on my own Steam Frame.
