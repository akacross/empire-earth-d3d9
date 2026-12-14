# D3D9 renderer vs. DX7HRTnLDisplay.dll: fidelity audit

The optional picture features (multisampling, render scale, shader water, gamma, anisotropy, borderless,
frame cap, and the injected Video Settings boxes) were removed. What this audit checks is the DX7 path,
which is what the plug-in draws.



The decompiles used are in re-work/gh/out/0x<VA>.c (Ghidra, DX7HRTnLDisplay.dll image base 0x10000000).
The audit read every implemented ras slot that sets device state against its DX7 code.

## Discrepancies found and fixed (commit 5dd75a2)
| Area | DX7 | Before | Now |
|---|---|---|---|
| Alpha reference (SetAlphaTestingReferenceValue) | `__ftol(v*255)` (truncates) | rounded | truncated |
| Fog colour | components `__ftol(c*255)` | rounded | truncated |
| SetAlphaTestingCompareState | returns early when v == cached rec+0x2e8 (so the activation call leaves ALPHAFUNC at ALWAYS, not NEVER) | always applied | DX7 early-out kept, bug included |
| SetColorKeying | enabled only when v == 1 | v != 0 | v == 1 |
| CLIPPING | ActivateTheScreen sets CLIPPING 0 and EXTENTS 0; slot 13 turns CLIPPING on for its own draw | D3D9 default (TRUE) | FALSE at device init |
| ShowScene statistics | every 12 frames: per-frame = sum/12, per-second = sum*1000/ms (0 if ms<=0), fps = 12000/ms, then every counter including frames is reset | running totals | as DX7 (our own `total` counter is used only for logging) |
| SetRenderTarget | acts only when the target changes | SetViewport every frame | only on change; the d7 width/height are updated |
| CanDoCurrentState | SetTexture(vt[61]) then ValidateDevice | ValidateDevice only | as DX7 |
| Text shadow (slots 15/16) | white shadow when r+g+b <= 0.1, black otherwise; the DC bk mode is restored | black when r+g+b > 1.5 | as DX7 |

## Discrepancies found and fixed (2026-12-13 audit)
Decompiles from REA (`rea decompile-all`, re-work/dx7-all/functions/0x<VA>.c). Checked in game against
`D9R_DX7=1` on the same save: menus unchanged pixel for pixel, a match within 0.47% (all of it unit and
cloud animation between runs).
| Area | DX7 | Before | Now |
|---|---|---|---|
| Colour bytes (vertex SetColor 0x1000eb90/0x1000ec2c/0x1000ecba, overlay highlight 0x1000665d) | `fmul 255.0f`, stored as a float, then `fistp` (round half to even), no clamp or mask | rounded half away from zero, then clamped or masked | as DX7 (`d7_c255`) |
| GetColor / GetOpacity (0x1000ea65, 0x1000eb0c) | byte times the float 1/255 (0x3b808081) | divided by 255 | as DX7 |
| Text colours (slots 15/16, 0x10003328) | `__ftol(c*255)` (truncates), each byte masked | rounded | as DX7 |
| Opaque text with a shadow | GDI fills the shadow string's cell (offset 1,1) with the background, draws the shadow, then the main string's cell covers all but a 1-pixel strip right and below | one background cell | GDI's order |
| Polygon array size (slot 9, 0x10002b7b) | count*6+12 (a 16-byte object plus 3 indices per polygon) | count*6+8 | as DX7 |
| Model LOD with a NaN distance | the compare treats NaN as above 1, so LOD 0 | NaN not clamped | as DX7 |
| Surface transparency colour (ctor 0x1000ed72) | starts white | zero (black) | white |
| Creation colour key (CreateSurface 0x1000d82c) | desc.colorkey sets DDSD_CKSRCBLT with a zeroed key: black is keyed out until SetTransparencyColor | no key until set | as DX7 |
| Mip levels (slots 12, 19, 21, 24, 25) | each level reports the caller's description: type 6, the chain's mip count, width and height shifted right with no floor | type 7, real size | DX7's description reported; the real size is kept internally |
| Back-buffer fill (Clear 0x1000ef11/0x1000ee83) | colour packed with GEPackColor in the surface's format | rounded to 32-bit ARGB | packed in the format, then expanded |
| TransformToCamera planes | the engine's UMTan, UMArcTan and UMCos, then GEVector::Normalize | libm | the engine's functions |
| Terrain with no visible rows (0x10004f04) | a black, untextured ground plane: 4 triangles, ±1000 to the sides | nothing drawn | as DX7 |
| Slot 13 with no polygons | world, CLIPPING and SetTexture still set before the early-out | returned first | as DX7 |
| Wait for VSync | Flip reads rec+0x33e every frame | interval fixed at device creation | the device is reset to the new present interval when the setting changes (one reset after activation when it is off) |
| Movie Stop (0x10002962) | waits for PlayBink's last event (after BinkClose) | returned at once | waits for our thread |

Checked and left: the x87 precision is 0x027f (53-bit, round to nearest) under both renderers. The
Set3DMode dirty-flag differences (slots 19, 22, 23) can't be seen, because the world render order (EE-AOC
0x5131a4) always calls SetViewport between overlays and models. Keyed textures bound with keying off and
alpha test or blending on (DX7 would show the keyed texels, ours bakes them to alpha 0): this never happened
in the menus or a match.

## Discrepancies found and fixed (2026-12-13, second round: activation, states, textures, surfaces)
The groups left out of the first round. Checked against `D9R_DX7=1`: menus unchanged pixel for pixel, a match
within 0.46% of DX7 (as before). Not yet run: the Scenario Editor (it takes the same Deactivate path).
| Area | DX7 | Before | Now |
|---|---|---|---|
| SetTexture (0x1000bf2d) | clears the texture's dirty byte +0x6a once its states are applied | never cleared, so every later SetTexture of it redid the bookkeeping and counted as a texture change | cleared |
| SetFogColor (0x1000ba27) | `((r \| 0xffffff00) << 8 \| g) << 8 \| b` from `__ftol(c*255)`, no clamp | each byte clamped to 0..255 | as DX7 |
| Deactivate (0x1000ab8c) | RemoveAllLights on each screen before its device is released, which also frees the 8 light slots | the slots stayed marked as used across a re-activation | as DX7 |
| ActivateScreen surfaces (0x10009b21) | fullscreen: the back buffer's description is the flip chain's with type 7, so it carries the back-buffer count; windowed: the primary has no back buffers | back buffer 0, windowed primary bbcount | as DX7 |
| ActivateScreen z-buffer | depth 32 for format 9, else 16; CreateSurface turns 12 into D16 and 13 into D32 first, keeping that depth | format 11 for everything but 9 | as DX7 |
| CreateSurface z formats 12/13 (0x1000d82c) | 12 tries D16, D24, D32; 13 tries D32, D24, D16; the surface keeps the caller's depth, the caller's description gets the format's | 12 became D24, 13 D32 | as DX7 (the first choice always works here) |
| CreateSurface depth | the caller's depth is left alone for other surfaces | overwritten from our format table | left alone |
| GetAllocatedSize (0x1000fab3) | (depth >> 3) * height * width from the description, plus every attached surface's size | pitch * height, attached surfaces left out | as DX7 |

Checked and matching: every render-state setter (slots 37-60, 64, 65: mappings, the cache early-outs, and DX7
sets no render state behind the caches' back), the SetTexture stage mappings, CanDoCurrentState, GetCaps,
GetCanModulateTextureAlpha, GetDirtyRectangleSupport, the texture handle slots (all no-ops in DX7), the
surface getters (slots 9-15), Clear and CopyTo (rectangles truncated with `__ftol`), the screen's capability
flags (all 1 on a modern system) and ActivateTheScreen's device states.

Third round, the differences the second round left (checked: menus unchanged, a match within 0.46% of DX7,
the Scenario Editor at 1024x768 and its sea battle as before):
| Area | DX7 | Before | Now |
|---|---|---|---|
| Video memory (29/30/81, 0x1000adb4) | IDirectDraw7::GetAvailableVidMem(DDSCAPS_VIDEOMEMORY); 29 and 30 go through slot 81; 0xd when the total is 0. On Wine: the adapter's memory clamped to 32 bits | a fixed 256 MB | DXGI's dedicated memory for the same adapter (3072 MB on an RTX 3070 under DXVK); free = the device's available texture memory |
| RestoreAllSurfaces (scr 17, 0x1000de68) | TestCooperativeLevel; while it fails, Sleep(100) and return 1; else IDirectDraw7::RestoreAllSurfaces | always 0 | lost: Sleep(100) and 1; needs reset: reset |
| SetViewport / SetRenderTarget (62/77, 0x1000c6a1 / 0x1000bbd3) | SetViewport keeps what it applied (floored rect, raw z) in its D3DVIEWPORT7 and sets +0x6d; a target change applies that viewport with the target's size, without the base SetViewport | a target change re-applied the engine's stored viewport through slot 62 | as DX7 (the mirror at per-screen +0x00 holds it too) |

Where the engine uses them (EE-AOC.exe, found by logging the callers):
- GetTotalVideoMemory, once at start-up (0x548631): the Video Settings mode list leaves out a mode when
  3 * (bpp / 8) * width * height is more than the total (at least 4 MB). With 256 MB that dropped modes above
  about 22 million pixels (8K); DX7 on Wine offers them. GetAvailableVideoMemory is never called.
- GetDesktopRectangle, once (0x5447bb): it places and sizes the game window when it is created. DX7 re-reads
  the monitor's rcMonitor on every call (UGetOSType is 3, an NT 5+ system, on Wine); ours keeps the start-up
  value, the same rectangle. Checked and matching.

Differences left, not visible so far:
- AttachSurface / DetachSurface (srf 1, 6) are no-ops; DX7 changes the attached list. They log their first
  calls; none seen in the menus, a match or the Scenario Editor.
- RestoreAllSurfaces is not seen called (it logs its first calls with the caller).
- Wine's D3D7 SetViewport refuses a viewport that sticks out of the target and keeps the old one; ours clips
  it. The engine has not been seen to send one.

Fourth round, text edges (2026-12-13):
- DX7 draws GEText with ExtTextOutA on the back buffer's DC. Under Wine that DC is a DIB over the surface, and
  dibdrv blends each antialiased glyph pixel into the pixel already there with an integer formula (glyph
  level 0-16, a range from a gamma ramp per channel: graphics.c get_range, primitives.c aa_color). That is not
  an alpha blend. We drew the string into a texture and alpha-blended it, so edge pixels were a few levels off.
- Now (textblend.c): the glyph levels come back from a white-on-black GDI render of the string (each level
  has its own ramp value). The pixels under the string are copied to a texture (StretchRect), and a ps_3_0
  shader applies GDI's formula, with the opaque cells and the shadow drawn first as GDI does.
- Where glyphs overlap (negative A or C widths, such as the Single Player Options title), GDI blends the later
  glyph over the earlier one. Those strings are rendered glyph by glyph (two levels per pixel at most) and
  checked against the whole-string render. Anything else falls back to the old blend.
- Positions are truncated as DX7's `__ftol` does.
- A self-test runs at the first string: 14400 of 14400 pixels match Wine's own output (four text colours over
  a varied background).
- Against a DX7 menu tour (re-work/shots/2026-12-13/menu-dx7 vs text-d9), exact pixels different:

  | Screen | Before | Now |
  |---|---|---|
  | Main menu, outside the tooltip | 528 | 0 |
  | Single Player Options | 3419 | 0 |
  | Game Tools | 1935 | 0 |

  Video Settings differs only where the screens differ: the Video Card name, the 3D Acceleration list and our
  extra options.
- In a match, the same view with the new and old blend (text-d9/new.png, old.png vs fx-dx7/ig/a.png): of the
  HUD pixels the two blends change, 8623 match DX7 exactly with the new blend and 479 with the old.
- Cost: levels and extents are cached per font and string (up to 16 MB, cleared on a device reset). A string
  takes about 11-17 us (lookup, upload, copy, draw) against about 27 us for the old blend.
- `D9R_TEXTBLEND=0`, or ctl `textblend 0`, turns the old blend back on for comparison.

16-bit textures (2026-12-13):
- DX7 creates textures in the surface's own format, so a 16-bit texture stays 16-bit and the GPU expands each
  channel by repeating its bits (5-bit 28 -> 231). We upload every texture as A8R8G8B8 and expanded with
  rounding (28 -> 230). The Scenario Editor's bottom panel is R5G6B5: 76% of its pixels under DX7 are
  bit-replicated 565 values, 76% of ours were rounded ones, and about 56000 of its pixels were 1 level off.
- Now surface.c expands by bit replication (textures and CPU format conversions). The editor panel matches DX7
  exactly (re-work/shots/2026-12-13/ed-dx7 vs ed-d9). In the editor's sea view, pixels more than 1 level from
  DX7 went from 219165 to 49659 (the rest is water animation). Menus and the single-player sub-screens are
  unchanged and match DX7 exactly. In a match, pixels off by more than 1 level went down about 2%.
  The remaining 1-level differences there split evenly between +1 and -1 (animation).

Colour keying under D7VK (2026-12-13):
- D7VK, the game's ddraw.dll, emulates D3D7 colour keys in its fixed-function shader (WinterSnowfall/d7vk,
  devel branch: src/d3d9/shaders/d3d9_fixed_function_frag.glsl, sampleTexture). It fetches the nearest mip-0
  texel, discards the pixel when all four channels are in the key's range, and otherwise uses the filtered
  sample with the texture's own alpha. Only stage 0, only with COLORKEYENABLE on and DDSD_CKSRCBLT set.
- Ours bakes keyed texels to alpha 0 and uses an alpha test, so with filtering on a sprite's edge can differ by
  up to half a texel.
- Never seen in use: with a probe on every draw path, no keyed texture was drawn with keying on in the menus,
  the single-player screens, the Scenario Editor or a match. ck_probe (d3d7shim.c) logs it if it ever happens.

More screens against DX7 (2026-12-13; re-work/shots/2026-12-13/sp-dx7, xt-dx7 vs xt-d9):
- Pixel-identical: Play Campaign, Roman Campaign, Game Setup (random map), Learning Scenarios, Play Scenario,
  Play Saved Game (re-work/tools-local/sp2.sh), the Audio tab, the Interface tab, the Civilization Builder,
  Game Tools and the Campaign Editor.
- Found and fixed: the Interface tab's Network Adapter Options title and Adapter Selection box (controls
  3370-3372, form 5) were cut to a third of their width. uiopts.c trims the right edges of the Video tab's
  left-column controls so they don't take the clicks meant for our option boxes, and it trimmed every form-5
  control in those rows, including the other tabs' (form 5 holds all three tabs). It now trims only the Video
  tab's controls (ids 3011-3032). Our boxes still take their clicks.

In a match (2026-12-13; re-work/tools-local/ig2.sh, shots gm-dx7 vs gm-d9): the Game Menu (the scroll icon
at 42,15 pauses the game and opens it) is pixel-identical to DX7, and so is the top bar. The HUD's icons match
exactly; the only HUD differences are 1-level ones where terrain shows through round button edges. The
crown's Custom Civilization view is pixel-identical (ig3.sh). The chat box (head icon, 1860,15) matches in its
opaque input field; its translucent panel differs only by the world behind it. Quitting the match (Game
Menu > Quit this Game > Yes) leads to the Post Game Statistics: all seven tabs (Summary, Military, Economy,
Society, Timeline with its graph, Epoch, Miscellaneous) are pixel-identical (re-work/tools-local/stats.sh,
shots st-dx7 vs st-d9). Quitting writes no save. The in-game Game Settings (Game Menu > Game Settings,
re-work/tools-local/gs.sh, left with Cancel): Audio and Interface are pixel-identical; Video differs only by
our own boxes (the left column and the antialiasing box that DX7 keeps hidden, settings-ui.md). The world
keeps animating behind "GAME PAUSED" (DX7 against itself differs by 154000 pixels), so it isn't compared.

Startup reset (2026-12-14): the first frames turn vsync off by resetting the device, while the cursor thread
copies the primary every 25 ms. That reset released the back buffer without the device lock. One run in 68
died in Proton with "double free or corruption" on that log line. Reset now holds the same lock as those
copies, ends an open scene first (a front-buffer read can leave one), and leaves the back-buffer pointer
empty when Reset or GetBackBuffer fails, so the cursor copy skips. Six startups in a row passed that reset
and kept drawing. The crash was rare, so that does not prove it cannot happen.

Loading screen (2026-12-14; the A/B save `AutoSave 2026.12.10 - 22h.35m.20s`; re-work/shots/2026-12-14/ls-d9
vs ls-dx7): two frames taken while the bar was on screen, 400 ms and 900 ms after the load click, are
pixel-identical to DX7, including the map, the progress bar and the cursor. The frame after that is already
the match under DX7 and still the loading screen under D3D9: the same save finishes loading sooner under DX7.
Within one D3D9 load the frames differ only in the bar (rows 994-1055).

In-game noise floor (2026-12-13): a second DX7 run of the A/B save against the first differs on about 210000
pixels per shot (190000 by more than 1 level, 150000 by more than 5): water, trees, units. Ours against DX7 has
the same counts above 1 level, plus about 180000 pixels off by exactly 1 that are stable under DX7. Those are
on the terrain, +1 and -1 in equal numbers in every area, so they come from sampling, not lighting. Native
16-bit textures (tried) don't change them. DX7 fills the same vertex layout (position, colour, uv) and the GPU
transforms both, so the likely cause is the two DXVK builds: D7VK embeds its own, and ours is Proton's
d3d9.dll. Not fixable from the renderer without changing the prefix.

Window slots (2026-12-13), audited against DX7 but kept different where our window handling is deliberate:
- Capture (scr 0, 0x1000d501): DX7 calls SetCooperativeLevel (0x413 exclusive, or 0x408 normal) and sets the
  screen's +0x3d to the fullscreen flag (0 on failure, returning 1). Ours sets the same byte (Screen.fullscreen)
  and leaves the cooperative level alone; the multi-screen rules (0xd for a second screen not on the desktop)
  can't arise with one screen.
- SetMode (scr 18, 0x1000dea5): DX7 changes the display mode only while +0x3d is 1, and then stores the index
  at +0x38 even if SetDisplayMode failed. With +0x3d 0 it returns 0 and keeps the old index. Ours always
  stores the index, because our windowed and borderless modes render at the chosen resolution and scale it.
- CreateAWindow (scr 2): our own window (borderless, windowed, scaled); not compared.

## Checked and matching
- Slot 13 Draw(polys): world matrix set to identity, CLIPPING TRUE, vertex conversion, scene_polys += n.
- Slots 17, 20 (the first vertex's UV is rescaled) and 21 (the UV rescale is written back, GE_NOTEX).
- Re-read against the REA decompiles (2026-12-10): Draw(GEBitmap) 0x10002ce1, Draw(GERhombus) 0x10003235, Draw(GELine) 0x10002f07 (both ends nudged by 0.001), Draw(GEPoint) 0x100030c1 and Draw3DLine 0x10003f14 (transforms, white material, SetShadingColorSource(0), colour 0xffff0000, v wrap, 2400-vertex cap) all match ours.
- Slot 43 blend factors, 45 cull, 49, 50, 51–56, 58, 60, 64, 65.
- Slot 61 SetTexture: TOP_MAP, address modes and filters.
- Set2DMode/Set3DMode (0x1000af11/0x1000b0df) use the per-screen flags +0x6c (3D loaded) and +0x6d (dirty). SetViewport sets the dirty flag.
- Text slots 15/16, including the font+0x24 path.
- Values the engine actually passes, from the logs:
  - alpha ref 0, 0.9, 0.5 and 0.03;
  - alpha test 1 with compare 6 (SetAlphaTestingCompareState is only ever called with 6);

- SetViewport (0x1000c6a1): DX7 takes dvMinZ/dvMaxZ from GEViewport +0x280/+0x284; ours hard-coded 0..1 (an earlier
  note here said the engine only passes 0..1, which was wrong). The world render (EE-AOC 0x5131a4) sets 1..1 for
  the sky and 0..0 for everything drawn after the terrain: selection rings (the loop over 0x8e9434), DrawGridLines
  (segments at 0x9290a0) and Draw3DLine (the area-effect rings at 0x929050, built by 0x50bba4: a 50-segment circle
  for a selected unit of class 0x2f0). With 0..1 those were depth-tested against the terrain and came out in
  fragments (reported: broken green and orange rings). Fixed.
- Surface DCs (GetDC/TextLock): under DX7 the game's ddraw.dll is D7VK (DXVK-based), whose GetDC comes from
  D3DKMTCreateDCFromMemory: A8R8G8B8/X8R8G8B8 surfaces get a 32-bit BI_RGB DIB. Ours were BI_BITFIELDS. dreXmod
  (0x10051c0a, called per icon) draws the hotkey-letter box into the 128x128/64x64 icon textures with GDI+
  (GdipCreateFromHDC, opaque brushes, antialiased text); Wine's gdiplus alpha-blends into a 32-bit BI_RGB DIB
  but falls back to plain GDI (alpha 0) otherwise. Each icon got a 51x51 alpha-0 box, discarded by the alpha
  test: holes in the build buttons and unit portraits. Our 32-bit DIBs are BI_RGB now; GDI+ leaves the box
  opaque (measured: 0 alpha-0 pixels added, was 2601 per 128x128 icon). Fixed.
- CopyWithFilter (surface slot 5, which we had called "Stretch"; DX7 0x1000f0a2 -> Copy32BitWithFilter 0x1000f555 /
  Copy16BitWithFilter 0x1000f0c4) is a CPU bilinear resample through the engine's GEUnpackRed/Green/Blue/Alpha and
  GEPackColor. Ours point-sampled. The engine builds texture mip levels with it (128->64->32...), so distant terrain
  sampled sharper, noisier mips than under DX7 (A/B on one save: ~1% of the frame, all distant terrain). Ported with
  DX7's sample positions and quirks (round to nearest even; a negative fraction is wrapped without moving the index).
  Verified on logged pixels (exact 2x2 averages, 1.5 -> 2, 50.5 -> 50). D9R_COPYFILTER=0 restores the old path.
- GERectangle to integer rect: DX7 uses FUN_10010512, an ftol (truncation toward zero); ours rounded. Now truncates.
- MAXANISOTROPY: DX7 SetTexture (0x1000bf2d) sets min filter 3 (anisotropic) for the engine's filter mode 2 but never
  sets MAXANISOTROPY (stage state 21; the only stage states DX7 sets are 1-6, 11-13 and 16-19), so it stays 1.
  Ours no longer raises it to 8.
- Clear / ClearZBuffer (0x1000a764 / 0x1000a8ce): the rectangle, floored, always goes to the device as one rect; an
  empty one clears nothing. Ours now does the same (logged once if it happens) instead of clearing everything.
- SetAntiAliasing (0x1000b50a): DX7 sets render state 2 to SORTINDEPENDENT for 1, NONE otherwise. The game only
  ever calls it with 0 (logged), so not mapping it is the same.
- DrawTerrainHighlight (0x1000665d): reached in the Scenario Editor (terrain and elevation brushes: 2x2 tiles,
  colour 80ffffff). Compared line by line: SetTexture(NULL), world identity, the y/z-swap view, the alt
  projection, the visibility checks, vertex order k, k+1, k+101 / k+1, k+102, k+101 and the colour packing all
  match; DX7 changes no render states there either (re-work/shots/editor-1).
- BeginScene (DX7 0x1000a6bb): sets the render target and calls the device's BeginScene, no clear. Ours no longer
  clears each frame (a leftover from the 2D-only build). Clear counts in a match (03h.18m.35s save): the
  engine calls ClearZBuffer twice a frame and Clear never; past the map edge it paints black itself, nothing
  stale shows after the camera moves (re-work/shots/noclear-1).
- Movies (REA decompiles of DX7Movie, 0x10002131–0x10002962, and of the intro, EE-AOC 0x5439b5):
  - The intro plays Movies\Sierra.bik, MadDocSoftware.bik and Empire Earth.bik (that one isn't installed) through
    CreateMovie with the rectangle 0,0-640,480 (GERect bottom 480, right 640), not looping. Each frame:
    RenderFrame, then ShowScene; Esc, Space or a mouse button stops it; then Clear of the rectangle and
    a mode change to 1024x768. dreXmod's SkipIntroMovie skips all of it.
  - DX7 RenderFrame stretches the frame over the whole back surface through CopyTo (a DirectDraw stretch Blt),
    aspect not kept, for every movie. The rectangle constructor (0x1000235c) sets byte 0x5d ("use my
    rectangle") and then calls Initialize (0x10002535), which clears it, so RenderFrame never takes the
    rectangle branch. Ours does the same. An earlier note here said the intro sat in the top-left 640x480
    under DX7. That was wrong: re-work/shots/intro-1 was taken with our renderer. The user had asked for the
    intro scaled with its aspect kept on that belief; once it was corrected they chose DX7's stretch (2026-12-13).
  - GetIsReady returns byte 0x5b (set after the first frame is copied), GetIsPlaying 0x58, GetJustStarted 0x5c;
    0x5a means finished (last frame, non-looping) and feeds ShouldStop. Ours matches.
  - Sound: Bink on the engine mixer's IDirectSound, as DX7. Checked with the test hook (D9R_TESTMOVIE, now
    using the intro's rectangle; D9R_TESTMOVIE_FULL=1 for the full-screen form): Sierra.bik and
    MadDocSoftware.bik play to the end, no exceptions.

## Intentional deviations
- The screen name (the game's Video Card list) gets the d3d9.dll implementation appended, e.g. "NVIDIA GeForce RTX 3070 (DXVK)". It is read from that module: "WineD3D" for a Wine builtin, else its version resource ProductName ("DXVK"), nothing for Microsoft's. Asked for by the user. DX7 shows the DirectDraw device description only.
- ZENABLE is only set when a z-buffer exists.
- Apart from the two DX7 early-outs above, the setters always mirror state to the device, with no cache early-outs.
- The text path unlocks TextLock only when it locked it itself.
- The D3D9 back buffer is always X8R8G8B8.
- Slot 1 ActivateRenderingSurface (0x100098e3) is ported faithfully: a windowed device, back buffer w×h, no z-buffer, one surface used as both front and back.

## A/B against the real DX7 (D9R_DX7=1)
- With `D9R_DX7=1` in the environment, D3D9Renderer.dll hands the engine the real DX7 renderer (rasterizer-stub/DX7HRTnLDisplay.dll, loaded unmodified) under its own plug-in name (d3d9r/dx7pass.c). The registry's choice stays on this plug-in, so the same save can be shot under both renderers.
- The ctl hook keeps working: DX7's ShowScene (rasterizer slot 66) runs it, "shot" reads DX7's render target (GetRenderTarget, then Lock), and DX7Surface::CopyTo (surface slot 4) reports the cursor's save-under for "move"/"click". Verified 2026-12-10 (re-work/shots/dx7-1): the 1920x1080 32-bit render target was saved, the cursor reached each target within 2 px, and tools/load-save.sh loaded the save by name.
- Pitfall, now fixed: the game saves the active rasterizer's name (GERasterizer +0x54) as "Rasterizer Name" (EXE 0x5328dd loads it into settings +0x4a0; 0x535943 writes it back). The first D9R_DX7 run left DX7's "Direct3D Hardware TnL" there, so later plain starts picked the logging stub, i.e. DX7. dx7pass.c now gives DX7's object this plug-in's name (UString::operator= on +0x54).
- First comparison (autosave 22h.35m.20s, 3 s after load): DX7 drew NeoEE's score panel above the minimap and D3D9 didn't. Fixed, see "Surface DCs per text lock" below. With the fix, the panel's mean colour over each bar matches DX7 within 1 level (friendly 60,65,55 in both, hostile 115,74,44 vs 116,75,44; re-work/shots/w-3 vs dx7-1).

- Menus (2026-12-11, tools/menu-tour.sh; re-work/shots/tour-d9/t vs tour-dx7/t2): main menu, Single Player Options and Game Tools differ in 118, 342 and 38 of 2073600 pixels at 2% fuzz: faint edge colours on text and the cursor, no visible difference. Video Settings differs only in the expected text: the Video Card name (DX7 "DirectDraw HAL", D3D9 the adapter plus wrapper) and the 3D Acceleration list, where D9R_DX7 shows our name twice.
- In game (tools/ingame-tour.sh on autosave 22h.35m.20s; re-work/shots/ig3-d9/t vs ig3-dx7/t): the view 3 s after loading differs in 0.57% of pixels, and the Alliances & Tributes dialog in 0.27%. Both are water animation, swaying trees, moving units and changed resource counts; the dialog's frame, translucency, text and colours match.
- Classic water after the water options (2026-12-11, everything off: antialiasing=0, water=0; re-work/shots/cab-d9 vs cab-dx7): 0.59%, 0.63%, 0.53% and 0.19% of pixels (loaded, a, m2, dip) at 2% fuzz. A second run of our own renderer against the first (cab-d9b vs cab-d9) differs by 0.41–0.50%, all in the animated water, the trees and the cloud shadows. With water off, the only Source-water code that runs is clearing two empty record lists, which makes no device calls.
- Single-player sub-screens (2026-12-11, tools/sp-tour.sh; re-work/shots/spt-d9/t vs spt-dx7/t): Play Campaign, Roman Campaign, random-map Game Setup and Learning Scenarios differ in 245, 199, 217 and 182 of 2073600 pixels at 2% fuzz, the same edge noise as the main menus.
- Unit panel and command bar up close (same shots, 88mm AA Gun selected): identical, including dreXmod's hotkey letter and group count on the unit icon; the bar differs only in resource counts that had ticked on.
- Scenario editor at 1024x768 (tools/editor-tour.sh; seed 0 tiny continental map; re-work/shots/ed-d9/t vs ed-dx7w2/t): the panel, Units list and minimap differ from DX7 no more than two runs of the same renderer differ from each other. The terrain differs in 1-2.5% of pixels in large soft patches; runs of the same renderer differ the same way, so these are the drifting cloud shadows (Graphics Options: Clouds), not a renderer difference.
- Granary placement in the scenario editor (2026-12-11; editor-tour.sh, Structures tab, Granary, cursor on the map; re-work/shots/ae-d9b vs ae-dx7): the green dashed farm-area grid, the red footprints and the ghost match DX7; 1.4% of pixels differ, as much as the shot before picking the Granary (cloud shadows). This grid is drawn as models: with D9R_SLOTCOUNT=1 the model slots rise by 9 calls per frame and DrawGridLines (23), Draw3DLine (22) and Draw(GEPoint) (18) are never called, so those three weren't exercised there (see below).
- Building area-effect outline, DrawGridLines (slot 23), first exercised 2026-12-11: load the A/B autosave, minimap (1850,970), then select the Capitol (1600,245), Hospital (1320,450) or Temple (1515,655) (re-work/shots/tc-d9 vs tc-dx7). The dashed outline is the same 1-pixel line in both, made of exactly two colours, (0,255,0) and (0,134,255); the dash phase differs because the texture v scrolls with time. Whole frames differ in 0.3-0.5% (units, trees). Barracks and Settlement draw no outline, as in the EXE (0x609500: a selected finished building with an area-effect slot, not the Airport).
- Priest Tower range circle, Draw3DLine (slot 22), first exercised 2026-12-11: a test scenario (Priest Tower, Alexander the Great and Achilles for player 1 on an empty tiny map, saved from the editor and played via Single Player > Play Scenario), tower selected (re-work/shots/ptab-d9 vs ptab-dx7): 108 of 2073600 pixels differ, all on Achilles' idle animation; the 51-point dashed circle is pixel-identical. Before selecting: 16 pixels.
- Hero morale rings (2026-12-11): the ring a morale hero shows is EE's morale indicator, an 8-segment model (textures/UnitAreaEffectCircle, drawn by EE-AOC 0x51461b through the model path) under each ordinary unit receiving morale, with as many segments lit as it has morale points; never under the hero, and independent of selection. Morale heroes: Achilles, Julius Caesar, Napoleon and others ('h2-*'); Alexander the Great, Charlemagne and Rommel are healing heroes with none. Test: Achilles placed beside the editor map's citizens, saved and played (re-work/shots/morab-d9 vs morab-dx7): the ring pixels are the same 102 pixels in both, colours within 6 levels; the frame differs in 0.04% at 2% fuzz (water). The test scenarios were deleted from Data/Scenarios afterwards.
- What calls the overlay slots (static analysis of EE-AOC.exe, 2026-12-11): Draw3DLine (22) only for a selected, finished Priest Tower (type 752 hard-coded at 0x50d708; 51-point circle of its range, 0x50bba4). Hero morale rings are a model (see above), not Draw3DLine. Nothing in the EXE calls Draw(GEPoint) (18). The scenario editor's selection doesn't go through the player's selection group (player+0x9b0), so neither outline shows there.
- Sea battle in Classic water (2026-12-12; Scenario Editor test battle, 3 Dreadnoughts a side, editor Test button, antialiasing=0, water=0; shots 6 s and 9 s after Test, ships selected, and an inland view): gun smoke, muzzle flashes, explosions, wreck debris, ship shadows, selection rings (the hull hides the back of the ring in both) and health bars look the same. Whole frames differ in 3.5-4.6% of pixels at 2% fuzz, because the battle runs differently each time (the camera is a few pixels off too), so this is a by-eye check.
- DX7 under D7VK keeps a stale minimap after the editor's Test button: the minimap keeps the editor's full-map picture, with no fog and no unit dots, in every shot; only the camera box moves. Ours shows the normal in-game minimap (explored tiles, unit dots), which matched DX7 in loaded saves. Not copied: it's a DX7/D7VK fault after the editor-to-game switch, not the game's intended output.
- Test pitfall: ctl's cursor steering used to send the whole remaining distance as one mouse delta. On long moves the cursor overshot into a screen edge and the camera scrolled by a different amount each run, so in-game shots didn't line up. It now steps half the error, at most 64 px per frame (ras.c).

## Surface DCs per text lock (NeoEE score panel)
- The panel is dreXmod's `pr_renderer` (the `<HUDPlayers>` block of dreXmod.config). Found with REA/Ghidra on dreXmod.dll, cross-checked by a second pass. Every 5 s, on its own worker thread, it draws the panel with GDI+ into a 1024x1024 A8R8G8B8 staging surface (GetDC 0x1006ecd7, painter 0x1006ed46). Then it calls ReleaseDC (0x1006ed05), BltFast to the bound texture (0x1006ed21), and **DeleteDC on the HDC** (0x1006ed27). Each frame, from a MinHook detour at EXE 0x66552a, it draws two pre-transformed quads (FVF 0x1c4 = XYZRHW|DIFFUSE|SPECULAR|TEX1, z 0.5, diffuse ffffffff) over 1580-1916 x 540-778 at 1920x1080. It sets no render state; alpha test GREATER 0 and SRCALPHA blending come from the renderer.
- DX7's TextLock calls IDirectDrawSurface7::GetDC each time, and ddraw hands out a new DC that ReleaseDC destroys, so dreXmod's extra DeleteDC hits a dead handle. d3d9r kept one DC per surface for the surface's lifetime. After dreXmod's first DeleteDC (already in pr_renderer init, 0x1006e4eb), every later GetDC returned a destroyed DC, GDI+ drew nothing, and the texture stayed alpha 0, so alpha test discarded both quads.
- Now TextLock creates a DC and TextUnlock deletes it (surface.c), as with DX7. Verified with D9R_SURFTRACE: before, all 1048576 texels had alpha 0 after each refresh; after, about 18500 don't. The same applies to dreXmod's other GetDC/DeleteDC users (hotkey letters 0x100523ca, hud_panel 0x10053d71 and others).

## Test mode: windowed (D9R_WINDOWED=1, the default in tools/run-game.sh)
- A screen-covering game window stops presenting when it loses focus, so ctl commands queued while the user worked in other windows were never read. With D9R_WINDOWED=1, the main window gets a caption, isn't topmost, and its client area is the mode size scaled to fit the work area (1675x942 for 1920x1080). The back buffer stays the mode size and Present scales it, so shots and click coordinates are unchanged. A window filter hides WM_ACTIVATEAPP/WM_ACTIVATE deactivation, WM_KILLFOCUS and minimizing from the game. The engine still sees a fullscreen screen.
- A client area the full mode size doesn't fit with its frame. The window manager clamped it to 1914x1048, and loading a save then put the camera about 130 px off. With the fitted window the camera matches fullscreen runs.
- Real mouse input on the window isn't scaled; this mode is for automated tests. `--fullscreen` restores the normal window.
- D9R_DX7 runs are windowed too (2026-12-11). Fullscreen DX7 needs focus for its exclusive mode, and when the window manager didn't give it focus, D7VK lost its surfaces ("Failed to lock surface") and the screen stayed blank. DX7 has its own windowed path, used when the engine asks for a window: `DX7Screen::Capture(window, fullscreen)` (0x1000d501) sets cooperative level 0x408 instead of 0x413 and clears +0x3d, `SetMode` (0x1000dea5) changes the display mode only when +0x3d is set, and `ActivateScreen` (0x10009b21) then creates a plain primary plus an offscreen back buffer of the window's size. dx7pass.c forces Capture to windowed, records SetMode's index itself, sets the GEWindow size to the current mode before ActivateScreen, and restyles DX7's window like D3D9's. Windowed DX7 shots match fullscreen DX7 shots (83 to 274 of 2073600 pixels on the four menu screens).

## COM reachability
- The EXE reaches DirectDraw through only one call: FlipToGDISurface, on the app-deactivate path at EXE 0x697682. In fullscreen it flips to GDI, otherwise it calls ShowWindow, then ShowCursor. It is implemented and returns DD_OK.
- dreXmod imports only GetActiveRasterizer, GetScreen and GetSecondarySurface from the engine. It reaches COM through these, all of which are implemented:
  - d3d7: EnumTextureFormats, SetTexture, and DrawPrimitive (triangle strip, FVF 0x1c4);
  - dd7: GetDisplayMode, CreateSurface;
  - dds7: GetSurfaceDesc, GetDC/ReleaseDC, BltFast.
- Implemented in 447d4e0 because they are cheap or plausible: the dd7, dds7 and d3d7 methods listed in that commit.
- Still logged defaults, with no caller seen:
  - dd7: CreateClipper, CreatePalette, DuplicateSurface, EnumSurfaces, SetDisplayMode, StartModeTest, EvaluateMode.
  - dds7: AddAttachedSurface, AddOverlayDirtyRect, BltBatch, DeleteAttachedSurface, EnumOverlayZOrders, Flip, GetOverlayPosition, SetClipper, SetOverlayPosition, SetPalette, UpdateOverlay, UpdateOverlayDisplay, UpdateOverlayZOrder, SetSurfaceDesc, Set/Get/FreePrivateData.
  - d3d7: GetDirect3D, SetRenderTarget, Begin/EndStateBlock, DrawPrimitiveStrided, DrawIndexedPrimitiveStrided, DrawPrimitiveVB, DrawIndexedPrimitiveVB, ComputeSphereVisibility, Apply/Capture/Delete/CreateStateBlock, Load.

## Perf notes
These are figures from log.txt "perf:" lines at 144 Hz vsync.

**Main menu**
- 7.0 ms/frame, of which 1.5–1.6 ms is spent outside Present.
- 3 vertex arrays and 568 accessor calls per frame.
- Text 0.34 ms.

**In match** (user-driven session, before the extra counters were added)
- 7.0 ms/frame; Present waited about 4 ms.
- Models 0.2–0.5 ms for 150–300 models.
- Text 0.3 ms.
- A 64×64 "cpublit" about once per frame, 0.12 ms, with occasional spikes of 2.4–2.9 ms. (The cpublit counter covers both CPU copies and read-backs; see below.)

**In match, 2026-12-10** (autosave 03h.18m.35s, driven by tools/load-save.sh; probe of one frame)
- 17.0 ms/frame with vsync, 2.4–2.6 ms outside Present.
- The per-frame 64×64 is not a read-back. It is a plain `Copy` (srf slot 4, surface.c cpu_blit) between two 64×64 memory surfaces, followed by that surface's upload (4096 px). Both average 0.00 ms; no spikes in a 5-minute match. Nothing to fix.
- The rest of a frame's 2D copies is the cursor: restore (32×32 blit to back), save-under (32×32 back→memory on the GPU), keyed draw.
- No GPU read-backs during the match. About 100 32×32 read-backs (surface.c view_of via Copy) happen on menus and loading screens: the menu cursor's save-under copied memory→memory.
- Copies to and from the *front* surface (kind 0) come from the game's cursor thread, EE-AOC.exe 0x51b66d (found with REA/Ghidra). Every 25 ms, if the cursor moved, it restores the old 32×32 patch (0x51ae5d, call at 0x51af43), saves the new one (0x51acf9, 0x51ae56) and draws the cursor keyed (0x51b131, 0x51b1d9), all directly on the DX7 primary. The thread object is built at 0x51b54e and takes messages 0x401 stop, 0x402 off, 0x404 on, 0x405 set surface (0x51b813). It is active on menus and during loads.
  - Since 2026-12-10 those copies are done on the back buffer (the swap chain is D3DSWAPEFFECT_COPY, so after Present it still holds what is on screen), and a keyed draw is presented, as a primary write shows at once. This happens only while no frame is open and the main loop hasn't presented for 50 ms (a load or a stall); otherwise the copy is dropped, because the main loop's frames draw their own cursor and an extra vsync'd Present would stall it. Verified while loading the 03h.18m.35s autosave (the device is re-created during the load and the cursor draw presented with S_OK); on menus all 654 copies were dropped as intended.
  - Before this, cpu_blit returned GE_FAIL for them, which left the cursor frozen during loads.
- Checked by screenshot: selection ring and health bar, buildings with child parts, water, minimap camera box following the camera.
- Building placement (re-work/shots/place-1, citizen selected with the idle-citizen button at 1740,1050, house from the build panel): on free ground the ghost is the house drawn translucent in its own colours with a green footprint; where placement is blocked it is tinted red with a red footprint. Matches the game's rules; no tint or alpha problem.
- Area-effect rings: DrawGridLines was reached in the user's own play sessions. Draw3DLine and Draw(GEPoint*) haven't been seen in my test runs: the area ring (0x50bba4) needs a selected unit of class 0x2f0. All three draw inside the world render's 0..0 depth window (see SetViewport above). DrawTerrainHighlight: see above.
- LODs: DX7 DrawModelHierarchy (0x1000432e, decompiled with REA) picks a level only for the root model: f = 800 / viewport width × pixel size / lod_scale, capped at 1; lod = round((1 − f) × count), clamped to the last. model.c does the same. The models in this save have one LOD each, so "0 at lod>0" is the DX7 result too.

**Read-backs:** the log reports which surface.c line pulls a GPU copy back to the CPU ("read-back of GPU copy ... via N"), and plain CPU copies per call site and source size ("cpu_blit (surface.c:N ...)").

**Vertex arrays:** the accessors are trivial inline functions, and va_new costs two callocs. At about 59 arrays per frame this is microseconds, so it was left alone.
