/* pc_story_mod.c - Runtime loader for custom story mods (mod.json + editor_objects.json + Lua) */

#include "pc_story_mod.h"
#include "pc_config.h"
#include "pc_playas.h"
#include "sh_log.h"
#include "game.h"
#include "bodyprog/bodyprog.h"
#include "bodyprog/player.h"
#include "bodyprog/chara/chara.h"
#include "bodyprog/collision/collision.h"
#include "bodyprog/game_boot/fs_chara_anim.h"
#include "bodyprog/map/map.h"
#include "bodyprog/math/math.h"
#include "bodyprog/formats/texture.h"
#include "bodyprog/savegame.h"
#include "bodyprog/screen/screen_fade.h"
#include "bodyprog/screen/cutscene_border.h"
#include "bodyprog/events/map_msg.h"
#include "bodyprog/item_screens.h"
#include "bodyprog/view/vc_main.h"
#include "bodyprog/view/vw_calc.h"
#include "map_registry.h"
#include "pc_item_unq.h"
#include "pc_ui_sound.h"
#include "hires_override.h"
#include "main/fileinfo.h"
#include "bodyprog/sound/sound_system.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define STORYMOD_MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define STORYMOD_MKDIR(p) mkdir((p), 0755)
#endif

#ifdef SH_LUA
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
static lua_State* s_StoryL = NULL;
#endif

static char s_ActiveModId[128] = {0};
static char s_ActiveMapName[64] = {0};

static int   s_HasSpawnOverride = 0;
static float s_SpawnX = 0.0f, s_SpawnY = 0.0f, s_SpawnZ = 0.0f;

typedef struct StoryObject {
    char id[64];
    char kind[32];
    float x, y, z;
    float rx, ry, rz;
    float sx, sy, sz;
    int fired;
    /* Phase 2 fields (parsed from editor_objects.json). */
    char chara[48];
    char item[48];
    char targetMap[32];
    int targetPoint;
    float targetX, targetY, targetZ;
    int hasTargetPos;
    int spawned;
    int roomIdx;
    char weatherKind[24];
    float slopeX, slopeZ; /* floor ramp: height per metre along x and z */
    int state;            /* spawn AI entry state (model.stateStep), -1 = chara table default */
    /* Phase B fields (dialogue / triggers / pickups). */
    char text[256];
    char flag[64];
    char activation[16];  /* "enter", "action", "load" */
    int once;
    int inRange;
    int msgIdx;           /* index in the mod message table, -1 = no text */
} StoryObject;

#define MAX_STORY_OBJECTS 256
static StoryObject s_Objects[MAX_STORY_OBJECTS];
static int s_ObjectCount = 0;

/* How near the player must come before a mod 'spawn' object creates its character. */
#define STORYMOD_SPAWN_RANGE 30.0f

/* Patched map header tables (doors + camera zones), installed at map load. */
#define STORYMOD_MAX_EVENTS  288
#define STORYMOD_MAX_POINTS  512
#define STORYMOD_MAX_CAMERAS 16

static s_MapOverlayHdr s_ModHdr;
static s_EventData     s_ModEvents[STORYMOD_MAX_EVENTS];
static s_MapPoint2d    s_ModPoints[STORYMOD_MAX_POINTS];

/* From pc_rando.c: harvested map data tables. */
extern int Pc_MapPointCount(int mapIdx);
extern int Pc_ArrivalPoint(int mapIdx, s_MapPoint2d* out);
extern int Pc_MapMsgCount(int mapIdx);

/* Event globals (bodyprog_data_800A99B4.c / bodyprog.h). */
extern s32 g_MapEventSysState;
extern u32 g_MapEventParam;
extern s_EventData* g_MapEventData;
extern u8 g_Player_DisableControl;

/* PC-port night lighting override (src/bodyprog/gfx/map_effects.c). */
extern s32  g_PcNightOverride;
extern void Gfx_MapEffectsAssign(s_MapOverlayHdr* mapHdr);
extern void Gfx_MapEffectsUpdate(s32 idx0, s32 idx1, e_PrimitiveType primType, void* primData, s32 arg4, s32 arg5);
extern void Game_TurnFlashlightOn(void);

/* Mod message table: the map's own messages followed by this map's mod texts.
 * Installed into s_ModHdr.mapMessages at map load so the game's message box
 * (SysState_ReadMessage / Gfx_MapMsg_Draw) can draw indices past the original
 * table. */
#define STORYMOD_MAX_MSGS 320
static const char* s_ModMsgs[STORYMOD_MAX_MSGS];
static char        s_ModMsgPool[STORYMOD_MAX_MSGS][288];
static int         s_ModMsgCount = 0;
static s_EventData s_ModMsgEvent;
static s_EventData s_LuaLoadMapEvent;

/* Weather zones: the map's own weather code (field_17) is restored when the player
 * leaves every zone. -1 = not overridden yet. */
static int s_WeatherOrig = -1;
static int s_WeatherApplied = -1;

static void StoryMod_FreeMeshes(void);
static int StoryMod_SpawnCharaAt(const StoryObject* o);

/* Story selection (mod.json "stories"): start_map, character, editor_flags and
 * editor_start of each story (env SH_STORY > mod.json "default_story" > first story). */
#define MAX_MOD_STORIES 12
typedef struct StoryDef {
    char id[64];
    char title[64];
    char startMap[64];
    char character[48];
    char portrait[160];
    char editorStart[512];
    int  flags[32];
    int  flagCount;
    int  disableVanillaEvents;
} StoryDef;
static StoryDef s_Stories[MAX_MOD_STORIES];
static int      s_StoryCount = 0;
static int      s_SelectedStoryIdx = -1;
static int      s_CustomStoryActive = 0;
static int      s_DisableVanillaEvents = 0;
static char     s_OrigMapName[64] = {0};

static char s_StoryStartCmds[512] = {0};
static int  s_StoryFlags[32];
static int  s_StoryFlagCount = 0;
static int  s_StoryFlagsApplied = 0;
static int  s_StoryCmdsApplied = 0;
static int  s_StoryFreeze = 0;
static int  s_StoryFreezeApplied = 0;

/* --- Custom skeletal bone rotation overrides (cybil_npc_anim.lua style) ---
 * Slot 0 = player (mapped from -1 in Pc_Pick_CharaPreDraw),
 * Slots 1..NPC_COUNT_MAX = NPCs (mapped from npcIdx + 1).
 * Bones 0..17 cover the full 18-bone SH1 human skeleton:
 *   1=torso, 2=head, 3..6=L arm, 7..10=R arm, 11=hips, 12..14=L leg, 15..17=R leg. */
#define STORYMOD_BONE_SLOTS (NPC_COUNT_MAX + 1)
#define STORYMOD_BONE_COUNT 18

typedef struct StoryBoneRot {
    u8  active;
    u8  additive;
    s16 rx, ry, rz; /* Q12 angles (4096 = 360 deg) */
} StoryBoneRot;

static StoryBoneRot s_BoneOvr[STORYMOD_BONE_SLOTS][STORYMOD_BONE_COUNT];
static u8           s_BoneSlotActive[STORYMOD_BONE_SLOTS];
static s32          s_StoryPlayerYOffset = 0;  /* Q8 (+ = down toward seat) */
static s32          s_StoryPlayerAnim    = -1; /* -1 = engine control; >=0 = HarryAnim_* forced via PlayerState_Unk61 */
static int          s_StoryHoldPlayerAnim = 0; /* 1 = HOLD_KEYFRAME (32000) for full baked custom anims */

typedef struct StoryBoneTrans {
    u8  active;
    s32 x, y, z;
} StoryBoneTrans;
static StoryBoneTrans s_BoneTransOvr[STORYMOD_BONE_SLOTS][STORYMOD_BONE_COUNT];

void Pc_StoryMod_ApplyBoneOverrides(int slot, void* boneCoordsPtr) {
    GsCOORDINATE2* bc = (GsCOORDINATE2*)boneCoordsPtr;
    int idx = (slot < 0) ? 0 : (slot + 1);
    int b;
    if (!s_ActiveModId[0] || bc == NULL || idx < 0 || idx >= STORYMOD_BONE_SLOTS) return;
    if (idx == 0 && s_StoryPlayerYOffset != 0) {
        bc[0].coord.t[1] += s_StoryPlayerYOffset;
        bc[0].flg = 0;
    }
    if (!s_BoneSlotActive[idx]) return;

    for (b = 0; b < STORYMOD_BONE_COUNT; ++b) {
        const StoryBoneRot* ov = &s_BoneOvr[idx][b];
        const StoryBoneTrans* tr = &s_BoneTransOvr[idx][b];
        if (tr->active) {
            bc[b].coord.t[0] = tr->x;
            bc[b].coord.t[1] = tr->y;
            bc[b].coord.t[2] = tr->z;
            bc[b].flg = 0;
        }
        if (ov->active) {
            SVECTOR ang;
            MATRIX  rot;
            ang.vx = ov->rx;
            ang.vy = ov->ry;
            ang.vz = ov->rz;
            Math_RotMatrixZxyNegGte(&ang, &rot);
            if (ov->additive) {
                MATRIX out;
                MulMatrix0(&bc[b].coord, &rot, &out);
                memcpy(bc[b].coord.m, out.m, sizeof(out.m));
            } else {
                memcpy(bc[b].coord.m, rot.m, sizeof(rot.m));
            }
            bc[b].flg = 0;
        }
    }
    /* Force hierarchy recompute on all bones so child joints follow cleanly. */
    for (b = 0; b < STORYMOD_BONE_COUNT; ++b) {
        bc[b].flg = 0;
    }
}

static void StoryMod_ClearAllBoneOvr(void) {
    memset(s_BoneOvr, 0, sizeof(s_BoneOvr));
    memset(s_BoneTransOvr, 0, sizeof(s_BoneTransOvr));
    memset(s_BoneSlotActive, 0, sizeof(s_BoneSlotActive));
    s_StoryPlayerYOffset = 0;
    s_StoryPlayerAnim = -1;
    s_StoryHoldPlayerAnim = 0;
}

/* --- Mod custom items (items.json), weapons (weapons.json) & WAV cues ----- */
#define MAX_MOD_ITEMS   64
#define MAX_MOD_WEAPONS 32
#define MAX_MOD_SOUNDS  32

typedef struct ModItemOverride {
    int  itemId;
    int  fileIdx;
    char name[64];
    char desc[256];
    char modelPath[256];
    char soundPath[256];
} ModItemOverride;

typedef struct ModWeaponOverride {
    int   itemId;
    char  extends[48];
    float powerMult;
    float knockbackMult;
    char  soundPath[256];
} ModWeaponOverride;

typedef struct ModSoundCache {
    char       relPath[160];
    PcUiSound* snd;
} ModSoundCache;

static ModItemOverride   s_ModItems[MAX_MOD_ITEMS];
static int               s_ModItemCount = 0;
static ModWeaponOverride s_ModWeapons[MAX_MOD_WEAPONS];
static int               s_ModWeaponCount = 0;
static ModSoundCache     s_ModSounds[MAX_MOD_SOUNDS];
static int               s_ModSoundCount = 0;

static void StoryMod_FormatInvText(const char* in, char* out, size_t outSz, int isDesc) {
    size_t o = 0;
    const char* p = in;
    while (*p && o + 8 < outSz) {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else c = e;
        }
        if (c == '\r') continue;
        if (c == ' ') {
            out[o++] = '_';
        } else if (c == '\n') {
            if (isDesc) {
                memcpy(out + o, "\n\t\t\t\t\t", 6);
                o += 6;
            } else {
                out[o++] = ' ';
            }
        } else {
            out[o++] = c;
        }
    }
    out[o] = '\0';
}

static int StoryMod_ItemIdFromName(const char* name);

static int StoryMod_ReadJsonFile(const char* path, char** outBuf) {
    FILE* f = fopen(path, "rb");
    long sz;
    char* buf;
    *outBuf = NULL;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) { fclose(f); return 0; }
    buf = (char*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return 0; }
    buf[sz] = '\0';
    fclose(f);
    *outBuf = buf;
    return 1;
}

static const char* StoryJsonFindStr(const char* json, const char* key, char* out, size_t outSz);

static void StoryMod_ParseItemsJson(const char* modId) {
    char path[512];
    char* json = NULL;
    const char* p;

    s_ModItemCount = 0;
    snprintf(path, sizeof(path), "mods/%s/items.json", modId);
    if (!StoryMod_ReadJsonFile(path, &json)) return;

    p = json;
    while ((p = strchr(p, '{')) != NULL && s_ModItemCount < MAX_MOD_ITEMS) {
        const char* q = p;
        int depth = 0;
        char obj[2048];
        size_t len;
        char idStr[64] = {0}, nameRaw[64] = {0}, descRaw[256] = {0};
        char modelRel[192] = {0}, soundRel[192] = {0};
        int itemId;

        for (; *q; q++) {
            if (*q == '{') depth++;
            else if (*q == '}') {
                depth--;
                if (depth == 0) { q++; break; }
            }
        }
        len = (size_t)(q - p);
        if (len >= sizeof(obj)) len = sizeof(obj) - 1;
        memcpy(obj, p, len);
        obj[len] = '\0';
        p = q;

        StoryJsonFindStr(obj, "id", idStr, sizeof(idStr));
        if (!idStr[0]) continue;
        itemId = StoryMod_ItemIdFromName(idStr);
        if (itemId < 0) itemId = atoi(idStr);
        if (itemId <= 0) continue;

        StoryJsonFindStr(obj, "name", nameRaw, sizeof(nameRaw));
        StoryJsonFindStr(obj, "description", descRaw, sizeof(descRaw));
        StoryJsonFindStr(obj, "model", modelRel, sizeof(modelRel));
        StoryJsonFindStr(obj, "sound", soundRel, sizeof(soundRel));

        {
            ModItemOverride* it = &s_ModItems[s_ModItemCount++];
            memset(it, 0, sizeof(*it));
            it->itemId = itemId;
            it->fileIdx = Pc_ItemUnq_FromItemId((u8)itemId);
            if (nameRaw[0]) StoryMod_FormatInvText(nameRaw, it->name, sizeof(it->name), 0);
            if (descRaw[0]) StoryMod_FormatInvText(descRaw, it->desc, sizeof(it->desc), 1);
            if (modelRel[0]) snprintf(it->modelPath, sizeof(it->modelPath), "mods/%s/%s", modId, modelRel);
            if (soundRel[0]) snprintf(it->soundPath, sizeof(it->soundPath), "mods/%s/%s", modId, soundRel);
        }
    }
    free(json);
    SH_LOG("[STORYMOD] Loaded %d item override(s) from %s", s_ModItemCount, path);
}

static void StoryMod_ParseWeaponsJson(const char* modId) {
    char path[512];
    char* json = NULL;
    const char* p;

    s_ModWeaponCount = 0;
    snprintf(path, sizeof(path), "mods/%s/weapons.json", modId);
    if (!StoryMod_ReadJsonFile(path, &json)) return;

    p = json;
    while ((p = strchr(p, '{')) != NULL && s_ModWeaponCount < MAX_MOD_WEAPONS) {
        const char* q = p;
        int depth = 0;
        char obj[1024];
        size_t len;
        char idStr[64] = {0}, extStr[48] = {0}, soundRel[192] = {0};
        float pMul = 1.0f, kMul = 1.0f;
        const char* fP;
        int itemId;

        for (; *q; q++) {
            if (*q == '{') depth++;
            else if (*q == '}') {
                depth--;
                if (depth == 0) { q++; break; }
            }
        }
        len = (size_t)(q - p);
        if (len >= sizeof(obj)) len = sizeof(obj) - 1;
        memcpy(obj, p, len);
        obj[len] = '\0';
        p = q;

        StoryJsonFindStr(obj, "id", idStr, sizeof(idStr));
        if (!idStr[0]) continue;
        itemId = StoryMod_ItemIdFromName(idStr);
        if (itemId < 0) itemId = atoi(idStr);
        if (itemId <= 0) continue;

        StoryJsonFindStr(obj, "extends", extStr, sizeof(extStr));
        StoryJsonFindStr(obj, "sound", soundRel, sizeof(soundRel));
        fP = strstr(obj, "\"power_mult\"");
        if (fP) { fP = strchr(fP, ':'); if (fP) sscanf(fP + 1, "%f", &pMul); }
        fP = strstr(obj, "\"knockback_mult\"");
        if (fP) { fP = strchr(fP, ':'); if (fP) sscanf(fP + 1, "%f", &kMul); }

        {
            ModWeaponOverride* w = &s_ModWeapons[s_ModWeaponCount++];
            memset(w, 0, sizeof(*w));
            w->itemId = itemId;
            w->powerMult = pMul > 0.0f ? pMul : 1.0f;
            w->knockbackMult = kMul > 0.0f ? kMul : 1.0f;
            snprintf(w->extends, sizeof(w->extends), "%s", extStr);
            if (soundRel[0]) snprintf(w->soundPath, sizeof(w->soundPath), "mods/%s/%s", modId, soundRel);
        }
    }
    free(json);
    SH_LOG("[STORYMOD] Loaded %d weapon override(s) from %s", s_ModWeaponCount, path);
}

static PcUiSound* StoryMod_GetOrLoadSound(const char* relPath) {
    int i;
    char fullPath[512];
    PcUiSound* snd;
    if (!s_ActiveModId[0] || !relPath || !relPath[0]) return NULL;
    for (i = 0; i < s_ModSoundCount; ++i) {
        if (strcmp(s_ModSounds[i].relPath, relPath) == 0) return s_ModSounds[i].snd;
    }
    if (s_ModSoundCount >= MAX_MOD_SOUNDS) return NULL;
    snprintf(fullPath, sizeof(fullPath), "mods/%s/%s", s_ActiveModId, relPath);
    snd = PcUiSound_Load(fullPath);
    snprintf(s_ModSounds[s_ModSoundCount].relPath, sizeof(s_ModSounds[s_ModSoundCount].relPath), "%s", relPath);
    s_ModSounds[s_ModSoundCount].snd = snd;
    s_ModSoundCount++;
    return snd;
}

const char* Pc_StoryMod_ItemNameOverride(int itemIdx) {
    int itemId = itemIdx + 32;
    int i;
    if (!s_ActiveModId[0] || itemIdx < 0) return NULL;
    for (i = 0; i < s_ModItemCount; ++i) {
        if (s_ModItems[i].itemId == itemId && s_ModItems[i].name[0]) return s_ModItems[i].name;
    }
    return NULL;
}

const char* Pc_StoryMod_ItemDescOverride(int itemIdx) {
    int itemId = itemIdx + 32;
    int i;
    if (!s_ActiveModId[0] || itemIdx < 0) return NULL;
    for (i = 0; i < s_ModItemCount; ++i) {
        if (s_ModItems[i].itemId == itemId && s_ModItems[i].desc[0]) return s_ModItems[i].desc;
    }
    return NULL;
}

const char* Pc_StoryMod_ItemModelPath(int fileIdx) {
    int i;
    if (!s_ActiveModId[0] || fileIdx < 0) return NULL;
    for (i = 0; i < s_ModItemCount; ++i) {
        if (s_ModItems[i].fileIdx == fileIdx && s_ModItems[i].modelPath[0]) return s_ModItems[i].modelPath;
    }
    return NULL;
}

const char* Pc_StoryMod_ItemSoundPath(int itemId) {
    int i;
    if (!s_ActiveModId[0]) return NULL;
    for (i = 0; i < s_ModItemCount; ++i) {
        if (s_ModItems[i].itemId == itemId && s_ModItems[i].soundPath[0]) return s_ModItems[i].soundPath;
    }
    return NULL;
}

float Pc_StoryMod_WeaponPowerMult(int itemId) {
    int i;
    if (!s_ActiveModId[0]) return 1.0f;
    for (i = 0; i < s_ModWeaponCount; ++i) {
        if (s_ModWeapons[i].itemId == itemId) return s_ModWeapons[i].powerMult;
    }
    return 1.0f;
}

float Pc_StoryMod_WeaponKnockbackMult(int itemId) {
    int i;
    if (!s_ActiveModId[0]) return 1.0f;
    for (i = 0; i < s_ModWeaponCount; ++i) {
        if (s_ModWeapons[i].itemId == itemId) return s_ModWeapons[i].knockbackMult;
    }
    return 1.0f;
}

const char* Pc_StoryMod_WeaponSoundPath(int itemId) {
    int i;
    if (!s_ActiveModId[0]) return NULL;
    for (i = 0; i < s_ModWeaponCount; ++i) {
        if (s_ModWeapons[i].itemId == itemId && s_ModWeapons[i].soundPath[0]) return s_ModWeapons[i].soundPath;
    }
    return NULL;
}

int Pc_StoryMod_ScaleWeaponDamage(int damageAmount, int attackerIsPlayer, int targetIsPlayer) {
    int itemId;
    float mult;
    if (!attackerIsPlayer || targetIsPlayer || !s_ActiveModId[0] || !g_SavegamePtr || damageAmount == 0)
        return damageAmount;
    itemId = (int)g_SavegamePtr->equippedWeapon;
    mult = Pc_StoryMod_WeaponPowerMult(itemId);
    if (mult > 0.0f && mult != 1.0f) {
        return (int)((double)damageAmount * (double)mult);
    }
    return damageAmount;
}

int Pc_StoryMod_ScaleWeaponKnockback(int knockback, int attackerIsPlayer, int targetIsPlayer) {
    int itemId;
    float mult;
    if (!attackerIsPlayer || targetIsPlayer || !s_ActiveModId[0] || !g_SavegamePtr || knockback == 0)
        return knockback;
    itemId = (int)g_SavegamePtr->equippedWeapon;
    mult = Pc_StoryMod_WeaponKnockbackMult(itemId);
    if (mult > 0.0f && mult != 1.0f) {
        return (int)((double)knockback * (double)mult);
    }
    return knockback;
}

int Pc_StoryMod_PlayWeaponSound(int itemId, float gain) {
    const char* rel = Pc_StoryMod_WeaponSoundPath(itemId);
    PcUiSound* snd;
    if (!rel) return 0;
    snd = StoryMod_GetOrLoadSound(rel);
    if (!snd) return 0;
    PcUiSound_PlayGain(snd, gain > 0.0f ? gain : 0.85f);
    return 1;
}

int Pc_StoryMod_PlayItemSound(int itemId, float gain) {
    const char* rel = Pc_StoryMod_ItemSoundPath(itemId);
    PcUiSound* snd;
    if (!rel) return 0;
    snd = StoryMod_GetOrLoadSound(rel);
    if (!snd) return 0;
    PcUiSound_PlayGain(snd, gain > 0.0f ? gain : 0.80f);
    return 1;
}

/* Status portrait override (uses free virtual pool slot 301 right after
 * HIRES_POOL_PLAYAS_SLOT=300, preserving slot 300 and all chara spills). */
#define HIRES_POOL_STATUS_PORTRAIT_SLOT 301
static int s_PortraitLoadedStory = -999;
static u16 s_PortraitClutWord = 0;

unsigned short Pc_StoryMod_StatusPortraitClut(void) {
    const char* rel;
    char fullPath[512];
    FILE* f;
    long sz;
    unsigned char* buf;

    if (!s_ActiveModId[0] || s_SelectedStoryIdx < 0 || s_SelectedStoryIdx >= s_StoryCount)
        return 0;
    if (s_PortraitLoadedStory == s_SelectedStoryIdx)
        return s_PortraitClutWord;

    s_PortraitLoadedStory = s_SelectedStoryIdx;
    s_PortraitClutWord = 0;
    rel = s_Stories[s_SelectedStoryIdx].portrait;
    if (!rel || !rel[0]) return 0;

    snprintf(fullPath, sizeof(fullPath), "mods/%s/%s", s_ActiveModId, rel);
    f = fopen(fullPath, "rb");
    if (!f) {
        SH_WARN("[STORYMOD] portrait not found: %s", fullPath);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return 0; }
    buf = (unsigned char*)malloc((size_t)sz);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return 0; }
    fclose(f);

    if (HiresOverride_PoolSlotRegister(HIRES_POOL_STATUS_PORTRAIT_SLOT, buf, (unsigned int)sz, 256, 256) == 0) {
        int clutX = (HIRES_POOL_STATUS_PORTRAIT_SLOT % 64) * 16;
        int clutY = HIRES_POOL_CLUT_ROW_BASE + (HIRES_POOL_STATUS_PORTRAIT_SLOT / 64) * 16;
        s_PortraitClutWord = (u16)(((clutY & 0x3FF) << 6) | ((clutX >> 4) & 0x3F));
        SH_LOG("[STORYMOD] Registered status portrait %s -> slot %d clut=0x%04X",
               fullPath, HIRES_POOL_STATUS_PORTRAIT_SLOT, (unsigned)s_PortraitClutWord);
    } else {
        SH_WARN("[STORYMOD] Failed to register status portrait %s", fullPath);
    }
    free(buf);
    return s_PortraitClutWord;
}

typedef struct StoryFlag {
    char name[64];
    int value;
} StoryFlag;

#define MAX_STORY_FLAGS 256
static StoryFlag s_Flags[MAX_STORY_FLAGS];
static int s_FlagCount = 0;

static int StoryMod_FindFlag(const char* name) {
    for (int i = 0; i < s_FlagCount; ++i) {
        if (strcmp(s_Flags[i].name, name) == 0) return i;
    }
    return -1;
}

static void StoryMod_SetFlagValue(const char* name, int value) {
    int idx;
    if (name == NULL || name[0] == '\0') return;
    idx = StoryMod_FindFlag(name);
    if (idx < 0 && s_FlagCount < MAX_STORY_FLAGS) {
        idx = s_FlagCount++;
        strncpy(s_Flags[idx].name, name, sizeof(s_Flags[idx].name) - 1);
        s_Flags[idx].name[sizeof(s_Flags[idx].name) - 1] = '\0';
    }
    if (idx >= 0) s_Flags[idx].value = value ? 1 : 0;
}

static int StoryMod_GetFlagValue(const char* name) {
    int idx = StoryMod_FindFlag(name);
    return (idx >= 0) ? (s_Flags[idx].value != 0) : 0;
}

/* --- Mod dialogue messages ------------------------------------------------ */
/* Convert editor text ("Hello world", '\n' breaks) into the engine's map
 * message format: '_' is a space, " ~N\n\t" starts a new line and " ~E " ends
 * the message (the char after ~N / ~E is that code's argument byte).
 * Auto word-wraps lines at STORYMOD_WRAP_COLS so SH1's Gfx_MapMsg_Draw (which
 * has no automatic wrapping) never overflows the screen edge. */
#define STORYMOD_WRAP_COLS 32

static void StoryMod_FormatMessageEx(const char* in, char* out, size_t outSz, int isChoice) {
    size_t o = 0;
    const char* p = in;
    int col = 0;

    if (outSz < 10) {
        if (outSz) out[0] = '\0';
        return;
    }
    out[o++] = '\t';
    while (*p != '\0' && o + 12 < outSz) {
        if (*p == '\r') { p++; continue; }
        /* Preserve native SH1 control codes like ~C2 / ~C7 / ~N / ~S4 without counting width. */
        if (*p == '~' && p[1] != '\0') {
            if (p[1] == 'C' && p[2] != '\0') {
                out[o++] = *p++;
                out[o++] = *p++;
                out[o++] = *p++;
                continue;
            }
            out[o++] = *p++;
            out[o++] = *p++;
            continue;
        }
        if (*p == '\n') {
            memcpy(out + o, " ~N\n\t", 5);
            o += 5;
            col = 0;
            p++;
            continue;
        }
        if (*p == ' ') {
            if (col == 0) { p++; continue; }
            const char* w = p + 1;
            int wlen = 0;
            while (w[wlen] != '\0' && w[wlen] != ' ' && w[wlen] != '\n' && w[wlen] != '\r') wlen++;
            if (wlen > 0 && col + 1 + wlen > STORYMOD_WRAP_COLS && w[0] != '~') {
                memcpy(out + o, " ~N\n\t", 5);
                o += 5;
                col = 0;
                p++;
                continue;
            }
            out[o++] = '_';
            col++;
            p++;
            continue;
        }
        if (col >= STORYMOD_WRAP_COLS) {
            memcpy(out + o, " ~N\n\t", 5);
            o += 5;
            col = 0;
        }
        out[o++] = *p++;
        col++;
    }
    if (isChoice) {
        memcpy(out + o, " ~S4 ", 5);
        o += 5;
    } else {
        memcpy(out + o, " ~E ", 4);
        o += 4;
    }
    out[o] = '\0';
}

static void StoryMod_FormatMessage(const char* in, char* out, size_t outSz) {
    StoryMod_FormatMessageEx(in, out, outSz, 0);
}

static int StoryMod_AddMessageEx(const char* text, int isChoice) {
    char formatted[288];
    int i;
    int idx = s_ModMsgCount;
    if (text == NULL || text[0] == '\0') return -1;
    StoryMod_FormatMessageEx(text, formatted, sizeof(formatted), isChoice);
    /* Deduplicate repeated Lua messages so the pool never leaks slots. */
    for (i = 0; i < s_ModMsgCount; ++i) {
        if (s_ModMsgs[i] >= s_ModMsgPool[0] && s_ModMsgs[i] < s_ModMsgPool[STORYMOD_MAX_MSGS] &&
            strcmp(s_ModMsgs[i], formatted) == 0) return i;
    }
    if (idx < 0 || idx >= STORYMOD_MAX_MSGS) return -1;
    memcpy(s_ModMsgPool[idx], formatted, sizeof(formatted));
    s_ModMsgs[idx] = s_ModMsgPool[idx];
    s_ModMsgCount++;
    return idx;
}

static int StoryMod_AddMessage(const char* text) {
    return StoryMod_AddMessageEx(text, 0);
}

/* Queue the game's own message box (SysState_ReadMessage) for a mod message.
 * Only from gameplay, and not on top of a pending map event transition
 * (e.g. a map's own intro cutscene on its first frames). Returns 1 when the
 * message was queued. */
static int StoryMod_MessageReady(void) {
    return g_SysWork.sysState == SysState_Gameplay && g_MapEventSysState == SysState_Invalid;
}

/* Use native SysState_ReadMessage with activationType = None and flags_8_13 = 1:
 * game_sys_states.c keeps g_DeltaTimeCpy alive for script-driven cutscene
 * messages (not button examines), so text + ~S4 Yes/No choices work 100%
 * natively while Lisa and every NPC keep breathing and animating in real time! */
static int StoryMod_ShowMessage(int msgIdx) {
    if (msgIdx < 0 || msgIdx >= s_ModMsgCount) return 0;
    if (!StoryMod_MessageReady()) return 0;
    memset(&s_ModMsgEvent, 0, sizeof(s_ModMsgEvent));
    s_ModMsgEvent.requiredEventFlag = EventFlag_None;
    s_ModMsgEvent.disabledEventFlag = EventFlag_None;
    s_ModMsgEvent.activationType = TriggerActivationType_None;
    s_ModMsgEvent.sysState = SysState_ReadMessage;
    s_ModMsgEvent.eventParam = (u32)msgIdx;
    s_ModMsgEvent.flags_8_13 = 1;
    g_MapEventData = &s_ModMsgEvent;
    g_MapEventParam = (u32)msgIdx;
    g_MapEventSysState = SysState_ReadMessage;
    return 1;
}

static const char* StoryJsonFindStr(const char* json, const char* key, char* out, size_t outSz) {
    char needle[64];
    const char* p;
    size_t n = 0;

    snprintf(needle, sizeof(needle), "\"%s\"", key);
    p = strstr(json, needle);
    if (p == NULL) return NULL;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else c = e;
        }
        if (n + 1 < outSz) out[n++] = c;
    }
    out[n] = '\0';
    return p;
}

static void StoryMod_ParseModJson(const char* path) {
    FILE* f = fopen(path, "rb");
    char* json;
    long size;
    char defaultStory[64] = {0};
    char envStory[64] = {0};
    const char* env = getenv("SH_STORY");
    int chosen = 0;

    if (!f) {
        SH_WARN("[STORYMOD] Could not open %s", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 1024 * 1024) {
        fclose(f);
        return;
    }
    json = (char*)malloc((size_t)size + 1);
    if (json == NULL) {
        fclose(f);
        return;
    }
    if (fread(json, 1, (size_t)size, f) != (size_t)size) {
        free(json);
        fclose(f);
        return;
    }
    json[size] = '\0';
    fclose(f);

    if (env != NULL && env[0]) snprintf(envStory, sizeof(envStory), "%s", env);
    StoryJsonFindStr(json, "default_story", defaultStory, sizeof(defaultStory));

    s_StoryCount = 0;
    s_SelectedStoryIdx = -1;
    s_CustomStoryActive = 0;
    if (s_OrigMapName[0] == '\0') {
        snprintf(s_OrigMapName, sizeof(s_OrigMapName), "%s", g_PcConfig.mapName);
    }
    {
        const char* stories = strstr(json, "\"stories\"");
        if (stories != NULL) {
            const char* p = strchr(stories, '[');
            int first = 1;
            while (p != NULL && *p != '\0' && *p != ']') {
                const char* objStart = strchr(p, '{');
                const char* q;
                int depth = 0;
                char obj[2048];
                size_t len;
                char id[64] = {0}, title[64] = {0}, sm[64] = {0}, ch[48] = {0}, port[160] = {0}, start[512] = {0};
                int isChosen = 0;

                if (objStart == NULL) break;
                q = objStart;
                for (; *q; q++) {
                    if (*q == '{') depth++;
                    else if (*q == '}') {
                        depth--;
                        if (depth == 0) { q++; break; }
                    }
                }
                len = (size_t)(q - objStart);
                if (len >= sizeof(obj)) len = sizeof(obj) - 1;
                memcpy(obj, objStart, len);
                obj[len] = '\0';

                StoryJsonFindStr(obj, "id", id, sizeof(id));
                StoryJsonFindStr(obj, "title", title, sizeof(title));
                StoryJsonFindStr(obj, "start_map", sm, sizeof(sm));
                StoryJsonFindStr(obj, "character", ch, sizeof(ch));
                StoryJsonFindStr(obj, "portrait", port, sizeof(port));
                StoryJsonFindStr(obj, "editor_start", start, sizeof(start));

                if (s_StoryCount < MAX_MOD_STORIES) {
                    StoryDef* sd = &s_Stories[s_StoryCount];
                    memset(sd, 0, sizeof(*sd));
                    snprintf(sd->id, sizeof(sd->id), "%s", id);
                    snprintf(sd->title, sizeof(sd->title), "%s", title[0] ? title : id);
                    snprintf(sd->startMap, sizeof(sd->startMap), "%s", sm);
                    snprintf(sd->character, sizeof(sd->character), "%s", ch);
                    snprintf(sd->portrait, sizeof(sd->portrait), "%s", port);
                    snprintf(sd->editorStart, sizeof(sd->editorStart), "%s", start);
                    {
                        const char* dv = strstr(obj, "\"disable_vanilla_events\"");
                        if (dv != NULL) {
                            const char* col = strchr(dv, ':');
                            if (col != NULL) {
                                col++;
                                while (*col == ' ' || *col == '\t') col++;
                                if (strncmp(col, "true", 4) == 0 || *col == '1')
                                    sd->disableVanillaEvents = 1;
                            }
                        }
                    }
                    {
                        const char* fp = strstr(obj, "\"editor_flags\"");
                        if (fp != NULL) {
                            const char* lb = strchr(fp, '[');
                            const char* rb = lb ? strchr(lb, ']') : NULL;
                            if (lb && rb) {
                                const char* c = lb + 1;
                                while (c < rb && sd->flagCount < 32) {
                                    while (c < rb && (*c < '0' || *c > '9')) c++;
                                    if (c >= rb) break;
                                    sd->flags[sd->flagCount++] = atoi(c);
                                    while (c < rb && *c >= '0' && *c <= '9') c++;
                                }
                            }
                        }
                    }

                    if (envStory[0]) isChosen = (strcmp(envStory, id) == 0);
                    else if (defaultStory[0]) isChosen = (strcmp(defaultStory, id) == 0);
                    else isChosen = first;
                    first = 0;

                    if (isChosen && !chosen) {
                        chosen = 1;
                        s_SelectedStoryIdx = s_StoryCount;
                        s_DisableVanillaEvents = sd->disableVanillaEvents;
                        if (sm[0] && strlen(sm) < sizeof(g_PcConfig.mapName)) {
                            strcpy(g_PcConfig.mapName, sm);
                            strcpy(s_ActiveMapName, sm);
                            SH_LOG("[STORYMOD] story '%s': start_map -> %s", id, sm);
                        }
                        snprintf(s_StoryStartCmds, sizeof(s_StoryStartCmds), "%s", start);
                        s_StoryFlagCount = sd->flagCount;
                        memcpy(s_StoryFlags, sd->flags, sizeof(s_StoryFlags));
                        s_StoryFlagsApplied = 0;
                        s_StoryCmdsApplied = 0;
                        SH_LOG("[STORYMOD] story '%s' selected (%d editor flag(s))", id, s_StoryFlagCount);
                    }
                    s_StoryCount++;
                }
                p = q;
                while (*p == ' ' || *p == ',' || *p == '\n' || *p == '\r' || *p == '\t') p++;
            }
        }
    }

    if (!chosen) {
        char sm[64] = {0};
        StoryJsonFindStr(json, "start_map", sm, sizeof(sm));
        if (sm[0] && strlen(sm) < sizeof(g_PcConfig.mapName)) {
            strcpy(g_PcConfig.mapName, sm);
            strcpy(s_ActiveMapName, sm);
            SH_LOG("[STORYMOD] start_map overridden to %s", sm);
        }
    }
    free(json);
}

static void StoryMod_ParseStrField(const char* line, const char* key, char* dst, size_t dstSz) {
    char needle[64];
    const char* s;
    size_t n = 0;

    snprintf(needle, sizeof(needle), "\"%s\": \"", key);
    s = strstr(line, needle);
    if (s == NULL) return;
    s += strlen(needle);
    /* Editor saves strings through JsonEscape: decode \n \r \t \" \\ while
     * copying up to the closing quote, so dialogue text can carry line breaks. */
    while (*s != '\0' && *s != '"' && n + 1 < dstSz) {
        char c = *s++;
        if (c == '\\' && *s != '\0') {
            char e = *s++;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else c = e;
        }
        dst[n++] = c;
    }
    dst[n] = '\0';
}

static void StoryMod_LoadEditorObjects(const char* modId, const char* mapName) {
    char path[512];
    FILE* f;
    char line[2048];

    s_ObjectCount = 0;
    snprintf(path, sizeof(path), "mods/%s/maps/%s/editor_objects.json", modId, mapName);
    f = fopen(path, "rb");
    if (!f) return;

    while (fgets(line, sizeof(line), f) && s_ObjectCount < MAX_STORY_OBJECTS) {
        const char* idP = strstr(line, "\"id\": \"");
        const char* kindP = strstr(line, "\"kind\": \"");
        const char* posP = strstr(line, "\"pos\": [");
        const char* idEnd;
        const char* kindEnd;
        StoryObject* o;
        size_t idLen;
        size_t kLen;

        if (!idP || !kindP || !posP) continue;
        idEnd = strchr(idP + 7, '"');
        kindEnd = strchr(kindP + 9, '"');
        if (!idEnd || !kindEnd) continue;

        o = &s_Objects[s_ObjectCount++];
        memset(o, 0, sizeof(*o));
        o->state = -1;
        o->msgIdx = -1;
        idLen = (size_t)(idEnd - (idP + 7));
        if (idLen >= sizeof(o->id)) idLen = sizeof(o->id) - 1;
        memcpy(o->id, idP + 7, idLen);

        kLen = (size_t)(kindEnd - (kindP + 9));
        if (kLen >= sizeof(o->kind)) kLen = sizeof(o->kind) - 1;
        memcpy(o->kind, kindP + 9, kLen);

        sscanf(posP + 8, "%f, %f, %f", &o->x, &o->y, &o->z);
        {
            const char* rotP = strstr(line, "\"rot\": [");
            const char* sclP = strstr(line, "\"scale\": [");
            if (rotP) sscanf(rotP + 8, "%f, %f, %f", &o->rx, &o->ry, &o->rz);
            if (sclP) sscanf(sclP + 10, "%f, %f, %f", &o->sx, &o->sy, &o->sz);
            else { o->sx = o->sy = o->sz = 1.0f; }
        }
        StoryMod_ParseStrField(line, "chara", o->chara, sizeof(o->chara));
        StoryMod_ParseStrField(line, "item", o->item, sizeof(o->item));
        StoryMod_ParseStrField(line, "text", o->text, sizeof(o->text));
        StoryMod_ParseStrField(line, "flag", o->flag, sizeof(o->flag));
        StoryMod_ParseStrField(line, "activation", o->activation, sizeof(o->activation));
        if (strstr(line, "\"once\": true") != NULL) o->once = 1;
        StoryMod_ParseStrField(line, "target_map", o->targetMap, sizeof(o->targetMap));
        if (strstr(line, "\"target_point\": ") != NULL)
            sscanf(strstr(line, "\"target_point\": ") + 16, "%d", &o->targetPoint);
        if (strstr(line, "\"room\": ") != NULL)
            sscanf(strstr(line, "\"room\": ") + 8, "%d", &o->roomIdx);
        StoryMod_ParseStrField(line, "weather_kind", o->weatherKind, sizeof(o->weatherKind));
        if (strstr(line, "\"slope\": [") != NULL) {
            const char* sp = strstr(line, "\"slope\": [");
            sp += strlen("\"slope\": [");
            sscanf(sp, "%f, %f", &o->slopeX, &o->slopeZ);
        }
        if (strstr(line, "\"state\": ") != NULL)
            sscanf(strstr(line, "\"state\": ") + 9, "%d", &o->state);
        if (strstr(line, "\"has_target_pos\": true") != NULL) {
            const char* tp = strstr(line, "\"target_pos\": [");
            if (tp != NULL) {
                tp += strlen("\"target_pos\": [");
                if (sscanf(tp, "%f, %f, %f", &o->targetX, &o->targetY, &o->targetZ) == 3)
                    o->hasTargetPos = 1;
            }
        }
    }
    fclose(f);
    SH_LOG("[STORYMOD] Loaded %d editor object(s) from %s", s_ObjectCount, path);
}

#ifdef SH_LUA
static int l_sh_log(lua_State* L) {
    SH_LOG("[STORYMOD LUA] %s", luaL_checkstring(L, 1));
    return 0;
}

static int l_sh_mod_id(lua_State* L) {
    lua_pushstring(L, s_ActiveModId);
    return 1;
}

static int l_sh_map_name(lua_State* L) {
    lua_pushstring(L, s_ActiveMapName[0] ? s_ActiveMapName : g_PcConfig.mapName);
    return 1;
}

static int l_sh_get_spawn(lua_State* L) {
    if (!s_HasSpawnOverride) return 0;
    lua_pushnumber(L, s_SpawnX);
    lua_pushnumber(L, s_SpawnY);
    lua_pushnumber(L, s_SpawnZ);
    return 3;
}

static int l_sh_get_player_pos(lua_State* L) {
    s_SubCharacter* hr = &g_SysWork.playerWork.player;
    lua_pushnumber(L, (double)hr->position.vx / 4096.0);
    lua_pushnumber(L, -(double)hr->position.vy / 4096.0);
    lua_pushnumber(L, -(double)hr->position.vz / 4096.0);
    return 3;
}

static int l_sh_set_player_pos(lua_State* L) {
    float x = (float)luaL_checknumber(L, 1);
    float y = (float)luaL_checknumber(L, 2);
    float z = (float)luaL_checknumber(L, 3);
    s_SubCharacter* hr = &g_SysWork.playerWork.player;
    hr->position.vx = (q19_12)(x * 4096.0f);
    hr->position.vy = (q19_12)(-y * 4096.0f);
    hr->position.vz = (q19_12)(-z * 4096.0f);
    return 0;
}

static int l_sh_get_flag(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int idx = StoryMod_FindFlag(name);
    lua_pushboolean(L, (idx >= 0) ? (s_Flags[idx].value != 0) : 0);
    return 1;
}

static int l_sh_set_flag(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int val = lua_toboolean(L, 2);
    int idx = StoryMod_FindFlag(name);
    if (idx < 0 && s_FlagCount < MAX_STORY_FLAGS) {
        idx = s_FlagCount++;
        strncpy(s_Flags[idx].name, name, sizeof(s_Flags[idx].name) - 1);
        s_Flags[idx].name[sizeof(s_Flags[idx].name) - 1] = '\0';
    }
    if (idx >= 0) s_Flags[idx].value = val;
    return 0;
}

static int l_sh_show_message(lua_State* L) {
    const char* msg = luaL_checkstring(L, 1);
    SH_LOG("[STORYMOD MSG] %s", msg);
    extern void Pc_RaToast_Show(const char* title, const char* desc, const char* badge, unsigned pts);
    Pc_RaToast_Show(s_ActiveModId[0] ? s_ActiveModId : "Story Mod", msg, "", 0);
    return 0;
}

static int l_sh_get_health(lua_State* L) {
    lua_pushnumber(L, (double)g_SysWork.playerWork.player.health / 4096.0);
    return 1;
}

static int l_sh_set_health(lua_State* L) {
    float hp = (float)luaL_checknumber(L, 1);
    g_SysWork.playerWork.player.health = (q19_12)(hp * 4096.0f);
    return 0;
}

static int l_sh_is_action_pressed(lua_State* L) {
    int pressed = 0;
    if (g_Controller0 && g_GameWorkPtr) {
        u16 btn = g_GameWorkPtr->config.controllerConfig.enter;
        pressed = (g_Controller0->clickedBtnFlags & btn) != 0;
    }
    lua_pushboolean(L, pressed);
    return 1;
}

static int l_sh_get_save_flag(lua_State* L) {
    int flagId = (int)luaL_checkinteger(L, 1);
    int val = 0;
    if (g_SavegamePtr && flagId >= 0 && flagId < 32 * 52) {
        val = (g_SavegamePtr->eventFlags[flagId >> 5] >> (flagId & 31)) & 1;
    }
    lua_pushboolean(L, val);
    return 1;
}

static int l_sh_set_save_flag(lua_State* L) {
    int flagId = (int)luaL_checkinteger(L, 1);
    int val = lua_toboolean(L, 2);
    if (g_SavegamePtr && flagId >= 0 && flagId < 32 * 52) {
        if (val) g_SavegamePtr->eventFlags[flagId >> 5] |=  (1u << (flagId & 31));
        else     g_SavegamePtr->eventFlags[flagId >> 5] &= ~(1u << (flagId & 31));
    }
    return 0;
}

static int l_sh_load_map(lua_State* L) {
    const char* mapName = luaL_checkstring(L, 1);
    int arrivalIdx = lua_isnoneornil(L, 2) ? -1 : (int)luaL_checkinteger(L, 2);
    int hasTargetPos = (!lua_isnoneornil(L, 3) && !lua_isnoneornil(L, 4));
    float targetX = hasTargetPos ? (float)luaL_checknumber(L, 3) : 0.0f;
    float targetZ = hasTargetPos ? (float)luaL_checknumber(L, 4) : 0.0f;
    int destMap;

    if (!mapName || !mapName[0]) {
        lua_pushboolean(L, 0);
        return 1;
    }
    destMap = MapRegistry_FindByName(mapName);
    if (destMap < 0 || destMap > 63) {
        SH_WARN("[STORYMOD] load_map: invalid map '%s' (idx=%d)", mapName, destMap);
        lua_pushboolean(L, 0);
        return 1;
    }

    strncpy(g_PcConfig.mapName, mapName, sizeof(g_PcConfig.mapName) - 1);
    g_PcConfig.mapName[sizeof(g_PcConfig.mapName) - 1] = '\0';
    strncpy(s_ActiveMapName, g_PcConfig.mapName, sizeof(s_ActiveMapName) - 1);
    s_ActiveMapName[sizeof(s_ActiveMapName) - 1] = '\0';

    /* Trigger a real SysState_LoadOverlay area transition when called during gameplay. */
    if (g_SysWork.sysState == SysState_Gameplay && g_MapEventSysState == SysState_Invalid && g_SavegamePtr) {
        int curMap = (int)g_SavegamePtr->mapIdx;
        int curPoints = Pc_MapPointCount(curMap);
        int useArrival = arrivalIdx;

        /* s_EventData.eventParam is 8-bit (0..255). Slot 250 stays safely inside u8
         * and above OnMapLoad's door-point cap (< 250). */
        if (hasTargetPos || useArrival < 0 || useArrival >= curPoints || useArrival > 255) {
            int slot = 250;
            if (g_MapOverlayHdr.mapPoints != s_ModPoints && g_MapOverlayHdr.mapPoints != NULL) {
                int copyN = curPoints;
                int i;
                if (copyN < 0) copyN = 0;
                if (copyN > slot) copyN = slot;
                if (g_pMapOverlayHeader != &s_ModHdr) {
                    s_ModHdr = g_MapOverlayHdr;
                    g_pMapOverlayHeader = &s_ModHdr;
                }
                for (i = 0; i < copyN; ++i) s_ModPoints[i] = g_MapOverlayHdr.mapPoints[i];
                s_ModHdr.mapPoints = s_ModPoints;
                g_MapOverlayHdr.mapPoints = s_ModPoints;
            }
            memset(&s_ModPoints[slot], 0, sizeof(s_MapPoint2d));
            if (hasTargetPos) {
                s_ModPoints[slot].positionX = Q12(targetX);
                s_ModPoints[slot].positionZ = Q12(-targetZ);
            } else {
                s_MapPoint2d fallback;
                if (Pc_ArrivalPoint(destMap, &fallback)) {
                    s_ModPoints[slot] = fallback;
                } else {
                    SH_WARN("[STORYMOD] load_map: no harvested arrival point for '%s' (%d), defaulting to (0,0)",
                            mapName, destMap);
                }
            }
            useArrival = slot;
        }

        memset(&s_LuaLoadMapEvent, 0, sizeof(s_LuaLoadMapEvent));
        s_LuaLoadMapEvent.requiredEventFlag = EventFlag_None;
        s_LuaLoadMapEvent.disabledEventFlag = EventFlag_None;
        s_LuaLoadMapEvent.activationType = TriggerActivationType_None;
        s_LuaLoadMapEvent.sysState = SysState_LoadOverlay;
        s_LuaLoadMapEvent.mapIdx = (u32)destMap;
        s_LuaLoadMapEvent.eventParam = (u32)useArrival;
        g_MapEventData = &s_LuaLoadMapEvent;
        g_MapEventParam = (u32)useArrival;
        g_MapEventSysState = SysState_LoadOverlay;
        SH_LOG("[STORYMOD] Triggered real map transition -> %s (mapIdx=%d, arrival=%d)",
               s_ActiveMapName, destMap, useArrival);
        lua_pushboolean(L, 1);
        return 1;
    }

    StoryMod_LoadEditorObjects(s_ActiveModId, s_ActiveMapName);
    SH_LOG("[STORYMOD] Deferred map switch to %s", s_ActiveMapName);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sh_set_night(lua_State* L) {
    int on = lua_isnone(L, 1) ? 1 : (lua_toboolean(L, 1) != 0);
    int turnLight = lua_isnone(L, 2) ? on : (lua_toboolean(L, 2) != 0);
    g_PcNightOverride = on ? 1 : 0;
    if (g_SysWork.sysState == SysState_Gameplay) {
        Gfx_MapEffectsAssign((s_MapOverlayHdr*)&g_MapOverlayHdr);
    }
    if (on && turnLight) {
        Game_TurnFlashlightOn();
    }
    SH_LOG("[STORYMOD] set_night(%d, flashlight=%d)", g_PcNightOverride, on && turnLight);
    return 0;
}

static int l_sh_is_night(lua_State* L) {
    lua_pushboolean(L, g_PcNightOverride != 0);
    return 1;
}

static int l_sh_set_map_effects(lua_State* L) {
    int idx0 = (int)luaL_checkinteger(L, 1);
    int idx1 = (int)luaL_optinteger(L, 2, idx0);
    Gfx_MapEffectsUpdate(idx0, idx1, 0, NULL, 0, 0);
    SH_LOG("[STORYMOD] set_map_effects(%d, %d)", idx0, idx1);
    return 0;
}

static int l_sh_get_objects(lua_State* L) {
    lua_newtable(L);
    for (int i = 0; i < s_ObjectCount; ++i) {
        lua_newtable(L);
        lua_pushstring(L, s_Objects[i].id);   lua_setfield(L, -2, "id");
        lua_pushstring(L, s_Objects[i].kind); lua_setfield(L, -2, "kind");
        lua_pushnumber(L, s_Objects[i].x);    lua_setfield(L, -2, "x");
        lua_pushnumber(L, s_Objects[i].y);    lua_setfield(L, -2, "y");
        lua_pushnumber(L, s_Objects[i].z);    lua_setfield(L, -2, "z");
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int l_sh_get_object(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    for (int i = 0; i < s_ObjectCount; ++i) {
        if (strcmp(s_Objects[i].id, id) == 0) {
            lua_newtable(L);
            lua_pushstring(L, s_Objects[i].id);   lua_setfield(L, -2, "id");
            lua_pushstring(L, s_Objects[i].kind); lua_setfield(L, -2, "kind");
            lua_pushnumber(L, s_Objects[i].x);    lua_setfield(L, -2, "x");
            lua_pushnumber(L, s_Objects[i].y);    lua_setfield(L, -2, "y");
            lua_pushnumber(L, s_Objects[i].z);    lua_setfield(L, -2, "z");
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

static int l_sh_show_text(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    int idx = StoryMod_AddMessageEx(text, 0);
    if (idx >= 0 && !StoryMod_ShowMessage(idx)) idx = -1;
    lua_pushinteger(L, idx);
    return 1;
}

static int l_sh_ask_text(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    int idx = StoryMod_AddMessageEx(text, 1);
    if (idx >= 0 && !StoryMod_ShowMessage(idx)) idx = -1;
    lua_pushinteger(L, idx);
    return 1;
}

static int l_sh_last_choice(lua_State* L) {
    lua_pushinteger(L, (int)g_MapMsg_Select.selectedEntryIdx);
    return 1;
}

static int l_sh_give_item(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    char upper[96];
    char cmd[128];
    size_t n = strlen(name), i;
    if (n > sizeof(upper) - 1) n = sizeof(upper) - 1;
    for (i = 0; i < n; ++i) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        upper[i] = c;
    }
    upper[n] = '\0';
    snprintf(cmd, sizeof(cmd), "GIVE %s", upper);
    { extern void Pc_ConsoleExec(const char* line); Pc_ConsoleExec(cmd); }
    return 0;
}

static int StoryMod_StrCaseEq(const char* a, const char* b);

static int StoryMod_ItemIdFromName(const char* name) {
    static const struct { const char* name; int id; } kItems[] = {
        { "HEALTHDRINK",    InvItemId_HealthDrink },
        { "FIRSTAIDKIT",    InvItemId_FirstAidKit },
        { "AMPOULE",        InvItemId_Ampoule },
        { "KITCHENKNIFE",   InvItemId_KitchenKnife },
        { "KNIFE",          InvItemId_KitchenKnife },
        { "STEELPIPE",      InvItemId_SteelPipe },
        { "HAMMER",         InvItemId_Hammer },
        { "HANDGUN",        InvItemId_Handgun },
        { "SHOTGUN",        InvItemId_Shotgun },
        { "HUNTINGRIFLE",   InvItemId_HuntingRifle },
        { "HANDGUNBULLETS", InvItemId_HandgunBullets },
        { "SHOTGUNSHELLS",  InvItemId_ShotgunShells },
        { "RIFLESHELLS",    InvItemId_RifleShells },
        { "FLASHLIGHT",     InvItemId_Flashlight },
        { "POCKETRADIO",    InvItemId_PocketRadio },
        { "RADIO",          InvItemId_PocketRadio },
        { "PLASTICBOTTLE",  InvItemId_PlasticBottle },
    };
    int i;
    for (i = 0; i < (int)(sizeof(kItems) / sizeof(kItems[0])); ++i) {
        if (StoryMod_StrCaseEq(name, kItems[i].name)) return kItems[i].id;
    }
    return -1;
}

static int l_sh_clear_inventory(lua_State* L) {
    int i;
    (void)L;
    if (!g_SavegamePtr) return 0;
    memset(g_SavegamePtr->items, 0, sizeof(g_SavegamePtr->items));
    for (i = 0; i < INV_ITEM_COUNT_MAX; ++i) {
        g_SavegamePtr->items[i].id_0 = (u8)InvItemId_Empty;
    }
    g_SavegamePtr->equippedWeapon = InvItemId_Unequipped;
    g_Inventory_EquippedItem = InvItemId_Unequipped;
    g_SysWork.playerCombat.weaponAttack = NO_VALUE;
    g_SysWork.playerCombat.weaponInventoryIdx = NO_VALUE;
    g_SysWork.playerCombat.isAiming = false;
    g_SavegamePtr->itemToggleFlags &= ~ItemToggleFlag_RadioOn;
    g_SavegamePtr->itemToggleFlags |= ItemToggleFlag_FlashlightOff;
    g_SavegamePtr->inventorySlotCount = (u8)func_8004F190(g_SavegamePtr);
    Item_HeldItemModelFree();
    Gfx_PlayerHeldItemAttach(NO_VALUE);
    func_8003D03C();
    SH_LOG("[STORYMOD] Inventory cleared (unarmed)");
    return 0;
}

static int l_sh_set_item(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int count = (int)luaL_optinteger(L, 2, 1);
    int itemId = StoryMod_ItemIdFromName(name);
    int i;
    if (!g_SavegamePtr || itemId < 0) {
        SH_WARN("[STORYMOD] set_item: unknown item '%s'", name);
        lua_pushboolean(L, 0);
        return 1;
    }
    if (count < 1) count = 1;
    if (count > 255) count = 255;
    for (i = 0; i < INV_ITEM_COUNT_MAX; ++i) {
        if (g_SavegamePtr->items[i].id_0 == (u8)itemId) {
            g_SavegamePtr->items[i].count_1 = (u8)count;
            g_SavegamePtr->inventorySlotCount = (u8)func_8004F190(g_SavegamePtr);
            SH_LOG("[STORYMOD] set_item '%s' (id=%d) x%d (updated)", name, itemId, count);
            lua_pushboolean(L, 1);
            return 1;
        }
    }
    for (i = 0; i < INV_ITEM_COUNT_MAX; ++i) {
        u8 cur = g_SavegamePtr->items[i].id_0;
        if (cur == InvItemId_Unequipped || cur == (u8)InvItemId_Empty) {
            g_SavegamePtr->items[i].id_0 = (u8)itemId;
            g_SavegamePtr->items[i].count_1 = (u8)count;
            g_SavegamePtr->items[i].command_2 = 0;
            g_SavegamePtr->inventorySlotCount = (u8)func_8004F190(g_SavegamePtr);
            SH_LOG("[STORYMOD] set_item '%s' (id=%d) x%d (slot=%d, slots=%d)",
                   name, itemId, count, i, (int)g_SavegamePtr->inventorySlotCount);
            lua_pushboolean(L, 1);
            return 1;
        }
    }
    SH_WARN("[STORYMOD] set_item: inventory full for '%s'", name);
    lua_pushboolean(L, 0);
    return 1;
}

static int l_sh_set_radio(lua_State* L) {
    int on = lua_toboolean(L, 1);
    if (!g_SavegamePtr) return 0;
    if (on) g_SavegamePtr->itemToggleFlags |=  ItemToggleFlag_RadioOn;
    else    g_SavegamePtr->itemToggleFlags &= ~ItemToggleFlag_RadioOn;
    return 0;
}

/* --- Dynamic Lua 3D PS1 props (e.g. "flashlight") ------------------------- */
#define STORYMOD_MAX_PROPS 16
typedef struct StoryProp {
    int   active;
    char  id[48];
    char  kind[24];
    float x, y, z;
    float yawDeg;
} StoryProp;
static StoryProp s_ModProps[STORYMOD_MAX_PROPS];

static void StoryMod_ClearProps(void) {
    memset(s_ModProps, 0, sizeof(s_ModProps));
}

static void StoryMod_EmitPolyF3(GsOT* ot, s32 arg1,
                                float lx0, float ly0, float lz0,
                                float lx1, float ly1, float lz1,
                                float lx2, float ly2, float lz2,
                                u8 r, u8 g, u8 b) {
    SVECTOR sv[3];
    DVECTOR sxy[3];
    s32 depth[3];
    s32 flag[3];
    float pts[3][3] = { {lx0, ly0, lz0}, {lx1, ly1, lz1}, {lx2, ly2, lz2} };
    int j;
    for (j = 0; j < 3; ++j) {
        sv[j].vx = (s16)(pts[j][0] * 256.0f);
        sv[j].vy = (s16)(-pts[j][1] * 256.0f); /* editor Y-up -> game Y-down */
        sv[j].vz = (s16)(-pts[j][2] * 256.0f); /* editor Z -> game -Z */
        depth[j] = (s32)RotTransPers(&sv[j], (long*)&sxy[j], (long*)&flag[j], (long*)&flag[j]);
        if (depth[j] <= 24) return;
    }
    {
        s32 d = (depth[0] + depth[1] + depth[2]) / 3;
        s32 bucket;
        POLY_F3* poly = (POLY_F3*)GsOUT_PACKET_P;
        if (d <= 24) d = 24;
        bucket = d >> arg1;
        if (bucket < 0) bucket = 0;
        if (bucket >= ORDERING_TABLE_SIZE) bucket = ORDERING_TABLE_SIZE - 1;
        setPolyF3(poly);
        poly->r0 = r;
        poly->g0 = g;
        poly->b0 = b;
        poly->x0 = (short)sxy[0].vx; poly->y0 = (short)sxy[0].vy;
        poly->x1 = (short)sxy[1].vx; poly->y1 = (short)sxy[1].vy;
        poly->x2 = (short)sxy[2].vx; poly->y2 = (short)sxy[2].vy;
        addPrim(&ot->org[bucket], poly);
        GsOUT_PACKET_P = (PACKET*)(poly + 1);
    }
}

static void StoryMod_EmitBox(GsOT* ot, s32 arg1,
                             float cy, float sy,
                             float x0, float y0, float z0,
                             float x1, float y1, float z1,
                             u8 rTop, u8 gTop, u8 bTop,
                             u8 rSide, u8 gSide, u8 bSide,
                             u8 rFront, u8 gFront, u8 bFront) {
    #define RX(lx, lz) ((lx) * cy + (lz) * sy)
    #define RZ(lx, lz) (-(lx) * sy + (lz) * cy)
    #define QUAD(ax,ay,az, bx,by,bz, cx,cyy,cz, dx,dy,dz, rr,gg,bb) \
        StoryMod_EmitPolyF3(ot, arg1, RX(ax,az),ay,RZ(ax,az), RX(bx,bz),by,RZ(bx,bz), RX(cx,cz),cyy,RZ(cx,cz), rr,gg,bb); \
        StoryMod_EmitPolyF3(ot, arg1, RX(ax,az),ay,RZ(ax,az), RX(cx,cz),cyy,RZ(cx,cz), RX(dx,dz),dy,RZ(dx,dz), rr,gg,bb)
    /* Top */
    QUAD(x0,y1,z0, x1,y1,z0, x1,y1,z1, x0,y1,z1, rTop, gTop, bTop);
    /* Bottom */
    QUAD(x0,y0,z1, x1,y0,z1, x1,y0,z0, x0,y0,z0, (u8)(rSide*3/4), (u8)(gSide*3/4), (u8)(bSide*3/4));
    /* Front (+Z) & Back (-Z) */
    QUAD(x0,y0,z1, x1,y0,z1, x1,y1,z1, x0,y1,z1, rFront, gFront, bFront);
    QUAD(x1,y0,z0, x0,y0,z0, x0,y1,z0, x1,y1,z0, rSide, gSide, bSide);
    /* Left (-X) & Right (+X) */
    QUAD(x0,y0,z0, x0,y0,z1, x0,y1,z1, x0,y1,z0, rSide, gSide, bSide);
    QUAD(x1,y0,z1, x1,y0,z0, x1,y1,z0, x1,y1,z1, rFront, gFront, bFront);
    #undef QUAD
    #undef RX
    #undef RZ
}

/* Matches Harry's iconic 1999 SH1 yellow/orange boxy pocket flashlight
 * (FILE_ITEM_UNQE0_TMD): warm amber box casing, upright silver reflector dish
 * & bright glowing glass lens, dark thumb switch & side clip stripe. */
static void StoryMod_DrawFlashlightProp(GsOT* ot, s32 arg1, const StoryProp* p) {
    MATRIX mat;
    float cy = cosf(p->yawDeg * 0.01745329f);
    float sy = sinf(p->yawDeg * 0.01745329f);
    const int segs = 8;
    const float rDish = 0.036f;
    const float zDish = 0.058f;
    const float yDish = 0.088f;
    int i;

    Vw_WorldScreenMatrixAtPositionGet(&mat, Q12(p->x), Q12(-p->y), Q12(-p->z));
    SetRotMatrix(&mat);
    SetTransMatrix(&mat);

    /* Iconic chunky amber/yellow rectangular body resting flat on the tabletop */
    StoryMod_EmitBox(ot, arg1, cy, sy,
                     -0.038f, 0.000f, -0.095f,
                      0.038f, 0.058f,  0.095f,
                     228, 174, 102,   /* warm amber top */
                     178, 124,  66,   /* shaded side */
                     206, 152,  84);  /* front bevel */

    /* Raised front bezel housing where the round reflector sits */
    StoryMod_EmitBox(ot, arg1, cy, sy,
                     -0.036f, 0.058f,  0.018f,
                      0.036f, 0.118f,  0.058f,
                     212, 158,  92,
                     164, 114,  60,
                     194, 140,  78);

    /* Dark metal clip strip / seam along the body */
    StoryMod_EmitBox(ot, arg1, cy, sy,
                     -0.042f, 0.022f, -0.068f,
                     -0.038f, 0.038f,  0.028f,
                      62,  60,  56,
                      48,  46,  42,
                      56,  54,  50);

    /* Small red power switch slider on top */
    StoryMod_EmitBox(ot, arg1, cy, sy,
                     -0.016f, 0.058f, -0.048f,
                      0.016f, 0.070f, -0.018f,
                     205,  52,  44,
                     145,  34,  28,
                     175,  44,  36);

    /* Silver parabolic dish rim + bright glowing glass lens face */
    #define RX(lx, lz) ((lx) * cy + (lz) * sy)
    #define RZ(lx, lz) (-(lx) * sy + (lz) * cy)
    for (i = 0; i < segs; ++i) {
        float a0 = (float)i * 6.2831853f / (float)segs;
        float a1 = (float)(i + 1) * 6.2831853f / (float)segs;
        float c0 = cosf(a0), s0 = sinf(a0);
        float c1 = cosf(a1), s1 = sinf(a1);
        float rOuter = rDish * 1.15f;
        float x0o = c0 * rOuter, y0o = yDish + s0 * rOuter;
        float x1o = c1 * rOuter, y1o = yDish + s1 * rOuter;
        float x0i = c0 * rDish,  y0i = yDish + s0 * rDish;
        float x1i = c1 * rDish,  y1i = yDish + s1 * rDish;
        float shade = 0.72f + 0.28f * ((s0 + s1) * 0.5f);
        u8 sr = (u8)(210.0f * shade);
        u8 sg = (u8)(218.0f * shade);
        u8 sb = (u8)(224.0f * shade);

        /* Outer chrome bezel ring */
        StoryMod_EmitPolyF3(ot, arg1, RX(x0i, zDish), y0i, RZ(x0i, zDish),
                            RX(x1i, zDish), y1i, RZ(x1i, zDish),
                            RX(x1o, zDish + 0.016f), y1o, RZ(x1o, zDish + 0.016f), sr, sg, sb);
        StoryMod_EmitPolyF3(ot, arg1, RX(x0i, zDish), y0i, RZ(x0i, zDish),
                            RX(x1o, zDish + 0.016f), y1o, RZ(x1o, zDish + 0.016f),
                            RX(x0o, zDish + 0.016f), y0o, RZ(x0o, zDish + 0.016f), sr, sg, sb);

        /* Bright glowing pale-white bulb lens (visible immediately in the dark!) */
        StoryMod_EmitPolyF3(ot, arg1, RX(0.0f, zDish + 0.008f), yDish, RZ(0.0f, zDish + 0.008f),
                            RX(x0i, zDish + 0.004f), y0i, RZ(x0i, zDish + 0.004f),
                            RX(x1i, zDish + 0.004f), y1i, RZ(x1i, zDish + 0.004f), 255, 250, 220);
    }
    #undef RX
    #undef RZ
}

static void StoryMod_DrawAmmoBoxProp(GsOT* ot, s32 arg1, const StoryProp* p) {
    /* Use the real native 1999 SH1 Handgun Bullets world model ("BULLET_N"). */
    extern s_WorldObjectModel g_CommonWorldObjects[6];
    VECTOR3 pos;
    SVECTOR3 rot;
    (void)ot; (void)arg1;
    pos.vx = Q12(p->x);
    pos.vy = Q12(-p->y);
    pos.vz = Q12(-p->z);
    rot.vx = 0;
    rot.vy = (s16)(p->yawDeg / 360.0f * 4096.0f);
    rot.vz = 0;
    WorldGfx_ObjectAdd(&g_CommonWorldObjects[3], &pos, &rot);
}

static int l_sh_set_prop(lua_State* L) {
    const char* id   = luaL_checkstring(L, 1);
    const char* kind = luaL_checkstring(L, 2);
    float x = (float)luaL_checknumber(L, 3);
    float y = (float)luaL_checknumber(L, 4);
    float z = (float)luaL_checknumber(L, 5);
    float yaw = (float)luaL_optnumber(L, 6, 0.0);
    int i, slot = -1;
    for (i = 0; i < STORYMOD_MAX_PROPS; ++i) {
        if (s_ModProps[i].active && strcmp(s_ModProps[i].id, id) == 0) { slot = i; break; }
        if (!s_ModProps[i].active && slot < 0) slot = i;
    }
    if (slot >= 0) {
        StoryProp* p = &s_ModProps[slot];
        p->active = 1;
        snprintf(p->id, sizeof(p->id), "%s", id);
        snprintf(p->kind, sizeof(p->kind), "%s", kind);
        p->x = x; p->y = y; p->z = z; p->yawDeg = yaw;
    }
    return 0;
}

static int l_sh_remove_prop(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    int i;
    for (i = 0; i < STORYMOD_MAX_PROPS; ++i) {
        if (s_ModProps[i].active && strcmp(s_ModProps[i].id, id) == 0) {
            s_ModProps[i].active = 0;
        }
    }
    return 0;
}

static int l_sh_set_flashlight(lua_State* L) {
    int on = lua_toboolean(L, 1);
    if (!g_SavegamePtr) return 0;
    if (on) g_SavegamePtr->itemToggleFlags &= ~ItemToggleFlag_FlashlightOff;
    else    g_SavegamePtr->itemToggleFlags |=  ItemToggleFlag_FlashlightOff;
    return 0;
}

extern short* Pc_SfxOverride_DiscTone(int fileIdx, int prog, int tone, int note, int* outCount, int* outRate);

static int l_sh_play_sfx(lua_State* L) {
    s32 sfxId = (s32)luaL_checkinteger(L, 1);
    SD_Call((u16)sfxId);
    return 0;
}

/* Plays an authentic retail PS1 SFX straight off the user's disc (currently
 * FILE_SND_MEP000_VAB, the opening alley bank — e.g. 1359 = iconic SH1 siren!).
 * Always resamples cleanly to 44100 Hz with linear interpolation + gentle
 * PS1-style low-pass smoothing (eliminating aliasing/static hiss on low-rate
 * samples like the 6.1 kHz siren!) and applies optional fade-in / fade-out.
 * Args: (sfxId [, gain [, totalSec [, fadeInSec [, fadeOutSec]]]]) */
#define STORYMOD_MAX_DISC_SOUNDS 8
typedef struct StoryDiscSound {
    int sfxId;
    int totalMs;
    int fadeInMs;
    int fadeOutMs;
    PcUiSound* snd;
} StoryDiscSound;
static StoryDiscSound s_DiscSounds[STORYMOD_MAX_DISC_SOUNDS];
static int s_DiscSoundCount = 0;

static int l_sh_play_disc_sfx(lua_State* L) {
    int sfxId = (int)luaL_checkinteger(L, 1);
    float gain = (float)luaL_optnumber(L, 2, 0.70);
    float totalSec = (float)luaL_optnumber(L, 3, 0.0);
    float fadeInSec = (float)luaL_optnumber(L, 4, 0.0);
    float fadeOutSec = (float)luaL_optnumber(L, 5, 0.0);
    int totalMs, fadeInMs, fadeOutMs;
    int i;
    PcUiSound* snd = NULL;

    if (totalSec < 0.0f) totalSec = 0.0f;
    if (totalSec > 20.0f) totalSec = 20.0f;
    if (fadeInSec < 0.0f) fadeInSec = 0.0f;
    if (fadeOutSec < 0.0f) fadeOutSec = 0.0f;
    totalMs   = (int)(totalSec * 1000.0f + 0.5f);
    fadeInMs  = (int)(fadeInSec * 1000.0f + 0.5f);
    fadeOutMs = (int)(fadeOutSec * 1000.0f + 0.5f);

    if (sfxId < Sfx_Base || sfxId >= Sfx_Base + 420) {
        lua_pushboolean(L, 0);
        return 1;
    }

    for (i = 0; i < s_DiscSoundCount; ++i) {
        if (s_DiscSounds[i].sfxId == sfxId &&
            s_DiscSounds[i].totalMs == totalMs &&
            s_DiscSounds[i].fadeInMs == fadeInMs &&
            s_DiscSounds[i].fadeOutMs == fadeOutMs) {
            snd = s_DiscSounds[i].snd;
            break;
        }
    }

    if (i == s_DiscSoundCount) {
        const s_VabInfo* info = &g_Vab_InfoTable[sfxId - Sfx_Base];
        int count = 0, rate = 0;
        short* pcm = Pc_SfxOverride_DiscTone(FILE_SND_MEP000_VAB, info->vab_progIdx_2 & 0xFF,
                                             info->audioVabIdx, info->noteIdx_4, &count, &rate);
        if (pcm != NULL && count > 0 && rate > 0) {
            const int outRate = 44100;
            double srcDur = (double)count / (double)rate;
            double targetDur = (totalSec > 0.0f) ? (double)totalSec : srcDur;
            int outCount = (int)(targetDur * (double)outRate + 0.5);
            int fadeInN  = (int)(fadeInSec * (double)outRate);
            int fadeOutN = (int)(fadeOutSec * (double)outRate);
            short* outPcm = (short*)malloc((size_t)outCount * sizeof(short));
            if (outPcm != NULL) {
                /* Linear resample to 44100 Hz (handles looping cleanly if targetDur > srcDur)
                 * followed by a 2-pole gentle low-pass matching PS1 SPU smoothing. */
                double step = (double)rate / (double)outRate;
                double lp1 = 0.0, lp2 = 0.0;
                const double lpAlpha = (rate < 16000) ? 0.16 : 0.45;
                int n;
                for (n = 0; n < outCount; ++n) {
                    double srcPos = (double)n * step;
                    int idx0 = (int)srcPos % count;
                    int idx1 = (idx0 + 1) % count;
                    double frac = srcPos - floor(srcPos);
                    double s = (double)pcm[idx0] * (1.0 - frac) + (double)pcm[idx1] * frac;
                    lp1 += lpAlpha * (s - lp1);
                    lp2 += lpAlpha * (lp1 - lp2);
                    s = lp2;

                    /* Smooth cosine fade-in / fade-out envelope. */
                    if (fadeInN > 0 && n < fadeInN) {
                        double k = (double)n / (double)fadeInN;
                        s *= 0.5 - 0.5 * cos(3.141592653589793 * k);
                    }
                    if (fadeOutN > 0 && n > outCount - fadeOutN) {
                        double k = (double)(outCount - n) / (double)fadeOutN;
                        if (k < 0.0) k = 0.0;
                        s *= 0.5 - 0.5 * cos(3.141592653589793 * k);
                    }
                    if (s > 32767.0) s = 32767.0;
                    else if (s < -32768.0) s = -32768.0;
                    outPcm[n] = (short)s;
                }
                snd = PcUiSound_FromPcm(outPcm, outCount, outRate);
                free(outPcm);
            }
            free(pcm);
            SH_LOG("[STORYMOD] Decoded disc SFX %d (prog=%d tone=%d note=%d): %d @ %d Hz -> %d @ %d Hz (fade %.1f/%.1fs)%s",
                   sfxId, info->vab_progIdx_2 & 0xFF, info->audioVabIdx, info->noteIdx_4,
                   count, rate, outCount, outRate, fadeInSec, fadeOutSec, snd ? "" : " (FAILED)");
        } else {
            SH_WARN("[STORYMOD] Failed to decode disc SFX %d from MEP000.VAB", sfxId);
        }
        if (s_DiscSoundCount < STORYMOD_MAX_DISC_SOUNDS) {
            s_DiscSounds[s_DiscSoundCount].sfxId = sfxId;
            s_DiscSounds[s_DiscSoundCount].totalMs = totalMs;
            s_DiscSounds[s_DiscSoundCount].fadeInMs = fadeInMs;
            s_DiscSounds[s_DiscSoundCount].fadeOutMs = fadeOutMs;
            s_DiscSounds[s_DiscSoundCount].snd = snd;
            s_DiscSoundCount++;
        }
    }

    if (snd) {
        float vol = gain * (float)g_GameWork.config.volumeSe / (float)OPT_SOUND_VOLUME_MAX;
        PcUiSound_PlayGain(snd, vol);
        lua_pushboolean(L, 1);
    } else {
        lua_pushboolean(L, 0);
    }
    return 1;
}

static int l_sh_set_player_anim(lua_State* L) {
    s32 animIdx = (s32)luaL_checkinteger(L, 1); /* -1 = restore engine control */
    s_SubCharacter* p = &g_SysWork.playerWork.player;
    s_PlayerExtra*  e = &g_SysWork.playerWork.extra;
    s_StoryPlayerAnim = animIdx;
    if (animIdx >= 0) {
        s_StoryHoldPlayerAnim = 0;
        e->state = PlayerState_Unk61;
        p->model.anim.flags |= AnimFlag_Unlocked;
        e->model.anim.flags |= AnimFlag_Unlocked;
        p->model.stateStep = 0;
        e->model.stateStep = 0;
        p->model.anim.status = ANIM_STATUS(animIdx, false);
        e->model.anim.status = ANIM_STATUS(animIdx, false);
        p->model.anim.alpha  = Q12(0.0f);
        e->model.anim.alpha  = Q12(0.0f);
        SH_LOG("[STORYMOD] set_player_anim -> %d (status p=%d e=%d state=%d)",
               animIdx, (int)p->model.anim.status, (int)e->model.anim.status, (int)e->state);
    } else {
        e->state = s_StoryFreeze ? PlayerState_Unk52 : PlayerState_None;
    }
    return 0;
}

static int l_sh_hold_player_anim(lua_State* L) {
    int on = lua_toboolean(L, 1) != 0;
    s_StoryHoldPlayerAnim = on;
    if (on) {
        s_StoryPlayerAnim = -1;
        g_SysWork.playerWork.extra.state = PlayerState_Unk61;
    } else {
        g_SysWork.playerWork.extra.state = s_StoryFreeze ? PlayerState_Unk52 : PlayerState_None;
    }
    return 0;
}

static int l_sh_set_bone_trans(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1);
    int bone = (int)luaL_checkinteger(L, 2);
    float x = (float)luaL_checknumber(L, 3);
    float y = (float)luaL_checknumber(L, 4);
    float z = (float)luaL_checknumber(L, 5);
    int idx = (slot < 0) ? 0 : (slot + 1);
    if (idx < 0 || idx >= STORYMOD_BONE_SLOTS || bone < 0 || bone >= STORYMOD_BONE_COUNT) return 0;
    s_BoneTransOvr[idx][bone].active = 1;
    s_BoneTransOvr[idx][bone].x = (s32)(x * 256.0f);
    s_BoneTransOvr[idx][bone].y = (s32)(y * 256.0f);
    s_BoneTransOvr[idx][bone].z = (s32)(z * 256.0f);
    s_BoneSlotActive[idx] = 1;
    return 0;
}

static int l_sh_set_player_y_offset(lua_State* L) {
    float meters = (float)luaL_checknumber(L, 1);
    s_StoryPlayerYOffset = (s32)(meters * 256.0f);
    return 0;
}

static int l_sh_play_sound(lua_State* L) {
    const char* rel = luaL_checkstring(L, 1);
    float gain = (float)luaL_optnumber(L, 2, 1.0);
    PcUiSound* snd = StoryMod_GetOrLoadSound(rel);
    if (snd) PcUiSound_PlayGain(snd, gain);
    lua_pushboolean(L, snd != NULL);
    return 1;
}

static int l_sh_preload_sound(lua_State* L) {
    const char* rel = luaL_checkstring(L, 1);
    PcUiSound* snd = StoryMod_GetOrLoadSound(rel);
    lua_pushboolean(L, snd != NULL);
    return 1;
}

static int l_sh_get_weapon_mod(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int itemId = StoryMod_ItemIdFromName(name);
    int i;
    if (itemId < 0) { lua_pushnil(L); return 1; }
    for (i = 0; i < s_ModWeaponCount; ++i) {
        if (s_ModWeapons[i].itemId == itemId) {
            lua_newtable(L);
            lua_pushnumber(L, s_ModWeapons[i].powerMult);     lua_setfield(L, -2, "power_mult");
            lua_pushnumber(L, s_ModWeapons[i].knockbackMult); lua_setfield(L, -2, "knockback_mult");
            lua_pushstring(L, s_ModWeapons[i].extends);       lua_setfield(L, -2, "extends");
            lua_pushstring(L, s_ModWeapons[i].soundPath);     lua_setfield(L, -2, "sound");
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

static int l_sh_set_bone_rot(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1); /* -1 = player, 0..N = NPC */
    int bone = (int)luaL_checkinteger(L, 2);
    float rxDeg = (float)luaL_checknumber(L, 3);
    float ryDeg = (float)luaL_checknumber(L, 4);
    float rzDeg = (float)luaL_checknumber(L, 5);
    int additive = lua_isnone(L, 6) ? 1 : (lua_toboolean(L, 6) != 0);
    int idx = (slot < 0) ? 0 : (slot + 1);
    if (idx < 0 || idx >= STORYMOD_BONE_SLOTS || bone < 0 || bone >= STORYMOD_BONE_COUNT) return 0;
    s_BoneOvr[idx][bone].active = 1;
    s_BoneOvr[idx][bone].additive = (u8)additive;
    s_BoneOvr[idx][bone].rx = (s16)(rxDeg * 4096.0f / 360.0f);
    s_BoneOvr[idx][bone].ry = (s16)(ryDeg * 4096.0f / 360.0f);
    s_BoneOvr[idx][bone].rz = (s16)(rzDeg * 4096.0f / 360.0f);
    s_BoneSlotActive[idx] = 1;
    return 0;
}

static int l_sh_set_bone_rot_q12(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1);
    int bone = (int)luaL_checkinteger(L, 2);
    s16 rx = (s16)luaL_checkinteger(L, 3);
    s16 ry = (s16)luaL_checkinteger(L, 4);
    s16 rz = (s16)luaL_checkinteger(L, 5);
    int additive = lua_isnone(L, 6) ? 0 : (lua_toboolean(L, 6) != 0);
    int idx = (slot < 0) ? 0 : (slot + 1);
    if (idx < 0 || idx >= STORYMOD_BONE_SLOTS || bone < 0 || bone >= STORYMOD_BONE_COUNT) return 0;
    s_BoneOvr[idx][bone].active = 1;
    s_BoneOvr[idx][bone].additive = (u8)additive;
    s_BoneOvr[idx][bone].rx = rx;
    s_BoneOvr[idx][bone].ry = ry;
    s_BoneOvr[idx][bone].rz = rz;
    s_BoneSlotActive[idx] = 1;
    return 0;
}

static int l_sh_clear_bone_rots(lua_State* L) {
    if (lua_isnone(L, 1)) {
        StoryMod_ClearAllBoneOvr();
        return 0;
    }
    {
        int slot = (int)luaL_checkinteger(L, 1);
        int idx = (slot < 0) ? 0 : (slot + 1);
        if (idx >= 0 && idx < STORYMOD_BONE_SLOTS) {
            memset(s_BoneOvr[idx], 0, sizeof(s_BoneOvr[idx]));
            s_BoneSlotActive[idx] = 0;
        }
    }
    return 0;
}

static int l_sh_set_weather(lua_State* L) {
    const char* kind = luaL_checkstring(L, 1);
    int code = 1;
    if (strcmp(kind, "none") == 0) code = 0;
    else if (strcmp(kind, "heavy_rain") == 0) code = 2;
    else if (strcmp(kind, "snow") == 0) code = 5;
    else if (strcmp(kind, "snow_rain") == 0) code = 6;
    if (g_MapOverlayHdr.enviromentSet != NULL) {
        g_MapOverlayHdr.enviromentSet((s8)code, 127);
        s_WeatherApplied = code;
    }
    return 0;
}

static int l_sh_spawn_chara(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    StoryObject tmp;
    int slot;
    memset(&tmp, 0, sizeof(tmp));
    tmp.state = -1;
    strncpy(tmp.id, "lua_spawn", sizeof(tmp.id) - 1);
    strncpy(tmp.kind, "spawn", sizeof(tmp.kind) - 1);
    strncpy(tmp.chara, name, sizeof(tmp.chara) - 1);
    tmp.x = (float)luaL_checknumber(L, 2);
    tmp.y = (float)luaL_optnumber(L, 3, 0.0);
    tmp.z = (float)luaL_checknumber(L, 4);
    tmp.ry = (float)luaL_optnumber(L, 5, 0.0);
    tmp.state = (int)luaL_optinteger(L, 6, -1);
    slot = StoryMod_SpawnCharaAt(&tmp);
    lua_pushinteger(L, slot);
    return 1;
}

static int l_sh_objective(lua_State* L) {
    const char* msg = luaL_checkstring(L, 1);
    SH_LOG("[STORYMOD OBJECTIVE] %s", msg);
    return 0;
}

static int l_sh_play_as(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    lua_pushboolean(L, Pc_PlayAs_SetByName(name, 0) != 0);
    return 1;
}

static int l_sh_freeze(lua_State* L) {
    int freeze = lua_isnone(L, 1) ? 1 : (lua_toboolean(L, 1) != 0);
    s_StoryFreeze = freeze;
    if (!freeze && s_StoryFreezeApplied) {
        g_Player_DisableControl = 0;
        s_StoryFreezeApplied = 0;
    }
    return 0;
}

static int l_sh_fade(lua_State* L) {
    const char* mode = luaL_optstring(L, 1, "out");
    int isWhite = lua_toboolean(L, 2) != 0;
    int isSync = lua_isnone(L, 3) ? 1 : (lua_toboolean(L, 3) != 0);
    if (strcmp(mode, "reset") == 0) {
        ScreenFade_Reset();
    } else if (strcmp(mode, "in") == 0) {
        ScreenFade_Start(isSync != 0, true, isWhite != 0);
    } else {
        ScreenFade_Start(isSync != 0, false, isWhite != 0);
    }
    return 0;
}

static int l_sh_fade_done(lua_State* L) {
    int done = ScreenFade_IsFinished() || ScreenFade_IsNone();
    lua_pushboolean(L, done);
    return 1;
}

static int l_sh_set_cam(lua_State* L) {
    float px = (float)luaL_checknumber(L, 1);
    float py = (float)luaL_checknumber(L, 2);
    float pz = (float)luaL_checknumber(L, 3);
    float lx = (float)luaL_checknumber(L, 4);
    float ly = (float)luaL_checknumber(L, 5);
    float lz = (float)luaL_checknumber(L, 6);
    int warp = lua_isnone(L, 7) ? 1 : (lua_toboolean(L, 7) != 0);
    VECTOR3 pos, look;
    pos.vx = Q12(px); pos.vy = Q12(-py); pos.vz = Q12(-pz);
    look.vx = Q12(lx); look.vy = Q12(-ly); look.vz = Q12(-lz);
    vcUserCamTarget(&pos, NULL, warp != 0);
    vcUserWatchTarget(&look, NULL, warp != 0);
    return 0;
}

static int l_sh_release_cam(lua_State* L) {
    int warp = lua_isnone(L, 1) ? 0 : (lua_toboolean(L, 1) != 0);
    vcReturnPreAutoCamWork(warp != 0);
    return 0;
}

static int l_sh_bars(lua_State* L) {
    if (lua_isboolean(L, 1)) {
        if (lua_toboolean(L, 1)) CutsceneBorder_FadeInStart();
        else                     CutsceneBorder_FadeOutStart();
        return 0;
    }
    {
        const char* mode = luaL_optstring(L, 1, "in");
        if (strcmp(mode, "show") == 0 || strcmp(mode, "force") == 0) CutsceneBorder_ForceShow();
        else if (strcmp(mode, "in") == 0) CutsceneBorder_FadeInStart();
        else if (strcmp(mode, "out") == 0) CutsceneBorder_FadeOutStart();
        else CutsceneBorder_Reset();
    }
    return 0;
}

static int l_sh_cutscene_mode(lua_State* L) {
    int on = lua_isnone(L, 1) ? 1 : (lua_toboolean(L, 1) != 0);
    if (on) {
        g_SysWork.sysFlags |= SysFlag_CutsceneActive;
    } else {
        g_SysWork.sysFlags &= ~SysFlag_CutsceneActive;
    }
    return 0;
}

static int l_sh_no_enemies(lua_State* L) {
    int on = lua_isnone(L, 1) ? 1 : (lua_toboolean(L, 1) != 0);
    if (on) {
        g_SysWork.sysFlags |= SysFlag_NoEnemySpawn;
    } else {
        g_SysWork.sysFlags &= ~SysFlag_NoEnemySpawn;
    }
    return 0;
}

static int l_sh_msg_active(lua_State* L) {
    int active = (g_SysWork.sysState == SysState_ReadMessage) ||
                 (g_MapEventSysState == SysState_ReadMessage);
    lua_pushboolean(L, active);
    return 1;
}

static int l_sh_msg_ready(lua_State* L) {
    lua_pushboolean(L, StoryMod_MessageReady());
    return 1;
}

static int l_sh_dt(lua_State* L) {
    double dt = (double)g_DeltaTime / 4096.0;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.25) dt = 0.25;
    lua_pushnumber(L, dt);
    return 1;
}

static int l_sh_set_player_yaw(lua_State* L) {
    float deg = (float)luaL_checknumber(L, 1);
    g_SysWork.playerWork.player.rotation.vy = (s16)(deg / 360.0f * 4096.0f);
    return 0;
}

static int l_sh_get_player_yaw(lua_State* L) {
    float deg = (float)g_SysWork.playerWork.player.rotation.vy * 360.0f / 4096.0f;
    lua_pushnumber(L, deg);
    return 1;
}

static int StoryMod_FindChara(const char* name, int* outCharaId, int* outState);

static int l_sh_get_chara_health(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1);
    if (slot < 0 || slot >= NPC_COUNT_MAX || g_SysWork.npcs[slot].model.charaId == Chara_None) {
        lua_pushnumber(L, -1.0);
        return 1;
    }
    lua_pushnumber(L, (double)g_SysWork.npcs[slot].health / 4096.0);
    return 1;
}

static int l_sh_has_item(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int itemId = StoryMod_ItemIdFromName(name);
    int i;
    if (itemId <= 0 || !g_SavegamePtr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    for (i = 0; i < g_SavegamePtr->inventorySlotCount && i < INV_ITEM_COUNT_MAX; ++i) {
        if (g_SavegamePtr->items[i].id_0 == itemId && g_SavegamePtr->items[i].count_1 > 0) {
            lua_pushboolean(L, 1);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static int l_sh_find_chara(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int charaId = -1;
    int i;
    if (!StoryMod_FindChara(name, &charaId, NULL)) {
        lua_pushinteger(L, -1);
        return 1;
    }
    for (i = 0; i < NPC_COUNT_MAX; ++i) {
        if (g_SysWork.npcs[i].model.charaId == charaId) {
            lua_pushinteger(L, i);
            return 1;
        }
    }
    lua_pushinteger(L, -1);
    return 1;
}

static int l_sh_move_chara(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1);
    float x = (float)luaL_checknumber(L, 2);
    float y = (float)luaL_checknumber(L, 3);
    float z = (float)luaL_checknumber(L, 4);
    if (slot < 0 || slot >= NPC_COUNT_MAX || g_SysWork.npcs[slot].model.charaId == Chara_None) {
        lua_pushboolean(L, 0);
        return 1;
    }
    g_SysWork.npcs[slot].position.vx = Q12(x);
    g_SysWork.npcs[slot].position.vz = Q12(-z);
    if (y == 0.0f) {
        s_CollisionSurface surf;
        Collision_SurfaceGet(&surf, Q12(x), Q12(-z));
        g_SysWork.npcs[slot].position.vy = surf.groundHeight;
    } else {
        g_SysWork.npcs[slot].position.vy = Q12(-y);
    }
    if (!lua_isnone(L, 5)) {
        float deg = (float)luaL_checknumber(L, 5);
        g_SysWork.npcs[slot].rotation.vy = (s16)(deg / 360.0f * 4096.0f);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sh_set_chara_state(lua_State* L) {
    int slot = (int)luaL_checkinteger(L, 1);
    int state = (int)luaL_checkinteger(L, 2);
    if (slot < 0 || slot >= NPC_COUNT_MAX || g_SysWork.npcs[slot].model.charaId == Chara_None) {
        lua_pushboolean(L, 0);
        return 1;
    }
    g_SysWork.npcs[slot].model.controlState = (u8)state;
    if (!lua_isnone(L, 3)) {
        g_SysWork.npcs[slot].model.stateStep = (u8)luaL_checkinteger(L, 3);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sh_ensure_spawn(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    int i;
    for (i = 0; i < s_ObjectCount; ++i) {
        StoryObject* o = &s_Objects[i];
        if (strcmp(o->kind, "spawn") == 0 && strcmp(o->id, id) == 0) {
            if (!o->spawned) {
                int slot = StoryMod_SpawnCharaAt(o);
                if (slot >= 0) o->spawned = 1;
                lua_pushinteger(L, slot);
                return 1;
            }
            {
                int charaId = -1, k;
                if (StoryMod_FindChara(o->chara, &charaId, NULL)) {
                    for (k = 0; k < NPC_COUNT_MAX; ++k) {
                        if (g_SysWork.npcs[k].model.charaId == charaId) {
                            lua_pushinteger(L, k);
                            return 1;
                        }
                    }
                }
            }
            lua_pushinteger(L, -1);
            return 1;
        }
    }
    lua_pushinteger(L, -1);
    return 1;
}

static int l_sh_spawn_all_now(lua_State* L) {
    int i, count = 0;
    for (i = 0; i < s_ObjectCount; ++i) {
        StoryObject* o = &s_Objects[i];
        if (strcmp(o->kind, "spawn") == 0 && !o->spawned) {
            if (StoryMod_SpawnCharaAt(o) >= 0) {
                o->spawned = 1;
                count++;
            }
        }
    }
    lua_pushinteger(L, count);
    return 1;
}

static int l_sh_select_story(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    int i;
    if (strcmp(id, "main") == 0) {
        lua_pushboolean(L, Pc_StoryMod_SelectStory(-1) >= 0);
        return 1;
    }
    for (i = 0; i < s_StoryCount; ++i) {
        if (strcmp(s_Stories[i].id, id) == 0) {
            lua_pushboolean(L, Pc_StoryMod_SelectStory(i) >= 0);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

static void StoryMod_LuaHook0(const char* fn) {
    if (!s_StoryL) return;
    lua_getglobal(s_StoryL, "sh");
    if (!lua_istable(s_StoryL, -1)) { lua_pop(s_StoryL, 1); return; }
    lua_getfield(s_StoryL, -1, fn);
    if (lua_isfunction(s_StoryL, -1)) {
        if (lua_pcall(s_StoryL, 0, 0, 0) != LUA_OK) {
            SH_WARN("[STORYMOD LUA] %s error: %s", fn, lua_tostring(s_StoryL, -1));
            lua_pop(s_StoryL, 1);
        }
    } else {
        lua_pop(s_StoryL, 1);
    }
    lua_pop(s_StoryL, 1);
}

static void StoryMod_LuaHook1(const char* fn, const char* arg) {
    if (!s_StoryL) return;
    lua_getglobal(s_StoryL, "sh");
    if (!lua_istable(s_StoryL, -1)) { lua_pop(s_StoryL, 1); return; }
    lua_getfield(s_StoryL, -1, fn);
    if (lua_isfunction(s_StoryL, -1)) {
        lua_pushstring(s_StoryL, arg);
        if (lua_pcall(s_StoryL, 1, 0, 0) != LUA_OK) {
            SH_WARN("[STORYMOD LUA] %s error: %s", fn, lua_tostring(s_StoryL, -1));
            lua_pop(s_StoryL, 1);
        }
    } else {
        lua_pop(s_StoryL, 1);
    }
    lua_pop(s_StoryL, 1);
}

static void StoryMod_RunLua(const char* modId) {
    char scriptPath[512];
    snprintf(scriptPath, sizeof(scriptPath), "mods/%s/scripts/main.lua", modId);
    FILE* test = fopen(scriptPath, "rb");
    if (!test) return;
    fclose(test);

    if (s_StoryL) { lua_close(s_StoryL); s_StoryL = NULL; }
    s_StoryL = luaL_newstate();
    if (!s_StoryL) return;
    luaL_openlibs(s_StoryL);

    lua_newtable(s_StoryL);
    lua_pushcfunction(s_StoryL, l_sh_log);         lua_setfield(s_StoryL, -2, "log");
    lua_pushcfunction(s_StoryL, l_sh_mod_id);      lua_setfield(s_StoryL, -2, "mod_id");
    lua_pushcfunction(s_StoryL, l_sh_map_name);    lua_setfield(s_StoryL, -2, "map_name");
    lua_pushcfunction(s_StoryL, l_sh_get_spawn);      lua_setfield(s_StoryL, -2, "get_spawn");
    lua_pushcfunction(s_StoryL, l_sh_get_player_pos); lua_setfield(s_StoryL, -2, "get_player_pos");
    lua_pushcfunction(s_StoryL, l_sh_set_player_pos); lua_setfield(s_StoryL, -2, "set_player_pos");
    lua_pushcfunction(s_StoryL, l_sh_get_flag);    lua_setfield(s_StoryL, -2, "get_flag");
    lua_pushcfunction(s_StoryL, l_sh_set_flag);    lua_setfield(s_StoryL, -2, "set_flag");
    lua_pushcfunction(s_StoryL, l_sh_show_message);      lua_setfield(s_StoryL, -2, "show_message");
    lua_pushcfunction(s_StoryL, l_sh_get_health);        lua_setfield(s_StoryL, -2, "get_health");
    lua_pushcfunction(s_StoryL, l_sh_set_health);        lua_setfield(s_StoryL, -2, "set_health");
    lua_pushcfunction(s_StoryL, l_sh_is_action_pressed); lua_setfield(s_StoryL, -2, "is_action_pressed");
    lua_pushcfunction(s_StoryL, l_sh_get_save_flag);  lua_setfield(s_StoryL, -2, "get_save_flag");
    lua_pushcfunction(s_StoryL, l_sh_set_save_flag);  lua_setfield(s_StoryL, -2, "set_save_flag");
    lua_pushcfunction(s_StoryL, l_sh_load_map);       lua_setfield(s_StoryL, -2, "load_map");
    lua_pushcfunction(s_StoryL, l_sh_set_night);      lua_setfield(s_StoryL, -2, "set_night");
    lua_pushcfunction(s_StoryL, l_sh_is_night);       lua_setfield(s_StoryL, -2, "is_night");
    lua_pushcfunction(s_StoryL, l_sh_set_map_effects); lua_setfield(s_StoryL, -2, "set_map_effects");
    lua_pushcfunction(s_StoryL, l_sh_get_objects);    lua_setfield(s_StoryL, -2, "get_objects");
    lua_pushcfunction(s_StoryL, l_sh_get_object);  lua_setfield(s_StoryL, -2, "get_object");
    lua_pushcfunction(s_StoryL, l_sh_show_text);         lua_setfield(s_StoryL, -2, "show_text");
    lua_pushcfunction(s_StoryL, l_sh_ask_text);          lua_setfield(s_StoryL, -2, "ask_text");
    lua_pushcfunction(s_StoryL, l_sh_last_choice);       lua_setfield(s_StoryL, -2, "last_choice");
    lua_pushcfunction(s_StoryL, l_sh_give_item);       lua_setfield(s_StoryL, -2, "give_item");
    lua_pushcfunction(s_StoryL, l_sh_clear_inventory); lua_setfield(s_StoryL, -2, "clear_inventory");
    lua_pushcfunction(s_StoryL, l_sh_set_item);        lua_setfield(s_StoryL, -2, "set_item");
    lua_pushcfunction(s_StoryL, l_sh_set_radio);       lua_setfield(s_StoryL, -2, "set_radio");
    lua_pushcfunction(s_StoryL, l_sh_set_flashlight);  lua_setfield(s_StoryL, -2, "set_flashlight");
    lua_pushcfunction(s_StoryL, l_sh_set_prop);        lua_setfield(s_StoryL, -2, "set_prop");
    lua_pushcfunction(s_StoryL, l_sh_remove_prop);     lua_setfield(s_StoryL, -2, "remove_prop");
    lua_pushcfunction(s_StoryL, l_sh_play_sfx);          lua_setfield(s_StoryL, -2, "play_sfx");
    lua_pushcfunction(s_StoryL, l_sh_play_disc_sfx);     lua_setfield(s_StoryL, -2, "play_disc_sfx");
    lua_pushcfunction(s_StoryL, l_sh_set_player_anim);   lua_setfield(s_StoryL, -2, "set_player_anim");
    lua_pushcfunction(s_StoryL, l_sh_hold_player_anim);  lua_setfield(s_StoryL, -2, "hold_player_anim");
    lua_pushcfunction(s_StoryL, l_sh_set_bone_trans);    lua_setfield(s_StoryL, -2, "set_bone_trans");
    lua_pushcfunction(s_StoryL, l_sh_set_player_y_offset); lua_setfield(s_StoryL, -2, "set_player_y_offset");
    lua_pushcfunction(s_StoryL, l_sh_play_sound);      lua_setfield(s_StoryL, -2, "play_sound");
    lua_pushcfunction(s_StoryL, l_sh_preload_sound);   lua_setfield(s_StoryL, -2, "preload_sound");
    lua_pushcfunction(s_StoryL, l_sh_get_weapon_mod);  lua_setfield(s_StoryL, -2, "get_weapon_mod");
    lua_pushcfunction(s_StoryL, l_sh_set_bone_rot);    lua_setfield(s_StoryL, -2, "set_bone_rot");
    lua_pushcfunction(s_StoryL, l_sh_set_bone_rot_q12); lua_setfield(s_StoryL, -2, "set_bone_rot_q12");
    lua_pushcfunction(s_StoryL, l_sh_clear_bone_rots); lua_setfield(s_StoryL, -2, "clear_bone_rots");
    lua_pushcfunction(s_StoryL, l_sh_set_weather); lua_setfield(s_StoryL, -2, "set_weather");
    lua_pushcfunction(s_StoryL, l_sh_spawn_chara);   lua_setfield(s_StoryL, -2, "spawn_chara");
    lua_pushcfunction(s_StoryL, l_sh_objective);     lua_setfield(s_StoryL, -2, "objective");
    lua_pushcfunction(s_StoryL, l_sh_play_as);       lua_setfield(s_StoryL, -2, "play_as");
    lua_pushcfunction(s_StoryL, l_sh_freeze);        lua_setfield(s_StoryL, -2, "freeze");
    lua_pushcfunction(s_StoryL, l_sh_fade);            lua_setfield(s_StoryL, -2, "fade");
    lua_pushcfunction(s_StoryL, l_sh_fade_done);       lua_setfield(s_StoryL, -2, "fade_done");
    lua_pushcfunction(s_StoryL, l_sh_set_cam);         lua_setfield(s_StoryL, -2, "set_cam");
    lua_pushcfunction(s_StoryL, l_sh_release_cam);     lua_setfield(s_StoryL, -2, "release_cam");
    lua_pushcfunction(s_StoryL, l_sh_bars);            lua_setfield(s_StoryL, -2, "bars");
    lua_pushcfunction(s_StoryL, l_sh_cutscene_mode);   lua_setfield(s_StoryL, -2, "cutscene_mode");
    lua_pushcfunction(s_StoryL, l_sh_no_enemies);      lua_setfield(s_StoryL, -2, "no_enemies");
    lua_pushcfunction(s_StoryL, l_sh_msg_active);      lua_setfield(s_StoryL, -2, "msg_active");
    lua_pushcfunction(s_StoryL, l_sh_msg_ready);       lua_setfield(s_StoryL, -2, "msg_ready");
    lua_pushcfunction(s_StoryL, l_sh_dt);              lua_setfield(s_StoryL, -2, "dt");
    lua_pushcfunction(s_StoryL, l_sh_set_player_yaw);  lua_setfield(s_StoryL, -2, "set_player_yaw");
    lua_pushcfunction(s_StoryL, l_sh_get_player_yaw);  lua_setfield(s_StoryL, -2, "get_player_yaw");
    lua_pushcfunction(s_StoryL, l_sh_find_chara);      lua_setfield(s_StoryL, -2, "find_chara");
    lua_pushcfunction(s_StoryL, l_sh_get_chara_health); lua_setfield(s_StoryL, -2, "get_chara_health");
    lua_pushcfunction(s_StoryL, l_sh_has_item);        lua_setfield(s_StoryL, -2, "has_item");
    lua_pushcfunction(s_StoryL, l_sh_move_chara);      lua_setfield(s_StoryL, -2, "move_chara");
    lua_pushcfunction(s_StoryL, l_sh_set_chara_state); lua_setfield(s_StoryL, -2, "set_chara_state");
    lua_pushcfunction(s_StoryL, l_sh_ensure_spawn);    lua_setfield(s_StoryL, -2, "ensure_spawn");
    lua_pushcfunction(s_StoryL, l_sh_spawn_all_now);   lua_setfield(s_StoryL, -2, "spawn_all_now");
    lua_pushcfunction(s_StoryL, l_sh_select_story);    lua_setfield(s_StoryL, -2, "select_story");
    lua_setglobal(s_StoryL, "sh");

    if (luaL_dofile(s_StoryL, scriptPath) != LUA_OK) {
        SH_WARN("[STORYMOD LUA] Error in %s: %s", scriptPath, lua_tostring(s_StoryL, -1));
        lua_pop(s_StoryL, 1);
    } else {
        SH_LOG("[STORYMOD LUA] Executed %s", scriptPath);
    }
}
#endif

void Pc_StoryMod_SetSpawn(float x, float y, float z) {
    s_HasSpawnOverride = 1;
    s_SpawnX = x;
    s_SpawnY = y;
    s_SpawnZ = z;
    SH_LOG("[STORYMOD] Spawn override set to (%.2f, %.2f, %.2f)", x, y, z);
}

/* Character name table, same names the editor's Model viewer and the console
 * SPAWN command use. state = the AI entry state (model.stateStep). */
typedef struct StoryCharaEntry { const char* name; u8 charaId; u8 state; } StoryCharaEntry;
static const StoryCharaEntry kStoryCharas[] = {
    { "AIRSCREAMER",     Chara_AirScreamer,     12 },
    { "NIGHTFLUTTER",    Chara_NightFlutter,    12 },
    { "GROANER",         Chara_Groaner,          3 },
    { "WORMHEAD",        Chara_Wormhead,         5 },
    { "LARVALSTALKER",   Chara_LarvalStalker,    5 },
    { "STALKER",         Chara_Stalker,          3 },
    { "GREYCHILD",       Chara_GreyChild,        3 },
    { "MUMBLER",         Chara_Mumbler,         17 },
    { "HANGEDSCRATCHER", Chara_HangedScratcher,  7 },
    { "CREEPER",         Chara_Creeper,          5 },
    { "ROMPER",          Chara_Romper,           3 },
    { "CHICKEN",         Chara_Chicken,          5 },
    { "SPLITHEAD",       Chara_SplitHead,        5 },
    { "FLOATSTINGER",    Chara_Floatstinger,    12 },
    { "PUPPETNURSE",     Chara_PuppetNurse,     17 },
    { "PUPPETDOCTOR",    Chara_PuppetDoctor,    17 },
    { "TWINFEELER",      Chara_Twinfeeler,       3 },
    { "BLOODSUCKER",     Chara_Bloodsucker,     17 },
    { "INCUBUS",         Chara_Incubus,         10 },
    { "MONSTERCYBIL",    Chara_MonsterCybil,     3 },
    { "LOCKERDEADBODY",  Chara_LockerDeadBody,   3 },
    { "CYBIL",           Chara_Cybil,            3 },
    { "ENDINGCYBIL",     Chara_EndingCybil,      3 },
    { "CHERYL",          Chara_Cheryl,           1 },
    { "CAT",             Chara_Cat,              3 },
    { "DAHLIA",          Chara_Dahlia,           3 },
    { "ENDINGDAHLIA",    Chara_EndingDahlia,     3 },
    { "LISA",            Chara_Lisa,             3 },
    { "BLOODYLISA",      Chara_BloodyLisa,       3 },
    { "ALESSA",          Chara_Alessa,           3 },
    { "GHOSTCHILDALESSA",Chara_GhostChildAlessa, 3 },
    { "INCUBATOR",       Chara_Incubator,        3 },
    { "BLOODYINCUBATOR", Chara_BloodyIncubator,  3 },
    { "KAUFMANN",        Chara_Kaufmann,         3 },
    { "ENDINGKAUFMANN",  Chara_EndingKaufmann,   3 },
    { "FLAUROS",         Chara_Flauros,          3 },
    { "LITTLEINCUBUS",   Chara_LittleIncubus,    3 },
    { "GHOSTDOCTOR",     Chara_GhostDoctor,      3 },
    { "PARASITE",        Chara_Parasite,         3 },
};

int Pc_StoryMod_CharaCount(void) {
    return (int)(sizeof(kStoryCharas) / sizeof(kStoryCharas[0]));
}

const char* Pc_StoryMod_CharaName(int idx) {
    if (idx < 0 || idx >= Pc_StoryMod_CharaCount()) return "";
    return kStoryCharas[idx].name;
}

int Pc_StoryMod_CharaDefaultState(int idx) {
    if (idx < 0 || idx >= Pc_StoryMod_CharaCount()) return 0;
    return kStoryCharas[idx].state;
}

static int StoryMod_StrCaseEq(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int StoryMod_FindChara(const char* name, int* outCharaId, int* outState) {
    int i;
    if (name == NULL || name[0] == '\0') return 0;
    for (i = 0; i < (int)(sizeof(kStoryCharas) / sizeof(kStoryCharas[0])); i++) {
        if (StoryMod_StrCaseEq(name, kStoryCharas[i].name)) {
            if (outCharaId) *outCharaId = kStoryCharas[i].charaId;
            if (outState) *outState = kStoryCharas[i].state;
            return 1;
        }
    }
    return 0;
}

/* Creates one character at the spawn object's place, mirroring the console SPAWN
 * command's slot fill (no spawn-table / savegame identity: debug-spawn flag set).
 * Returns the NPC slot, or -1 when the model/anim is not loaded yet or no slot is free. */
static int StoryMod_SpawnCharaAt(const StoryObject* o) {
    int charaId = 0;
    int state = 3;
    s32 npcIdx = -1;
    s32 i;
    q19_12 posX, posY, posZ;
    s_CollisionSurface surf;
    s_CharaModel* cm;
    s8 animIdx;

    if (!StoryMod_FindChara(o->chara, &charaId, &state)) {
        SH_LOG("[STORYMOD] spawn '%s': unknown chara '%s'", o->id, o->chara);
        return -1;
    }
    if (o->state >= 0) state = o->state;
    if (state < 0) state = 0;
    if (state > 255) state = 255;
    {
        extern void Pc_CharaPool_Refresh(void);
        Pc_CharaPool_Refresh();
    }
    cm = g_WorldGfxWork.registeredCharaModels[charaId];
    animIdx = g_CharaAnimDataIdxs[charaId];
    if (cm == NULL || !cm->isLoaded) return -1;
    if (animIdx == (s8)NO_VALUE || g_CharaModelAnimsData[animIdx].activeAnmHdr == NULL) return -1;

    for (i = 0; i < NPC_COUNT_MAX; i++) {
        if (g_SysWork.npcs[i].model.charaId == Chara_None) { npcIdx = i; break; }
    }
    if (npcIdx < 0) return -1;

    posX = (q19_12)(o->x * 4096.0f);
    posZ = (q19_12)(-o->z * 4096.0f);
    if (o->y == 0.0f) {
        Collision_SurfaceGet(&surf, posX, posZ);
        posY = surf.groundHeight;
    } else {
        posY = (q19_12)(-o->y * 4096.0f);
    }

    memset(&g_SysWork.npcs[npcIdx], 0, sizeof(s_SubCharacter));
    g_SysWork.npcs[npcIdx].model.charaId      = (s8)charaId;
    g_SysWork.npcs[npcIdx].model.controlState = 0;
    g_SysWork.npcs[npcIdx].model.stateStep    = (u8)state;
    g_SysWork.npcs[npcIdx].field_40           = (s8)npcIdx;
    g_SysWork.npcs[npcIdx].position.vx        = posX;
    g_SysWork.npcs[npcIdx].position.vy        = posY;
    g_SysWork.npcs[npcIdx].position.vz        = posZ;
    g_SysWork.npcs[npcIdx].rotation.vy        = (s16)(o->ry / 360.0f * 4096.0f);
    g_SysWork.npcs[npcIdx].model.anim.flags  |= AnimFlag_Visible;
    SET_FLAG(&g_SysWork.npcFlags, npcIdx);
    SET_FLAG(g_SysWork.field_228C, npcIdx);
    {
        extern u8 g_PcNpcDebugSpawned[NPC_COUNT_MAX];
        g_PcNpcDebugSpawned[npcIdx] = 1;
    }
    if (g_MapOverlayHdr.charaUpdateFuncs[charaId] == NULL) {
        SH_WARN("[STORYMOD] spawn '%s': %s has no AI update func in %s (frozen statue)",
                o->id, o->chara, s_ActiveMapName);
    }
    SH_LOG("[STORYMOD] Spawned '%s' chara=%s id=%d npc[%d] state=%d at (%.1f, %.1f, %.1f)",
           o->id, o->chara, charaId, (int)npcIdx, state, o->x, o->y, o->z);
    return (int)npcIdx;
}

/* Room areas: a mod 'room' box (editor pos + scale, room number in "room") counts
 * as that room. Wraps the map's own position->room function. */
static u8 (*s_OrigRoomIdxGet)(q19_12 posX, q19_12 posZ);

static u8 StoryMod_RoomIdxGet(q19_12 posX, q19_12 posZ) {
    float gx = (float)posX / 4096.0f;
    float ez = -((float)posZ / 4096.0f);
    int i;

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        float hx, hz;
        if (strcmp(o->kind, "room") != 0) continue;
        hx = fabsf(o->sx) > 0.1f ? fabsf(o->sx) : 5.0f;
        hz = fabsf(o->sz) > 0.1f ? fabsf(o->sz) : 5.0f;
        if (gx >= o->x - hx && gx <= o->x + hx && ez >= o->z - hz && ez <= o->z + hz)
            return (u8)o->roomIdx;
    }
    return s_OrigRoomIdxGet ? s_OrigRoomIdxGet(posX, posZ) : 0;
}

/* Called from GameBoot_MapLoad: reloads the mod's objects for this map and installs
 * a patched copy of the map header carrying the mod's doors (event + trigger/arrival
 * mapPoints), camera zones (cameraPaths) and room areas (mapRoomIdxGet wrapper).
 * Pattern: pc_rando.c's header copy. */
void Pc_StoryMod_OnMapLoad(int mapIdx) {
    const char* mapName;
    s_MapOverlayHdr* src;
    int i;
    int doorCount = 0;
    int camCount = 0;
    int roomCount = 0;
    int weatherCount = 0;
    int msgCount = 0;
    int hasLua = 0;
    int patched = 0;

    if (s_ActiveModId[0] == '\0') return;

    mapName = MapRegistry_GetName((e_MapIdx)mapIdx);
    if (mapName == NULL) return;
    snprintf(s_ActiveMapName, sizeof(s_ActiveMapName), "%s", mapName);
    StoryMod_LoadEditorObjects(s_ActiveModId, s_ActiveMapName);
    StoryMod_FreeMeshes();
    StoryMod_ClearProps();
    StoryMod_ClearAllBoneOvr();

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        if (strcmp(o->kind, "door") == 0 && o->targetMap[0] != '\0') doorCount++;
        else if (strcmp(o->kind, "camera") == 0) camCount++;
        else if (strcmp(o->kind, "room") == 0) roomCount++;
        else if (strcmp(o->kind, "weather") == 0) weatherCount++;
        if (o->text[0] != '\0') msgCount++;
    }
#ifdef SH_LUA
    if (s_StoryL != NULL) hasLua = 1;
#endif
    s_WeatherOrig = g_pMapOverlayHeader ? (int)g_pMapOverlayHeader->field_17 : -1;
    s_WeatherApplied = -1;
    if (doorCount == 0 && camCount == 0 && roomCount == 0 && msgCount == 0 && !hasLua && !s_DisableVanillaEvents) return;

    src = g_pMapOverlayHeader;
    if (src == NULL) return;
    s_ModHdr = *src;

    /* Build the mod message table: the map's own messages first (same count the
     * game/randomizer use), then one entry per object text. s_ModHdr.mapMessages
     * is pointed at it so Gfx_MapMsg_Draw can draw our indices. */
    {
        int orig = Pc_MapMsgCount(mapIdx);
        if (orig < 0) orig = 0;
        if (orig > STORYMOD_MAX_MSGS - 64) orig = STORYMOD_MAX_MSGS - 64;
        for (i = 0; i < orig; ++i)
            s_ModMsgs[i] = (src->mapMessages != NULL) ? src->mapMessages[i] : "";
        s_ModMsgCount = orig;
        for (i = 0; i < s_ObjectCount; ++i) {
            StoryObject* o = &s_Objects[i];
            if (o->text[0] != '\0') o->msgIdx = StoryMod_AddMessage(o->text);
        }
        if (msgCount > 0 || hasLua) {
            s_ModHdr.mapMessages = s_ModMsgs;
            patched = 1;
        }
        SH_LOG("[STORYMOD] messages: %d original + %d mod text(s)", orig, s_ModMsgCount - orig);
    }

    if (doorCount > 0 && src->mapPoints != NULL) {
        int nPoints = Pc_MapPointCount(mapIdx);
        int nEvents = 0;
        const s_EventData* srcEv = src->mapEvents;

        if (nPoints > 0 && nPoints < 250) {
            for (i = 0; i < nPoints; i++) s_ModPoints[i] = src->mapPoints[i];
            if (srcEv != NULL) {
                int k = 0;
                while (k < 272 && srcEv[k].triggerType != TriggerType_EndOfArray && nEvents < STORYMOD_MAX_EVENTS - 2 - 16) {
                    if (!s_DisableVanillaEvents ||
                        srcEv[k].sysState == SysState_LoadRoom ||
                        srcEv[k].sysState == SysState_SaveMenu1 ||
                        (strcmp(s_ActiveMapName, "map3_s01") == 0 &&
                         ((srcEv[k].sysState == SysState_EventCallback && srcEv[k].pointOfInterestIdx == 55) ||
                          srcEv[k].sysState == SysState_LoadOverlay))) {
                        s_ModEvents[nEvents++] = srcEv[k];
                    }
                    k++;
                }
            }
            for (i = 0; i < s_ObjectCount; i++) {
                const StoryObject* o = &s_Objects[i];
                int destMap;
                int doorPoi;
                int arrivalIdx;
                s_EventData* ev;

                if (strcmp(o->kind, "door") != 0 || o->targetMap[0] == '\0') continue;
                destMap = MapRegistry_FindByName(o->targetMap);
                if (destMap < 0) {
                    SH_LOG("[STORYMOD] door '%s': unknown target map '%s'", o->id, o->targetMap);
                    continue;
                }
                if (nPoints + 2 > 250 || nEvents + 1 >= STORYMOD_MAX_EVENTS) break;

                doorPoi = nPoints++;
                memset(&s_ModPoints[doorPoi], 0, sizeof(s_MapPoint2d));
                s_ModPoints[doorPoi].positionX = Q12(o->x);
                s_ModPoints[doorPoi].positionZ = Q12(-o->z);
                {
                    int rx = (int)(fabsf(o->sx) * 4.0f + 0.5f);
                    int rz = (int)(fabsf(o->sz) * 4.0f + 0.5f);
                    if (rx < 1) rx = 1;
                    if (rx > 255) rx = 255;
                    if (rz < 1) rz = 1;
                    if (rz > 255) rz = 255;
                    s_ModPoints[doorPoi].triggerParam0 = (u8)rx;
                    s_ModPoints[doorPoi].triggerParam1 = (u8)rz;
                }

                arrivalIdx = nPoints++;
                memset(&s_ModPoints[arrivalIdx], 0, sizeof(s_MapPoint2d));
                if (o->hasTargetPos) {
                    s_ModPoints[arrivalIdx].positionX = Q12(o->targetX);
                    s_ModPoints[arrivalIdx].positionZ = Q12(-o->targetZ);
                } else {
                    s_MapPoint2d fallback;
                    if (Pc_ArrivalPoint(destMap, &fallback))
                        s_ModPoints[arrivalIdx] = fallback;
                }

                ev = &s_ModEvents[nEvents++];
                memset(ev, 0, sizeof(*ev));
                ev->requiredEventFlag = EventFlag_None;
                ev->disabledEventFlag = EventFlag_None;
                ev->triggerType = TriggerType_TouchAabb;
                ev->activationType = TriggerActivationType_None;
                ev->pointOfInterestIdx = (u8)doorPoi;
                ev->sysState = SysState_LoadOverlay;
                ev->eventParam = (u32)arrivalIdx;
                ev->mapIdx = (u32)destMap;
                SH_LOG("[STORYMOD] door '%s': poi %d -> %s (map %d) arrival %d",
                       o->id, doorPoi, o->targetMap, destMap, arrivalIdx);
            }
            memset(&s_ModEvents[nEvents], 0, sizeof(s_EventData));
            s_ModEvents[nEvents].triggerType = TriggerType_EndOfArray;
            s_ModHdr.mapPoints = s_ModPoints;
            if (srcEv != NULL) s_ModHdr.mapEvents = s_ModEvents;
            patched = 1;
        }
    }
    else if (s_DisableVanillaEvents) {
        /* Keep internal room doors (SysState_LoadRoom) and save points
         * (SysState_SaveMenu1) so multi-room areas like Alchemilla Hospital
         * stay fully explorable while Harry's cutscenes/messages stay suppressed. */
        int nEvents = 0;
        const s_EventData* srcEv = src->mapEvents;
        if (srcEv != NULL) {
            int k = 0;
            while (k < 272 && srcEv[k].triggerType != TriggerType_EndOfArray && nEvents < STORYMOD_MAX_EVENTS - 1) {
                if (srcEv[k].sysState == SysState_LoadRoom ||
                    srcEv[k].sysState == SysState_SaveMenu1 ||
                    (strcmp(s_ActiveMapName, "map3_s01") == 0 &&
                     ((srcEv[k].sysState == SysState_EventCallback && srcEv[k].pointOfInterestIdx == 55) ||
                      srcEv[k].sysState == SysState_LoadOverlay))) {
                    s_ModEvents[nEvents++] = srcEv[k];
                }
                k++;
            }
        }
        memset(&s_ModEvents[nEvents], 0, sizeof(s_EventData));
        s_ModEvents[nEvents].triggerType = TriggerType_EndOfArray;
        s_ModHdr.mapEvents = s_ModEvents;
        SH_LOG("[STORYMOD] vanilla story events suppressed for %s (kept %d room/save event(s))",
               s_ActiveMapName, nEvents);
        patched = 1;
    }

    if (camCount > 0) {
        int nCam = 0;
        while (nCam < CAMERA_PATH_COUNT_MAX - 1 && !(s_ModHdr.cameraPaths[nCam].flags & VC_RD_END_DATA_F))
            nCam++;
        for (i = 0; i < s_ObjectCount; i++) {
            const StoryObject* o = &s_Objects[i];
            VC_ROAD_DATA* z;
            float hx, hz, minX, maxX, minZEd, maxZEd;

            if (strcmp(o->kind, "camera") != 0) continue;
            if (nCam >= CAMERA_PATH_COUNT_MAX - 1) break;
            z = &s_ModHdr.cameraPaths[nCam++];
            memset(z, 0, sizeof(*z));
            hx = fabsf(o->sx) > 0.5f ? fabsf(o->sx) : 0.5f;
            hz = fabsf(o->sz) > 0.5f ? fabsf(o->sz) : 0.5f;
            minX = o->x - hx;
            maxX = o->x + hx;
            minZEd = o->z - hz;
            maxZEd = o->z + hz;
            z->lim_sw.min_hx = Q4(minX);
            z->lim_sw.max_hx = Q4(maxX);
            z->lim_sw.min_hz = Q4(-maxZEd);
            z->lim_sw.max_hz = Q4(-minZEd);
            z->lim_rd = z->lim_sw;
            z->flags = VC_RD_LIM_UP_FAR_VIEW_F | VC_RD_MARGE_ROAD_F;
            z->area_size_type = VC_AREA_WIDE;
            z->rd_type = VC_RD_TYPE_ROAD;
            z->mv_y_type = VC_MV_CHASE;
            z->lim_rd_max_hy = Q4(6.0f);
            z->lim_rd_min_hy = Q4(-6.0f);
            z->ofs_watch_hy = Q4(0.5f);
            z->lens_flare = 0;
            z->cam_mv_type = VC_MV_CHASE;
            SH_LOG("[STORYMOD] camera '%s' zone at (%.1f, %.1f) half (%.1f, %.1f)",
                   o->id, o->x, o->z, hx, hz);
        }
        memset(&s_ModHdr.cameraPaths[nCam], 0, sizeof(VC_ROAD_DATA));
        s_ModHdr.cameraPaths[nCam].flags = VC_RD_END_DATA_F;
        patched = 1;
    }

    if (roomCount > 0 && src->mapRoomIdxGet != NULL) {
        s_OrigRoomIdxGet = src->mapRoomIdxGet;
        s_ModHdr.mapRoomIdxGet = StoryMod_RoomIdxGet;
        SH_LOG("[STORYMOD] room areas: %d box(es) wrap the map's room lookup", roomCount);
        patched = 1;
    }

    if (patched) {
        g_pMapOverlayHeader = &s_ModHdr;
        SH_LOG("[STORYMOD] Installed mod map header for %s (%d door(s), %d camera(s), %d room(s))",
               s_ActiveMapName, doorCount, camCount, roomCount);
    }
#ifdef SH_LUA
    StoryMod_LuaHook1("on_map_load", s_ActiveMapName);
#endif
}

static void StoryMod_FireObject(StoryObject* o) {
    if (o->once || strcmp(o->activation, "load") == 0) o->fired = 1;
    if (o->flag[0] != '\0') StoryMod_SetFlagValue(o->flag, 1);
    if (o->item[0] != '\0' && strcmp(o->kind, "pickup") == 0) {
        char upper[96];
        char cmd[128];
        size_t n = strlen(o->item), i;
        if (n > sizeof(upper) - 1) n = sizeof(upper) - 1;
        for (i = 0; i < n; ++i) {
            char c = o->item[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            upper[i] = c;
        }
        upper[n] = '\0';
        snprintf(cmd, sizeof(cmd), "GIVE %s", upper);
        {
            extern void Pc_ConsoleExec(const char* line);
            Pc_ConsoleExec(cmd);
        }
    }
    if (strcmp(o->kind, "event") == 0) {
        if (strncmp(o->id, "door_jammed", 11) == 0 || strncmp(o->id, "door_locked", 11) == 0) {
            Sd_PlaySfx(Sfx_DoorLocked, 0, 0);
        }
    }
    if (o->msgIdx >= 0) StoryMod_ShowMessage(o->msgIdx);
#ifdef SH_LUA
    if (s_StoryL) {
        lua_getglobal(s_StoryL, "sh");
        if (lua_istable(s_StoryL, -1)) {
            lua_getfield(s_StoryL, -1, "on_trigger");
            if (lua_isfunction(s_StoryL, -1)) {
                lua_pushstring(s_StoryL, o->id);
                lua_pushstring(s_StoryL, o->kind);
                if (lua_pcall(s_StoryL, 2, 0, 0) != LUA_OK) {
                    SH_WARN("[STORYMOD LUA] on_trigger error: %s", lua_tostring(s_StoryL, -1));
                    lua_pop(s_StoryL, 1);
                }
            } else {
                lua_pop(s_StoryL, 1);
            }
        }
        lua_pop(s_StoryL, 1);
    }
#endif
}

void Pc_StoryMod_Tick(float playerX, float playerY, float playerZ) {
    extern void Pc_CompatShm_Publish(void);
    Pc_CompatShm_Publish();
    static int s_TickFrame = 0;
    (void)playerY;
    s_TickFrame++;
    for (int i = 0; i < s_ObjectCount; ++i) {
        StoryObject* o = &s_Objects[i];
        int isLoad;
        int isAction;
        float dx, dz, r;
        int near;
        int trigger = 0;

        if (strcmp(o->kind, "spawn") == 0) {
            /* If a room load (SysState_LoadRoom) cleared this NPC slot, allow
             * it to respawn right back in place when the player returns. */
            if (o->spawned) {
                int cid = -1, k, found = 0;
                if (StoryMod_FindChara(o->chara, &cid, NULL)) {
                    for (k = 0; k < NPC_COUNT_MAX; ++k) {
                        if (g_SysWork.npcs[k].model.charaId == cid) { found = 1; break; }
                    }
                }
                if (!found) o->spawned = 0;
            }
            /* Spawn immediately on the first frame within range (no 32-frame delay)
             * so NPCs are already staged behind the cutscene fade-in with zero pop-in. */
            if (!o->spawned) {
                dx = playerX - o->x;
                dz = playerZ - o->z;
                if (dx * dx + dz * dz <= STORYMOD_SPAWN_RANGE * STORYMOD_SPAWN_RANGE) {
                    if (StoryMod_SpawnCharaAt(o) >= 0) o->spawned = 1;
                }
            }
            continue;
        }
        if (strcmp(o->kind, "event") != 0 && strcmp(o->kind, "pickup") != 0) continue;
        if (o->fired) continue;

        isLoad = (strcmp(o->activation, "load") == 0);
        isAction = (strcmp(o->activation, "action") == 0);
        dx = playerX - o->x;
        dz = playerZ - o->z;
        r = (o->sx > 0.25f) ? o->sx : 1.0f;
        near = (dx * dx + dz * dz) <= r * r;

        if (isLoad) {
            /* Ready on the first gameplay tick where the message box can open
             * (a map's own intro event may be running during the first frames). */
            trigger = 1;
        } else if (isAction) {
            if (!near) { o->inRange = 0; continue; }
            if (g_Controller0 == NULL || g_GameWorkPtr == NULL) continue;
            if ((g_Controller0->clickedBtnFlags & g_GameWorkPtr->config.controllerConfig.action) &&
                !Player_IsBusy()) {
                trigger = 1;
            }
        } else {
            /* "enter" (default): fires when the player enters the radius; a
             * non-once object re-arms once the player leaves it again. */
            if (!near) { o->inRange = 0; continue; }
            if (o->inRange) continue;
            trigger = 1;
        }
        if (!trigger) continue;

        /* A flag that is already set marks the object as spent. */
        if (o->flag[0] != '\0' && StoryMod_GetFlagValue(o->flag)) { o->fired = 1; continue; }

        /* A text object must not be consumed while the message box is busy
         * (e.g. the map's own intro cutscene): leave it unfired and retry. */
        if (o->msgIdx >= 0 && !StoryMod_MessageReady()) continue;

        if (!isAction) o->inRange = 1;
        StoryMod_FireObject(o);
    }
}

/* Draws the mod's placed 'model' objects (the model name is looked up in the area's
 * global PLM and in the loaded IPD chunks' local LMs). Hooked from Ipd_ChunkCheckDraw. */
extern s_MapTerrain g_Map;

static const char* StoryMod_PickupModelName(const char* item) {
    static const struct { const char* item; const char* model; } kMap[] = {
        { "KNIFE", "KNIFE_HI" }, { "KITCHENKNIFE", "KNIFE_HI" },
        { "PIPE", "IRONPIPE" }, { "STEELPIPE", "IRONPIPE" },
        { "HAMMER", "HAMMER_H" },
        { "CHAINSAW", "CHAINSAW" },
        { "ROCKDRILL", "DRILL_NE" }, { "DRILL", "DRILL_NE" },
        { "KATANA", "KATANA1_" },
        { "HANDGUN", "GUN_HIDE" },
        { "SHOTGUN", "SHOTGUN_" },
        { "HEALTHDRINK", "DRINK_NE" },
        { "FIRSTAID", "AIDKIT_N" }, { "FIRSTAIDKIT", "AIDKIT_N" },
        { "AMPOULE", "AMPULE_N" },
        { "HANDGUNAMMO", "BULLET_N" }, { "HANDGUNBULLETS", "BULLET_N" },
        { "RIFLEAMMO", "SHELL_NE" }, { "RIFLESHELLS", "SHELL_NE" },
        { "SHOTGUNAMMO", "SHOT_NEA" }, { "SHOTGUNSHELLS", "SHOT_NEA" },
        { "FLASHLIGHT", "FLASH_HI" },
        { "RADIO", "RADIO_HI" }, { "POCKETRADIO", "RADIO_HI" },
        { "GASOLINE", "GAS_HIDE" }, { "GAS", "GAS_HIDE" }, { "GASOLINETANK", "GAS_HIDE" },
        { "MAP", "MAP_HIDE" },
        { "LIGHTER", "LIGHTER_" },
        { "VIDEOTAPE", "TAPE_HID" },
        { "PICTURECARD", "PICT00_H" },
        { "RUBBERBALL", "BALL_HID" },
        { "DISINFECTINGALCOHOL", "ALCOHOL_" },
        { "PLATEOFTURTLE", "PLATE_HI" }, { "PLATEOFHATTER", "PLATE_HI" },
        { "PLATEOFCAT", "PLATE_HI" }, { "PLATEOFQUEEN", "PLATE_HI" },
        { "GOLDMEDALLION", "GOLD_HID" },
        { "SILVERMEDALLION", "SILVER_H" },
        { "RINGOFCONTRACT", "RING1_HI" },
        { "STONEOFTIME", "STONE_HI" },
        { "BLOODPACK", "BLOOD_NE" },
        { "CHANNELINGSTONE", "COSMO_HI" },
    };
    char up[48];
    size_t n = 0, i;
    int k;
    if (item == NULL) return NULL;
    for (i = 0; item[i] != '\0' && n < sizeof(up) - 1; i++) {
        if (item[i] == ' ' || item[i] == '\t') continue;
        up[n++] = (char)toupper((unsigned char)item[i]);
    }
    up[n] = '\0';
    if (n == 0) return NULL;
    for (k = 0; k < (int)(sizeof(kMap) / sizeof(kMap[0])); k++) {
        if (strcmp(up, kMap[k].item) == 0) return kMap[k].model;
    }
    if (n >= 3 && strcmp(up + n - 3, "KEY") == 0) return "KEY_HIDE";
    return NULL;
}

void Pc_StoryMod_DrawWorldObjects(GsOT* ot, s32 arg1) {
    int i;

    if (s_ActiveModId[0] == '\0') return;

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        u_Filename fname;
        s_ModelHeader* mh = NULL;
        s_ModelInfo modelInfo;
        GsCOORDINATE2 modelCoord;
        MATRIX worldMat;
        MATRIX viewMat;
        s32 yaw, c, sn;
        int k, r;
        int isPickup = 0;
        const char* modelName = NULL;

        if (strcmp(o->kind, "model") == 0) {
            if (o->id[0] == '\0') continue;
            modelName = o->id;
        } else if (strcmp(o->kind, "pickup") == 0) {
            if (o->fired) continue;
            modelName = StoryMod_PickupModelName(o->item);
            if (modelName == NULL) continue;
            isPickup = 1;
        } else {
            continue;
        }

        memset(&fname, ' ', sizeof(fname));
        for (k = 0; k < 8 && modelName[k] != '\0'; k++) fname.str[k] = modelName[k];

        if (isPickup && g_WorldGfxWork.itemLmHdr.isLoaded)
            mh = LmHeader_ModelHeaderSearch(&fname, &g_WorldGfxWork.itemLmHdr);
        if (mh == NULL) {
            if (g_Map.globalLm.lmHdr != NULL && g_Map.globalLm.lmHdr->isLoaded)
                mh = LmHeader_ModelHeaderSearch(&fname, g_Map.globalLm.lmHdr);
            if (mh == NULL) {
                for (k = 0; k < g_Map.activeChunkCount && mh == NULL; k++) {
                    s_IpdHeader* ipd = g_Map.activeChunks[k].ipdHdr;
                    if (ipd != NULL && ipd->lmHdr != NULL && ipd->isLoaded)
                        mh = LmHeader_ModelHeaderSearch(&fname, ipd->lmHdr);
                }
            }
        }
        if (mh == NULL) continue;

        memset(&modelCoord, 0, sizeof(modelCoord));
        modelCoord.flg = 1;
        modelCoord.super = NULL;
        yaw = (s32)(o->ry * 4096.0f / 360.0f);
        c = Math_Cos(yaw);
        sn = Math_Sin(yaw);
        modelCoord.workm.m[0][0] = (short)c;
        modelCoord.workm.m[0][1] = 0;
        modelCoord.workm.m[0][2] = (short)-sn;
        modelCoord.workm.m[1][0] = 0;
        modelCoord.workm.m[1][1] = 4096;
        modelCoord.workm.m[1][2] = 0;
        modelCoord.workm.m[2][0] = (short)sn;
        modelCoord.workm.m[2][1] = 0;
        modelCoord.workm.m[2][2] = (short)c;
        if (!isPickup) {
            s32 sx = (s32)(fabsf(o->sx) > 0.001f ? o->sx * 4096.0f : 4096.0f);
            s32 sy = (s32)(fabsf(o->sy) > 0.001f ? o->sy * 4096.0f : 4096.0f);
            s32 sz = (s32)(fabsf(o->sz) > 0.001f ? o->sz * 4096.0f : 4096.0f);
            for (r = 0; r < 3; r++) {
                modelCoord.workm.m[r][0] = (short)(((s32)modelCoord.workm.m[r][0] * sx) >> 12);
                modelCoord.workm.m[r][1] = (short)(((s32)modelCoord.workm.m[r][1] * sy) >> 12);
                modelCoord.workm.m[r][2] = (short)(((s32)modelCoord.workm.m[r][2] * sz) >> 12);
            }
        }
        modelCoord.workm.t[0] = Q8(o->x);
        modelCoord.workm.t[1] = Q8(-o->y);
        modelCoord.workm.t[2] = Q8(-o->z);

        Vw_CoordToWorldAndViewMatrices(&modelCoord, &worldMat, &viewMat);
        modelInfo.coord = &modelCoord;
        modelInfo.field_0 = 0;
        modelInfo.modelHdr = mh;
        func_80057090(&modelInfo, ot, arg1, &viewMat, &worldMat, 0);
    }
}

/* --- Mod meshes (mods/<mod>/meshes/<name>.mesh.json) ------------------------ */

extern s_Texture* Texture_InfoGet(char* texName);

#define STORYMOD_MAX_MESHES 8

typedef struct StoryMeshTri {
    int i0, i1, i2;
    float u0, v0, u1, v1, u2, v2;
    char tex[24]; /* "TIMNAME#row" */
} StoryMeshTri;

typedef struct StoryMesh {
    char name[64];
    int loaded;
    int vertCount;
    int triCount;
    float (*verts)[3];
    StoryMeshTri* tris;
} StoryMesh;

static StoryMesh s_Meshes[STORYMOD_MAX_MESHES];
static int s_MeshCount = 0;

static void StoryMod_FreeMeshes(void) {
    int i;
    for (i = 0; i < s_MeshCount; i++) {
        free(s_Meshes[i].verts);
        free(s_Meshes[i].tris);
    }
    memset(s_Meshes, 0, sizeof(s_Meshes));
    s_MeshCount = 0;
}

static StoryMesh* StoryMod_GetMesh(const char* name) {
    StoryMesh* m;
    char path[512];
    FILE* f;
    char line[1024];
    int inTris = 0;
    int vCap = 0, tCap = 0;
    int i;

    if (name == NULL || name[0] == '\0') return NULL;
    for (i = 0; i < s_MeshCount; i++) {
        if (strcmp(s_Meshes[i].name, name) == 0)
            return s_Meshes[i].loaded ? &s_Meshes[i] : NULL;
    }
    if (s_MeshCount >= STORYMOD_MAX_MESHES) return NULL;

    m = &s_Meshes[s_MeshCount++];
    memset(m, 0, sizeof(*m));
    snprintf(m->name, sizeof(m->name), "%s", name);

    snprintf(path, sizeof(path), "mods/%s/meshes/%s.mesh.json", s_ActiveModId, name);
    f = fopen(path, "rb");
    if (f == NULL) return NULL;

    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "\"tris\"") != NULL) { inTris = 1; continue; }
        if (!inTris) {
            const char* p = strchr(line, '[');
            float x, y, z;
            if (p != NULL && sscanf(p, "[%f, %f, %f]", &x, &y, &z) == 3) {
                if (m->vertCount >= vCap) {
                    vCap = vCap ? vCap * 2 : 64;
                    m->verts = (float (*)[3])realloc(m->verts, (size_t)vCap * sizeof(*m->verts));
                }
                if (m->verts != NULL) {
                    m->verts[m->vertCount][0] = x;
                    m->verts[m->vertCount][1] = y;
                    m->verts[m->vertCount][2] = z;
                    m->vertCount++;
                }
            }
        } else {
            const char* i0p = strstr(line, "\"i0\": ");
            unsigned i0 = 0, i1 = 0, i2 = 0;
            float uv[6] = {0, 0, 0, 0, 0, 0};
            StoryMeshTri* t;
            if (i0p == NULL) continue;
            if (sscanf(i0p, "\"i0\": %u, \"i1\": %u, \"i2\": %u, \"uv\": [%f, %f, %f, %f, %f, %f]",
                       &i0, &i1, &i2, &uv[0], &uv[1], &uv[2], &uv[3], &uv[4], &uv[5]) < 3) continue;
            if (m->triCount >= tCap) {
                tCap = tCap ? tCap * 2 : 64;
                m->tris = (StoryMeshTri*)realloc(m->tris, (size_t)tCap * sizeof(*m->tris));
            }
            if (m->tris == NULL) break;
            t = &m->tris[m->triCount++];
            memset(t, 0, sizeof(*t));
            t->i0 = (int)i0; t->i1 = (int)i1; t->i2 = (int)i2;
            t->u0 = uv[0]; t->v0 = uv[1];
            t->u1 = uv[2]; t->v1 = uv[3];
            t->u2 = uv[4]; t->v2 = uv[5];
            {
                const char* tp = strstr(line, "\"tex\": \"");
                if (tp != NULL) {
                    const char* te;
                    tp += 8;
                    te = strchr(tp, '"');
                    if (te != NULL) {
                        size_t n = (size_t)(te - tp);
                        if (n >= sizeof(t->tex)) n = sizeof(t->tex) - 1;
                        memcpy(t->tex, tp, n);
                        t->tex[n] = '\0';
                    }
                }
            }
        }
    }
    fclose(f);
    m->loaded = 1;
    SH_LOG("[STORYMOD] mesh '%s': %d verts, %d tris", m->name, m->vertCount, m->triCount);
    return m;
}

/* --- Dynamic TIM-to-VRAM cache for cross-area mod mesh textures --- */
extern unsigned char* Pc_LangReadDiscFile(unsigned int sector, unsigned int size);

#define STORYMOD_MAX_DYN_TIMS 12
typedef struct {
    char name[16];
    int  tried;
    int  ok;
    u8   tpage;
    u16  clutX;
    u16  clutY;
    float uvScale;
} StoryDynTim;

static StoryDynTim s_DynTims[STORYMOD_MAX_DYN_TIMS];
static int s_DynTimCount = 0;

static StoryDynTim* StoryMod_LoadDynTim(const char* name) {
    int i;
    int slot;
    StoryDynTim* dt;
    char upper[16];
    int foundIdx = -1;
    unsigned char* raw;
    unsigned int size;
    TIM_IMAGE tim;
    RECT rect;
    int pageX, pageY, clutX, clutY, last;

    for (i = 0; i < s_DynTimCount; i++) {
        if (strcmp(s_DynTims[i].name, name) == 0)
            return s_DynTims[i].ok ? &s_DynTims[i] : NULL;
    }
    if (s_DynTimCount >= STORYMOD_MAX_DYN_TIMS) return NULL;
    slot = s_DynTimCount++;
    dt = &s_DynTims[slot];
    memset(dt, 0, sizeof(*dt));
    strncpy(dt->name, name, sizeof(dt->name) - 1);
    dt->tried = 1;

    /* Uppercase target name for matching g_FileTable entries */
    for (i = 0; i < 15 && name[i]; i++) {
        char c = name[i];
        upper[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    upper[i] = '\0';

    /* Find matching .TIM in g_FileTable by unpacking its 6-bit 8-char name */
    for (i = 0; i < 2048; i++) {
        const s_FileInfo* fi = &g_FileTable[i];
        char decoded[9];
        u32 n0 = fi->name0123;
        u32 n1 = fi->name4567;
        int k;
        if (fi->blockCount == 0) continue;
        for (k = 0; k < 4; k++) {
            u32 c0 = (n0 >> (k * 6)) & 0x3Fu;
            u32 c1 = (n1 >> (k * 6)) & 0x3Fu;
            decoded[k]     = c0 ? (char)(c0 + 0x20) : '\0';
            decoded[k + 4] = c1 ? (char)(c1 + 0x20) : '\0';
        }
        decoded[8] = '\0';
        if (strncmp(decoded, upper, 8) == 0) {
            foundIdx = i;
            break;
        }
    }
    if (foundIdx < 0) {
        SH_LOG("[STORYMOD] dyn TIM '%s' not found in file table", name);
        return NULL;
    }

    size = (unsigned int)g_FileTable[foundIdx].blockCount * 256u;
    raw = Pc_LangReadDiscFile((unsigned int)g_FileTable[foundIdx].startSector, size);
    if (raw == NULL) return NULL;

    OpenTIM((u_long*)raw);
    if (ReadTIM(&tim) == NULL || tim.prect == NULL || tim.paddr == NULL) {
        free(raw);
        return NULL;
    }

    /* Place in high unused scratch pages (x = 640 + (slot % 6)*64, y = 256 for row 0 / 0 for row 1) */
    pageX = 10 + (slot % 6);        /* tpage X in 64-word units (640..960) */
    pageY = (slot / 6) & 1;         /* tpage Y (0 or 1 -> 0 or 256) */
    clutX = (slot / 6) * 256;
    clutY = 496 + (slot % 6) * 2;

    rect = *tim.prect;
    rect.x = (short)(pageX << 6);
    rect.y = (short)(pageY << 8);
    LoadImage(&rect, (u_long*)tim.paddr);

    if (tim.caddr != NULL && tim.crect != NULL) {
        rect = *tim.crect;
        rect.x = (short)clutX;
        rect.y = (short)clutY;
        LoadImage(&rect, (u_long*)tim.caddr);
    }
    DrawSync(0);
    free(raw);

    dt->tpage = (u8)(((tim.mode & 0x3) << 7) | (pageY << 4) | (pageX & 0xF));
    dt->clutX = (u16)clutX;
    dt->clutY = (u16)clutY;
    last = (int)strlen(name) - 1;
    while (last >= 0 && name[last] == ' ') last--;
    dt->uvScale = (last >= 0 && name[last] == 'H') ? 127.0f : 255.0f;
    dt->ok = 1;
    SH_LOG("[STORYMOD] dyn TIM '%s' uploaded -> tpage=0x%02X clut=(%u,%u)",
           name, dt->tpage, dt->clutX, dt->clutY);
    return dt;
}

/* Resolves a mesh texture key ("TIMNAME#row") into GPU tpage/clut words and the UV
 * texel scale (255 for full-page TIMs, 127 for half-page ones, name ending in 'H'). */
static int StoryMod_MeshTexParams(const char* key, u8* outTpage, u16* outClut, float* outUvScale) {
    char name[16];
    const char* hash;
    int row = 0;
    size_t n;
    s_Texture* t;
    StoryDynTim* dt;
    int last;

    if (key == NULL || key[0] == '\0') return 0;
    hash = strchr(key, '#');
    n = (hash != NULL) ? (size_t)(hash - key) : strlen(key);
    if (n >= sizeof(name)) n = sizeof(name) - 1;
    memcpy(name, key, n);
    name[n] = '\0';
    if (hash != NULL) row = atoi(hash + 1);

    t = Texture_InfoGet(name);
    if (t != NULL) {
        *outTpage = (u8)(((t->imageDesc.tPage[0] & 0x3) << 7) |
                         (t->imageDesc.tPage[1] & (1 << 4)) |
                         (t->imageDesc.tPage[1] & 0xF));
        *outClut = (u16)(((t->imageDesc.clutY + row) << 6) |
                         ((t->imageDesc.clutX >> 4) & 0x3F));
        last = (int)strlen(name) - 1;
        while (last >= 0 && name[last] == ' ') last--;
        *outUvScale = (last >= 0 && name[last] == 'H') ? 127.0f : 255.0f;
        return 1;
    }

    dt = StoryMod_LoadDynTim(name);
    if (dt != NULL) {
        *outTpage = dt->tpage;
        *outClut = (u16)(((dt->clutY + row) << 6) | ((dt->clutX >> 4) & 0x3F));
        *outUvScale = dt->uvScale;
        return 1;
    }
    return 0;
}

/* Draws the mod's 'mesh' objects: each triangle is transformed with the world-to-screen
 * matrix anchored at the object and emitted as a POLY_FT3 into the ordering table.
 * Hooked from Ipd_ChunkCheckDraw (same place as the 'model' objects). */
void Pc_StoryMod_DrawModMeshes(GsOT* ot, s32 arg1) {
    int i, k;

    if (s_ActiveModId[0] == '\0') return;

    for (i = 0; i < STORYMOD_MAX_PROPS; ++i) {
        if (s_ModProps[i].active && strcmp(s_ModProps[i].kind, "flashlight") == 0) {
            StoryMod_DrawFlashlightProp(ot, arg1, &s_ModProps[i]);
        } else if (strcmp(s_ModProps[i].kind, "ammo_box") == 0) {
            StoryMod_DrawAmmoBoxProp(ot, arg1, &s_ModProps[i]);
        }
    }

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        StoryMesh* m;
        MATRIX mat;

        if (strcmp(o->kind, "mesh") != 0) continue;
        m = StoryMod_GetMesh(o->id);
        if (m == NULL || m->triCount == 0 || m->vertCount == 0) continue;

        /* Anchor at the mesh's first vertex (+ the object position, so moving the
         * object moves the mesh); vertex offsets are relative (Q8, s16 -> +-127 m). */
        {
            const float* a = m->verts[0];
            Vw_WorldScreenMatrixAtPositionGet(&mat,
                Q12(o->x + a[0]), Q12(-(o->y + a[1])), Q12(-(o->z + a[2])));
        }
        SetRotMatrix(&mat);
        SetTransMatrix(&mat);

        for (k = 0; k < m->triCount; k++) {
            const StoryMeshTri* t = &m->tris[k];
            SVECTOR sv[3];
            DVECTOR sxy[3];
            s32 depth[3];
            s32 flag[3];
            int idx[3];
            int j;
            int behind = 0;
            u8 tpage = 0;
            u16 clut = 0;
            float uvScale = 255.0f;

            if (t->i0 < 0 || t->i1 < 0 || t->i2 < 0 ||
                t->i0 >= m->vertCount || t->i1 >= m->vertCount || t->i2 >= m->vertCount) continue;
            idx[0] = t->i0; idx[1] = t->i1; idx[2] = t->i2;
            for (j = 0; j < 3; j++) {
                const float* v = m->verts[idx[j]];
                /* editor (x, y up, z) -> game offset (x, -y, -z) relative to the anchor */
                float rx = v[0] - m->verts[0][0];
                float ry = m->verts[0][1] - v[1];
                float rz = m->verts[0][2] - v[2];
                if (fabsf(rx) > 127.0f || fabsf(ry) > 127.0f || fabsf(rz) > 127.0f) { behind = 1; break; }
                sv[j].vx = (s16)(rx * 256.0f);
                sv[j].vy = (s16)(ry * 256.0f);
                sv[j].vz = (s16)(rz * 256.0f);
                depth[j] = (s32)RotTransPers(&sv[j], (long*)&sxy[j], (long*)&flag[j], (long*)&flag[j]);
                if (depth[j] <= 32) { behind = 1; break; }
            }
            if (behind) continue;
            if (!StoryMod_MeshTexParams(t->tex, &tpage, &clut, &uvScale)) {
                s32 d = (depth[0] + depth[1] + depth[2]) / 3;
                s32 bucket;
                POLY_F3* poly = (POLY_F3*)GsOUT_PACKET_P;
                if (d <= 32) d = 32;
                bucket = d >> arg1;
                if (bucket >= ORDERING_TABLE_SIZE) bucket = ORDERING_TABLE_SIZE - 1;
                setPolyF3(poly);
                poly->r0 = 150; poly->g0 = 145; poly->b0 = 140;
                poly->x0 = (short)sxy[0].vx; poly->y0 = (short)sxy[0].vy;
                poly->x1 = (short)sxy[1].vx; poly->y1 = (short)sxy[1].vy;
                poly->x2 = (short)sxy[2].vx; poly->y2 = (short)sxy[2].vy;
                addPrim(&ot->org[bucket], poly);
                GsOUT_PACKET_P = (PACKET*)(poly + 1);
                continue;
            }

            {
                s32 d = (depth[0] + depth[1] + depth[2]) / 3;
                s32 bucket;
                POLY_FT3* poly = (POLY_FT3*)GsOUT_PACKET_P;
                if (d <= 32) d = 32;
                bucket = d >> arg1;
                if (bucket >= ORDERING_TABLE_SIZE) bucket = ORDERING_TABLE_SIZE - 1;
                setPolyFT3(poly);
                poly->r0 = poly->g0 = poly->b0 = 128;
                poly->x0 = (short)sxy[0].vx; poly->y0 = (short)sxy[0].vy;
                poly->x1 = (short)sxy[1].vx; poly->y1 = (short)sxy[1].vy;
                poly->x2 = (short)sxy[2].vx; poly->y2 = (short)sxy[2].vy;
                poly->u0 = (u8)(int)(t->u0 * uvScale);
                poly->v0 = (u8)(int)(t->v0 * uvScale);
                poly->u1 = (u8)(int)(t->u1 * uvScale);
                poly->v1 = (u8)(int)(t->v1 * uvScale);
                poly->u2 = (u8)(int)(t->u2 * uvScale);
                poly->v2 = (u8)(int)(t->v2 * uvScale);
                poly->tpage = tpage;
                poly->clut = clut;
                addPrim(&ot->org[bucket], poly);
                GsOUT_PACKET_P = (PACKET*)(poly + 1);
            }
        }
    }
}

/* Hidden pieces: a 'hidden' object's id is "<IPD base name>/<model name>" (e.g.
 * "THR0006/THR7903"), the same key the editor's world instances use. Checked in
 * Ipd_ChunkDraw before drawing a model instance. */
int Pc_StoryMod_IsHidden(const s_IpdHeader* ipd, const s_ModelHeader* mh) {
    char cellName[16];
    int i;
    size_t cellLen;

    if (s_ActiveModId[0] == '\0' || ipd == NULL || mh == NULL) return 0;

    snprintf(cellName, sizeof(cellName), "%s%02X%02X", g_Map.mapTag,
             (unsigned)(u8)ipd->cellX, (unsigned)(u8)ipd->cellZ);
    cellLen = strlen(cellName);

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        char nm[9];
        int k;
        if (strcmp(o->kind, "hidden") != 0) continue;
        if (strncmp(o->id, cellName, cellLen) != 0 || o->id[cellLen] != '/') continue;
        memcpy(nm, mh->name.str, 8);
        nm[8] = '\0';
        for (k = 7; k >= 0 && (nm[k] == ' ' || nm[k] == '\0'); --k) nm[k] = '\0';
        if (strcmp(o->id + cellLen + 1, nm) == 0) return 1;
    }
    return 0;
}

/* Mod collision floors as real ground: Collision_SurfaceGet asks here after the map's
 * own surface is computed. A 'floor' box above the map's ground (or over a spot with
 * no collision data) becomes the surface, so player height, camera and spawn queries
 * all see it. */
void Pc_StoryMod_SurfaceGetAdjust(s_CollisionSurface* surface, q19_12 posX, q19_12 posZ) {
    float gx = (float)posX / 4096.0f;
    float ez = -((float)posZ / 4096.0f);
    int i;

    if (s_ActiveModId[0] == '\0' || surface == NULL) return;

    for (i = 0; i < s_ObjectCount; i++) {
        const StoryObject* o = &s_Objects[i];
        float hx, hz, topY;
        q19_12 floorY;

        if (strcmp(o->kind, "floor") != 0) continue;
        hx = (o->sx > 0.1f ? o->sx : 2.0f) * 0.5f;
        hz = (o->sz > 0.1f ? o->sz : 2.0f) * 0.5f;
        if (gx < o->x - hx || gx > o->x + hx || ez < o->z - hz || ez > o->z + hz) continue;

        topY = o->y + (o->sy > 0.05f ? o->sy : 0.2f);
        topY += o->slopeX * (gx - o->x) + o->slopeZ * (ez - o->z);
        floorY = (q19_12)(-topY * 4096.0f);
        if (surface->groundHeight == Q12(8.0f) || floorY < surface->groundHeight) {
            surface->groundHeight = floorY;
            surface->tiltAngleX = Q12_ANGLE(0.0f);
            surface->tiltAngleZ = Q12_ANGLE(0.0f);
            surface->groundType = GroundType_Default;
        }
    }
}

void Pc_StoryMod_FrameTick(void) {
    if (!s_ActiveModId[0]) return;
    s_SubCharacter* hr = &g_SysWork.playerWork.player;

    /* Story editor_flags: event flags the chosen story starts with (once per run). */
    if (!s_StoryFlagsApplied) {
        s_StoryFlagsApplied = 1;
        if (g_SavegamePtr != NULL) {
            int fi;
            for (fi = 0; fi < s_StoryFlagCount; fi++) {
                if (s_StoryFlags[fi] >= 0 && s_StoryFlags[fi] < 1664)
                    Savegame_EventFlagSet(s_StoryFlags[fi]);
            }
            if (s_StoryFlagCount > 0)
                SH_LOG("[STORYMOD] Applied %d story editor flag(s)", s_StoryFlagCount);
        }
    }
    /* Story editor_start: console commands run once when gameplay starts. */
    if (!s_StoryCmdsApplied) {
        s_StoryCmdsApplied = 1;
        if (s_StoryStartCmds[0]) {
            extern void Pc_ConsoleExec(const char* line);
            char cmds[512];
            char* tok;
            strncpy(cmds, s_StoryStartCmds, sizeof(cmds) - 1);
            cmds[sizeof(cmds) - 1] = '\0';
            tok = strtok(cmds, ";");
            while (tok != NULL) {
                while (*tok == ' ') tok++;
                if (*tok) {
                    char upper[256];
                    size_t n = strlen(tok);
                    size_t ci;
                    if (n >= sizeof(upper)) n = sizeof(upper) - 1;
                    for (ci = 0; ci < n; ci++) upper[ci] = (char)toupper((unsigned char)tok[ci]);
                    upper[n] = '\0';
                    Pc_ConsoleExec(upper);
                }
                tok = strtok(NULL, ";");
            }
        }
    }
    if (s_HasSpawnOverride) {
        hr->position.vx = (q19_12)(s_SpawnX * 4096.0f);
        hr->position.vy = (q19_12)(-s_SpawnY * 4096.0f);
        hr->position.vz = (q19_12)(-s_SpawnZ * 4096.0f);
        s_HasSpawnOverride = 0;
        SH_LOG("[STORYMOD] Applied --spawn override to Harry at (%.2f, %.2f, %.2f)", s_SpawnX, s_SpawnY, s_SpawnZ);
    }
    Pc_StoryMod_Tick((float)hr->position.vx / 4096.0f,
                     -(float)hr->position.vy / 4096.0f,
                     -(float)hr->position.vz / 4096.0f);

    /* Apply custom collision floors/walls from editor_objects.json live in-game */
    float px = (float)hr->position.vx / 4096.0f;
    float py = -(float)hr->position.vy / 4096.0f;
    float pz = -(float)hr->position.vz / 4096.0f;
    for (int i = 0; i < s_ObjectCount; ++i) {
        const StoryObject* o = &s_Objects[i];
        if (strcmp(o->kind, "floor") == 0) {
            float hx = (o->sx > 0.1f ? o->sx : 2.0f) * 0.5f;
            float hz = (o->sz > 0.1f ? o->sz : 2.0f) * 0.5f;
            if (px >= o->x - hx && px <= o->x + hx && pz >= o->z - hz && pz <= o->z + hz) {
                float topY = o->y + (o->sy > 0.05f ? o->sy : 0.2f)
                           + o->slopeX * (px - o->x) + o->slopeZ * (pz - o->z);
                if (py < topY && py > topY - 1.5f) {
                    hr->position.vy = (q19_12)(-topY * 4096.0f);
                }
            }
        } else if (strcmp(o->kind, "wall") == 0) {
            float hx = (o->sx > 0.1f ? o->sx : 2.0f) * 0.5f + 0.3f;
            float hz = (o->sz > 0.1f ? o->sz : 0.2f) * 0.5f + 0.3f;
            if (px > o->x - hx && px < o->x + hx && pz > o->z - hz && pz < o->z + hz) {
                float dLeft  = (px) - (o->x - hx);
                float dRight = (o->x + hx) - px;
                float dBack  = (pz) - (o->z - hz);
                float dFront = (o->z + hz) - pz;
                float m = dLeft;
                int side = 0;
                if (dRight < m) { m = dRight; side = 1; }
                if (dBack  < m) { m = dBack;  side = 2; }
                if (dFront < m) { m = dFront; side = 3; }
                if (side == 0) px = o->x - hx;
                if (side == 1) px = o->x + hx;
                if (side == 2) pz = o->z - hz;
                if (side == 3) pz = o->z + hz;
                hr->position.vx = (q19_12)(px * 4096.0f);
                hr->position.vz = (q19_12)(-pz * 4096.0f);
            }
        } else if (strcmp(o->kind, "spawn") == 0 && o->spawned) {
            /* Solid cylinder push-out around mod NPCs that lack native AI
             * collision (e.g. Lisa in map3_s01), so the player cannot walk through them. */
            float minR = 0.48f;
            float nx = o->x, nz = o->z;
            int cid = -1, k;
            if (StoryMod_FindChara(o->chara, &cid, NULL)) {
                for (k = 0; k < NPC_COUNT_MAX; ++k) {
                    if (g_SysWork.npcs[k].model.charaId == cid) {
                        nx = (float)g_SysWork.npcs[k].position.vx / 4096.0f;
                        nz = -((float)g_SysWork.npcs[k].position.vz / 4096.0f);
                        break;
                    }
                }
            }
            {
                float ddx = px - nx;
                float ddz = pz - nz;
                float d2 = ddx * ddx + ddz * ddz;
                if (d2 > 0.0001f && d2 < minR * minR) {
                    float d = sqrtf(d2);
                    px = nx + ddx / d * minR;
                    pz = nz + ddz / d * minR;
                    hr->position.vx = (q19_12)(px * 4096.0f);
                    hr->position.vz = (q19_12)(-pz * 4096.0f);
                }
            }
        }
    }

    /* Mod mesh solid collision: push player out of placed 'mesh' objects along
     * the shallowest XZ axis so walls/cars/props placed in the editor feel solid. */
    if (hr != NULL) {
        const float playerR = 0.30f;
        for (int i = 0; i < s_ObjectCount; ++i) {
            const StoryObject* o = &s_Objects[i];
            StoryMesh* m;
            float minX, maxX, minY, maxY, minZ, maxZ;
            float pLeft, pRight, pBack, pFront, penX, penZ;
            if (strcmp(o->kind, "mesh") != 0) continue;
            m = StoryMod_GetMesh(o->id);
            if (m == NULL || m->vertCount == 0) continue;
            minX = maxX = o->x + m->verts[0][0];
            minY = maxY = o->y + m->verts[0][1];
            minZ = maxZ = o->z + m->verts[0][2];
            for (int v = 1; v < m->vertCount; ++v) {
                float vx = o->x + m->verts[v][0];
                float vy = o->y + m->verts[v][1];
                float vz = o->z + m->verts[v][2];
                if (vx < minX) minX = vx; if (vx > maxX) maxX = vx;
                if (vy < minY) minY = vy; if (vy > maxY) maxY = vy;
                if (vz < minZ) minZ = vz; if (vz > maxZ) maxZ = vz;
            }
            /* Skip flat decals / floor patches shorter than knee height */
            if ((maxY - minY) < 0.45f) continue;
            minX -= playerR; maxX += playerR;
            minZ -= playerR; maxZ += playerR;
            if (px > minX && px < maxX && pz > minZ && pz < maxZ) {
                pLeft  = px - minX;
                pRight = maxX - px;
                pBack  = pz - minZ;
                pFront = maxZ - pz;
                penX = (pLeft < pRight) ? -pLeft : pRight;
                penZ = (pBack < pFront) ? -pBack : pFront;
                if (fabsf(penX) < fabsf(penZ)) px += penX;
                else pz += penZ;
                hr->position.vx = (q19_12)(px * 4096.0f);
                hr->position.vz = (q19_12)(-pz * 4096.0f);
            }
        }
    }

    /* Weather zones: while the player stands in a 'weather' box, switch the map's
     * weather code; outside every zone restore the map's own. */
    {
        int desired = s_WeatherOrig;
        int anyZone = 0;
        for (int i = 0; i < s_ObjectCount; ++i) {
            const StoryObject* o = &s_Objects[i];
            float hx, hz;
            if (strcmp(o->kind, "weather") != 0) continue;
            anyZone = 1;
            hx = fabsf(o->sx) > 0.1f ? fabsf(o->sx) : 4.0f;
            hz = fabsf(o->sz) > 0.1f ? fabsf(o->sz) : 4.0f;
            if (px >= o->x - hx && px <= o->x + hx && pz >= o->z - hz && pz <= o->z + hz) {
                if (strcmp(o->weatherKind, "none") == 0) desired = 0;
                else if (strcmp(o->weatherKind, "heavy_rain") == 0) desired = 2;
                else if (strcmp(o->weatherKind, "snow") == 0) desired = 5;
                else if (strcmp(o->weatherKind, "snow_rain") == 0) desired = 6;
                else desired = 1;
                break;
            }
        }
        if (anyZone && desired != s_WeatherApplied && desired >= 0) {
            if (g_MapOverlayHdr.enviromentSet != NULL) {
                g_MapOverlayHdr.enviromentSet((s8)desired, 127);
            }
            if (g_pMapOverlayHeader != NULL) {
                g_pMapOverlayHeader->field_17 = (u8)desired;
            }
            s_WeatherApplied = desired;
            SH_LOG("[STORYMOD] weather -> %d (map default %d, cb=%s)",
                   desired, s_WeatherOrig,
                   g_MapOverlayHdr.enviromentSet != NULL ? "ok" : "NULL");
        }
    }

#ifdef SH_LUA
    StoryMod_LuaHook0("on_tick");
#endif
    /* Show Kaufmann's native 1999 revolver ("10RGUN") in his right hand when
     * the handgun is equipped in Kaufmann's story; hide it otherwise. */
    if (s_CustomStoryActive && g_SavegamePtr != NULL &&
        strcmp(s_Stories[s_SelectedStoryIdx].character, "kaufmann") == 0) {
        extern void Pc_PlayAs_SetPartVisible(const char* partName, int visible);
        int hasGun = (g_SavegamePtr->equippedWeapon == InvItemId_Handgun);
        Pc_PlayAs_SetPartVisible("10RGUN", hasGun);
    }

    if (s_StoryFreeze) {
        if (!s_StoryFreezeApplied) {
            if (g_MapOverlayHdr.playerControlFreeze != NULL)
                g_MapOverlayHdr.playerControlFreeze();
            if (g_MapOverlayHdr.playerMoveSpeedClear != NULL)
                g_MapOverlayHdr.playerMoveSpeedClear();
            s_StoryFreezeApplied = 1;
        }
        g_Player_DisableControl = 1;
        if (g_MapOverlayHdr.playerMoveSpeedClear != NULL)
            g_MapOverlayHdr.playerMoveSpeedClear();

        /* Keep forced native SH1 cutscene clip alive (bypasses Switch1 idle reset)
         * or hold both halves on keyframe 32000 (cybil_story cutscene.lua mode). */
        if (s_StoryHoldPlayerAnim) {
            s_PlayerExtra* e = &g_SysWork.playerWork.extra;
            e->state = PlayerState_Unk61;
            hr->model.anim.flags &= ~AnimFlag_Unlocked;
            e->model.anim.flags  &= ~AnimFlag_Unlocked;
            hr->model.anim.keyframeIdx = 32000;
            hr->model.anim.time        = Q12(32000);
            e->model.anim.keyframeIdx  = 32000;
            e->model.anim.time         = Q12(32000);
        } else if (s_StoryPlayerAnim >= 0) {
            s_PlayerExtra* e = &g_SysWork.playerWork.extra;
            e->state = PlayerState_Unk61;
            hr->model.anim.flags |= AnimFlag_Unlocked;
            e->model.anim.flags  |= AnimFlag_Unlocked;
            if (ANIM_STATUS_IDX_GET(hr->model.anim.status) != s_StoryPlayerAnim) {
                hr->model.stateStep = 0;
                e->model.stateStep  = 0;
                hr->model.anim.status = ANIM_STATUS(s_StoryPlayerAnim, false);
                e->model.anim.status  = ANIM_STATUS(s_StoryPlayerAnim, false);
                hr->model.anim.alpha  = Q12(0.0f);
                e->model.anim.alpha   = Q12(0.0f);
            }
        }
    } else if (s_StoryFreezeApplied) {
        g_Player_DisableControl = 0;
        s_StoryPlayerAnim = -1;
        s_StoryHoldPlayerAnim = 0;
        if (g_MapOverlayHdr.playerControlUnfreeze != NULL)
            g_MapOverlayHdr.playerControlUnfreeze(true);
        s_StoryFreezeApplied = 0;
    }
}

int Pc_StoryMod_StoryCount(void) {
    return s_StoryCount;
}

const char* Pc_StoryMod_StoryId(int idx) {
    if (idx < 0 || idx >= s_StoryCount) return "";
    return s_Stories[idx].id;
}

const char* Pc_StoryMod_StoryTitle(int idx) {
    if (idx < 0 || idx >= s_StoryCount) return "";
    return s_Stories[idx].title;
}

const char* Pc_StoryMod_StoryStartMap(int idx) {
    if (idx < 0 || idx >= s_StoryCount) return "";
    return s_Stories[idx].startMap;
}

const char* Pc_StoryMod_StoryCharacter(int idx) {
    if (idx < 0 || idx >= s_StoryCount) return "";
    return s_Stories[idx].character;
}

int Pc_StoryMod_IsCustomStoryActive(void) {
    return s_CustomStoryActive;
}

int Pc_StoryMod_SelectStory(int idx) {
    int mapIdx = 0;
    s_StoryFreeze = 0;
    s_FlagCount = 0;
    g_PcNightOverride = 0;
    if (s_StoryFreezeApplied) {
        g_Player_DisableControl = 0;
        s_StoryFreezeApplied = 0;
    }
    if (idx < 0 || idx >= s_StoryCount) {
        s_SelectedStoryIdx = -1;
        s_CustomStoryActive = 0;
        s_DisableVanillaEvents = 0;
        s_StoryStartCmds[0] = '\0';
        s_StoryFlagCount = 0;
        s_StoryFlagsApplied = 1;
        s_StoryCmdsApplied = 1;
        if (s_OrigMapName[0]) {
            snprintf(g_PcConfig.mapName, sizeof(g_PcConfig.mapName), "%s", s_OrigMapName);
            snprintf(s_ActiveMapName, sizeof(s_ActiveMapName), "%s", s_OrigMapName);
        }
        Pc_PlayAs_SetQuiet(1);
        Pc_PlayAs_SetByName("harry", 0);
        Pc_PlayAs_SetQuiet(0);
        mapIdx = MapRegistry_FindByName(g_PcConfig.mapName);
        SH_LOG("[STORYMOD] Selected Main Story (map=%s)", g_PcConfig.mapName);
        return mapIdx >= 0 ? mapIdx : 0;
    }

    {
        const StoryDef* sd = &s_Stories[idx];
        s_SelectedStoryIdx = idx;
        s_CustomStoryActive = 1;
        s_DisableVanillaEvents = sd->disableVanillaEvents;
        if (sd->startMap[0] && strlen(sd->startMap) < sizeof(g_PcConfig.mapName)) {
            strcpy(g_PcConfig.mapName, sd->startMap);
            strcpy(s_ActiveMapName, sd->startMap);
        }
        snprintf(s_StoryStartCmds, sizeof(s_StoryStartCmds), "%s", sd->editorStart);
        s_StoryFlagCount = sd->flagCount;
        memcpy(s_StoryFlags, sd->flags, sizeof(s_StoryFlags));
        s_StoryFlagsApplied = 0;
        s_StoryCmdsApplied = 0;
        if (sd->character[0]) {
            Pc_PlayAs_SetQuiet(1);
            Pc_PlayAs_SetByName(sd->character, 0);
            Pc_PlayAs_SetQuiet(0);
            SH_LOG("[STORYMOD] story '%s' -> character '%s'", sd->id, sd->character);
        }
        mapIdx = MapRegistry_FindByName(g_PcConfig.mapName);
        SH_LOG("[STORYMOD] Selected story '%s' (%s) map=%s", sd->id, sd->title, g_PcConfig.mapName);
        return mapIdx >= 0 ? mapIdx : 0;
    }
}

void Pc_StoryMod_Init(const char* modId) {
    if (!modId || !modId[0]) return;
    strncpy(s_ActiveModId, modId, sizeof(s_ActiveModId) - 1);
    s_ActiveModId[sizeof(s_ActiveModId) - 1] = '\0';

    char modJsonPath[512];
    snprintf(modJsonPath, sizeof(modJsonPath), "mods/%s/mod.json", s_ActiveModId);
    StoryMod_ParseModJson(modJsonPath);
    StoryMod_ParseItemsJson(s_ActiveModId);
    StoryMod_ParseWeaponsJson(s_ActiveModId);
    StoryMod_LoadEditorObjects(s_ActiveModId, g_PcConfig.mapName);

#ifdef SH_LUA
    StoryMod_RunLua(s_ActiveModId);
#endif
}

void Pc_StoryMod_Shutdown(void) {
#ifdef SH_LUA
    if (s_StoryL) {
        lua_close(s_StoryL);
        s_StoryL = NULL;
    }
#endif
    s_ActiveModId[0] = '\0';
    s_ObjectCount = 0;
    s_FlagCount = 0;
    s_ModItemCount = 0;
    s_ModWeaponCount = 0;
    s_ModSoundCount = 0;
    s_HasSpawnOverride = 0;
    s_WeatherApplied = -1;
    StoryMod_ClearAllBoneOvr();
    {
        extern void Pc_PlayAs_SetPartVisible(const char* partName, int visible);
        Pc_PlayAs_SetPartVisible("10RGUN", 1);
    }
}

const char* Pc_StoryMod_ActiveId(void) {
    return s_ActiveModId[0] ? s_ActiveModId : NULL;
}

void Pc_StoryMod_GetPlayerPos(float* x, float* y, float* z) {
    s_SubCharacter* hr = &g_SysWork.playerWork.player;
    if (x) *x = (float)hr->position.vx / 4096.0f;
    if (y) *y = -(float)hr->position.vy / 4096.0f;
    if (z) *z = -(float)hr->position.vz / 4096.0f;
}

void Pc_StoryMod_SetPlayerPos(float x, float y, float z) {
    s_SubCharacter* hr = &g_SysWork.playerWork.player;
    hr->position.vx = (q19_12)(x * 4096.0f);
    hr->position.vy = (q19_12)(-y * 4096.0f);
    hr->position.vz = (q19_12)(-z * 4096.0f);
}

/* --- Save/Load Sidecar Persistence --------------------------------------- */
static void StoryMod_MakeSavePath(char* out, size_t outSz, int deviceId, int fileIdx, int saveIdx) {
    snprintf(out, outSz, "mods/%s/saves/slot_%d_%d_%d.sav", s_ActiveModId, deviceId, fileIdx, saveIdx);
}

/* Tiny cached sidecar lookup so the 60fps Save/Load screen doesn't fopen every frame. */
#define STORYMOD_SLOT_CACHE_MAX 32
typedef struct StorySlotCacheEntry {
    int  dev, file, save;
    int  valid;
    char storyId[64];
    char label[64]; /* formatted with '_' for Gfx_StringDraw */
    char tag[8];    /* short prefix e.g. "K:" or "C:" */
} StorySlotCacheEntry;
static StorySlotCacheEntry s_SlotCache[STORYMOD_SLOT_CACHE_MAX];
static int s_SlotCacheCount = 0;

static void StoryMod_InvalidateSlotCache(void) {
    s_SlotCacheCount = 0;
}

static const StorySlotCacheEntry* StoryMod_GetSlotCache(int deviceId, int fileIdx, int saveIdx) {
    int i;
    char savePath[512];
    char line[256];
    char storyId[64] = {0};
    FILE* f;
    StorySlotCacheEntry* e;

    if (!s_ActiveModId[0]) return NULL;
    for (i = 0; i < s_SlotCacheCount; ++i) {
        if (s_SlotCache[i].dev == deviceId && s_SlotCache[i].file == fileIdx && s_SlotCache[i].save == saveIdx)
            return s_SlotCache[i].valid ? &s_SlotCache[i] : NULL;
    }

    if (s_SlotCacheCount < STORYMOD_SLOT_CACHE_MAX) {
        e = &s_SlotCache[s_SlotCacheCount++];
    } else {
        e = &s_SlotCache[0];
    }
    memset(e, 0, sizeof(*e));
    e->dev = deviceId;
    e->file = fileIdx;
    e->save = saveIdx;

    StoryMod_MakeSavePath(savePath, sizeof(savePath), deviceId, fileIdx, saveIdx);
    f = fopen(savePath, "rb");
    if (!f) {
        e->valid = 0;
        return NULL;
    }
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (strncmp(line, "story=", 6) == 0) {
            snprintf(storyId, sizeof(storyId), "%s", line + 6);
            break;
        }
    }
    fclose(f);

    if (!storyId[0]) {
        e->valid = 0;
        return NULL;
    }
    e->valid = 1;
    snprintf(e->storyId, sizeof(e->storyId), "%s", storyId);
    {
        const char* title = storyId;
        int m;
        for (m = 0; m < s_StoryCount; ++m) {
            if (strcmp(s_Stories[m].id, storyId) == 0 && s_Stories[m].title[0]) {
                title = s_Stories[m].title;
                break;
            }
        }
        size_t o = 0;
        const char* p = title;
        while (*p && o + 1 < sizeof(e->label)) {
            e->label[o++] = (*p == ' ') ? '_' : *p;
            p++;
        }
        e->label[o] = '\0';
        e->tag[0] = (char)toupper((unsigned char)title[0]);
        e->tag[1] = ':';
        e->tag[2] = '\0';
    }
    return e;
}

const char* Pc_StoryMod_SaveSlotLabel(int deviceId, int fileIdx, int saveIdx) {
    const StorySlotCacheEntry* e = StoryMod_GetSlotCache(deviceId, fileIdx, saveIdx);
    return (e && e->label[0]) ? e->label : NULL;
}

const char* Pc_StoryMod_SaveSlotTag(int deviceId, int fileIdx, int saveIdx) {
    const StorySlotCacheEntry* e = StoryMod_GetSlotCache(deviceId, fileIdx, saveIdx);
    return (e && e->tag[0]) ? e->tag : NULL;
}

int Pc_StoryMod_SaveQuoteMsgIdx(void) {
    static char s_LastQuoteStory[64] = {0};
    static int  s_LastQuoteMsgIdx = -1;
    const StoryDef* sd;
    const char* text;

    if (!s_ActiveModId[0] || !s_CustomStoryActive || s_SelectedStoryIdx < 0 || s_SelectedStoryIdx >= s_StoryCount)
        return -1;
    if (g_pMapOverlayHeader != &s_ModHdr || s_ModHdr.mapMessages == NULL)
        return -1;

    sd = &s_Stories[s_SelectedStoryIdx];
    if (s_LastQuoteMsgIdx >= 0 && s_LastQuoteMsgIdx < s_ModMsgCount &&
        strcmp(s_LastQuoteStory, sd->id) == 0) {
        return s_LastQuoteMsgIdx;
    }

    if (strcmp(sd->id, "kaufmann") == 0) {
        text = "I'd better keep a record of\nwhat happened. If I walk out\nof here, I'll want proof.";
    } else if (strcmp(sd->id, "cybil") == 0) {
        text = "I'll log my notes here.\nSomeone needs to know what\nhappened in this town.";
    } else {
        text = "Better write down what I've\nseen so far.";
    }

    s_LastQuoteMsgIdx = StoryMod_AddMessageEx(text, 0);
    snprintf(s_LastQuoteStory, sizeof(s_LastQuoteStory), "%s", sd->id);
    return s_LastQuoteMsgIdx;
}

void Pc_StoryMod_OnSaveSlot(int deviceId, int fileIdx, int saveIdx) {
    char dirPath[256];
    char savePath[512];
    FILE* f;
    int i;
    const StoryDef* sd;

    if (!s_ActiveModId[0]) return;
    StoryMod_InvalidateSlotCache();
    StoryMod_MakeSavePath(savePath, sizeof(savePath), deviceId, fileIdx, saveIdx);

    if (!s_CustomStoryActive || s_SelectedStoryIdx < 0 || s_SelectedStoryIdx >= s_StoryCount) {
        /* Overwriting with a vanilla Main Story save: drop any stale mod sidecar. */
        remove(savePath);
        SH_LOG("[STORYMOD] Cleared sidecar on Main Story save: %s", savePath);
        return;
    }

    snprintf(dirPath, sizeof(dirPath), "mods/%s/saves", s_ActiveModId);
    STORYMOD_MKDIR(dirPath);

    f = fopen(savePath, "wb");
    if (!f) {
        SH_WARN("[STORYMOD] Could not write save sidecar: %s", savePath);
        return;
    }
    sd = &s_Stories[s_SelectedStoryIdx];
    fprintf(f, "story=%s\n", sd->id);
    fprintf(f, "character=%s\n", sd->character[0] ? sd->character : "harry");
    fprintf(f, "night=%d\n", g_PcNightOverride ? 1 : 0);
    for (i = 0; i < s_FlagCount; ++i) {
        fprintf(f, "flag=%s=%d\n", s_Flags[i].name, s_Flags[i].value ? 1 : 0);
    }
    fclose(f);
    SH_LOG("[STORYMOD] Saved sidecar %s (story=%s, night=%d, flags=%d)",
           savePath, sd->id, g_PcNightOverride ? 1 : 0, s_FlagCount);
}

static void StoryMod_ResetTransientState(void) {
    s_StoryFreeze = 0;
    if (s_StoryFreezeApplied) {
        g_Player_DisableControl = 0;
        s_StoryFreezeApplied = 0;
    }
    s_StoryPlayerAnim = -1;
    s_StoryHoldPlayerAnim = 0;
    s_StoryPlayerYOffset = 0;
    g_SysWork.playerWork.extra.state = PlayerState_None;
    StoryMod_ClearAllBoneOvr();
}

void Pc_StoryMod_OnLoadSlot(int deviceId, int fileIdx, int saveIdx) {
    char savePath[512];
    char line[256];
    char storyId[64] = {0};
    char charName[48] = {0};
    int night = 0;
    FILE* f;
    int i;
    int matched = -1;

    if (!s_ActiveModId[0]) return;
    StoryMod_ResetTransientState();
    StoryMod_MakeSavePath(savePath, sizeof(savePath), deviceId, fileIdx, saveIdx);

    f = fopen(savePath, "rb");
    if (!f) {
        /* Loaded a vanilla Main Story save: restore clean Harry/daylight state. */
        s_SelectedStoryIdx = -1;
        s_CustomStoryActive = 0;
        s_DisableVanillaEvents = 0;
        s_FlagCount = 0;
        g_PcNightOverride = 0;
        s_StoryFlagsApplied = 1;
        s_StoryCmdsApplied = 1;
        Pc_PlayAs_SetQuiet(1);
        Pc_PlayAs_SetByName("harry", 0);
        Pc_PlayAs_SetQuiet(0);
#ifdef SH_LUA
        StoryMod_LuaHook0("on_load");
#endif
        SH_LOG("[STORYMOD] Loaded vanilla save (no sidecar %s) -> Main Story", savePath);
        return;
    }

    s_FlagCount = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (strncmp(line, "story=", 6) == 0) {
            snprintf(storyId, sizeof(storyId), "%s", line + 6);
        } else if (strncmp(line, "character=", 10) == 0) {
            snprintf(charName, sizeof(charName), "%s", line + 10);
        } else if (strncmp(line, "night=", 6) == 0) {
            night = atoi(line + 6) ? 1 : 0;
        } else if (strncmp(line, "flag=", 5) == 0) {
            char* eq = strchr(line + 5, '=');
            if (eq) {
                *eq = '\0';
                StoryMod_SetFlagValue(line + 5, atoi(eq + 1));
            }
        }
    }
    fclose(f);

    for (i = 0; i < s_StoryCount; ++i) {
        if (strcmp(s_Stories[i].id, storyId) == 0) {
            matched = i;
            break;
        }
    }
    if (matched >= 0) {
        const StoryDef* sd = &s_Stories[matched];
        s_SelectedStoryIdx = matched;
        s_CustomStoryActive = 1;
        s_DisableVanillaEvents = sd->disableVanillaEvents;
        if (!charName[0] && sd->character[0])
            snprintf(charName, sizeof(charName), "%s", sd->character);
    } else {
        s_CustomStoryActive = storyId[0] ? 1 : 0;
    }

    s_StoryFlagsApplied = 1;
    s_StoryCmdsApplied = 1;
    g_PcNightOverride = night;
    /* Do NOT call Gfx_MapEffectsAssign here: during Save/Load screen the gameplay
     * map header / vcRoadData is not active yet (NULL deref in Vc_LensFlareTypeGet).
     * GameBoot_MapLoad applies g_PcNightOverride automatically on the loaded map. */
    if (charName[0]) {
        Pc_PlayAs_SetQuiet(1);
        Pc_PlayAs_SetByName(charName, 0);
        Pc_PlayAs_SetQuiet(0);
    }
#ifdef SH_LUA
    StoryMod_LuaHook0("on_load");
#endif
    SH_LOG("[STORYMOD] Loaded sidecar %s (story=%s, char=%s, night=%d, flags=%d)",
           savePath, storyId, charName, night, s_FlagCount);
}
