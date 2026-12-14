# Empire Earth D3D9 renderer

A Direct3D 9 renderer for **Empire Earth: The Art of Conquest**, as an alternative to the game's DirectX 7
renderer (`DX7HRTnLDisplay.dll`, "Direct3D Hardware TnL").

The game's engine loads every renderer plug-in DLL it finds in the game folder. This one is
`D3D9Renderer.dll` and appears under **Game Settings > 3D Acceleration** as **Direct3D 9 (test)**. It doesn't
change the game's files or patch the EXE. The goal is output that matches the DX7 renderer 1:1. The
remaining differences, and what has been checked against DX7, are listed in
[analysis/fidelity.md](analysis/fidelity.md).

## Status

This is a test build. It has been played through menus, the intro movies, loading screens and full matches
with this setup:
- Steam's Empire Earth Gold Edition (the Art of Conquest folder) with NeoEE (dreXmod);
- Linux, Proton Experimental, with DXVK as the d3d9 implementation;
- NVIDIA GeForce RTX 3070 at 1920x1080.

It hasn't been tested on Windows, on other GPUs, or without dreXmod yet. Reports are welcome.

One difference from DX7 is deliberate: the Video Card list names the d3d9 implementation in use, for
example "NVIDIA GeForce RTX 3070 (DXVK)".

## Install

1. Download `D3D9Renderer.dll` from [Releases](../../releases).
2. Copy it into the game folder: the one with `EE-AOC.exe`, `Low-Level Engine.dll` and `DX7HRTnLDisplay.dll`.
3. Start the game, open **Game Settings > 3D Acceleration**, and choose **Direct3D 9 (test)**. If
   the game keeps using the old renderer, restart it.

To go back, choose **Direct3D Hardware TnL** in the same list. To uninstall, delete `D3D9Renderer.dll` and the
`d3d9-renderer` folder (its log) from the game folder.

## Mouse and keyboard (SDL)

The renderer can replace the game's DirectInput mouse and keyboard with SDL3, falling back to SDL2, then to
DirectInput. To use it, put `SDL3.dll` (or `SDL2.dll`) from the official 32-bit (x86) Windows release in the
game's `d3d9-renderer` folder. `tools/get-sdl.sh` downloads the pinned, checksum-verified builds into
`third_party/sdl/`. Without either DLL the game keeps DirectInput.

- The game's cursor follows the system pointer at its normal speed. In fullscreen the pointer is kept inside
  the game window while it has focus.
- `D9R_INPUT=sdl3`, `sdl2` or `dinput` forces one (for Steam: `D9R_INPUT=dinput %command%` in the launch
  options).
- SDL is distributed under the zlib license; it isn't included in this repository.

## Sound (SDL)

`SDL Sound Mixer.dll` (built by `sound/build.sh`) replaces the game's Miles sound mixer. Put it in the game
folder next to `D3D9Renderer.dll`; it uses the same `SDL3.dll` / `SDL2.dll` in `d3d9-renderer`. It mixes at
48 kHz, where Miles played everything at 22 kHz, and plays the Bink movies' sound too. `D9R_AUDIO=miles`
keeps Miles. Details in [analysis/audio.md](analysis/audio.md). dr_wav and dr_mp3 (public domain / MIT-0) are
in `sound/external/`.

## Video options

The game's Video Settings screen has a "Fullscreen Antialiasing" checkbox that the shipped UI data keeps
hidden. The renderer shows it, next to Vertical Sync, by changing the loaded controls table in memory: no game
file changes. Ticking it turns on 4x multisample antialiasing at once. The choice is saved in
`d3d9-renderer/settings.ini`, not the registry:

```ini
[video]
antialiasing=1
antialiasing_samples=4   ; 2 to 16, as far as the card supports
```

Six more options are in the same screen, in the middle of the Model Detail / Effect Detail box:
**Borderless Window**, **Frame Cap**, **Anisotropic Filter**, **Water**, **Gamma** and **Render Scale**. A multi-value option moves to its next
value with each click, and its label shows the value. Each applies at once and is saved in the same file. All are
off by default, which renders exactly as before.

```ini
borderless=0     ; 1: a windowed game becomes a borderless window covering the monitor
frame_cap=0      ; 0 off, or a frame rate limit (60, 75, 120, 144, 240 in the menu; any 20..1000 here)
anisotropy=0     ; 0 off, 2, 4, 8 or 16
water=0          ; 0 classic, 1 shader water (waves, sun glints, Fresnel), 2 also screen-space reflections
                 ; 3 Source-style: mirrored replay reflections of ships/buildings, refraction, depth tint, foam
                 ; water_reflect_res=2 water_wave/specular/reflect/refract/depth/foam/tile=100 (% of default)
gamma=100        ; 100 = 1.0; 80..140 in the menu (a shader pass; needs d3dcompiler_47.dll, part of Windows 10+ and Proton)
render_scale=100 ; 100 = the game's resolution; 50, 75, 125, 150, 200 in the menu (25..200 here)
```

The antialiasing box is off by default, which renders exactly as before. Cancel doesn't undo it: the box applies as soon as
it's clicked. Details in [analysis/settings-ui.md](analysis/settings-ui.md).

## Build

You need `i686-w64-mingw32-gcc` (MinGW-w64, 32-bit) and Python 3.

```sh
d3d9r/build.sh        # writes d3d9r/D3D9Renderer.dll
```

## Repository

| Folder | Contents |
|---|---|
| `d3d9r/` | The renderer. `gen.py` builds the vtables from `slots.tsv`. `build.sh` builds the DLL. |
| `stub/` | `DX7HRTnLLogger.dll`, a logging plug-in that forwards every call to the original DX7 renderer and counts them. Used to map the plug-in interface. `install.sh` moves your own `DX7HRTnLDisplay.dll` into `rasterizer-stub/`, and `uninstall.sh` moves it back. |
| `tools/` | The test harness used under Proton: start the game, take screenshots, click through menus, load a save. Set your paths in `tools/local.env` (see `tools/paths.sh`). |
| `analysis/`, `catalogue/`, `layouts/`, `renderer-scope.md` | Notes on the plug-in interface and the engine's data layouts, and the fidelity audit against DX7. |

The test switches the renderer reads from the environment are described in `tools/run-game.sh` and at the
top of each source file. For example:
- `D9R_CTL` takes input commands and screenshots from a file;
- `D9R_DX7=1` runs the original DX7 renderer under this plug-in, for A/B screenshots of the same save.

## Legal

- This project isn't affiliated with or endorsed by the owners of Empire Earth, Sierra, Mad Doc Software
  or Stainless Steel Studios. Empire Earth and related names are trademarks of their respective owners.
- The repository and its releases contain no files from the game. You need your own copy of the game.
- The renderer is an independent implementation, written to work with the game's engine. The notes
  describe the interfaces and behaviour it has to match. These were found by examining the game's DLLs for
  that purpose. Disassembly, decompiler output and the game's own binaries are kept out of the repository.
- DXVK and D7VK are separate projects with their own licenses. Nothing from them is included here.
- The code in this repository is released under the [MIT License](LICENSE).
