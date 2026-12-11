# Input: the SDL stand-in for DirectInput

`d3d9r/sdlin.c` patches Low-Level Engine.dll's import of `dinput.dll!DirectInputCreateA` and hands the
engine a stand-in `IDirectInputA` whose keyboard and mouse devices are fed by SDL3 or SDL2
(`sdlin3.c`, `sdlin2.c`). Any other device goes to the real DirectInput. If SDL can't be loaded or can't take
the window, the stand-in devices switch to real DirectInput devices and replay the format, buffer size and
cooperative level.

## What the engine expects (Low-Level Engine.dll)

- `ISInitialize`: `DirectInputCreateA(0x700)`; keyboard with `c_dfDIKeyboard`, cooperative level 6,
  `DIPROP_BUFFERSIZE` 256; mouse with cooperative level 5 (exclusive, foreground).
- `ISMouse::Refresh` reads the buffer with `GetDeviceData`: offset 8 is the wheel, 0x0c–0x0f the buttons,
  `DI_BUFFEROVERFLOW` makes it rebuild button state from `GetDeviceState`. It calls `GetDeviceState` for X/Y
  **only when the buffer returned at least one event**, so movement must also appear in the buffer.
- Suspend calls `Unacquire`; resume sets the cooperative level again and calls `Acquire`.

## The game's cursor (EE-AOC.exe)

- The cursor object is the global at 0x931924: floats x at +4, y at +8, kept inside
  [+0x18, +0x1c) x [+0x20, +0x14) by 0x51b31c.
- 0x51b3cc moves it by `count / (smallest |count| ever seen) * (speed + 0.0625) * 4` pixels per mouse
  count, several pixels per count. Steering the cursor towards the system pointer with counts therefore
  overshoots and looks blocky on slow moves.
- The stand-in instead writes the system pointer's position (scaled from the window's client area to the back
  buffer) into the cursor object whenever the pointer moves, and reports no movement. Synthetic moves from
  `D9R_CTL` still go through counts.

## Pitfalls found

- SDL's relative (raw) mouse mode under Wine delivered late one-count bursts and then stopped: slow, then
  frozen mouse in fullscreen. Not used; in fullscreen the pointer is clipped to the window instead.
- Loading or initialising SDL2 during `ISInitialize` leaves window messages that the game's window procedure
  handles while `gISMouse` is still NULL (access violation at 0x67819f). The DLL is found at
  `DirectInputCreateA` time but loaded, initialised and attached to the window only once the game loop reads
  the mouse.
- SDL must not run its own message loop (`SDL_HINT_WINDOWS_ENABLE_MESSAGELOOP=0`); it sees what the game
  dispatches to the window.
