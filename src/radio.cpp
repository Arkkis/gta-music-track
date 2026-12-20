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
#include <stdint.h>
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

// coop.cpp's names for a station across the two players' lists: its address' FNV-1a (never 0: 0 is none)
uint32_t
RadioHash(int sel)
{
	if(sel < 0 || sel >= stationCount) return 0;
	uint32_t h = 2166136261u;
	for(const char *c = stations[sel].url; *c; c++) h = (h ^ (BYTE)*c) * 16777619u;
	return h ? h : 1;
}
int
RadioByHash(uint32_t hash)
{
	for(int i = 0; hash && i < RadioCount(); i++)
		if(RadioHash(i) == hash) return i;
	return -1;
}
int CoopRadioFrame(int sel, const float *pos, bool passenger);
bool CoopLinked(void);

static int urlOf = -1;	// the station the helper was last told the address of

// The helper: station `sel` (-1: none) at `volume` (0..1000). Every frame, from the game's thread: no waiting here.
void
RadioOutput(int sel, int volume)
{
	MusicRing *r = MusicRingPtr();
	if(!r) return;
	static int playing = -1;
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

// CdStreamSync's wait (III and VC 1.0 alike): the game's own race, which hung VC's new game. The main thread sees the channel still
// reading (nSectorsToRead, +4), the streaming thread then finishes it and, the channel not yet locked (bLocked, +0xD), signals no one;
// the main thread locks it and waits for that signal forever. In place of the wait's `call [WaitForSingleObject]` (ebx: the channel):
// wait in short steps while the channel reads; once it is done unsignalled, let the streaming thread finish its round (bReading, +0xE,
// it clears after its signal) and take any signal it gave late, so the next wait is not let through early.
extern "C" DWORD __cdecl
CdWait(HANDLE done, BYTE *ch)
{
	for(;;) {
		if(*(volatile int *)(ch + 4) == 0) {
			for(int i = 0; i < 200 && *(volatile BYTE *)(ch + 0xE); i++) Sleep(0);
			WaitForSingleObject(done, 0);
			return WAIT_OBJECT_0;
		}
		DWORD r = WaitForSingleObject(done, 10);
		if(r != WAIT_TIMEOUT) return r;
	}
}
extern "C" __declspec(naked) void
CdWaitThunk(void)
{
	__asm {
		push ebx
		push dword ptr [esp + 8]
		call CdWait
		add esp, 8
		ret 8
	}
}
static void
CdFix(uintptr_t at, uintptr_t slot)
{
	BYTE *b = (BYTE *)at;
	if(b[0] != 0xFF || b[1] != 0x15 || *(uintptr_t *)(b + 2) != slot || b[-3] != 0x6A || b[-2] != 0xFF || b[-1] != 0x50) {
		Log("cdstream: the exe is not the original's at %08x (another mod): its wait left as it is", (unsigned)at);
		return;
	}
	DWORD prot;
	VirtualProtect(b, 6, PAGE_EXECUTE_READWRITE, &prot);
	b[0] = 0xE8;
	*(int *)(b + 1) = (int)((uintptr_t)CdWaitThunk - at - 5);
	b[5] = 0x90;
	VirtualProtect(b, 6, prot, &prot);
	FlushInstructionCache(GetCurrentProcess(), b, 6);
	Log("cdstream: CdStreamSync's wait made safe (the game's own hang on loads)");
}

// The game's radio level (0..1) without its slider: down when it ducks for speech, back up in steps after
static float
Duck(float level, float target)
{
	static int hold;
	if(target < level) { hold = 20; level -= 0.1f; return level < target ? target : level; }
	if(hold > 0) { hold--; return level; }
	level += 0.04f;
	return level > target ? target : level;
}

// A new game, a load, a quit to the menu: the game's clock jumps. Our station and its vehicle are the old game's (a vehicle at the
// same address in the new one is not it).
static bool
NewGame(DWORD ms)
{
	static DWORD last;
	bool jump = last && (ms < last || ms - last > 5000);
	last = ms;
	return jump;
}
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
	ADDR_UserPause = 0x95CD7C, ADDR_CodePause = 0x95CDB1, ADDR_TimeMs = 0x885B48,	// CTimer
	ADDR_MissionAudioPlaying = 0x885AAD,	// AudioManager's mission audio's play status (1 playing): the music ducks to 25 %
	SITE_CdWait = 0x40604A, SLOT_WaitForSingleObject = 0x61D418,	// CdStreamSync's wait
	FN_FindPlayerVehicle = 0x4A10C0, FN_FindPlayerPed = 0x4A1150,
	FN_IsMP3RadioChannelAvailable = 0x566490,	// cSampleManager
	FN_IsStreamPlaying = 0x568290, FN_StopStreamedFile = 0x5680E0,	// cSampleManager(stream)
	FN_RadioShown = 0x57E4B0,	// cMusicManager: whether the station name may show (a player in a vehicle with a radio)
	ADDR_MenuOn = 0x6FAD68, ADDR_Cutscene = 0x95CD5B,	// the game's other reasons for no station name
	ADDR_NameShown = 0x650B9C, ADDR_NameFrames = 0x650BA1,	// the name DisplayRadioStationName shows, and for how many more frames
	ADDR_PressWrap = 0x57D768,	// ServiceGameMode's `cmp gNumRetunePresses, 11` (with the MP3 player): the 11
	ADDR_ScreenW = 0x8F436C, ADDR_ScreenH = 0x8F4370,	// RsGlobal
	ADDR_TheText = 0x941520, FN_CText_Get = 0x52C5A0,
	FN_Font_SetScale = 0x501B80, FN_Font_SetColor = 0x501BD0, FN_Font_SetJustifyOff = 0x501C80, FN_Font_SetCentreOn = 0x501C90,
	FN_Font_SetCentreSize = 0x501CD0, FN_Font_SetBackgroundOff = 0x501CF0, FN_Font_SetPropOn = 0x501DA0, FN_Font_SetFontStyle = 0x501DB0,
	FN_Font_PrintString = 0x500F50, FN_Font_DrawFonts = 0x501B50,	// CFont
	FN_DrawRect = 0x51F970,	// CSprite2d::DrawRect(CRect const &, CRGBA const &)
	FN_GetPad = 0x492F60, ADDR_RetuneDelay = 0x650B84,
	ADDR_NewMouse = 0x8809F0,	// CPad::NewMouseControllerState: buttons (left, right, middle, wheel up, wheel down, ...), +8 x, +12 y
	ADDR_MouseMenu = 0x8F5AE9, ADDR_MouseInvertX = 0x95CC8C, ADDR_MouseInvertY = 0x95CC8D,	// what UpdateMouse flips the counts by
	SITE_ChangeStationJustDown = 0x57D700,	// cMusicManager::ServiceGameMode's call of CPad::ChangeStationJustDown
	SITE_UpdateMouse = 0x49272F,
	SITE_UpdatePad = 0x492775,	// CPad::UpdatePads's call of pad 0's Update (the keyboard and the controller into its NewState)	// CPad::UpdatePads's call of pad 0's UpdateMouse (before the mouse affects the pad)
	SITE_Service = 0x57A2FA,	// cAudioManager::Service's call of cMusicManager::Service
	SITE_GetNextCarTuning = 0x57D899,	// in cMusicManager::ServiceGameMode
	SITE_ServiceAmbience = 0x57DC95,	// in cMusicManager::ServiceGameMode
	SITE_DisplayRadioStationName = 0x48E400,	// in the HUD's drawing
};
enum { POLICE = 10, OFF = 11, AMBIENT_WATER = 12, vehStation = 0x229, vehDriver = 0x1A4, firstNet = 100 };

typedef void (__thiscall *VoidFn)(void *);
typedef BYTE (__thiscall *TuneFn)(void *);
static VoidFn realService, realAmbience, realDisplay;
static TuneFn realNext;
static int netSel = -1;	// our station on, or -1
static BYTE *netVeh;	// in this vehicle
static int peerSel = -1;	// the co-op driver's station, which we hear as the passenger (coop.cpp), or -1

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
	if(!(NetActive() || peerSel >= 0) || m[3] < OFF) { realAmbience(mm); return; }
	void *sm = (void *)ADDR_SampleManager;
	if(((bool (__thiscall *)(void *, int))FN_IsStreamPlaying)(sm, 0)) ((void (__thiscall *)(void *, int))FN_StopStreamedFile)(sm, 0);
	m[3] = OFF;
}

static bool wrapOk;	// ADDR_PressWrap the original's, and writable
static bool SelAllowed(void *mm);
static bool ControlsOff(BYTE *pad) { return pad[0xDF] != 0; }
enum { PAD_MODE = 0xD4, PAD_JOY = 0x7E };
#include "radio_sel.inc"

// whether the selector may be up: a player in a vehicle with a radio, not the police's, no pause, menu or cutscene
static bool
SelAllowed(void *mm)
{
	BYTE *v = PlayerVehicle();
	if(v && CoopLinked() && *(BYTE **)(v + vehDriver) != ((BYTE *(__cdecl *)(void))FN_FindPlayerPed)()) return false;	// the driver's radio
	return v && DialAt(v) >= 0 && ((BYTE *)mm)[3] != POLICE && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause &&
		!*(BYTE *)ADDR_MenuOn && *(BYTE *)ADDR_Cutscene != 1 && ((bool (__thiscall *)(void *))FN_RadioShown)(mm);
}

// the station name on the screen: the selector while it is open; else where the presses lead, ours included, the game drawing it as
// one of its own
static void __fastcall
DisplayHook(void *mm, void *)
{
	BYTE *m = (BYTE *)mm;
	if(selOpen) {
		if(SelAllowed(mm)) DrawSelector();
		return;
	}
	int n = RadioCount(), presses = Presses(), last = DialLast();
	int own = NetActive() ? netSel : peerSel;	// a co-op passenger: the driver's station's name
	bool net = own >= 0;
	int s = net ? firstNet + own : m[3] == AMBIENT_WATER ? OFF : m[3];
	if(!n || (!net && !presses) || (s > OFF && s < firstNet) || s == POLICE) { realDisplay(mm); return; }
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

// the music's frame: what the helper plays. A station taps only pass over is not fetched: one of ours starts once the radio key has
// rested HOLD_MS (the game applies the taps half a second after the last one anyway); a pick starts at once.
static void __fastcall
ServiceHook(void *mm, void *)
{
	if(wrapOk) *(BYTE *)ADDR_PressWrap = RadioCount() ? 0x7F : 0x0B;	// with ours the dial is longer than 11: no wrapping of the presses
	SelFrame(mm);
	int before = Presses();
	realService(mm);
	DWORD now = GetTickCount();
	if(Presses() > before) lastPressAt = now ? now : 1;
	if(NewGame(*(DWORD *)ADDR_TimeMs)) { netSel = -1; netVeh = nullptr; }
	BYTE *v = PlayerVehicle();
	if(netSel >= 0 && v && v != netVeh) netSel = -1;	// another vehicle: its own station
	BYTE *ped = ((BYTE *(__cdecl *)(void))FN_FindPlayerPed)();
	bool driver = v && ped && *(BYTE **)(v + vehDriver) == ped;
	if(v && !driver && CoopLinked()) netSel = -1;	// a co-op passenger: the driver's station
	peerSel = CoopRadioFrame(driver && NetActive() ? netSel : -1, v ? (float *)(v + 0x34) : nullptr,
		v && ped && !driver && v[vehStation] == OFF);
	BYTE *m = (BYTE *)mm, *sm = (BYTE *)ADDR_SampleManager;
	bool on = m[0] && !m[1] && m[2] == 1 && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause && (NetActive() || peerSel >= 0);
	int sel = !on ? -1 : NetActive() ? netSel : peerSel;
	if(sel >= 0 && sel != urlOf && lastPressAt && now - lastPressAt < HOLD_MS) sel = -1;	// still tapping through
	static float duck = 1;
	duck = Duck(duck, *(BYTE *)ADDR_MissionAudioPlaying == 1 ? 0.25f : 1.0f);
	RadioOutput(sel, (int)(sm[1] * sm[3] * 1000 / (127 * 127) * duck));
}
}

// from menu.cpp once its CText::Get hook is in (the station names need it)
void
RadioInitIII(void)
{
	using namespace iii;
	CdFix(SITE_CdWait, SLOT_WaitForSingleObject);
	if(!stationCount) return;
	const uintptr_t sites[] = { SITE_Service, SITE_GetNextCarTuning, SITE_ServiceAmbience, SITE_DisplayRadioStationName,
		SITE_ChangeStationJustDown, SITE_UpdateMouse, SITE_UpdatePad };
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
	realUpdateMouse = (VoidFn)RelTarget(SITE_UpdateMouse);
	Call(SITE_ChangeStationJustDown, (void *)ChangeStationHook);
	Call(SITE_UpdateMouse, (void *)UpdateMouseHook);
	realUpdatePad = (UpdateFn)RelTarget(SITE_UpdatePad);
	Call(SITE_UpdatePad, (void *)UpdatePadHook);
	DWORD prot;
	wrapOk = *(BYTE *)ADDR_PressWrap == 0x0B && VirtualProtect((void *)ADDR_PressWrap, 1, PAGE_EXECUTE_READWRITE, &prot);
	Log("radio: internet stations after the game's own in the car radio; the radio key held: the station selector");
}

// ---- Vice City 1.0
// As III, but: the dial's last game station is the MP3 player (9) when it has songs, radio off is 10; ServiceGameMode itself works out
// where the pending presses lead (for the radio's on and off clicks, skipping an empty MP3 player by adding a press), which a thunk in
// place of its IsMP3RadioChannelAvailable call answers from the longer dial; radio off's ambience while ours is on is the game's silent one
// (AMBSIL), and the name on the screen is drawn by DisplayRadioStationName as in III.
extern "C" unsigned long long VcRetuneTarget(int station);
extern "C" __declspec(naked) void
VcRetuneThunk(void)
{
	__asm {
		push ebx
		call VcRetuneTarget
		add esp, 4
		mov ebx, eax
		mov al, dl
		ret
	}
}

namespace vc {
enum : uintptr_t {
	ADDR_MusicManager = 0x980038,	// cMusicManager: +0 initialised, +1 disabled, +0x3984 frontend track, +0x398D mode (1 game)
	ADDR_SampleManager = 0x983B90,	// cSampleManager: +1 music volume, +4 music fade (0..127)
	ADDR_DMAudio = 0xA10B8A,
	ADDR_AudioManager = 0x78D718,
	ADDR_NumRetunePresses = 0x783998, ADDR_RetuneDelay = 0x78399C,	// gNumRetunePresses, gRetuneCounter
	ADDR_UserPause = 0xA10B36, ADDR_CodePause = 0xA10B76, ADDR_TimeMs = 0x974B2C,	// CTimer
	FN_ShouldDuckMissionAudio = 0x5DAE90,	// cAudioManager (slot): mission speech in it (the music ducks to 25 %)
	SITE_CdWait = 0x40840A, SLOT_WaitForSingleObject = 0x6F23EC,	// CdStreamSync's wait
	ADDR_WideScreen = 0x7E46F5, ADDR_ReplayMode = 0xA10AF6,	// TheCamera.m_WideScreenOn, CReplay::Mode (1: playing back)
	FN_FindPlayerVehicle = 0x4BC1E0, FN_FindPlayerPed = 0x4BC120,
	FN_FindVehicleOfPlayer = 0x5F5A60,	// cAudioManager
	FN_IsMP3RadioChannelAvailable = 0x5F9BB0,	// cDMAudio
	ADDR_ScreenW = 0x9B48E4, ADDR_ScreenH = 0x9B48E8,	// RsGlobal
	ADDR_TheText = 0x94B220, FN_CText_Get = 0x584F30,
	FN_Font_SetScale = 0x550230, FN_Font_SetColor = 0x550170, FN_Font_SetJustifyOff = 0x550140, FN_Font_SetCentreOn = 0x550120,
	FN_Font_SetCentreSize = 0x5500F0, FN_Font_SetBackgroundOff = 0x5500D0, FN_Font_SetPropOn = 0x550020, FN_Font_SetFontStyle = 0x54FFE0,
	FN_Font_PrintString = 0x551040, FN_Font_DrawFonts = 0x550250,	// CFont
	FN_DrawRect = 0x577B00,	// CSprite2d::DrawRect(CRect const &, CRGBA const &)
	FN_GetPad = 0x4AB060,
	ADDR_NewMouse = 0x94D788,	// CPad::NewMouseControllerState, laid out as III's
	ADDR_MouseMenu = 0x869668, ADDR_MouseInvertX = 0xA10A4C, ADDR_MouseInvertY = 0xA10A4D,	// FrontEndMenuManager.m_bMenuActive, MousePointerStateHelper
	FN_RealIsMP3 = 0x5F9BB0,
	SITE_Service = 0x5F883A,	// cAudioManager::Service's call of cMusicManager::Service
	SITE_ChangeStationJustDown = 0x5FB7D6,	// in cMusicManager::ServiceGameMode
	SITE_RetuneIsMP3 = 0x5FBBDD,	// ServiceGameMode's IsMP3RadioChannelAvailable, as it works out where the presses lead
	SITE_GetNextCarTuning = 0x5FBCA4,
	SITE_Ambience = 0x5FBCC1,	// ServiceGameMode's SetUpCorrectAmbienceTrack
	SITE_DisplayRadioStationName = 0x4A64B9,	// in the HUD's drawing
	SITE_UpdateMouse = 0x4AB6CA, SITE_UpdatePad = 0x4AB714,	// in CPad::UpdatePads, pad 0's
};
enum { OFF = 10, AMBSIL = 22, POLICE = 23, TAXI = 24, vehStation = 0x23C, vehDriver = 0x1A8, mmTrack = 0x3984, mmMode = 0x398D,
	mmAnnouncing = 0xC };	// cMusicManager: an announcement (the bridges, ...) in place of the radio

typedef void (__thiscall *VoidFn)(void *);
typedef unsigned (__thiscall *TuneFn)(void *);
static VoidFn realService, realAmbience, realDisplay;
static TuneFn realNext;
static int netSel = -1;	// our station on, or -1
static BYTE *netVeh;	// in this vehicle
static int peerSel = -1;	// the co-op driver's station, which we hear as the passenger (coop.cpp), or -1

static int &Presses(void) { return *(int *)ADDR_NumRetunePresses; }
static BYTE *PlayerVehicle(void) { return ((BYTE *(__cdecl *)(void))FN_FindPlayerVehicle)(); }
static bool Mp3(void) { return ((bool (__thiscall *)(void *))FN_IsMP3RadioChannelAvailable)((void *)ADDR_DMAudio); }
static unsigned &Track(void *mm) { return *(unsigned *)((BYTE *)mm + mmTrack); }	// m_nFrontendTrack

static bool
NetActive(void)
{
	if(netSel < 0 || netSel >= RadioCount()) return false;
	BYTE *v = PlayerVehicle();
	return v && v == netVeh && v[vehStation] == OFF;
}

// whether DisplayRadioStationName would show a name: no pause or cutscene, the player in a vehicle (not dragged out, not leaving it),
// not wrecked, no replay
static bool
RadioShown(void)
{
	if(*(BYTE *)ADDR_UserPause || *(BYTE *)ADDR_CodePause || *(BYTE *)ADDR_WideScreen || *(BYTE *)ADDR_ReplayMode == 1) return false;
	BYTE *v = ((BYTE *(__thiscall *)(void *))FN_FindVehicleOfPlayer)((void *)ADDR_AudioManager);
	BYTE *ped = ((BYTE *(__cdecl *)(void))FN_FindPlayerPed)();
	if(!v || !ped) return false;
	int state = *(int *)(ped + 0x244);
	return state != 0x39 && state != 0x3C && state != 0x3E && (v[0x50] >> 3) != 5;
}

static bool SelAllowed(void *mm);
static bool ControlsOff(BYTE *pad) { return *(WORD *)(pad + 0xF0) != 0; }
enum { PAD_MODE = 0xEC, PAD_JOY = 0x96 };
#include "radio_sel.inc"

static bool
SelAllowed(void *mm)
{
	BYTE *v = PlayerVehicle();
	if(v && CoopLinked() && *(BYTE **)(v + vehDriver) != ((BYTE *(__cdecl *)(void))FN_FindPlayerPed)()) return false;	// the driver's radio
	unsigned t = Track(mm);
	return v && DialAt(v) >= 0 && t != POLICE && t != TAXI && !*(BYTE *)ADDR_MouseMenu && RadioShown();
}

// where the pending presses lead on the dial, or -1 (no vehicle, the police's, none of ours)
static int
Target(void)
{
	BYTE *v = PlayerVehicle();
	int at = v && RadioCount() ? DialAt(v) : -1;
	unsigned t = Track((void *)ADDR_MusicManager);
	if(at < 0 || t == POLICE || t == TAXI) return -1;
	return (at + Presses()) % DialTotal();
}

// the retune: all the presses at once, on the longer dial
static unsigned __fastcall
NextTuningHook(void *mm, void *)
{
	BYTE *v = PlayerVehicle();
	int to = Presses() > 0 ? Target() : -1;
	if(to < 0) return realNext(mm);
	int last = DialLast(), total = DialTotal();
	Presses() = 0;
	netSel = -1;
	if(to <= last) v[vehStation] = (BYTE)to;
	else {
		v[vehStation] = OFF;
		if(to < total - 1) { netSel = to - last - 1; netVeh = v; }
	}
	return v[vehStation];
}

// radio off's ambience: the silent one while ours is on
static void __fastcall
AmbienceHook(void *mm, void *)
{
	realAmbience(mm);
	if(NetActive() || peerSel >= 0) Track(mm) = AMBSIL;
}

static void __fastcall
DisplayHook(void *mm, void *)
{
	if(selOpen) {
		if(SelAllowed(mm)) DrawSelector();
		return;
	}
	BYTE *v = PlayerVehicle();
	int presses = Presses(), to = (presses || NetActive()) ? Target() : -1;
	if(to < 0 && v && peerSel >= 0 && peerSel < RadioCount()) to = DialLast() + 1 + peerSel;	// a co-op passenger: the driver's station's name
	if(to < 0 || !v) { realDisplay(mm); return; }
	int last = DialLast(), total = DialTotal();
	int shown = to <= last ? to : to == total - 1 ? OFF : 0;	// ours: as the first station, its name through CText::Get
	textStation = to > last && to < total - 1 ? to - last - 1 : -1;
	BYTE station = v[vehStation];
	unsigned track = Track(mm);
	if(presses) { v[vehStation] = (BYTE)shown; Presses() = 11; }	// pending: the game adds the presses to the station, mod 11
	else Track(mm) = shown;
	realDisplay(mm);
	v[vehStation] = station;
	Presses() = presses;
	Track(mm) = track;
	textStation = -1;
}

static void __fastcall
ServiceHook(void *mm, void *)
{
	SelFrame(mm);
	int before = Presses();
	realService(mm);
	DWORD now = GetTickCount();
	if(Presses() > before) lastPressAt = now ? now : 1;
	if(NewGame(*(DWORD *)ADDR_TimeMs)) { netSel = -1; netVeh = nullptr; }
	BYTE *v = PlayerVehicle();
	if(netSel >= 0 && v && v != netVeh) netSel = -1;
	BYTE *ped = ((BYTE *(__cdecl *)(void))FN_FindPlayerPed)();
	bool driver = v && ped && *(BYTE **)(v + vehDriver) == ped;
	if(v && !driver && CoopLinked()) netSel = -1;	// a co-op passenger: the driver's station
	peerSel = CoopRadioFrame(driver && NetActive() ? netSel : -1, v ? (float *)(v + 0x34) : nullptr,
		v && ped && !driver && v[vehStation] == OFF);
	BYTE *m = (BYTE *)mm, *sm = (BYTE *)ADDR_SampleManager;
	bool on = m[0] && !m[1] && m[mmMode] == 1 && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause && (NetActive() || peerSel >= 0);
	int sel = !on ? -1 : NetActive() ? netSel : peerSel;
	if(sel >= 0 && sel != urlOf && lastPressAt && now - lastPressAt < HOLD_MS) sel = -1;
	// the game's ducking: none during an announcement (it plays in the radio's place), 25 % under mission speech
	float target = 1;
	void *am = (void *)ADDR_AudioManager;
	typedef bool (__thiscall *DuckFn)(void *, int);
	if(m[mmAnnouncing]) target = 0;
	else if(*(BYTE *)am && (((DuckFn)FN_ShouldDuckMissionAudio)(am, 0) || ((DuckFn)FN_ShouldDuckMissionAudio)(am, 1))) target = 0.25f;
	static float duck = 1;
	duck = Duck(duck, target);
	RadioOutput(sel, (int)(sm[1] * sm[4] * 1000 / (127 * 127) * duck));
}
}

// the thunk's answer, from the station ServiceGameMode worked out (`station`): low half its new station (10 radio off: the off click;
// 0 the first: the on click; else 1), high half what IsMP3RadioChannelAvailable returns (1: no skipping of the MP3 player)
extern "C" unsigned long long
VcRetuneTarget(int station)
{
	using namespace vc;
	int to = Target();
	if(to < 0) return (unsigned long long)Mp3() << 32 | (unsigned)station;
	int s = to == DialTotal() - 1 ? OFF : to == 0 ? 0 : 1;
	return 1ull << 32 | (unsigned)s;
}

void
RadioInitVC(void)
{
	using namespace vc;
	CdFix(SITE_CdWait, SLOT_WaitForSingleObject);
	if(!stationCount) return;
	const uintptr_t sites[] = { SITE_Service, SITE_ChangeStationJustDown, SITE_RetuneIsMP3, SITE_GetNextCarTuning, SITE_Ambience,
		SITE_DisplayRadioStationName, SITE_UpdateMouse, SITE_UpdatePad };
	for(uintptr_t at : sites)
		if(*(BYTE *)at != 0xE8) { Log("radio: the exe is not the original's at %08x (another mod): no internet stations", (unsigned)at); return; }
	if(RelTarget(SITE_RetuneIsMP3) != FN_RealIsMP3) { Log("radio: the exe is not the original's at %08x: no internet stations", (unsigned)SITE_RetuneIsMP3); return; }
	realService = (VoidFn)RelTarget(SITE_Service);
	realNext = (TuneFn)RelTarget(SITE_GetNextCarTuning);
	realAmbience = (VoidFn)RelTarget(SITE_Ambience);
	realDisplay = (VoidFn)RelTarget(SITE_DisplayRadioStationName);
	realUpdateMouse = (VoidFn)RelTarget(SITE_UpdateMouse);
	realUpdatePad = (UpdateFn)RelTarget(SITE_UpdatePad);
	Call(SITE_Service, (void *)ServiceHook);
	Call(SITE_ChangeStationJustDown, (void *)ChangeStationHook);
	Call(SITE_RetuneIsMP3, (void *)VcRetuneThunk);
	Call(SITE_GetNextCarTuning, (void *)NextTuningHook);
	Call(SITE_Ambience, (void *)AmbienceHook);
	Call(SITE_DisplayRadioStationName, (void *)DisplayHook);
	Call(SITE_UpdateMouse, (void *)UpdateMouseHook);
	Call(SITE_UpdatePad, (void *)UpdatePadHook);
	Log("radio: internet stations after the game's own in the car radio; the radio key held: the station selector");
}

// ---- San Andreas 1.0 (US)
// The dial: the game's stations (1..11), User Track Player (12) when it has tracks, ours, radio off (13). While ours plays the game's
// radio is off (13), so its streaming channel is silent. CheckForStationRetune counts the next and previous keys' presses
// (m_nStationsListed) on top of the requested station; a hook of each key's NextStationJustUp/LastStationJustUp sets that count so the
// game's own ++ or -- lands exactly on the dial's next game station (ours and off are both its 13), or, ours to ours, keeps the game out
// of it. The name on the screen is the game's own, radio off's text (FEA_NON) being ours while one of ours is shown.
// CText::Get, through sa.cpp's hook: radio off's name while the game draws one of ours
char *
RadioTextA(const char *key)
{
	static char out[40];
	if(textStation < 0 || textStation >= stationCount || !key || strcmp(key, "FEA_NON")) return nullptr;
	const wchar_t *l = stations[textStation].label;
	int n = 0;
	for(; l[n] && n < 39; n++) out[n] = l[n] < 128 ? (char)l[n] : '?';
	out[n] = 0;
	return out;
}

namespace sa {
enum : uintptr_t {
	ADDR_Radio = 0x8CB6F8,	// AERadioTrackManager
	ADDR_AudioEngine = 0xB6BC90,
	ADDR_UserTracks = 0xB6B976,	// AEUserRadioTrackManager.m_nUserTracksCount (uint16)
	ADDR_RadioVolume = 0xBA6798,	// FrontEndMenuManager.m_nRadioVolume, 0..64
	ADDR_TimeMs = 0xB7CB84, ADDR_UserPause = 0xB7CB49, ADDR_CodePause = 0xB7CB48,	// CTimer
	ADDR_WideScreen = 0xB6F065, ADDR_ReplayMode = 0xA43088,	// TheCamera.m_bWideScreenOn, CReplay::Mode (1: playing back)
	FN_FindPlayerVehicle = 0x56E0D0,	// (int player, bool)
	FN_RadioSettings = 0x4F4ED0,	// CAEVehicleAudioEntity::StaticGetPlayerVehicleAudioSettingsForRadio: +0x1B RadioType (0 civilian)
	FN_MissionAudioFinished = 0x5072C0, FN_MissionAudioEvent = 0x5072D0,	// CAudioEngine (slot 0, 1)
	ADDR_ScreenW = 0xC17044, ADDR_ScreenH = 0xC17048,	// RsGlobal
	ADDR_TheText = 0xC1B340, FN_CText_Get = 0x6A0050,	// 8 bit text
	FN_Font_SetScale = 0x719380, FN_Font_SetColor = 0x719430, FN_Font_SetFontStyle = 0x719490, FN_Font_SetCentreSize = 0x7194E0,
	FN_Font_SetDropShadow = 0x719570, FN_Font_SetEdge = 0x719590, FN_Font_SetProp = 0x7195B0, FN_Font_SetBackground = 0x7195C0,
	FN_Font_SetJustify = 0x719600, FN_Font_SetOrientation = 0x719610, FN_Font_PrintString = 0x71A700, FN_Font_DrawFonts = 0x71A210,
	FN_DrawRect = 0x727B60,	// CSprite2d::DrawRect(CRect const &, CRGBA const &)
	ADDR_Pad0 = 0xB73458,
	ADDR_NewMouse = 0xB73418,	// CPad::NewMouseControllerState: buttons at 0..4, x +0xC, y +0x10
	ADDR_MouseMenu = 0xBA67A4, ADDR_MouseInvertX = 0xBA6744, ADDR_MouseInvertY = 0xBA6745,
	SITE_Retune = 0x4EB9F4, FN_Retune = 0x4EB660,	// CAERadioTrackManager::Service's CheckForStationRetune
	SITE_RetunePause = 0x4EB9FD, FN_RetunePause = 0x4EB890,	// and CheckForStationRetuneDuringPause
	SITE_NextJustUp = 0x4EB72A, FN_NextJustUp = 0x5405B0,	// CheckForStationRetune's CPad::NextStationJustUp
	SITE_LastJustUp = 0x4EB753, FN_LastJustUp = 0x5405E0,	// and LastStationJustUp
	SITE_Display = 0x53E4FA, FN_Display = 0x507030,	// the HUD's CAudioEngine::DisplayRadioStationName
	SITE_UpdateMouse = 0x541DD7, FN_UpdateMouse = 0x53F3C0,	// in CPad::UpdatePads
	SITE_UpdatePad = 0x541E0B, FN_UpdatePad = 0x541C40,	// pad 0's CPad::Update
};
enum { USER = 12, OFF = 13, rmDisplay = 1, rmRetuned = 0x50, rmListed = 0x6C, rmListDown = 0x70, rmScript = 0x7C, rmRequested = 0xAD,
	rmActive = 0xE9 };

typedef void (__thiscall *VoidFn)(void *);
typedef bool (__thiscall *JustUpFn)(void *);
static VoidFn realRetune, realPause, realDisplay;
static JustUpFn realNextUp, realLastUp;
static int netSel = -1;	// our station on, or -1
static BYTE *netVeh;	// in this vehicle
static int pendExt = -1;	// the dial's station the keys or the selector went to, until the game has got there
static DWORD pendAt;

static BYTE *Rm(void) { return (BYTE *)ADDR_Radio; }
static int &Presses(void) { return *(int *)(Rm() + rmListed); }
static int &ListDown(void) { return *(int *)(Rm() + rmListDown); }
static int Requested(void) { return *(signed char *)(Rm() + rmRequested); }
static DWORD TimeMs(void) { return *(DWORD *)ADDR_TimeMs; }
static BYTE *PlayerVehicle(void) { return ((BYTE *(__cdecl *)(int, bool))FN_FindPlayerVehicle)(-1, false); }
static bool UserTracks(void) { return *(WORD *)ADDR_UserTracks != 0; }
static int Games(void) { return UserTracks() ? 12 : 11; }

static bool
NetActive(void)
{
	if(netSel < 0 || netSel >= RadioCount()) return false;
	BYTE *v = PlayerVehicle();
	return v && v == netVeh && Requested() == OFF;
}

// the dial
static int DialLast(void) { return Games() - 1; }
static int DialTotal(void) { return Games() + RadioCount() + 1; }
static int GameId(int i) { return i < 11 ? i + 1 : i < Games() ? USER : OFF; }	// ours and radio off: the game's off
static bool Ours(int i) { return i >= Games() && i < DialTotal() - 1; }
static int
ExtNow(void)
{
	if(NetActive()) return Games() + netSel;
	int r = Requested();
	return r >= 1 && r <= 11 ? r - 1 : r == USER && UserTracks() ? 11 : r == USER || r == OFF ? DialTotal() - 1 : -1;
}
static int DialAt(BYTE *) { return pendExt >= 0 ? pendExt : ExtNow(); }
static const wchar_t *
DialName(int i)
{
	static wchar_t out[40];
	if(i == DialTotal() - 1) return L"RADIO OFF";
	if(Ours(i)) return stations[i - Games()].label;
	char key[8];
	if(GameId(i) == USER) strcpy(key, "FEA_MP3");
	else snprintf(key, sizeof(key), "FEA_R%d", i);
	const char *t = ((char *(__thiscall *)(void *, const char *))FN_CText_Get)((void *)ADDR_TheText, key);
	if(!t) return L"?";
	int n = 0;
	for(; t[n] && n < 39; n++) out[n] = (BYTE)t[n];
	out[n] = 0;
	return out;
}

// San Andreas' font: 8 bit text, its colour by value, bigger than III's at the same scale
static void FontScale(float x, float y) { ((void (__cdecl *)(float, float))FN_Font_SetScale)(x * 0.72f, y * 0.68f); }
static void
FontColor(BYTE r, BYTE g, BYTE b, int a)
{
	DWORD c = r | g << 8 | b << 16 | (DWORD)(BYTE)a << 24;	// CRGBA
	((void (__cdecl *)(DWORD))FN_Font_SetColor)(c);
}
static void
FontPrint(float x, float y, const wchar_t *t)
{
	char s[64];
	int n = 0;
	for(; t[n] && n < 63; n++) s[n] = t[n] < 128 ? (char)t[n] : '?';
	s[n] = 0;
	((void (__cdecl *)(float, float, const char *))FN_Font_PrintString)(x, y, s);
}
static void
FontSetup(void)
{
	((void (__cdecl *)(BYTE))FN_Font_SetFontStyle)(2);
	((void (__cdecl *)(bool))FN_Font_SetJustify)(false);
	((void (__cdecl *)(bool, bool))FN_Font_SetBackground)(false, false);
	((void (__cdecl *)(bool))FN_Font_SetProp)(true);
	((void (__cdecl *)(int))FN_Font_SetOrientation)(0);	// centred
	((void (__cdecl *)(int))FN_Font_SetEdge)(0);
	((void (__cdecl *)(int))FN_Font_SetDropShadow)(0);
}
static void FontCentre(float w) { ((void (__cdecl *)(float))FN_Font_SetCentreSize)(w); }

// the radio keys: the d-pad's up and down (the keyboard's next and previous station land there too)
static bool
KeyHeld(void)
{
	BYTE *pad = (BYTE *)ADDR_Pad0;
	short *ns = (short *)pad;
	return !*(WORD *)(pad + 0x10E) && (ns[8] || ns[9]);
}
static bool SelPadRadio(BYTE *, const short *joy) { return joy[8] || joy[9]; }
static void SelPadKeep(BYTE *, short *ns, const short *was) { ns[8] = was[8]; ns[9] = was[9]; }

static void Pick(int to);

#define SEL_OWN_FONT
#define SEL_OWN_DIAL
#define SEL_OWN_KEYS
#define SEL_MOUSE_X 0xC
#define SEL_MOUSE_Y 0x10
#define SEL_MOUSE_SIZE 0x14
#define SEL_DPAD_VERTICAL 0
enum { PAD_JOY = 0xA8 };
static bool SelAllowed(void *);
#include "radio_sel.inc"
#undef SEL_OWN_FONT
#undef SEL_OWN_DIAL
#undef SEL_OWN_KEYS

static void
Pick(int to)
{
	int at = DialAt(nullptr);
	if(at < 0 || to == at) return;
	pendExt = to;
	pendAt = GetTickCount();
	int d = GameId(to) - Requested();
	if(d || Presses() || ListDown()) {	// the game retunes now (a pending retune back to where it is: retuned all the same)
		Presses() = d;
		ListDown() = d ? d : 1;
		*(DWORD *)(Rm() + rmRetuned) = TimeMs() - 1501;
	}
	Rm()[rmDisplay] = 1;
	lastPressAt = 0;	// ours start at once
}


static bool
SelAllowed(void *)
{
	BYTE *v = PlayerVehicle();
	if(!v || *(BYTE *)ADDR_UserPause || *(BYTE *)ADDR_CodePause || *(BYTE *)ADDR_WideScreen || *(BYTE *)ADDR_ReplayMode == 1 ||
		*(BYTE *)ADDR_MouseMenu || !Rm()[rmActive])
		return false;
	BYTE *s = ((BYTE *(__cdecl *)(void))FN_RadioSettings)();
	return s && s[0x1B] == 0 && DialAt(v) >= 0;
}

// a press of the next (dir 1) or previous (-1) key as CheckForStationRetune reads it: only SelFrame's taps; the count set so the
// game's ++ or -- lands on the dial's next game station
static bool
Step(bool up, int dir)
{
	if(!up) return false;
	DWORD now = GetTickCount();
	bool tap = tapPending && now - tapAt < 500;
	tapPending = false;
	if(!tap) return false;
	int cur = DialAt(nullptr), total = DialTotal();
	if(cur < 0) return true;	// not on the dial: the game's own
	int to = (cur + dir + total) % total, g = GameId(to);
	pendExt = to;
	pendAt = now;
	lastPressAt = now ? now : 1;
	if(g == Requested() && !Presses() && !ListDown()) { Rm()[rmDisplay] = 1; return false; }	// ours to ours, or to off: ours alone
	Presses() = g - Requested() - dir;
	return true;
}
static bool __fastcall NextUpHook(void *pad, void *) { return Step(realNextUp(pad), 1); }
static bool __fastcall LastUpHook(void *pad, void *) { return Step(realLastUp(pad), -1); }

static void __fastcall
DisplayHook(void *ae, void *)
{
	if(selOpen) {
		if(SelAllowed(nullptr)) DrawSelector();
		return;
	}
	int t = pendExt >= 0 ? pendExt : NetActive() ? Games() + netSel : -1;
	textStation = Ours(t) ? t - Games() : -1;
	realDisplay(ae);
	textStation = -1;
}

// the game's ducking of its radio: under mission speech (its own -9 dB and more), in a cutscene's wide screen (-16 dB)
static float
DuckTarget(void)
{
	if(*(BYTE *)ADDR_WideScreen) return 0.16f;
	void *ae = (void *)ADDR_AudioEngine;
	for(int i = 0; i < 2; i++)
		if(!((bool (__thiscall *)(void *, BYTE))FN_MissionAudioFinished)(ae, (BYTE)i) &&
			((int (__thiscall *)(void *, BYTE))FN_MissionAudioEvent)(ae, (BYTE)i) != -1)
			return 0.3f;
	return 1;
}

static int Volume(void) { int v = *(signed char *)ADDR_RadioVolume; return v < 0 ? 0 : v > 64 ? 1000 : v * 1000 / 64; }

static void __fastcall
RetuneHook(void *rm, void *)
{
	SelFrame(rm);
	int script = *(int *)(Rm() + rmScript);
	realRetune(rm);
	DWORD now = GetTickCount();
	if(NewGame(TimeMs())) { netSel = -1; netVeh = nullptr; pendExt = -1; }
	BYTE *v = PlayerVehicle();
	if(script >= 0 && *(int *)(Rm() + rmScript) < 0) { pendExt = -1; netSel = -1; }	// a script's station
	if(pendExt >= 0 && (!v || pendExt >= DialTotal() || now - pendAt > 10000)) pendExt = -1;
	if(pendExt >= 0 && !Presses() && !ListDown()) {	// the game got there: ours on, or not
		if(Ours(pendExt)) { netSel = pendExt - Games(); netVeh = v; }
		else netSel = -1;
		pendExt = -1;
	}
	if(v && netSel >= 0 && (v != netVeh || (pendExt < 0 && !Presses() && !ListDown() && Requested() != OFF))) netSel = -1;
	int sel = pendExt >= 0 ? (Ours(pendExt) ? pendExt - Games() : -1) : NetActive() ? netSel : -1;
	if(sel >= 0 && sel != urlOf && lastPressAt && now - lastPressAt < HOLD_MS) sel = -1;
	static float duck = 1;
	duck = Duck(duck, DuckTarget());
	RadioOutput(sel, (int)(Volume() * duck));
}

static void __fastcall
PauseHook(void *rm, void *)
{
	realPause(rm);
	RadioOutput(-1, Volume());
}
}

void
RadioInitSA(void)
{
	using namespace sa;
	if(!stationCount) return;
	const uintptr_t sites[][2] = { { SITE_Retune, FN_Retune }, { SITE_RetunePause, FN_RetunePause }, { SITE_NextJustUp, FN_NextJustUp },
		{ SITE_LastJustUp, FN_LastJustUp }, { SITE_Display, FN_Display }, { SITE_UpdateMouse, FN_UpdateMouse }, { SITE_UpdatePad, FN_UpdatePad } };
	for(auto &s : sites)
		if(*(BYTE *)s[0] != 0xE8 || RelTarget(s[0]) != s[1]) {
			Log("radio: the exe is not the original's at %08x (another mod): no internet stations", (unsigned)s[0]);
			return;
		}
	realRetune = (VoidFn)FN_Retune;
	realPause = (VoidFn)FN_RetunePause;
	realNextUp = (JustUpFn)FN_NextJustUp;
	realLastUp = (JustUpFn)FN_LastJustUp;
	realDisplay = (VoidFn)FN_Display;
	realUpdateMouse = (VoidFn)FN_UpdateMouse;
	realUpdatePad = (UpdateFn)FN_UpdatePad;
	Call(SITE_Retune, (void *)RetuneHook);
	Call(SITE_RetunePause, (void *)PauseHook);
	Call(SITE_NextJustUp, (void *)NextUpHook);
	Call(SITE_LastJustUp, (void *)LastUpHook);
	Call(SITE_Display, (void *)DisplayHook);
	Call(SITE_UpdateMouse, (void *)UpdateMouseHook);
	Call(SITE_UpdatePad, (void *)UpdatePadHook);
	Log("radio: internet stations after the game's own (and User Track Player) in the car radio; a radio key held: the station selector");
}
