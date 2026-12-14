// fakeds.cpp -- the music driver's sound card: a DirectSound that plays into the helper's shared memory instead of a device.
//
// Miles 6 (mss32.dll) opens a DirectSound driver by calling DirectSoundCreate, or the function its DIG_DS_CREATION_HANDLER
// preference names. The plugin names DsCreate there: for the music driver (opened with MusicDevice() as its device) it gives Miles
// this DirectSound, for any other driver the real one. Miles mixes the music streams into this DirectSound's secondary buffer as it
// would into a sound card's, ahead of the play cursor; the play cursor moves with the clock at the buffer's rate, and what it passes
// over (at the buffer's volume and pan) goes to the ring, as a sound card would have played it at that moment.
#include <windows.h>
#include <mmsystem.h>
#include <initguid.h>
#include <dsound.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include "ring.h"

void Log(const char *fmt, ...);

static GUID musicDevice;	// only its address counts: the device the music driver is opened on
void *MusicDevice(void) { return &musicDevice; }
static MusicRing *ring;
MusicRing *MusicRingPtr(void) { return ring; }
static volatile LONG fakeOpened;
bool FakeDsOpened(void) { return fakeOpened != 0; }

static LONGLONG qpcFreq;
static bool debug;	// MUSICTRACK_DEBUG: what goes to the helper, in the log
static LONGLONG Now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

struct FakeBuffer : IDirectSoundBuffer {
	LONG refs = 1;
	bool primary;
	WAVEFORMATEX fmt = {};
	BYTE *data = nullptr;
	DWORD size = 0;
	CRITICAL_SECTION cs;
	bool playing = false, looping = false;
	bool held = false;	// the game let its sound card go (FakeDsHold): the play cursor stands still
	ULONGLONG base = 0;	// bytes played up to `since`
	LONGLONG since = 0;
	ULONGLONG copied = 0;	// bytes handed to the ring
	LONG volume = 0, pan = 0;
	DWORD freq = 0;
	FakeBuffer *next = nullptr;

	explicit FakeBuffer(bool p) : primary(p) { InitializeCriticalSection(&cs); }

	// bytes played in all, at this moment
	ULONGLONG Played(void)
	{
		if(!playing || held || !fmt.nAvgBytesPerSec) return base;
		ULONGLONG n = (ULONGLONG)(Now() - since) * fmt.nAvgBytesPerSec / qpcFreq;
		return base + n / fmt.nBlockAlign * fmt.nBlockAlign;
	}
	// what the cursor passed over since the last call, to the ring
	void Pump(void)
	{
		EnterCriticalSection(&cs);
		ULONGLONG to = Played();
		if(to > copied && data && size && ring) {
			ULONGLONG n = to - copied;
			if(n > size) { copied = to - size; n = size; }
			double gain = pow(10.0, volume / 2000.0);
			double gl = gain * (pan > 0 ? pow(10.0, -pan / 2000.0) : 1.0), gr = gain * (pan < 0 ? pow(10.0, pan / 2000.0) : 1.0);
			bool scale = fmt.wBitsPerSample == 16 && (volume || pan);
			ULONG w = ring->write;
			for(ULONGLONG i = 0; i < n; ) {
				DWORD at = (DWORD)((copied + i) % size);
				DWORD run = size - at;
				if(run > n - i) run = (DWORD)(n - i);
				ULONG ra = w % MUSICRING_SIZE;
				if(run > MUSICRING_SIZE - ra) run = MUSICRING_SIZE - ra;
				if(scale) {
					const short *s = (const short *)(data + at);
					short *d = (short *)(ring->data + ra);
					for(DWORD k = 0; k < run / 2; k++) {
						double g = fmt.nChannels == 2 ? (k & 1 ? gr : gl) : gain;
						d[k] = (short)(s[k] * g);
					}
				}
				else memcpy(ring->data + ra, data + at, run);
				w += run;
				i += run;
			}
			MemoryBarrier();
			static ULONG logged;
			if(debug && w - logged > 4 * fmt.nAvgBytesPerSec) {	// every 4 s: how loud the last bit was
				logged = w;
				int peak = 0;
				for(DWORD k = 0; k < size / 2; k++) { int v = ((short *)data)[k]; if(v < 0) v = -v; if(v > peak) peak = v; }
				Log("music output: %lu bytes so far, buffer peak %d, volume %ld", w, peak, volume);
			}
			ring->write = w;
			copied = to;
		}
		LeaveCriticalSection(&cs);
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if(id == IID_IUnknown || id == IID_IDirectSoundBuffer) { AddRef(); *out = this; return S_OK; }
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef(void) override { return InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release(void) override;
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS caps) override
	{
		if(!caps) return DSERR_INVALIDPARAM;
		caps->dwFlags = (primary ? DSBCAPS_PRIMARYBUFFER : DSBCAPS_GETCURRENTPOSITION2) | DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN |
			DSBCAPS_LOCSOFTWARE;
		caps->dwBufferBytes = size;
		caps->dwUnlockTransferRate = 0;
		caps->dwPlayCpuOverhead = 0;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD play, LPDWORD write) override
	{
		if(!size) { if(play) *play = 0; if(write) *write = 0; return S_OK; }
		EnterCriticalSection(&cs);
		ULONGLONG p = Played();
		LeaveCriticalSection(&cs);
		DWORD ahead = fmt.nAvgBytesPerSec / 100 / fmt.nBlockAlign * fmt.nBlockAlign;	// as a sound card's: 10 ms
		if(play) *play = (DWORD)(p % size);
		if(write) *write = (DWORD)((p + (playing ? ahead : 0)) % size);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX f, DWORD bytes, LPDWORD written) override
	{
		DWORD n = sizeof(WAVEFORMATEX) < bytes ? sizeof(WAVEFORMATEX) : bytes;
		if(f) memcpy(f, &fmt, n);
		if(written) *written = f ? n : sizeof(WAVEFORMATEX);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetVolume(LPLONG v) override { *v = volume; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetPan(LPLONG p) override { *p = pan; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD f) override { *f = freq ? freq : fmt.nSamplesPerSec; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD s) override
	{
		*s = playing ? DSBSTATUS_PLAYING | (looping ? DSBSTATUS_LOOPING : 0) : 0;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
	HRESULT STDMETHODCALLTYPE Lock(DWORD offset, DWORD bytes, LPVOID *p1, LPDWORD n1, LPVOID *p2, LPDWORD n2, DWORD flags) override
	{
		if(!data || !size) return DSERR_INVALIDCALL;
		if(flags & DSBLOCK_FROMWRITECURSOR) GetCurrentPosition(nullptr, &offset);
		if(flags & DSBLOCK_ENTIREBUFFER) bytes = size;
		if(offset >= size || bytes > size) return DSERR_INVALIDPARAM;
		*p1 = data + offset;
		if(offset + bytes <= size) {
			*n1 = bytes;
			if(p2) *p2 = nullptr;
			if(n2) *n2 = 0;
		}
		else {
			*n1 = size - offset;
			if(p2) *p2 = data;
			if(n2) *n2 = bytes - *n1;
		}
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Play(DWORD, DWORD, DWORD flags) override
	{
		EnterCriticalSection(&cs);
		if(!playing) { since = Now(); playing = true; Log("music output: play"); }
		looping = (flags & DSBPLAY_LOOPING) != 0;
		LeaveCriticalSection(&cs);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD pos) override
	{
		if(!size) return S_OK;
		EnterCriticalSection(&cs);
		ULONGLONG p = Played();
		base = p - p % size + pos % size;
		since = Now();
		copied = base;
		LeaveCriticalSection(&cs);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX f) override
	{
		if(!f) return DSERR_INVALIDPARAM;
		memcpy(&fmt, f, sizeof(WAVEFORMATEX));
		fmt.cbSize = 0;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetVolume(LONG v) override { volume = v; return S_OK; }
	HRESULT STDMETHODCALLTYPE SetPan(LONG p) override { pan = p; return S_OK; }
	HRESULT STDMETHODCALLTYPE SetFrequency(DWORD f) override { freq = f; return S_OK; }
	HRESULT STDMETHODCALLTYPE Stop(void) override
	{
		Pump();
		EnterCriticalSection(&cs);
		base = Played();
		playing = false;
		LeaveCriticalSection(&cs);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Unlock(LPVOID, DWORD, LPVOID, DWORD) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE Restore(void) override { return S_OK; }
};

// the playing buffers, pumped by one thread
static CRITICAL_SECTION listCs;
static FakeBuffer *buffers;
static bool holding;

// The game lets its driver go while its window has no focus, and Miles takes the music driver's DirectSound back without asking
// DsCreate (it would be a real one, in the game's process). So the music driver is never let go: while the game's is, this sound card
// stands still, as the game's does, and Miles mixes nothing more into it until the game takes its driver back.
void
FakeDsHold(bool hold)
{
	EnterCriticalSection(&listCs);
	holding = hold;
	for(FakeBuffer *b = buffers; b; b = b->next) {
		if(hold) b->Pump();
		EnterCriticalSection(&b->cs);
		if(hold) { b->base = b->Played(); b->held = true; }
		else { b->held = false; b->since = Now(); }
		LeaveCriticalSection(&b->cs);
	}
	LeaveCriticalSection(&listCs);
}

ULONG STDMETHODCALLTYPE
FakeBuffer::Release(void)
{
	LONG n = InterlockedDecrement(&refs);
	if(n) return n;
	EnterCriticalSection(&listCs);
	for(FakeBuffer **b = &buffers; *b; b = &(*b)->next) if(*b == this) { *b = next; break; }
	LeaveCriticalSection(&listCs);
	DeleteCriticalSection(&cs);
	delete[] data;
	delete this;
	return 0;
}

static DWORD WINAPI
PumpThread(LPVOID)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	for(;; Sleep(4)) {
		EnterCriticalSection(&listCs);
		for(FakeBuffer *b = buffers; b; b = b->next) b->Pump();
		LeaveCriticalSection(&listCs);
	}
}

struct FakeDs : IDirectSound {
	LONG refs = 1;
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if(id == IID_IUnknown || id == IID_IDirectSound) { AddRef(); *out = this; return S_OK; }
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef(void) override { return InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release(void) override
	{
		LONG n = InterlockedDecrement(&refs);
		if(!n) { Log("music output closed"); delete this; }
		return n;
	}
	HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC desc, LPDIRECTSOUNDBUFFER *out, LPUNKNOWN) override
	{
		if(!desc || !out) return DSERR_INVALIDPARAM;
		bool primary = (desc->dwFlags & DSBCAPS_PRIMARYBUFFER) != 0;
		FakeBuffer *b = new FakeBuffer(primary);
		if(primary) {	// the format Miles sets on it later; until then the sound card's usual one
			b->fmt.wFormatTag = WAVE_FORMAT_PCM;
			b->fmt.nChannels = 2;
			b->fmt.nSamplesPerSec = 22050;
			b->fmt.wBitsPerSample = 16;
			b->fmt.nBlockAlign = 4;
			b->fmt.nAvgBytesPerSec = 22050 * 4;
		}
		else {
			if(!desc->lpwfxFormat || !desc->dwBufferBytes) { delete b; return DSERR_INVALIDPARAM; }
			memcpy(&b->fmt, desc->lpwfxFormat, sizeof(WAVEFORMATEX));
			b->fmt.cbSize = 0;
			b->size = desc->dwBufferBytes;
			b->data = new BYTE[b->size];
			memset(b->data, b->fmt.wBitsPerSample == 8 ? 0x80 : 0, b->size);
			if(ring) {
				ring->rate = b->fmt.nSamplesPerSec;
				ring->chans = b->fmt.nChannels;
				ring->bits = b->fmt.wBitsPerSample;
				MemoryBarrier();
				InterlockedIncrement(&ring->format);
			}
			Log("music output buffer: %lu bytes, %lu Hz, %u bit, %u channels", b->size, b->fmt.nSamplesPerSec, b->fmt.wBitsPerSample,
				b->fmt.nChannels);
			EnterCriticalSection(&listCs);
			b->held = holding;
			b->next = buffers;
			buffers = b;
			LeaveCriticalSection(&listCs);
		}
		*out = b;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS caps) override
	{
		if(!caps) return DSERR_INVALIDPARAM;
		DWORD n = caps->dwSize;
		memset(caps, 0, n);
		caps->dwSize = n;
		caps->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT | DSCAPS_CONTINUOUSRATE |
			DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
		caps->dwMinSecondarySampleRate = 100;
		caps->dwMaxSecondarySampleRate = 200000;
		caps->dwPrimaryBuffers = 1;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER, LPDIRECTSOUNDBUFFER *) override { return DSERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE Compact(void) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD c) override { *c = DSSPEAKER_STEREO; return S_OK; }
	HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(LPCGUID) override { return DSERR_ALREADYINITIALIZED; }
};

// Miles' DIG_DS_CREATION_HANDLER
HRESULT WINAPI
DsCreate(GUID *device, IDirectSound **out, IUnknown *outer)
{
	if(debug) Log("DirectSoundCreate %p (music device %p) %08lx", device, &musicDevice, device ? device->Data1 : 0);
	if(device != &musicDevice) return DirectSoundCreate(device, out, outer);
	*out = new FakeDs;
	InterlockedExchange(&fakeOpened, 1);
	return DS_OK;
}

// the shared memory the helper reads; false if there is none
bool
FakeDsInit(void)
{
	LARGE_INTEGER f;
	QueryPerformanceFrequency(&f);
	qpcFreq = f.QuadPart;
	InitializeCriticalSection(&listCs);
	char name[64];
	debug = GetEnvironmentVariableA("MUSICTRACK_DEBUG", name, sizeof(name)) != 0;
	snprintf(name, sizeof(name), MUSICRING_NAME, GetCurrentProcessId());
	HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(MusicRing), name);
	ring = map ? (MusicRing *)MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof(MusicRing)) : nullptr;
	if(!ring) return false;
	CloseHandle(CreateThread(nullptr, 0, PumpThread, nullptr, 0, nullptr));
	return true;
}

// the helper plays what the ring gets
bool
HelperAlive(void)
{
	return ring && ring->alive && GetTickCount() - ring->alive < 1000;
}
