# Cinematic Intro

SKSE plugin (SE and AE) that plays a video over the loading screen when a new
game starts, before any alternate-start RaceMenu, with a hold-to-skip prompt.
No ESP, no Papyrus.

## How it works

- `kNewGame` (SKSE) arms the cinematic. The next frame opens the video with the
  Media Foundation Media Engine and draws it with ImGui from a hook at
  `BSGraphics::Renderer::End + 0x9` (IDs 75461 / 77246), on top of the loading
  screen and every menu.
- Decoding runs on a private D3D11 device on the game's adapter. Frames reach
  the game device through a keyed-mutex shared texture, or a CPU copy when
  sharing is refused.
- All input is dropped at `BSInputDeviceManager::PollInputDevices + 0x7B`
  (IDs 67315 / 68617) while the video is up. The hook is installed at plugin
  load so SkyPrompt's hook on the same call (installed at kDataLoaded) wraps it
  and still sees the skip key.
- When the loading screen closes and the player is loaded, `UI::numPausesGame`
  is raised by one, so the game and the scripts that wait stay paused until
  the video ends. A RaceMenu opened meanwhile stays under the video.
- SkyPrompt (optional) turns its renderer off during loading screens, so its
  prompt appears after the load. The built-in prompt is used otherwise.

## Build

ClibDT project (`clibdt-project.json`, CommonLib pinned there). Compile from
the ClibDT window, or:

```
ClibDT.exe compile CinematicIntro --target ae --release-with-debug-info
```

`xmake.lua` refuses to configure without `CLIBDT_COMMONLIB_SOURCE`, which
ClibDT sets. `data\` is the mod payload ClibDT copies next to the DLL. Close
Skyrim first: ClibDT refuses to compile while `SkyrimSE.exe` runs.

## Package and deploy

```
.\package.ps1 -Deploy "E:\Mod Making Mo2\mods\Cinematic Intro" -SkyPrompt
```

Compiles with ClibDT, writes `dist\CinematicIntro-<version>.7z` (FOMOD: core,
SkyPrompt option, video option) and copies an installed layout into the mod
folder. `-NoBuild` reuses the last ClibDT artifact. The video defaults to
`D:\Code\backups\CinematicIntro\media\Intro.mp4` (`-Video <file>`).

## License

Cinematic Intro is licensed under the GNU General Public License v3.0, see
`LICENSE`. The third-party parts below keep their own licenses.

## Third-party

- `include/SkyPrompt/API.hpp`: SkyPrompt API, MIT, A. Ege Yilmaz.
- `data/Interface/CinematicIntro/Jost-Medium.ttf`: Jost, SIL OFL 1.1.
- Dear ImGui (MIT) through xmake, CommonLibSSE-NG (MIT) through ClibDT.
