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
};
