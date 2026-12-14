// musictrack.asi -- the game's music as a program of its own, so a recorder (OBS) can take it as a separate track.
//
// GTA III and Vice City play every sound through Miles (mss32.dll): one digital driver, on which the game opens its samples and its streams. The
// music is always a stream (radio, MP3 player, jingles, credits). This plugin opens a second Miles driver whose "sound card" is
// fakeds.cpp's: what Miles mixes into it goes to a shared memory ring, and GTAMusic.exe (beside the plugin, started by it) plays it
// on the default output. The plugin opens the music streams on that driver instead of the game's. Everything the game does to a
// stream afterwards (volume, pan, pause, seek on a radio retune, close) goes to the stream handle, which knows its own driver, so it
// behaves exactly as before; only the program it comes out of changes.
//
// Miles is hooked in the exe's import slots (found by name; the slot's value, Miles or another mod's hook, is chained to). The two
// options are rows of the game's own Audio Setup menu page (the 1.0 exes; see menu.cpp); they are kept in the game's user files
// folder, <Documents>\GTA3 User Files\musictrack.set or <Documents>\GTA Vice City User Files\musictrack.set.
#include <windows.h>
#include <mmsystem.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

typedef void *HDIG;
typedef void *HSTREAM;
typedef HDIG (WINAPI *OpenDigitalDriverFn)(unsigned rate, int bits, int chans, unsigned flags);
typedef void (WINAPI *CloseDigitalDriverFn)(HDIG dig);
typedef int (WINAPI *DigitalHandleFn)(HDIG dig);
typedef HSTREAM (WINAPI *OpenStreamFn)(HDIG dig, const char *name, int mem);
typedef int (WINAPI *WaveOutOpenFn)(HDIG *dig, void *waveOut, int device, void *format);
typedef int (WINAPI *SetPreferenceFn)(unsigned number, int value);
typedef char *(WINAPI *LastErrorFn)(void);

enum {
	DIG_USE_WAVEOUT = 15,	// Miles preference: drivers on waveOut instead of DirectSound
	DIG_DS_CREATION_HANDLER = 38,	// Miles preference: the function Miles calls instead of DirectSoundCreate
};

// fakeds.cpp
bool FakeDsInit(void);
void *MusicDevice(void);
bool HelperAlive(void);
void FakeDsHold(bool hold);
HRESULT WINAPI DsCreate(GUID *device, struct IDirectSound **out, IUnknown *outer);
// menu.cpp
void MenuInitIII(void);
void MenuTestIII(int step);
void MenuInitVC(void);
void MenuTestVC(int step);

// The 1.0 exes, told apart by their entry point. Others (other versions) still get the music on its own track and the settings file.
static const struct Game {
	DWORD entry;	// the exe's entry point (RVA)
	const char *name, *userFiles;
	void (*menuInit)(void), (*menuTest)(int step);
	// test only (the test switches below)
	uintptr_t foreground, state;	// ForegroundApp, gGameState
	uintptr_t playFrontEndTrack, dmAudio;	// cDMAudio::PlayFrontEndTrack(track, frontend), DMAudio
} games[] = {
	{ 0x1c1e70, "GTA III 1.0", "GTA3 User Files", MenuInitIII, MenuTestIII, 0x60f000, 0x8f5838, 0x57cc80, 0x95cdbe },
	{ 0x267bf0, "Vice City 1.0", "GTA Vice City User Files", MenuInitVC, MenuTestVC, 0x6d59fc, 0x9b5f08, 0x5f9910, 0xa10b8a },
};
static const Game *game;

static FILE *logFile;
static char setPath[MAX_PATH], pluginDir[MAX_PATH];

static OpenDigitalDriverFn RealOpenDigitalDriver;
static CloseDigitalDriverFn RealCloseDigitalDriver;
static DigitalHandleFn RealHandleRelease, RealHandleReacquire;
static OpenStreamFn RealOpenStream;
static WaveOutOpenFn MilesWaveOutOpen;
static SetPreferenceFn MilesSetPreference;
static LastErrorFn MilesLastError;

static HDIG gameDig, musicDig;

// the two menu options
int optSeparate = 1;	// the music on its own track
int optCutscenes = 0;	// a cutscene's soundtrack too (its dialogue is in the same file, so it goes with it)

void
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
ReadSettings(void)
{
	FILE *f = fopen(setPath, "r");
	if(!f) return;
	char line[64];
	while(fgets(line, sizeof(line), f)) {
		if(!strncmp(line, "separate=", 9)) optSeparate = atoi(line + 9) != 0;
		if(!strncmp(line, "cutscenes=", 10)) optCutscenes = atoi(line + 10) != 0;
	}
	fclose(f);
}

void
SaveSettings(void)
{
	FILE *f = fopen(setPath, "w");
	if(!f) { Log("could not write %s", setPath); return; }
	fprintf(f, "separate=%d\ncutscenes=%d\n", optSeparate, optCutscenes);
	fclose(f);
	Log("settings: music on its own track %d, cutscenes %d", optSeparate, optCutscenes);
}

// Which of the game's streamed files is music, from its path alone (one rule for both games; the names are the files of their stream
// tables, which the games open as AUDIO\<name>; compared without the extension, because Vice City's file callback turns a station's
// .ADF into .mp3 in the name it was given):
// - the radio stations: III's AUDIO\<station>.WAV, Vice City's AUDIO\<station>.ADF;
// - the MP3 player: any file not in an AUDIO folder (mp3\, and in Vice City the targets of the shortcuts in it);
// - the jingles: the mission passed tune MISCOM (III .WAV, Vice City .MP3), III's credits END.MP3, Vice City's end of game FINALE.MP3;
// - Vice City's interiors whose sound is their music: the Malibu club, the strip club, the mall, the hotel;
// - every other AUDIO\*.MP3 is a cutscene's soundtrack (with the cutscenes option), but for Vice City's street ambiences, police and
//   taxi radio and bridge announcements.
// The rest (the police scanner, the mission dialogue and phone calls, the WAV effects) stays on the game's output.
static bool
IsMusic(const char *path)
{
	static const char *const music[] = {
		"HEAD", "CLASS", "KJAH", "RISE", "LIPS", "GAME", "MSX", "FLASH", "CHAT", "END",	// III (and MISCOM)
		"WILD", "KCHAT", "FEVER", "VROCK", "VCPR", "ESPANT", "EMOTION", "WAVE", "MISCOM", "FINALE",	// Vice City (and FLASH)
		"MALIBU", "STRIP", "MALLAMB", "HOTEL" };
	static const char *const ambience[] = { "CITY", "WATER", "BEACHAMB", "HCITY", "HWATER", "HBEACH", "DIRTRING", "LAW4RIOT", "AMBSIL",
		"POLICE", "TAXI", "BCLOSED", "BOPEN" };
	const char *name = path;
	for(const char *c = path; *c; c++) if(*c == '\\' || *c == '/') name = c + 1;
	const char *dir = name > path ? name - 1 : name, *d = dir;
	while(d > path && d[-1] != '\\' && d[-1] != '/' && d[-1] != ':') d--;	// Vice City checks its CD's files as <drive>:AUDIO\<name>
	if(!(dir - d == 5 && !_strnicmp(d, "AUDIO", 5))) return true;
	const char *dot = strrchr(name, '.');
	size_t n = dot ? (size_t)(dot - name) : strlen(name);
	for(const char *s : music) if(strlen(s) == n && !_strnicmp(name, s, n)) return true;
	for(const char *s : ambience) if(strlen(s) == n && !_strnicmp(name, s, n)) return false;
	return dot && !_stricmp(dot, ".MP3") && optCutscenes;
}

// GTAMusic.exe, in a job that ends it with the game
static void
StartHelper(void)
{
	char exe[MAX_PATH], cmd[MAX_PATH + 32];
	snprintf(exe, sizeof(exe), "%s\\GTAMusic.exe", pluginDir);
	snprintf(cmd, sizeof(cmd), "\"%s\" %lu", exe, GetCurrentProcessId());
	HANDLE job = CreateJobObjectA(nullptr, nullptr);	// kept open: it closes with the game, and the helper with it
	if(job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
		limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
	}
	STARTUPINFOA si = { sizeof(si) };
	PROCESS_INFORMATION pi;
	if(!CreateProcessA(exe, cmd, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, pluginDir, &si, &pi)) {
		Log("could not start %s (%lu): the music stays in the game", exe, GetLastError());
		return;
	}
	if(job && !AssignProcessToJobObject(job, pi.hProcess)) Log("the helper is not in a job (%lu): it ends on its own with the game", GetLastError());
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	Log("helper started: %s", cmd);
}

static void
OpenMusicDriver(unsigned rate, int bits, int chans)
{
	if(!MilesWaveOutOpen) { Log("this mss32.dll has no AIL_waveOutOpen: the music stays in the game"); return; }
	PCMWAVEFORMAT fmt = {};
	fmt.wf.wFormatTag = WAVE_FORMAT_PCM;
	fmt.wf.nChannels = (WORD)chans;
	fmt.wf.nSamplesPerSec = rate;
	fmt.wf.nBlockAlign = (WORD)(chans * bits / 8);
	fmt.wf.nAvgBytesPerSec = rate * fmt.wf.nBlockAlign;
	fmt.wBitsPerSample = (WORD)bits;
	int err = MilesWaveOutOpen(&musicDig, nullptr, (int)(INT_PTR)MusicDevice(), &fmt);
	if(err || !musicDig) {
		Log("could not open the music driver (%d: %s): the music stays in the game", err, MilesLastError ? MilesLastError() : "");
		musicDig = nullptr;
		return;
	}
	Log("music driver open: %u Hz, %d bit, %d channels", rate, bits, chans);
	StartHelper();
}

static HDIG WINAPI
HookOpenDigitalDriver(unsigned rate, int bits, int chans, unsigned flags)
{
	// the music driver needs Miles on DirectSound (one setting for all of Miles), and its DirectSound is ours
	bool ds = false;
	if(!gameDig && MilesSetPreference) {
		int waveOut = MilesSetPreference(DIG_USE_WAVEOUT, 0);	// read it: set, then put back as it was
		MilesSetPreference(DIG_USE_WAVEOUT, waveOut);
		if(waveOut) Log("Miles is on waveOut: the music stays in the game");
		else {
			MilesSetPreference(DIG_DS_CREATION_HANDLER, (int)(INT_PTR)DsCreate);
			ds = true;
		}
	}
	HDIG dig = RealOpenDigitalDriver(rate, bits, chans, flags);
	Log("game driver open: %p (%u Hz, %d bit, %d channels)", dig, rate, bits, chans);
	if(dig && !gameDig) {
		gameDig = dig;
		if(ds) OpenMusicDriver(rate, bits, chans);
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

// the game lets its driver go when its window loses focus and takes it back after: the music stands still meanwhile (FakeDsHold;
// the music driver itself is kept, because Miles would take its DirectSound back from the real sound card)
static int WINAPI
HookHandleRelease(HDIG dig)
{
	if(dig == gameDig && musicDig) { FakeDsHold(true); Log("game driver released (window lost focus): music held"); }
	return RealHandleRelease(dig);
}

static int WINAPI
HookHandleReacquire(HDIG dig)
{
	if(dig == gameDig && musicDig) { FakeDsHold(false); Log("game driver taken back: music goes on"); }
	return RealHandleReacquire(dig);
}

static HSTREAM WINAPI
HookOpenStream(HDIG dig, const char *name, int mem)
{
	if(dig == gameDig && musicDig && optSeparate && name && IsMusic(name)) {
		if(!HelperAlive()) Log("music: %s in the game (the helper is not running)", name);
		else {
			HSTREAM s = RealOpenStream(musicDig, name, mem);
			if(s) { Log("music: %s", name); return s; }
			Log("music: %s did not open on the music driver, in the game", name);
		}
	}
	if(dig == gameDig && name) Log("stream: %s (the game's)", name);
	return RealOpenStream(dig, name, mem);
}

// The exe's import slot of `dll`'s `name`, null if it does not import it.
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

// Test only (the 1.0 exes): a run on Xvfb with no input. The game is kept "in the foreground" (it stops while its window has no
// focus) and its logo and intro films end as on a key press. MUSICTRACK_TEST_TRACK=<stream>: after MUSICTRACK_TEST_DELAY seconds
// (default 20) it plays that stream of its table as the audio menu's preview does (0-8: a station), so there is music to
// route.
// MUSICTRACK_TEST_MENU=1: at the same time the Audio Setup page opens on the first of the plugin's rows, and every 5 s after that
// a step of menu.cpp's MenuTest runs. The game's code is called from its own thread, in its PeekMessageA call.
static volatile LONG testPlay = -1, testMenu = -1, testRelease = -1;
static int WINAPI HookHandleRelease(HDIG dig);
static int WINAPI HookHandleReacquire(HDIG dig);
static BOOL (WINAPI *RealPeekMessage)(LPMSG, HWND, UINT, UINT, UINT);
static BOOL WINAPI
TestPeekMessage(LPMSG msg, HWND wnd, UINT first, UINT last, UINT remove)
{
	LONG track = InterlockedExchange(&testPlay, -1), menu = InterlockedExchange(&testMenu, -1);
	if(track >= 0) {
		Log("test: playing stream %d", (int)track);
		typedef void (__fastcall *PlayFrontEndTrackFn)(void *self, void *, unsigned track, int frontend);
		((PlayFrontEndTrackFn)game->playFrontEndTrack)((void*)game->dmAudio, nullptr, (unsigned)track, 1);
	}
	if(menu >= 0) game->menuTest(menu);
	LONG rel = InterlockedExchange(&testRelease, -1);
	if(rel == 0) Log("test: release %d", HookHandleRelease(gameDig));
	if(rel == 1) Log("test: reacquire %d", HookHandleReacquire(gameDig));
	return RealPeekMessage(msg, wnd, first, last, remove);
}

static DWORD WINAPI
TestThread(LPVOID)
{
	char v[16];
	int track = -1, delay = 20, menu = 0, release = 0;
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_DELAY", v, sizeof(v))) delay = atoi(v);
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_TRACK", v, sizeof(v))) track = atoi(v);
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_MENU", v, sizeof(v))) menu = atoi(v);
	if(GetEnvironmentVariableA("MUSICTRACK_TEST_RELEASE", v, sizeof(v))) release = atoi(v);
	volatile int *foreground = (int*)game->foreground, *state = (int*)game->state;
	for(DWORD start = GetTickCount(), step = 0;; Sleep(20)) {
		*foreground = 1;
		int s = *state;
		if(s == 2 || s == 4) InterlockedCompareExchange((volatile LONG*)state, s + 1, s);	// the two film states
		if(GetTickCount() - start >= (DWORD)delay * 1000 + step * 5000) {
			if(step == 0 && track >= 0) InterlockedExchange(&testPlay, track);
			if(menu && step < 8) InterlockedExchange(&testMenu, step);
			if(release && step >= 2 && step < 2 + 2 * release) InterlockedExchange(&testRelease, step % 2);	// release, reacquire, ...
			step++;
		}
	}
}

BOOL WINAPI
DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
	if(reason != DLL_PROCESS_ATTACH) return TRUE;
	GetModuleFileNameA(self, pluginDir, sizeof(pluginDir));
	char *slash = strrchr(pluginDir, '\\');
	if(slash) *slash = 0;
	char path[MAX_PATH];
	GetModuleFileNameA(nullptr, path, sizeof(path));	// the log beside the exe
	slash = strrchr(path, '\\');
	strcpy(slash ? slash + 1 : path, "musictrack.log");
	logFile = fopen(path, "w");
	BYTE *base = (BYTE*)GetModuleHandleA(nullptr);
	IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
	for(const Game &g : games) if(g.entry == nt->OptionalHeader.AddressOfEntryPoint) game = &g;
	// the settings in the game's own user files folder (another version: Vice City's if there is an AUDIO\WILD.ADF, else III's)
	const char *userFiles = game ? game->userFiles : GetFileAttributesA("AUDIO\\WILD.ADF") != INVALID_FILE_ATTRIBUTES ?
		"GTA Vice City User Files" : "GTA3 User Files";
	if(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, path) == S_OK) {
		strncat(path, "\\", sizeof(path) - strlen(path) - 1);
		strncat(path, userFiles, sizeof(path) - strlen(path) - 1);
		CreateDirectoryA(path, nullptr);
		snprintf(setPath, sizeof(setPath), "%s\\musictrack.set", path);
	}
	else snprintf(setPath, sizeof(setPath), "%s\\musictrack.set", pluginDir);
	ReadSettings();
	Log("loaded in %s: music on its own track %d, cutscenes %d (%s)", game ? game->name : "an exe of another version", optSeparate,
		optCutscenes, setPath);

	HMODULE mss = GetModuleHandleA("mss32.dll");
	if(!mss) { Log("the game has no mss32.dll loaded: nothing to do"); return TRUE; }
	if(!FakeDsInit()) { Log("no shared memory for the helper: nothing to do"); return TRUE; }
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

	if(!game) { Log("not a 1.0 exe: no menu rows (the settings file still counts)"); return TRUE; }
	game->menuInit();
	char v[16];
	ULONG_PTR *peek = ImportSlot("user32.dll", "PeekMessageA");
	if((GetEnvironmentVariableA("MUSICTRACK_TEST_TRACK", v, sizeof(v)) || GetEnvironmentVariableA("MUSICTRACK_TEST_MENU", v, sizeof(v))) && peek) {
		DWORD prot;
		RealPeekMessage = (BOOL (WINAPI*)(LPMSG, HWND, UINT, UINT, UINT))*peek;
		VirtualProtect(peek, sizeof(*peek), PAGE_READWRITE, &prot);
		*peek = (ULONG_PTR)TestPeekMessage;
		VirtualProtect(peek, sizeof(*peek), prot, &prot);
		CloseHandle(CreateThread(nullptr, 0, TestThread, nullptr, 0, nullptr));
	}
	return TRUE;
}
