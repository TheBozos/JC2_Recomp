// Calling the game's own code from a native override, whole.
//
// An override calls a generated function as the game would, on the thread's context, and that call may come back before the
// function's end: an event due (a vblank, a time slice's end) makes guest code leave at any checkpoint, its pc, stack
// pointer and saved registers mid-function, for the dispatcher to go on from there once the override has returned
// (BozoEngine docs/specs/kernel.md, 3b). An override that only returns after the call is right as it is. One that goes on
// (reads what the call wrote, sets registers, returns by itself) must not do it on such a context: the numbers' drawer did,
// and every number drawn could leave the game's stack 224 bytes short with a wrong return address (0.2.0's random crashes).
#pragma once
#include "bozo/port.h"
#include <cstdio>
#include <cstdlib>

namespace jc2
{
    // Runs the function to its return on a context of its own, which no event stops, then gives its registers to the
    // thread's. Only for code that never blocks (no semaphore wait, no polling of an interrupt's work).
    inline void callWhole(uint32_t address, uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        R5900Context own = *ctx;
        own.cycleLimit = ~0ull;
        rt->functions.generated(address)(ram, &own, rt);
        // JC2_TRACE_CALLS=1: the calls an event was due in (each one left in the middle, before callWhole).
        if (static const bool trace = std::getenv("JC2_TRACE_CALLS") != nullptr; trace && own.cycles >= ctx->cycleLimit)
            std::fprintf(stderr, "[jc2:call] 0x%x: an event due inside (cycle %llu, limit %llu)\n", address,
                         (unsigned long long)own.cycles, (unsigned long long)ctx->cycleLimit);
        // The scheduling words stay the thread's, but for the time the call took.
        own.cycleLimit = ctx->cycleLimit;
        own.leaving = ctx->leaving;
        own.outcall = ctx->outcall;
        *ctx = own;
    }
}
