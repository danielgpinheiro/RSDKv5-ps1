// ---------------------------------------------------------------------
// RSDK Project: Sonic Mania
// Object Description: Smog Object
// Object Author: Christian Whitehead/Simon Thomley/Hunter Bridges
// Decompiled by: Rubberduckycooly & RMGRich
// ---------------------------------------------------------------------

#include "Game.h"

ObjectSmog *Smog;

#if defined RETRO_PS1_BUILD
#include "../../../ps1/ps1_direct_sprite.h"
#ifndef PS1_SMOG_FAST
#define PS1_SMOG_FAST 1 // docs/perf/57 P26: the kept fade and the particle layer (0: every frame's fade and an entity a particle)
#endif
#endif

#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
// ---- P26 (docs/perf/57-mania-cost-per-act.md): the smog's fade, kept between frames ----
// Smog_Update fades all 256 entries of bank 0 between banks 1 and 2 every frame, but the amount moves one step in four
// frames and of the inputs only the oil's few entries move. The result is kept; an entry is computed again only when one
// of its inputs changed, and the next step's 256 entries are prepared 64 a frame, so no frame pays for a whole fade.
// The colours are SetPaletteFade's (RSDKv5/RSDK/Graphics/Palette.cpp): blendA * a + blendB * b per channel's 8-bit value,
// >> 8, with blendA + blendB = 255: a sum <= 255 * 252 fits 16 bits, so red and blue share one word.
typedef struct { // RSDK::PS1PalRun (Palette.hpp)
    const uint16 *raw;
    int32 diffs;
    uint8 zero, changed;
} Smog_PS1PalRun;
extern uint16 Smog_PS1Palette[8][256] __asm__("_ZN4RSDK11fullPaletteE");
extern Smog_PS1PalRun Smog_PS1PalRunBegin(void) __asm__("_ZN4RSDK14PS1PalRunBeginEv");
extern void Smog_PS1PalRunEnd(const Smog_PS1PalRun *run) __asm__("_ZN4RSDK12PS1PalRunEndERKNS_9PS1PalRunE");

static uint32 Smog_PS1In[2][128];  // banks 1 and 2 as the results below were made from (two entries a word)
static uint32 Smog_PS1Out[2][128]; // the amount in use, and the next one being prepared
static int32 Smog_PS1Blend, Smog_PS1Cur, Smog_PS1Next, Smog_PS1Done; // (amount -1: nothing kept; Done: words prepared)

static inline uint32 Smog_PS1Mix(uint32 a, uint32 b, uint32 ka, uint32 kb)
{
    const uint32 rb = ((a & 0xF800) << 8 | (a & 31) << 3) * ka + ((b & 0xF800) << 8 | (b & 31) << 3) * kb;
    const uint32 g  = ((a >> 3) & 0xFC) * ka + ((b >> 3) & 0xFC) * kb;
    return ((rb >> 16) & 0xF800) | ((g >> 5) & 0x7E0) | ((rb >> 11) & 31);
}

// words [from, to) of a result, from the kept inputs
static __attribute__((optimize("O2"))) void Smog_PS1Mix2(uint32 *out, int32 from, int32 to, uint32 kb)
{
    const uint32 ka = 0xFF - kb;
    for (int32 w = from; w < to; ++w) {
        const uint32 a = Smog_PS1In[0][w], b = Smog_PS1In[1][w];
        out[w] = Smog_PS1Mix(a & 0xFFFF, b & 0xFFFF, ka, kb) | Smog_PS1Mix(a >> 16, b >> 16, ka, kb) << 16;
    }
}

// bank 0's first `words` pairs = src, each changed entry noted as PS1PaletteWrite does (Palette.hpp PS1PalRunNote)
static __attribute__((optimize("O2"))) void Smog_PS1ToBank0(const uint32 *src, int32 words)
{
    uint32 *dst        = (uint32 *)Smog_PS1Palette[0];
    Smog_PS1PalRun run = Smog_PS1PalRunBegin();
    const uint16 *raw  = run.raw;
    int32 diffs        = run.diffs;
    for (int32 w = 0; w < words; ++w) {
        const uint32 v = src[w], old = dst[w];
        if (v == old)
            continue;
        for (int32 k = 0; k < 2; ++k) {
            const uint16 n = (uint16)(v >> 16 * k), o = (uint16)(old >> 16 * k), r = raw[2 * w + k];
            if ((w || k) && n != o) { // (entry 0 is not counted)
                diffs += (n != r) - (o != r);
                run.zero |= !diffs;
                run.changed = true;
            }
        }
        dst[w] = v;
    }
    run.diffs = diffs;
    Smog_PS1PalRunEnd(&run);
}

// RSDK.SetLimitedFade(0, 1, 2, blend, 0, 255)
static __attribute__((optimize("O2"))) void Smog_PS1Fade(int32 blend)
{
    if ((uintptr_t)Smog_PS1Palette & 3) {
        RSDK.SetLimitedFade(0, 1, 2, blend, 0, 255);
        return;
    }
    blend = CLAMP(blend, 0x00, 0xFF);
    const uint32 *a = (const uint32 *)Smog_PS1Palette[1], *b = (const uint32 *)Smog_PS1Palette[2];
    const bool32 kept = Smog_PS1Blend >= 0, step = kept && blend != Smog_PS1Blend && blend == Smog_PS1Next && Smog_PS1Done == 128;
    if (step) {
        Smog_PS1Cur ^= 1;
        Smog_PS1Blend = blend;
        Smog_PS1Next  = -1;
        Smog_PS1Done  = 0;
    }
    uint32 *out = Smog_PS1Out[Smog_PS1Cur], *next = Smog_PS1Out[Smog_PS1Cur ^ 1];
    if (blend != Smog_PS1Blend) {
        memcpy(Smog_PS1In[0], a, sizeof(Smog_PS1In[0]));
        memcpy(Smog_PS1In[1], b, sizeof(Smog_PS1In[1]));
        Smog_PS1Mix2(out, 0, 128, blend);
        Smog_PS1Blend = blend;
        Smog_PS1Next  = -1;
        Smog_PS1Done  = 0;
    }
    else {
        uint32 *ka = Smog_PS1In[0], *kb = Smog_PS1In[1];
        for (int32 w = 0; w < 128; ++w) {
            const uint32 va = a[w], vb = b[w];
            if (va != ka[w] || vb != kb[w]) {
                ka[w] = va, kb[w] = vb;
                Smog_PS1Mix2(out, w, w + 1, blend);
                if (w < Smog_PS1Done)
                    Smog_PS1Mix2(next, w, w + 1, Smog_PS1Next);
            }
        }
    }
    // the next step's part, on the frame of a jump too (four parts a step: one left out and it would never be ready)
    if (Smog_PS1Next != blend + 1)
        Smog_PS1Next = blend + 1, Smog_PS1Done = 0;
    if (blend < 0xFF && Smog_PS1Done < 128) {
        Smog_PS1Mix2(next, Smog_PS1Done, Smog_PS1Done + 32, Smog_PS1Next);
        Smog_PS1Done += 32;
    }
    Smog_PS1ToBank0(out, 128);
}
#define SMOG_FADE(blend) Smog_PS1Fade(blend)

// ---- P26: the background's rising particles as pieces drawn by one entity ----
// OOZ2's two ParallaxSprite emitters make a particle each every 4 frames, 64 alive: each was a temp entity with its own
// update, its passes through the engine's lists and a DrawSprite. Now each is a piece in its own slots, moved and drawn
// by one temp entity of this class (the layer, in the emitters' draw group), as PSZ2's chipper debris (P24): the same
// RSDK.Rand calls at its creation, the same slot search, so the same drawing order among them. What every particle has
// in common is one table by age: the frame, the alpha (256 less 2 an update) and so the passes PS1InkOf gives INK_ALPHA.
#define SMOG_PS1_PIECES (112) // PS1_TEMP_BLOCKS (RSDKv5/RSDK/Scene/PS1/PS1Entities.hpp)
#define SMOG_PS1_LIFE   (128) // updates until the alpha is 0
typedef struct {
    Vector2 scrollPos, scrollSpeed;
    int32 accelX;
    uint8 age, used, emitter;
} Smog_PS1Piece;
static Smog_PS1Piece Smog_PS1Pieces[SMOG_PS1_PIECES];
static EntityParallaxSprite *Smog_PS1Emitters[2];
static uint8 Smog_PS1Frames[SMOG_PS1_LIFE];
static Animator Smog_PS1Animator;
static int32 Smog_PS1Cursor, Smog_PS1EmitterCount;
static EntitySmog *Smog_PS1Layer;
static void Smog_PS1State_Layer(void);

static __attribute__((noinline)) void Smog_PS1State_Emitter(void) // ParallaxSprite_State_Emitter
{
    RSDK_THIS(ParallaxSprite);
    if (Zone->timer & 3)
        return;
    if (!Smog_PS1Layer) {
        Smog_PS1Layer  = CREATE_ENTITY(Smog, INT_TO_VOID(true), 0, 0);
        Smog_PS1Cursor = RSDK.GetEntitySlot(Smog_PS1Layer) - TEMPENTITY_START;
        if ((uint32)Smog_PS1Cursor >= SMOG_PS1_PIECES)
            Smog_PS1Cursor = 0;
    }
    int32 slot = Smog_PS1Cursor; // CreateEntity's search: from the cursor to a free slot (64 of 112 are the most in use)
    while (Smog_PS1Pieces[slot].used) {
        if (++slot == SMOG_PS1_PIECES)
            slot = 0;
    }
    Smog_PS1Cursor   = slot;
    Smog_PS1Piece *d = &Smog_PS1Pieces[slot];
    memset(d, 0, sizeof(*d));
    d->used          = true;
    d->emitter       = self == Smog_PS1Emitters[1];
    d->scrollSpeed.y = RSDK.Rand(0x8000, 0x20000);
    d->accelX        = RSDK.Rand(-0x100, 0x100);
}

static __attribute__((optimize("O2"))) void Smog_PS1State_Layer(void) // ParallaxSprite_State_Particle, every piece
{
    Smog_PS1Piece *d = Smog_PS1Pieces, *end = d + SMOG_PS1_PIECES;
    for (; d < end; ++d) {
        if (!d->used)
            continue;
        d->scrollSpeed.x += d->accelX;
        d->scrollPos.x += d->scrollSpeed.x;
        d->scrollPos.y += d->scrollSpeed.y;
        if (++d->age == SMOG_PS1_LIFE)
            d->used = false;
    }
}

// ParallaxSprite_Draw and, for a full-resolution frame within one page with palette bank 0 as uploaded, the words
// PS1DrawFrame sends for INK_ALPHA: a 6-word rectangle a pass, many in one reservation
#define SMOG_PS1_SPAN (32) // rectangles a reservation
static __attribute__((optimize("O2"))) void Smog_PS1DrawLayer(void)
{
    RSDK_THIS(Smog);
    const RSDKScreenInfo *screen = &ScreenInfo[SceneInfo->currentScreenID];
    const bool32 direct          = PS1DirectScreenOK(screen) && !g_ps1PalDiffs;
    const int32 sizeX = screen->size.x, sizeY = screen->size.y;
    Vector2 scroll[2], mask[2], base[2];
    for (int32 e = 0; e < Smog_PS1EmitterCount; ++e) {
        const EntityParallaxSprite *em = Smog_PS1Emitters[e];
        scroll[e].x = em->parallaxFactor.x * screen->position.x, scroll[e].y = em->parallaxFactor.y * screen->position.y;
        mask[e].x = 0x7FFF0000 & (em->loopPoint.x - 1), mask[e].y = 0x7FFF0000 & (em->loopPoint.y - 1);
        base[e] = em->position;
    }
    uint32 *wr = NULL, *w = NULL, *last = NULL, *end = NULL, spanSlot = 0;
    for (int32 i = 0; i < SMOG_PS1_PIECES; ++i) {
        const Smog_PS1Piece *d = &Smog_PS1Pieces[i];
        if (!d->used)
            continue;
        const int32 e = d->emitter, alpha = 0x100 - 2 * d->age;
        const EntityParallaxSprite *em = Smog_PS1Emitters[e];
        Vector2 pos;
        pos.x = base[e].x - ((d->scrollPos.x + scroll[e].x) & mask[e].x);
        pos.y = base[e].y - ((d->scrollPos.y + scroll[e].y) & mask[e].y);
        if (pos.x < (-em->loopPoint.x >> 2))
            pos.x += em->loopPoint.x;
        if (pos.y < (-em->loopPoint.y >> 2))
            pos.y += em->loopPoint.y;
        Smog_PS1Animator.frameID = Smog_PS1Frames[d->age];
        const PS1EngineFrame *f  = (const PS1EngineFrame *)Smog_PS1Animator.frames + Smog_PS1Animator.frameID;
        const int32 fw = f->width, fh = f->height, x = (pos.x >> 16) + f->pivotX, y = (pos.y >> 16) + f->pivotY;
        if (alpha < 64 || fw <= 0 || fh <= 0 || x >= sizeX || y >= sizeY || x + fw <= 0 || y + fh <= 0)
            continue;
        const uint32 attr = f->ps1Attr, slot = attr >> 7;
        if (!direct || attr == 0xFFFF || (attr & 0x40) || f->ps1U + fw > 256 || fh > 511 || PS1Direct_lineBank[y < 0 ? 0 : y]) {
            if (last)
                PS1Direct_SpanEnd(last, 5, w);
            wr = last = NULL;
            self->alpha = alpha;
            RSDK.DrawSprite(&Smog_PS1Animator, &pos, true);
            continue;
        }
        const int32 passes = alpha >= 224 ? 1 : alpha >= 160 ? 2 : 1;
        if (!last || w + 6 * passes > end || slot != spanSlot) {
            if (last)
                PS1Direct_SpanEnd(last, 5, w);
            last = NULL;
            PS1Direct_FadeRestoreSlot(slot); // (it may send a CLUT: never inside a reservation)
            wr = PS1Direct_SpanBegin(6 * SMOG_PS1_SPAN);
            if (!wr)
                return;
            w = wr, end = wr + 6 * SMOG_PS1_SPAN, spanSlot = slot;
        }
        const uint32 tpage = 0xE1000000 | (attr & 15) | (attr >> 4 & 1) << 4 | (attr >> 5 & 1) << 7;
        const uint32 clut  = slot == 0x1FF ? (uint32)(240 << 6) : (uint32)(slot % 20) | (uint32)(496 + slot / 20) << 6;
        for (int32 p = 0; p < passes; ++p, w += 6) {
            if (last)
                *last = 5u << 24 | ((uintptr_t)w & 0xFFFFFF);
            last = w;
            w[1] = tpage, w[2] = alpha >= 224 ? 0x64808080 : 0x66808080, w[3] = (uint32)(uint16)y << 16 | (uint16)x;
            w[4] = clut << 16 | (uint32)f->ps1V << 8 | f->ps1U, w[5] = (uint32)fh << 16 | (uint32)fw;
        }
#if PS1_PROFILE || PS1_PERF_HUD
        g_ps1SpriteDraws = g_ps1SpriteDraws + 1;
#endif
    }
    if (last)
        PS1Direct_SpanEnd(last, 5, w);
}

// The scene's emitters (their Create ran: they are before the smog in the scene) take the layer's state. A loop point
// that is not a power of two keeps the stock particles (OOZ2's are 512 and 1024 px)
static void Smog_PS1TakeEmitters(void)
{
    foreach_all(ParallaxSprite, sprite)
    {
        const int32 lx = sprite->loopPoint.x, ly = sprite->loopPoint.y;
        if (sprite->state != ParallaxSprite_State_Emitter || lx <= 0 || ly <= 0 || (lx & (lx - 1)) || (ly & (ly - 1)) || Smog_PS1EmitterCount == 2)
            continue;
        Smog_PS1Emitters[Smog_PS1EmitterCount++] = sprite;
        sprite->state                            = Smog_PS1State_Emitter;
    }
    RSDK.SetSpriteAnimation(ParallaxSprite->aniFrames, 0, &Smog_PS1Animator, true, 0);
    for (int32 age = 0; age < SMOG_PS1_LIFE; ++age) {
        Smog_PS1Frames[age] = Smog_PS1Animator.frameID;
        RSDK.ProcessAnimation(&Smog_PS1Animator);
    }
}

static void Smog_PS1StageLoad(void)
{
    Smog_PS1Blend = Smog_PS1Next = -1;
    Smog_PS1Cur = Smog_PS1Done = Smog_PS1Cursor = Smog_PS1EmitterCount = 0;
    Smog_PS1Layer = NULL;
    memset(Smog_PS1Pieces, 0, sizeof(Smog_PS1Pieces));
}
#else
#define SMOG_FADE(blend) RSDK.SetLimitedFade(0, 1, 2, blend, 0, 255)
#endif

void Smog_Update(void)
{
    RSDK_THIS(Smog);

#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
    if (self == Smog_PS1Layer) {
        Smog_PS1State_Layer();
        return;
    }
#endif

    if (Smog->forceEnabled) {
        OOZSetup->smogTimer = 0;
        self->alpha         = 0x80;
        SMOG_FADE(224);
    }
    else {
        if (OOZSetup->smogTimer <= 600) {
            if (self->alpha > 0) {
                SMOG_FADE(0);
                self->alpha -= 8;
            }

            self->timer = 0;
        }
        else {
            SMOG_FADE((OOZSetup->smogTimer - 600) >> 2);

            if (self->alpha < 0x80)
                self->alpha++;
        }
    }

    if (OOZSetup->smogTimer > 1800) {
        ++self->timer;

        foreach_active(Player, player)
        {
            if (player->superState != SUPERSTATE_SUPER) {
                HUD_EnableRingFlash();

                if (self->timer == 60 && !player->sidekick && player->rings > 0)
                    Player_GiveRings(player, -1, true);
            }
        }

        if (self->timer == 60)
            self->timer = 0;
    }
}

void Smog_LateUpdate(void) {}

void Smog_StaticUpdate(void)
{
    globals->tempFlags = OOZSetup->useSmogEffect;

    if (Smog->starPostID != StarPost->postIDs[0]) {
        Smog->starPostID      = StarPost->postIDs[0];
        globals->restartFlags = OOZSetup->useSmogEffect;
    }
}

void Smog_Draw(void)
{
    RSDK_THIS(Smog);

#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
    if (self == Smog_PS1Layer) {
        Smog_PS1DrawLayer();
        return;
    }
#endif

    int32 y          = (Zone->timer + (ScreenInfo->position.y << 1)) << 14;
    uint8 scanlineID = ((ScreenInfo->position.y >> 1) + 2 * Zone->timer);

    ScanlineInfo *scanline = Smog->scanlines;
#if defined RETRO_PS1_BUILD
    // P3 (docs/perf/57): the same 240 entries, the table, the screen's x and the line count held in registers (the loop
    // reloaded Smog and ScreenInfo for every field: 9.7 hblanks a frame)
    {
        const ScanlineInfo *list = Smog->scanlineList;
        const int32 baseX = TO_FIXED(ScreenInfo->position.x), lines = ScreenInfo->size.y;
        for (int32 i = 0; i < lines; ++i, ++scanline, ++scanlineID) {
            const ScanlineInfo *src = &list[scanlineID];
            scanline->position.x = baseX + src->position.x;
            scanline->position.y = y;
            scanline->deform.x   = src->deform.x;
            scanline->deform.y   = 0;
            y += list[(uint8)(scanlineID + 1)].deform.y;
        }
    }
#else
    for (int32 i = 0; i < ScreenInfo->size.y; ++i) {
        scanline->position.x = TO_FIXED(ScreenInfo->position.x) + Smog->scanlineList[scanlineID].position.x;
        scanline->position.y = y;
        scanline->deform.x   = Smog->scanlineList[scanlineID].deform.x;
        scanline->deform.y   = 0;
    
        y += Smog->scanlineList[(scanlineID + 1) & 0xFF].deform.y;
        scanline++;
        scanlineID++;
    }
#endif

    if (self->alpha >= 0x80)
        RSDK.DrawDeformedSprite(Smog->aniFrames, INK_BLEND, 0xE0);
    else
        RSDK.DrawDeformedSprite(Smog->aniFrames, INK_ALPHA, self->alpha);
}

void Smog_Create(void *data)
{
    RSDK_THIS(Smog);

#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
    if (data) { // the particle layer: a particle's setup
        self->active      = ACTIVE_NORMAL;
        self->visible     = true;
        self->inkEffect   = INK_ALPHA;
        self->drawGroup   = Zone->fgDrawGroup[0] + 1;
        self->isPermanent = true; // (never taken by another create: it lives as long as the scene)
        return;
    }
    Smog_PS1TakeEmitters();
#endif

    if (!SceneInfo->inEditor) {
        self->active    = ACTIVE_NORMAL;
        self->visible   = true;
        self->inkEffect = INK_ALPHA;
        self->drawGroup = Zone->hudDrawGroup - 1;

        OOZSetup->smogTimer = 0;

        if (!SceneInfo->milliseconds && !SceneInfo->seconds && !SceneInfo->minutes) {
            Smog->starPostID        = 0;
            globals->restartFlags   = 1;
            globals->tempFlags      = 1;
            OOZSetup->useSmogEffect = true;
        }
        else {
            if (isMainGameMode() && globals->enableIntro) {
                if (CutsceneRules_CheckStageReload()) {
                    if (SceneInfo->minutes == globals->tempMinutes && SceneInfo->seconds == globals->tempSeconds
                        && SceneInfo->milliseconds == globals->tempMilliseconds) {
                        OOZSetup->useSmogEffect = globals->tempFlags;
                    }
                    else {
                        OOZSetup->useSmogEffect = globals->restartFlags;
                    }

                    EntityZone *zone = RSDK_GET_ENTITY(SLOT_ZONE, Zone);
                    zone->fadeColor  = 0x000000;
                    zone->timer      = 0;
                    zone->visible    = true;
                    zone->drawGroup  = DRAWGROUP_COUNT - 1;
                    zone->stateDraw  = Zone_Draw_Fade;
                }
                else {
                    Smog->starPostID        = 0;
                    globals->restartFlags   = 1;
                    globals->tempFlags      = 1;
                    OOZSetup->useSmogEffect = true;
                }
            }
            else {
                if (SceneInfo->minutes == globals->tempMinutes && SceneInfo->seconds == globals->tempSeconds
                    && SceneInfo->milliseconds == globals->tempMilliseconds) {
                    OOZSetup->useSmogEffect = globals->tempFlags;
                }
                else {
                    OOZSetup->useSmogEffect = globals->restartFlags;
                }

                EntityZone *zone = RSDK_GET_ENTITY(SLOT_ZONE, Zone);
                zone->fadeColor  = 0x000000;
                zone->timer      = 0;
                zone->visible    = true;
                zone->drawGroup  = DRAWGROUP_COUNT - 1;
                zone->stateDraw  = Zone_Draw_Fade;
            }
        }
    }
}

void Smog_StageLoad(void)
{
    Smog->aniFrames = RSDK.LoadSpriteSheet("OOZ/Smog.gif", SCOPE_STAGE);
    Smog->scanlines = RSDK.GetScanlines();
#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
    Smog_PS1StageLoad();
#endif

    ScanlineInfo *scanline = (ScanlineInfo *)Smog->scanlineList;
    int32 angle            = 0;
    for (int32 i = 0; i < 0x100; ++i) {
        scanline[i].deform.x   = (RSDK.Sin256(angle >> 1) << 6) + 0x10000;
        scanline[i].deform.y   = (RSDK.Sin256(angle >> 1) << 5) + 0x10000;
        scanline[i].position.x = (RSDK.Sin256(angle) << 10) - scanline[i].deform.x * ScreenInfo->center.x;
        scanline[i].position.y = 0;

        angle += 2;
    }

    RSDK.CopyPalette(0, 0, 1, 0, 128);
    RSDK.CopyPalette(0, 0, 2, 0, 128);
    RSDK.SetLimitedFade(2, 1, 3, 64, 0, 127);
    RSDK.SetLimitedFade(0, 1, 2, 0, 0, 255);
    RSDK.SetDrawGroupProperties(Zone->hudDrawGroup - 1, false, Smog_DrawHook_ApplySmogPalette);
}

void Smog_DrawHook_ApplySmogPalette(void)
{
#if defined RETRO_PS1_BUILD && PS1_SMOG_FAST
    if (!((uintptr_t)Smog_PS1Palette & 3)) {
        Smog_PS1ToBank0((const uint32 *)Smog_PS1Palette[1], 64);
        return;
    }
#endif
    RSDK.CopyPalette(1, 0, 0, 0, 128);
}

#if GAME_INCLUDE_EDITOR
void Smog_EditorDraw(void) {}

void Smog_EditorLoad(void) {}
#endif

void Smog_Serialize(void) {}
