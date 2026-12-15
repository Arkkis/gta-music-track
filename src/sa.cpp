// sa.cpp -- San Andreas 1.0 (US): the music to the helper, and the two options in the Audio Setup menu page.
//
// San Andreas has its own audio engine on DirectSound 8. Everything streamed (the radio stations and user tracks, mission and score
// music, the jingles, the menu, intro and credits music, interiors' music and the cutscenes' soundtracks) plays on one streaming
// channel: a single looping DirectSound buffer (48 kHz, 16 bit, stereo, two halves), which the game fills from its decoder as the play
// cursor passes. The plugin hooks the one call of CAEStreamingChannel::Initialise and puts a buffer of its own in front of the one the
// channel made. That buffer passes every call on, so the game's DirectSound device, listener, primary buffer and every other sound
// stay exactly as they were; it keeps a copy of what the game writes, and a thread of its own sends what the real play cursor passes
// over to the helper, at the game's volume, frequency and bass EQ, while the real buffer plays at the lowest volume. With the option
// off, the helper gone, or a cutscene playing (without the cutscenes option), the real buffer plays at the game's volume instead.
//
// The menu rows work as Vice City's (menu.cpp): rows that "change page" to the Audio Setup page itself, seen by a hook of
// CMenuManager::SwitchToNewScreen, and their labels from a hook of CText::Get (San Andreas' text is 8 bit).
#define DIRECTSOUND_VERSION 0x0800
#include <windows.h>
#include <mmsystem.h>
#include <dsound.h>
#include <string.h>
#include <math.h>
#include "ring.h"

void Log(const char *fmt, ...);
void SaveSettings(void);
bool HelperAlive(void);
MusicRing *MusicRingPtr(void);
extern int optSeparate, optCutscenes, optRadio;
char *RadioTextA(const char *key);
void RadioInitSA(void);

namespace {

enum : uintptr_t {
	SITE_StreamingInit = 0x4D9A9A,	// CAEAudioHardware::Initialise's call of CAEStreamingChannel::Initialise (thiscall)
	FN_StreamingInit = 0x4F22F0,
	ADDR_CutsceneRunning = 0xB5F851,	// CCutsceneMgr::ms_running
	ADDR_aScreens = 0x8CE008,
	ADDR_FrontEndMenuManager = 0xBA6748,	// CMenuManager, m_nCurrentScreen (int8) +0x15D, m_nCurrentScreenItem +0x54
	FN_SwitchToNewScreen = 0x573680,	// CMenuManager::SwitchToNewScreen(int8 screen), thiscall
	FN_CText_Get = 0x6A0050,	// CText::Get(const char *key), thiscall; 8 bit text
	CHANNEL_BUFFER_OFFSET = 8,	// CAEAudioChannel: vtable, IDirectSound *, IDirectSoundBuffer(8) *
	OUT_RATE = 48000,
};

const GUID kIID_IDirectSoundBuffer = { 0x279AFA85, 0x4981, 0x11CE, { 0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60 } };
const GUID kIID_IDirectSoundBuffer8 = { 0x6825a449, 0x7524, 0x4d82, { 0x92, 0x0f, 0x50, 0xe3, 0x6a, 0xb3, 0xab, 0x1e } };
const GUID kIID_IDirectSoundFXParamEq = { 0xc03ca9fe, 0xfe90, 0x4204, { 0x80, 0x78, 0x82, 0x33, 0x4c, 0xd1, 0x77, 0xda } };
const GUID kIID_IUnknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

CRITICAL_SECTION cs;	// the buffer's state, between the game's threads (its own and the fade thread) and the pump

// a peaking EQ band (RBJ), per channel
struct Band {
	bool on = false, dirty = false;
	DSFXParamEq p = {};
	double b0, b1, b2, a1, a2;
	double z[2][2] = {};
	void Compute(void)
	{
		dirty = false;
		on = p.fGain != 0;
		if(!on) return;
		double f = p.fCenter < OUT_RATE / 2 - 100 ? p.fCenter : OUT_RATE / 2 - 100;
		double A = pow(10.0, p.fGain / 40.0), w = 2 * 3.14159265358979 * f / OUT_RATE, s = sin(w), c = cos(w);
		double alpha = s * sinh(log(2.0) / 2 * (p.fBandwidth / 12.0) * w / s);
		double a0 = 1 + alpha / A;
		b0 = (1 + alpha * A) / a0;
		b1 = -2 * c / a0;
		b2 = (1 - alpha * A) / a0;
		a1 = -2 * c / a0;
		a2 = (1 - alpha / A) / a0;
		memset(z, 0, sizeof(z));
	}
	double Run(int ch, double x)	// transposed direct form II
	{
		double y = b0 * x + z[ch][0];
		z[ch][0] = b1 * x - a1 * y + z[ch][1];
		z[ch][1] = b2 * x - a2 * y;
		return y;
	}
};

struct MusicBuffer;
MusicBuffer *current;	// the streaming channel's, while it lives

struct MusicBuffer : IDirectSoundBuffer8 {
	LONG refs = 1;
	IDirectSoundBuffer8 *real;	// the game takes CreateSoundBuffer's result as an IDirectSoundBuffer8 without asking; so do we
	BYTE *shadow = nullptr;	// what the game wrote, at the same places
	DWORD size = 0;
	LONG volume = 0;	// the game's
	bool toHelper = false;	// the real buffer is at the lowest volume, the music goes to the helper
	void *lock1 = nullptr, *lock2 = nullptr;
	DWORD lockAt = 0;
	bool havePos = false;
	DWORD lastPos = 0;
	int fxCount = 0;
	Band eq[2];
	// the resampler: the last input frame, and where the next output frame is after it (in input frames)
	double prev[2] = {}, phase = 0;

	explicit MusicBuffer(IDirectSoundBuffer8 *r) : real(r) {}

	// the pump: what the play cursor passed over since the last time, to the ring
	void Pump(MusicRing *ring)
	{
		bool cut = *(volatile BYTE *)ADDR_CutsceneRunning != 0;
		bool want = optSeparate && HelperAlive() && !(cut && !optCutscenes);
		if(want != toHelper) {
			toHelper = want;
			real->SetVolume(toHelper ? DSBVOLUME_MIN : volume);
			Log("music %s", toHelper ? "to the helper" : "in the game");
		}
		DWORD status = 0, play = 0, freq = 0;
		if(FAILED(real->GetStatus(&status)) || !(status & DSBSTATUS_PLAYING) || FAILED(real->GetCurrentPosition(&play, nullptr))) {
			havePos = false;
			return;
		}
		play &= ~3u;
		if(!havePos) { havePos = true; lastPos = play; return; }
		DWORD n = (play + size - lastPos) % size;
		if(n > size / 2) { lastPos = play; return; }	// a jump the game did not tell us of
		if(FAILED(real->GetFrequency(&freq)) || !freq) freq = OUT_RATE;
		DWORD from = lastPos;
		lastPos = play;
		if(!toHelper || !n) return;

		double gain = volume <= DSBVOLUME_MIN ? 0 : pow(10.0, volume / 2000.0), step = (double)freq / OUT_RATE;
		for(Band &b : eq) if(b.dirty) b.Compute();
		ULONG w = ring->write;
		for(DWORD i = 0; i < n; i += 4) {
			const short *s = (const short *)(shadow + (from + i) % size);
			double x[2] = { (double)s[0], (double)s[1] };
			while(phase < 1) {
				short *d = (short *)(ring->data + w % MUSICRING_SIZE);
				for(int c = 0; c < 2; c++) {
					double y = prev[c] + (x[c] - prev[c]) * phase;
					for(Band &b : eq) if(b.on) y = b.Run(c, y);
					y *= gain;
					d[c] = (short)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
				}
				w += 4;
				phase += step;
			}
			phase -= 1;
			prev[0] = x[0];
			prev[1] = x[1];
		}
		MemoryBarrier();
		ring->write = w;
	}

	// IUnknown
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if(id == kIID_IUnknown || id == kIID_IDirectSoundBuffer || id == kIID_IDirectSoundBuffer8) { AddRef(); *out = this; return S_OK; }
		return real->QueryInterface(id, out);
	}
	ULONG STDMETHODCALLTYPE AddRef(void) override { return InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release(void) override
	{
		EnterCriticalSection(&cs);
		LONG n = InterlockedDecrement(&refs);
		if(!n) {
			if(current == this) current = nullptr;
			real->Release();
			delete[] shadow;
			Log("music buffer closed");
		}
		LeaveCriticalSection(&cs);
		if(!n) delete this;
		return n;
	}
	// IDirectSoundBuffer
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS c) override { return real->GetCaps(c); }
	HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD p, LPDWORD w) override { return real->GetCurrentPosition(p, w); }
	HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX f, DWORD n, LPDWORD w) override { return real->GetFormat(f, n, w); }
	HRESULT STDMETHODCALLTYPE GetVolume(LPLONG v) override { if(!v) return DSERR_INVALIDPARAM; *v = volume; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetPan(LPLONG p) override { return real->GetPan(p); }
	HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD f) override { return real->GetFrequency(f); }
	HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD s) override { return real->GetStatus(s); }
	HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND ds, LPCDSBUFFERDESC d) override { return real->Initialize(ds, d); }
	HRESULT STDMETHODCALLTYPE Lock(DWORD at, DWORD bytes, LPVOID *p1, LPDWORD n1, LPVOID *p2, LPDWORD n2, DWORD flags) override
	{
		EnterCriticalSection(&cs);
		HRESULT hr = real->Lock(at, bytes, p1, n1, p2, n2, flags);
		if(SUCCEEDED(hr)) {
			if(flags & DSBLOCK_ENTIREBUFFER) at = 0;
			else if(flags & DSBLOCK_FROMWRITECURSOR) { DWORD w = 0; real->GetCurrentPosition(nullptr, &w); at = w; }
			lockAt = at % size;
			lock1 = p1 ? *p1 : nullptr;
			lock2 = p2 ? *p2 : nullptr;
		}
		LeaveCriticalSection(&cs);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE Play(DWORD r, DWORD p, DWORD f) override { return real->Play(r, p, f); }
	HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD p) override
	{
		EnterCriticalSection(&cs);
		HRESULT hr = real->SetCurrentPosition(p);
		havePos = false;
		LeaveCriticalSection(&cs);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX f) override { return real->SetFormat(f); }
	HRESULT STDMETHODCALLTYPE SetVolume(LONG v) override
	{
		EnterCriticalSection(&cs);
		volume = v;
		HRESULT hr = toHelper ? DS_OK : real->SetVolume(v);
		LeaveCriticalSection(&cs);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE SetPan(LONG p) override { return real->SetPan(p); }
	HRESULT STDMETHODCALLTYPE SetFrequency(DWORD f) override { return real->SetFrequency(f); }
	HRESULT STDMETHODCALLTYPE Stop(void) override { return real->Stop(); }
	HRESULT STDMETHODCALLTYPE Unlock(LPVOID p1, DWORD n1, LPVOID p2, DWORD n2) override
	{
		EnterCriticalSection(&cs);
		if(p1 && p1 == lock1 && n1 && lockAt + n1 <= size) memcpy(shadow + lockAt, p1, n1);
		if(p2 && p2 == lock2 && n2 && n2 <= size) memcpy(shadow, p2, n2);
		lock1 = lock2 = nullptr;
		HRESULT hr = real->Unlock(p1, n1, p2, n2);
		LeaveCriticalSection(&cs);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE Restore(void) override { return real->Restore(); }
	// IDirectSoundBuffer8
	HRESULT STDMETHODCALLTYPE SetFX(DWORD n, LPDSEFFECTDESC d, LPDWORD r) override
	{
		EnterCriticalSection(&cs);
		HRESULT hr = real->SetFX(n, d, r);
		if(SUCCEEDED(hr)) {
			fxCount = (int)n;
			for(Band &b : eq) b = Band();
		}
		LeaveCriticalSection(&cs);
		return hr;
	}
	HRESULT STDMETHODCALLTYPE AcquireResources(DWORD f, DWORD n, LPDWORD r) override { return real->AcquireResources(f, n, r); }
	HRESULT STDMETHODCALLTYPE GetObjectInPath(REFGUID obj, DWORD i, REFGUID id, LPVOID *out) override;
};

// the bass EQ's bands as the game sets them: kept for the music sent to the helper, and passed on to the real buffer's
struct EqBand : IDirectSoundFXParamEq {
	LONG refs = 1;
	MusicBuffer *buf;
	int index;
	IDirectSoundFXParamEq *real;
	EqBand(MusicBuffer *b, int i, IDirectSoundFXParamEq *r) : buf(b), index(i), real(r) { buf->AddRef(); }

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if(id == kIID_IUnknown || id == kIID_IDirectSoundFXParamEq) { AddRef(); *out = this; return S_OK; }
		if(real) return real->QueryInterface(id, out);
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef(void) override { return InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release(void) override
	{
		LONG n = InterlockedDecrement(&refs);
		if(!n) {
			if(real) real->Release();
			buf->Release();
			delete this;
		}
		return n;
	}
	HRESULT STDMETHODCALLTYPE SetAllParameters(LPCDSFXParamEq p) override
	{
		if(!p) return E_POINTER;
		EnterCriticalSection(&cs);
		buf->eq[index].p = *p;
		buf->eq[index].dirty = true;
		LeaveCriticalSection(&cs);
		return real ? real->SetAllParameters(p) : S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetAllParameters(LPDSFXParamEq p) override
	{
		if(real) return real->GetAllParameters(p);
		if(!p) return E_POINTER;
		*p = buf->eq[index].p;
		return S_OK;
	}
};

HRESULT STDMETHODCALLTYPE
MusicBuffer::GetObjectInPath(REFGUID obj, DWORD i, REFGUID id, LPVOID *out)
{
	if(!out) return E_POINTER;
	IDirectSoundFXParamEq *r = nullptr;
	HRESULT hr = real->GetObjectInPath(obj, i, id, (LPVOID *)&r);
	// the game does not check the answer after SetFX succeeded: a band of ours whether or not the real buffer has one
	if(id == kIID_IDirectSoundFXParamEq && i < 2 && (SUCCEEDED(hr) || fxCount > (int)i)) {
		*out = static_cast<IDirectSoundFXParamEq *>(new EqBand(this, (int)i, SUCCEEDED(hr) ? r : nullptr));
		return S_OK;
	}
	*out = SUCCEEDED(hr) ? r : nullptr;
	return hr;
}

DWORD WINAPI
PumpThread(LPVOID)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	MusicRing *ring = MusicRingPtr();
	for(;; Sleep(5)) {
		EnterCriticalSection(&cs);
		if(current) current->Pump(ring);
		LeaveCriticalSection(&cs);
	}
}

typedef void (__thiscall *StreamingInitFn)(void *);
StreamingInitFn streamingInit;
void __fastcall
StreamingInitHook(void *channel, void *)
{
	streamingInit(channel);
	IDirectSoundBuffer8 *&slot = *(IDirectSoundBuffer8 **)((BYTE *)channel + CHANNEL_BUFFER_OFFSET);
	if(!slot) { Log("the game has no streaming buffer (no sound card?): nothing to do"); return; }
	DSBCAPS caps = { sizeof(caps) };
	WAVEFORMATEX f = {};
	if(FAILED(slot->GetCaps(&caps)) || FAILED(slot->GetFormat(&f, sizeof(f), nullptr)) || f.wFormatTag != WAVE_FORMAT_PCM ||
		f.nChannels != 2 || f.wBitsPerSample != 16 || !caps.dwBufferBytes || caps.dwBufferBytes % 4) {
		Log("the streaming buffer is not the one expected (%lu bytes, %u channels, %u bit): the music stays in the game", caps.dwBufferBytes,
			f.nChannels, f.wBitsPerSample);
		return;
	}
	MusicBuffer *b = new MusicBuffer(slot);
	b->size = caps.dwBufferBytes;
	b->shadow = new BYTE[b->size]();
	slot->GetVolume(&b->volume);
	EnterCriticalSection(&cs);
	current = b;
	slot = b;
	LeaveCriticalSection(&cs);
	Log("music buffer: %lu bytes, %lu Hz", b->size, f.nSamplesPerSec);
}

uintptr_t RelTarget(uintptr_t at) { return at + 5 + *(int *)(at + 1); }
void
Rel32(uintptr_t at, BYTE op, const void *to)
{
	DWORD prot;
	VirtualProtect((void *)at, 5, PAGE_EXECUTE_READWRITE, &prot);
	*(BYTE *)at = op;
	*(int *)(at + 1) = (int)((uintptr_t)to - at - 5);
	VirtualProtect((void *)at, 5, prot, &prot);
	FlushInstructionCache(GetCurrentProcess(), (void *)at, 5);
}
// a function's entry: a jump to its first `len` bytes, copied, and on; or, if another mod's hook is already there (a jump), to that
void *
Trampoline(uintptr_t fn, const BYTE *start, int len)
{
	if(*(BYTE *)fn == 0xE9) return (void *)RelTarget(fn);
	BYTE *t = (BYTE *)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	if(!t) return nullptr;
	memcpy(t, start, len);
	t[len] = 0xE9;
	*(int *)(t + len + 1) = (int)(fn + len - (uintptr_t)(t + len) - 5);
	return t;
}
bool Hookable(uintptr_t fn, const BYTE *start, int len) { return *(BYTE *)fn == 0xE9 || !memcmp((void *)fn, start, len); }

// ---- the menu
#pragma pack(push, 1)
struct MenuRow { signed char action; char name[8]; signed char type, target; BYTE pad; unsigned short x, y; signed char align; BYTE pad2; };
struct MenuPage { char name[8]; signed char parent, start; MenuRow row[12]; };
#pragma pack(pop)
static_assert(sizeof(MenuRow) == 0x12 && sizeof(MenuPage) == 0xE2, "aScreens");
enum { pageAudio = 3, rowAt = 6, actMenu = 5, alignLeft = 1 };

signed char &Screen(void) { return *(signed char *)(ADDR_FrontEndMenuManager + 0x15D); }
int &Option(void) { return *(int *)(ADDR_FrontEndMenuManager + 0x54); }

typedef void (__thiscall *SwitchFn)(void *, signed char);
SwitchFn switchScreen;
void __fastcall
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

typedef char *(__thiscall *TextGetFn)(void *, const char *);
TextGetFn textGet;
char *__fastcall
TextGetHook(void *text, void *, const char *key)
{
	if(char *n = RadioTextA(key)) return n;	// radio off's name while the game shows one of our stations
	static char label[3][40];	// the menu keeps the returned text for the frame
	if(key && !strcmp(key, "MT_SEP")) {
		strcpy(label[0], optSeparate ? "Music on own track: On" : "Music on own track: Off");
		return label[0];
	}
	if(key && !strcmp(key, "MT_CUT")) {
		strcpy(label[1], optCutscenes ? "Cutscenes on music track: On" : "Cutscenes on music track: Off");
		return label[1];
	}
	if(key && !strcmp(key, "MT_NET")) {
		strcpy(label[2], optRadio ? "Internet radio: On" : "Internet radio: Off");
		return label[2];
	}
	return textGet(text, key);
}

}

void
SaInit(void)
{
	MusicRing *ring = MusicRingPtr();
	if(*(BYTE *)SITE_StreamingInit != 0xE8 || !ring) { Log("the exe's streaming channel call is not the original's: the music stays in the game"); return; }
	if(RelTarget(SITE_StreamingInit) != FN_StreamingInit) Log("another mod hooks the streaming channel's start: chained");
	InitializeCriticalSection(&cs);
	ring->rate = OUT_RATE;
	ring->chans = 2;
	ring->bits = 16;
	MemoryBarrier();
	InterlockedIncrement(&ring->format);
	streamingInit = (StreamingInitFn)RelTarget(SITE_StreamingInit);
	Rel32(SITE_StreamingInit, 0xE8, (void *)StreamingInitHook);
	CloseHandle(CreateThread(nullptr, 0, PumpThread, nullptr, 0, nullptr));
	Log("hooks in");
}

void
MenuInitSA(void)
{
	MenuPage &audio = ((MenuPage *)ADDR_aScreens)[pageAudio];
	static const BYTE switchStart[9] = { 0x56, 0x8B, 0xF1, 0x8A, 0x86, 0x5D, 0x01, 0x00, 0x00 };	// push esi; mov esi, ecx; mov al, [esi+15Dh]
	static const BYTE textGetStart[5] = { 0x83, 0xEC, 0x20, 0x56, 0x57 };	// sub esp, 20h; push esi; push edi
	if(strcmp(audio.name, "FEH_AUD") || strcmp(audio.row[rowAt - 1].name, "FEA_RSS") || strcmp(audio.row[rowAt].name, "FET_DEF") ||
		strcmp(audio.row[rowAt + 1].name, "FEDS_TB") || audio.row[rowAt - 1].x != 57 || audio.row[rowAt - 1].y != 260 ||
		audio.row[rowAt].x != 320 || audio.row[rowAt].y != 367 || audio.row[9].action || audio.row[9].name[0] || audio.row[10].action || audio.row[11].action || audio.row[10].name[0] ||
		audio.row[11].name[0] || !Hookable(FN_SwitchToNewScreen, switchStart, 9) || !Hookable(FN_CText_Get, textGetStart, 5)) {
		Log("menu: the exe or its menu table is not the original's (another mod changed it): no menu rows");
		return;
	}
	switchScreen = (SwitchFn)Trampoline(FN_SwitchToNewScreen, switchStart, 9);
	textGet = (TextGetFn)Trampoline(FN_CText_Get, textGetStart, 5);
	if(!switchScreen || !textGet) return;
	Rel32(FN_SwitchToNewScreen, 0xE9, (void *)SwitchHook);
	Rel32(FN_CText_Get, 0xE9, (void *)TextGetHook);

	DWORD prot;
	VirtualProtect(&audio, sizeof(audio), PAGE_READWRITE, &prot);
	memmove(&audio.row[rowAt + 3], &audio.row[rowAt], 3 * sizeof(MenuRow));
	// Left aligned like the Radio Station row, under the radio station icons (drawn at y 290-350); Restore Defaults and Back move down
	// (menu units, 640 x 448). The rows 0-5 keep their places: the page's drawing knows the Radio Station row by its index.
	MenuRow &def = audio.row[rowAt + 3], &back = audio.row[rowAt + 4];
	audio.row[rowAt] = { actMenu, "MT_SEP", def.type, pageAudio, 0, 57, 354, alignLeft, 0 };
	audio.row[rowAt + 1] = { actMenu, "MT_CUT", def.type, pageAudio, 0, 57, 375, alignLeft, 0 };
	audio.row[rowAt + 2] = { actMenu, "MT_NET", def.type, pageAudio, 0, 57, 396, alignLeft, 0 };
	def.y = 417;
	back.x = def.x;
	back.y = 438;
	back.align = def.align;
	VirtualProtect(&audio, sizeof(audio), prot, &prot);
	Log("menu: three rows on the Audio Setup page");
	RadioInitSA();
}
