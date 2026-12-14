# gta-music-track

musictrack.asi plays GTA's music from a process of its own, `GTAMusic.exe`, so OBS can record it as a separate track with
per-application capture. It needs no setup: no virtual sink, cable, loopback or INI. The player hears no difference.

Status: GTA III 1.0 is done and tested under Wine/PipeWire, waiting for the owner's hand test. VC is paused, unfinished
(commit 72b5597). SA is not started.

## Layout

| Path | What it is |
|---|---|
| `src/musictrack.cpp` | Miles hooks, settings file, starting the helper, test switches. Built with the two below to `build/musictrack.asi` |
| `src/fakeds.cpp` | A fake DirectSound device: the music driver's output, handed to the helper through `src/ring.h` |
| `src/menu.cpp` | The two rows on the game's Audio Setup page (III 1.0 only) |
| `src/ring.h` | The shared memory between the ASI and the helper |
| `helper/gtamusic.cpp` | `build/GTAMusic.exe`: plays the music on the default output |
| `tools/build.sh` | 32-bit MSVC-ABI build with clang-cl against `/opt/msvc`, as in gta-coop-core |
| `tools/run.sh iii [-t s] [VAR=val…]` | Runs the 1.0 exe under Wine on Xvfb :96, with sound, in `sandbox/iii/` (own prefix and Documents, copied data; the Steam install is never written). Options in the script's header |
| `iii/game.env`, `iii/local.env` | The game's run settings; untracked `STEAM=`, `EXE=` paths |

Nothing in the repo is Rockstar code. re3 was read for understanding only.

## Design (III)

Why a process: OBS's per-application capture is per process. On Windows it is WASAPI process loopback with the target's
process tree included; on Linux the PipeWire application capture plugin matches a stream's `application.name` /
`application.process.binary`. A stream inside the game process cannot be told apart, so the music has to come from another
process.

1. The game plays everything through Miles 6 (`mss32.dll`), all music as streams. The plugin swaps the exe's import slots for
   `AIL_open_digital_driver`, `AIL_open_stream`, `AIL_close_digital_driver`, `AIL_digital_handle_release/reacquire`.
2. Before the game's driver opens, it sets Miles preference 38 (DIG_DS_CREATION_HANDLER) to `DsCreate`. That calls the real
   `DirectSoundCreate`, except for the sentinel device `MusicDevice()`, which gets the fake device.
3. After the game's driver opens, a second driver opens on the sentinel with the same format: the music driver.
4. Music streams (`IsMusic`, by file name) open on the music driver, but only when the option is on and the helper's
   heartbeat is fresh. Volume, pan, pause, seeking act on the stream handle, so they behave as before.
5. The fake buffer's play cursor runs on QPC. A pump thread every 4 ms copies what the cursor passed into the ring
   (`Local\GTAMusicTrack_<game pid>`), with the buffer's volume and pan applied.
6. `GTAMusic.exe <pid>` is started suspended in a kill-on-close job, then relaunches itself as `<pid> play` so the player
   is not in the game's process tree (else Windows OBS capturing the game would hear the music too). It plays the ring
   through waveOut (4 × 15 ms buffers, catches up past 120 ms), keeps a minimized window "GTA Music" for OBS's window list,
   and exits when the game process ends.
7. Under Wine/Proton the relaunch goes through `/usr/bin/env PULSE_PROP=… PULSE_PROP_OVERRIDE=… <wine> GTAMusic.exe <pid>
   play`, `<wine>` being the `wine` beside `wineserver` (from `Z:\proc\self\maps`, which through Wine is the server's).
   Reason: libpulse names every Wine stream's `application.process.binary` `wine-preloader`, and the OBS PipeWire plugin
   lists apps by that by default, so the game and the helper were one entry. A Windows-side `SetEnvironmentVariable` never
   reaches a Wine process's Unix environment; a Unix program's command line does. Result: binary and name `GTAMusic`.
   The game's own stream stays `wine-preloader` (its environment is fixed before the ASI loads).

Which files are music: the station WAVs, `mp3\*`, `MISCOM.WAV`, `END.MP3`; a cutscene's `AUDIO\*.MP3` (also has its
dialogue) only with the cutscene option.

If anything is missing (import, helper, driver open), the music stays on the game's output and `musictrack.log` beside the
exe says why.

**Gotcha: Miles' DIG_USE_WAVEOUT (15) is one global and read while audio plays.** A waveOut music driver beside a DS game
driver crashed mss32. Both drivers must be DirectSound, hence the creation handler instead of a waveOut driver.

## Menu and settings (III 1.0, exe entry 0x1c1e70)

- Rows "MUSIC ON OWN TRACK" and "CUTSCENES ON MUSIC TRACK" are inserted at rows 6-7 of page 5 (Audio Setup) in the page
  table 0x611930, as CHANGEMENU rows to pages 22/23 (unused PS2 pages; the coop mods use 19-21 and 28-33).
- The call sites of the menu's Process (0x48C8A4, 0x48E721) are hooked; when the screen became 22/23 the option toggles,
  the screen goes back to 5 on the same row, and the settings save. Labels come from a `CText::Get` hook (0x52C5A0) that
  chains with another hook already there.
- Settings: `<Documents>\GTA3 User Files\musictrack.set`, `separate=1`, `cutscenes=0` by default. A change applies to the
  next music stream that opens (next station, track or cutscene).

## Test switches (III 1.0 only)

- `MUSICTRACK_TEST_TRACK=<station 0-8> MUSICTRACK_TEST_DELAY=<s>`: plays a station after the delay, from the game's thread
  inside its `PeekMessageA`.
- `MUSICTRACK_TEST_MENU=1`: opens Audio Setup on the first new row; `=2` also picks the rows every 5 s (4 picks).
- `MUSICTRACK_DEBUG=1`: levels sent to the helper in `musictrack.log`, and `scripts\GTAMusic.log` from the helper.
- run.sh environment (not arguments): `MUSICTRACK_SET='separate=0\n'` writes the test Documents' settings file.
- Wait for the previous run: `until ! pgrep -f "Xvfb :96"`. Screenshots: `import -window root -display :96 x.png`.
- Measuring: `pw-record --target <stream>` read silence here; move the helper's sink-input to a second null sink
  (`pactl move-sink-input`) and `parec -d <sink>.monitor` each.

## Verified (2026-12-14, Wine + PipeWire, game on a null sink)

| Check | Result |
|---|---|
| Streams | game `wine-preloader`/`gta3asi.exe`; helper `application.process.binary` and `application.name` `GTAMusic` |
| Station 2, option on | helper RMS 5286, game 0 |
| Control, option off | game 4358, helper 0 (same level) |
| Menu | rows render, labels toggle, settings file written; a real click + Return toggles too |
| Exit | helper (and Wine's `start.exe /exec` beside it) gone when the game ends |
| OBS (this machine) | user plugin `linux-pipewire-audio` ("Application Audio Capture (PipeWire)") lists by executable first (Match Priority), so it shows `GTAMusic` |

## VC / SA

- **VC:** paused WIP in 72b5597 (stations open as `AUDIO\<station>.mp3`). Needs this redesign ported: same Miles calls,
  VC menu/text addresses, its own station list.
- **SA:** no Miles; its own DirectSound layer (`CAEAudioHardware`). The fake device approach could serve its streaming
  channel. Separate hook set.
