// menu.cpp -- the plugin's two options as rows of the game's Audio Setup page (GTA III 1.0 only), as gta3-coop-asi adds its CO-OP
// rows: a row of the exe's menu table that "changes page" to a page the PC game never shows; after the menu's Process the plugin
// sees that page, flips the option, and puts the menu back on the Audio Setup page on the same row. The rows' text comes from a hook
// of CText::Get, which the menu asks for every row's label every frame, so the text follows the option.
//
// The hooks chain to whatever was there before (another mod's hook of the same call or function), and nothing is patched unless the
// exe's bytes and menu table are the original's.
#include <windows.h>
#include <string.h>

void Log(const char *fmt, ...);
void SaveSettings(void);
extern int optSeparate, optCutscenes;

// III 1.0
enum : uintptr_t {
	ADDR_aScreens = 0x611930,	// the menu table: MenuPage[]
	ADDR_FrontEndMenuManager = 0x8F59D8,	// CMenuManager, m_nCurrScreen +0x548, m_nCurrOption +0x54C
	SITE_GameProcess = 0x48C8A4,	// CGame::Process's call of FrontEndMenuManager.Process (the pause menu)
	SITE_FrontendIdle = 0x48E721,	// FrontendIdle's call of FrontEndMenuManager.Process (the main menu)
	FN_CText_Get = 0x52C5A0,
};
struct MenuRow { int action; char name[8]; int slot, target; };
struct MenuPage { char name[8]; int shown, prev[2], parent[2]; MenuRow row[18]; };
enum { pageAudio = 5, pageSeparate = 22, pageCutscenes = 23, rowAt = 6, actChange = 2 };	// 22, 23: the PS2's save failed pages

static int &Screen(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x548); }
static int &Option(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x54C); }

typedef void (__thiscall *ProcessFn)(void *);
static ProcessFn gameProcess, idleProcess;
typedef wchar_t *(__thiscall *TextGetFn)(void *, const char *);
static TextGetFn textGet;

static void
AfterProcess(void)
{
	int &screen = Screen();
	if(screen != pageSeparate && screen != pageCutscenes) return;
	int *opt = screen == pageSeparate ? &optSeparate : &optCutscenes;
	*opt = !*opt;
	Option() = screen == pageSeparate ? rowAt : rowAt + 1;
	screen = pageAudio;
	SaveSettings();
}
static void __fastcall GameProcessHook(void *menu, void *) { gameProcess(menu); AfterProcess(); }
static void __fastcall IdleProcessHook(void *menu, void *) { idleProcess(menu); AfterProcess(); }

static wchar_t *__fastcall
TextGetHook(void *text, void *, const char *key)
{
	static wchar_t label[2][40];	// the menu keeps the returned text for the frame
	if(key && !strcmp(key, "MT_SEP")) {
		wcscpy(label[0], optSeparate ? L"MUSIC ON OWN TRACK: ON" : L"MUSIC ON OWN TRACK: OFF");
		return label[0];
	}
	if(key && !strcmp(key, "MT_CUT")) {
		wcscpy(label[1], optCutscenes ? L"CUTSCENES ON MUSIC TRACK: ON" : L"CUTSCENES ON MUSIC TRACK: OFF");
		return label[1];
	}
	return textGet(text, key);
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
MenuInit(void)
{
	MenuPage *pages = (MenuPage *)ADDR_aScreens;
	MenuPage &audio = pages[pageAudio];
	static const BYTE textGetStart[5] = { 0x8B, 0x44, 0x24, 0x04, 0x50 };	// mov eax, [esp+4]; push eax
	BYTE *tg = (BYTE *)FN_CText_Get;
	if(strcmp(audio.name, "FET_AUD") || strcmp(audio.row[rowAt].name, "FET_DEF") || strcmp(audio.row[rowAt + 1].name, "FEDS_TB") ||
		audio.row[16].action || audio.row[17].action || audio.row[16].name[0] || audio.row[17].name[0] ||
		*(BYTE *)SITE_GameProcess != 0xE8 || *(BYTE *)SITE_FrontendIdle != 0xE8 || (tg[0] != 0xE9 && memcmp(tg, textGetStart, 5))) {
		Log("menu: the exe or its menu table is not the original's (another mod changed it): no menu rows");
		return;
	}
	// CText::Get: the original's first 5 bytes and a jump on, or what another mod's hook jumps to
	if(tg[0] == 0xE9) textGet = (TextGetFn)RelTarget(FN_CText_Get);
	else {
		BYTE *t = (BYTE *)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
		if(!t) return;
		memcpy(t, textGetStart, 5);
		Rel32((uintptr_t)t + 5, 0xE9, (void *)(FN_CText_Get + 5));
		textGet = (TextGetFn)t;
	}
	Rel32(FN_CText_Get, 0xE9, (void *)TextGetHook);
	gameProcess = (ProcessFn)RelTarget(SITE_GameProcess);
	idleProcess = (ProcessFn)RelTarget(SITE_FrontendIdle);
	Rel32(SITE_GameProcess, 0xE8, (void *)GameProcessHook);
	Rel32(SITE_FrontendIdle, 0xE8, (void *)IdleProcessHook);

	DWORD prot;
	VirtualProtect(&audio, sizeof(audio), PAGE_READWRITE, &prot);
	memmove(&audio.row[rowAt + 2], &audio.row[rowAt], (16 - rowAt) * sizeof(MenuRow));
	audio.row[rowAt] = { actChange, "MT_SEP", 0, pageSeparate };
	audio.row[rowAt + 1] = { actChange, "MT_CUT", 0, pageCutscenes };
	VirtualProtect(&audio, sizeof(audio), prot, &prot);
	Log("menu: two rows on the Audio Setup page");
}

// test only (musictrack.cpp's MUSICTRACK_TEST_MENU): step 0 opens the Audio Setup page on the first row; with MUSICTRACK_TEST_MENU=2
// steps 1-4 pick the rows (separate, cutscenes, separate, cutscenes) as the exe's CHANGEMENU would
void
MenuTest(int step)
{
	if(!textGet) return;
	if(step == 0) { Screen() = pageAudio; Option() = rowAt; Log("test: Audio Setup page open"); return; }
	char v[4];
	if(step > 4 || !GetEnvironmentVariableA("MUSICTRACK_TEST_MENU", v, sizeof(v)) || v[0] != '2') return;
	Screen() = step & 1 ? pageSeparate : pageCutscenes;
	Log("test: picked row %d", step & 1 ? rowAt : rowAt + 1);
}
