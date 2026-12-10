# In-match crash: analysis (2026-12-10)

## What the crash log shows

From `rasterizer-stub/crash_log.txt`, 673 s after launch:

- `c0000005` (access violation) executing address `FF624F3F`, on a background thread (not the
  render thread).
- The return address is `Low-Level Engine.dll+0x4cb36`, inside `SEConductor::EventHandler`, the
  engine's music thread (thread proc wrapper at `+0x545c8`).
- The faulting instruction is `Low-Level Engine.dll+0x4cb33`: `call [ecx+0x44]` on the object at
  `[esi+0x58]`.
  - In the same loop, `[esi+0x58]` is used for `call [ecx+0x54]`, which is
    `IDirectMusicPerformance::GetNotificationPMsg`. So the object is the **DirectMusic
    performance**, and `+0x44` is `FreePMsg`.
  - Its vtable pointer was `0x2aa9c5c8`, a heap address rather than one inside a DLL: the
    object's memory had been freed or overwritten.
- The loop is: wait for a notification → `GetNotificationPMsg` → if it's a segment notification
  (track start or end), query the segment state and run the game's callback → `FreePMsg`. The
  crash is on the last step.

The renderer stub is not involved: no renderer code is on the crashing stack. The "last renderer
method" in the log (`CopyTo`) is just the render thread's last call.

## Trace of Wine's DirectMusic (8 min in the menu, `WINEDEBUG=+dmime`)

- The performance reference count stays balanced (458 AddRef / 457 Release, never below 1). It
  isn't simply over-released.
- At each track change, two game threads use the performance at the same moment:
  - thread A: `performance_Stop` (marked *semi-stub* in Wine: "flags parameter 0 not
    implemented"), then `PlaySegment` for the next track (`PlaySegmentEx flags 0x4000 not
    implemented`)
  - thread B (`SEConductor::EventHandler`): `GetNotificationPMsg`, then releases the old segment
    state. Its reference count hits **0 and it is freed**, while messages that Stop just queued
    for that segment are still pending in Wine's message thread.
- No crash happened in those 8 minutes, so the race doesn't hit on every track change.

## Conclusion (high confidence, not yet proven)

A use-after-free or race in **Wine/Proton's DirectMusic (`dmime`)** at music track changes
corrupts the heap. That eventually trashes the performance object, and the music thread crashes
calling `FreePMsg`. It fits:

- both crashes coming 11–16 minutes in, after several track changes
- the intermittency
- the stubbed `Stop` and `PlaySegmentEx` paths in Wine's code

## Options

1. **Confirm:** play with music disabled (in-game options, or `Music Enabled`=0). If there's no
   crash in a long match, it's confirmed.
2. **Fix with music:** use Microsoft's native DirectMusic in the prefix
   (`protontricks 254760 directmusic`). This downloads Microsoft's DirectX redistributable and
   sets the `dm*` DLL overrides. It's the usual fix for DirectMusic games under Wine.
3. **Report upstream:** a Proton issue with this analysis and the trace.
