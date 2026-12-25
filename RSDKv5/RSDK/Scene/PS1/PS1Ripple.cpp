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
#define LAYERS 3 // (Background 2 ripples too, HCZ1)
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

extern "C" void PS1RippleLink()
{
#if PS1_NO_RIPPLE // (test switch)
    return;
#endif
    g_ps1S3DOps.skyTake = Take;
    g_ps1S3DOps.skyDraw = Draw;
}
