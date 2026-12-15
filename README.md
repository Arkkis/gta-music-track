# GTA Music Track

An ASI mod for GTA III, Vice City and San Andreas that puts all of the game's music on its own audio track. The music
plays from a small companion program, GTAMusic, instead of from the game, so OBS (or any recorder that captures audio
per program) can record the music apart from the game's other sound. Mute the music track in a video, replace it, or
keep it at its own level.

Questions, bug reports and news: the [Discord server](https://discord.gg/hBREqxz3Sc), with a channel for each of the author's mods.

## Supported games

| Game | Version |
|---|---|
| GTA III | 1.0 (English) |
| GTA Vice City | 1.0 (English) |
| GTA San Andreas | 1.0 US |

The Steam, Rockstar Launcher and Definitive Edition releases are not 1.0: downgrade them first. On any other exe
version the mod loads but does nothing.

## Install

1. Install an ASI loader in the game folder (next to the game's exe), if you don't have one:
   [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) as `dinput8.dll`.
   For San Andreas, Silent's ASI Loader (`vorbisFile.dll`) works too.
2. Copy the `scripts` folder from this zip into the game folder, so that you have `scripts\musictrack.asi` and
   `scripts\GTAMusic.exe` (and `scripts\musictrack-radio.txt`). Keep the files together.
3. On Linux with Steam/Proton and the dinput8.dll loader, set the game's launch options to
   `WINEDLLOVERRIDES="dinput8=n,b" %command%` so Wine loads the loader.

Start the game. GTAMusic starts with it and quits with it; you don't run it yourself.

## Options

Rows on the game's Audio Setup page (Options > Audio Setup):

- **Music on own track** (default On): the music plays from GTAMusic. Off: the music plays in the game as usual.
- **Cutscenes on music track** (default Off): cutscene soundtracks go to GTAMusic too. Their dialogue is in the same
  sound file as their music, so it goes along with it.

- **Internet radio** (default On): internet radio stations after the game's own stations. Off: only the
  game's stations.

The game's music volume slider still sets the music's volume.

## Internet radio

Changing the station in a car goes on past the game's last station (in Vice City, the MP3 player; in San Andreas, the
User Track Player when it has tracks) to the stations listed in
`scripts\musictrack-radio.txt`, then to radio off. GTAMusic plays them, so they land on the music track, at the game's
music volume. They pause with the game and stop when you leave the car or turn the radio off.

Hold the radio key in a car for a moment to open the station selector: every station at once, the game's in one column and
the internet ones beside it. Point at one with the mouse cursor (or turn the wheel), then let go of the key (or click) to
tune to it; letting go off every station, or right-clicking, cancels. The mouse turns nothing in the game while the selector
is open. With a controller there is no cursor: the d-pad or the left stick moves the highlight (in San Andreas, where
the d-pad's up and down are the station buttons, the stick and the d-pad's left and right), letting go of the radio
button or pressing Cross tunes, Triangle cancels, and the controller drives nothing meanwhile. A quick tap of the key still
goes to the next station, and an internet station you only tap past is not connected to.

The file ships with Finnish stations. Add your own, one per line, as `Name | URL`: the URL is the stream's own address
(often in the station's .m3u or .pls playlist, which opens in a text editor). Only MP3 streams play: AAC, Ogg and HLS
(.m3u8) streams don't, so YLE's and Nelonen Media's stations are not in the list. Bauer Media's stations play an ad when
they connect. Lines starting with `#` are comments. For example:

```
# my stations
My Station | http://stream.example.com/live.mp3
```

Edit the file with the game closed; the stations are read when it starts. GTAMusic logs its connections to `scripts\GTAMusic.log`.

## OBS setup

Linux (PipeWire):

1. Add a source **Application Audio Capture (PipeWire)** and pick **GTAMusic**.
2. Capture the game's own sound the same way (pick the game) or with your desktop audio.
3. In Settings > Output > Recording, enable a second audio track, and in Edit > Advanced Audio Properties tick only
   that track for the GTAMusic source (and keep the game source off it).

Windows (10 2004 or newer):

1. Add a source **Application Audio Capture** and pick the **[GTAMusic.exe]: GTA Music** window.
2. Add another Application Audio Capture for the game's exe for its sound without the music.
3. Assign the tracks in Advanced Audio Properties as above.

## Notes

- Some Proton versions name the stream **GTAMusic.exe** instead of **GTAMusic**. It's the same program; pick that one.
- Your settings are saved in `Documents\GTA3 User Files\musictrack.set`, `Documents\GTA Vice City User Files\musictrack.set`
  or `Documents\GTA San Andreas User Files\musictrack.set` (under Proton, inside the game's prefix).
  Delete the file to go back to the defaults.
- `scripts\musictrack.log` tells what the mod did at the game's start; include it when you report a problem.
- To uninstall, delete `scripts\musictrack.asi`, `scripts\GTAMusic.exe` and `scripts\musictrack-radio.txt`.

## Licence

MIT, see `LICENSE`. GTA III, Vice City and San Andreas are Rockstar Games' property; this project contains none of their
code or files.
