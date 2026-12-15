// radio_sel.inc -- the station selector, included into each game's namespace of radio.cpp, which defines before it: the addresses
// (ADDR_*, FN_*: CFont, CSprite2d::DrawRect, CText::Get, RsGlobal's screen size, CPad::GetPad and NewMouseControllerState, the mouse's
// invert flags, gNumRetunePresses' delay), pad 0's offsets (PAD_MODE, PAD_JOY), ControlsOff(pad), OFF, vehStation, netSel, Presses(),
// PlayerVehicle(), Mp3(), NetActive() and SelAllowed(mm).
// A game whose font, dial or radio keys differ defines SEL_OWN_FONT (GameText, FontScale, FontColor, FontPrint, FontSetup, FontCentre),
// SEL_OWN_DIAL (DialLast, DialTotal, DialName, DialAt) or SEL_OWN_KEYS (KeyHeld, Pick, SelPadRadio, SelPadKeep; no ChangeStationHook)
// before it, and SEL_MOUSE_X/Y/SIZE (NewMouseControllerState's layout) and SEL_DPAD_VERTICAL 0 (the d-pad's up and down are the
// radio keys) where they differ from III's.
#ifndef SEL_MOUSE_X
#define SEL_MOUSE_X 8
#define SEL_MOUSE_Y 12
#define SEL_MOUSE_SIZE 16
#endif
#ifndef SEL_DPAD_VERTICAL
#define SEL_DPAD_VERTICAL 1
#endif
// ---- the station selector: the radio key held (in a vehicle with a radio) shows every station; the mouse picks one, releasing the key
// (or the left button) tunes to it, the right button cancels. A tap of the key is still the next station. The mouse is the
// selector's while it is open: the game gets none of it.
enum { OPEN_MS = 250, HOLD_MS = 800, ROWS = 14 };
static DWORD lastPressAt;	// when a tap last changed the station (0: none since a pick): ours start once the key has rested HOLD_MS
static bool selOpen, selSwallow, tapPending;	// open; the key's press used up (picked, cancelled): nothing on its release
static DWORD keyDownAt, tapAt;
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
#ifndef SEL_OWN_FONT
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
FontSetup(void)
{
	((void (__cdecl *)(void))FN_Font_SetJustifyOff)();
	((void (__cdecl *)(void))FN_Font_SetBackgroundOff)();
	((void (__cdecl *)(void))FN_Font_SetPropOn)();
	((void (__cdecl *)(short))FN_Font_SetFontStyle)(2);
	((void (__cdecl *)(void))FN_Font_SetCentreOn)();
}
static void FontCentre(float w) { ((void (__cdecl *)(float))FN_Font_SetCentreSize)(w); }
#endif
static void
Fill(float l, float t, float r, float b, BYTE cr, BYTE cg, BYTE cb, BYTE ca)
{
	Rect rc = { l, b, r, t };
	Rgba c = { cr, cg, cb, ca };
	((void (__cdecl *)(Rect *, Rgba *))FN_DrawRect)(&rc, &c);
}

#ifndef SEL_OWN_DIAL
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
#endif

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
	FontSetup();
	FontCentre((l.colW - 8) * sx);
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
		FontCentre(l.width * sx);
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

#ifndef SEL_OWN_KEYS
// the radio key held on pad 0, by its mode as CPad::ChangeStationJustDown reads it
static bool
KeyHeld(void)
{
	static const int offs[4] = { 0x08, 0x24, 0x1A, 0x22 };
	BYTE *pad = ((BYTE *(__cdecl *)(int))FN_GetPad)(0);
	WORD mode = *(WORD *)(pad + PAD_MODE);
	return !ControlsOff(pad) && mode < 4 && *(short *)(pad + offs[mode]) != 0;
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
#endif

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

#ifndef SEL_OWN_KEYS
// CPad::ChangeStationJustDown for the music: only the taps SelFrame saw
static bool __fastcall
ChangeStationHook(void *, void *)
{
	bool tap = tapPending && GetTickCount() - tapAt < 500;
	tapPending = false;
	return tap;
}

// the controller's radio button down (from its own state, PCTempJoyState), and kept in NewState while the selector clears it
static bool
SelPadRadio(BYTE *pad, const short *joy)
{
	static const int offs[4] = { 0x08, 0x24, 0x1A, 0x22 };
	WORD mode = *(WORD *)(pad + PAD_MODE);
	return mode < 4 && joy[offs[mode] / 2] != 0;
}
static void
SelPadKeep(BYTE *pad, short *ns, const short *was)
{
	static const int offs[4] = { 0x08, 0x24, 0x1A, 0x22 };
	WORD mode = *(WORD *)(pad + PAD_MODE);
	if(mode < 4) ns[offs[mode] / 2] = was[offs[mode] / 2];
}
#endif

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
	mouseDx += *(float *)(ms + SEL_MOUSE_X) * (!menu && *(BYTE *)ADDR_MouseInvertX ? -1 : 1);
	mouseDy += *(float *)(ms + SEL_MOUSE_Y) * (!menu && *(BYTE *)ADDR_MouseInvertY ? -1 : 1);
	memset(ms, 0, SEL_MOUSE_SIZE);
}

// pad 0 updated from the keyboard and the controller: read for the selector, and while it is open from the controller, cleared but for
// the radio button so the game neither steers nor shoots nor gets out
typedef void (__thiscall *UpdateFn)(void *, int);
static UpdateFn realUpdatePad;
enum { PS_LX = 0, PS_LY = 1, PS_UP = 8, PS_DOWN = 9, PS_LEFT = 10, PS_RIGHT = 11, PS_TRIANGLE = 15, PS_CROSS = 16 };	// CControllerState's
static void __fastcall
UpdatePadHook(void *pad, void *, int n)
{
	BYTE *p = (BYTE *)pad;
	short joy[21];	// PCTempJoyState, which CPad::Update clears once it has read it
	memcpy(joy, p + PAD_JOY, sizeof(joy));
	realUpdatePad(pad, n);
	short *ns = (short *)p;	// NewState
	padNow.up = (SEL_DPAD_VERTICAL && ns[PS_UP]) || ns[PS_LY] < -64;
	padNow.down = (SEL_DPAD_VERTICAL && ns[PS_DOWN]) || ns[PS_LY] > 64;
	padNow.left = ns[PS_LEFT] || ns[PS_LX] < -64;
	padNow.right = ns[PS_RIGHT] || ns[PS_LX] > 64;
	padNow.accept = ns[PS_CROSS] != 0;
	padNow.back = ns[PS_TRIANGLE] != 0;
	padRadio = SelPadRadio(p, joy);
	if(joy[PS_UP] || joy[PS_DOWN] || joy[PS_LEFT] || joy[PS_RIGHT] || joy[PS_CROSS] || joy[PS_TRIANGLE] || joy[PS_LX] < -64 ||
		joy[PS_LX] > 64 || joy[PS_LY] < -64 || joy[PS_LY] > 64)
		padUsed = true;
	if(selOpen && padMode) {
		short was[21];
		memcpy(was, ns, sizeof(was));
		memset(ns, 0, sizeof(was));
		SelPadKeep(p, ns, was);
	}
}
#undef SEL_MOUSE_X
#undef SEL_MOUSE_Y
#undef SEL_MOUSE_SIZE
#undef SEL_DPAD_VERTICAL

