# Renderer options in the Video Settings screen

The renderer no longer injects these controls or reads `settings.ini`. This note is how that screen was
built, kept with the archive. The plug-in draws the DX7 picture and leaves Video Settings alone.



## How the game builds its screens

The interface is data. `Data/data.ssa` (a "rass" archive) holds `db\dbuicontrols.dat`, `dbuiforms.dat`,
`dbuicontrolevents.dat` and others, PKWARE-imploded. A loose `Data/db/dbuicontrols.dat` (2,924,864 bytes,
3401 records of 860 bytes) is also present and matches the archive's layout. Record fields used here:

| record offset | UIControlsTable offset | field |
|---|---|---|
| 0x000 | | name, e.g. "GS Vsync Checkbox" |
| 0x278..0x284 | 0x14 / 0x18 / 0x1c / 0x20 | rectangle in screen fractions: left, right, top, bottom |
| 0x28c | 0x104 | control id |
| 0x290 | 0x108 | form id (5 = Game Settings) |
| 0x2c0 | 0x128 | label string id (Language.dll) |
| 0x33c | | tooltip string id |
| 0x350 | 0x14c | visible |

`Low-Level Engine.dll` parses the table into `UIControlsTable` objects (constructor
`??0UIControlsTable@@QAE@ABUUIDbControl@@@Z` at 0x1006796f copies the fields above) kept in the exported
vector `UIControlsTable::sUIControlsArray`. Forms build their controls from it when they are created, after
the renderer has loaded.

The Video tab's controls are ids 3011..3032. Control **3287, "GS Fullscreen Antialias Checkbox"** (label 7198
"Fullscreen Antialiasing", tooltip 8602) is in the table with visible = 0 and the same rectangle as Battlefield
ambients (3032). Its events (367 check, 368 uncheck) go to the same AdvancedGraphicsSettingsChanged handler
as the other boxes, which only switches the Graphics Quality radio to Custom. Nothing in EE-AOC.exe reads the
box's state and the engine never calls `GERasterizer::SetAntiAliasing` (slot 42; never logged).

## What the renderer does

`d3d9r/uiopts.c`:

- once the table is loaded, sets 3287 visible and moves it to the Shadows column on the Vertical Sync row;
- every frame, if the Game Settings form (`UIManager::GetFormByID(5)`, manager at EE-AOC.exe 0x93191c) is
  visible: on opening, `UICheckBox::SetChecked` from the saved setting; after that, a change read with
  `GetIsChecked` switches MSAA and writes `d3d9-renderer/settings.ini`.

The boxes still apply when clicked. Cancel (control 164) closes the form in the same input turn, so the
restore is done from a hook on `UIButton::ButtonUp` before the game's own handler: Cancel puts back the
values from when the form opened, and Reset Defaults (control 229) turns every option off. OK leaves the
clicked values.

## MSAA

`d3d9r/msaa.c`. The engine locks the back buffer, takes DCs on it, copies from it, and expects it to persist
(D3DSWAPEFFECT_COPY), so the swap chain is unchanged and drawing goes to a separate multisampled render target
and depth buffer instead. `ms_dirty` means the MSAA target holds drawing that the back buffer lacks: it is
resolved with StretchRect before any back-buffer lock, DC, copy, screenshot or Present. `back_dirty` means the
CPU wrote the back buffer: it is copied up into the MSAA target before the next draw. Switching happens
between frames. In a 1920x1080 match: about 4 to 5 resolves a frame, still 144 fps (the frame cap).

With MSAA off there is no MSAA target, and every hook returns at once.

A/B: the same match at 0x/4x/8x (ctl `msaa N`). Pixels that change are model silhouettes and terrain triangle
seams; the interface is unchanged.

## More options (2026-12-11): anisotropic filtering, frame cap, borderless, gamma, render scale

### Renderer side (`d3d9r/opts.c`), set in `d3d9-renderer/settings.ini`

```ini
[video]
anisotropy=0     ; 0 off, 2, 4, 8, 16
frame_cap=0      ; 0 off, or frames per second (20..1000)
borderless=0     ; 1: a captioned (windowed) game window becomes borderless and covers its monitor
gamma=100        ; 100 = 1.0 (off), 50..250
```

Every option's off value leaves the DX7 path as it was: none of the new code runs until an option differs from its
default. The settings are read when the renderer starts, and applied between frames (after Present).

- **Anisotropic filtering**: when the engine asks for linear or anisotropic minification (D3D7 stage state 17,
  value 2 or 3), the minification filter becomes ANISOTROPIC and MAXANISOTROPY is set to the level. Turning it off
  again restores DX7's state (the engine's filter, MAXANISOTROPY 1). DX7 never sets MAXANISOTROPY (it stays 1);
  that was already our default (fidelity.md), so nothing changed for "off".
- **Frame cap**: Present waits (Sleep, then a short spin, on QueryPerformanceCounter) until 1/cap s after the
  previous Present. With vsync on, the slower of the two wins. Measured: `frame_cap=60` gives 16.7 ms/frame
  (60 frames per second) on the main menu, where it was 7.0 ms (144 Hz).
- **Borderless**: only acts on a captioned window (the windowed test mode, `D9R_WINDOWED=1`, or a windowed engine
  screen). It drops the caption and frame and sizes the window to its monitor. The back buffer stays the game's
  size and Present scales it. The window-size hold in screen.c follows (`d9_set_window_hold`). Verified under
  Proton with KDE Wayland: the window covers the whole screen, taskbar included (`re-work/shots/opt-bl`). The
  game's own fullscreen is already a borderless window at the mode size, so there's nothing to change there.
- **Gamma** (`d3d9r/gamma.c`): a post pass. `SetGammaRamp` does nothing for a windowed swap chain, and ours always
  is: DXVK, like Windows, ignores the ramp there. I measured no change at 1.4.
  - Before Present, the finished frame is copied (StretchRect) into a texture. It is then drawn back over the back
    buffer through a ps_2_0 pixel shader that looks each channel up in a 256x1 table, `pow(x, 1/gamma)`.
  - After Present, the uncorrected copy is put back. The engine relies on the back buffer keeping its contents
    between frames (the cursor save-under, CPU writes), so the corrected image can't stay in it.
  - The shader is compiled at run time with `D3DCompile` from `d3dcompiler_47.dll`. Proton ships that DLL in the
    prefix, and Windows 10+ has it, so nothing was installed or downloaded. If it's missing, gamma logs that and
    stays off.
  - It runs after `ms_read`, so MSAA's flags are unaffected. It affects only the game's window, not the desktop.
  - Measured at 1.40: the desktop capture's mean over a patch is 0.2253. The back buffer gives 0.1447, and
    0.2260 with pow(1/1.4) applied (`re-work/shots/ui4`). The renderer's own D9R_SHOTDIR / ctl shots are taken
    before the pass, so they show the uncorrected frame.
- **Render scale** (`render_scale`, percent, 100 = off): the swap chain stays the game's size, so locks, GDI and
  picking keep back-buffer coordinates. Drawing goes to `ms_rt` at that percentage (the same target MSAA uses;
  with both on, the target is multisampled at the scaled size, resolved, then stretched). Viewports are scaled
  on the way to the device. 2D draws that go through the ortho projection keep logical pixel positions, and the
  scaled viewport places them. XYZRHW draws through the D3D7 shim are copied and scaled, because the viewport
  does not move them. A size change uses LINEAR; an equal size stays `D3DTEXF_NONE`, so 100% with MSAA off
  creates no target and 100% with MSAA on resolves exactly as before. The menu cycles 100, 75, 50, 125, 150, 200.
  `ctl scale N` sets it for the running game and does not save it. Checked at 50% (2026-12-14): the draw target
  was 960x540 for a 1920x1080 back buffer, the main menu's Game Tools button stayed within 1000 pixels of the
  reference at 12% fuzz, and the inland save's HUD still sat on the frame. At 200% with antialiasing the target
  is 3840x2160 and multisampled. The engine does not send the viewport again when that target appears, so a
  1920x1080 viewport was left on it and only the top-left quarter of the picture was drawn (the rest was leftover
  memory, including pieces of the Graphics screen). The logical viewport is put back onto the target whenever
  the target is bound. A multisampled target is resolved before a scaled copy; StretchRect cannot do both at once.

### Video Settings controls (`d3d9r/uiopts.c`): working

The four options are real checkboxes in the middle column of the Model Detail / Effect Detail box, from top to
bottom:
- Borderless Window
- Frame Cap
- Anisotropic Filter
- Gamma

A multi-value option is a cycle box: each click moves to the next value (frame cap Off/60/75/120/144/240,
anisotropy Off/2x/4x/8x/16x, gamma Off/1.10/1.20/1.30/1.40/0.80/0.90). The label shows the value, and the box is
ticked whenever the option isn't off. A click applies at once and is saved to settings.ini. As with the
antialiasing box. Cancel restores every option, including that box, to the values from when the form
opened, and Reset Defaults turns them off. `D9R_UIOPTS=0` leaves the boxes
out.

How it works (Low-Level Engine.dll):
- **How a form builds its controls:** `UIForm::Open` (0x10072834) walks the form's own UICDatabase list. That's
  the form+0x48 vector of 8-byte `{index into sUIControlsArray, control}` pairs. For each pair it:
  - calls `UIControlsTable::CreateControl`;
  - calls `UIForm::AddControl(control, entry+0x10c group)`, which stores the control at
    form+0xf8[control+0x7c];
  - sets the control's visibility from entry+0x14c.

  Adding entries to `sUIControlsArray` alone does nothing. That was the earlier failure.
- **The ids looked "found" earlier only because of a bug:** `UIForm::GetControlById` returns form+0xf8[-1]
  (garbage) for an id that isn't there. That explains the earlier SetText crash and the "ticked" readings.
  uiopts.c now looks controls up itself (form+0xf8, form+0x170 slots, id at control+0x80).
- **The clones:**
  - Each is the antialiasing entry copied with the `UIControlsTable` copy constructor, and given an id
    (39001–39004), a rectangle, visible = 1 and unticked (+0x14d = 0).
  - Each gets the next control slot (entry+0x114, which becomes control+0x7c).
  - The form's two slot arrays (form+0xf8 and +0xfc, form+0x170 entries) are regrown with the engine's own
    allocator (0x100847f0, as `UIForm::Init` does). The clones are then added to the form's list with
    `UIForm::AddDatabaseControl`.
  - This is done once per form object, while the form is closed.
- **Labels and tooltips:** these use fake string ids. Low-Level Engine.dll's `LoadStringA` import is redirected
  in memory, which answers them. The control id is the label; id+100 is the tooltip, and its offset is found as
  the entry field that held the antialiasing tooltip, 8602. `UICheckBox::SetText` relabels a box live after a
  click.
- **Click areas:** the left column's radios and boxes had rectangles reaching into the middle column, and they
  took the clicks (the first test click picked Model Detail Low; Cancel undid it). Their right edges now end
  where the middle column starts. Their visible text is short, so nothing looks different. Only the Video
  tab's controls (ids 3011-3032) are trimmed: form 5 also holds the Audio and Interface tabs, and trimming by
  row alone cut the Interface tab's Network Adapter Options controls (3370-3372) short (fixed in 519ea9b).

Screenshots:
- `re-work/shots/ui3/__wait/settings.png`: the first drawn version.
- `re-work/shots/ui4/m1.png`: anisotropy 4x and gamma 1.40 after clicks.
- `re-work/shots/ui4/desk-gamma.png`: the desktop with gamma applied.
- `re-work/shots/ab-d9/tip.png` and `desk-borderless.png`: a custom tooltip, and borderless and the frame cap
  turned on live.

A/B with everything off, against a fresh same-session DX7 run (`re-work/shots/ab-d9` vs `ab-dx7`,
`-fuzz 2%`):

| Screen | Pixels different | Notes |
|---|---|---|
| menu | 1 | |
| sp | 342 | Same as every earlier baseline |
| tools | 38 | Same as every earlier baseline |
| settings | 12873 | See breakdown below |

Settings breakdown:
- 8007 in the top half: the Video Card name "(DXVK)", same as before.
- 3816 for the new boxes column.
- 799 for the antialiasing box.
- About 250 elsewhere in the box.

## Water option (`d3d9r/water.c`)

`settings.ini` `water=0` (Classic, the default), `1` (Shader) or `2` (Shader + Reflections). In the menu, the "Water"
cycle box is on the Hi-Res Filter row of the middle column. `ctl water N` switches it for tests without saving.

### What DrawWater gives us

DrawWater (slot 27, DX7 0x10006fcc) draws the water materials (mesh +0x50) through DrawTerrainMaterial. Each
material contributes its unclipped list, then its clipped list.

The vertices are already in camera space. TransformToCamera fills them in the mesh's 101x101 window at +0x12ba90:
- The ripple is a sine of x·y + time on the height, at the engine's water amplitude.
- Shore vertices dip.
- The transform used is the viewport's camera transform at +0xf0.

The device transforms are: world identity, view = the y/z swap, projection = the viewport's.

Per vertex we have the camera-space position, the light colour × shade, the alpha (from the triangle, or 1 − shade
at the shore), the UVs, and, from the vertex's slot in the window, the world grid x/y.

Draw order: the engine draws water after the terrain and before the models (ships are drawn after it), so the
terrain and sky are already in the frame when the water is drawn.

### Shader mode

Vertex/pixel shaders are compiled at run time with `d3dcompiler_47` as vs_3_0/ps_3_0. The vs_2_0/ps_2_a pair
compiled but `CreatePixelShader` failed under DXVK.

The shaders draw the same triangles, colours, alphas and texture as classic, so the game's colour and shore
blending stay. On top of that, the pixel shader adds:
- normals from three travelling cosine waves over the world grid position (no art);
- a Fresnel blend (0.12 + 0.55·(1−N·V)^4) toward a reflection colour;
- a sun highlight from the first enabled directional light.

Fog is passed through the vertex shader's FOG output with the engine's FOGSTART/FOGEND.

### Reflections mode

- Before the water draw, the frame so far is copied at half size into a texture: StretchRect, outside the scene,
  from `ms_rt` after `ms_gpu` when MSAA is on.
- The reflected view ray is followed 12 units, projected to the screen, offset by the wave normal, and sampled
  there.
- Off-screen samples fade to the sky colour, which is the fog colour, or a pale blue if that colour is dark.

Why screen space: the renderer doesn't drive the scene; the engine sends draw calls after doing its own CPU culling
for its camera. A mirrored re-render would mean recording the frame's terrain and model calls and replaying them
with a mirrored view, and the culled set would still be the wrong one. A sky-only environment adds little,
because the camera looks down. The frame copy reflects what is near the water on screen (shore, buildings), at the
cost of a half-size copy each frame. Models drawn after the water (ships, units) don't appear in it.

### Compatibility

- Classic runs no new code: DrawWater only tests `g_opt_water`.
- The frame copy and shaders are released on device reset and loss (`try_reset`), and on device creation. The
  gamma pass's copy texture is now released before Reset too; it wasn't before.
- Gamma, frame cap and MSAA are unaffected. The water draw calls `ms_gpu` like every other draw.

### Measured

A/B save, 1920x1080, vsync 144 Hz: 6.9 ms/frame in every mode. Time outside Present was 3.0–3.1 ms (classic),
2.97 ms (shader) and 3.0 ms (reflections), so the cost doesn't show next to the vsync wait.

Screenshots:
- `re-work/shots/w3/{classic,shader,refl}.png`: the first tuning.
- `re-work/shots/wab-d9/{shader,refl}.png`: finer waves, with the Alliances dialog left open over part of the
  view.
- `re-work/shots/wab-d9/__wait/settings.png`: the Water box.

Ships on the water look the same in every mode, because they are drawn after it.

## Water 3: Source-style (`d3d9r/water3.c`)

`water=3` ("Water: Source" in the menu). Modes 0–2 are unchanged. Classic runs none of this: every new hook is
behind `g_opt_water >= 3`.

### How the camera is recovered

There is no XYZRHW: the renderer sets every 3D transform itself.
- **Terrain and water** come in already in camera space. TransformToCamera applies the viewport's camera
  transform at +0xf0, and they are drawn with VIEW = the y/z swap.
- **Models** come in world space, with WORLD = their GEModel transform and VIEW = camera transform × swap. That is
  `set3d`, exposed as `ras_camview`.

So every 3D draw is `p·W·V·P` with a V we know. The water plane in view space:
- the normal n is world up (`Xform_ApplyPt` on the camera transform, swapped);
- the height h is the mean of the drawn water vertices along n.

That gives the reflection `R = I − 2nnᵀ`, translation `2hn`, and V' = V·R. Lengyel's oblique near plane on the
water plane clips anything below the water. The cull mode is swapped.

### The replay list

- `model.c` and DrawTerrainMaterial record each draw when water=3:
  - vertices and indices (copied)
  - WORLD and VIEW
  - stage 0/1 textures (AddRef'd), stage and sampler states
  - the material and about 28 render states
- Only main-camera draws are kept: terrain, and models whose VIEW equals `ras_camview`. The HUD portrait and the
  sky use other views.
- The engine draws water after terrain and before most models. The mirrored replay therefore uses this frame's
  draws so far, plus the previous frame's models drawn after its water. Those reuse their world transforms under
  this frame's camera.
- The lists swap at ShowScene.

### Passes at DrawWater

1. Copy the frame so far (the refraction source).
2. Mirrored replay into the reflection target. Fog and lighting are off for models in it: the engine's lights
   came out black when mirrored.
3. Terrain replay with a small vs/ps writing depth below the water plane into R32F (water thickness).
4. The water itself (ps_3_0):
   - three scrolling samples of a 256² tiling normal map, generated at startup from integer-frequency waves (alpha
     is foam noise), with world-grid UVs;
   - refraction distorted by the normals and kept to underwater pixels;
   - Beer-Lambert absorption toward a deep colour taken from the game's water hue;
   - Schlick Fresnel toward the reflection;
   - a sharp sun specular plus a broad sheen;
   - shoreline foam and a soft shore edge from the thickness;
   - the game's fog.

Device state is saved and restored with a state block, and the stage-0 texture is rebound through the engine's
cache. The targets are DEFAULT pool and released on reset, through `water_device_gone` → `water3_gone`. The frame
copy resolves `ms_rt` under MSAA; the extra targets are single-sample.

### Tuning (settings.ini [video])

| Key | Meaning |
|---|---|
| `water_reflect_res` | Target size divisor: 1 = full, 2 = half (default) |
| `water_wave` | Wave strength |
| `water_specular` | Sun highlight (default lowered 2026-12-12 to what 40 was: at the old strength the wave glints saturated to white streaks) |
| `water_reflect` | Reflectance |
| `water_refract` | Refraction distortion |
| `water_depth` | Absorption |
| `water_foam` | Shore foam |
| `water_tile` | Wave size |

All except `water_reflect_res` are % of the default (100). At run time: `ctl w3_wave N`, `w3_spec`, `w3_refl`,
`w3_refr`, `w3_depth`, `w3_foam`, `w3_tile`. `w3_dbg 1|2|3` shows the reflection, refraction or depth.

### Measured

1080p, 4x MSAA, vsync 144 Hz:
- frame rate stays at 144.6 fps (one 12-frame window read 142.9);
- the water3 CPU time is 0.45–0.73 ms per frame, replaying 140–324 records and 9k–27k vertices.

Screenshots: `re-work/shots/w4d/source.png` (final), `w4d/d1.png` (the reflection target: the mirrored ships),
`w4b/` (early tuning).

### Limits

- Models in the reflection are drawn with the lights they were drawn with: each model record keeps the 8
  lights in force (deduplicated per list). Lights are world space, so the mirrored view mirrors them along with
  the normals. Earlier, models were drawn unlit, because the lights in force at DrawWater aren't the models'
  lights and came out black. On the A/B save the lit and unlit reflections differ in 0.09% of pixels: the
  models' shading is mostly in their vertex colours. `ctl w3_unlit 1` draws them unlit for comparison.
- The sky: DrawSky draws are recorded as their own kind (model.c sets `g_wsky`). Their view has the main
  camera's rotation and its own translation, so the reflection draws them first, mirrored about a plane through
  the eye (the reflection without its 2hn offset), with no depth and no oblique clip. On the A/B save the game's
  sky is two pieces: an untextured box in a flat `b2e4fb`, and one small blended textured piece with zero vertex
  alpha. The old fallback clear already used the fog colour, which equals that sky colour there, so the
  reflection doesn't visibly change. The pass keeps it right where the fog and sky colours differ.
  `ctl w3_nosky 1` skips it.
- Particles and effects. Two paths, both recorded now. EE-AOC's effect classes (EEE2DExplosion, EEE3DParticle
  and others) draw through rasterizer offset 0x4c, `Draw(GEModel)`, like any model: in a sea battle that is the
  dark smoke and fire of burning ships, and small untextured debris quads drawn after the water. The grey gun
  smoke is a polygon array (slot 13, `Draw(GEPolygonArray)`): about 190 translucent polygons a frame, drawn after
  the water, which the reflection skipped until it recorded slot 13 too. Ship wakes are slot 13 as well, flat at
  water height; recording them does no visible harm. Anything drawn after the water is replayed from the previous
  frame's list. Checked in a Scenario Editor test battle (three Dreadnoughts a side, Test button) with
  `ctl w3_hide 1`, which records models and polygon arrays but doesn't draw them, so only their reflection shows:
  with the hidden models, mirrored grey puffs follow the gun smoke; before the fix none appeared. No cost at
  144 fps. `ctl w3_trace 1` logs one frame's 3D draws in order.
- On-top overlays. The world render draws selection rings, health bars and area rings before the water, with the
  viewport depth range 0..0 so they always pass the depth test (DXVK stores 0..0 as 0..0.001). Classic water is
  see-through, so they show through it; Source water is opaque and covered them, leaving only a wavy red copy in
  the refraction (seen in the editor test battle with ships selected). While the last frame drew Source water,
  each such draw (model, 2D quad, 2D or 3D line) is now held back with a captured D3DSBT_ALL state block and drawn
  right after the water, or at the end of the scene if DrawWater was not called. They aren't reflected. Difference
  left: a held-back ring is drawn after the ships, so it crosses a hull where DX7's ring went under it.
  DrawWater is still called when the camera is over the middle of an island and the lists hold no water triangles.
  That used to set "water was drawn" and then return, and the end-of-scene flush treated that flag as "already
  drawn" and threw the held overlays away. Health bars and the other 0..0-depth UI vanished; the screen-edge HUD
  is drawn at depth 0..1, so it stayed. Those overlays are now drawn at that return, and a leftover at the end of
  the scene is drawn instead of dropped. Checked on the A/B save with the camera inland (2026-12-14): the log
  drew the held overlays every frame, and selecting the Capitol showed its green bar and the territory lines
  across the middle of the view.
- Unexplored water. The engine darkens terrain by its shade (vertex colour = material x shade; shade is 1.0 on all
  visible water, 0 in unexplored areas). Shader and Source water added the sky or screen reflection and sun glints
  on top regardless, so unexplored sea showed grey speckles (Shader) or full mottled water (Source). Both shaders
  now get the shade and an overlay flag per vertex and scale the reflection and glints by it, so unexplored water
  is black as in Classic. Visible water is unchanged.
- Records drawn before the first terrain of a frame have no main view and are skipped.
