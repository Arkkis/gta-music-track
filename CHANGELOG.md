# Changelog: GTA Music Track

What changed for players of the music track mod, newest first.
Changes not yet in a release wait under Unreleased.

## Unreleased

## 1.2.0

- With the co-op mod (GTA III and Vice City), a passenger now hears the internet station the other player is driving with, from their own `musictrack-radio.txt` (both players need the station listed), and sees its name come up when it changes. Before, the passenger rode in silence.

## 1.1.1

- Internet radio no longer has small constant cuts. The decoder dropped about one MP3 frame in ten, and now drops none. Stations also keep a 2 second buffer and never skip ahead.

## 1.1.0

- Internet radio in GTA III, Vice City and San Andreas: the stations listed in `scripts\musictrack-radio.txt` (`Name | URL`, one per line) come after the game's own stations when you change the station in a car (after the MP3 player in Vice City, after the User Track Player in San Andreas), then radio off. They play on the music track at the game's music volume, with their names shown like the game's. Ships with 14 Finnish stations. MP3 streams only.
- Hold the radio key in a car to open a station selector with every station: pick one with the mouse cursor or the wheel, or with a controller (no cursor then). A quick tap still goes to the next station, and a station you only tap past is not connected to.
- A new Audio Setup row in each game, "Internet radio" (On by default), to hide them.
- Internet stations duck like the game's radio: quieter under mission speech and phone calls (and in San Andreas' cutscenes), silent while Vice City's and GTA III's announcements (the bridges) play.
- Starting a new game, loading or quitting to the menu turns the internet station off.
- Vice City and GTA III: fixed a hang when starting a new game or loading (the game's own streaming race, more likely with the music helper running).

## 1.0.0

- GTA III 1.0, Vice City 1.0 and San Andreas 1.0 US: all the game's music (the radio stations, the mission and menu music) plays from a small program of its own, GTAMusic, so OBS can record it on an audio track apart from the rest of the game's sound.
- Two new rows on each game's Audio Setup page: "Music on own track" (On by default; Off puts the music back in the game's own sound) and "Cutscenes on music track" (Off by default; On sends cutscene soundtracks, with their dialogue, to the music track too).
- The music keeps the game's music volume and, in San Andreas, the game's radio EQ.
- Your choices are saved in musictrack.set in the game's User Files folder, separately for each game.
- Alt-tabbing out of the game and back keeps the music on its own track and the game's sound effects working.
