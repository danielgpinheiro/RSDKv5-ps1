#ifndef OBJ_WATER_H
#define OBJ_WATER_H

#include "Game.h"

typedef enum {
    WATER_WATERLEVEL,
    WATER_POOL,
    WATER_BUBBLER,
    WATER_HEIGHT_TRIGGER,
    WATER_BIG_BUBBLER,
    WATER_BTN_BIG_BUBBLE,
    WATER_SPLASH,
    WATER_BUBBLE,
    WATER_COUNTDOWN,
} WaterTypes;

typedef enum {
    WATER_PRIORITY_LOWEST,
    WATER_PRIORITY_LOW,
    WATER_PRIORITY_HIGH,
    WATER_PRIORITY_HIGHEST,
} WaterPriorities;

#if defined RETRO_PS1_BUILD
typedef struct {
    uint16 *entries;
    int32 entryCount;
} WaterPS1TypeGroup;
#endif

// Object Class
struct ObjectWater {
    RSDK_OBJECT
    int32 waterLevel;
    int32 newWaterLevel;
    int32 targetWaterLevel;
    int32 waterMoveSpeed;
    int32 constBubbleTimer[PLAYER_COUNT];
    int32 randBubbleTimer[PLAYER_COUNT];
    int32 unused1[PLAYER_COUNT]; // unused but set to 0 on bubble timer sets. maybe an old bubble/drowning timer?
    TABLE(int32 bubbleSizes[18], { 2, 4, 2, 2, 2, 2, 4, 2, 4, 2, 2, 4, 2, 4, 2, 2, 4, 2 });
    uint16 aniFrames;
    uint16 bigBubbleFrames;
    uint16 wakeFrames;
    Hitbox hitboxPlayerBubble;
    Hitbox hitboxPoint;
    uint16 sfxSplash;
    uint16 sfxBreathe;
    uint16 sfxWarning;
    uint16 sfxDrownAlert;
    uint16 sfxDrown;
    uint16 sfxSkim;
    uint16 sfxDNAGrab;
    uint16 sfxDNABurst;
    uint16 sfxWaterLevelL;
    uint16 sfxWaterLevelR;
    int32 waterLevelChannelL;
    int32 waterLevelChannelR;
    int32 unused2;
    bool32 playingWaterLevelSfx;
    bool32 moveWaterLevel;
    int32 waterLevelVolume;
    int32 waterPalette;
    bool32 disableWaterSplash; // this is never set except for once and it's used in if ! statements to link the player or not
    int32 wakePosX[PLAYER_COUNT];
    uint8 wakeDir[PLAYER_COUNT];
    Animator wakeAnimator;
    int32 unused3;
    bool32 playingSkimSfx;
#if defined RETRO_PS1_BUILD // docs/perf/57 P32 (WATER_PS1_FOREACH_CARRIER below)
    WaterPS1TypeGroup ps1Carriers;
    void (*ps1ListWaters)(int32 classID);
#endif
};

// Entity Class
struct EntityWater {
    RSDK_ENTITY
    StateMachine(state);
    StateMachine(stateDraw);
    int32 type;
    void *childPtr;
    int32 bubbleX;
    int8 bubbleType1;
    uint8 dudsRemaining;
    uint8 bubbleFlags;
    int8 bubbleType2;
    int32 numDuds;
    int32 countdownID;
    bool32 playerInBubble;
    Vector2 size;
    Vector2 height;
    int32 speed;
    int32 buttonTag;
    uint8 r;
    uint8 g;
    uint8 b;
    uint8 priority;
    bool32 destroyOnTrigger;
    Hitbox hitbox;
    bool32 isBigBubble;
    int32 bigBubbleTimer;
    int32 timer;
    uint8 activePlayers;
    uint8 releasedPlayers;
    Vector2 bubbleOffset;
    Vector2 bubbleVelocity;
    EntityButton *taggedButton;
    Animator animator;
};

// Object Struct
extern ObjectWater *Water;

// Standard Entity Events
void Water_Update(void);
void Water_LateUpdate(void);
void Water_StaticUpdate(void);
void Water_Draw(void);
void Water_Create(void *data);
void Water_StageLoad(void);
#if GAME_INCLUDE_EDITOR
void Water_EditorDraw(void);
void Water_EditorLoad(void);
#endif
void Water_Serialize(void);

// Extra Entity Functions

// Palette stuff
void Water_DrawHook_ApplyWaterPalette(void);
void Water_DrawHook_RemoveWaterPalette(void);

// Utils
void Water_SetupTagLink(void);
void Water_SpawnBubble(EntityPlayer *player, int32 id);
void Water_SpawnCountDownBubble(EntityPlayer *player, int32 id, uint8 bubbleID);
EntityWater *Water_GetPlayerBubble(EntityPlayer *entityPtr);
void Water_HandleBubbleMovement(void);
void Water_PopBigBubble(EntityWater *self, bool32 jumpedOut);

void Water_State_Water(void);
void Water_State_Pool(void);
void Water_State_Splash(void);
void Water_State_Bubble(void);
void Water_State_BubbleBreathed(void);
void Water_State_BigBubble(void);
void Water_State_BtnBigBubble(void);
void Water_State_Bubbler(void);
void Water_State_Countdown(void);
void Water_State_CountdownFollow(void);
void Water_State_HeightTrigger(void);

// Draw States
void Water_Draw_Water(void);
void Water_Draw_Pool(void);
void Water_Draw_Splash(void);
void Water_Draw_Countdown(void);
void Water_Draw_Bubbler(void);
void Water_Draw_Bubble(void);

#if defined RETRO_PS1_BUILD
// docs/perf/57-mania-cost-per-act.md P21: foreach_active(Water, e) as one loop over the same type-group slots in the same
// order (the group foreach_active walks, rebuilt once a frame after the update pass; an entry whose class is no longer
// Water skipped as there), without an engine call per entry. HCZ's bubbles each walk every active Water (themselves
// included) to find the pools: GetActiveEntities was 25.7 hblanks a frame at HCZ1 x 11008. A body must not `break`
// (only the inner loop would stop) nor use foreach_return (it pops foreach_active's stack); a plain `return` is fine.
extern WaterPS1TypeGroup Water_PS1TypeGroups[] __asm__("_ZN4RSDK10typeGroupsE");
extern EntityWater *Water_PS1Entities[] __asm__("_ZN4RSDK15objectEntityPtrE");
#define WATER_PS1_FOREACH_ACTIVE(entity)                                                                                                             \
    for (const uint16 *entity##PS1S = Water_PS1TypeGroups[Water->classID].entries,                                                                \
                      *entity##PS1End = entity##PS1S + Water_PS1TypeGroups[Water->classID].entryCount;                                           \
         entity##PS1S < entity##PS1End; ++entity##PS1S)                                                                                            \
        for (EntityWater *entity = Water_PS1Entities[*entity##PS1S]; entity && entity->classID == Water->classID; entity = NULL)

// P32: the same walk over the pools alone. Water_StaticUpdate (every frame, before any update) lists the group's WATER_POOL
// entries in its order; the group stays as it is until the update pass has ended (PS1TypeGroupsBuild) and only the scene makes
// pools, so a body that takes nothing but pools sees the same ones. For Update code only; keep the body's type test (a list
// that did not fit is the whole group). HCZ1 x 14108: ~115 bubbles and 3 gondolas each walked ~120 entries for a pool or two
extern WaterPS1TypeGroup Water_PS1Pools;
// The big bubbles that carry a player, listed by the same walk: for StaticUpdate code (Fan, Current), which leaves their state
// and players alone. Each of the StaticUpdates that uses the lists calls Water->ps1ListWaters with its own class ID first: they
// run in class order, so an ID not past the last one is a new frame's first (Water's own runs whenever the others do)
// (both reached through Water, not by name: Fan is in overlays without Water.c too, where a name would become a resident stub)
#define WATER_PS1_FOREACH_CARRIER(entity)                                                                                                            \
    for (const uint16 *entity##PS1S = Water->ps1Carriers.entries, *entity##PS1End = entity##PS1S + Water->ps1Carriers.entryCount;                     \
         entity##PS1S < entity##PS1End; ++entity##PS1S)                                                                                            \
        for (EntityWater *entity = Water_PS1Entities[*entity##PS1S]; entity && entity->classID == Water->classID; entity = NULL)
#define WATER_PS1_FOREACH_POOL(entity)                                                                                                               \
    for (const uint16 *entity##PS1S = Water_PS1Pools.entries, *entity##PS1End = entity##PS1S + Water_PS1Pools.entryCount;                           \
         entity##PS1S < entity##PS1End; ++entity##PS1S)                                                                                            \
        for (EntityWater *entity = Water_PS1Entities[*entity##PS1S]; entity && entity->classID == Water->classID; entity = NULL)
#endif

#endif //! OBJ_WATER_H
