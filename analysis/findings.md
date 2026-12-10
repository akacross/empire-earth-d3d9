# Renderer call profile: skirmish session (2026-12-10)

Source: `rasterizer-stub/rasterizer_log.txt` written by `DX7HRTnLLogger.dll`. Full aggregate:
`summary.txt` (from `parse_log.py`).

- Session: 990 s logged, **970 s in a match** (75,358 frames), with Wine's built-in DirectDraw renderer.
- In-match fps (including stub overhead): **mean 77.7, min 61.6, max 92.4**.
- **141 of 184** methods were called at least once.

## What one in-match frame looks like

| Per frame | Call | Notes |
|---|---|---|
| 1 | `BeginScene`, `SetRenderTarget` | |
| 2 | `DrawSky` | sky model, twice |
| 1 | `Draw(GETerrainMesh&)` | → about **101 × `DrawTerrainMaterial`**, one per terrain material batch |
| 0.28 / 0.20 | `TransformToCamera` / `Light(GETerrainMesh&)` | only on frames where the camera or lighting changed: the renderer caches transformed and lit terrain |
| 1 | `DrawWater` | |
| 156 + 172 | `Draw(GEModel*)` + `DrawModelHierarchy` | units and buildings |
| 176 / 95 / 8 | `RemoveLight` / `UpdateLight` / `AddLight` | lights are reset per model |
| 411 | `SetTexture` | about 1.3 per model or bitmap; caching state would remove most |
| 109 | `Draw(GEBitmap*)` | HUD and UI sprites |
| 24 / 10 | `Draw(GERhombus*)` / `Draw(GELine*)` | selection markers, minimap and HUD lines |
| 13.5 | `Draw(GEText*)` | GDI text: one `TextLock`/`TextUnlock` per frame, `GetTextDC` per string |
| 1 | `Lock` → `GetMemoryAddress`/`GetBytesPerRow` → `Unlock` | the CPU writes pixels into one surface every frame |
| 4.8 | `DX7Surface::CopyTo` | surface-to-surface copies |
| 2.8 | `ClearZBuffer` | |
| 1 | `ShowScene` → `Flip` | present |

That's about **570 draw-type calls per frame**: trivial for D3D9 or D3D11.

## The hot path is CPU geometry building, not drawing

About **6,000 virtual calls per frame** go to vertex and polygon arrays:

| Per frame (avg / peak) | Method |
|---|---|
| 1268 / 2217 | `DX7StdColorVertexArray::GetPoint` |
| 1115 / 1809 | `DX7StdColorVertexArray::SetPoint` |
| 625 / 1810 | `DX7StandardVertexArray::GetPoint` |
| 391 | `…::SetTextureCoordinate` |
| 303 / 228 / 197 | `SetColor` / `SetNormal` / `SetOpacity` |
| 198 / 2825 | `SetVertex` |
| 3 × 189 | `DX7PolygonArray::GetVertexIndex1/2/3` |
| **59 / 59** | `CreateVertexArray` + vertex-array destructor: temporary arrays are created and freed every frame |

The engine builds and reads geometry on the CPU one vertex at a time through these methods. A new
renderer can't change that, so its vertex and polygon arrays should be plain system-memory arrays
with very cheap accessors. Copy them into a dynamic GPU buffer once at draw time, and pool the 59
per-frame temporary arrays instead of allocating them.

## Never called this session (43 slots)

- **`DX7Movie` (all 8) and `CreateMovie` (2):** intro videos are skipped by dreXmod
  (`SkipIntroMovie=1`). Campaign cutscenes probably still use them, so they're needed eventually,
  but not at first.
- **`RestoreSurface` / `RestoreAllSurfaces` / `SetMode`:** surfaces were never restored after a
  device loss in this session. If you tabbed out during the match, the engine never asked the
  renderer to restore anything, which fits the "cursor copies after tabbing out" bug. A new renderer
  should handle device loss itself.
- **Debug and rarely used features:** `Clear`, `DrawTerrainGrid`, `DrawTerrainHighlight`,
  `Draw3DLine`, `Draw(GEPoint*)`, `Draw(GEText*, GESurface*)`, `SetDebugColor`,
  `SetDisplayNoTextureMode`, `SetDisplayOverdrawMode`, `SetFogValue`, `GetCaps`,
  `CanDoCurrentState`, `ActivateRenderingSurface`, `GetAvailableVideoMemory`, two
  `CreateTextureHandle` overloads, and assorted vertex-array getters and setters. These can be
  stubbed in a first version (log and return success), then filled in.

## Port order this suggests

1. **Frame skeleton, render states, 2D:** `BeginScene`/`ShowScene`/`Flip`/`SetRenderTarget`,
   state setters (with redundant-state filtering), `Draw(GEBitmap)`, rhombus and line, the GDI text
   path, the per-frame `Lock`/`GetMemoryAddress` surface, `CopyTo`. Gets the menus and HUD working.
2. **Vertex and polygon arrays plus generic draws:** cheap CPU arrays, a dynamic buffer upload,
   pooled temporaries, `Draw(GEPolygonArray…)`.
3. **Models and lights:** `Draw(GEModel)`, `DrawModelHierarchy`, `Add/Update/RemoveLight`,
   `SetTexture` and texture handles. This needs the `GEModel` and `GETexture` struct offsets.
4. **Terrain, water, sky:** `Draw(GETerrainMesh)` → `DrawTerrainMaterial`, `TransformToCamera`,
   `Light(GETerrainMesh&)`, `DrawWater`, `DrawSky`. This is the struct-heavy reverse-engineering part.
5. **The rest:** movies, device-loss restore, debug modes.

## Open question

The log stops at about 990 s with no shutdown calls (`Release`, `SetMode`, destructors), unlike
the earlier test where Proton closed the game. Either the in-game quit skips the renderer teardown
(it may call `ExitProcess` directly) or the game crashed on exit. It doesn't affect the profile, but
it's worth checking before a new renderer relies on a clean shutdown.
