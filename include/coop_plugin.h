/* coop_plugin.h -- the whole interface between the co-op plugin (coopvc.asi, coop3.asi) and an extra: another ASI plugin that adds
 * something to co-op without co-op knowing it (docs/PLUGINS.md). Plain C, no engine type, no allocation: an extra may be built by
 * another compiler. Everything is called on the game's main thread.
 *
 * How an extra finds co-op: it exports
 *     void __cdecl CoopPluginInit(CoopPluginApiFn api);
 * and co-op calls it once, at its first game frame, after every ASI is loaded (load order does not matter). The extra then asks for
 * the table (api(COOP_PLUGIN_INTERFACE)) and registers. The same function is co-op's export "CoopPluginApi" for an extra that would
 * rather look for co-op itself (GetProcAddress on the co-op module), never from its DllMain.
 */
#ifndef COOP_PLUGIN_H
#define COOP_PLUGIN_H
#include <stdint.h>

#if defined(_WIN32) && !defined(COOP_PLUGIN_CALL)
#define COOP_PLUGIN_CALL __cdecl
#elif !defined(COOP_PLUGIN_CALL)
#define COOP_PLUGIN_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* the interface this header describes; a co-op that serves an older one refuses the extra (logged), a newer co-op serves this one */
#define COOP_PLUGIN_INTERFACE 1

/* the reserved ranges (docs/PLUGINS.md hands them out: two extras must never share one) */
#define COOP_PLUGIN_FEATURE_FIRST 16	/* feature bits 16-31 */
#define COOP_PLUGIN_FEATURE_LAST 31
#define COOP_PLUGIN_TAG_FIRST 128	/* block tags 128-255 */
#define COOP_PLUGIN_TAG_LAST 255
#define COOP_PLUGIN_EVENT_FIRST 128	/* event kinds 128-255 */
#define COOP_PLUGIN_EVENT_LAST 255
#define COOP_PLUGIN_BLOCK_MAX 64	/* bytes of an extra's block in one state packet */
#define COOP_PLUGIN_EVENT_MAX 28	/* bytes of an extra's event; the receiver always gets this many, the rest 0 */
#define COOP_PLUGIN_NAME_MAX 23	/* characters of a name: letters, digits, '_', '-', '.' */

/* the frame points (CoopPluginDesc.frame) */
enum {
	COOP_POINT_AFTER_RECEIVE = 1,	/* before the world step, after co-op took this frame's packets (every frame, linked or not) */
	COOP_POINT_POST_WORLD = 2,	/* after the world step, before co-op places the other player's avatar and cars */
	COOP_POINT_BEFORE_SEND = 3	/* after co-op's placing, just before the state packet goes (its block is filled right after) */
};
/* the link events (CoopPluginDesc.link) */
enum {
	COOP_LINK_ROLE = 1,	/* the role is known: hosting or joining began (CoopApi.role says which) */
	COOP_LINK_UP = 2,	/* linked with the other player */
	COOP_LINK_LOST = 3,	/* the link ended (left, timed out); the role is none again */
	COOP_LINK_ROLE_NONE = 4	/* hosting or joining stopped before a link */
};
/* CoopApi.role */
enum {
	COOP_ROLE_NONE = 0,
	COOP_ROLE_HOST = 1,
	COOP_ROLE_GUEST = 2
};

/* what an extra registers. Unused callbacks are NULL; a block or events need a feature bit (both sides must have the extra) */
typedef struct CoopPluginDesc {
	uint32_t interfaceVersion;	/* COOP_PLUGIN_INTERFACE */
	uint32_t size;	/* sizeof(CoopPluginDesc) */
	const char *name;	/* its name in co-op's log and its own log lines */
	uint8_t featureBit;	/* COOP_PLUGIN_FEATURE_FIRST..LAST: tells the other player it has this extra; 0: none */
	uint8_t blockTag;	/* COOP_PLUGIN_TAG_FIRST..LAST: its block in the state packet; 0: none */
	uint8_t eventFirst;	/* COOP_PLUGIN_EVENT_FIRST..LAST: its first event kind; 0: none */
	uint8_t eventCount;	/* how many kinds from eventFirst */
	void (COOP_PLUGIN_CALL *frame)(int32_t point);	/* COOP_POINT_* */
	void (COOP_PLUGIN_CALL *link)(int32_t event);	/* COOP_LINK_* */
	/* its block of this state packet into out (cap bytes): the length, 0 for none this time; more than cap is refused (logged) */
	int32_t (COOP_PLUGIN_CALL *fillBlock)(uint8_t *out, int32_t cap);
	/* the other player's block (len 1..COOP_PLUGIN_BLOCK_MAX); called inside co-op's receive: keep it, act at a frame point */
	void (COOP_PLUGIN_CALL *applyBlock)(const uint8_t *data, int32_t len);
	/* the other player's event of one of its kinds (len COOP_PLUGIN_EVENT_MAX); in order, once each; inside co-op's receive too */
	void (COOP_PLUGIN_CALL *applyEvent)(int32_t kind, const uint8_t *data, int32_t len);
} CoopPluginDesc;

/* what co-op gives (CoopPluginApiFn). An id is what register returned */
typedef struct CoopApi {
	uint32_t interfaceVersion;	/* the interface co-op serves (COOP_PLUGIN_INTERFACE or newer) */
	uint32_t size;	/* sizeof(CoopApi) of that co-op */
	/* the id (>= 0), or -1: refused, the reason in co-op's log. Only while there is no link and none is being made */
	int32_t (COOP_PLUGIN_CALL *registerPlugin)(const CoopPluginDesc *desc);
	/* one event to the other player (len 0..COOP_PLUGIN_EVENT_MAX): 1 queued (it arrives once, in order), 0 not (not linked, the other
	 * player lacks this extra, a kind or length out of range: logged) */
	int32_t (COOP_PLUGIN_CALL *sendEvent)(int32_t id, int32_t kind, const void *data, int32_t len);
	int32_t (COOP_PLUGIN_CALL *peerHasMe)(int32_t id);	/* 1: linked and the other player runs this extra too */
	int32_t (COOP_PLUGIN_CALL *role)(void);	/* COOP_ROLE_* */
	int32_t (COOP_PLUGIN_CALL *linked)(void);	/* 1: linked */
	int32_t (COOP_PLUGIN_CALL *localPed)(void);	/* the local player's ped as a script handle (CPools::GetPedRef), -1: none */
	int32_t (COOP_PLUGIN_CALL *otherPed)(void);	/* the other player's avatar ped here, -1: none */
	uint32_t (COOP_PLUGIN_CALL *nowMs)(void);	/* co-op's wall clock in ms (runs in menus and cutscenes; never 0) */
	void (COOP_PLUGIN_CALL *log)(int32_t id, const char *text);	/* one line in co-op's log: "[name] text" */
	/* Added within interface 1: present when size reaches past it (an older co-op's table ends before it).
	 * The other player's avatar here wears the ped model of this name (a special model in the game's image, as a mission's outfit is)
	 * in place of the outfit the other player's packets name; NULL or "" gives the avatar back to its outfit. 1: taken; 0 (logged): no
	 * such model here, or a name co-op refuses. Not cleared by co-op (set it again after a link is lost if it should change) */
	int32_t (COOP_PLUGIN_CALL *avatarModel)(int32_t id, const char *name);
} CoopApi;

typedef const CoopApi *(COOP_PLUGIN_CALL *CoopPluginApiFn)(uint32_t interfaceVersion);
typedef void (COOP_PLUGIN_CALL *CoopPluginInitFn)(CoopPluginApiFn api);

#ifdef __cplusplus
}
#endif
#endif
