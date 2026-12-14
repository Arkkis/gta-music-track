// GTAMusic.exe -- plays the music musictrack.asi hands it, on the default output, so that the music is a program of its own: a
// recorder that takes one program's sound (OBS: Application Audio Capture on Windows, the PipeWire application capture on Linux)
// can take the music on a track apart from the game's.
//
// Started by the plugin as "GTAMusic.exe <game process id>", it starts itself once more and the first one exits at once: the one
// that plays is then not a child of the game, so a capture of the game's own process tree does not take the music with it. It ends
// when the game ends (the game's process handle), and Windows ends it with the game anyway (the plugin's job object).
//
// It has one window, never activated and kept minimized, titled "GTA Music": OBS lists programs by their windows.
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ring.h"

enum { BUFFERS = 4, BUFFER_MS = 15, START_BUFFERS = 2, MAX_MS = 120 };

static LRESULT CALLBACK
WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
	if(m == WM_CLOSE) return 0;	// it goes with the game, not on its own
	return DefWindowProcW(w, m, wp, lp);
}

static void
MakeWindow(HINSTANCE inst)
{
	WNDCLASSW wc = {};
	wc.lpfnWndProc = WndProc;
	wc.hInstance = inst;
	wc.lpszClassName = L"GTAMusicTrack";
	RegisterClassW(&wc);
	HWND w = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"GTA Music", WS_OVERLAPPED | WS_CAPTION | WS_MINIMIZEBOX,
		CW_USEDEFAULT, CW_USEDEFAULT, 240, 80, nullptr, nullptr, inst, nullptr);
	if(w) ShowWindow(w, SW_SHOWMINNOACTIVE);
}

int WINAPI
WinMain(HINSTANCE inst, HINSTANCE, LPSTR args, int)
{
	DWORD gamePid = strtoul(args, nullptr, 10);
	if(!gamePid) return 1;
	if(!strstr(args, "play")) {	// the first start: start the one that plays, not as a child of the game, and go
		char exe[MAX_PATH], cmd[MAX_PATH + 32];
		GetModuleFileNameA(nullptr, exe, sizeof(exe));
		snprintf(cmd, sizeof(cmd), "\"%s\" %lu play", exe, gamePid);
		STARTUPINFOA si = { sizeof(si) };
		PROCESS_INFORMATION pi;
		if(!CreateProcessA(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 2;
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
		return 0;
	}
	HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, gamePid);
	char name[64];
	snprintf(name, sizeof(name), MUSICRING_NAME, gamePid);
	HANDLE map = OpenFileMappingA(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
	MusicRing *ring = map ? (MusicRing *)MapViewOfFile(map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(MusicRing)) : nullptr;
	if(!game || !ring) return 3;
	ring->alive = GetTickCount();
	MakeWindow(inst);
	FILE *dbg = nullptr;	// MUSICTRACK_DEBUG: GTAMusic.log beside the exe
	char v[4];
	if(GetEnvironmentVariableA("MUSICTRACK_DEBUG", v, sizeof(v))) {
		char p[MAX_PATH];
		GetModuleFileNameA(nullptr, p, sizeof(p));
		char *dot = strrchr(p, '.');
		if(dot) strcpy(dot, ".log");
		dbg = fopen(p, "w");
	}
	DWORD lastLog = 0, writes = 0;

	HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
	HWAVEOUT out = nullptr;
	WAVEHDR hdr[BUFFERS] = {};
	BYTE *mem = nullptr;
	LONG format = 0;
	ULONG read = 0, block = 4, bufBytes = 0, maxBytes = 0;
	bool started = false;
	for(;;) {
		MSG msg;
		while(PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
		HANDLE wait[2] = { game, done };
		DWORD r = MsgWaitForMultipleObjects(2, wait, FALSE, out ? BUFFER_MS / 3 : 50, QS_ALLINPUT);
		if(r == WAIT_OBJECT_0) break;	// the game is gone
		ring->alive = GetTickCount();
		if(ring->format != format) {	// the game's output format: (re)open the output
			if(out) { waveOutReset(out); for(WAVEHDR &h : hdr) waveOutUnprepareHeader(out, &h, sizeof(h)); waveOutClose(out); out = nullptr; }
			format = ring->format;
			WAVEFORMATEX f = {};
			f.wFormatTag = WAVE_FORMAT_PCM;
			f.nChannels = (WORD)ring->chans;
			f.nSamplesPerSec = ring->rate;
			f.wBitsPerSample = (WORD)ring->bits;
			f.nBlockAlign = (WORD)(f.nChannels * f.wBitsPerSample / 8);
			f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
			if(dbg) { fprintf(dbg, "format %ld Hz %ld ch %ld bit\n", f.nSamplesPerSec, (long)f.nChannels, (long)f.wBitsPerSample); fflush(dbg); }
			if(!f.nBlockAlign || waveOutOpen(&out, WAVE_MAPPER, &f, (DWORD_PTR)done, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { out = nullptr; continue; }
			block = f.nBlockAlign;
			bufBytes = f.nAvgBytesPerSec * BUFFER_MS / 1000 / block * block;
			maxBytes = f.nAvgBytesPerSec * MAX_MS / 1000 / block * block;
			free(mem);
			mem = (BYTE *)calloc(BUFFERS, bufBytes);
			for(int i = 0; i < BUFFERS; i++) {
				hdr[i] = {};
				hdr[i].lpData = (LPSTR)(mem + i * bufBytes);
				hdr[i].dwBufferLength = bufBytes;
				waveOutPrepareHeader(out, &hdr[i], sizeof(hdr[i]));
				hdr[i].dwFlags |= WHDR_DONE;
			}
			read = ring->write;
			started = false;
		}
		if(!out) continue;
		for(WAVEHDR &h : hdr) {
			if(!(h.dwFlags & WHDR_DONE)) continue;
			ULONG avail = ring->write - read;
			if(avail > MUSICRING_SIZE || avail > maxBytes) { read = ring->write - START_BUFFERS * bufBytes; avail = START_BUFFERS * bufBytes; }	// fell behind: catch up
			if(!started) {	// wait for a little music before starting, so that the stream keeps ahead of the output
				if(avail < START_BUFFERS * bufBytes) break;
				started = true;
			}
			ULONG n = avail < bufBytes ? avail / block * block : bufBytes;
			BYTE *dst = (BYTE *)h.lpData;
			for(ULONG i = 0; i < n; ) {
				ULONG at = (read + i) % MUSICRING_SIZE, run = MUSICRING_SIZE - at < n - i ? MUSICRING_SIZE - at : n - i;
				memcpy(dst + i, ring->data + at, run);
				i += run;
			}
			read += n;
			if(n < bufBytes) { memset(dst + n, ring->bits == 8 ? 0x80 : 0, bufBytes - n); started = false; }	// ran dry: silence, and wait again
			h.dwFlags &= ~WHDR_DONE;
			MMRESULT wr = waveOutWrite(out, &h, sizeof(h));
			writes++;
			if(dbg && GetTickCount() - lastLog > 2000) {
				lastLog = GetTickCount();
				int peak = 0;
				for(ULONG k = 0; k < bufBytes / 2; k++) { int x = ((short *)dst)[k]; if(x < 0) x = -x; if(x > peak) peak = x; }
				fprintf(dbg, "write %lu: %lu bytes, avail %lu, peak %d, result %u\n", writes, n, avail, peak, wr);
				fflush(dbg);
			}
		}
	}
	if(out) { waveOutReset(out); waveOutClose(out); }
	return 0;
}
