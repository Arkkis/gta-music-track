// menu.cpp -- the plugin's two options as rows of the game's Audio Setup page (the 1.0 exes of GTA III and Vice City).
//
// III, as gta3-coop-asi adds its CO-OP rows: a row of the exe's menu table that "changes page" to a page the PC game never shows; after the menu's Process the plugin
// sees that page, flips the option, and puts the menu back on the Audio Setup page on the same row. The rows' text comes from a hook
// of CText::Get, which the menu asks for every row's label every frame, so the text follows the option.
//
// Vice City, as gtavc-coop-asi adds its CO-OP page: the rows "change page" to the Audio Setup page itself, and a hook of
// CMenuManager::SwitchToNewScreen (every row's page change) sees a change to that page from one of the plugin's rows, flips the option
// and stays. The labels come from the same CText::Get hook.
//
// The hooks chain to whatever was there before (another mod's hook of the same call or function), and nothing is patched unless the
// exe's bytes and menu table are the original's.
#include <windows.h>
#include <string.h>

// The test switches (AGENTS.md): read only in the debug build; the release build (tools/build.sh release) never sees them
#ifdef MUSICTRACK_RELEASE
#define TestEnv(name, buf, size) 0
#else
#define TestEnv(name, buf, size) GetEnvironmentVariableA(name, buf, size)
#endif

void Log(const char *fmt, ...);
void SaveSettings(void);
extern int optSeparate, optCutscenes, optRadio;
wchar_t *RadioText(const char *key);
void RadioInitIII(void);
void RadioInitVC(void);

// a function's entry: a jump to its first `len` bytes, copied, and on; or, if another mod's hook is already there (a jump), to that
static void *
Trampoline(uintptr_t fn, const BYTE *start, int len)
{
	if(*(BYTE *)fn == 0xE9) return (void *)(fn + 5 + *(int *)(fn + 1));
	BYTE *t = (BYTE *)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if(!t) return nullptr;
	memcpy(t, start, len);
	t[len] = 0xE9;
	*(int *)(t + len + 1) = (int)(fn + len - (uintptr_t)(t + len) - 5);
	return t;
}
static bool Hookable(uintptr_t fn, const BYTE *start, int len) { return *(BYTE *)fn == 0xE9 || !memcmp((void *)fn, start, len); }

typedef wchar_t *(__thiscall *TextGetFn)(void *, const char *);
static TextGetFn textGet;
static wchar_t *__fastcall
TextGetHook(void *text, void *, const char *key)
{
	static wchar_t label[3][40];	// the menu keeps the returned text for the frame
	if(wchar_t *name = RadioText(key)) return name;
	if(key && !strcmp(key, "MT_SEP")) {
		wcscpy(label[0], optSeparate ? L"MUSIC ON OWN TRACK: ON" : L"MUSIC ON OWN TRACK: OFF");
		return label[0];
	}
	if(key && !strcmp(key, "MT_CUT")) {
		wcscpy(label[1], optCutscenes ? L"CUTSCENES ON MUSIC TRACK: ON" : L"CUTSCENES ON MUSIC TRACK: OFF");
		return label[1];
	}
	if(key && !strcmp(key, "MT_NET")) {
		wcscpy(label[2], optRadio ? L"INTERNET RADIO: ON" : L"INTERNET RADIO: OFF");
		return label[2];
	}
	return textGet(text, key);
}

// ---- III 1.0
namespace iii {
enum : uintptr_t {
	ADDR_aScreens = 0x611930,	// the menu table: MenuPage[]
	ADDR_FrontEndMenuManager = 0x8F59D8,	// CMenuManager, m_nCurrScreen +0x548, m_nCurrOption +0x54C
	SITE_GameProcess = 0x48C8A4,	// CGame::Process's call of FrontEndMenuManager.Process (the pause menu)
	SITE_FrontendIdle = 0x48E721,	// FrontendIdle's call of FrontEndMenuManager.Process (the main menu)
	FN_CText_Get = 0x52C5A0,
};
struct MenuRow { int action; char name[8]; int slot, target; };
struct MenuPage { char name[8]; int shown, prev[2], parent[2]; MenuRow row[18]; };
enum { pageAudio = 5, pageSeparate = 22, pageCutscenes = 23, pageRadio = 25, rowAt = 6, actChange = 2 };	// 22, 23, 25: PS2 memory card pages

static int &Screen(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x548); }
static int &Option(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x54C); }

typedef void (__thiscall *ProcessFn)(void *);
static ProcessFn gameProcess, idleProcess;
static void
AfterProcess(void)
{
	int &screen = Screen();
	if(screen != pageSeparate && screen != pageCutscenes && screen != pageRadio) return;
	int *opt = screen == pageSeparate ? &optSeparate : screen == pageCutscenes ? &optCutscenes : &optRadio;
	*opt = !*opt;
	Option() = screen == pageSeparate ? rowAt : screen == pageCutscenes ? rowAt + 1 : rowAt + 2;
	screen = pageAudio;
	SaveSettings();
}
static void __fastcall GameProcessHook(void *menu, void *) { gameProcess(menu); AfterProcess(); }
static void __fastcall IdleProcessHook(void *menu, void *) { idleProcess(menu); AfterProcess(); }

}

static uintptr_t RelTarget(uintptr_t at) { return at + 5 + *(int *)(at + 1); }
static void
Rel32(uintptr_t at, BYTE op, const void *to)
{
	DWORD prot;
	VirtualProtect((void *)at, 5, PAGE_EXECUTE_READWRITE, &prot);
	*(BYTE *)at = op;
	*(int *)(at + 1) = (int)((uintptr_t)to - at - 5);
	VirtualProtect((void *)at, 5, prot, &prot);
	FlushInstructionCache(GetCurrentProcess(), (void *)at, 5);
}

void
MenuInitIII(void)
{
	using namespace iii;
	MenuPage *pages = (MenuPage *)ADDR_aScreens;
	MenuPage &audio = pages[pageAudio];
	static const BYTE textGetStart[5] = { 0x8B, 0x44, 0x24, 0x04, 0x50 };	// mov eax, [esp+4]; push eax
	BYTE *tg = (BYTE *)FN_CText_Get;
	if(strcmp(audio.name, "FET_AUD") || strcmp(audio.row[rowAt].name, "FET_DEF") || strcmp(audio.row[rowAt + 1].name, "FEDS_TB") ||
		audio.row[15].action || audio.row[16].action || audio.row[17].action || audio.row[15].name[0] || audio.row[16].name[0] ||
		audio.row[17].name[0] ||
		*(BYTE *)SITE_GameProcess != 0xE8 || *(BYTE *)SITE_FrontendIdle != 0xE8 || (tg[0] != 0xE9 && memcmp(tg, textGetStart, 5))) {
		Log("menu: the exe or its menu table is not the original's (another mod changed it): no menu rows");
		return;
	}
	if(!(textGet = (TextGetFn)Trampoline(FN_CText_Get, textGetStart, 5))) return;
	Rel32(FN_CText_Get, 0xE9, (void *)TextGetHook);
	gameProcess = (ProcessFn)RelTarget(SITE_GameProcess);
	idleProcess = (ProcessFn)RelTarget(SITE_FrontendIdle);
	Rel32(SITE_GameProcess, 0xE8, (void *)GameProcessHook);
	Rel32(SITE_FrontendIdle, 0xE8, (void *)IdleProcessHook);

	DWORD prot;
	VirtualProtect(&audio, sizeof(audio), PAGE_READWRITE, &prot);
	memmove(&audio.row[rowAt + 3], &audio.row[rowAt], (15 - rowAt) * sizeof(MenuRow));
	audio.row[rowAt] = { actChange, "MT_SEP", 0, pageSeparate };
	audio.row[rowAt + 1] = { actChange, "MT_CUT", 0, pageCutscenes };
	audio.row[rowAt + 2] = { actChange, "MT_NET", 0, pageRadio };
	VirtualProtect(&audio, sizeof(audio), prot, &prot);
	Log("menu: three rows on the Audio Setup page");
	RadioInitIII();
}

// test only (musictrack.cpp's MUSICTRACK_TEST_MENU): step 0 opens the Audio Setup page on the first row; with MUSICTRACK_TEST_MENU=2
// steps 1-4 pick the rows (separate, cutscenes, separate, cutscenes) as the exe's CHANGEMENU would
void
MenuTestIII(int step)
{
	using namespace iii;
	if(!textGet) return;
	if(step == 0) { Screen() = pageAudio; Option() = rowAt; Log("test: Audio Setup page open"); return; }
	char v[4];
	if(step > 4 || !TestEnv("MUSICTRACK_TEST_MENU", v, sizeof(v)) || v[0] != '2') return;
	Screen() = step & 1 ? pageSeparate : pageCutscenes;
	Log("test: picked row %d", step & 1 ? rowAt : rowAt + 1);
}

// ---- Vice City 1.0
namespace vc {
#pragma pack(push, 1)
struct MenuRow { short action; char name[8]; signed char slot, target; unsigned short x, y; BYTE align, pad; };
struct MenuPage { char name[8]; signed char prev, parent; MenuRow row[12]; };
#pragma pack(pop)
static_assert(sizeof(MenuPage) == 0xE2, "aScreens page");
enum : uintptr_t {
	ADDR_aScreens = 0x6D8B70,
	ADDR_FrontEndMenuManager = 0x869630,	// CMenuManager, m_nCurrScreen +0xF8, m_nCurrOption +0x30
	FN_SwitchToNewScreen = 0x4983EF,	// CMenuManager::SwitchToNewScreen(int8 screen), thiscall
	FN_CText_Get = 0x584F30,
};
enum { pageAudio = 3, rowAt = 7, actChange = 4 };
static int &Screen(void) { return *(int *)(ADDR_FrontEndMenuManager + 0xF8); }
static int &Option(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x30); }
typedef void (__thiscall *SwitchFn)(void *, signed char);
static SwitchFn switchScreen;

static void __fastcall
SwitchHook(void *menu, void *, signed char to)
{
	int option = Option();
	if(to == pageAudio && Screen() == pageAudio && option >= rowAt && option <= rowAt + 2) {
		int *opt = option == rowAt ? &optSeparate : option == rowAt + 1 ? &optCutscenes : &optRadio;
		*opt = !*opt;
		SaveSettings();
		return;	// the page stays, on the row
	}
	switchScreen(menu, to);
}
}

void
MenuInitVC(void)
{
	using namespace vc;
	MenuPage &audio = ((MenuPage *)ADDR_aScreens)[pageAudio];
	static const BYTE switchStart[8] = { 0x53, 0x55, 0x89, 0xCD, 0x8B, 0x5C, 0x24, 0x0C };	// push ebx; push ebp; mov ebp, ecx; mov ebx, [esp+0Ch]
	static const BYTE textGetStart[7] = { 0x53, 0x55, 0x89, 0xCB, 0x83, 0xEC, 0x40 };	// push ebx; push ebp; mov ebx, ecx; sub esp, 40h
	if(strcmp(audio.name, "FEH_AUD") || strcmp(audio.row[rowAt - 1].name, "FEA_RSS") || strcmp(audio.row[rowAt].name, "FET_DEF") ||
		strcmp(audio.row[rowAt + 1].name, "FEDS_TB") || audio.row[9].action || audio.row[10].action || audio.row[11].action ||
		audio.row[9].name[0] || audio.row[10].name[0] || audio.row[11].name[0] || !Hookable(FN_SwitchToNewScreen, switchStart, 8) || !Hookable(FN_CText_Get, textGetStart, 7)) {
		Log("menu: the exe or its menu table is not the original's (another mod changed it): no menu rows");
		return;
	}
	switchScreen = (SwitchFn)Trampoline(FN_SwitchToNewScreen, switchStart, 8);
	textGet = (TextGetFn)Trampoline(FN_CText_Get, textGetStart, 7);
	if(!switchScreen || !textGet) return;
	Rel32(FN_SwitchToNewScreen, 0xE9, (void *)SwitchHook);
	Rel32(FN_CText_Get, 0xE9, (void *)TextGetHook);

	DWORD prot;
	VirtualProtect(&audio, sizeof(audio), PAGE_READWRITE, &prot);
	memmove(&audio.row[rowAt + 3], &audio.row[rowAt], (9 - rowAt) * sizeof(MenuRow));
	// Left aligned like the rows above, under the radio station picker, which the page draws at a fixed place below the Radio
	// Station row; Restore Defaults and Back move down a little and closer, to make room (menu units, 640 x 448).
	MenuRow &def = audio.row[rowAt + 3], &back = audio.row[rowAt + 4];
	audio.row[rowAt] = { actChange, "MT_SEP", 0, pageAudio, 40, 340, audio.row[rowAt - 1].align, 0 };
	audio.row[rowAt + 1] = { actChange, "MT_CUT", 0, pageAudio, 40, 361, audio.row[rowAt - 1].align, 0 };
	audio.row[rowAt + 2] = { actChange, "MT_NET", 0, pageAudio, 40, 382, audio.row[rowAt - 1].align, 0 };
	def.y = 405;
	if(!back.x && !back.y) { back.x = def.x; back.y = 426; back.align = def.align; }
	VirtualProtect(&audio, sizeof(audio), prot, &prot);
	Log("menu: three rows on the Audio Setup page");
	RadioInitVC();
}

// test only (musictrack.cpp's MUSICTRACK_TEST_MENU): step 0 opens the Audio Setup page on the first row; with MUSICTRACK_TEST_MENU=2
// steps 1-4 pick the rows (separate, cutscenes, separate, cutscenes) as the rows' action does
void
MenuTestVC(int step)
{
	using namespace vc;
	if(!switchScreen) return;
	SwitchFn sw = (SwitchFn)FN_SwitchToNewScreen;	// through the hook, as the menu calls it
	if(step == 0) { sw((void *)ADDR_FrontEndMenuManager, pageAudio); Option() = rowAt; Log("test: Audio Setup page open"); return; }
	char v[4];
	if(step > 4 || !TestEnv("MUSICTRACK_TEST_MENU", v, sizeof(v)) || v[0] != '2') return;
	Option() = step & 1 ? rowAt : rowAt + 1;
	Log("test: picked row %d", Option());
	sw((void *)ADDR_FrontEndMenuManager, pageAudio);
}
