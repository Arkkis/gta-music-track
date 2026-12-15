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

// ---- the station selector: the radio key held (in a vehicle with a radio) shows every station; the mouse picks one, releasing the key
// (or the left button) tunes to it, the right button cancels. A tap of the key is still the next station. The mouse is the
// selector's while it is open: the game gets none of it.
enum { OPEN_MS = 250, HOLD_MS = 800, ROWS = 14 };
static DWORD lastPressAt;	// when a tap last changed the station (0: none since a pick): ours start once the key has rested HOLD_MS
static bool selOpen, selSwallow, tapPending;	// open; the key's press used up (picked, cancelled): nothing on its release
static DWORD keyDownAt, tapAt;
static bool wrapOk;	// ADDR_PressWrap the original's, and writable
static int selHi = -1;	// the highlighted station of the dial
static float curX, curY;	// the mouse's cursor in the game's 640x448 units
static bool padMode;	// the selector worked from a controller: no cursor, the d-pad or the left stick moves the highlight
struct PadNav { bool up, down, left, right, accept, back; };
static PadNav padNow, padWas;	// pad 0 this frame and the last, before the selector cleared it
static bool padUsed, padRadio;	// the controller (not the keyboard) moved or pressed something this frame; its radio button down
static BYTE mouseBtn[5], mouseWas[5];	// the mouse's buttons this frame and the last, the game's having been cleared
static float mouseDx, mouseDy;

struct Rgba { BYTE r, g, b, a; };
struct Rect { float left, bottom, right, top; };	// CRect
static wchar_t *GameText(const char *key) { return ((wchar_t *(__thiscall *)(void *, const char *))FN_CText_Get)((void *)ADDR_TheText, key); }
static void FontScale(float x, float y) { ((void (__cdecl *)(float, float))FN_Font_SetScale)(x, y); }
static void
FontColor(BYTE r, BYTE g, BYTE b, int a)
{
	Rgba c = { r, g, b, (BYTE)a };
	((void (__cdecl *)(Rgba *))FN_Font_SetColor)(&c);
}
static void FontPrint(float x, float y, const wchar_t *t) { ((void (__cdecl *)(float, float, const wchar_t *))FN_Font_PrintString)(x, y, t); }
static void
Fill(float l, float t, float r, float b, BYTE cr, BYTE cg, BYTE cb, BYTE ca)
{
	Rect rc = { l, b, r, t };
	Rgba c = { cr, cg, cb, ca };
	((void (__cdecl *)(Rect *, Rgba *))FN_DrawRect)(&rc, &c);
}

// the dial: the game's stations 0..last, ours, radio off
static int DialLast(void) { return Mp3() ? 9 : 8; }
static int DialTotal(void) { return DialLast() + 1 + RadioCount() + 1; }

// station `i` of the dial as the game names it
static const wchar_t *
DialName(int i)
{
	int last = DialLast();
	if(i == DialTotal() - 1) return L"RADIO OFF";
	if(i > last) return stations[i - last - 1].label;
	char key[8];
	snprintf(key, sizeof(key), "FEA_FM%d", i);
	const wchar_t *t = GameText(key);
	return t ? t : L"?";
}

// where the vehicle's radio is on the dial, or -1 off it (the police radio)
static int
DialAt(BYTE *v)
{
	int last = DialLast();
	if(NetActive()) return last + 1 + netSel;
	BYTE s = v[vehStation];
	return s <= last ? s : s == OFF ? DialTotal() - 1 : -1;
}

// The layout, in 640x448 units: the game's stations and radio off in the first column, ours in columns of ROWS beside it under an
// INTERNET heading, all in a dark panel centred on the screen.
struct Layout { int cols, rows; float colW, rowH, left, top, width, height; };
static Layout
SelLayout(void)
{
	Layout l;
	int n = RadioCount();
	l.cols = 1 + (n + ROWS - 1) / ROWS;
	l.rows = DialLast() + 2;
	if(l.rows < ROWS && n > l.rows) l.rows = n < ROWS ? n : ROWS;
	l.colW = l.cols <= 3 ? 170.0f : 560.0f / l.cols;
	l.rowH = 17.0f;
	l.width = l.cols * l.colW;
	l.height = 26 + l.rows * l.rowH + 18;
	l.left = 320 - l.width / 2;
	l.top = 224 - l.height / 2;
	return l;
}
static void
CellOf(const Layout &l, int i, int &col, int &row)
{
	int games = DialLast() + 1, total = DialTotal();
	if(i < games) { col = 0; row = i; }
	else if(i == total - 1) { col = 0; row = games; }
	else { col = 1 + (i - games) / ROWS; row = (i - games) % ROWS; }
}
// the stations in column `col`, and the one at `row` of it
static int
ColCount(int col)
{
	int games = DialLast() + 1, rest = RadioCount() - (col - 1) * ROWS;
	return col == 0 ? games + 1 : rest < ROWS ? rest : ROWS;
}
static int
IndexAt(int col, int row)
{
	int games = DialLast() + 1;
	return col == 0 ? (row < games ? row : DialTotal() - 1) : games + (col - 1) * ROWS + row;
}
// the station under (x, y), or -1
static int
CellAt(const Layout &l, float x, float y)
{
	if(x < l.left || y < l.top + 26) return -1;
	int col = (int)((x - l.left) / l.colW), row = (int)((y - l.top - 26) / l.rowH);
	if(col >= l.cols || row >= ColCount(col)) return -1;
	return IndexAt(col, row);
}
// the highlight moved by a column and a row (a controller)
static void
MoveHi(const Layout &l, int dc, int dr)
{
	int col, row;
	CellOf(l, selHi, col, row);
	col += dc;
	col = col < 0 ? 0 : col >= l.cols ? l.cols - 1 : col;
	row += dr;
	int rows = ColCount(col);
	row = row < 0 ? 0 : row >= rows ? rows - 1 : row;
	selHi = IndexAt(col, row);
}
static void
CellCentre(const Layout &l, int i, float &x, float &y)
{
	int col, row;
	CellOf(l, i, col, row);
	x = l.left + (col + 0.5f) * l.colW;
	y = l.top + 26 + (row + 0.5f) * l.rowH;
}

static void
DrawSelector(void)
{
	Layout l = SelLayout();
	int total = DialTotal(), games = DialLast() + 1;
	float w = (float)*(int *)ADDR_ScreenW, h = (float)*(int *)ADDR_ScreenH, sx = w / 640.0f, sy = h / 448.0f;
	Fill(l.left * sx, l.top * sy, (l.left + l.width) * sx, (l.top + l.height) * sy, 0, 0, 0, 170);
	if(selHi >= 0) {
		int col, row;
		CellOf(l, selHi, col, row);
		Fill((l.left + col * l.colW + 4) * sx, (l.top + 26 + row * l.rowH) * sy, (l.left + (col + 1) * l.colW - 4) * sx,
			(l.top + 26 + (row + 1) * l.rowH) * sy, 0x93, 0xC4, 0xD3, 70);
	}
	((void (__cdecl *)(void))FN_Font_SetJustifyOff)();
	((void (__cdecl *)(void))FN_Font_SetBackgroundOff)();
	((void (__cdecl *)(void))FN_Font_SetPropOn)();
	((void (__cdecl *)(short))FN_Font_SetFontStyle)(2);
	((void (__cdecl *)(void))FN_Font_SetCentreOn)();
	((void (__cdecl *)(float))FN_Font_SetCentreSize)((l.colW - 8) * sx);
	FontScale(0.45f * sx, 0.8f * sy);
	FontColor(0xE1, 0xB8, 0x5C, 255);
	FontPrint((l.left + 0.5f * l.colW) * sx, (l.top + 7) * sy, L"RADIO");
	if(l.cols > 1) FontPrint((l.left + (1 + (l.cols - 1) * 0.5f) * l.colW) * sx, (l.top + 7) * sy, L"INTERNET");
	float scale = l.colW < 150 ? 0.4f : 0.47f;
	for(int i = 0; i < total; i++) {
		float x, y;
		CellCentre(l, i, x, y);
		FontScale(scale * sx, scale * 1.7f * sy);
		if(i == selHi) FontColor(0xFF, 0xFF, 0xFF, 255);
		else FontColor(0x93, 0xC4, 0xD3, i < games || i == total - 1 ? 230 : 200);
		FontPrint(x * sx, (y - 6) * sy, DialName(i));
	}
	if(selHi >= 0) {
		wchar_t hint[64];
		swprintf(hint, 64, L"%d/%d", selHi + 1, total);
		FontScale(0.35f * sx, 0.6f * sy);
		FontColor(0x93, 0xC4, 0xD3, 160);
		((void (__cdecl *)(float))FN_Font_SetCentreSize)(l.width * sx);
		FontPrint(320 * sx, (l.top + l.height - 14) * sy, hint);
	}
	((void (__cdecl *)(void))FN_Font_DrawFonts)();
	if(!padMode)	// the cursor: an arrow, its tip at the mouse, over a shadow
		for(int pass = 0; pass < 2; pass++) {
			float d = pass ? 0 : 1.2f;
			BYTE c = pass ? 255 : 0;
			for(int i = 0; i < 13; i++) {
				float wd = i < 10 ? 1 + i * 0.75f : 2.5f, x0 = curX + d + (i < 10 ? 0 : (i - 9) * 1.5f), y0 = curY + d + i;
				Fill(x0 * sx, y0 * sy, (x0 + wd) * sx, (y0 + 1) * sy, c, c, c, 255);
			}
		}
}

// whether the selector may be up: a player in a vehicle with a radio, not the police's, no pause, menu or cutscene
static bool
SelAllowed(void *mm)
{
	BYTE *v = PlayerVehicle();
	return v && DialAt(v) >= 0 && ((BYTE *)mm)[3] != POLICE && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause &&
		!*(BYTE *)ADDR_MenuOn && *(BYTE *)ADDR_Cutscene != 1 && ((bool (__thiscall *)(void *))FN_RadioShown)(mm);
}

// the radio key held on pad 0, by its mode as CPad::ChangeStationJustDown reads it
static bool
KeyHeld(void)
{
	static const int offs[4] = { 0x08, 0x24, 0x1A, 0x22 };
	BYTE *pad = ((BYTE *(__cdecl *)(int))FN_GetPad)(0);
	WORD mode = *(WORD *)(pad + 0xD4);
	return !pad[0xDF] && mode < 4 && *(short *)(pad + offs[mode]) != 0;
}

// tune to station `to` of the dial: as so many presses at once, applied by NextTuningHook in the next frame
static void
Pick(int to)
{
	BYTE *v = PlayerVehicle();
	int at = v ? DialAt(v) : -1, total = DialTotal();
	if(at < 0 || to == at) return;
	Presses() = (to - at + total) % total;
	*(int *)ADDR_RetuneDelay = 1;
	lastPressAt = 0;	// ours start at once
}

// a frame of the selector, before the music's: the key, the mouse
static void
SelFrame(void *mm)
{
	DWORD now = GetTickCount();
	bool held = KeyHeld(), allowed = SelAllowed(mm);
	static bool heldWas;
	if(held && !heldWas) { keyDownAt = now; selSwallow = false; }
	if(selOpen && !allowed) { selOpen = false; selSwallow = true; }	// a menu, a cutscene, out of the vehicle: cancelled
	if(held && !selOpen && !selSwallow && allowed && now - keyDownAt >= OPEN_MS && !Presses()) {
		BYTE *v = PlayerVehicle();
		selOpen = true;
		padMode = padRadio;	// opened with the controller's radio button: worked from the controller
		selHi = DialAt(v);
		CellCentre(SelLayout(), selHi, curX, curY);
		padWas = padNow;
	}
	if(selOpen) {
		Layout l = SelLayout();
		int total = DialTotal();
		if(mouseDx || mouseDy || mouseBtn[0] || mouseBtn[1]) padMode = false;	// the mouse: the cursor again
		else if(padUsed && !padMode) { padMode = true; if(selHi < 0) selHi = DialAt(PlayerVehicle()); }
		if(!padMode) {
			curX += mouseDx * 0.6f;
			curY += mouseDy * 0.6f;
			curX = curX < 0 ? 0 : curX > 639 ? 639 : curX;
			curY = curY < 0 ? 0 : curY > 447 ? 447 : curY;
			if(mouseDx || mouseDy) selHi = CellAt(l, curX, curY);
		} else {	// the d-pad or the stick: a step, then repeating while held
			static int dirWas;
			static DWORD repeatAt;
			int dir = padNow.up ? 1 : padNow.down ? 2 : padNow.left ? 3 : padNow.right ? 4 : 0;
			bool step = dir && (dir != dirWas || (int)(now - repeatAt) >= 0);
			if(dir != dirWas) repeatAt = now + 350;
			else if(step) repeatAt = now + 130;
			dirWas = dir;
			if(step && selHi >= 0) MoveHi(l, dir == 3 ? -1 : dir == 4 ? 1 : 0, dir == 1 ? -1 : dir == 2 ? 1 : 0);
		}
		int from = selHi < 0 ? DialAt(PlayerVehicle()) : selHi;	// the wheel: a station up or down the dial
		if(mouseBtn[3] && !mouseWas[3]) { selHi = (from + total - 1) % total; CellCentre(l, selHi, curX, curY); padMode = false; }
		if(mouseBtn[4] && !mouseWas[4]) { selHi = (from + 1) % total; CellCentre(l, selHi, curX, curY); padMode = false; }
		bool cancel = (mouseBtn[1] && !mouseWas[1]) || (padMode && padNow.back && !padWas.back);
		bool pick = !held || (mouseBtn[0] && !mouseWas[0]) || (padMode && padNow.accept && !padWas.accept);
		if(cancel) { selOpen = false; selSwallow = true; }	// the right button, the controller's back: cancelled
		else if(pick) { selOpen = false; selSwallow = held; if(selHi >= 0) Pick(selHi); }	// off every station: nothing
	} else if(!held && heldWas && !selSwallow && allowed && now - keyDownAt < OPEN_MS) {
		tapPending = true;	// a tap: the next station, as the game's own press
		tapAt = now;
	}
	if(!held) selSwallow = false;
	heldWas = held;
	mouseDx = mouseDy = 0;
	memcpy(mouseWas, mouseBtn, sizeof(mouseBtn));
	padWas = padNow;
	padUsed = false;
}

// CPad::ChangeStationJustDown for the music: only the taps SelFrame saw
static bool __fastcall
ChangeStationHook(void *, void *)
{
	bool tap = tapPending && GetTickCount() - tapAt < 500;
	tapPending = false;
	return tap;
}

// pad 0's mouse, read: while the selector is open it is the selector's, cleared before the game reads it
static VoidFn realUpdateMouse;
static void __fastcall
UpdateMouseHook(void *pad, void *)
{
	realUpdateMouse(pad);
	BYTE *ms = (BYTE *)ADDR_NewMouse;
	if(!selOpen) { memset(mouseBtn, 0, sizeof(mouseBtn)); return; }
	memcpy(mouseBtn, ms, sizeof(mouseBtn));
	// UpdateMouse flips the mouse's raw counts by the game's MousePointerStateHelper (outside the menu): back to the screen's way
	bool menu = *(BYTE *)ADDR_MouseMenu != 0;
	mouseDx += *(float *)(ms + 8) * (!menu && *(BYTE *)ADDR_MouseInvertX ? -1 : 1);
	mouseDy += *(float *)(ms + 12) * (!menu && *(BYTE *)ADDR_MouseInvertY ? -1 : 1);
	memset(ms, 0, 16);
}

// pad 0 updated from the keyboard and the controller: read for the selector, and while it is open from the controller, cleared but for
// the radio button so the game neither steers nor shoots nor gets out
typedef void (__thiscall *UpdateFn)(void *, int);
static UpdateFn realUpdatePad;
enum { PS_LX = 0, PS_LY = 1, PS_UP = 8, PS_DOWN = 9, PS_LEFT = 10, PS_RIGHT = 11, PS_TRIANGLE = 15, PS_CROSS = 16 };	// CControllerState's
static void __fastcall
UpdatePadHook(void *pad, void *, int n)
{
	realUpdatePad(pad, n);
	static const int offs[4] = { 0x08, 0x24, 0x1A, 0x22 };
	BYTE *p = (BYTE *)pad;
	short *ns = (short *)p, *joy = (short *)(p + 0x7E);	// NewState, PCTempJoyState
	WORD mode = *(WORD *)(p + 0xD4);
	padNow.up = ns[PS_UP] || ns[PS_LY] < -64;
	padNow.down = ns[PS_DOWN] || ns[PS_LY] > 64;
	padNow.left = ns[PS_LEFT] || ns[PS_LX] < -64;
	padNow.right = ns[PS_RIGHT] || ns[PS_LX] > 64;
	padNow.accept = ns[PS_CROSS] != 0;
	padNow.back = ns[PS_TRIANGLE] != 0;
	padRadio = mode < 4 && joy[offs[mode] / 2] != 0;
	if(joy[PS_UP] || joy[PS_DOWN] || joy[PS_LEFT] || joy[PS_RIGHT] || joy[PS_CROSS] || joy[PS_TRIANGLE] || joy[PS_LX] < -64 ||
		joy[PS_LX] > 64 || joy[PS_LY] < -64 || joy[PS_LY] > 64)
		padUsed = true;
	if(selOpen && padMode) {
		short radio = mode < 4 ? ns[offs[mode] / 2] : 0;
		memset(ns, 0, 0x2A);
		if(mode < 4) ns[offs[mode] / 2] = radio;
	}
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
	bool net = NetActive();
	int s = net ? firstNet + netSel : m[3] == AMBIENT_WATER ? OFF : m[3];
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
	BYTE *v = PlayerVehicle();
	if(netSel >= 0 && v && v != netVeh) netSel = -1;	// another vehicle: its own station
	BYTE *m = (BYTE *)mm, *sm = (BYTE *)ADDR_SampleManager;
	bool on = m[0] && !m[1] && m[2] == 1 && !*(BYTE *)ADDR_UserPause && !*(BYTE *)ADDR_CodePause && NetActive();
	int sel = on ? netSel : -1;
	if(sel >= 0 && sel != urlOf && lastPressAt && now - lastPressAt < HOLD_MS) sel = -1;	// still tapping through
	RadioOutput(sel, sm[1] * sm[3] * 1000 / (127 * 127));
}
}

// from menu.cpp once its CText::Get hook is in (the station names need it)
void
RadioInitIII(void)
{
	using namespace iii;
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
