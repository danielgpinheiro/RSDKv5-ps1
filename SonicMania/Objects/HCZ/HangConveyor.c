// ---------------------------------------------------------------------
// RSDK Project: Sonic Mania
// Object Description: HangConveyor Object
// Object Author: Christian Whitehead/Simon Thomley/Hunter Bridges
// Decompiled by: Rubberduckycooly & RMGRich
// ---------------------------------------------------------------------

#include "Game.h"
#if defined RETRO_PS1_BUILD
#include "../../../ps1/ps1_direct_sprite.h" // docs/perf/57 P32: the belt's words written here
#endif

ObjectHangConveyor *HangConveyor;

void HangConveyor_Update(void)
{
    RSDK_THIS(HangConveyor);

    RSDK.ProcessAnimation(&self->endAnimator);
    RSDK.ProcessAnimation(&self->startAnimator);
    RSDK.ProcessAnimation(&self->middleAnimator);

    if (RSDK.CheckOnScreen(self, &self->updateRange)) {
        HangConveyor_HandlePlayerInteractions();
        self->active = ACTIVE_NORMAL;
    }
    else {
        for (int32 p = 0; p < PLAYER_COUNT; ++p) {
            self->playerPositions[p].x = 0;
            self->playerPositions[p].y = 0;
        }

        self->active = ACTIVE_BOUNDS;
    }
}

void HangConveyor_LateUpdate(void) {}

void HangConveyor_StaticUpdate(void) {}

void HangConveyor_Draw(void) { HangConveyor_DrawSprites(); }

void HangConveyor_Create(void *data)
{
    RSDK_THIS(HangConveyor);

    self->active        = ACTIVE_BOUNDS;
    self->drawGroup     = Zone->objectDrawGroup[0];
    self->startPos      = self->position;
    self->visible       = true;
    self->drawFX        = FX_FLIP;
    self->updateRange.x = 0x800000;
    self->updateRange.y = 0x800000;

    HangConveyor_SetupHitboxes();
    self->updateRange.x += (self->hitboxFallCheckTop.right - self->hitboxFallCheckTop.left) << 16;

    RSDK.SetSpriteAnimation(HangConveyor->aniFrames, 0, &self->endAnimator, true, 0);
    RSDK.SetSpriteAnimation(HangConveyor->aniFrames, 1, &self->startAnimator, true, 0);
    RSDK.SetSpriteAnimation(HangConveyor->aniFrames, 2, &self->middleAnimator, true, 0);
}

void HangConveyor_StageLoad(void) { HangConveyor->aniFrames = RSDK.LoadSpriteAnimation("HCZ/HangConveyor.bin", SCOPE_STAGE); }

#if defined RETRO_PS1_BUILD
// P32: the belt (`length` pieces above and below, one frame, one of the two rows flipped): the words DrawSprite sends for each
// piece, in its order, only for those on the screen. False: a case left out, DrawSprite draws them all
extern uint32 (*PS1Conveyor_BankClutFn)(uint32 attr, int32 bank, bool32 invert) __asm__("_ZN4RSDK15g_ps1BankClutFnE");
static bool32 HangConveyor_PS1DrawBelt(const EntityHangConveyor *self)
{
    const RSDKScreenInfo *screen = &ScreenInfo[SceneInfo->currentScreenID];
    const PS1EngineFrame *f      = (const PS1EngineFrame *)self->middleAnimator.frames;
    if (!f || self->drawFX != FX_FLIP || self->inkEffect != INK_NONE || !PS1DirectScreenOK(screen))
        return false;
    f += self->middleAnimator.frameID;
    const int32 w = f->width, h = f->height;
    const uint32 attr = f->ps1Attr, slot = attr >> 7, u = f->ps1U, v = f->ps1V;
    if (w <= 0 || h <= 0 || attr == 0xFFFF || (attr & 0x40) || !u || u + w > 256 || v + h > 255 || g_ps1PalDiffs
        || ((g_ps1FlipRectsGpu || g_ps1FlipRectsForce) && g_ps1FlipRectsOn))
        return false;

    const int32 sx = ((self->position.x + -0x80000 * (self->length != 1 ? self->length - 1 : 0)) >> 16) - screen->position.x;
    int32 dx[2], y[2];
    uint32 clut[2] = { 0, 0 };
    bool32 flip[2], any = false, hit[2];
    for (int32 k = 0; k < 2; ++k) {
        flip[k] = (self->direction != FLIP_NONE) != k;
        dx[k]   = flip[k] ? -w - f->pivotX : f->pivotX;
        y[k]    = ((self->position.y + (k ? 0x150000 : -0x150000)) >> 16) - screen->position.y + f->pivotY;
        hit[k]  = y[k] < screen->size.y && y[k] + h > 0;
        if (hit[k]) {
            const uint32 bank = PS1Direct_lineBank[y[k] < 0 ? 0 : y[k]];
            clut[k]           = slot == 0x1FF ? (uint32)(240 << 6) : (slot % 20) | (496 + slot / 20) << 6;
            if (bank)
                clut[k] = bank == 1 && PS1Conveyor_BankClutFn ? PS1Conveyor_BankClutFn(attr, 1, false) : 0;
            if (!clut[k])
                return false;
            any = true;
        }
    }
    if (!any)
        return true;

    PS1Direct_FadeRestoreSlot(slot);
    const uint32 page = (attr & 15) | (attr >> 4 & 1) << 4 | (attr >> 5 & 1) << 7;
    uint32 *hdr = NULL, *p = NULL, *last = NULL;
    for (int32 i = 0; i < self->length; ++i) {
        for (int32 k = 0; k < 2; ++k) {
            const int32 x = sx + 16 * i + dx[k];
            if (!hit[k] || x >= screen->size.x || x + w <= 0)
                continue;
            PS1Direct_validDraw = true;
            if (p && p > last) {
                PS1Direct_SpanEnd(hdr, (int32)(p - hdr - 1), p);
                p = NULL;
            }
            if (!p) {
                p = PS1Direct_SpanBegin(192);
                if (!p)
                    continue; // (no room, counted by the chain)
                last = p + 192 - 10;
            }
            else
                *hdr = (uint32)(p - hdr - 1) << 24 | ((uint32)p & 0xFFFFFF);
            hdr              = p;
            const uint32 top = (uint32)y[k] << 16, low = (uint32)(y[k] + h) << 16;
            if (flip[k]) {
                p[1] = 0x2C808080;
                p[2] = top | (uint16)x, p[3] = clut[k] << 16 | v << 8 | (u + w - 1);
                p[4] = top | (uint16)(x + w), p[5] = page << 16 | v << 8 | (u - 1);
                p[6] = low | (uint16)x, p[7] = (v + h) << 8 | (u + w - 1);
                p[8] = low | (uint16)(x + w), p[9] = (v + h) << 8 | (u - 1);
                p += 10;
            }
            else {
                p[1] = 0xE1000000 | page, p[2] = 0x64808080, p[3] = top | (uint16)x, p[4] = clut[k] << 16 | v << 8 | u;
                p[5] = (uint32)h << 16 | (uint32)w;
                p += 6;
            }
#if PS1_PROFILE || PS1_PERF_HUD
            g_ps1SpriteDraws = g_ps1SpriteDraws + 1;
#endif
        }
    }
    if (p)
        PS1Direct_SpanEnd(hdr, (int32)(p - hdr - 1), p);
    return true;
}
#endif

void HangConveyor_DrawSprites(void)
{
    RSDK_THIS(HangConveyor);

    Vector2 drawPos = self->position;
    drawPos.x += -0x80000 * (self->length != 1 ? self->length - 1 : 0);
    int32 dirStore = self->direction;

#if defined RETRO_PS1_BUILD
    if (!HangConveyor_PS1DrawBelt(self))
#endif
    for (int32 i = 0; i < self->length; ++i) {
        self->direction = dirStore != FLIP_NONE;
        drawPos.y       = self->position.y - 0x150000;
        RSDK.DrawSprite(&self->middleAnimator, &drawPos, false);

        self->direction = dirStore == FLIP_NONE;
        drawPos.y       = self->position.y + 0x150000;
        RSDK.DrawSprite(&self->middleAnimator, &drawPos, false);

        drawPos.x += 0x100000;
    }

    self->direction = dirStore != FLIP_NONE;
    drawPos.x       = self->position.x;
    drawPos.y       = self->position.y;

    int32 len = self->length == 1 ? 4 : (self->length + 3);
    if (dirStore) {
        drawPos.x += len << 19;
    }
    else {
        drawPos.x += -0x80000 * len;
    }
    RSDK.DrawSprite(&self->endAnimator, &drawPos, false);

    self->direction = dirStore == FLIP_NONE;
    drawPos.x       = self->position.x;
    drawPos.y       = self->position.y;

    if (dirStore) {
        drawPos.x += -0x80000 * len;
    }
    else {
        drawPos.x += len << 19;
    }
    RSDK.DrawSprite(&self->startAnimator, &drawPos, false);

    self->direction = dirStore;
}

void HangConveyor_SetupHitboxes(void)
{
    RSDK_THIS(HangConveyor);

    self->hitboxSpikeBallRange.left   = -8 * (self->length != -6 ? self->length + 6 : 0);
    self->hitboxSpikeBallRange.top    = -24;
    self->hitboxSpikeBallRange.right  = 8 * (self->length != -6 ? self->length + 6 : 0);
    self->hitboxSpikeBallRange.bottom = 24;

    self->hitboxFallCheckTop.left   = -8 * (self->length != -2 ? self->length + 2 : 0);
    self->hitboxFallCheckTop.top    = -26;
    self->hitboxFallCheckTop.right  = 8 * (self->length != -2 ? self->length + 2 : 0);
    self->hitboxFallCheckTop.bottom = -16;

    // Top Left End
    self->endPosTopLeft.x = self->position.x + (self->hitboxFallCheckTop.left << 16);
    self->endPosTopLeft.y = self->position.y - 0x150000;

    // Top Right End
    self->endPosTopRight.x = self->position.x + (self->hitboxFallCheckTop.right << 16);
    self->endPosTopRight.y = self->position.y - 0x150000;

    self->hitboxFallCheckBottom.left   = -4 - 8 * (self->length != -2 ? self->length + 2 : 0);
    self->hitboxFallCheckBottom.top    = 16;
    self->hitboxFallCheckBottom.right  = 8 * (self->length != -2 ? self->length + 2 : 0) + 4;
    self->hitboxFallCheckBottom.bottom = 26;

    // Bottom Left End
    self->endPosBottomLeft.x = self->position.x + (self->hitboxFallCheckBottom.left << 16);
    self->endPosBottomLeft.y = self->position.y + 0x150000;

    // Bottom Right End
    self->endPosBottomRight.x = self->position.x + (self->hitboxFallCheckBottom.right << 16);
    self->endPosBottomRight.y = self->position.y + 0x150000;
}

void HangConveyor_HandlePlayerInteractions(void)
{
    RSDK_THIS(HangConveyor);

    foreach_active(Player, player)
    {
        if (Player_CheckValidState(player)) {
            int32 playerID = RSDK.GetEntitySlot(player);

            int32 playerY = player->position.y;
            if (player->animator.animationID != ANI_POLE_SWING_V && player->animator.animationID != ANI_SHIMMY_MOVE)
                playerY -= 0x180000;

            int32 prevX                       = self->playerPositions[playerID].x;
            int32 prevY                       = self->playerPositions[playerID].y;
            self->playerPositions[playerID].x = player->position.x;
            self->playerPositions[playerID].y = playerY;

            if (abs(player->position.x - prevX) < 0x800000 && abs(playerY - prevY) < 0x800000 && (prevX || prevY)) {
                bool32 collidedTop = MathHelpers_CheckPositionOverlap(player->position.x, playerY, prevX, prevY, self->endPosTopLeft.x,
                                                                      self->endPosTopLeft.y, self->endPosTopRight.x, self->endPosTopRight.y);
                collidedTop        = collidedTop && !self->grabDelayTop[playerID];

                bool32 collidedBottom =
                    MathHelpers_CheckPositionOverlap(player->position.x, playerY, prevX, prevY, self->endPosBottomLeft.x, self->endPosBottomLeft.y,
                                                     self->endPosBottomRight.x, self->endPosBottomRight.y);
                collidedBottom = collidedBottom && !self->grabDelayBottom[playerID];

                if (self->grabDelayTop[playerID] > 0)
                    self->grabDelayTop[playerID]--;

                if (self->grabDelayBottom[playerID] > 0)
                    self->grabDelayBottom[playerID]--;

                if (!((1 << playerID) & self->movementActivePlayers) && !(self->checkableActivePlayers & (1 << playerID))) {
                    if ((collidedTop || collidedBottom) && player->state != Player_State_Static && player->animator.animationID != ANI_HURT) {
                        self->movementActivePlayers |= (1 << playerID);
                        self->checkableActivePlayers |= (1 << playerID);
                        if (collidedTop) {
                            self->activePlayersTop |= 1 << playerID;
                            player->position.y = self->position.y - 0x150000;
                        }
                        if (collidedBottom) {
                            self->activePlayersBottom |= 1 << playerID;
                            player->position.y = self->position.y + 0x150000;
                        }

                        RSDK.PlaySfx(Player->sfxGrab, false, 255);
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_POLE_SWING_V, &player->animator, true, 0);
                        player->animator.speed  = 0;
                        player->nextGroundState = StateMachine_None;
                        player->nextAirState    = StateMachine_None;
                        player->velocity.x      = 0;
                        player->velocity.y      = 0;
                        player->rotation        = 0;
                        player->state           = Player_State_Static;
                    }
                }

                int32 newPlayerY = player->position.y;
                if (player->animator.animationID != ANI_POLE_SWING_V && player->animator.animationID != ANI_SHIMMY_MOVE)
                    newPlayerY -= 0x180000;

                collidedTop    = MathHelpers_PointInHitbox(self->position.x, self->position.y, player->position.x, newPlayerY, self->direction,
                                                        &self->hitboxFallCheckTop);
                collidedBottom = MathHelpers_PointInHitbox(self->position.x, self->position.y, player->position.x, newPlayerY, self->direction,
                                                           &self->hitboxFallCheckBottom);

                if (((1 << playerID) & self->movementActivePlayers)) {
                    if (self->fanTimer[playerID] > 0) {
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_POLE_SWING_V, &player->animator, true, self->fanTimer[playerID] >> 1);
                        player->animator.speed = 0;
                    }
                    else if (player->left) {
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_SHIMMY_MOVE, &player->animator, false, 0);
                        player->direction = FLIP_X;
                    }
                    else if (player->right) {
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_SHIMMY_MOVE, &player->animator, false, 0);
                        player->direction = FLIP_NONE;
                    }
                    else if (!(player->animator.animationID == ANI_POLE_SWING_V && !player->animator.frameID)) {
                        RSDK.SetSpriteAnimation(player->aniFrames, ANI_POLE_SWING_V, &player->animator, false, 0);
                        player->animator.speed = 0;
                    }

                    if ((1 << playerID) & self->activePlayersTop) {
                        player->position.y = self->position.y - 0x150000;

                        int32 moveVelocity = 0;
                        if (self->direction) {
                            moveVelocity = 0x15555;

                            if (player->right)
                                moveVelocity = 0x20000;
                            else if (player->left)
                                moveVelocity = 0xB000;
                        }
                        else {
                            moveVelocity = -0x15555;

                            if (player->left)
                                moveVelocity = -0x20000;
                            if (player->right)
                                moveVelocity = -0xB000;
                        }

                        player->position.x += moveVelocity;
                    }

                    if ((1 << playerID) & self->activePlayersBottom) {
                        player->position.y = self->position.y + 0x150000;

                        int32 moveVelocity = 0;
                        if (self->direction) {
                            moveVelocity = -0x15555;

                            if (player->left)
                                moveVelocity = -0x20000;
                            else if (player->right)
                                moveVelocity = -0xB000;
                        }
                        else {
                            moveVelocity = 0x15555;

                            if (player->right)
                                moveVelocity = 0x20000;
                            if (player->left)
                                moveVelocity = 0xB000;
                        }

                        player->position.x += moveVelocity;
                    }

                    bool32 noCollision = false;
                    if (((1 << playerID) & self->activePlayersTop) && !collidedTop)
                        noCollision = true;
                    if (((1 << playerID) & self->activePlayersBottom) && !collidedBottom)
                        noCollision = true;

                    int32 anim = player->animator.animationID;
                    if (player->jumpPress || (anim != ANI_POLE_SWING_V && anim != ANI_SHIMMY_MOVE) || player->velocity.x || player->velocity.y
                        || noCollision) {

                        self->movementActivePlayers &= ~(1 << playerID);
                        player->position.y += 0x180000;

                        if (!player->jumpPress || player->down) {
                            RSDK.SetSpriteAnimation(player->aniFrames, ANI_JUMP, &player->animator, true, 0);
                            player->state = Player_State_Air;
                        }
                        else {
                            Player_Action_Jump(player);
                        }

                        if ((1 << playerID) & self->activePlayersTop)
                            self->grabDelayTop[playerID] = 60;

                        if ((1 << playerID) & self->activePlayersBottom)
                            self->grabDelayBottom[playerID] = 60;
                    }
                }

                if (!((1 << playerID) & self->movementActivePlayers) && ((1 << playerID) & self->checkableActivePlayers)) {
                    if (((1 << playerID) & self->activePlayersTop) && !Player_CheckCollisionTouch(player, self, &self->hitboxFallCheckTop)) {
                        self->activePlayersTop &= ~(1 << playerID);
                        self->checkableActivePlayers &= ~(1 << playerID);
                    }

                    if (((1 << playerID) & self->activePlayersBottom) && !Player_CheckCollisionTouch(player, self, &self->hitboxFallCheckBottom)) {
                        self->activePlayersBottom &= ~(1 << playerID);
                        self->checkableActivePlayers &= ~(1 << playerID);
                    }
                }

                if (!((1 << playerID) & self->movementActivePlayers))
                    self->fanTimer[playerID] = 0;
            }
        }
    }
}

#if GAME_INCLUDE_EDITOR
void HangConveyor_EditorDraw(void) { HangConveyor_DrawSprites(); }

void HangConveyor_EditorLoad(void)
{
    HangConveyor->aniFrames = RSDK.LoadSpriteAnimation("HCZ/HangConveyor.bin", SCOPE_STAGE);

    RSDK_ACTIVE_VAR(HangConveyor, direction);
    RSDK_ENUM_VAR("No Flip", FLIP_NONE);
    RSDK_ENUM_VAR("Flipped", FLIP_X);
}
#endif

void HangConveyor_Serialize(void)
{
    RSDK_EDITABLE_VAR(HangConveyor, VAR_UINT8, direction);
    RSDK_EDITABLE_VAR(HangConveyor, VAR_UINT32, length);
}
