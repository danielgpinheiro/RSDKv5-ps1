// PS1 port (docs/perf/57 P28, Hydrocity under water): the sprites' CLUTs on the water's palette bank, each uploaded once a frame
// and used again. Linked into the overlays of the folders whose setup asks for it (tools/gen_overlays.py EXTRAS 'bankclut');
// PS1BankClutLink plugs it in (Scene.hpp g_ps1BankClutFn, called by PS1Sprites.cpp PS1BankClut).
#include "RSDK/Core/RetroEngine.hpp"

using namespace RSDK;

#if PS1_CHECK_BANKCLUT // (check build: copies used again / built again because a colour changed inside the frame)
extern "C" {
volatile uint32 g_ps1BankClutHits = 0, g_ps1BankClutChanged = 0;
}
#define PS1_BANKCLUT_COUNT(v) ((v) = (v) + 1)
#else
#define PS1_BANKCLUT_COUNT(v) ((void)0)
#endif

static inline uint16 Colour(uint16 c) // PS1Sprites.cpp PS1ClutColour
{
    uint16 p = (uint16)(0x8000 | ((c >> 11) & 31) | (((c >> 6) & 31) << 5) | ((c & 31) << 10));
    if (maskColor && c == (uint16)maskColor && (p & 0x7FFF))
        p &= 0x7FFF;
    return p;
}

// A sprite's CLUT on the water's bank. PS1BankClut builds and uploads a copy for every sprite (under water ~60 hblanks a frame);
// here each atlas CLUT gets one copy, kept in the slots PS1BankTiles leaves free after its tile CLUTs' (rows 242-247, X 0-255:
// 16 a row), and the 8-bit frames' 256 entries (row 241) go up once. A copy is used again only while it holds the words a new
// upload would write: the frame, the mask colour and the uploads recorded so far unchanged (g_ps1ClutCopyGen, which counts the
// writes to bank 0 only) and the bank's own colours equal to those it was built from. P32: those are no longer compared at every
// draw (~10 hblanks a frame with a hundred sprites under water): inside a frame's draw phase only LaundroMobile_Draw_Boss /
// _Destroyed write them (HCZ's overlays), and they move g_ps1ClutCopyGen. A new draw-phase write of bank 1 must too:
// PS1_CHECK_BANKCLUT compares as before and counts the copies that went stale (g_ps1BankClutChanged = 0). Bank 1 only (HCZ's; another
// bank's own row may lie in 242-247): 0 = PS1BankClut's own way, also for the inverted colours (INK_SUB), which leave row 241
// to be put back (PS1SubClutRestore)
#define PS1_BANKCLUT_COPIES 32
__attribute__((optimize("O2"))) static uint32 BankClut(uint32 attr, int32 bank, bool invert)
{
    static uint32 s_gen, s_count;
    static bool s_row;
    static uint16 s_keys[PS1_BANKCLUT_COPIES];
    static uint8 s_at[512]; // the copy of an atlas CLUT (checked against s_keys)
#if PS1_CHECK_BANKCLUT
    static uint16 s_from[PS1_BANKCLUT_COPIES][16]; // [n][1-15]: the bank's colours copy n was built from
    static uint32 s_rowFrom[128];
#endif
    if (bank != 1)
        return 0;
    if (s_gen != g_ps1ClutCopyGen)
        s_gen = g_ps1ClutCopyGen, s_count = 0, s_row = false;
    const uint16 *pal = fullPalette[1];
    const uint32 slot = PS1_ATLAS_CLUT(attr);
    uint16 row[256];
    row[0] = 0;
    if (slot == PS1_ATLAS_BANK_CLUT) {
        if (invert) {
            s_row = false;
            return 0;
        }
#if PS1_CHECK_BANKCLUT
        const uint32 *p = (const uint32 *)pal;
        if (s_row) {
            int32 i = 0;
            while (i < 128 && p[i] == s_rowFrom[i] && p[i + 1] == s_rowFrom[i + 1] && p[i + 2] == s_rowFrom[i + 2] && p[i + 3] == s_rowFrom[i + 3]) i += 4;
            if (i == 128) {
                PS1_BANKCLUT_COUNT(g_ps1BankClutHits);
                return 241u << 6;
            }
            PS1_BANKCLUT_COUNT(g_ps1BankClutChanged);
        }
        for (int32 i = 0; i < 128; ++i) s_rowFrom[i] = p[i];
#else
        if (s_row)
            return 241u << 6;
#endif
        for (int32 i = 1; i < 256; ++i) row[i] = Colour(pal[i]);
        PS1UploadClut(row, 256, 0, 241);
        s_row = true;
        return 241u << 6;
    }
#if !PS1_CHECK_BANKCLUT
    const uint32 have = s_at[slot & 511];
    if (!invert && have < s_count && s_keys[have] == slot) {
        const uint32 at = PS1TileClutCount() + have;
        return (at & 15) | (242 + (at >> 4)) << 6;
    }
#endif
    const PS1AtlasClut *ac = PS1AtlasCluts();
    if (invert || !ac || slot >= PS1AtlasClutCount())
        return 0;
    const uint8 *map = ac[slot].map;
    uint32 k         = 0;
    while (k < s_count && s_keys[k] != slot) ++k;
    const uint32 at = PS1TileClutCount() + k, x = at & 15, y = 242 + (at >> 4);
#if PS1_CHECK_BANKCLUT
    if (k < s_count) {
        int32 i = 1;
        while (i < 16 && s_from[k][i] == pal[map[i]]) ++i;
        if (i == 16) {
            PS1_BANKCLUT_COUNT(g_ps1BankClutHits);
            return x | y << 6;
        }
        PS1_BANKCLUT_COUNT(g_ps1BankClutChanged);
    }
    else
#endif
    {
        if (k >= PS1_BANKCLUT_COPIES || at >= 96)
            return 0;
        s_keys[s_count++] = (uint16)slot;
        s_at[slot & 511]  = (uint8)k;
    }
    for (int32 i = 1; i < 16; ++i) {
#if PS1_CHECK_BANKCLUT
        s_from[k][i] = pal[map[i]];
#endif
        row[i] = map[i] ? Colour(pal[map[i]]) : 0;
    }
    PS1UploadClut(row, 16, (int16)(x << 4), (int16)y);
    return x | y << 6;
}

extern "C" void PS1BankClutLink() { g_ps1BankClutFn = BankClut; }
