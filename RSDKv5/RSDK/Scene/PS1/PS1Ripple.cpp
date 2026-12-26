// PS1 port (docs/perf/57 P29, Hydrocity): the layers that ripple under water, drawn from tiles looked up once. Linked into the
// overlays of the folders whose setup asks for it (tools/gen_overlays.py EXTRAS 'ripple'); PS1RippleLink plugs it in through
// the UFO skies' hooks (PS1Scene3D.hpp): skyTake (ProcessParallax: a layer with one deforming scroll info is ours, its
// scanlines stay unfilled), skyDraw (PS1DrawLayerHScroll, after the water bank's CLUTs went up).
//
// PS1Layers.cpp looks every tile of every row up again each frame (layout segment, chunk, row, image, CLUT, the water's copy
// of it: about ten RAM loads a tile), and opens a chain span a row. Between two frames almost none of it changes, so here each
// layer keeps the 24 columns x 16 rows round the screen as two words a tile, reads only the columns and rows that scroll in,
// and writes the whole layer in one span. The lines' X (PS1DfSetup / PS1DfX), the bands (a tile row's lines with one X and one
// palette bank), the hidden ends left out (PS1OcclTrim) and the pieces' pixels are PS1ScanBands' / DrawRowBands' own.
//
// P31: the backgrounds (32 tiles wide, both acts' two) keep their GPU commands instead: a tile row's pieces, in 8 groups of four
// tiles at fixed places, are written once and linked into every frame's chain again behind a drawing offset (GP0 E5h) that puts
// the row where it is this frame, and a drawing area (E3h / E4h) where the band has fewer lines than the row. One set per draw
// buffer (s_pool): the GPU may still read the last frame's while this one is linked. A row whose commands do not fit in the
// set is written into the arena as before.
#include "RSDK/Core/RetroEngine.hpp"
#include "../../../../ps1/gpu_chain_raw.hh"
#include "../../../../ps1/gpu_detect.hh"
#include "RSDK/Graphics/PS1/PS1Scene3D.hpp"

using namespace RSDK;

const RSDK::PS1OcclRows *PS1OcclNow(TileLayer *layer); // PS1Occlude.cpp (same overlay)
extern "C" volatile int32 g_ps1LineStep;     // Scene.cpp: the ripple in blocks of this many layer rows
extern "C" volatile uint32 g_ps1BankTodo;
extern "C" volatile uint32 g_ps1LayoutWrites; // Scene.cpp: tiles changed by PS1SetTile
extern "C" bool32 g_ps1OcclDeform;           // PS1Occlude.cpp (same overlay, P28): the foregrounds deform by less than a tile
#if PS1_CHECK_RIPPLE // evidence build: layers drawn here / left to the old way; kept tiles that differ from a fresh look-up
extern "C" {
volatile uint32 g_ps1RippleDraws = 0, g_ps1RippleLeft = 0, g_ps1RippleWrong = 0;
}
#define PS1_RIPPLE_COUNT(v) ((v) = (v) + 1)
#else
#define PS1_RIPPLE_COUNT(v) ((void)0)
#endif

namespace
{
// a: u | v << 8 | the CLUT on the water's bank << 16; b: the texture page | flips (0x1000 X, 0x2000 Y: GP0 E1h's own bits)
// | 0x8000 nothing to draw | bank 0's CLUT << 16
struct Cell {
    uint32 a, b;
};
#define CELL_FLIPS 0x3000
#define CELL_EMPTY 0x8000
#define COLS       24 // from one column left of the undeformed screen edge: the ripple moves a line by less than a tile
struct Row {
    int32 ty, tx;     // the layer row and the first of the COLS columns kept
    uint32 used, ani; // bit (column & 31): a piece / an animated tile there
    uint32 aniCalls;  // g_ps1AniTileCalls when the animated ones were read
};
struct Kept {
    TileLayer *layer;
    Row row[16];
    Cell cell[16][32];
};
#define LAYERS 3 // (the foregrounds)
Kept s_kept[LAYERS];
uint32 s_loads = 0xFFFFFFFF, s_writes = 0, s_drops = 0;
uint8 s_clutOf[16 * 20]; // a tile CLUT (row 240-255, X / 16 < 20) -> its index

// HCZSetup's DrawAniTiles: candles, water line, pendulums (the check build proves the list whole)
inline bool Animated(uint32 t) { return t - 386 < 4 || t - 820 < 12 || t - 857 < 16 || t - 874 < 2; }

__attribute__((optimize("O2"))) void Look(Cell *cells, Row &row, const TileLayer *layer, int32 tx, int32 n)
{
    const uint16 *chunkRow   = PS1ChunkRow(layer, (uint32)row.ty >> 2);
    const uint16 *rowSel     = ps1ChunkPool + (row.ty & 3);
    const uint16 *tileImage  = PS1TileImageTable();
    const PS1TileImage *imgs = PS1TileImages();
    for (; n > 0; --n, ++tx) {
        uint32 t         = PS1ChunkTiles(rowSel, PS1ChunkIdx(chunkRow, (uint32)tx >> 2))[tx & 3];
        const uint32 bit = 1u << (tx & 31);
        Cell &c          = cells[tx & 31];
        row.used &= ~bit, row.ani &= ~bit;
        c.a = 0, c.b = CELL_EMPTY;
        if (t == 0xFFFF)
            continue;
        if (Animated(t & 0x3FF))
            row.ani |= bit;
        uint32 img = tileImage[t & 0x3FF];
        if (img == PS1_TILE_NONE) {
            g_ps1LayerMisses = g_ps1LayerMisses + 1;
            continue;
        }
        if (t & 0xC00) { // its flipped copy, a sprite: every flip in some folders, else the X flips of the per-line rows
            const bool all = PS1TileFlipCopiesAll();
            if (all || (t & 0x400)) {
                const uint32 f = PS1TileHFlipImage((uint16)(all && (t & 0x800) ? t & 0xFFF : t & 0x3FF));
                if (f != PS1_TILE_NONE)
                    img = f, t &= all ? ~0xC00u : ~0x400u;
            }
        }
        const uint16 *w = (const uint16 *)&imgs[img]; // u8 u, v; u16 texture page, CLUT
        uint32 clut = w[2], water = 241 << 6;
        if (clut == 0xFFFF)
            clut = 240 << 6; // (an 8-bit tile: the bank's 256 entries)
        else {
            const uint32 k = ((clut >> 6) - 240) * 20 + (clut & 63), i = k < sizeof(s_clutOf) ? s_clutOf[k] : 0xFF;
            water = i < 96 ? (i & 15) | (242 + (i >> 4)) << 6 : clut; // (PS1BankTiles' places on bank 1)
        }
        c.a = w[0] | water << 16;
        c.b = w[1] | (t & 0xC00) << 2 | clut << 16;
        row.used |= bit;
    }
}

struct Emit {
    uint32_t *w, *lim, *end; // the next word; the open fragment's header + 10; the reservation's end
    uint32 page;
};
#define RESERVE 512
uint32_t s_sink[16];
void Open(Emit &e)
{
    uint32_t *b = PS1ChainSpanBegin(RESERVE);
    if (b)
        e.w = b + 1, e.lim = b + 10, e.end = b + RESERVE;
    else // the arena is full (counted by the chain): every fragment asks again
        e.w = s_sink + 1, e.lim = s_sink + 10, e.end = s_sink + 1;
}
void Close(Emit &e)
{
    uint32_t *hdr = e.lim - 10;
    if (hdr != s_sink && e.w > hdr + 1)
        PS1ChainSpanEnd(hdr, (int32)(e.w - hdr - 1), e.w);
    else
        PS1ChainSpanEnd(NULL, 0, NULL);
}
__attribute__((noinline)) void Fragment(Emit &e) // closes the open fragment, opens the next
{
    if (e.w + 15 > e.end) {
        Close(e);
        Open(e);
        return;
    }
    uint32_t *hdr = e.lim - 10;
    *hdr          = (uint32_t)(e.w - hdr - 1) << 24 | ((uintptr_t)e.w & 0xFFFFFF);
    e.lim         = e.w + 10;
    ++e.w;
}
void Quad(Emit &e, int32 x, int32 y, int32 w, int32 h, uint32 clut, uint32 tpage, int32 uL, int32 uR, int32 vT, int32 vB)
{
    if (e.w > e.lim - 4 || e.lim - 10 == s_sink)
        Fragment(e);
    if (e.lim - 10 == s_sink)
        return;
    const uint32 xl = (uint16)x, xr = (uint16)(x + w), yt = (uint32)(uint16)y << 16, yb = (uint32)(uint16)(y + h) << 16;
    uint32_t *q = e.w;
    q[0] = 0x2C808080, q[1] = yt | xl, q[2] = clut << 16 | (uint32)(uint8)vT << 8 | (uint8)uL;
    q[3] = yt | xr, q[4] = tpage << 16 | (uint32)(uint8)vT << 8 | (uint8)uR;
    q[5] = yb | xl, q[6] = (uint32)(uint8)vB << 8 | (uint8)uL;
    q[7] = yb | xr, q[8] = (uint32)(uint8)vB << 8 | (uint8)uR;
    e.w += 9, e.page = tpage;
}
// Lines [v0, v0 + h) of a flipped tile as quads (PS1Layers.cpp FlippedPiece: an edge texel off the page gets its own strip)
__attribute__((noinline)) void Flipped(Emit &e, int32 sx, int32 sy, uint32 tex, int32 v0, int32 h, uint32 flips, uint32 tpage)
{
    const int32 u = tex & 0xFF, v = (tex >> 8) & 0xFF, dv = (flips & 0x2000) ? -1 : 1;
    const uint32 clut = tex >> 16;
    int32 uL = u, uR = u + 16, vT = v + v0, w = 16, hh = h, uEdge = -1, vEdge = -1;
    if (flips & 0x1000)
        uL = u + 15, uR = u - 1;
    if (dv < 0)
        vT = v + 15 - v0;
    int32 vB = vT + h * dv;
    if (uR < 0 || uR > 255)
        w = 15, uEdge = uR = uR < 0 ? 0 : 255;
    if (vB < 0 || vB > 255)
        hh = h - 1, vEdge = vB = vB < 0 ? 0 : 255;
    if (hh > 0) {
        Quad(e, sx, sy, w, hh, clut, tpage, uL, uR, vT, vB);
        if (uEdge >= 0)
            Quad(e, sx + w, sy, 1, hh, clut, tpage, uEdge, uEdge, vT, vB);
    }
    if (vEdge >= 0) {
        const int32 vLast = vT + (h - 1) * dv;
        Quad(e, sx, sy + hh, w, 1, clut, tpage, uL, uR, vLast, vLast);
        if (uEdge >= 0)
            Quad(e, sx + w, sy + hh, 1, 1, clut, tpage, uEdge, uEdge, vLast, vLast);
    }
}

// Lines [sy, sy + h) of one X: layer row ly on the first, x at the screen's left edge
__attribute__((noinline, optimize("O2"))) void Band(Emit &e, const Cell *cells, int32 sy, int32 h, int32 x, int32 ly, bool water,
                                                    bool flipLive, int32 skip, int32 sxEnd)
{
    uint32_t *w = e.w, *lim = e.lim;
    uint32 page        = e.page;
    const uint32 v0    = ly & 15, vRow = v0 << 8, yWord = (uint32)sy << 16, size = 16 | (uint32)h << 16;
    const bool full    = h == TILE_SIZE;
    const uint32 cmd   = full ? 0x7C808080 : 0x64808080, words = full ? 3 : 4;
    const Cell *c      = &cells[((x >> 4) + skip) & 31], *cEnd = &cells[32];
    int32 sx           = (skip << 4) - (x & 15);
    uint32 xy          = yWord | (uint16)sx;
    for (;;) {
        uint32 b = c->b;
        if (!(b & CELL_EMPTY)) {
            uint32 tex = c->a + vRow, tp = b & 0xFFFF;
            if (!water)
                tex = (tex & 0xFFFF) | (b & 0xFFFF0000);
            if (__builtin_expect(b & CELL_FLIPS, 0)) {
                if (flipLive) { // a flip rectangle: from its last column / the mirrored row (PS1Layers.cpp docs/perf/43 G3)
                    tex += ((b & 0x1000) ? 15 : 0) + ((b & 0x2000) ? (15 - 2 * v0) * 256 : 0);
                    g_ps1TileFlipRects = g_ps1TileFlipRects + 1;
                    g_ps1FlipFrameUsed = true;
                }
                else {
                    e.w = w, e.lim = lim, e.page = page;
                    Flipped(e, sx, sy, tex - vRow, v0, h, b, tp & ~CELL_FLIPS);
                    w = e.w, lim = e.lim, page = e.page;
                    goto next;
                }
            }
            if (__builtin_expect(w > lim, 0)) {
                e.w = w, e.lim = lim;
                Fragment(e);
                w = e.w, lim = e.lim;
            }
            if (tp != page)
                *w++ = 0xE1000000 | tp, page = tp;
            w[0] = cmd, w[1] = xy, w[2] = tex, w[3] = size;
            w += words;
        }
    next:
        sx += TILE_SIZE;
        if (sx >= sxEnd)
            break;
        xy = yWord + sx;
        if (++c == cEnd)
            c = cells;
    }
    e.w = w, e.lim = lim, e.page = page;
}

// The row's kept tiles brought to layer row ty, columns tx0 .. tx0 + COLS - 1
__attribute__((optimize("O2"))) void Ready(Cell *cells, Row &row, const TileLayer *layer, int32 ty, int32 tx0, uint32 aniCalls)
{
    const int32 dx = tx0 - row.tx;
    if (row.ty != ty || dx <= -COLS || dx >= COLS) {
        row.ty = ty, row.tx = tx0, row.used = row.ani = 0, row.aniCalls = aniCalls;
        Look(cells, row, layer, tx0, COLS);
    }
    else {
        if (dx) {
            const int32 n = dx > 0 ? dx : -dx, gone = dx > 0 ? row.tx : tx0 + COLS;
            for (int32 k = 0; k < n; ++k) { // (the columns left behind)
                const uint32 bit = 1u << ((gone + k) & 31);
                row.used &= ~bit, row.ani &= ~bit;
            }
            row.tx = tx0;
            Look(cells, row, layer, dx > 0 ? tx0 + COLS - n : tx0, n);
        }
        if (row.aniCalls != aniCalls) {
            row.aniCalls = aniCalls;
            if (row.ani) {
                const uint32 ani = row.ani;
                for (int32 k = tx0; k < tx0 + COLS; ++k)
                    if ((ani >> (k & 31)) & 1)
                        Look(cells, row, layer, k, 1);
            }
        }
    }
#if PS1_CHECK_RIPPLE
    {
        static Cell fresh[32];
        Row fr = row;
        fr.used = fr.ani = 0;
        Look(fresh, fr, layer, tx0, COLS);
        for (int32 k = tx0; k < tx0 + COLS; ++k)
            if (fresh[k & 31].a != cells[k & 31].a || fresh[k & 31].b != cells[k & 31].b)
                PS1_RIPPLE_COUNT(g_ps1RippleWrong);
        if (fr.used != row.used || fr.ani != row.ani)
            PS1_RIPPLE_COUNT(g_ps1RippleWrong);
    }
#endif
}

// One deforming scroll info for every line (PS1Layers.cpp PS1Df): ProcessParallax's inputs for the layer about to be drawn
struct Lines {
    const int32 *a, *b; // deformationData / deformationDataW at the fill's two starts
    int32 a0, q, x0, y0; // the first line under water, the block mask, the info's X, the layer row on line 0
};
Lines s_lines;
// A background's lines (P31)
struct Back {
    const ScrollInfo *si;
    const uint8 *ls;
    const uint8 *solid; // the one-colour line table, where its runs move the held X (none: NULL)
    int32 y0, h;        // the layer row on line 0, the layer's height
    int32 hold;         // X may change only on layer rows with none of these bits
    int32 mask;         // the scroll info is the one of the row without these bits
    bool plain;         // no deformation (HCZSetup_StageLoad sets a flag only to bring the layer here)
    int32 w0, w1;       // the screen lines on HCZ2's water surface (none: 0, 0)
    int32 at, base, step, camX; // there: line `at` is on row base (16.16), each line `step` further; the camera's X
    bool above;         // the surface seen from above the water line
} s_back;
bool s_isBack = false; // the layer Take claimed last is a background
inline int32 BackRow(const Back &b, int32 i) // the layer row of line i, not wrapped on the surface
{
    if (i >= b.w0 && i < b.w1)
        return FROM_FIXED(b.base + (i - b.at) * b.step);
    int32 r = b.y0 + i;
    while (r >= b.h) r -= b.h;
    return r;
}
int32 BackX(const Back &b, int32 i, int32 row) // the X of line i (row: BackRow's)
{
    if (i >= b.w0 && i < b.w1) {
        const int32 v = b.above ? -0xC000 * (1132 - row) : (852 << 16) - 0xC000 * row;
        return (int32)(((uint32)(v / 100 + 0x10000) * (uint32)b.camX) & 0x1FFFFFF) >> 16;
    }
    const ScrollInfo &si = b.si[b.ls[row & ~b.mask]];
    int32 x              = FROM_FIXED(si.tilePos);
    if (si.deform && !b.plain) {
        const Lines &d = s_lines;
        int32 k        = i - (row & d.q);
        const int32 *t = d.a;
        if (i >= d.a0)
            t = d.b, k -= d.a0;
        x += t[k < 0 ? 0 : k];
    }
    return x & 511;
}
bool TakeBack(TileLayer *layer)
{
    const int32 l = (int32)(layer - tileLayers), h = layer->ysize << 4;
    if (l > 1 || layer->ps1Uniform || layer->xsize != 32 || layer->ysize > 80 || PS1TileStrip(l) || !PS1TileImageTable()
        || PS1TileClutCount() > 80) {
        PS1_RIPPLE_COUNT(g_ps1RippleLeft);
        return false;
    }
    int32 y0 = FROM_FIXED((int32)((layer->scrollPos + (layer->parallaxFactor * currentScreen->position.y << 8)) & 0xFFFF0000)) % h;
    if (y0 < 0)
        y0 += h;
    const int32 st = ps1LayerStep[l], above = currentScreen->waterDrawPos, step = st ? st : g_ps1LineStep > 1 ? g_ps1LineStep : 1;
    Back &b = s_back;
    b.si = layer->scrollInfo, b.ls = layer->lineScroll, b.y0 = y0, b.h = h, b.w0 = b.w1 = 0;
    b.plain = !layer->scanlineCallback;
    b.hold  = b.plain ? step - 1 : st ? st - 1 : 0;
    b.mask  = b.plain ? step - 1 : 0;
    b.solid = !b.plain && b.hold ? PS1TileSolidLines(l, h) : NULL;
    Lines &d = s_lines;
    d.a0 = above > 0 ? above : 0, d.q = step - 1;
    int32 r = y0 + d.a0;
    while (r >= h) r -= h;
    d.a = &layer->deformationData[(y0 + (uint16)layer->deformationOffset) & 0x1FF];
    d.b = &layer->deformationDataW[(r + (uint16)layer->deformationOffsetW) & 0x1FF];
    return s_isBack = true;
}

inline int32 LineX(const Lines *d, int32 i) // PS1Layers.cpp PS1DfX, with no wrap (Take)
{
    int32 k = i - ((d->y0 + i) & d->q);
    const int32 *t = d->a;
    if (i >= d->a0)
        t = d->b, k -= d->a0;
    return d->x0 + t[k < 0 ? 0 : k];
}

// ProcessParallax, a layer whose lines were not simpler: true = ours. The kept window must lie inside the layer (else, at its
// very edges, PS1ScanBands draws it as before)
bool Take(TileLayer *layer)
{
    if (layer->lineScroll)
        return TakeBack(layer);
    s_isBack      = false;
    const int32 l = (int32)(layer - tileLayers), w = layer->xsize << 4, h = layer->ysize << 4;
    if (layer->ps1Uniform || layer->ps1Direct || layer->ps1LineScrollOne >= layer->scrollInfoCount || !g_ps1OcclDeform || h > 0x7FFF
        || PS1TileSolidLines(l, h) || PS1TileStrip(l) || !PS1TileImageTable() || PS1TileClutCount() > 80)
        return false;
    const int32 x0 = FROM_FIXED(layer->scrollInfo[layer->ps1LineScrollOne].tilePos);
    int32 y0       = FROM_FIXED((int32)((layer->scrollPos + (layer->parallaxFactor * currentScreen->position.y << 8)) & 0xFFFF0000)) % h;
    if (y0 < 0)
        y0 += h;
    if (x0 < 16 || x0 + (COLS << 4) > w || y0 + currentScreen->size.y > h) {
        PS1_RIPPLE_COUNT(g_ps1RippleLeft);
        return false;
    }
    Lines &d       = s_lines;
    const int32 st = ps1LayerStep[l], above = currentScreen->waterDrawPos;
    d.a0 = above > 0 ? above : 0;
    d.q  = (st ? st : (g_ps1LineStep > 1 ? g_ps1LineStep : 1)) - 1;
    d.x0 = x0, d.y0 = y0;
    int32 r = y0 + d.a0;
    while (r >= h)
        r -= h;
    d.a = &layer->deformationData[(y0 + (uint16)layer->deformationOffset) & 0x1FF];
    d.b = &layer->deformationDataW[(r + (uint16)layer->deformationOffsetW) & 0x1FF];
    return true;
}

// PS1Layers.cpp PS1OcclTrim: the band's first `skip` pieces and those from screen x `sxEnd` on are hidden by opaque foreground
// cells; false: all are
bool Trim(const PS1OcclRows *oc, int32 sy, int32 h, int32 x, int32 &skip, int32 &sxEnd)
{
    const int32 sx0 = -(x & 15), a = sx0 + oc->fx + TILE_SIZE, n = (320 - sx0 + 15) >> 4;
    uint32 m = oc->row[(sy + oc->fy) >> 4] & oc->row[(sy + h - 1 + oc->fy) >> 4];
    if (a & 15)
        m &= m >> 1;
    uint32 vis = ~(m >> (a >> 4)) & ((1u << n) - 1);
    if (!vis)
        return false;
    int32 k = 0, e = n;
    while (!(vis & 1)) vis >>= 1, ++k;
    for (uint32 top = 1u << (n - 1 - k); !(vis & top); top >>= 1) --e;
    skip = k, sxEnd = sx0 + (e << 4);
    return true;
}

// P31: the backgrounds' kept commands
#define GROUPS 8 // of four tiles: 64 pixels
struct Group {
    uint16 at, end, room; // in the pool: its first header, its last one, the words it may use (0: none yet)
};
struct Strip { // a tile row of a background on one palette bank (its nth band of a frame: a node can be linked once)
    uint32 aniCalls;             // g_ps1AniTileCalls when its groups were written
    uint8 built, ani, some, cut; // bit k: group k is written / shows an animated tile / draws something / is linked to a frame's node
    Group g[GROUPS];
};
#define POOL_WORDS 5632
#define STRIPS     72
#define BANDS      4 // of one row and bank with their own X
struct Pool {
    uint32_t w[POOL_WORDS];
    Strip strip[STRIPS];
    uint8 of[2][80][2][BANDS]; // layer, tile row, bank, nth band -> its strip + 1
    uint32 loads, writes, drops;
    int32 top, strips, age; // words used, strips used, frames since the last emptying
    bool full;              // something did not fit
};
Pool s_pool[2];
int32 s_poolLast = -1;

inline uint32 Link(const uint32_t *p) { return (uintptr_t)p & 0xFFFFFF; }

// Group k of a tile row as commands at t, for a drawing offset at the row's top left; returns its words
int32 GroupWords(uint32_t *t, int32 max, const TileLayer *layer, int32 ty, bool water, int32 k, uint32 &ani)
{
    Cell cells[32];
    Row row;
    row.ty = ty, row.used = row.ani = 0;
    Look(cells, row, layer, k << 2, 4);
    ani = row.ani;
    Emit e;
    e.w = t + 1, e.lim = t + 10, e.end = t + max, e.page = 0xFFFFFFFF;
    if (row.used)
        Band(e, cells, 0, TILE_SIZE, 0, ty << 4, water, PS1FlipRectsLive(), k << 2, (k + 1) << 6);
    uint32_t *hdr = e.lim - 10;
    *hdr          = (uint32_t)(e.w - hdr - 1) << 24;
    return (int32)(e.w - t);
}

__attribute__((noinline)) bool Build(Pool &p, Strip &s, const TileLayer *layer, int32 ty, bool water, int32 k)
{
    static uint32_t t[192]; // (four tiles of four quads each at most)
    const uint32 bit = 1u << k;
    uint32 ani;
    const int32 n = GroupWords(t, 192, layer, ty, water, k, ani);
    Group &g      = s.g[k];
    if (g.room < n) {
        if (p.top + n > POOL_WORDS) {
            p.full = true;
            return false;
        }
        g.at = (uint16)p.top, g.room = (uint16)n, p.top += n;
    }
    uint32_t *d = &p.w[g.at];
    int32 i     = 0;
    for (;;) {
        const int32 c = t[i] >> 24;
        for (int32 j = 1; j <= c; ++j) d[i + j] = t[i + j];
        if (i + c + 1 >= n)
            break;
        d[i] = (uint32_t)c << 24 | Link(&d[i + c + 1]);
        i += c + 1;
    }
    d[i]  = t[i] & 0xFF000000;
    g.end = (uint16)(g.at + i);
    s.built |= bit;
    if (ani)
        s.ani |= bit;
    if (n > 1)
        s.some |= bit;
    else
        s.some &= ~bit;
    if (k < GROUPS - 1 && (s.built & (bit << 1)))
        d[i] |= Link(&p.w[s.g[k + 1].at]);
    if (k && (s.built & (bit >> 1))) {
        uint32_t *l = &p.w[s.g[k - 1].end];
        *l          = (*l & 0xFF000000) | Link(d);
    }
    return true;
}

struct Place { // where the GPU's drawing offset and area are
    uint32 by; // the draw buffer's first line
    bool moved, clipped;
};
void PlaceBack(Emit &e, Place &pl) // the offset and the area as every other drawer expects them
{
    if (!pl.moved || e.lim - 10 == s_sink)
        return;
    if (e.w > e.lim)
        Fragment(e);
    if (e.lim - 10 == s_sink)
        return;
    if (pl.clipped)
        *e.w++ = 0xE3000000 | pl.by << 10, *e.w++ = 0xE4000000 | 319 | (pl.by + 239) << 10;
    *e.w++   = 0xE5000000 | pl.by << 11;
    pl.moved = pl.clipped = false;
}

// Groups a .. b of a strip, their row's top left at screen (x, y); lines [cy, cy + h) of the screen when `clip`
__attribute__((optimize("O2"))) void Put(Emit &e, Place &pl, uint32_t *words, Strip &s, int32 a, int32 b, int32 x, int32 y, bool clip,
                                         int32 cy, int32 h)
{
    if (!(s.some & ((2u << b) - (1u << a))))
        return;
    if (e.lim - 10 == s_sink || e.w + 32 > e.end) { // (a new span; the one before must end with a command)
        if (e.lim - 10 != s_sink && e.w == e.lim - 9)
            *e.w++ = 0xE5000000 | pl.by << 11;
        Close(e);
        Open(e);
        if (e.lim - 10 == s_sink)
            return;
    }
    if (e.w > e.lim)
        Fragment(e);
    uint32_t *w = e.w, *hdr = e.lim - 10;
    if (clip)
        *w++ = 0xE3000000 | (pl.by + cy) << 10, *w++ = 0xE4000000 | 319 | (pl.by + cy + h - 1) << 10;
    else if (pl.clipped)
        *w++ = 0xE3000000 | pl.by << 10, *w++ = 0xE4000000 | 319 | (pl.by + 239) << 10;
    *w++       = 0xE5000000 | (x & 0x7FF) | ((pl.by + y) & 0x7FF) << 11;
    pl.clipped = clip, pl.moved = true;
    *hdr           = (uint32_t)(w - hdr - 1) << 24 | Link(&words[s.g[a].at]);
    uint32_t *last = &words[s.g[b].end];
    *last          = (*last & 0xFF000000) | Link(w);
    e.lim = w + 10, e.w = w + 1, e.page = 0xFFFFFFFF;
}

// Lines [cy, cy + h) with layer X x, inside tile row ty, from its line v0 on; screen columns [s0, s1). False: no room
__attribute__((optimize("O2"))) bool Keep(Emit &e, Place &pl, Pool &p, const TileLayer *layer, int32 ty, bool water, int32 nth, int32 cy,
                                            int32 h, int32 v0, int32 x, int32 s0, int32 s1)
{
    if (nth >= BANDS)
        return false;
    uint8 &of = p.of[layer - tileLayers][ty][water][nth];
    if (!of) {
        if (p.strips == STRIPS) {
            p.full = true;
            return false;
        }
        memset(&p.strip[p.strips], 0, sizeof(Strip));
        of = (uint8)++p.strips;
    }
    Strip &s = p.strip[of - 1];
    if (s.aniCalls != g_ps1AniTileCalls)
        s.aniCalls = g_ps1AniTileCalls, s.built &= ~s.ani, s.ani = 0;
    const int32 a = (x + s0) >> 6, b = (x + s1 - 1) >> 6; // (columns 512 on: the layer again)
    uint32 need = (2u << b) - (1u << a);
    need        = (need | need >> 8) & 0xFF;
    if (need & ~s.built)
        for (int32 k = 0; k < GROUPS; ++k)
            if (((need & ~s.built) >> k) & 1)
                if (!Build(p, s, layer, ty, water, k))
                    return false;
#if PS1_CHECK_RIPPLE // every kept command against a fresh one
    for (int32 k = 0; k < GROUPS; ++k)
        if ((need >> k) & 1) {
            static uint32_t t[192];
            uint32 ani;
            const int32 n     = GroupWords(t, 192, layer, ty, water, k, ani);
            const uint32_t *d = &p.w[s.g[k].at];
            for (int32 i = 0; i < n;) {
                const int32 c = t[i] >> 24;
                if ((d[i] >> 24) != (uint32)c)
                    PS1_RIPPLE_COUNT(g_ps1RippleWrong);
                for (int32 j = 1; j <= c; ++j)
                    if (d[i + j] != t[i + j])
                        PS1_RIPPLE_COUNT(g_ps1RippleWrong);
                i += c + 1;
            }
        }
#endif
    // the groups that end a part are linked to this frame's next node, the others to the group after them
    const bool two   = b >= GROUPS;
    const uint32 cut = two ? 1u << (GROUPS - 1) | 1u << (b - GROUPS) : 1u << b;
    uint32 back      = s.cut & ~cut;
    for (int32 k = 0; back; ++k, back >>= 1)
        if ((back & 1) && k < GROUPS - 1 && ((s.built >> k) & 3) == 3) {
            uint32_t *l = &p.w[s.g[k].end];
            *l          = (*l & 0xFF000000) | Link(&p.w[s.g[k + 1].at]);
        }
    s.cut = (uint8)cut;
    // (lines cut off by the screen's own edges need no area)
    const bool clip = (v0 && cy) || (v0 + h < TILE_SIZE && cy + h < 240);
    if (a < GROUPS)
        Put(e, pl, p.w, s, a, two ? GROUPS - 1 : b, -x, cy - v0, clip, cy, h);
    if (two)
        Put(e, pl, p.w, s, a < GROUPS ? 0 : a - GROUPS, b - GROUPS, 512 - x, cy - v0, clip, cy, h);
    return true;
}

// Act 2's water surface: the tile rows drawn line by line, looked up once (Draw forgets them with the foregrounds' tiles)
#define SURFACE_ROW  64
#define SURFACE_ROWS 14
Cell s_surface[SURFACE_ROWS][32];
Row s_surfaceRow[SURFACE_ROWS];

// A background's lines [y1, y2): PS1ScanBands' bands (one X, rows one after the other, one tile row, one bank)
__attribute__((optimize("O2"))) void DrawBack(TileLayer *layer, const PS1OcclRows *oc, int32 y1, int32 y2, int32 split)
{
    const Back &b       = s_back;
    const bool flipLive = PS1FlipRectsLive(), whole = !y1 && y2 == 240;
    Place pl            = { (uint32)PS1ChainBufferY(), false, false };
    const int32 which   = pl.by != 0;
    Pool &p             = s_pool[which];
    // Once a frame (the buffer changes with every one): the commands that did not fit get room, at most every 32nd frame
    const bool fresh = s_poolLast != which;
    s_poolLast       = which;
    if (fresh)
        ++p.age;
    if (p.loads != g_ps1TileLoads || p.writes != g_ps1LayoutWrites || p.drops != g_ps1HFlipDrops || (fresh && p.full && p.age > 16)) {
        p.loads = g_ps1TileLoads, p.writes = g_ps1LayoutWrites, p.drops = g_ps1HFlipDrops;
        p.top = p.strips = p.age = 0, p.full = false;
        memset(p.of, 0, sizeof(p.of));
    }
    if (flipLive)
        g_ps1FlipFrameUsed = true;
    Cell spare[32]; // tiles looked up for the bands written the old way
    Row spareRow;
    spareRow.ty  = -1;
    int32 lastTy = -1, nth = 0;
    bool lastWater = false;
    Emit e;
    Open(e);
    e.page    = 0xFFFFFFFF;
    int32 cut = y1; // the line after the last one-colour run
    for (int32 cy = y1; cy < y2;) {
        const int32 r0 = BackRow(b, cy), x = BackX(b, cy, r0), ly = r0 % b.h;
        int32 end = cy + TILE_SIZE - (ly & 15), n = cy + 1;
        if (end > y2)
            end = y2;
        if (cy < split && split < end)
            end = split;
        const bool plain = end <= b.w0 || cy >= b.w1; // no line on the water's surface: the rows are consecutive
        for (; n < end; ++n) {
            const int32 r = ly + (n - cy);
            if (plain) {
                n += -r & b.hold; // (the next row where X may change)
                if (n >= end) {
                    n = end;
                    break;
                }
            }
            else if (BackRow(b, n) != r)
                break;
            const int32 rn = ly + (n - cy);
            if (!(rn & b.hold) && BackX(b, n, rn) != x)
                break;
        }
        // PS1ScanBands draws a run of one-colour lines at least as long as the band apart, and the band after it starts with
        // its own first line's X, inside a block of held X too
        if (b.solid && cy >= cut && b.solid[ly]) {
            const int32 lim = cy < split && split < y2 ? split : y2;
            int32 k         = cy + 1;
            while (k < lim && b.solid[BackRow(b, k) % b.h] == b.solid[ly]) ++k;
            if (k >= n)
                cut = k;
        }
        if (cy < cut && cut < n)
            n = cut;
        int32 skip = 0, sxEnd = 320;
        if (!oc || Trim(oc, cy, n - cy, x, skip, sxEnd)) {
            const int32 ty = ly >> 4, h = n - cy;
            const bool water = cy >= split;
            if (ty != lastTy || water != lastWater)
                lastTy = ty, lastWater = water, nth = 0;
            const int32 s0 = skip ? (skip << 4) - (x & 15) : 0, s1 = sxEnd < 320 ? sxEnd : 320;
            // (one line the old way: PCSX-Redux draws nothing in a drawing area one line high)
            if (!plain || !whole || h == 1 || !Keep(e, pl, p, layer, ty, water, nth++, cy, h, ly & 15, x, s0, s1)) {
                PlaceBack(e, pl);
                const uint32 k = (uint32)(ty - SURFACE_ROW);
                const bool sf  = layer == &tileLayers[1] && k < SURFACE_ROWS; // (act 2's Background 2 only)
                Cell *cells    = sf ? s_surface[k] : spare;
                Row &row       = sf ? s_surfaceRow[k] : spareRow;
                if (row.ty != ty || (sf && row.ani && row.aniCalls != g_ps1AniTileCalls)) {
                    row.ty = ty, row.used = row.ani = 0, row.aniCalls = g_ps1AniTileCalls;
                    Look(cells, row, layer, 0, 32);
                }
                if (row.used)
                    Band(e, cells, cy, h, x, ly, water, flipLive, skip, sxEnd);
            }
        }
        cy = n;
    }
    PlaceBack(e, pl);
    Close(e);
}

__attribute__((optimize("O2"))) void Draw(TileLayer *layer, bool)
{
    const Lines *d        = &s_lines;
    const PS1OcclRows *oc = PS1OcclNow(layer);
    const int32 y1 = currentScreen->clipBound_Y1, y2 = currentScreen->clipBound_Y2, tx0 = (d->x0 >> 4) - 1;
    const int32 clutCount = PS1TileClutCount();
    if (y1 >= y2)
        return;
    int32 split = y1; // the first line on the water's bank: bank 0 above it, bank 1 from it on
    while (split < y2 && !gfxLineBuffer[split]) ++split;
#if PS1_CHECK_RIPPLE
    for (int32 y = split; y < y2; ++y)
        if (gfxLineBuffer[y] != 1) {
            g_ps1BankTodo = g_ps1BankTodo + 1;
            break;
        }
#endif
    if (s_loads != g_ps1TileLoads || s_writes != g_ps1LayoutWrites || s_drops != g_ps1HFlipDrops) {
        if (s_loads != g_ps1TileLoads) {
            const PS1TileClut *cl = PS1TileCluts();
            memset(s_clutOf, 0xFF, sizeof(s_clutOf));
            for (int32 i = 0; i < clutCount; ++i)
                if (cl[i].y >= 240 && cl[i].y < 256 && cl[i].x < 320)
                    s_clutOf[(cl[i].y - 240) * 20 + (cl[i].x >> 4)] = (uint8)i;
        }
        s_loads = g_ps1TileLoads, s_writes = g_ps1LayoutWrites, s_drops = g_ps1HFlipDrops;
        for (int32 k = 0; k < LAYERS; ++k) s_kept[k].layer = NULL;
        for (int32 k = 0; k < SURFACE_ROWS; ++k) s_surfaceRow[k].ty = -1;
    }
    if (s_isBack) {
        PS1_RIPPLE_COUNT(g_ps1RippleDraws);
        DrawBack(layer, oc, y1, y2, split);
        return;
    }
    Kept *kept = s_kept;
    while (kept->layer && kept->layer != layer && kept < &s_kept[LAYERS - 1]) ++kept;
    if (kept->layer != layer) {
        kept->layer = layer;
        for (int32 r = 0; r < 16; ++r) kept->row[r].ty = -1;
    }
    PS1_RIPPLE_COUNT(g_ps1RippleDraws);
    const uint32 aniCalls = g_ps1AniTileCalls;
    const bool flipLive   = PS1FlipRectsLive();
    Emit e;
    Open(e);
    e.page = 0xFFFFFFFF;
    for (int32 cy = y1; cy < y2;) {
        const int32 ly = d->y0 + cy, ty = ly >> 4;
        int32 rowEnd   = cy + TILE_SIZE - (ly & 15);
        if (rowEnd > y2)
            rowEnd = y2;
        Row &row    = kept->row[ty & 15];
        Cell *cells = kept->cell[ty & 15];
        bool ready  = false;
        while (cy < rowEnd) {
            // the lines from cy with one X and one bank: X may change only where a block of q + 1 layer rows starts or at the
            // water line
            const int32 x = LineX(d, cy), stop = cy < split && split < rowEnd ? split : rowEnd;
            int32 next    = cy;
            do {
                int32 n = next + d->q + 1 - ((d->y0 + next) & d->q);
                if (d->a0 > next && d->a0 < n)
                    n = d->a0;
                next = n < stop ? n : stop;
            } while (next < stop && LineX(d, next) == x);
            int32 skip = 0, sxEnd = 320;
            if (!oc || Trim(oc, cy, next - cy, x, skip, sxEnd)) {
                if (!ready) {
                    Ready(cells, row, layer, ty, tx0, aniCalls);
                    ready = true;
                }
                if (!row.used)
                    next = rowEnd;
                else
                    Band(e, cells, cy, next - cy, x, d->y0 + cy, cy >= split, flipLive, skip, sxEnd);
            }
            cy = next;
        }
    }
    Close(e);
}
} // namespace

// HCZSetup_Scanline_WaterLine's numbers, after its ProcessParallax and clamps: false = the layer is not ours, fill the lines
extern "C" bool32 PS1RippleWater(int32 screenY, int32 waterLevel, int32 height, int32 cameraX)
{
    if (tileLayers[1].ps1Direct != 2)
        return false;
    Back &b = s_back;
    b.above = screenY < waterLevel, b.at = screenY, b.step = height, b.camX = cameraX;
    if (b.above)
        b.base = 1036 << 16, b.w0 = screenY, b.w1 = waterLevel;
    else
        b.base = 1232 << 16, b.w0 = waterLevel + 1, b.w1 = screenY + 1;
#if PS1_DEBUG_BIGRAM // (the 8 MB evidence link keeps the lines too: layer_reference)
    return false;
#else
    return true;
#endif
}

extern "C" void PS1RippleLink()
{
#if PS1_NO_RIPPLE // (test switch)
    return;
#endif
    g_ps1S3DOps.skyTake = Take;
    g_ps1S3DOps.skyDraw = Draw;
}
