// netradio.cpp -- the helper's internet radio: the station the game picked (the shared block's `net`, ring.h), fetched over HTTP(S)
// with WinHTTP, decoded with minimp3 (MP3 only) and played on an output of its own in this program, so it is on the music track.
//
// Two threads. The reader keeps the connection and decodes into a queue of PCM: ahead by as much as the station sends, up to
// AHEAD_MS, while it plays; only the last START_MS while it does not (the game paused, out of the car), so it comes back near live
// and at once; after a while of not playing it hangs up. A lost stream is tried again, quietly, a little later each time. The
// player plays the queue at the music volume the game gives, fading in and out, and closes its output soon after the station stops.
// Jitter: a station sends in uneven bursts, and for half a minute at a time can send less than real time. The player starts only
// with START_MS in the queue (and again after it ran dry), and never skips ahead to catch up. The station's clock and the sound
// card's differ a little: outside LOW_MS..HIGH_MS the player repeats or leaves out one sample in DRIFT_FRAMES, which nobody hears.
// Sound carries the station change it is from (ring->net.seq): once the game changes station nothing of the last one plays,
// whatever the reader is still waiting on.
//
// What happens goes to GTAMusic.log beside the program (connects, errors, formats): one line per event, never per frame.
#include <windows.h>
#include <winhttp.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../src/ring.h"
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

static MusicRing *ring;
static FILE **logFile;

static void
NetLog(const char *fmt, ...)
{
	if(!*logFile) {
		char p[MAX_PATH];
		GetModuleFileNameA(nullptr, p, sizeof(p));
		char *dot = strrchr(p, '.');
		if(dot) strcpy(dot, ".log");
		*logFile = fopen(p, "w");
		if(!*logFile) return;
	}
	SYSTEMTIME t;
	GetLocalTime(&t);
	fprintf(*logFile, "%02d:%02d:%02d radio: ", t.wHour, t.wMinute, t.wSecond);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(*logFile, fmt, ap);
	va_end(ap);
	fputc('\n', *logFile);
	fflush(*logFile);
}

// the game wants the station now: it says so and its beat is fresh
static bool
Wanted(void)
{
	return ring->net.play && GetTickCount() - ring->net.beat < 1000;
}

// ---- the queue of decoded sound, 16 bit
enum { QUEUE_SAMPLES = 48000 * 2 * 24 };	// 24 s of 48 kHz stereo
enum { DECODE_MARGIN = 4096 };	// bytes: more than two of the largest MP3 frames (320 kbit/s at 32 kHz: 1441)
enum { START_MS = 2000, AHEAD_MS = 15000, LOW_MS = 1000, HIGH_MS = 10000, DRIFT_FRAMES = 1000 };
static CRITICAL_SECTION lock;
static short *queue;
static ULONG qRead, qWrite;	// in samples (one channel's); qWrite - qRead is what it holds
static int qRate, qChans;
static LONG qGen = -1;	// the station change (ring->net.seq) the queue's sound is from
static ULONG statTrim, statDry, statRepeat, statDrop, statIn, statOut;	// MUSICTRACK_DEBUG's figures, in samples or times

static ULONG Held(void) { return qWrite - qRead; }	// under lock

// sound of station change `gen`: dropped when the game has changed station since
static void
Push(const short *pcm, int samples, int rate, int chans, LONG gen)
{
	EnterCriticalSection(&lock);
	if(gen != ring->net.seq) { LeaveCriticalSection(&lock); return; }
	if(gen != qGen || rate != qRate || chans != qChans) { qRead = qWrite; qGen = gen; qRate = rate; qChans = chans; }
	for(int i = 0; i < samples; i++) queue[(qWrite + i) % QUEUE_SAMPLES] = pcm[i];
	qWrite += samples;
	statIn += samples;
	ULONG keep = Wanted() ? QUEUE_SAMPLES - MINIMP3_MAX_SAMPLES_PER_FRAME : (ULONG)(rate * chans / 1000 * START_MS);
	if(Held() > keep) {	// not playing (or, never while it plays, full): the oldest goes
		if(Wanted()) statTrim += Held() - keep;
		qRead = qWrite - keep;
	}
	LeaveCriticalSection(&lock);
}

// ---- the reader
static HINTERNET session, connection, request;

static void
HangUp(void)
{
	if(request) WinHttpCloseHandle(request);
	if(connection) WinHttpCloseHandle(connection);
	request = connection = nullptr;
}

// Connects to `url` (UTF-8): 0 when its sound is coming, else NETSTATE_RETRYING or NETSTATE_NOTMP3
static int
Connect(const char *url)
{
	wchar_t w[1024], host[256];
	if(!MultiByteToWideChar(CP_UTF8, 0, url, -1, w, 1024)) { NetLog("bad address %s", url); return NETSTATE_NOTMP3; }
	URL_COMPONENTS u = { sizeof(u) };
	u.dwHostNameLength = u.dwUrlPathLength = u.dwExtraInfoLength = (DWORD)-1;
	if(!WinHttpCrackUrl(w, 0, 0, &u) || u.dwHostNameLength >= 256) { NetLog("bad address %s", url); return NETSTATE_NOTMP3; }
	wcsncpy(host, u.lpszHostName, u.dwHostNameLength);
	host[u.dwHostNameLength] = 0;
	const wchar_t *path = u.dwUrlPathLength ? u.lpszUrlPath : L"/";	// the path, and the query after it
	bool tls = u.nScheme == INTERNET_SCHEME_HTTPS;
	connection = WinHttpConnect(session, host, u.nPort, 0);
	request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
		tls ? WINHTTP_FLAG_SECURE : 0) : nullptr;
	if(request) {
		DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
		WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
	}
	if(!request || !WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr)) {
		NetLog("could not connect to %s (error %lu)", url, GetLastError());
		HangUp();
		return NETSTATE_RETRYING;
	}
	DWORD status = 0, size = sizeof(status);
	WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
	wchar_t type[128] = L"";
	size = sizeof(type);
	WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_TYPE, nullptr, type, &size, nullptr);
	if(status != 200) {
		NetLog("%s answered HTTP %lu", url, status);
		HangUp();
		return status == 404 || status == 403 || status == 410 ? NETSTATE_NOTMP3 : NETSTATE_RETRYING;
	}
	_wcslwr(type);
	if(wcsstr(type, L"aac") || wcsstr(type, L"mp4") || wcsstr(type, L"ogg") || wcsstr(type, L"mpegurl") || wcsstr(type, L"text") ||
		wcsstr(type, L"html") || wcsstr(type, L"flac") || wcsstr(type, L"opus")) {
		NetLog("%s is %ls, not MP3: only MP3 streams play", url, type);
		HangUp();
		return NETSTATE_NOTMP3;
	}
	NetLog("connected: %s (%ls)", url, type[0] ? type : L"no type");
	return 0;
}

static DWORD WINAPI
Reader(void *)
{
	session = WinHttpOpen(L"GTAMusic/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if(!session) { NetLog("no WinHTTP (error %lu): no internet radio", GetLastError()); return 0; }
	WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);
	static mp3dec_t dec;
	static short pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
	static BYTE in[16384];
	DWORD inLen = 0, undecoded = 0, lastWanted = 0, retryAt = 0, backoff = 0;
	LONG seq = -1;
	char url[sizeof(ring->net.url)] = "";
	bool connected = false, heard = false;
	for(;;) {
		bool want = Wanted();
		DWORD now = GetTickCount();
		if(want) lastWanted = now;
		if(ring->net.seq != seq) {	// another station
			if(connected) { HangUp(); connected = false; }
			seq = ring->net.seq;
			memcpy(url, (const char *)ring->net.url, sizeof(url));
			url[sizeof(url) - 1] = 0;
			if(ring->net.seq != seq) continue;	// changed while copied
			retryAt = backoff = 0;
			ring->net.state = NETSTATE_IDLE;
		}
		if(connected && now - lastWanted > 15000) {	// not played in a while: hang up
			HangUp();
			connected = false;
			ring->net.state = NETSTATE_IDLE;
			NetLog("hung up: not played for 15 s");
		}
		if(!connected) {
			if(!want || !url[0] || (retryAt && (LONG)(now - retryAt) < 0)) { Sleep(50); continue; }
			ring->net.state = NETSTATE_CONNECTING;
			int failed = Connect(url);
			if(failed) {
				ring->net.state = failed;
				backoff = failed == NETSTATE_NOTMP3 ? 60000 : backoff ? (backoff * 2 > 15000 ? 15000 : backoff * 2) : 2000;
				retryAt = GetTickCount() + backoff;
				continue;
			}
			connected = true;
			heard = false;
			mp3dec_init(&dec);
			inLen = undecoded = 0;
			ring->net.state = NETSTATE_PLAYING;
		}
		// enough ahead while it plays: wait
		EnterCriticalSection(&lock);
		bool full = want && Held() > (ULONG)(qRate * qChans / 1000 * AHEAD_MS);
		LeaveCriticalSection(&lock);
		if(full) { Sleep(20); continue; }
		DWORD avail = 0, got = 0;
		if(!WinHttpQueryDataAvailable(request, &avail) || !avail ||
			!WinHttpReadData(request, in + inLen, avail < sizeof(in) - inLen ? avail : sizeof(in) - inLen, &got) || !got) {
			NetLog("lost the stream (error %lu): trying again", GetLastError());
			HangUp();
			connected = false;
			ring->net.state = NETSTATE_RETRYING;
			backoff = heard ? 0 : backoff;	// it played: from the shortest wait again
			backoff = backoff ? (backoff * 2 > 15000 ? 15000 : backoff * 2) : 2000;
			retryAt = GetTickCount() + backoff;
			continue;
		}
		inLen += got;
		// Only frames with the next one's start behind them: given a frame that ends the buffer, or one cut short, minimp3 cannot
		// check it against the next and skips over it, a cut of a frame (26 ms) every read, a tenth of the sound
		DWORD used = 0;
		while(inLen - used >= DECODE_MARGIN) {
			mp3dec_frame_info_t info;
			int samples = mp3dec_decode_frame(&dec, in + used, inLen - used, pcm, &info);
			if(!info.frame_bytes) break;
			used += info.frame_bytes;
			if(!samples) continue;
			if(!heard) { NetLog("MP3 %d Hz, %d channel%s, %d kbit/s", info.hz, info.channels, info.channels == 1 ? "" : "s", info.bitrate_kbps); heard = true; backoff = 0; }
			Push(pcm, samples * info.channels, info.hz, info.channels, seq);
		}
		if(!used && inLen == sizeof(in)) used = inLen;	// a full buffer and no frame in it: not MP3 there
		if(!heard) undecoded += got;
		memmove(in, in + used, inLen - used);
		inLen -= used;
		if(!heard && undecoded > 131072) {
			NetLog("%s sends no MP3 frames: only MP3 streams play", url);
			HangUp();
			connected = false;
			ring->net.state = NETSTATE_NOTMP3;
			retryAt = GetTickCount() + 60000;
		}
	}
}

// ---- the player
enum { BUFFERS = 5, BUFFER_MS = 60 };

static DWORD WINAPI
Player(void *)
{
	HANDLE done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
	HWAVEOUT out = nullptr;
	WAVEHDR hdr[BUFFERS] = {};
	short *mem = nullptr;
	int rate = 0, chans = 0;
	ULONG bufSamples = 0;
	float gain = 0;
	bool started = false;
	DWORD lastWanted = 0;
	LONG gen = -1;
	ULONG driftAt = 0;
	DWORD statAt = 0;
	char dv[4];
	bool debug = GetEnvironmentVariableA("MUSICTRACK_DEBUG", dv, sizeof(dv)) != 0;
	for(;;) {
		WaitForSingleObject(done, out ? BUFFER_MS / 3 : 50);
		bool want = Wanted();
		DWORD now = GetTickCount();
		if(want) lastWanted = now;
		LONG seq = ring->net.seq;
		EnterCriticalSection(&lock);
		if(qGen != seq) qRead = qWrite;	// sound of a station the game has left: none of it plays, however far behind the reader is
		int qr = qRate, qc = qChans;
		ULONG held = Held();
		LeaveCriticalSection(&lock);
		if(seq != gen) {	// another station: what the output still holds of the last goes too, and the new one fades in
			gen = seq;
			if(out) {
				waveOutReset(out);
				for(WAVEHDR &h : hdr) h.dwFlags |= WHDR_DONE;
				gain = 0;
				started = false;
			}
		}
		if(out && ((!want && now - lastWanted > 1000) || qr != rate || qc != chans)) {	// stopped a while ago, or another format: close
			waveOutReset(out);
			for(WAVEHDR &h : hdr) waveOutUnprepareHeader(out, &h, sizeof(h));
			waveOutClose(out);
			out = nullptr;
		}
		if(!out) {
			if(!want || !qr || held < (ULONG)(qr * qc * START_MS / 1000)) continue;
			WAVEFORMATEX f = {};
			f.wFormatTag = WAVE_FORMAT_PCM;
			f.nChannels = (WORD)qc;
			f.nSamplesPerSec = qr;
			f.wBitsPerSample = 16;
			f.nBlockAlign = (WORD)(qc * 2);
			f.nAvgBytesPerSec = qr * f.nBlockAlign;
			MMRESULT r = waveOutOpen(&out, WAVE_MAPPER, &f, (DWORD_PTR)done, 0, CALLBACK_EVENT);
			if(r != MMSYSERR_NOERROR) { NetLog("could not open the output (%u)", r); out = nullptr; Sleep(1000); continue; }
			rate = qr;
			chans = qc;
			bufSamples = rate * BUFFER_MS / 1000 * chans;
			free(mem);
			mem = (short *)calloc(BUFFERS, bufSamples * sizeof(short));
			for(int i = 0; i < BUFFERS; i++) {
				hdr[i] = {};
				hdr[i].lpData = (LPSTR)(mem + i * bufSamples);
				hdr[i].dwBufferLength = bufSamples * sizeof(short);
				waveOutPrepareHeader(out, &hdr[i], sizeof(hdr[i]));
				hdr[i].dwFlags |= WHDR_DONE;
			}
			gain = 0;
			started = true;
		}
		if(debug && now - statAt >= 10000 && qr) {
			statAt = now;
			NetLog("queue %lu ms, ran dry %lu, skipped %lu ms, repeated %lu, left out %lu samples, in %lu out %lu ms", held * 1000 / (qr * qc),
				statDry, statTrim * 1000 / (qr * qc), statRepeat, statDrop, statIn * 1000 / (qr * qc), statOut * 1000 / (qr * qc));
			statIn = statOut = 0;
		}
		float target = want ? ring->net.volume / 1000.0f : 0.0f, step = 1.0f / (rate * 0.08f);	// 80 ms fades
		for(WAVEHDR &h : hdr) {
			if(!(h.dwFlags & WHDR_DONE)) continue;
			short *dst = (short *)h.lpData;
			ULONG n = 0;
			EnterCriticalSection(&lock);
			if(!started && Held() >= (ULONG)(rate * chans * START_MS / 1000)) started = true;
			if(qGen != ring->net.seq) qRead = qWrite;
			if(started && (want || gain > 0)) {	// on while it plays or fades out
				ULONG h = Held(), perMs = rate * chans / 1000;
				int drift = h > perMs * HIGH_MS ? 1 : h < perMs * LOW_MS ? -1 : 0;	// ahead: leave a sample out; behind: repeat one
				while(n < bufSamples && Held() >= (ULONG)chans) {
					for(int c = 0; c < chans; c++) dst[n + c] = queue[(qRead + c) % QUEUE_SAMPLES];
					n += chans;
					if(drift && ++driftAt >= DRIFT_FRAMES) {
						driftAt = 0;
						if(drift < 0) { statRepeat++; continue; }	// this one again
						if(Held() >= 2u * chans) { qRead += chans; statDrop++; }	// the next one not
					}
					qRead += chans;
				}
				statOut += n;
				if(n < bufSamples) {	// ran dry: silence until START_MS is in again
					started = false;
					statDry++;
					NetLog("ran dry: buffering again");
				}
			}
			LeaveCriticalSection(&lock);
			memset(dst + n, 0, (bufSamples - n) * sizeof(short));
			for(ULONG i = 0; i < bufSamples; i += chans) {
				gain += gain < target ? (target - gain < step ? target - gain : step) : -(gain - target < step ? gain - target : step);
				for(int c = 0; c < chans; c++) dst[i + c] = (short)(dst[i + c] * gain);
			}
			h.dwFlags &= ~WHDR_DONE;
			waveOutWrite(out, &h, sizeof(h));
		}
	}
}

// from the helper's start: the threads, which go with the program
void
NetRadioStart(MusicRing *r, FILE **log)
{
	ring = r;
	logFile = log;
	queue = (short *)calloc(QUEUE_SAMPLES, sizeof(short));
	if(!queue) return;
	InitializeCriticalSection(&lock);
	CloseHandle(CreateThread(nullptr, 0, Reader, nullptr, 0, nullptr));
	CloseHandle(CreateThread(nullptr, 0, Player, nullptr, 0, nullptr));
}
