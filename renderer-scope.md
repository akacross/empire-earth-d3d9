# Empire Earth: AoC renderer: export catalogue and replacement scope

Source: `DX7HRTnLDisplay.dll` from the Steam Gold Edition (AoC folder), analysed statically
(exports, vtables, imports). Raw listings are in `catalogue/`:

- `DX7HRTnLDisplay_exports.txt`: all 253 exports, demangled
- `vtables.txt`: every virtual-method slot of the 7 renderer classes, in order, with names
- `engine_functions_used.txt`: the 114 engine (`Low-Level Engine.dll`) functions the renderer calls

## 1. How the renderer plugs in

The engine scans the game folder for `*.dll` and treats any DLL with these C exports as a renderer
plug-in ("PIM" = plug-in module):

| Export | What it does (from disassembly) |
|---|---|
| `PIMGetName` | returns a pointer to the display name string ("Direct3D Hardware TnL") |
| `PIMGetType` | returns a global type id (marks it as a rasterizer plug-in) |
| `PIMIsValid` | checks a screen/device exists, then deactivates; returns bool |
| `RPIMGetRasterizer` | returns the single global `DX7TnLRasterizer` instance |

The `Rasterizer Name` registry value picks which plug-in is used. **A new renderer can be a third
DLL dropped next to the other two.** No game EXE patching is needed, and you can switch back from
the in-game options menu.

Both DX7 plug-ins come from the same code. `DX7HRDisplay.dll` (software T&L) has the same exports
minus the `DX7TnLRasterizer` overrides.

## 2. What a replacement has to implement

The plug-in is small: **63 KB of code**. It imports only 3 functions from DirectDraw
(`DirectDrawCreateEx`, `DirectDrawEnumerateA/ExA`); everything else in D3D7 is reached through
COM calls (~350 indirect calls in total). Video playback uses Bink (`binkw32.dll`), and text is
drawn with GDI (`ExtTextOutA` onto a surface DC).

| Class (engine base) | Virtual methods | Role |
|---|---|---|
| `DX7TnLRasterizer` → `DX7Rasterizer` → `GERasterizer` | 82 | device, render states, lights, fog, all Draw calls, terrain, water, sky |
| `DX7Surface` (`GESurface`) | 32 | render targets/textures: Lock/Unlock, Flip, CopyTo, GDI text DC, RestoreSurface |
| `DX7Screen` (`GEScreen`) | 20 | adapter, video modes, fullscreen/window, CreateSurface, RestoreAllSurfaces |
| `DX7StandardVertexArray` (`GEVertexArray`) | 16 | position/normal/uv vertex buffer |
| `DX7StdColorVertexArray` (`GEVertexArray`) | 16 | the same plus a per-vertex colour |
| `DX7PolygonArray` (`GEPolygonArray`) | 10 | triangle index buffer |
| `DX7Movie` (`GEMovie`) | 8 | Bink video drawn to a surface |
| **Total** | **184** | |

The method names are all known, and most signatures are too (see `vtables.txt`). The rasterizer's 82
methods break down roughly like this:

- **Render-state setters (≈30):** `SetFog*`, `SetBlending`, `SetAlphaTesting*`, `SetZBuffer`,
  `SetCulling`, `SetTexture`, `SetViewport`, `SetLighting`, `SetShading`… These map almost 1:1 onto
  fixed-function D3D9 render states. **Easy.**
- **Frame and device control (≈12):** `ActivateScreen`, `BeginScene`, `EndScene`, `ShowScene`,
  `Clear`, `Deactivate`, video-memory queries, `GetCaps`. **Moderate.**
- **Lights (5):** `AddLight`, `UpdateLight`, `RemoveLight`, `SetAmbient*`. **Easy** in D3D9
  (`SetLight`), and needs a small shader in D3D11.
- **Draw calls (≈20):** generic meshes (`Draw(GEPolygonArray, GEVertexArray, …)`), `Draw(GEModel)`,
  `DrawModelHierarchy`, `Draw(GETerrainMesh)`, `DrawTerrainMaterial`, `DrawWater`, `DrawSky`,
  `DrawTerrainGrid` and `DrawTerrainHighlight`, 2D primitives (line, point, rhombus, bitmap, text),
  `Draw3DLine`. **This is the hard part (see 3).**
- **Texture handles (4):** `CreateTextureHandle` and `DestroyTextureHandle`, plus texture-format caps.

## 3. Where the real work is

1. **Reading engine data structures directly.** The renderer calls only ~114 engine functions
   (40 of them `GERasterizer` helpers), and only 2 on `GETexture` and 1 on `GETerrainMesh`. So
   `Draw(GEModel*)`, the terrain/water draws and texture upload mostly **read struct fields at fixed
   offsets** inside engine objects. Every one of those offsets (models, the terrain mesh and its
   `GETMPolygon`s, textures, `GEViewport`, lights) has to be recovered from the disassembly. This is
   most of the reverse-engineering time.
2. **CPU access to surfaces.** `GESurface` exposes `Lock`, `GetMemoryAddress`, `GetBytesPerRow`
   and `GetTextDC`. The engine writes pixels straight into surfaces (UI, minimap, software cursor,
   GDI text). D3D7 allows this on any surface. D3D9 only allows it on lockable/system-memory
   surfaces, and D3D11 not at all. You need CPU-side staging copies uploaded each frame (or each
   dirty rectangle). This is also where the "cursor copies after tabbing out" bug lives
   (`GetDirtyRectangleSupport`, `RestoreSurface`, `RestoreAllSurfaces`).
3. **Fixed-function behaviour.** D3D7 lighting, fog, texture stages and colour keying
   (`SetColorKeying`) are fixed-function. D3D9 still has all of it, so it's a direct port. D3D11
   needs shaders that reproduce it exactly, or terrain and units will look subtly different.
4. **`TransformToCamera` and `Light(GETerrainMesh&)`.** The plug-in does some terrain transform and
   lighting work itself (left over from the software-T&L plug-in). It has to be re-implemented to
   match the engine's expectations.
5. **Bink.** `DX7Movie` decodes into a DirectDraw surface (`BinkDDSurfaceType`). A new renderer
   decodes into a memory buffer (`BinkCopyToBuffer`) and uploads it. **Easy.**
6. **Compatibility.** Build it as 32-bit MSVC with the same C++ ABI (`__thiscall`, the same vtable
   order, `std::vector` layout from the MSVC 6-era runtime: `MSVCRT.dll`/`msvcp60`). Your class
   layouts have to match the engine base classes. dreXmod reaches the renderer only through generic
   `GERasterizer` calls (`GetActiveRasterizer`, `GetScreen`, `GetSecondarySurface`), so it should keep
   working. `FixTnLVertexBuffer` probably patches the DX7 TnL plug-in itself and would stop applying,
   which is harmless.

## 4. Options and effort

| Option | What you get | Effort |
|---|---|---|
| **A. D7VK (`ddraw=n,b`)**: already installed | the same DX7 renderer running on DXVK D3D9 → Vulkan; better swapchain and focus handling | done: one launch option |
| **B. New D3D9 plug-in DLL** | direct D3D9 fixed-function port; hooks for MSAA, anisotropic filtering, higher-res UI scaling, simple post-processing | **≈ 4–8 weeks** for one experienced reverse engineer; about half of that is recovering struct offsets |
| **C. New D3D11 plug-in DLL** | everything in B, plus modern shaders (better shadows, lighting, water) and a native modern path on Windows | **≈ 2–4 months**: B's reverse engineering plus rewriting fixed-function as shaders |
| D. Patch `DX7HRTnLDisplay.dll` in place | — | not recommended |

On Linux, B and C both end up on Vulkan through DXVK, just like A. **Only build B or C if you want
visual changes the old pipeline can't do.**

## 5. Suggested first milestone (de-risking, ~1 week)

1. Build a stub plug-in (`PIMGetName`, `PIMGetType`, `PIMIsValid`, `RPIMGetRasterizer`) whose
   rasterizer **forwards every call to the real `DX7TnLRasterizer`** and logs it. This proves the ABI
   and vtable layout are right and shows which methods are hot each frame.
2. Replace the frame and device control plus the render-state setters with D3D9 equivalents, still
   forwarding the draws.
3. Port draw calls one at a time, starting with 2D (bitmaps, text, lines), then generic meshes,
   models, terrain, and water and sky last.

Step 1 alone answers the biggest unknown: whether the engine's base-class layouts can be matched
from outside without its headers.
