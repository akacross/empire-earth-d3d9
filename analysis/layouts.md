# Engine class layouts for a replacement renderer (2026-12-10)

Header: `layouts/ge_layout.h`. Live check: `stub/layout_check.c` (in the logging stub; runs
30 s after start, then every 2 min). **First live run: 56 checks, 0 mismatches**, comparing
fields read through the header with the engine's own exported getters.

## Main findings

1. **The engine never reads past the base part of a renderer object.** It reaches DX7 objects
   only through their vtables and the base fields below. A new renderer can lay out
   everything after the base however it likes.
2. **Base parts are built by the engine's own exported constructors**
   (`GERasterizer(UString const&)`, `GEScreen()`, `GESurface()`, `GEMovie()`, ...). A
   replacement calls those instead of filling bases by hand.
3. **The per-screen record (0x340 bytes) is engine-allocated** in the base
   `GERasterizer::AddValidScreen`. The renderer only fills the fields marked `[R]`.
4. **Overrides must chain to the base.** 27 DX7 rasterizer methods call the engine's base
   version first, so the engine's copy of render state stays right, then apply it to D3D.
   This covers `AddValidScreen`, `Deactivate`, every `Set*` render state, `SetViewport`, and
   `SetWaitForVSync`. List: `catalogue/base_calls.txt`.
5. **Only one vtable slot is inherited unchanged:** `SetProjectionMode`, slot 57. The other
   183 slots are DX7's own code. List: `catalogue/slot_owner.txt`.

## Base sizes

| Class | Base size | Base fields | DX7 total size |
|---|---|---|---|
| GERasterizer | 0x68 | ambient colour/intensity, `vector<GEScreenRecord*>` at 0x1c, culling, activated flag, name, screen id | 0x80 (static global) |
| GEScreen | 0x0c | texture manager, rasterizer index | 0x44 |
| GESurface | 0x08 | refcount (starts at 1) | 0x60 |
| GEMovie | 0x08 | refcount | 0x60 |
| GEVertexArray / GEPolygonArray | 0x04 | (vtable only) | 0x0c / 0x10 |
| GEWindow (concrete, no vtable) | 0x1c | HWND, origin, width, height, flags | allocated by renderer |

## What the renderer must fill in the per-screen record

- **ActivateScreen / ActivateRenderingSurface:**
  - set the primary, secondary and render-target surfaces, and the window
  - set `screen_activated`
  - write the initial render-state values
- **SetRenderTarget:** set the render target. **SetTexture:** set the current texture, and
  increment `tex_changes` when the texture changes.
- **Draw calls:** add their polygon counts to `scene_polys`.
- **ShowScene:**
  - increment `frames`
  - about once a second, using `stats_time`, convert the counters into fps, polys/frame,
    polys/sec and texture changes, then reset the counters

## Observed at runtime

- There are 2 screens. The second is registered but never activated: its state fields are
  uninitialised and it has no surfaces. The record lists only screen 0's.
- Screen 0's secondary surface is also its render target, with refcount 3.
- The window is 1920×1080, and the HWND is valid.

## Still unknown, not needed for the first build

- Rasterizer `0x2c–0x38`: engine-owned objects, created and destroyed by the base
  constructor and destructor.
- Record `0x2a4` and `0x33c`.
- The `GEViewport` internals (0x288 bytes) are only needed for 3D. The engine exports
  accessors for them (`GetFieldOfView`, `GetOrthographicProjection`, ...), so a renderer can
  call those instead of reading raw fields.

## Next: the first D3D9 test build (2D only)

1. **Skeleton DLL** with the 4 PIM exports and hand-built vtables for all 7 classes. The 184
   slots come from `catalogue/vtables.txt`. Unimplemented slots return a safe default and
   log once.
2. **Rasterizer:** base constructor, `AddValidScreen` chaining to the base, and `Activate` /
   `ActivateScreen` creating a D3D9 device on the engine's window. Fill the `[R]` fields.
3. **Screen and surfaces:** `CreateSurface`, `Lock`/`Unlock` (the engine writes bitmaps
   itself), `Blt`/`CopyTo`, colour keys, and front/back buffers as D3D9 surfaces or textures.
4. **Frame:** `BeginScene` / `ShowScene` / `Present`, plus the statistics.
5. **2D draw:** lines, points, text and HUD bitmaps.
6. **3D slots** (terrain, models, water, sky) return success without drawing.

**Success criterion:** menus and in-game HUD render correctly over a black world, with no
crash, and the stub-style log shows every slot that was hit and left unimplemented.

## GEModel / GEMaterial (2026-12-10, from DX7Rasterizer::DrawModelHierarchy 0x1000432e)

See `layouts/ge_layout.h` and the header of `d3d9r/model.c`. Summary:

- GEModel: 0x88 local GETransformation; 0xfc children / 0x13c count; 0x100 polygon array per LOD /
  0x154 LOD count; 0x104 vertex array per animation frame, 0x134 frame, 0x138 next frame, 0x130 blend;
  0x108 materials / 0x144 count; 0x128 scale (multiplied down the hierarchy, fed to
  IsPerspectiveModelVisible); 0x12c opacity.
- GEMaterial: 0x18 rgb; 0x24 GETexture* per screen; 0x2c / 0x30 first polygon / polygon count per LOD;
  0x34 / 0x38 first vertex / vertex count (same range in every frame); 0x44 opacity.
- Draw(GEModel*) = TSCriticalSection + Set3DMode + DrawModelHierarchy. DrawSky = Draw(GEModel*).
- Only the root model picks a LOD: f = min(1, 800 / viewport width * GetPixelSize(...) / lod_scale),
  lod = min(round((1 - f) * nlod), nlod - 1). Children always use LOD 0.
- Material: diffuse = (rgb, model opacity * material opacity), ambient = (rgb, 1). Standard vertices are
  expanded to D3DVERTEX_STD_COLOR with white colour.
- Observed in a Prehistoric skirmish: every node passed the engine's visibility test, no node had
  children, nothing used LOD > 0, ~21% of draws blended two frames, ~2.2 DrawSky calls per frame.

## Water and terrain overlays (2026-12-10)

- Terrain mesh: tile rows at 0x18f480 {first, count, ptr} with 0x1905dc row count (tile validity for
  DrawTerrainHighlight); the vertex window is 101 rows high, so k = (col - col0)*101 + (row - row0).
- DrawWater: water materials at mesh+0x50..0x54, 0x34 bytes each (texture first; lists at +0x14 drawn
  with CLIPPING FALSE and +0x24 with CLIPPING TRUE); counts go to screen record +0x330.
- DrawTerrainHighlight rect order is {bottom, left, right, top}, colour = alpha<<24 | rgb.
- Who calls the overlay slots (EE-AOC.exe world draw around 0x5136d3, rasterizer pointer 0x931910):
  - DrawTerrainGrid (vt+0x64) only when a debug flag is set.
  - DrawGridLines (vt+0x5c) when the segment vector at 0x9290a0 is non-empty. It is copied from
    terrain mesh +0x1955dc each frame (0x5126bd). Texture 0x9293f4 = "textures\AreaEffect", v at 0x8e9330.
    So it is the area-effect outline drawn on the tile grid (selected unit or building with an area
    effect).
  - Draw3DLine (vt+0x58) for each 0x18-byte entry at 0x929054 (built at 0x50bba4, same AreaEffect
    texture): the free-form area-effect outline.
