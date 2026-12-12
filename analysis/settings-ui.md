# Renderer options in the Video Settings screen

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

Cancel can't be told from OK here, so the box applies when clicked.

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
- **Render scale: not implemented.** Why it is more than a scaled render target:
  - The engine draws its 2D and interface parts as pre-transformed (XYZRHW) vertices in back-buffer pixels. The
    viewport doesn't apply to those, so every 2D draw path would have to rescale its positions.
  - It also writes the back buffer with the CPU (locks, GDI DCs, copies).
  - Splitting it as "3D at scale, 2D native" needs a resolve point between the world and the interface. Set2DMode
    is the candidate, but the world and HUD interleave (terrain highlight, overlays and the 0..0 depth window
    after the world pass).
  - The MSAA dual-target model (`ms_gpu`/`ms_read`) is the right frame for it: the scaled target would play
    `ms_rt`'s part, resolved with a LINEAR StretchRect. But first the 3D viewport/projection scaling and the
    pre-transformed 2D rescale have to be found and handled.
  - Picking is unaffected as long as the engine's own coordinates stay in back-buffer units.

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
antialiasing box, Cancel doesn't undo it, and Reset Defaults doesn't touch it. `D9R_UIOPTS=0` leaves the boxes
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
  where the middle column starts. Their visible text is short, so nothing looks different.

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
