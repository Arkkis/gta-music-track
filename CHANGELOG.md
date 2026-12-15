# Changelog: GTA Music Track

What changed for players of the music track mod, newest first.
Changes not yet in a release wait under Unreleased.

## Unreleased

- San Andreas: the same internet radio. The next and previous station keys go past the game's stations (and the User Track Player) to the internet stations, then radio off; their names show where the game shows its own. Hold a station key in a car for the selector. A new Audio Setup row, "Internet radio". Internet stations duck under mission speech and in cutscenes.
- Vice City and GTA III: fixed a hang when starting a new game or loading (the game's own streaming race, more likely with the music helper running). Starting a new game, loading or quitting to the menu now also turns the internet station off instead of carrying it into the new game.
- Vice City and GTA III: internet stations duck like the game's radio: down to a quarter under mission speech and phone calls, silent while an announcement (the bridges) plays, then back up.
- Vice City: the same internet radio, station selector and Audio Setup row as GTA III. The internet stations come after the MP3 player.
- GTA III: internet radio. Stations listed in `scripts\musictrack-radio.txt` (`Name | URL`, one per line) come after the game's own stations when you change the station in a car, and play on the music track at the game's music volume. Ships with 14 Finnish stations. MP3 streams only.
- GTA III: hold the radio key in a car to open a station selector with every station; pick one with the mouse and let go of the key. A tap still goes to the next station.
- GTA III: a new Audio Setup row, "Internet radio" (On by default), to hide them.

## 1.0.0

- GTA III 1.0, Vice City 1.0 and San Andreas 1.0 US: all the game's music (the radio stations, the mission and menu music) plays from a small program of its own, GTAMusic, so OBS can record it on an audio track apart from the rest of the game's sound.
- Two new rows on each game's Audio Setup page: "Music on own track" (On by default; Off puts the music back in the game's own sound) and "Cutscenes on music track" (Off by default; On sends cutscene soundtracks, with their dialogue, to the music track too).
- The music keeps the game's music volume and, in San Andreas, the game's radio EQ.
- Your choices are saved in musictrack.set in the game's User Files folder, separately for each game.
- Alt-tabbing out of the game and back keeps the music on its own track and the game's sound effects working.
