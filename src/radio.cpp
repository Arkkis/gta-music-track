// radio.cpp -- internet radio: the stations of musictrack-radio.txt (beside the plugin) as extra stations of the game's own radio.
//
// The game never touches the network: while one of these stations is on, the plugin silences the game's radio and tells the helper
// (GTAMusic.exe) through the shared block (ring.h's `net`) which address to play and how loud; the helper fetches the stream, decodes
// it and plays it, so it is on the music track like the game's own music. Each frame the plugin writes a beat; when the game
// stops (alt-tab, a hang) the beat goes old and the helper goes quiet.
//
// The file: one station per line, `Name | URL`; `#` starts a comment, blank lines are skipped, UTF-8. No file: no extra stations.
//
// GTA III 1.0: the stations come after the game's last (Head Radio .. Chatterbox, the MP3 player when it has songs), before radio off.
// The vehicle's station stays "radio off" while one of them is on; the plugin keeps which one, and for which vehicle. Hooks (calls
// in the exe, chained to whatever was there): the retune (GetNextCarTuning), the station name on the screen (DisplayRadioStationName,
// whose text comes through the CText::Get hook of menu.cpp), the radio-off ambience (ServiceAmbience, silenced while a station is
// on) and the music's frame (cMusicManager::Service), which tells the helper what to do.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "ring.h"

void Log(const char *fmt, ...);
const char *PluginDir(void);
MusicRing *MusicRingPtr(void);
extern int optRadio;

struct Station {
	char name[64];	// as in the file (UTF-8), for the log
	wchar_t label[40];	// as the game shows it: upper case, letters the game's font has
	char url[1024];
};
static Station *stations;
static int stationCount;

static char *
Trim(char *s)
{
	while(*s == ' ' || *s == '\t') s++;
	char *e = s + strlen(s);
	while(e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
	return s;
}

// The game's font: upper case ASCII; accented letters as their plain letter
static void
Label(const char *utf8, wchar_t *out, int size)
{
	wchar_t w[64];
	if(!MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, 64)) wcscpy(w, L"?");
	static const wchar_t from[] = L"àáâãäåÀÁÂÃÄÅçÇèéêëÈÉÊËìíîïÌÍÎÏñÑòóôõöøÒÓÔÕÖØùúûüÙÚÛÜýÿÝ";
	static const char to[] = "AAAAAAAAAAAACCEEEEEEEEIIIIIIIINNOOOOOOOOOOOOUUUUUUUUYYY";
	int n = 0;
	for(wchar_t *c = w; *c && n < size - 1; c++) {
		wchar_t ch = *c;
		if(ch < 128) ch = (ch >= 'a' && ch <= 'z') ? ch - 32 : ch;
		else if(const wchar_t *f = wcschr(from, ch)) ch = to[f - from];
		else ch = '?';
		out[n++] = ch;
	}
	out[n] = 0;
}

void
RadioLoad(void)
{
	char path[MAX_PATH];
	snprintf(path, sizeof(path), "%s\\musictrack-radio.txt", PluginDir());
	FILE *f = fopen(path, "rb");
	if(!f) { Log("radio: no %s: no internet stations", path); return; }
	char line[2048];
	for(int at = 1; fgets(line, sizeof(line), f); at++) {
		char *s = line;
		if(at == 1 && !strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
		s = Trim(s);
		if(!*s || *s == '#') continue;
		char *bar = strchr(s, '|');
		if(!bar) { Log("radio: line %d has no '|' (Name | URL): skipped", at); continue; }
		*bar = 0;
		char *name = Trim(s), *url = Trim(bar + 1);
		if(!*name || (_strnicmp(url, "http://", 7) && _strnicmp(url, "https://", 8)) || strlen(url) >= sizeof(stations->url)) {
			Log("radio: line %d is not Name | http(s)://...: skipped", at);
			continue;
		}
		Station *more = (Station *)realloc(stations, (stationCount + 1) * sizeof(Station));
		if(!more) break;
		stations = more;
		Station &st = stations[stationCount++];
		snprintf(st.name, sizeof(st.name), "%s", name);
		strcpy(st.url, url);
		Label(st.name, st.label, sizeof(st.label) / sizeof(*st.label));
	}
	fclose(f);
	Log("radio: %d internet station%s in %s", stationCount, stationCount == 1 ? "" : "s", path);
}

int RadioCount(void) { return optRadio ? stationCount : 0; }

// The helper: station `sel` (-1: none) at `volume` (0..1000). Every frame, from the game's thread: no waiting here.
void
RadioOutput(int sel, int volume)
{
	MusicRing *r = MusicRingPtr();
	if(!r) return;
	static int urlOf = -1, playing = -1;
	if(sel >= stationCount) sel = -1;
	if(sel >= 0 && sel != urlOf) {
		strcpy(r->net.url, stations[sel].url);
		InterlockedIncrement(&r->net.seq);
		urlOf = sel;
	}
	r->net.volume = volume < 0 ? 0 : volume > 1000 ? 1000 : volume;
	r->net.play = sel >= 0;
	r->net.beat = GetTickCount();
	if(sel != playing) {
		if(sel >= 0) Log("radio: on: %s (%s)", stations[sel].name, stations[sel].url);
		else Log("radio: off");
		playing = sel;
	}
	static LONG state = NETSTATE_IDLE;
	if(r->net.state != state) {
		static const char *names[] = { "idle", "connecting", "playing", "lost the stream, retrying", "the stream is not MP3" };
		state = r->net.state;
		if(state >= 0 && state < (LONG)(sizeof(names) / sizeof(*names))) Log("radio: helper: %s", names[state]);
	}
}

// CText::Get, through menu.cpp's hook: the station name while the game draws one of ours (as its first station's)
static int textStation = -1;
wchar_t *
RadioText(const char *key)
{
	if(textStation < 0 || textStation >= stationCount || !key || strcmp(key, "FEA_FM0")) return nullptr;
	return stations[textStation].label;
}

static uintptr_t RelTarget(uintptr_t at) { return at + 5 + *(int *)(at + 1); }
static void
Call(uintptr_t at, const void *to)
{
	DWORD prot;
	VirtualProtect((void *)at, 5, PAGE_EXECUTE_READWRITE, &prot);
	*(int *)(at + 1) = (int)((uintptr_t)to - at - 5);
	VirtualProtect((void *)at, 5, prot, &prot);
	FlushInstructionCache(GetCurrentProcess(), (void *)at, 5);
}

// ---- III 1.0
namespace iii {
enum : uintptr_t {
	ADDR_MusicManager = 0x8F3964,	// cMusicManager: +2 music mode (1 game), +3 next track
	ADDR_SampleManager = 0x7341E0,	// cSampleManager: +1 music volume, +3 music fade (0..127)
	ADDR_NumRetunePresses = 0x650B80,
	ADDR_UserPause = 0x95CD7C, ADDR_CodePause = 0x95CDB1,	// CTimer
	FN_FindPlayerVehicle = 0x4A10C0,
	FN_IsMP3RadioChannelAvailable = 0x566490,	// cSampleManager
	FN_IsStreamPlaying = 0x568290, FN_StopStreamedFile = 0x5680E0,	// cSampleManager(stream)
	SITE_Service = 0x57A2FA,	// cAudioManager::Service's call of cMusicManager::Service
	SITE_GetNextCarTuning = 0x57D899,	// in cMusicManager::ServiceGameMode
	SITE_ServiceAmbience = 0x57DC95,	// in cMusicManager::ServiceGameMode
	SITE_DisplayRadioStationName = 0x48E400,	// in the HUD's drawing
};
enum { POLICE = 10, OFF = 11, AMBIENT_WATER = 12, vehStation = 0x229, firstNet = 100 };

typedef void (__thiscall *VoidFn)(void *);
typedef BYTE (__thiscall *TuneFn)(void *);
static VoidFn realService, realAmbience, realDisplay;
static TuneFn realNext;
static int netSel = -1;	// our station on, or -1
static BYTE *netVeh;	// in this vehicle

static int &Presses(void) { return *(int *)ADDR_NumRetunePresses; }
static BYTE *PlayerVehicle(void) { return ((BYTE *(__cdecl *)(void))FN_FindPlayerVehicle)(); }
static bool Mp3(void) { return ((bool (__thiscall *)(void *))FN_IsMP3RadioChannelAvailable)((void *)ADDR_SampleManager); }

// one of ours on, in the player's vehicle
static bool
NetActive(void)
{
	if(netSel < 0 || netSel >= RadioCount()) return false;
	BYTE *v = PlayerVehicle();
	return v && v == netVeh && v[vehStation] == OFF;
}

// the retune: the presses one at a time; ours come after the game's last station, before radio off
static BYTE __fastcall
NextTuningHook(void *mm, void *)
{
	int n = RadioCount(), presses = Presses();
	BYTE *v = PlayerVehicle();
	if(!v || !n || presses <= 0) return realNext(mm);
	if(netSel >= 0 && (v != netVeh || netSel >= n)) netSel = -1;
	for(int p = 0; p < presses; p++) {
		if(netSel >= 0) {
			if(++netSel >= n) netSel = -1;	// past our last: radio off, which the vehicle already is
			v[vehStation] = OFF;
			continue;
		}
		BYTE before = v[vehStation];
		Presses() = 1;
		BYTE after = realNext(mm);
		if(before != OFF && after == OFF) { netSel = 0; netVeh = v; }
	}
	Presses() = 0;
	if(netSel >= 0) v[vehStation] = OFF;
	return v[vehStation];
}

// radio off's ambience: none while ours is on (a game station still playing is stopped as when one goes off)
static void __fastcall
AmbienceHook(void *mm, void *)
{
	BYTE *m = (BYTE *)mm;
	if(!NetActive() || m[3] < OFF) { realAmbience(mm); return; }
	void *sm = (void *)ADDR_SampleManager;
	if(((bool (__thiscall *)(void *, int))FN_IsStreamPlaying)(sm, 0)) ((void (__thiscall *)(void *, int))FN_StopStreamedFile)(sm, 0);
	m[3] = OFF;
}

// the station name on the screen: where the presses lead, ours included; the game draws it as one of its own
static void __fastcall
DisplayHook(void *mm, void *)
{
	BYTE *m = (BYTE *)mm;
	int n = RadioCount(), presses = Presses();
	bool net = NetActive();
	int s = net ? firstNet + netSel : m[3] == AMBIENT_WATER ? OFF : m[3];
	if(!n || (!net && !presses) || (s > OFF && s < firstNet) || s == POLICE) { realDisplay(mm); return; }
	int last = Mp3() ? 9 : 8;
	for(int p = 0; p < presses; p++)
		s = s >= firstNet ? (s + 1 - firstNet < n ? s + 1 : OFF) : s == OFF ? 0 : s == last ? firstNet : s + 1;
	BYTE track = m[3];
	m[3] = s >= firstNet ? 0 : (BYTE)s;
	textStation = s >= firstNet ? s - firstNet : -1;
	Presses() = 0;
	realDisplay(mm);
	Presses() = presses;
	m[3] = track;
	textStation = -1;
}

// the music's frame: what the helper plays
static void __fastcall
ServiceHook(void *mm, void *)
{
	realService(mm);
	BYTE *v = PlayerVehicle();
	if(netSel >= 0 && v && v != netVeh) netSel = -1;	// another vehicle: its own station
	BYTE *m = (BYTE *)mm, *sm = (BYTE *)ADDR_SampleManager;
	bool on = m[0] && !m[1] && m[2] == 1 && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause && NetActive();
	RadioOutput(on ? netSel : -1, sm[1] * sm[3] * 1000 / (127 * 127));
}
}

// from menu.cpp once its CText::Get hook is in (the station names need it)
void
RadioInitIII(void)
{
	using namespace iii;
	if(!stationCount) return;
	const uintptr_t sites[] = { SITE_Service, SITE_GetNextCarTuning, SITE_ServiceAmbience, SITE_DisplayRadioStationName };
	for(uintptr_t at : sites)
		if(*(BYTE *)at != 0xE8) { Log("radio: the exe is not the original's at %08x (another mod): no internet stations", (unsigned)at); return; }
	realService = (VoidFn)RelTarget(SITE_Service);
	realNext = (TuneFn)RelTarget(SITE_GetNextCarTuning);
	realAmbience = (VoidFn)RelTarget(SITE_ServiceAmbience);
	realDisplay = (VoidFn)RelTarget(SITE_DisplayRadioStationName);
	Call(SITE_Service, (void *)ServiceHook);
	Call(SITE_GetNextCarTuning, (void *)NextTuningHook);
	Call(SITE_ServiceAmbience, (void *)AmbienceHook);
	Call(SITE_DisplayRadioStationName, (void *)DisplayHook);
	Log("radio: internet stations after the game's own in the car radio");
}
