// coop.cpp -- an extra of the co-op mods (coop3.asi, coopvc.asi; include/coop_plugin.h, gta-coop-core's docs/PLUGINS.md): the
// passenger hears the driver's internet station. While one of ours plays the vehicle's own station is radio off, and that is what co-op
// gives the other player's copy of the car, so without this the passenger rides in silence. Each side sends, in its state packet, the
// station it plays as the driver (its address' hash: the two station lists need not be in the same order) and where its vehicle is; a
// passenger in a vehicle at that place whose station is radio off plays the same station from its own list. Nothing when co-op is not
// there, the other player lacks this mod, or the station is not in this side's list.
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "../include/coop_plugin.h"

void Log(const char *fmt, ...);
uint32_t RadioHash(int sel);
int RadioByHash(uint32_t hash);

enum { FEATURE_BIT = 18, BLOCK_TAG = 129, BLOCK_VERSION = 1, BLOCK_LEN = 1 + 4 + 12 };
static const float SAME_VEHICLE = 8.0f;	// metres between the two players' copies of one vehicle, at most
static const DWORD PEER_FRESH_MS = 1500;	// a block older than this: the driver stopped sending (no link, no station)

static const CoopApi *coop;
static int coopId = -1;
static int ownSel = -1;	// what we play as a driver, or -1
static float ownPos[3];
static struct { bool on; uint32_t hash; float pos[3]; DWORD at; } peer;

static int32_t COOP_PLUGIN_CALL
FillBlock(uint8_t *out, int32_t cap)
{
	if(cap < BLOCK_LEN) return 0;
	uint32_t hash = ownSel >= 0 ? RadioHash(ownSel) : 0;
	out[0] = BLOCK_VERSION;
	memcpy(out + 1, &hash, 4);
	memcpy(out + 5, ownPos, 12);
	return BLOCK_LEN;
}

static void COOP_PLUGIN_CALL
ApplyBlock(const uint8_t *data, int32_t len)
{
	if(len < BLOCK_LEN || data[0] != BLOCK_VERSION) return;
	memcpy(&peer.hash, data + 1, 4);
	memcpy(peer.pos, data + 5, 12);
	peer.on = peer.hash != 0;
	peer.at = GetTickCount();
}

static void COOP_PLUGIN_CALL
LinkEvent(int32_t event)
{
	if(event == COOP_LINK_LOST || event == COOP_LINK_ROLE_NONE) peer.on = false;
}

extern "C" __declspec(dllexport) void COOP_PLUGIN_CALL
CoopPluginInit(CoopPluginApiFn api)
{
	coop = api(COOP_PLUGIN_INTERFACE);
	if(!coop) { Log("co-op serves no interface %d: no shared internet station", COOP_PLUGIN_INTERFACE); return; }
	static CoopPluginDesc desc;
	desc.interfaceVersion = COOP_PLUGIN_INTERFACE;
	desc.size = sizeof(desc);
	desc.name = "musictrack";
	desc.featureBit = FEATURE_BIT;
	desc.blockTag = BLOCK_TAG;
	desc.link = LinkEvent;
	desc.fillBlock = FillBlock;
	desc.applyBlock = ApplyBlock;
	coopId = coop->registerPlugin(&desc);
	Log(coopId >= 0 ? "co-op extra registered: a passenger hears the driver's internet station"
		: "co-op refused the extra (its log says why): no shared internet station");
}

// Each radio frame, from the game's ServiceHook: `sel` the station we play as the driver of the vehicle at `pos` (-1: none, or not the
// driver). Returns the station a passenger plays: the driver's, when the other player drives a vehicle at our place (`passenger`: we
// ride in a vehicle we do not drive, its station radio off), else -1.
int
CoopRadioFrame(int sel, const float *pos, bool passenger)
{
	ownSel = sel;
	if(pos) memcpy(ownPos, pos, 12);
	else ownSel = -1;
	if(!coop || coopId < 0 || !passenger || !pos || !peer.on || GetTickCount() - peer.at > PEER_FRESH_MS || !coop->peerHasMe(coopId)) return -1;
	float dx = peer.pos[0] - pos[0], dy = peer.pos[1] - pos[1], dz = peer.pos[2] - pos[2];
	if(dx * dx + dy * dy + dz * dz > SAME_VEHICLE * SAME_VEHICLE) return -1;
	return RadioByHash(peer.hash);
}

// linked with the other player (the radio is then the driver's: a passenger neither picks nor keeps a station of its own)
bool
CoopLinked(void)
{
	return coop && coopId >= 0 && coop->linked();
}
