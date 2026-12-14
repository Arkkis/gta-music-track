#!/bin/bash
# tools/run.sh <game> [-t seconds] [-n name] [-d display] [VAR=value ...] -- the original exe (1.0) of <game> (iii) with
# build/musictrack.asi and build/GTAMusic.exe, under Wine on its own Xvfb, WITH sound, in sandbox/<game>/ (made on first use as
# gta-coop-core's asi-run.sh makes its own: the exe copied, models and data copied from the Steam install STEAM because the game writes
# there, the rest linked; the Steam original is never written). The game runs in sandbox/<game>/run/<name>/ (default `one`) with its
# own Wine prefix sandbox/<game>/wine-<name> (sound driver kept) and its own Documents (the user's settings file copied in).
# Stops after -t seconds (default 60). PULSE_SINK=<sink> picks the game's default output (a test keeps it off the speakers).
# ASI_VISIBLE=1: on the desktop instead of Xvfb. MUSICTRACK_SET='separate=0\n': the mod's settings file in the test Documents.
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
game=$1; shift || true
[ -f "$root/$game/game.env" ] || { echo "usage: tools/run.sh iii|vc [...]" >&2; exit 2; }
. "$root/$game/game.env"; [ -f "$root/$game/local.env" ] && . "$root/$game/local.env"
EXE=${EXE/#\~/$HOME}
g="$root/sandbox/$game"; t=60; name=one; disp=:96; env=(); size=${ASI_SIZE:-1280x720}
while [ $# -gt 0 ]; do case "$1" in
	-t) t=$2; shift 2;; -n) name=$2; shift 2;; -d) disp=$2; shift 2;;
	*=*) env+=("$1"); shift;; *) echo "unknown argument $1" >&2; exit 2;; esac; done
if [ ! -f "$g/base/$XE" ]; then
	mkdir -p "$g/base"
	cp "$EXE" "$g/base/$XE"; cp "$LOADER" "$STEAM/Mss32.dll" "$g/base/"
	for d in $COPY; do cp -r "$STEAM/$d" "$g/base/"; done
	for d in $LINK; do [ ! -e "$STEAM/$d" ] || ln -s "$STEAM/$d" "$g/base/$d"; done
fi
r="$g/run/$name"; mkdir -p "$r/scripts"
find "$r/scripts" -mindepth 1 -delete
for f in "$r"/*; do [ ! -L "$f" ] || rm "$f"; done
for f in "$g/base"/*; do ln -sfn "$f" "$r/$(basename "$f")"; done
cp "$root/build/musictrack.asi" "$root/build/GTAMusic.exe" "$r/scripts/"; rm -f "$r/scripts/musictrack.ini"
export WINEPREFIX="$g/wine-$name" WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES="dinput8=n,b;winemenubuilder.exe=d"
[ -d "$WINEPREFIX" ] || { wineboot -i > /dev/null 2>&1; wineserver -w; }
# the prefix's Documents is a link to ~/Documents: a test game gets its own folder, its settings file seeded from the user's
docs="$WINEPREFIX/drive_c/users/$USER/Documents"
if [ -L "$docs" ]; then unlink "$docs"; mkdir -p "$docs"; fi
ufd="$docs/$USERFILES"; rm -rf "${ufd:?}"; mkdir -p "$ufd"
for f in "$HOME/Documents/$USERFILES"/*.set; do [ -f "$f" ] && cp "$f" "$ufd/"; done
[ -z "$MUSICTRACK_SET" ] || printf "$MUSICTRACK_SET" > "$ufd/musictrack.set"	# e.g. 'separate=0\n': the mod's own settings
for f in "$ufd"/*.set; do [ "$(basename "$f")" != musictrack.set ] && [ -f "$f" ] && printf '\0' | dd of="$f" bs=1 seek=$((SET_MODE_AT)) conv=notrunc 2> /dev/null; done
for f in "$ufd"/*.set; do [ -n "$SET_MUSIC_AT" ] && [ "$(basename "$f")" != musictrack.set ] && [ -f "$f" ] && printf '\146' | dd of="$f" bs=1 seek=$((SET_MUSIC_AT)) conv=notrunc 2> /dev/null; done
xp=
if [ -z "$ASI_VISIBLE" ]; then
	Xvfb "$disp" -screen 0 ${size}x24 +extension GLX -nolisten tcp > /dev/null 2>&1 & xp=$!
	export DISPLAY=$disp; unset WAYLAND_DISPLAY
	for ((w = 0; w < 40; w++)); do [ -S "/tmp/.X11-unix/X${disp#:}" ] && break; sleep 0.05; done
fi
cd "$r"; rm -f musictrack.log
env "${env[@]}" LP_NUM_THREADS=2 $([ "$t" = 0 ] || echo "timeout $t") wine explorer /desktop=music-$name,$size ./$XE > wine.log 2>&1 || true
wineserver -k 2> /dev/null || true
[ -z "$xp" ] || kill "$xp" 2> /dev/null || true
cat musictrack.log 2>/dev/null || echo "(no musictrack.log)"
