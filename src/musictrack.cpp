// musictrack.asi -- the game's music on an audio output of its own, so a recorder (OBS) can take it as a separate track.
//
// GTA III and Vice City play every sound through Miles (mss32.dll): one digital driver, on which the game opens its samples and its
// streams. The music is always a stream (radio, MP3 player, jingles, credits). This plugin opens a second Miles driver on the output
// device the INI names and opens the music streams on it instead. Everything the game does to a stream afterwards (volume, pan,
// pause, seek on a radio retune, close) goes to the stream handle, which knows its own driver, so it behaves exactly as before; only
// the device it comes out of changes.
//
// No game code is patched: the plugin takes the exe's import slots of a few Miles functions (found by name in the import table, so
// any exe version that imports them works) and chains to whatever was in the slot (Miles, or another mod's hook).
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <shlwapi.h>

typedef void *HDIG;
typedef void *HSTREAM;
typedef HDIG (WINAPI *OpenDigitalDriverFn)(unsigned rate, int bits, int chans, unsigned flags);
typedef void (WINAPI *CloseDigitalDriverFn)(HDIG dig);
typedef int (WINAPI *DigitalHandleFn)(HDIG dig);
typedef HSTREAM (WINAPI *OpenStreamFn)(HDIG dig, const char *name, int mem);
typedef int (WINAPI *WaveOutOpenFn)(HDIG *dig, void *waveOut, int device, void *format);
typedef int (WINAPI *SetPreferenceFn)(unsigned number, int value);
typedef char *(WINAPI *LastErrorFn)(void);

enum { DIG_USE_WAVEOUT = 15 };	// Miles preference: drivers on waveOut instead of DirectSound

static FILE *logFile;
static char iniPath[MAX_PATH];

static OpenDigitalDriverFn RealOpenDigitalDriver;
static CloseDigitalDriverFn RealCloseDigitalDriver;
static DigitalHandleFn RealHandleRelease, RealHandleReacquire;
static OpenStreamFn RealOpenStream;
static WaveOutOpenFn MilesWaveOutOpen;
static SetPreferenceFn MilesSetPreference;
static LastErrorFn MilesLastError;

static HDIG gameDig, musicDig;
static struct {
	char device[64];	// a part of the output's name, "" = the system default output
	int radio, mp3Player, jingles, interiors, cutscenes;
} cfg;

static void
Log(const char *fmt, ...)
{
	if(!logFile) return;
	va_list ap;
	va_start(ap, fmt);
	fputs("[MUSIC] ", logFile);
	vfprintf(logFile, fmt, ap);
	va_end(ap);
	fputc('\n', logFile);
	fflush(logFile);
}

static void
ReadConfig(void)
{
	GetPrivateProfileStringA("Output", "Device", "GTA_Music", cfg.device, sizeof(cfg.device), iniPath);
	cfg.radio = GetPrivateProfileIntA("Music", "Radio", 1, iniPath);
	cfg.mp3Player = GetPrivateProfileIntA("Music", "MP3Player", 1, iniPath);
	cfg.jingles = GetPrivateProfileIntA("Music", "Jingles", 1, iniPath);
	cfg.interiors = GetPrivateProfileIntA("Music", "Interiors", 1, iniPath);
	// a cutscene's file holds its dialogue and its music in one track: on the music output, the dialogue goes with it
	cfg.cutscenes = GetPrivateProfileIntA("Music", "Cutscenes", 0, iniPath);
}

// Which of the game's streamed files is music, from its path alone (one rule for both games; the names are the files of their stream
// tables, which the games open as AUDIO\<name>):
// - the radio stations: III's AUDIO\<station>.WAV, Vice City's AUDIO\<station>.ADF;
// - the MP3 player: any file not in an AUDIO folder (III's mp3\, Vice City's mp3\ and the targets of the shortcuts in it);
// - the jingles: the mission passed tune MISCOM (III .WAV, Vice City .MP3), III's credits END.MP3, Vice City's end of game tune FINALE.MP3;
// - Vice City's interiors whose ambience is their music: the Malibu club, the strip club, the mall, the hotel;
// - every other AUDIO\*.MP3 is a cutscene's soundtrack, but for Vice City's street ambiences, police and taxi radio and bridge
//   announcements.
// The rest (the police scanner, the mission dialogue, the WAV effects) stays on the game's output.
static bool
IsMusic(const char *path)
{
	static const char *const stations[] = { "HEAD.WAV", "CLASS.WAV", "KJAH.WAV", "RISE.WAV", "LIPS.WAV", "GAME.WAV", "MSX.WAV",
		"FLASH.WAV", "CHAT.WAV",	// III
		"WILD.ADF", "FLASH.ADF", "KCHAT.ADF", "FEVER.ADF", "VROCK.ADF", "VCPR.ADF", "ESPANT.ADF", "EMOTION.ADF", "WAVE.ADF" };	// VC
	static const char *const jingles[] = { "MISCOM.WAV", "END.MP3", "MISCOM.MP3", "FINALE.MP3" };
	static const char *const interiors[] = { "MALIBU.MP3", "STRIP.MP3", "MALLAMB.MP3", "HOTEL.MP3" };
	static const char *const ambience[] = { "CITY.MP3", "WATER.MP3", "BEACHAMB.MP3", "HCITY.MP3", "HWATER.MP3", "HBEACH.MP3",
		"DIRTRING.MP3", "LAW4RIOT.MP3", "AMBSIL.MP3", "POLICE.MP3", "TAXI.MP3", "BCLOSED.MP3", "BOPEN.MP3" };
	const char *name = path;
	for(const char *c = path; *c; c++) if(*c == '\\' || *c == '/') name = c + 1;
	// the folder the file is in
	const char *dir = name > path ? name - 1 : name, *d = dir;
	while(d > path && d[-1] != '\\' && d[-1] != '/') d--;
	if(!(dir - d == 5 && !_strnicmp(d, "AUDIO", 5))) return cfg.mp3Player;
	for(const char *s : stations) if(!_stricmp(name, s)) return cfg.radio;
	for(const char *s : jingles) if(!_stricmp(name, s)) return cfg.jingles;
	for(const char *s : interiors) if(!_stricmp(name, s)) return cfg.interiors;
	for(const char *s : ambience) if(!_stricmp(name, s)) return false;
	size_t n = strlen(name);
	return n > 4 && !_stricmp(name + n - 4, ".MP3") && cfg.cutscenes;
}

// The output whose name holds cfg.device. Under Wine every PulseAudio/PipeWire sink is an output named by its description.
// Miles opens a driver on DirectSound, unless the DIG_USE_WAVEOUT preference is set; which of the two it is, is one setting for the
// whole of Miles, read while it plays, so the music driver must be of the game's kind. Miles' AIL_waveOutOpen takes the device as
// a waveOut device number on waveOut and as a pointer to the DirectSound device's GUID on DirectSound (null: the default output).
static GUID dsDevice;
static int found;

static BOOL CALLBACK
DsDevice(GUID *guid, const char *desc, const char *, void *)
{
	bool match = guid && !found && StrStrIA(desc, cfg.device);
	Log("output: %s%s", desc, match ? "  <- music" : "");
	if(match) { dsDevice = *guid; found = 1; }
	return TRUE;
}

// the device argument for AIL_waveOutOpen, -2 if no output's name holds cfg.device
static INT_PTR
FindDevice(bool waveOut)
{
	found = 0;
	if(waveOut) {
		if(!cfg.device[0]) return (INT_PTR)WAVE_MAPPER;
		for(UINT i = 0, n = waveOutGetNumDevs(); i < n; i++) {
			WAVEOUTCAPSA caps;
			if(waveOutGetDevCapsA(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
			bool match = !found && StrStrIA(caps.szPname, cfg.device);
			Log("output %u: %s%s", i, caps.szPname, match ? "  <- music" : "");
			if(match) { found = 1; return (INT_PTR)i; }
		}
		return -2;
	}
	if(!cfg.device[0]) return 0;
	HMODULE ds = LoadLibraryA("dsound.dll");
	typedef HRESULT (WINAPI *EnumerateFn)(BOOL (CALLBACK *)(GUID *, const char *, const char *, void *), void *);
	EnumerateFn enumerate = ds ? (EnumerateFn)GetProcAddress(ds, "DirectSoundEnumerateA") : nullptr;
	if(enumerate) enumerate(DsDevice, nullptr);
	return found ? (INT_PTR)&dsDevice : -2;
}

static void
OpenMusicDriver(unsigned rate, int bits, int chans)
{
	if(!MilesWaveOutOpen || !MilesSetPreference) { Log("this mss32.dll has no AIL_waveOutOpen: music stays on the game's output"); return; }
	int waveOut = MilesSetPreference(DIG_USE_WAVEOUT, 0);	// read it: set, then put back as it was
	MilesSetPreference(DIG_USE_WAVEOUT, waveOut);
	INT_PTR device = FindDevice(waveOut != 0);
	if(device == -2) { Log("no output named like \"%s\": music stays on the game's output", cfg.device); return; }
	PCMWAVEFORMAT fmt = {};
	fmt.wf.wFormatTag = WAVE_FORMAT_PCM;
	fmt.wf.nChannels = (WORD)chans;
	fmt.wf.nSamplesPerSec = rate;
	fmt.wf.nBlockAlign = (WORD)(chans * bits / 8);
	fmt.wf.nAvgBytesPerSec = rate * fmt.wf.nBlockAlign;
	fmt.wBitsPerSample = (WORD)bits;
	int err = MilesWaveOutOpen(&musicDig, nullptr, (int)device, &fmt);
	if(err || !musicDig) {
		Log("could not open the music output (%d: %s): music stays on the game's output", err, MilesLastError ? MilesLastError() : "");
		musicDig = nullptr;
		return;
	}
	Log("music output open (%s): %u Hz, %d bit, %d channels", waveOut ? "waveOut" : "DirectSound", rate, bits, chans);
}

static HDIG WINAPI
HookOpenDigitalDriver(unsigned rate, int bits, int chans, unsigned flags)
{
	HDIG dig = RealOpenDigitalDriver(rate, bits, chans, flags);
	Log("game output open: %p (%u Hz, %d bit, %d channels)", dig, rate, bits, chans);
	if(dig && !gameDig) {
		gameDig = dig;
		OpenMusicDriver(rate, bits, chans);
	}
	return dig;
}

static void WINAPI
HookCloseDigitalDriver(HDIG dig)
{
	if(dig && dig == gameDig) {
		if(musicDig) RealCloseDigitalDriver(musicDig);
		musicDig = gameDig = nullptr;
	}
	RealCloseDigitalDriver(dig);
}

// the game lets its output go when its window loses focus and takes it back after: the music output does the same
static int WINAPI
HookHandleRelease(HDIG dig)
{
	if(dig == gameDig && musicDig) Log("game output released (window lost focus): music output too, %d", RealHandleRelease(musicDig));
	return RealHandleRelease(dig);
}

static int WINAPI
HookHandleReacquire(HDIG dig)
{
	if(dig == gameDig && musicDig) Log("game output taken back: music output too, %d", RealHandleReacquire(musicDig));
	return RealHandleReacquire(dig);
}

static HSTREAM WINAPI
HookOpenStream(HDIG dig, const char *name, int mem)
{
	if(dig == gameDig && musicDig && name && IsMusic(name)) {
		HSTREAM s = RealOpenStream(musicDig, name, mem);
		if(s) { Log("music: %s", name); return s; }
		Log("music: %s did not open on the music output, on the game's", name);
	}
	return RealOpenStream(dig, name, mem);
}

// The exe's import slot of mss32.dll's `name`, null if it does not import it.
static ULONG_PTR *
ImportSlot(const char *dll, const char *name)
{
	BYTE *base = (BYTE*)GetModuleHandleA(nullptr);
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
	IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if(!dir.VirtualAddress) return nullptr;
	for(IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++) {
		if(_stricmp((char*)(base + d->Name), dll) || !d->OriginalFirstThunk) continue;
		IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk), *slots = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
		for(; names->u1.AddressOfData; names++, slots++)
			if(!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp(((IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData))->Name, name))
				return &slots->u1.Function;
	}
	return nullptr;
}

// Test only (MUSICTRACK_TEST_TRACK=<stream number>, the 1.0 exe of III or Vice City): a run on Xvfb with no input. The game is kept
// "in the foreground" (it stops while its window has no focus), its logo and intro films end as on a key press, and after
// MUSICTRACK_TEST_DELAY seconds (default 20) it plays that stream of its table as the audio menu's preview does (0-8: a station;
// Vice City 101: the mission passed tune), so there is music to route. The game's code is called from its own thread, in its
// PeekMessageA call, not from this one, which would race the game's audio code.
static const struct TestGame {
	DWORD entry;	// the exe's entry point (RVA): which exe this is
	uintptr_t foreground, state;	// ForegroundApp, gGameState
	uintptr_t playFrontEndTrack, dmAudio;	// cDMAudio::PlayFrontEndTrack(track, frontend), DMAudio
} testGames[] = {
	{ 0x1c1e70, 0x60f000, 0x8f5838, 0x57cc80, 0x95cdbe },	// III 1.0
	{ 0x267bf0, 0x6d59fc, 0x9b5f08, 0x5f9910, 0xa10b8a },	// Vice City 1.0
};
static const TestGame *testGame;
static volatile LONG testPlay = -1;
static BOOL (WINAPI *RealPeekMessage)(LPMSG, HWND, UINT, UINT, UINT);
static BOOL WINAPI
TestPeekMessage(LPMSG msg, HWND wnd, UINT first, UINT last, UINT remove)
{
	LONG track = InterlockedExchange(&testPlay, -1);
	if(track >= 0) {
		Log("test: playing stream %d", (int)track);
		// thiscall; the track is a byte in III and a word in Vice City: pushed as a dword either way
		typedef void (__fastcall *PlayFrontEndTrackFn)(void *self, void *, unsigned track, int frontend);
		((PlayFrontEndTrackFn)testGame->playFrontEndTrack)((void*)testGame->dmAudio, nullptr, (unsigned)track, 1);
	}
	return RealPeekMessage(msg, wnd, first, last, remove);
}

static DWORD WINAPI
TestThread(LPVOID)
{
	char v[16];
	int track, delay = 20;
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_DELAY", v, sizeof(v))) delay = atoi(v);
	GetEnvironmentVariableA("MUSICTRACK_TEST_TRACK", v, sizeof(v));
	track = atoi(v);
	volatile int *foreground = (int*)testGame->foreground, *state = (int*)testGame->state;
	for(DWORD start = GetTickCount(), played = 0;; Sleep(20)) {
		*foreground = 1;
		int s = *state;
		if(s == 2 || s == 4) InterlockedCompareExchange((volatile LONG*)state, s + 1, s);	// the two film states
		if(!played && GetTickCount() - start >= (DWORD)delay * 1000) {
			played = 1;
			InterlockedExchange(&testPlay, track);
		}
	}
}

BOOL WINAPI
DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
	if(reason != DLL_PROCESS_ATTACH) return TRUE;
	char path[MAX_PATH];
	GetModuleFileNameA(self, path, sizeof(path));
	snprintf(iniPath, sizeof(iniPath), "%s", path);
	char *dot = strrchr(iniPath, '.');
	if(dot) strcpy(dot, ".ini");
	GetModuleFileNameA(nullptr, path, sizeof(path));	// the log beside the exe
	char *slash = strrchr(path, '\\');
	strcpy(slash ? slash + 1 : path, "musictrack.log");
	logFile = fopen(path, "w");
	ReadConfig();
	Log("loaded: device \"%s\", radio %d, mp3 player %d, jingles %d, interiors %d, cutscenes %d", cfg.device, cfg.radio, cfg.mp3Player,
		cfg.jingles, cfg.interiors, cfg.cutscenes);

	HMODULE mss = GetModuleHandleA("mss32.dll");
	if(!mss) { Log("the game has no mss32.dll loaded: nothing to do"); return TRUE; }
	MilesWaveOutOpen = (WaveOutOpenFn)GetProcAddress(mss, "_AIL_waveOutOpen@16");
	MilesSetPreference = (SetPreferenceFn)GetProcAddress(mss, "_AIL_set_preference@8");
	MilesLastError = (LastErrorFn)GetProcAddress(mss, "_AIL_last_error@0");
	// all or nothing: a driver of ours that the game's release, reacquire or close did not reach would outlive it
	struct { const char *name; void *hook; void **real; } imports[] = {
		{ "_AIL_open_digital_driver@16", (void*)HookOpenDigitalDriver, (void**)&RealOpenDigitalDriver },
		{ "_AIL_close_digital_driver@4", (void*)HookCloseDigitalDriver, (void**)&RealCloseDigitalDriver },
		{ "_AIL_digital_handle_release@4", (void*)HookHandleRelease, (void**)&RealHandleRelease },
		{ "_AIL_digital_handle_reacquire@4", (void*)HookHandleReacquire, (void**)&RealHandleReacquire },
		{ "_AIL_open_stream@12", (void*)HookOpenStream, (void**)&RealOpenStream },
	};
	ULONG_PTR *slots[sizeof(imports) / sizeof(*imports)];
	for(int n = 0; n < (int)(sizeof(imports) / sizeof(*imports)); n++)
		if(!(slots[n] = ImportSlot("mss32.dll", imports[n].name))) { Log("the exe does not import %s: nothing to do", imports[n].name); return TRUE; }
	for(int n = 0; n < (int)(sizeof(imports) / sizeof(*imports)); n++) {
		*imports[n].real = (void*)*slots[n];	// what the slot holds: Miles, or another mod's hook, which still runs
		DWORD prot;
		VirtualProtect(slots[n], sizeof(*slots[n]), PAGE_READWRITE, &prot);
		*slots[n] = (ULONG_PTR)imports[n].hook;
		VirtualProtect(slots[n], sizeof(*slots[n]), prot, &prot);
	}
	Log("hooks in");

	BYTE *base = (BYTE*)GetModuleHandleA(nullptr);
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
	char v[16];
	for(const TestGame &t : testGames) if(t.entry == nt->OptionalHeader.AddressOfEntryPoint) testGame = &t;
	ULONG_PTR *peek = ImportSlot("user32.dll", "PeekMessageA");
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_TRACK", v, sizeof(v)) && testGame && peek) {
		DWORD prot;
		RealPeekMessage = (BOOL (WINAPI*)(LPMSG, HWND, UINT, UINT, UINT))*peek;
		VirtualProtect(peek, sizeof(*peek), PAGE_READWRITE, &prot);
		*peek = (ULONG_PTR)TestPeekMessage;
		VirtualProtect(peek, sizeof(*peek), prot, &prot);
		CloseHandle(CreateThread(nullptr, 0, TestThread, nullptr, 0, nullptr));
	}
	return TRUE;
}
