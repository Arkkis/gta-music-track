// ring.h -- the music the game hands its helper (GTAMusic.exe): one shared memory block, named after the game's process id.
// The game writes the music as it would come out of a sound card (the mix of every music stream, at the game's own volume), the
// helper reads it and plays it on the default output. Only the game writes `write`, only the helper `alive`.
#pragma once
#include <windows.h>

#define MUSICRING_SIZE (1u << 18)	// bytes, a power of two: about 2 s at 32 kHz 16 bit stereo
#define MUSICRING_NAME "Local\\GTAMusicTrack_%lu"	// %lu: the game's process id

struct MusicRing {
	volatile LONG format;	// 0 until the game sets rate, chans, bits; bumped when they change
	LONG rate, chans, bits;
	volatile ULONG write;	// bytes written in all (wraps; data[write % MUSICRING_SIZE] is the next)
	volatile ULONG alive;	// the helper's GetTickCount(), at least every 50 ms while it runs
	BYTE data[MUSICRING_SIZE];
	// Internet radio (radio.cpp, the helper's netradio): the game says what to play, the helper fetches and plays it. Only the game
	// writes these but `state`, which only the helper writes.
	struct {
		volatile LONG seq;	// bumped after `url` changes
		volatile LONG play;	// 1: play `url` now
		volatile LONG volume;	// 0..1000
		volatile ULONG beat;	// the game's GetTickCount(), every frame while it runs: an old beat (the game stopped) mutes
		volatile LONG state;	// the helper's: NETSTATE_*
		char url[1024];	// UTF-8
	} net;
};
enum { NETSTATE_IDLE, NETSTATE_CONNECTING, NETSTATE_PLAYING, NETSTATE_RETRYING, NETSTATE_NOTMP3 };
