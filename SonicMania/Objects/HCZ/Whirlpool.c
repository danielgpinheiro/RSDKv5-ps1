// ---------------------------------------------------------------------
// RSDK Project: Sonic Mania
// Object Description: Whirlpool Object
// Object Author: Christian Whitehead/Simon Thomley/Hunter Bridges
// Decompiled by: Rubberduckycooly & RMGRich
// ---------------------------------------------------------------------

#include "Game.h"
#if defined RETRO_PS1_BUILD
#include "../../../ps1/ps1_direct_sprite.h" // docs/perf/57 P30: the bubbles' words written here
#endif

ObjectWhirlpool *Whirlpool;

void Whirlpool_Update(void)
{
    RSDK_THIS(Whirlpool);

    self->angle += self->angVel;
    if (self->angle < 0)
        self->angle += 0x400;
    self->angle %= 0x3FF;

    // LaundroMobile - whirlpool starting
    if (self->activePlayers == 0xFF) {
        if (self->alpha < 0x100)
            self->alpha += 2;
    }
    else if (self->activePlayers != 0xFE) {
        // LaundroMobile - whirlpool finishing
        if (self->activePlayers == 0xFD) {
            self->alpha -= 2;

            if (self->alpha <= 0)
                destroyEntity(self);
        }
        else {
            foreach_active(Player, player)
            {
                int32 playerID = RSDK.GetEntitySlot(player);

                if (!((1 << playerID) & self->activePlayers)) {
                    if (Player_CheckCollisionTouch(player, self, &self->hitbox)) {
                        self->active = ACTIVE_NORMAL;
                        self->activePlayers |= (1 << playerID);
                        player->nextGroundState         = 0;
                        player->nextAirState            = 0;
                        player->velocity.x              = 0;
                        player->velocity.y              = 0;
                        player->groundVel               = 0;
                        player->onGround                = false;
                        player->tileCollisions          = TILECOLLISION_DOWN;
                        player->state                   = Player_State_Air;
                        self->playerAmplitude[playerID] = abs(player->position.x - self->position.x) >> 16;

                        self->playerAngle[playerID] = player->position.x > self->position.x ? 0x000 : 0x200;
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_FAN, &player->animator, true, 0);
                    }
                }

                if (self->activePlayers & (1 << playerID)) {
                    if (player->state == Player_State_Air) {
                        self->playerAngle[playerID] += self->angVel;

                        if (self->playerAngle[playerID] < 0)
                            self->playerAngle[playerID] += 0x400;
                        self->playerAngle[playerID] %= 0x3FF;

                        int32 newX         = self->position.x + ((RSDK.Cos1024(self->playerAngle[playerID]) << 6) * self->playerAmplitude[playerID]);
                        int32 newY         = player->position.y + (self->yVel << 15);
                        player->velocity.x = newX - player->position.x;
                        player->velocity.y = newY - player->position.y;
                        player->drawGroup  = self->playerAngle[playerID] <= 0x200 ? Zone->playerDrawGroup[1] : Zone->playerDrawGroup[0];

                        if (!Player_CheckCollisionTouch(player, self, &self->hitbox) || player->animator.animationID != ANI_FAN) {
                            self->activePlayers &= ~(1 << playerID);
                            player->state = Player_State_Air;
                        }
                    }
                    else {
                        self->activePlayers &= ~(1 << playerID);
                    }
                }
            }
        }
    }
}

void Whirlpool_LateUpdate(void) {}

void Whirlpool_StaticUpdate(void)
{
    bool32 whirlpoolActive = false;
    foreach_active(Whirlpool, pool)
    {
        if (pool->activePlayers) {
            whirlpoolActive  = true;
            Whirlpool->timer = 30;
        }
    }

    if (!whirlpoolActive) {
        if (Whirlpool->timer <= 30) {
            if (Whirlpool->timer > 0)
                Whirlpool->timer--;
        }
        else
            Whirlpool->timer = 30;
    }

    if (RSDK_GET_ENTITY(SLOT_PAUSEMENU, PauseMenu)->classID == PauseMenu->classID)
        Whirlpool->timer = 0;

    if (Whirlpool->playingWhirlpoolSfx)
        RSDK.SetChannelAttributes(Whirlpool->sfxChannel, MIN(Whirlpool->timer, 30) / 30.0, 0.0, 1.0);

    if (Whirlpool->timer > 0) {
        if (!Whirlpool->playingWhirlpoolSfx) {
            Whirlpool->sfxChannel          = RSDK.PlaySfx(Whirlpool->sfxWhirlpool, 56284, 255);
            Whirlpool->playingWhirlpoolSfx = true;
        }
    }
    else if (!Whirlpool->timer) {
        if (Whirlpool->playingWhirlpoolSfx) {
            RSDK.StopSfx(Whirlpool->sfxWhirlpool);
            Whirlpool->playingWhirlpoolSfx = false;
        }
    }
}

void Whirlpool_Draw(void) { WhirlPool_DrawSprites(); }

void Whirlpool_Create(void *data)
{
    RSDK_THIS(Whirlpool);

    self->active        = ACTIVE_BOUNDS;
    self->drawGroup     = Zone->objectDrawGroup[0];
    self->startPos      = self->position;
    self->inkEffect     = INK_ADD;
    self->visible       = true;
    self->updateRange.x = 0x800000 + self->size.x;
    self->updateRange.y = 0x800000 + self->size.y;
    self->drawFX        = FX_FLIP;
    self->alpha         = 0x100;
    if (data)
        self->size = *((Vector2 *)data);

    self->hitbox.left   = -(self->size.x >> 17);
    self->hitbox.top    = -(self->size.y >> 17);
    self->hitbox.right  = self->size.x >> 17;
    self->hitbox.bottom = self->size.y >> 17;

    if (SceneInfo->inEditor) {
        if (!self->size.x && !self->size.y) {
            self->size.x = 0x800000;
            self->size.y = 0x800000;
        }

        if (!self->yVel)
            self->yVel = 4;

        if (!self->angVel)
            self->angVel = 12;
    }
    else {
        Whirlpool_SetupBubbles();
        RSDK.SetSpriteAnimation(Whirlpool->aniFrames, 3, &self->animator, true, 0);
    }
}

void Whirlpool_StageLoad(void)
{
    Whirlpool->active = ACTIVE_ALWAYS;

    Whirlpool->aniFrames = RSDK.LoadSpriteAnimation("Global/Water.bin", SCOPE_STAGE);

    Whirlpool->sfxWhirlpool = RSDK.GetSfx("HCZ/Whirlpool.wav");
}

#if defined RETRO_PS1_BUILD && !PS1_WHIRL_STOCK
extern uint32 (*PS1Whirl_BankClutFn)(uint32 attr, int32 bank, bool32 invert) __asm__("_ZN4RSDK15g_ps1BankClutFnE");
// P30 (docs/perf/57): the loop below, the same pixels. Its 128 bubbles are four frames of one ink, so only the first one of a
// frame on a palette bank goes through DrawSprite (its CLUT restored after a fade, the water's copy uploaded: the slot asked for
// after it); the others are their rectangles, three a fragment. A bubble off the screen on y costs no sine; the running
// remainder needs no division. False: a case left to the stock loop (nothing drawn)
static bool32 WhirlPool_PS1DrawSprites(void)
{
    RSDK_THIS(Whirlpool);
    static const int32 wobble[6]  = { 0, 0, -0x40000, 0x40000, -0x80000, 0x80000 }; // (2 * (i & 1) - 1) * (((i % 6) << 17) & 0xFFFC0000)
    const RSDKScreenInfo *screen = &ScreenInfo[SceneInfo->currentScreenID];
    if (!PS1DirectScreenOK(screen) || self->inkEffect != INK_ADD || self->drawFX != FX_FLIP || self->direction || self->alpha <= 0
        || self->size.y <= 0)
        return false;

    RSDK.SetSpriteAnimation(Whirlpool->aniFrames, 3, &self->animator, true, (0x7F & 3) + 3); // (as the loop's last leaves it)
    const PS1EngineFrame *frames = (const PS1EngineFrame *)self->animator.frames;
    if (!frames)
        return true;
    frames += 3;
    for (int32 k = 0; k < 4; ++k)
        if (frames[k].ps1Attr == 0xFFFF || (frames[k].ps1Attr & 0x40) || frames[k].ps1U + frames[k].width > 256 || frames[k].height > 511
            || frames[k].width <= 0 || frames[k].height <= 0)
            return false;

    const uint32 mod = (uint32)((self->alpha > 0xFF ? 0xFF : self->alpha) + 1) >> 1, cmd = 0x66000000 | mod | mod << 8 | mod << 16;
    const int32 size = self->size.y, step = size >> 7, top = self->position.y - (size >> 1);
    const int32 camX = screen->position.x, camY = screen->position.y, sizeX = screen->size.x, sizeY = screen->size.y;
    uint32 cluts[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } }; // << 16; 0: not known yet
    uint32 page = 0, *w = NULL, *hdr = NULL, *last = NULL;
    int32 offset = (self->yVel * Zone->timer % (size >> 15)) << 15, wob = 0;
    if (offset >= size)
        offset -= size;
    for (int32 i = 0; i < 0x80; ++i, offset += step, wob = wob == 5 ? 0 : wob + 1) {
        if (offset >= size)
            offset -= size;
        const int32 k           = i & 3;
        const PS1EngineFrame *f = &frames[k];
        const int32 py          = top + offset + wobble[wob];
        const int32 y           = (py >> 16) - camY + f->pivotY;
        if (y >= sizeY || y + f->height <= 0)
            continue;
        int32 angle = self->angle + self->bubbleAngles[i];
        if (angle < 0)
            angle += 0x400;
        const int32 px = self->position.x + (self->bubbleAngles[i] >> 16) * (RSDK.Cos1024(angle % 0x3FF) << 6);
        const int32 x  = (px >> 16) - camX + f->pivotX;
        if (x >= sizeX || x + f->width <= 0)
            continue;

        const uint32 bank = PS1Direct_lineBank[y < 0 ? 0 : y], attr = f->ps1Attr;
        const uint32 clut = bank < 2 ? cluts[bank][k] : 0;
        if (!clut) {
            if (w) {
                if (w > hdr + 1)
                    PS1Direct_SpanEnd(hdr, (int32)(w - hdr - 1), w);
                else
                    PS1Direct_SpanEnd(NULL, 0, NULL);
                w = NULL;
            }
            Vector2 drawPos;
            drawPos.x = px, drawPos.y = py;
            self->animator.frameID = k + 3;
            RSDK.DrawSprite(&self->animator, &drawPos, false);
            self->animator.frameID = (0x7F & 3) + 3;
            const uint32 slot = attr >> 7;
            if (bank == 1 && PS1Whirl_BankClutFn)
                cluts[1][k] = PS1Whirl_BankClutFn(attr, 1, false) << 16;
            else if (!bank && !g_ps1PalDiffs)
                cluts[0][k] = (slot == 0x1FF ? (uint32)(240 << 6) : (slot % 20) | (496 + slot / 20) << 6) << 16;
            continue;
        }
        if (w && w > last) {
            PS1Direct_SpanEnd(hdr, (int32)(w - hdr - 1), w);
            w = NULL;
        }
        if (!w) {
            uint32 *b = PS1Direct_SpanBegin(256);
            if (!b)
                continue; // (no room, counted by the chain: the next one asks again, as DrawSprite does)
            hdr = b, w = b + 1, last = b + 256 - 7, page = 0;
        }
        const uint32 tpage = 0xE1000000 | (attr & 15) | (attr >> 4 & 1) << 4 | (attr >> 5 & 1) << 7 | 1 << 5;
        if (w - hdr > 10) { // (at most 14 words a fragment)
            *hdr = (uint32)(w - hdr - 1) << 24 | ((uint32)w & 0xFFFFFF);
            hdr  = w++;
        }
        if (tpage != page)
            *w++ = page = tpage;
        w[0] = cmd, w[1] = (uint32)(uint16)y << 16 | (uint16)x, w[2] = clut | (uint32)f->ps1V << 8 | f->ps1U;
        w[3] = (uint32)f->height << 16 | (uint32)f->width;
        w += 4;
    }
    if (w) {
        if (w > hdr + 1)
            PS1Direct_SpanEnd(hdr, (int32)(w - hdr - 1), w);
        else
            PS1Direct_SpanEnd(NULL, 0, NULL);
    }
    return true;
}
#endif

void WhirlPool_DrawSprites(void)
{
    RSDK_THIS(Whirlpool);
#if defined RETRO_PS1_BUILD && !PS1_WHIRL_STOCK
    if (WhirlPool_PS1DrawSprites())
        return;
#endif
    Vector2 drawPos;

    drawPos      = self->position;
    int32 offset = (self->yVel * Zone->timer % (self->size.y >> 15)) << 15;

    for (int32 i = 0; i < 0x80; ++i) {
        int32 angle = self->angle + self->bubbleAngles[i];
        if (angle < 0)
            angle += 0x400;

        drawPos.x = self->position.x + (self->bubbleAngles[i] >> 16) * (RSDK.Cos1024(angle % 0x3FF) << 6);
        drawPos.y = self->position.y + offset % self->size.y + (2 * (i & 1) - 1) * (((i % 6) << 17) & 0xFFFC0000) - (self->size.y >> 1);

        RSDK.SetSpriteAnimation(Whirlpool->aniFrames, 3, &self->animator, true, (i & 3) + 3);
        RSDK.DrawSprite(&self->animator, &drawPos, false);

        offset += self->size.y >> 7;
    }
}

void Whirlpool_SetupBubbles(void)
{
    RSDK_THIS(Whirlpool);

    for (int32 i = 0; i < 0x80; ++i) {
        // bubble angle proper
        int32 angle_high = RSDK.Rand(self->hitbox.left, self->hitbox.right);

        // Extra subpixel randomization
        int32 angle_low = RSDK.Rand(0, 0x400);

        self->bubbleAngles[i] = (angle_high << 16) | angle_low;
    }
}

#if GAME_INCLUDE_EDITOR
void Whirlpool_EditorDraw(void)
{
    RSDK_THIS(Whirlpool);

    Whirlpool_Create(NULL);

    DrawHelpers_DrawRectOutline(self->position.x, self->position.y, self->size.x, self->size.y, 0xFFFF00);
}

void Whirlpool_EditorLoad(void) {}
#endif

void Whirlpool_Serialize(void)
{
    RSDK_EDITABLE_VAR(Whirlpool, VAR_ENUM, angVel);
    RSDK_EDITABLE_VAR(Whirlpool, VAR_ENUM, yVel);
    RSDK_EDITABLE_VAR(Whirlpool, VAR_VECTOR2, size);
}
