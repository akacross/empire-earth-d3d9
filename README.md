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

Two differences from DX7 are deliberate:
- The intro movies are scaled to fit the screen. DX7 shows them at 640x480 in the top-left corner.
- The Video Card list names the d3d9 implementation in use, for example "NVIDIA GeForce RTX 3070 (DXVK)".

## Install

1. Download `D3D9Renderer.dll` from [Releases](../../releases).
2. Copy it into the game folder: the one with `EE-AOC.exe`, `Low-Level Engine.dll` and `DX7HRTnLDisplay.dll`.
3. Start the game, open **Game Settings > 3D Acceleration**, and choose **Direct3D 9 (test)**. If
   the game keeps using the old renderer, restart it.

To go back, choose **Direct3D Hardware TnL** in the same list. To uninstall, delete `D3D9Renderer.dll` and the
`d3d9-renderer` folder (its log) from the game folder.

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
