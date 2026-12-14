# gta-music-track

musictrack.asi puts GTA's music on an audio output of its own, so OBS can record it as a separate track. The player hears no difference.

Status: GTA III 1.0 works and is tested under Wine/PipeWire. VC and SA are not done yet (see the end of this file).

## Layout

| Path | What it is |
|---|---|
| `src/musictrack.cpp` | The whole plugin, built to `build/musictrack.asi` |
| `musictrack.ini` | Goes beside the ASI: output device name, and which music goes to it |
| `tools/build.sh` | 32-bit MSVC-ABI DLL built with clang-cl against `/opt/msvc`, as in gta-coop-core |
| `tools/run.sh iii [-t s] [VAR=val…]` | Runs the 1.0 exe under Wine on Xvfb :96, with sound, in `sandbox/iii/` (own prefix, copied data; the Steam install is never written). The options are listed in the script's header. |
| `iii/game.env` | The game's run settings |
| `iii/local.env` | Untracked: `STEAM=`, `EXE=` paths |

Nothing in the repo is Rockstar code. re3 was read for understanding only.

## Design (III; VC uses the same Miles calls)

The game plays everything through Miles 6 (`mss32.dll`): one digital driver, and its samples and streams on it. All music is a stream.

The plugin swaps the exe's import slots for five Miles functions, found by name, so any exe version that imports them works. Each hook chains to whatever the slot held before.

| Hooked function | What the hook does |
|---|---|
| `_AIL_open_digital_driver@16` | After the game's driver opens, opens a second driver for music with the same format |
| `_AIL_open_stream@12` | Opens a stream on the music driver when its file is music (`IsMusic`, by file name) |
| `_AIL_close_digital_driver@4` | Closes the music driver along with the game's |
| `_AIL_digital_handle_release@4` | Releases the music driver along with the game's (focus loss) |
| `_AIL_digital_handle_reacquire@4` | Reacquires the music driver along with the game's |

- **Why the game sounds the same:** volume, pan, pause, retune and seeking all act on the stream handle, so they behave exactly as before.
- **Which files count as music:**
  - the station WAVs (HEAD, CLASS, KJAH, RISE, LIPS, GAME, MSX, FLASH, CHAT);
  - `mp3\*` (the MP3 player);
  - `MISCOM.WAV` and `END.MP3` (jingles and credits);
  - optionally a cutscene's `AUDIO\*.MP3`, which also carries its dialogue.
- **If anything is missing** (the import, the device, or the driver open), the music stays on the game's output, and `musictrack.log` beside the exe says why.

**Gotcha: Miles' DIG_USE_WAVEOUT preference (15) is one global, and it is read while audio plays, not only at open.**

- What happened: opening the music driver on waveOut by flipping it around the open crashed mss32 (0x211117E7, null DirectSound object) as soon as a stream played.
- Rule: the music driver has to be the same kind as the game's.
  - On DirectSound, `AIL_waveOutOpen` takes a `GUID*` of the device, null meaning the default.
  - The plugin finds that GUID by matching the INI name, as a substring, against the `DirectSoundEnumerateA` descriptions.

## Test switch (III 1.0 only, exe entry 0x1c1e70)

Command:

```
MUSICTRACK_TEST_TRACK=<station 0-8> MUSICTRACK_TEST_DELAY=<s>
```

How it runs:

1. A thread keeps `ForegroundApp` at 1 and skips the film states.
2. After the delay, it asks the main thread to play the station.
3. The main thread does that inside its `PeekMessageA` (import slot 0x61d540), with `cDMAudio::PlayFrontEndTrack` 0x57cc80 on DMAudio 0x95cdbe.

Rules for running it:

- Wait for the previous run to end: `until ! pgrep -f "Xvfb :96"`.
- Pass `MUSICTRACK_INI=` in the environment, not as a run.sh argument.

## Verified (2026-12-14, Wine + PipeWire)

The test sinks:

- null sinks `GTA_Test_Speakers` and `GTA_Test_Game`;
- `pw-loopback` making the sink `GTA_Music`, looped to `GTA_Test_Speakers`.

The game ran with `PULSE_SINK=GTA_Test_Game`.

| Check | Result |
|---|---|
| Streams | Two (game driver and music driver); the music one is on `GTA_Music` |
| Station 5 RMS | `GTA_Music.monitor` 4750, `GTA_Test_Speakers.monitor` 4737, `GTA_Test_Game.monitor` 0 |
| Control, `Radio=0`, station on the game driver | `GTA_Test_Game` 3804, `GTA_Music` 0 |
| Monitor source | `GTA_Music.monitor` exists and is RUNNING, so OBS can capture it |

The test sinks were removed afterwards with:

```
kill <pw-loopback pid>; pactl unload-module <null-sink module ids>
```

## User setup (Linux/Proton)

1. Create a `GTA_Music` sink that plays on to the speakers (until logout; put it in a PipeWire conf to keep it):

   ```bash
   pw-loopback -n GTA_Music --capture-props='media.class=Audio/Sink node.name=GTA_Music node.description=GTA_Music' &
   ```

   With no `--playback-props`, it plays to the default output.
2. Start the game, then in OBS add an "Audio Output Capture" of `GTA_Music` on a track of its own.

On Windows, use a virtual cable (e.g. VB-Cable) and `Device=CABLE Input`. Listening to it needs "Listen to this device" or a loopback to the speakers.

**OBS caveat:** the monitor of the default output also holds the looped-back music. For a game-without-music track, capture the game application, or give the game a sink of its own.

## Hand-test

- Radio volume slider, pause menu, alt-tab (release/reacquire), retune while driving, and the MP3 player.
- Mission passed jingle, credits, and a cutscene with `Cutscenes=0` and `=1`.
- An INI device name that matches nothing: the music stays on the game's output.

## VC / SA (next)

- **VC:** Miles as well, with the same imports and the same stream-per-music design. It needs its own station list in `IsMusic` (WAV/ADF stations, mp3 folder) and a test switch with VC addresses.
- **SA:** no Miles. Its own DirectSound layer (`CAEAudioHardware`) mixes radio through `CAEStreamingChannel` on the game's DirectSound device. The likely approach: give the streaming channel a second `IDirectSound8` created on the named device. That is a separate hook set.
