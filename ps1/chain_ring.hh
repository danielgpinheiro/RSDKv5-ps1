/*
 * The frame command arena as a ring (docs/perf/82): each frame starts writing where the last one ended and wraps once to
 * the start of the block, so the CPU waits for the GPU only when it catches up with words the DMA has not read yet.
 * No psyqo types here: ps1/gpu_chain.cpp and the PC test (tests/host/test_mania_chain_ring.py) compile the same code.
 *
 * psyqo's flip waits for the chain before the one it sends, so at most one frame is in flight: the last one. Its words
 * are protected as a whole until its DMA is over (order in memory is not order of sending: PS1ChainSplice, ordering
 * tables). The includer supplies PS1ChainDmaBusy() and PS1ChainDmaWait() (returns once the DMA is over).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

bool PS1ChainDmaBusy();
void PS1ChainDmaWait();
#ifndef PS1_RING_RELEASED // (make CHAINCRC=1, the PC test) the last frame's words are about to become free
#define PS1_RING_RELEASED()
#endif

struct PS1ChainRing {
    uint32_t *cur, *end;           // next free word; the limit of the words free now (both null: no arena)
    uint32_t *base, *top;          // the block
    uint32_t *start;               // this frame's first word
    uint32_t *piece;               // first word of the contiguous part `cur` is in
    uint32_t *busyStart;           // the last frame's first word
    uint32_t *extra;               // the lent block (null: none)
    uint32_t extraWords;
    uint32_t closed;               // words of this frame's parts before `piece`
    bool wrapped, inExtra;         // this frame
    bool inFlight;                 // the last frame's words may still be read
    bool busyWrapped;              // the last frame wrapped
    bool whole;                    // this frame takes the block from its start, once the last frame's DMA is over

    void clear() { cur = end = base = top = start = piece = busyStart = nullptr, closed = 0, wrapped = inExtra = inFlight = whole = false; }

    // An empty ring over mem: nothing in flight reads it
    void reset(uint32_t *mem, uint32_t words) {
        clear();
        cur = start = piece = busyStart = base = mem;
        end = top = mem + words;
        busyWrapped = false;
    }

    uint32_t used() const { return closed + (uint32_t)(cur - piece); }
    bool wrote() const { return wrapped || inExtra || cur != start; }

    // The next frame. A last frame of more than `big` words, or one that used the extra block: the whole block again, after its DMA (two such frames can't
    // share it, and a frame near the block's size must not lose the words a wrap skips)
    void next(uint32_t big) {
        if (inFlight)
            PS1_RING_RELEASED(); // (the flip waited for it)
        whole = inExtra || used() > big;
        busyStart = start, busyWrapped = wrapped;
        inFlight = true; // (asked of the DMA only when a limit is met)
        wrapped = inExtra = false;
        closed = 0;
        cur = start = piece = whole ? base : cur;
        setEnd();
    }

    void setEnd() {
        if (inFlight)
            end = whole ? base : (wrapped || busyWrapped) ? busyStart : top;
        else
            end = wrapped ? start : top;
    }

    // The last frame's DMA is over: its words are free
    void idle() {
        if (inFlight) {
            PS1_RING_RELEASED();
            inFlight = false;
            if (!inExtra)
                setEnd();
        }
    }

    bool room(size_t words) { return __builtin_expect(cur + words <= end, 1) || more(words); }

    // The limit is met: move it on (false: the frame is full)
    __attribute__((noinline)) bool more(size_t words) {
        if (!base || inExtra)
            return false;
        for (;;) {
            if (inFlight && !PS1ChainDmaBusy())
                idle();
            if (cur + words <= end)
                return true;
            if (inFlight && (whole || wrapped || busyWrapped)) // the last frame's words
                PS1ChainDmaWait();
            else if (!wrapped && start != base) {
                closed += (uint32_t)(cur - piece);
                cur = piece = base;
                wrapped = true;
                setEnd();
            }
            else
                break;
        }
        if (!extra || words > extraWords)
            return false;
        // (its last words were sent two frames ago or more: a frame after one that used it waited for the DMA first)
        closed += (uint32_t)(cur - piece);
        cur = piece = extra, end = extra + extraWords;
        inExtra = true;
        return true;
    }
};
