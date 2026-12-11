# Audio: the SDL Sound Mixer

`sound/` builds `SDL Sound Mixer.dll`, a sound plug-in that replaces `Miles Sound System Mixer.dll`. It
implements the same flat `SPIM*` interface, decodes the game's samples itself (dr_wav, dr_mp3 in
`sound/external/`) and mixes them in float at 48 kHz, played through SDL3 (or SDL2) from the game's
`d3d9-renderer` folder. Without SDL, or with `D9R_AUDIO=miles`, it reports itself invalid and Miles is used.

## How the engine uses a sound plug-in (Low-Level Engine.dll)

- `PIMModule::GetModule` loads every `*.dll` in the game folder, in directory order, and keeps those whose
  `PIMGetType` matches (`'snd '` = 0x20736e64 for mixers) and whose `PIMIsValid` returns true. Each mixer
  becomes an `SEMixer` that binds the 33 `SPIM*` exports by name.
- The game takes mixer 0 (`SEMixer::GetMixer(0)` in EE-AOC.exe, sound setup at 0x543557). Directory order
  isn't defined, so the mixer points the EXE's import of `GetMixer` at a function that lists it first.
- Nothing in the game or engine uses `GetDirectSoundInterface` for sound effects, but two things want the
  object: the engine's DirectMusic player (`SEConductor::InitializeConductor`) and Bink movies. The mixer
  creates a DirectSound object on first request for those.

## The Miles mixer it replaces

- `AIL_open_digital_driver(22050, 16, 2)`: everything was mixed and played at 22,050 Hz, so the assets
  (PCM WAV at 11–44 kHz, MP3 music at 44.1/48 kHz) lost everything above 11 kHz. A recording of the menu
  music under Miles has no energy above 11.5 kHz; under the SDL mixer the full band is there.
- Channels: the DirectSound caps' free hardware buffers, or 16 when that is 0 or over 64 (16 under Wine).
  The SDL mixer gives 32 (`D9R_AUDIO_VOICES`, up to 64).
- `SESample` (a `UString` and then): +0x10 shared wave data (reference-counted; freed through vtable slot 0
  by `UReferenceCounter::Dereference`), +0x18 pan −1..1, +0x1c pitch, +0x20 volume 0..1, +0x24 channel
  (−1 none), +0x28 data bytes, +0x2c bytes / granularity, +0x30 granularity, +0x34 rate, +0x38 looping.
- Status codes: channel 5 playing, 6 idle, 10 bad channel; errors 2, 3 (no sample), 13 (sample on another
  channel). `AIL_start_sample` restarts from the beginning; offsets are bytes of the original data.

## Volume and pan (measured)

A test program (not in the repository) played a full-scale tone through the game's own `Mss32.dll` at
several settings and recorded the result: volume is linear (v/128), the master volume multiplies, and pan is
a balance law (both sides full at the centre, the far side fading to silence at a hard pan). The SDL mixer
uses the same laws on the game's float values. The intro movie and the menu music come out at the same level
as under Miles.

## Bink movie sound

`binkw32.dll` takes a sound output through `BinkSetSoundSystem(sysopen, param)`: `sysopen(param)` returns an
open function, called as `open(bs, rate, bits, channels, flags, bink)` (all stdcall). The open function fills
`bs` with 8 callbacks, Ready, Lock, Unlock, Volume (0..65536, 32768 normal), Pan (32768 centre), Pause,
SetOnOff, Close, then the buffer-size hint `[8]`, sound dropped out `[9]`, on/off `[10]`, latency `[11]`,
rate `[13]`, bits `[14]`, channels `[15]`; the output's own data starts at 0x48 (layout from Bink's waveOut
output). The mixer's `SndBinkSoundSystem` export returns such a `sysopen`. The renderer's movie player
(`d3d9r/movie.c`) uses it when the SDL mixer is active, so movie sound is resampled and mixed with the game's
sounds; otherwise Bink plays through DirectSound as before.

## Switches

`D9R_AUDIO=miles` (keep Miles), `sdl3` / `sdl2` (one backend), `D9R_AUDIO_VOICES`, `D9R_AUDIO_RATE`,
`D9R_AUDIO_DUMP=1` (writes the first 2 minutes of the mix to `d3d9-renderer/sound-dump.f32`).
Log: `d3d9-renderer/sound-log.txt`.
