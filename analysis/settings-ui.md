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
- **Gamma**: `IDirect3DDevice9::SetGammaRamp`. **This has no visible effect yet.** Our device is always windowed,
  and DXVK, like Windows, ignores the gamma ramp for windowed swap chains. Measured at gamma 1.4: the desktop
  capture's mean is 0.2858 against the back buffer's 0.2857. The fix is a post pass before Present: copy the back
  buffer to a texture and draw it through a pixel shader with a 256-entry lookup texture. The shader bytecode has
  to be written by hand, since no shader compiler is available without a download. That pass also has to follow
  the MSAA rules (resolve first, `ms_read`).
- **Render scale**: not started. Plan: draw 3D into an offscreen render target of scale × back-buffer size (plus a
  depth buffer of the same size). Set2DMode resolves or stretches it into the back buffer before the 2D/UI draws,
  so the interface stays at native size. Mouse and picking need no change, because the engine's viewport and
  coordinates stay in back-buffer units and only the 3D target's viewport is scaled. It must slot into
  `ms_gpu`/`ms_read` the same way as MSAA. If both are on, MSAA applies to the scaled target.

### Video Settings controls (`d3d9r/uiopts.c`): unfinished, off unless `D9R_UIOPTS=1`

- What was tried: the antialiasing entry (3287) is cloned four times with the `UIControlsTable` copy constructor
  (`??0UIControlsTable@@QAE@ABV0@@Z`, 0x10066153). Each clone gets an id (39001..39004) and a rectangle in the
  free middle column of the Model/Effect Detail box. The clones are appended to `sUIControlsArray` in a buffer of
  our own. Each one is meant to be a "cycle" checkbox: a click moves to the next value, and the box is ticked
  when the option isn't off.
- Labels: the clones get fake string ids equal to their control ids. Low-Level Engine.dll's `LoadStringA` import
  is redirected in memory (an IAT patch, no file change) to answer those ids with "Name: value".
  `UICheckBox::SetText` can't be used on these boxes: it crashed, because the label pointer at checkbox+0x104 was
  not a valid object.
- Result: `UIForm::GetControlById` does find the clones once the form is built, so forms do build controls from
  the vector. But the clones aren't drawn, and they read back as ticked on the first frame. The poll took that as
  a click and cycled every option, which is why the code is behind the switch.
- What to look at next:
  - `UIForm::AddControl` (0x10070da3) stores a control at form+0xf8[control+0x7c] and in a group list
    form+0xf4[group]. The clones keep the original's index (+0x7c) and group. The index slot is already taken by
    3287, so the clone is probably only in a list that isn't drawn. Give each clone a free index from
    `UIForm::GetAvailableIndex`, and find where the entry's index field is (the vtable +0x60 call in
    `CreateControl`, entry +0xf4).
  - Also clear the cloned checked state, and ignore the first frames after the form opens.
- `UIControlsTable::CreateControl` (0x1006885c) dispatches on the control type at entry +0x110:
  - 2: checkbox;
  - 3/4: combo box;
  - 0x11/0x12: slider;
  - 0xe/0x13: scroll bar.

  A combo box (`UIComboBox::AppendLine`, `GetCurrentSelection`) would be the better control for anisotropy,
  frame cap and gamma once cloning works.
