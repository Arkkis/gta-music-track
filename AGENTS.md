# gta-music-track

musictrack.asi plays GTA's music from a process of its own, `GTAMusic.exe`, so OBS can record it as a separate track with
per-application capture. It needs no setup: no virtual sink, cable, loopback or INI. The player hears no difference.

Status: GTA III 1.0 done, hand-tested by the owner. Vice City 1.0 done and tested under Wine/PipeWire, waiting for the
owner's hand test. San Andreas 1.0 US done and sanity-checked under Wine, waiting for the owner's hand test. One asi for both: `games[]` in musictrack.cpp tells the 1.0 exes apart by entry point.

## Layout

| Path | What it is |
|---|---|
| `src/musictrack.cpp` | Miles hooks, settings file, starting the helper, test switches. Built with the two below to `build/musictrack.asi` |
| `src/fakeds.cpp` | A fake DirectSound device: the music driver's output, handed to the helper through `src/ring.h` |
| `src/menu.cpp` | The two rows on the game's Audio Setup page (III 1.0 only) |
| `src/sa.cpp` | San Andreas: wraps the music streaming buffer, its pump thread and its two menu rows |
| `src/radio.cpp` | Internet radio: reads `musictrack-radio.txt`, the III, VC and SA station hooks, tells the helper what to play (ring.h `net`); `radio_sel.inc` the station selector |
| `src/ring.h` | The shared memory between the ASI and the helper |
| `helper/gtamusic.cpp` | `build/GTAMusic.exe`: plays the music on the default output |
| `helper/netradio.cpp`, `helper/minimp3.h` | The helper's internet radio: WinHTTP reader + minimp3 (CC0, lieff/minimp3 eeac2cf) decoder thread, waveOut player thread |
| `musictrack-radio.txt` | The shipped station list (`Name \| URL`), copied into `build*/` and the zip's `scripts/` |
| `tools/build.sh [release]` | 32-bit MSVC-ABI build with clang-cl against `/opt/msvc`, as in gta-coop-core. `release`: into `build-release/` with `/DMUSICTRACK_RELEASE` (the `TestEnv` macro reads no `MUSICTRACK_TEST_*` switch); both log `VERSION` in the "loaded in" line |
| `tools/package.sh` | `dist/GTA-MusicTrack-<VERSION>.zip` (scripts/ both exes and musictrack-radio.txt, README.txt, CHANGELOG.txt); refuses while CHANGELOG.md has Unreleased entries or no `## <VERSION>`, `PACKAGE_DRAFT=1` for a -draft zip |
| `.github/workflows/build.yml` | CI as the co-op plugins': clang/lld/llvm-rc 19 + xwin 0.10.0; a push to the default branch releases v<VERSION> (or a -dev prerelease) |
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
7. The helper carries a VERSIONINFO (`helper/gtamusic.rc`, ProductName `GTAMusic`): Wine/Proton's mmdevapi names a stream's
   `application.name` after the exe's ProductName (else the file name), and under Proton/pressure-vessel that name won over
   PULSE_PROP, so the helper showed as `GTAMusic.exe` there. llvm-rc takes an absolute `/data/...` path for a flag: pass it relative.
   Under Wine/Proton the relaunch goes through `/usr/bin/env PULSE_PROP=… PULSE_PROP_OVERRIDE=… <wine> GTAMusic.exe <pid>
   play`, `<wine>` being the `wine` beside `wineserver` (from `Z:\proc\self\maps`, which through Wine is the server's).
   Reason: libpulse names every Wine stream's `application.process.binary` `wine-preloader`, and the OBS PipeWire plugin
   lists apps by that by default, so the game and the helper were one entry. A Windows-side `SetEnvironmentVariable` never
   reaches a Wine process's Unix environment; a Unix program's command line does. Result: binary and name `GTAMusic`.
   The game's own stream stays `wine-preloader` (its environment is fixed before the ASI loads).
   Under Proton (Faugus = umu-run + Proton-CachyOS, prefix ~/Faugus/default, user `steamuser`) the stream comes out as
   name `GTAMusic.exe`, binary unset, and it plays (helper RMS 1509, game 0, 2026-12-14); OBS lists it as `GTAMusic.exe`.

Which files are music: the station WAVs, `mp3\*`, `MISCOM.WAV`, `END.MP3`; a cutscene's `AUDIO\*.MP3` (also has its
dialogue) only with the cutscene option.

If anything is missing (import, helper, driver open), the music stays on the game's output and `musictrack.log` beside the
exe says why.

**Gotcha: Miles' DIG_USE_WAVEOUT (15) is one global and read while audio plays.** A waveOut music driver beside a DS game
driver crashed mss32. Both drivers must be DirectSound, hence the creation handler instead of a waveOut driver.

## Menu and settings (III 1.0, exe entry 0x1c1e70)

- Rows "MUSIC ON OWN TRACK" and "CUTSCENES ON MUSIC TRACK" (and "INTERNET RADIO", page 25, see above) are inserted at rows 6-7 of page 5 (Audio Setup) in the page
  table 0x611930, as CHANGEMENU rows to pages 22/23 (unused PS2 pages; the coop mods use 19-21 and 28-33).
- The call sites of the menu's Process (0x48C8A4, 0x48E721) are hooked; when the screen became 22/23 the option toggles,
  the screen goes back to 5 on the same row, and the settings save. Labels come from a `CText::Get` hook (0x52C5A0) that
  chains with another hook already there.
- Settings: `<Documents>\GTA3 User Files\musictrack.set`, `separate=1`, `cutscenes=0`, `radio=1` by default. A change applies to the
  next music stream that opens (next station, track or cutscene).

## Menu and settings (Vice City 1.0, exe entry 0x267bf0)

- Same two rows, inserted at rows 7-8 of page 3 (FEH_AUD) in the page table 0x6D8B70 (packed rows, 0xE2 per page), as
  "change page" rows (action 4) whose target is page 3 itself. A hook of `CMenuManager::SwitchToNewScreen` (0x4983EF,
  chained like the coop mod's) sees a switch to 3 from row 7/8 on page 3, toggles, saves and stays. `CText::Get` 0x584F30.
- The radio station picker is drawn at a fixed place under the Radio Station row, so the rows get explicit places
  (x 40, y 340/361/382, the third `MT_NET`) and Restore Defaults / Back move down (405/426). With 0,0 places they were drawn
  over the picker. Rows 9-11 must be empty (checked) for the three to fit.
- Settings: `<Documents>\GTA Vice City User Files\musictrack.set`.
- Music (`IsMusic`, names compared without extension: VC's file callback turns `.ADF` into `.mp3` in the name):
  stations WILD FLASH KCHAT FEVER VROCK VCPR ESPANT EMOTION WAVE, MISCOM, FINALE, the music interiors MALIBU STRIP MALLAMB
  HOTEL, MP3 player files (outside AUDIO). Not music: street ambiences, POLICE, TAXI, bridge BCLOSED/BOPEN, mission WAVs.
  Other `AUDIO\*.MP3` are cutscenes. At start VC probes every stream as `Z:AUDIO\<name>` (its "CD"), so `:` counts as a
  folder separator.

## Internet radio (III 1.0 done; VC 1.0 done; hang + ducking fix waiting for the owner's hand test; SA 1.0 US written, waiting for the owner's hand test)

- `scripts\musictrack-radio.txt`: `Name | URL` per line, `#` comments, UTF-8 (BOM skipped). Loaded in DllMain (`RadioLoad`);
  names shown upper case, accented letters folded to ASCII (III's font).
- The ASI never touches the network: each frame `RadioOutput(sel, volume)` writes ring.h `net` (url+`seq` on change, `play`,
  `volume` 0..1000, `beat` = GetTickCount). The helper mutes when `beat` is over 1 s old; it reports `state` (NETSTATE_*),
  which the ASI logs as `radio: helper: …` in musictrack.log. The helper logs net events to `GTAMusic.log` always.
- Helper: reader keeps ≤15 s decoded ahead while playing (as far as the station bursts), only 2 s while not (pause, on foot),
  hangs up after 15 s unused, retries 2→15 s backoff, 60 s on not-MP3 (content type aac/mp4/ogg/mpegurl/… or 128 KB without
  an MP3 frame). Player: own waveOut at the stream's rate, 5×60 ms buffers, 2 s prebuffer (and again after running dry),
  never skips; drift: under 1 s / over 10 s queued it repeats / leaves out one sample frame in 1000. 80 ms gain ramps, closes
  1 s after stop. UA `GTAMusic/1.0` (Bauer accepts it).
- minimp3 gotcha: only decode with ≥4 KB (`DECODE_MARGIN`) left in the input. A frame at the end of the buffer can't be
  checked against the next header, so minimp3 scans past it and drops it: about 10% of the sound was lost that way in 1.1.0
  (the owner's "small cuts constantly").
- Measuring the radio without a game: a fake game that creates the ring, sets `net` and beats every 16 ms, then starts
  `GTAMusic.exe <pid> play` under Wine with `MUSICTRACK_DEBUG=1` (volume 0). The helper then logs the queue, dry-runs, skips,
  repeats/drops and in/out ms every 10 s to GTAMusic.log. 2026-12-20, Radio Nova and Radio Helsinki for 4 min each: 0 dry,
  0 skipped, in = out within 0.05%.
- III hooks (E8 call sites, checked for E8 before patching; only installed when the menu's CText::Get hook is in, from
  `MenuInitIII`): cMusicManager::Service 0x57D440 at 0x57A2FA; GetNextCarTuning 0x57E5A0 at 0x57D899 (presses run one at a
  time: past the game's last station → our 0..n-1 → radio off); ServiceAmbience 0x57DCB0 at 0x57DC95 (no city ambience while
  ours plays; the game's own stream is stopped); DisplayRadioStationName 0x57E6D0 at 0x48E400 (fakes +3 = 0 with presses 0
  and the CText hook returns our name for `FEA_FM0`; it resets its 60-frame timer on a new text pointer, so each station has
  its own buffer).
- While ours plays the vehicle's station (+0x229) is radio off (11); `netSel`/`netVeh` remember which station in which car.
  Volume = music volume [0x7341E1] × fade [0x7341E3] / 127². Paused (0x95CD7C, 0x95CDB1) or menu mode ≠ 1: play = 0.
- Menu row `MT_NET` "INTERNET RADIO: ON/OFF" at row 8 of page 5, CHANGEMENU to page 25 (FES_NOC, PS2 only; page 16 is left
  by Process on a timer, 24 is the save page). Setting `radio=1` in musictrack.set.
- The III Audio Setup station picker (logos) does not list them.
- The selector (hold the radio key) is `src/radio_sel.inc`, included in each game's namespace after it defines the
  addresses, `Presses`, `PlayerVehicle`, `Mp3`, `NetActive`, `netSel`, `SelAllowed`, `ControlsOff`, `PAD_MODE`, `PAD_JOY`.
- VC 1.0 (`namespace vc`, `RadioInitVC` from `MenuInitVC`): dial 0..8, 9 MP3 player when `IsMP3RadioChannelAvailable`
  (0x5F9BB0, ecx 0xA10B8A), ours, radio off (10). cMusicManager 0x980038: +0x3984 frontend track, +0x398D mode (1 game).
  gNumRetunePresses 0x783998, gRetuneCounter 0x78399C; vehicle station +0x23C. Hooks: Service at 0x5F883A; ChangeStationJustDown
  at 0x5FB7D6; GetNextCarTuning at 0x5FBCA4 (all the presses at once on our dial); SetUpCorrectAmbienceTrack at 0x5FBCC1
  (track 22 AMBSIL, silent, while ours plays); DisplayRadioStationName at 0x4A64B9 (fakes the vehicle station with presses
  pending, presses = 11 so the mod 11 keeps it and the name stays dimmed, or the frontend track with none); UpdateMouse 0x4AB6CA,
  UpdatePad 0x4AB714. ServiceGameMode's own IsMP3 call at 0x5FBBDD (where it works out the new station for the on/off
  clicks, ebx) is a naked thunk (`VcRetuneThunk`) returning the station from our dial (10 off, 0 first, else 1) in ebx and
  1 in al. Volume = sm[1] × fade sm[4] / 127² (cSampleManager 0x983B90). Pad: mode +0xEC, joystick state +0x96, controls off
  `*(WORD*)(pad+0xF0)`. Mouse invert 0xA10A4C/D. CFont: as III's, SetColor takes a CRGBA pointer.
- CdStreamSync hang (III 1.0 and VC 1.0 alike, re3's "Deadlock fix 1"): the main thread sees nSectorsToRead (+4) ≠ 0, the
  streaming thread zeroes it and skips the release (bLocked +0xD still 0), the main thread sets bLocked and waits INFINITE. Seen
  as a VC new-game hang (coopvc's hang report: LoadAllRequestedModels → CdStreamSync). `CdFix` (both games, always, before the
  station check) puts `CdWaitThunk` in place of the wait's `call [WaitForSingleObject]` (VC 0x40840A slot 0x6F23EC, III 0x40604A
  slot 0x61D418, checked for `6A FF 50 FF 15 slot`): 10 ms waits while +4 ≠ 0; done unsignalled → spin until bReading (+0xE)
  clears, drain the semaphore (a late release would let the next wait through early). Log: `cdstream: ... made safe`.
- New game / load / quit to menu: CTimer ms (VC 0x974B2C, III 0x885B48) going back or jumping > 5 s clears netSel/netVeh (a new
  vehicle at the old one's address otherwise resumed the station).
- Ducking (the volume sent is × `Duck()`: −0.1/frame down, 20 frames hold, +0.04/frame up, like the game's 20+20 frame ramp):
  VC target 0 while cMusicManager +0xC (m_bAnnouncementInProgress; +8 m_nAnnouncement, NO_TRACK 0x4C9: the announcement plays in
  the radio's place), 0.25 when cAudioManager::ShouldDuckMissionAudio (0x5DAE90, thiscall 0x78D718, slot 0/1; only when
  [0x78D718] initialised: uninitialised it returns 1 most calls) for either slot. III: 0.25 while AudioManager's mission audio
  play status [0x885AAD] == 1 (the exe inlines ShouldDuckMissionAudio as that compare). SA: 0.3 while CAudioEngine (0xB6BC90) has mission audio
  in slot 0 or 1 (IsMissionAudioSampleFinished 0x5072C0 false and GetMissionAudioEvent 0x5072D0 != -1; no 15 m check), 0.16
  in wide screen (0xB6F065). The game's own m_RadioDuckedVolume (rtm+0x80) is stale while ours plays: UpdateRadioVolumes runs only
  with its radio on.
- **SA 1.0 US** (`namespace sa`, `RadioInitSA` from `MenuInitSA`; every site checked E8 to its original target, else no stations):
  CAERadioTrackManager 0x8CB6F8 (+1 bDisplayStationName, +0x50 retuned ms, +0x6C listed, +0x70 listDown, +0x7C script request,
  +0xAD Requested StationID, +0xE9 Active). Dial: 1-11, User Track Player (12) when 0xB6B976 > 0, ours, off (13). While ours plays
  the game's radio is off (13), so its streaming channel is silent. Hooks: 0x4EB9F4 CheckForStationRetune (SelFrame, apply,
  RadioOutput), 0x4EB9FD ...DuringPause (stop), 0x4EB72A/0x4EB753 NextStationJustUp/LastStationJustUp (pad+0x10/+0x12 d-pad
  up/down just up; only SelFrame's taps count, and `listed` is set so the game's own ++/-- lands on the dial's next game station;
  ours to ours or to off returns false), 0x53E4FA DisplayRadioStationName (selector drawn instead while open; CText::Get "FEA_NON"
  answers the shown station's label via `RadioTextA`), 0x541DD7 UpdateMouse, 0x541E0B pad 0's CPad::Update. A pick sets listed/
  listDown and retuned = now-1501 so the game retunes at once. Font: 8 bit (`FontPrint` folds wchar), CRGBA by value, style 2.
  Volume: FrontEndMenuManager radio volume 0xBA6798 (0-64).
- Finnish MP3 streams: Bauer's need `stream-redirect.bauermedia.fi/<dir>/<id>_128.mp3?aw_0_1st.bauer_loggedin=false&aw_0_1st.playerid=BMUK_tunein`
  (without playerid: 404; streaming.radioplay.fi / sharp-stream direct give the same fallback loop for every station); an
  ad preroll plays on each connect. YLE (AAC/HLS) and Nelonen (HLS AAC) have no MP3.

## Co-op (III and VC, `src/coop.cpp`)

- A co-op extra (gta-coop-core `docs/PLUGINS.md`: feature bit 18, block tag 129), registered through the exported
  `CoopPluginInit`. While an internet station plays the vehicle's station is radio off, and co-op copies that to the passenger.
- Block (17 bytes): version 1, the FNV-1a of the playing station's URL (0: none; sent only as the driver), the vehicle's position.
  A passenger (not the vehicle's driver, station radio off) within 8 m of the other side's vehicle plays the station with that hash
  from its own list (`peerSel` in each game's ServiceHook; the ambience goes silent as for our own). Older than 1.5 s: ignored.
- The co-op passenger's radio key is co-op's (masked at 0x5FB7D6 in VC). Our hold-to-open selector bypasses that mask, so
  `SelAllowed` refuses it while linked (`CoopLinked`) and not the driver, and a linked passenger drops its own `netSel`: the driver
  picks, as co-op syncs the game's stations.

## Test switches (the 1.0 exes)

Debug build only (`tools/build.sh`); new switches go through `TestEnv()`, so the release build drops them. `MUSICTRACK_DEBUG` stays in both.

- `MUSICTRACK_TEST_TRACK=<station 0-8> MUSICTRACK_TEST_DELAY=<s>`: plays a station after the delay, from the game's thread
  inside its `PeekMessageA`. VC: use >= 20 s and sample after ~40 s.
- VC: the music volume byte is at `SET_MUSIC_AT` (vc/game.env, 0x5C2); run.sh writes 102 there in the test copy so a test
  always has music to measure (the owner's own value varies: 25 in ~/Documents, 49 in the Faugus prefix on 2026-12-14).
- `MUSICTRACK_TEST_MENU=1`: opens Audio Setup on the first new row; `=2` also picks the rows every 5 s (4 picks).
- `MUSICTRACK_TEST_RELEASE=<n>` (with TEST_TRACK): n alt-tabs, i.e. the game's driver released 10 s after the delay and taken
  back 5 s later, through the game's own cSampleManager::Release/ReacquireDigitalHandle (they close and reopen its 3D provider).
- Alt-tab gotcha: `AIL_digital_handle_reacquire` reopens DirectSound WITHOUT the creation handler, so a released music driver came
  back on the real sound card inside the game process (music in the game's track, the owner heard other sounds stop and music on
  one side, 2026-12-14). The music driver is never released: `FakeDsHold` stops the fake play cursor instead.
- 3D provider gotcha (owner heard only music and police radio, 2026-12-14): Miles' DS3D providers use the DirectSound of the
  FIRST driver in its open-driver list (the last opened). With the music driver there, `AIL_open_3D_provider` fails ("Failed to
  create DS3D listener object") and every 3D sample (most SFX) is silent; streams still play. `GameDriverFirst` relinks the list
  (head found through `AIL_get_DirectSound_info`, next at +0xCC). The log says "the game's 3D provider ... open" or "did not open".
- `MUSICTRACK_TEST_SFX=1` (with TEST_TRACK): plays a 440 Hz tone on the game's first 3D sample, measured in the game's stream.
  `MUSICTRACK_TEST_NOMUSIC=1`: no music driver, the control.
- `MUSICTRACK_DEBUG=1`: levels sent to the helper in `musictrack.log`, and `scripts\GTAMusic.log` from the helper.
- run.sh environment (not arguments): `MUSICTRACK_SET='separate=0\n'` writes the test Documents' settings file.
- Wait for the previous run: `while pgrep -f "^Xvfb :96"; do sleep 2; done` (without `^` it matches the waiting shell itself). Screenshots: `import -window root -display :96 x.png`.
- Measuring: `parec --monitor-stream=<sink-input index> --format=s16le --channels=2 --rate=32000` per stream, game run
  with `PULSE_SINK=<a null sink>` (load it, then `pactl unload-module <its id>` when done). `pw-record --target` read silence.
- NEVER `pactl move-sink-input` the helper or the game: WirePlumber remembers the move per application name in
  ~/.local/state/wireplumber/stream-properties (`"target"`), so the owner's next real game sent GTAMusic into the test sink
  (left loaded) and they heard no music (2026-12-14). Unload every test sink you load; after a test,
  `grep '^Output.*GTAMusic' ~/.local/state/wireplumber/stream-properties` must show no `"target"`.

## Verified (2026-12-14, Wine + PipeWire, game on a null sink)

| Check | Result |
|---|---|
| Streams | game `wine-preloader`/`gta3asi.exe`; helper `application.process.binary` and `application.name` `GTAMusic` |
| Station 2, option on | helper RMS 5286, game 0 |
| Control, option off | game 4358, helper 0 (same level) |
| Menu | rows render, labels toggle, settings file written; a real click + Return toggles too |
| Exit | helper (and Wine's `start.exe /exec` beside it) gone when the game ends |
| OBS (this machine) | user plugin `linux-pipewire-audio` ("Application Audio Capture (PipeWire)") lists by executable first (Match Priority), so it shows `GTAMusic` |

Vice City (same day): helper `GTAMusic`/`GTAMusic`, game `gtavcasi.exe`; Fever over 25 s, option on: helper 3049, game 0;
option off: game 2540, helper 0; rows render below the picker, toggle and save (`MUSICTRACK_TEST_MENU=2`); helper exits.

## San Andreas 1.0 US (exe entry 0x424570, `src/sa.cpp`)

No Miles: SA has its own DirectSound8 layer (`CAEAudioHardware`). There is no fake device and no IDirectSound proxy; the
game's device, listener and primary buffer are untouched (the VC Miles 3D-provider bug came from disturbing those).

- **Hook:** the `E8` at 0x4D9A9A calls `CAEStreamingChannel::Initialise` (0x4F22F0, thiscall, ecx = channel). After the
  real call the channel's buffer at channel+8 is replaced by `MusicBuffer`, a full IDirectSoundBuffer8 wrapper, if it is
  PCM 16-bit stereo. A different E8 target there is chained and logged.
- **Pump:** every 5 ms, reads the real play cursor's advance from a shadow of the game's Lock/Unlock writes, resamples
  linearly from GetFrequency to 48000, applies the Radio EQ (the game's ParamEq through the `EqBand` proxy, RBJ peaking)
  and the gain 10^(vol/2000), writes the ring. Ring format 48000/2/16.
- **Route:** to the helper when the option is on, the helper is alive, and not (cutscene byte 0xB5F851 and cutscene option
  off). While routed the real buffer sits at DSBVOLUME_MIN; SetVolume stores the game's value for the pump.
- **Menu:** aScreens 0x8CE008, Audio Setup is page 3. Rows MT_SEP, MT_CUT, MT_NET inserted at 6-8 (action 5, type from
  Restore Defaults, target 3, x 57, y 354/375/396, align left; rows 9-11 checked empty); Restore Defaults to y 417, Back to y 438. SwitchToNewScreen 0x573680 (9-byte
  trampoline) and CText::Get 0x6A0050 (5-byte) hooked. Menu manager 0xBA6748: screen int8 at +0x15D, item int at +0x54.
  `MenuInitSA` checks page names and the x/y of the Radio Station row (57,260) and Restore Defaults (320,367) first.
- **Settings:** `GTA San Andreas User Files\musictrack.set`, same as III/VC.
- Other exes (e.g. the 5,971,456-byte gta-sa.exe) are not supported; the asi logs and stays out.

**Sanity check (2026-12-14, Wine + Xvfb, game on a null sink):** game copy in the scratchpad (gtasa-treadmill's exe and
ASI loader, gta-sa-reversed's data); run with `taskset -c 2`, `explorer /desktop=…,1280x720`. The game stays on the
splash until the window gets a click (xdotool click every 4 s). Under Xvfb it needs about 75 s to the main menu. Mouse
clicks need `mousedown`/`mouseup` with a pause. Result: music buffer 786432 bytes wrapped, rows render, a station preview
on the Audio page reaches GTAMusic (peaks 3000-6500), the row toggles music back into the game and back, and the file saves.
