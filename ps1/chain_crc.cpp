// docs/perf/80 (test switch `make CHAINCRC=1`, never in `make dist`): a hash of every frame's GPU command words, for
// exact A/B proofs of a renderer change over a whole run (a boss recipe, an act sweep), not one frame's dump
// (tools/play/chain_ab.sh). PS1RenderEndFrame calls PS1ChainCrcFrame after PS1ChainEnd, when the frame's chain is
// complete: it walks psyqo's list as sendChain() will send it (the walk of tools/play/gpu_cost.py: links left out, the
// tail node's count from m_chainTailCount, the oversized flags), so two builds whose nodes sit at other addresses hash
// the same when the GPU receives the same words. FNV-1a 32 over the payload words.
// g_ps1ChainCrc[f & 255] = frame f's hash (f = g_ps1PerfFrames), g_ps1ChainCrcWords the same for its word count; every
// 256 frames ps1ChainCrcFull() is called (a GDB breakpoint dumps the ring there: tools/play/chain_crc.gdb).
// docs/perf/82: PS1ChainCrcReleased (ps1/chain_ring.hh PS1_RING_RELEASED) hashes a sent frame again once its DMA is over,
// before any of its words are reused: a difference is a frame overwritten while the GPU could still read it
// (g_ps1ChainCrcTorn, which must stay 0; only a slow GPU, DuckStation's, leaves it a chance to show).
// psyqo's chain fields are private: this test-only file opens them.
#define private public
#include <psyqo/gpu.hh>
#undef private

#include <stdint.h>

extern psyqo::GPU *g_ps1GPU;
extern volatile uint32_t g_ps1PerfFrames;

volatile uint32_t g_ps1ChainCrc[256]      = {};
volatile uint32_t g_ps1ChainCrcWords[256] = {};
volatile uint32_t g_ps1ChainCrcAll        = 2166136261u; // every frame's hash folded in, frame by frame
volatile uint32_t g_ps1ChainCrcFrames     = 0;           // frames hashed

volatile uint32_t g_ps1ChainCrcTorn     = 0; // frames whose words changed between the flip and the end of their DMA
volatile uint32_t g_ps1ChainCrcTornAt   = 0; // the first one
volatile uint32_t g_ps1ChainCrcRechecks = 0;

namespace {
struct Sent {
    uintptr_t *head;
    bool over;
    uint32_t hash, frame;
};
Sent s_sent[2]; // the frames not hashed again yet, oldest first
int s_sentCount = 0;

// as the DMA sees a sent chain: the last node's link is 0xFFFFFF (sendChain writes it)
uint32_t hashSent(const Sent &s) {
    uint32_t h = 2166136261u;
    uintptr_t *node = s.head;
    bool over = s.over;
    for (unsigned guard = 0; node && guard < 200000; guard++) {
        uint32_t hd = *node, cnt = hd >> 24, nxt = hd & 0xFFFFFF;
        if (over)
            cnt <<= 4;
        for (uint32_t i = 1; i <= cnt; i++)
            h = (h ^ node[i]) * 16777619u;
        if (nxt == 0xFFFFFF)
            break;
        over = (nxt & 0x800000) && (nxt & 1);
        node = reinterpret_cast<uintptr_t *>(0x80000000u | (nxt & 0x7FFFFC));
    }
    return h;
}
} // namespace

void PS1ChainCrcReleased(bool all) {
    while (s_sentCount) {
        g_ps1ChainCrcRechecks = g_ps1ChainCrcRechecks + 1;
        if (s_sent[0].head && hashSent(s_sent[0]) != s_sent[0].hash) {
            if (!g_ps1ChainCrcTorn)
                g_ps1ChainCrcTornAt = s_sent[0].frame;
            g_ps1ChainCrcTorn = g_ps1ChainCrcTorn + 1;
        }
        s_sent[0] = s_sent[1];
        --s_sentCount;
        if (!all)
            break;
    }
}

extern "C" __attribute__((noinline)) void ps1ChainCrcFull() { __asm__ volatile(""); }

void PS1ChainCrcFrame() {
    psyqo::GPU &g = *g_ps1GPU;
    uint32_t h = 2166136261u, n = 0;
    uintptr_t *node = g.m_chainHead;
    bool over = g.m_chainHeadOversized;
    for (unsigned guard = 0; node && guard < 200000; guard++) {
        uint32_t hd = *node;
        bool last = node == g.m_chainTail;
        uint32_t cnt = last ? (uint32_t)(g.m_chainTailCount >> 24) : hd >> 24;
        if (over)
            cnt <<= 4;
        for (uint32_t i = 1; i <= cnt; i++)
            h = (h ^ node[i]) * 16777619u;
        n += cnt;
        uint32_t nxt = hd & 0xFFFFFF;
        if (last || nxt == 0xFFFFFF)
            break;
        over = (nxt & 0x800000) && (nxt & 1);
        node = reinterpret_cast<uintptr_t *>(0x80000000u | (nxt & 0x7FFFFC));
    }
    uint32_t f = g_ps1PerfFrames;
    g_ps1ChainCrc[f & 255]      = h;
    g_ps1ChainCrcWords[f & 255] = n;
    g_ps1ChainCrcAll            = (g_ps1ChainCrcAll ^ h) * 16777619u;
    g_ps1ChainCrcFrames         = g_ps1ChainCrcFrames + 1;
    if (s_sentCount == 2) // (never: the older one's words were released before this frame ended)
        PS1ChainCrcReleased(false);
    s_sent[s_sentCount++] = Sent{g.m_chainHead, g.m_chainHeadOversized, h, f};
    if ((f & 255) == 255)
        ps1ChainCrcFull();
}
