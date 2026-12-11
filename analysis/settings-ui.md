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
