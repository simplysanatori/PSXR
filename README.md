# PSXR

PlayStation, PlayStation 2 and PSP games in VR, for the Valve Steam Frame first, then PC VR, Meta Quest and Vive XR Elite.
From the developer of [Azahar VR](https://github.com/simplysanatori/AzaharVR) and [Boto VR](https://github.com/simplysanatori/BotoVR).

PS2 is [ARMSX2](https://github.com/ARMSX2/ARMSX2), the PCSX2 fork with ARM64 recompilers. PS1 is DuckStation's GPL-3.0 code from September 2024. PSP is [PPSSPP](https://github.com/hrydgard/ppsspp).

![PSXR](docs/images/cover.png)

PSXR is in early development. There is no release yet.

## Plan

- Stereo Screen and Geometry 3D for all three consoles
- Azahar VR's VR menu, with the same tabs in the desktop window
- Live switching between VR and Flat
- Mods, cheats and patches in the app
- Controls drawn for every console, for Steam Frame, Quest and XR Elite controllers

## Where it's at

- One program runs PS1, PS2 and PSP games, one after another
- All three show on a VR screen in a simulated headset
- PSP stereo 3D works through PPSSPP's own VR support
- PS2 stereo 3D from AndrewGDX's fork builds and passes its tests
- PS1, PS2 and the VR layer build for x86 PCs and for the Frame from one source

## How it works

The games run on the headset itself. One program holds all three emulators and draws both eyes in the headset. You supply your own games and BIOS; nothing is streamed from a PC.

## Requirements

- Your own PS1, PS2 and PSP games
- The BIOS from your own PS1 and PS2

## Controls

One drawing covers PS1, PS2 and PS3 controllers. The PSP has its own.

<img src="docs/images/controls.png" width="49%" alt="Steam Frame"> <img src="docs/images/controls-quest.png" width="49%" alt="Quest and XR Elite">

L3 and R3 always go to the game. Shortcuts sit behind **View** on the Frame and **Menu** on Quest and XR Elite.

| Steam Frame | Quest and XR Elite | What it does |
|---|---|---|
| **View**, **Menu** | **Menu** then **A**, **Menu** | Select, Start |
| Hold **Menu** for 1 second | Hold **Menu** for 1 second | VR menu |
| **View**, then right bumper | **Menu**, then right grip | Quick Save |
| **View**, then left bumper held | **Menu**, then left grip held | Quick Load |
| **View**, then right trigger | **Menu**, then right trigger | Fast Forward on or off |
| **View**, then **L3** | **Menu**, then **B** | Stereo Screen or Immersive |
| **View**, then **R3** | **Menu**, then **R3** | Reset the screen or view |
| D-Pad | Left stick on **Auto** or **D-Pad** | D-Pad |
| Hold **View** for 1.5 seconds | VR menu | Stop the game |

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
- [Outfit](https://github.com/google/fonts/tree/main/ofl/outfit) (SIL OFL 1.1): the PSXR wordmark

## Licence

GPL-3.0 ([COPYING.GPLv3](COPYING.GPLv3)). PSXR is not affiliated with or endorsed by Sony Interactive Entertainment.

## How this was made

I started this project and used AI (Claude) to speed up development. I write, review and fix code by hand all the way through, keep the AI's work checked and reined in, and aim to keep the port as lightweight as possible. I test it on my own Steam Frame.
