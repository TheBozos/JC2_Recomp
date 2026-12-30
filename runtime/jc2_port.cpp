// Jade Cocoon 2's native port boundary on BozoEngine: the game's own functions answered natively, by guest address.
// No hardware execution and no interpreter fallback: what is not answered here or by BozoEngine's libraries stops the run.
#include "bozo/ee/dispatcher.h"
#include "bozo/ee/kernel.h"
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include "jc2_functions.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <array>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>

namespace jc2
{
    void notifyFrame();
    void drawFrameEnd();
    void debugFrameWait(uint8_t *ram, R5900Context *ctx, Runtime *rt);

    // The frame wait. JC2's flip (0x15A150) counts its frames (0x6D6190) and waits in 0x15B400(target, &late) until the
    // vblank handler's counter (0x6D61AC) reaches the frame count: it sets the wake flag (0x6D61A4) and sleeps
    // (SleepThread); the vblank handler (0x15B360) wakes it. A late frame sets the counter back to target - 1 and counts
    // itself (0x6D61B0). While the main thread sleeps, the game's lower threads run: the movie player (0x1533C0), the
    // loader. So the game's own wait runs; the frame ends at its entry (published, paced, the modules' frame listeners).
    // The wait returns the CSR FIELD bit, read at 0x15B4B0: answered natively (fieldRead), no GS.
    constexpr uint32_t kFrameWait = 0x0015B400u;
    constexpr uint32_t kFieldRead = 0x0015B4B0u; // native site: ld v0, 0x12001000

    void frameWait(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        debugFrameWait(ram, ctx, rt);
        drawFrameEnd();
        bozo::port::frameEnd(rt, ctx);
        notifyFrame();
        jc2_func_0x15b400(ram, ctx, rt);
    }

    // The game's reads of hardware state with no hardware behind them, answered inline.
    bool nativeInstruction(uint8_t *, R5900Context *ctx, Runtime *rt, uint32_t pc)
    {
        if (pc == kFieldRead)
        {
            // GS CSR as the wait reads it: only FIELD (bit 13), the parity of the vblanks started.
            ctx->r[2].ud[0] = (bozo::port::vblankCount(rt) & 1u) << 13;
            return true;
        }
        return false;
    }

    // libipu's sceIpuInit (0x119868: stops the IPU's DMA, resets the IPU and waits for it): the game calls it once at
    // start (0x2B03F8), before its movies. There is no IPU: libmpeg is native (BozoEngine's FFmpeg decoder), so there
    // is nothing to reset.
    constexpr uint32_t kIpuInit = 0x00119868u;

    void ipuInit(uint8_t *, R5900Context *ctx, Runtime *)
    {
        ctx->pc = ctx->r[31].uw[0];
    }

    // sceSifBindRpc, answered by BozoEngine's SIF library; with JC2_TRACE_SIF=1 each service id the game binds is
    // logged once, with whether a native server answers it.
    constexpr uint32_t kSifBindRpc = 0x0011CDF8u;

    void sifBindRpc(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        static const bool trace = std::getenv("JC2_TRACE_SIF") != nullptr;
        const uint32_t client = ctx->r[4].uw[0], service = ctx->r[5].uw[0];
        bozo::port::callLibrary(rt, ctx, kSifBindRpc);
        if (trace)
        {
            static std::set<uint32_t> seen;
            uint32_t server;
            std::memcpy(&server, ram + ((client + 0x24) & 0x1FFFFFCu), 4);
            if (seen.insert(service).second)
                std::printf("[jc2:sif] bind 0x%08x from ra 0x%x: %s\n", service, ctx->r[31].uw[0],
                            server ? "bound" : "no native server");
        }
        ctx->pc = ctx->r[31].uw[0];
    }

    // The game's EE RPC servers. Genki's IOP drivers call back to the EE: M2SOUND to service 0x10001 (stream state and
    // data requests, handler 0x234A60) and M2IMODE to 0x10003 (handler 0x484740). The game registers them with libsif's
    // sceSifRegisterRpc (0x11D290) from a thread that then waits in sceSifRpcLoop for SIF commands, which do not exist
    // here. So each registration also becomes a native EE service (sif.eeServers) the compiled modules call: the request
    // goes into the server's buffer and the game's own handler runs at once, as sceSifRpcLoop would have run it,
    // handler(command, buffer, size), its result the reply's address. Both handlers only update the game's state and
    // start SIF transfers (no wait), so they run to their end on a context of their own: the registering thread's gp,
    // and a stack at the bottom of that thread's stack (its top is in sceSifRpcLoop, which never returns).
    constexpr uint32_t kSifRegisterRpc = 0x0011D290u;

    // Each registration, as data: a loaded save state registers them again (the game made them long before).
    struct EeServer
    {
        uint32_t service = 0, function = 0, buffer = 0, gp = 0, stack = 0;
    };
    std::map<uint32_t, EeServer> eeServers;

    void registerEeServer(Runtime *rt, const EeServer &server)
    {
        eeServers[server.service] = server;
        uint8_t *ram = rt->memory.ram();
        const uint32_t service = server.service, function = server.function, buffer = server.buffer, gp = server.gp,
                       stack = server.stack;
        bozo::port::libraries(rt).sif.eeServers[service] =
            [ram, rt, function, buffer, gp, stack, service](uint32_t command, std::span<const uint8_t> in,
                                                             std::span<uint8_t> out)
        {
            static int depth = 0;
            static unsigned calls = 0;
            static unsigned nested = 0;
            if (std::getenv("JC2_TRACE_SIF") &&
                (calls++ < 64 || calls % 2000 == 0 || (depth > 0 && nested++ < 200)))
                std::printf("[jc2:sif] EE 0x%x command 0x%x, %zu bytes in, %zu out (depth %d, call %u, vblank %llu)\n",
                            service, command, in.size(), out.size(), depth, calls,
                            (unsigned long long)bozo::port::vblankCount(rt));
            if (depth > 4)
                throw std::runtime_error("JC2 EE RPC handlers nested too deep");
            struct Depth { Depth() { ++depth; } ~Depth() { --depth; } } guard;
            std::memcpy(ram + (buffer & 0x1FFFFFFu), in.data(), in.size());
            R5900Context handler{};
            handler.r[4].ud[0] = command;
            handler.r[5].ud[0] = buffer;
            handler.r[6].ud[0] = in.size();
            handler.r[28].ud[0] = gp;
            handler.r[29].ud[0] = stack + 0x800u;
            handler.r[31].ud[0] = 0u;
            // Its clock starts at the EE's now (the dispatcher reads guest time from the running context's cycles).
            handler.cycles = bozo::port::now(rt);
            // A native out-call on a context of its own (kernel.md section 3b): nothing stops it, not even its jumps
            // through registers (0x234A60's command table), which outside an out-call go back to the dispatcher and
            // drop every frame below: the EE thread's call into the IOP, the IOP task asking, this handler.
            auto &dispatcher = dynamic_cast<bozo::ee::Dispatcher &>(*rt->services);
            dispatcher.beginOutcall(&handler);
            struct End
            {
                bozo::ee::Dispatcher &d;
                R5900Context *c;
                ~End() { d.endOutcall(c); }
            } end{dispatcher, &handler};
            if (!dispatcher.ownContext(&handler))
                throw std::runtime_error("JC2 EE RPC handler called outside guest code");
            handler.cycleLimit = ~0ull; // no stop: it runs to its end
            rt->functions.generated(function)(ram, &handler, rt);
            const uint32_t reply = handler.r[2].uw[0];
            if (std::getenv("JC2_TRACE_SIF") && calls < 64)
                std::printf("[jc2:sif] EE 0x%x command 0x%x done: reply 0x%x, pc 0x%x (vblank %llu)\n", service, command,
                            reply, handler.pc, (unsigned long long)bozo::port::vblankCount(rt));
            if (!out.empty())
            {
                if (!reply)
                    throw std::runtime_error("JC2 EE RPC handler gave no reply for service " + std::to_string(service));
                std::memcpy(out.data(), ram + (reply & 0x1FFFFFFu), out.size());
            }
        };
    }

    void sifRegisterRpc(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        static const bool trace = std::getenv("JC2_TRACE_SIF") != nullptr;
        const uint32_t service = ctx->r[5].uw[0], function = ctx->r[6].uw[0], buffer = ctx->r[7].uw[0];
        const uint32_t gp = ctx->r[28].uw[0];
        uint32_t stack = 0;
        if (const auto *thread = bozo::port::kernel(rt).thread(bozo::port::currentThread(rt)))
            stack = thread->stack;
        if (trace)
            std::printf("[jc2:sif] EE server 0x%x: function 0x%x buffer 0x%x, stack bottom 0x%x (ra 0x%x)\n", service,
                        function, buffer, stack, ctx->r[31].uw[0]);
        if (!stack || !rt->functions.generated(function))
            throw std::runtime_error("JC2 EE RPC server without a thread stack or a compiled handler");
        jc2_func_0x11d290(ram, ctx, rt);
        registerEeServer(rt, {service, function, buffer, gp, stack});
    }

    // Bring-up probe (JC2_TRACE_MPEG=1): the movie player's slot check (0x155380, queue in a0): its count, capacity and fields.
    void probeMovieQueue(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        static unsigned n = 0;
        static const bool trace = std::getenv("JC2_TRACE_MPEG") != nullptr;
        const uint32_t q = ctx->r[4].uw[0];
        if (trace && n++ < 4)
        {
            uint32_t w[12];
            std::memcpy(w, ram + (q & 0x1FFFFFFu), sizeof(w));
            std::printf("[jc2:movie] queue 0x%x:", q);
            for (uint32_t v : w)
                std::printf(" %08x", v);
            std::printf("\n");
        }
        rt->functions.generated(0x155380u)(ram, ctx, rt);
    }

    // Bring-up probe (JC2_TRACE_MPEG=1): a library stub's calls (the first few), answered by BozoEngine as before.
    template <uint32_t Address> void traceLibrary(uint8_t *, R5900Context *ctx, Runtime *rt)
    {
        static unsigned n = 0;
        static const bool trace = std::getenv("JC2_TRACE_MPEG") != nullptr;
        const uint32_t a0 = ctx->r[4].uw[0], a1 = ctx->r[5].uw[0], a2 = ctx->r[6].uw[0], ra = ctx->r[31].uw[0];
        // JC2_TRACE_MPEG=N above 1: every call from vblank N on.
        static const unsigned long long from = trace ? std::strtoull(std::getenv("JC2_TRACE_MPEG"), nullptr, 0) : 0;
        bozo::port::callLibrary(rt, ctx, Address);
        if (trace && (from > 1 ? bozo::port::vblankCount(rt) >= from : n++ < 6))
            std::printf("[jc2:lib] 0x%x(0x%x, 0x%x, 0x%x) from 0x%x -> 0x%x (vblank %llu)\n", Address, a0, a1, a2, ra,
                        ctx->r[2].uw[0], (unsigned long long)bozo::port::vblankCount(rt));
        ctx->pc = ra;
    }

    // Save loading (JC2_TRACE_SAVE=1): the CRC check 0x166390(length, data, ...): CRC32 of `length` bytes against the
    // word after them, 1 when it matches; and the card poll 0x165640(&command, &result): 0 busy, 1 done, 2 error.
    const bool traceSave = std::getenv("JC2_TRACE_SAVE") != nullptr;
    void saveCrc(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t length = ctx->r[4].uw[0], data = ctx->r[5].uw[0], a2 = ctx->r[6].uw[0], ra = ctx->r[31].uw[0];
        rt->functions.generated(0x166390u)(ram, ctx, rt);
        uint32_t stored = 0, first = 0;
        if (data + length + 4 <= 0x2000000u)
            std::memcpy(&stored, ram + data + length, 4), std::memcpy(&first, ram + data, 4);
        std::printf("[jc2:save] crc(0x%x, 0x%x, 0x%x) from 0x%x: stored 0x%08x, first word 0x%08x -> %u\n", length, data, a2,
                    ra, stored, first, ctx->r[2].uw[0]);
    }
    void cardPoll(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t command = ctx->r[4].uw[0], result = ctx->r[5].uw[0], ra = ctx->r[31].uw[0];
        rt->functions.generated(0x165640u)(ram, ctx, rt);
        if (ctx->r[2].uw[0] != 0)
        {
            uint32_t c = 0, r = 0;
            std::memcpy(&c, ram + (command & 0x1FFFFFFu), 4), std::memcpy(&r, ram + (result & 0x1FFFFFFu), 4);
            std::printf("[jc2:save] poll from 0x%x -> %u (command %d, result %d)\n", ra, ctx->r[2].uw[0], int32_t(c), int32_t(r));
        }
    }

    // The game's pool: 0x152160(pool, size) allocates, 0x152240(pool, block) frees (blocks around the save buffer).
    bool poolTraced(uint32_t a) { return a >= 0x1B00000u && a < 0x1B60000u; }
    void poolAlloc(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t pool = ctx->r[4].uw[0], size = ctx->r[5].uw[0], ra = ctx->r[31].uw[0];
        rt->functions.generated(0x152160u)(ram, ctx, rt);
        if (poolTraced(ctx->r[2].uw[0]))
            std::printf("[jc2:pool] alloc(0x%x, 0x%x) = 0x%x from 0x%x (vblank %llu)\n", pool, size, ctx->r[2].uw[0], ra,
                        (unsigned long long)bozo::port::vblankCount(rt));
    }
    void poolFree(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        if (poolTraced(ctx->r[5].uw[0]))
            std::printf("[jc2:pool] free(0x%x, 0x%x) from 0x%x (vblank %llu)\n", ctx->r[4].uw[0], ctx->r[5].uw[0],
                        ctx->r[31].uw[0], (unsigned long long)bozo::port::vblankCount(rt));
        rt->functions.generated(0x152240u)(ram, ctx, rt);
    }

    // Bring-up probe (JC2_TRACE_STREAM=1): a function's calls with their arguments and result (the sound stream's EE
    // side: the M2SOUND server's helpers).
    const bool traceStream = std::getenv("JC2_TRACE_STREAM") != nullptr;
    template <uint32_t Address> void traceCall(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        static unsigned n = 0;
        const uint32_t a0 = ctx->r[4].uw[0], a1 = ctx->r[5].uw[0], a2 = ctx->r[6].uw[0], a3 = ctx->r[7].uw[0],
                       ra = ctx->r[31].uw[0];
        if (bozo::port::vblankCount(rt) > 3000 && n < 400)
            std::printf("[jc2:stream] enter 0x%x(0x%x, 0x%x) from 0x%x, pc 0x%x\n", Address, a0, a1, ra, ctx->pc);
        if (auto f = rt->functions.generated(Address))
            f(ram, ctx, rt);
        else
        {
            bozo::port::callLibrary(rt, ctx, Address);
            ctx->pc = ra;
        }
        if (bozo::port::vblankCount(rt) > 3000 && n++ < 400)
            std::printf("[jc2:stream] 0x%x(0x%x, 0x%x, 0x%x, 0x%x) from 0x%x -> 0x%x (vblank %llu)\n", Address, a0, a1, a2,
                        a3, ra, ctx->r[2].uw[0], (unsigned long long)bozo::port::vblankCount(rt));
    }

    // The game's own rand and srand (0x134828, 0x134818): its libc's 32-bit generator, seed * 1103515245 + 12345, the
    // low 31 bits returned, the state at the reentrancy block's +0x58 (*0x4E5DBC; 0x4E5B28). BozoEngine's libc
    // answers rand with a later newlib's 64-bit generator, so every draw (the field's encounters from 0x166D78, damage,
    // the enemies' choices) differed from the PS2's. The game seeds it with its frame count (0x433700:
    // srand(*0x6D6190)), again at each new field.
    constexpr uint32_t kReent = 0x004E5DBCu;
    uint32_t randState(const uint8_t *ram)
    {
        uint32_t reent;
        std::memcpy(&reent, ram + kReent, 4);
        return (reent & 0x1FFFFFFu) + 0x58u;
    }
    // Test aids for matching a reference run (PCSX2's numbers, read through PINE: build/scratch/tools/pine_log.py):
    // JC2_TRACE_RAND=1 lists the seeds, 2 each frame's calls too (the frame count 0x6D6190), 3 each pad read's
    // count of calls ("[jc2:padrand] read calls vblank", with JC2_PAD_CLOCK=reads); JC2_SRAND=a:b[,c:d]
    // seeds b where the game seeds a; JC2_RAND_SYNC=s@a:b[,...] moves the generator, at its a-th call since
    // seeding s, to its b-th (a load that took more or fewer frames than the reference's, its per-frame draws).
    const int traceRand = [] {
        const char *v = std::getenv("JC2_TRACE_RAND");
        return v ? std::max(1, std::atoi(v)) : 0;
    }();
    // "a:b,..." pairs; with reads, an "a:b@c" entry's c goes to (*reads)[a].
    std::map<uint32_t, uint32_t> pairsFrom(const char *name, std::map<uint32_t, uint32_t> *reads = nullptr)
    {
        std::map<uint32_t, uint32_t> m;
        if (const char *v = std::getenv(name))
            for (const char *p = v; *p;)
            {
                char *end;
                const unsigned long a = std::strtoul(p, &end, 0);
                if (*end != ':')
                    break;
                const unsigned long b = std::strtoul(end + 1, &end, 0);
                m[uint32_t(a)] = uint32_t(b);
                if (*end == '@')
                {
                    const unsigned long c = std::strtoul(end + 1, &end, 0);
                    if (reads)
                        (*reads)[uint32_t(a)] = uint32_t(c);
                }
                p = *end == ',' ? end + 1 : end;
            }
        return m;
    }
    // JC2_SRAND=seed:mapped[@reads],...: a seed replaced by PCSX2's; "@reads" is PCSX2's pad reads at that srand (the
    // cheat counter 0xC1010), the port's read clock then set to it rather than moved as far as the seed.
    std::map<uint32_t, uint32_t> g_seedReads;
    const std::map<uint32_t, uint32_t> g_seedMap = pairsFrom("JC2_SRAND", &g_seedReads);
    // JC2_RAND_SYNC's entries by seed and call: (s << 32 | a) -> b.
    const std::map<uint64_t, uint32_t> g_randSync = [] {
        std::map<uint64_t, uint32_t> m;
        if (const char *v = std::getenv("JC2_RAND_SYNC"))
            for (const char *p = v; *p;)
            {
                char *end;
                const unsigned long seed = std::strtoul(p, &end, 0);
                if (*end != '@')
                    break;
                const unsigned long a = std::strtoul(end + 1, &end, 0);
                if (*end != ':')
                    break;
                const unsigned long b = std::strtoul(end + 1, &end, 0);
                m[uint64_t(seed) << 32 | uint32_t(a)] = uint32_t(b);
                p = *end == ',' ? end + 1 : end;
            }
        return m;
    }();
    uint32_t g_seed = 0, g_sinceSeed = 0;

    void gameRand(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t at = randState(ram);
        uint32_t s;
        std::memcpy(&s, ram + at, 4);
        if (auto sync = g_randSync.find(uint64_t(g_seed) << 32 | g_sinceSeed); sync != g_randSync.end())
        {
            // Forward, or back with the multiplier's inverse mod 2^32.
            for (uint32_t k = g_sinceSeed; k < sync->second; ++k)
                s = s * 1103515245u + 12345u;
            for (uint32_t k = sync->second; k < g_sinceSeed; ++k)
                s = (s - 12345u) * 4005161829u;
            if (traceRand)
                std::fprintf(stderr, "[jc2:rand] call %u moved to %u\n", g_sinceSeed, sync->second);
            g_sinceSeed = sync->second;
        }
        s = s * 1103515245u + 12345u;
        std::memcpy(ram + at, &s, 4);
        ++g_sinceSeed;
        if (traceRand >= 2)
        {
            static uint32_t frame = 0, calls = 0;
            uint32_t now;
            std::memcpy(&now, ram + 0x6D6190u, 4);
            if (now != frame)
            {
                std::fprintf(stderr, "[jc2:rand] frame %u: %u calls (the next one the %u-th since the seed)\n", frame,
                             calls, g_sinceSeed - 1);
                frame = now, calls = 0;
            }
            ++calls;
        }
        (void)rt;
        ctx->r[2].ud[0] = s & 0x7FFFFFFFu;
        ctx->pc = ctx->r[31].uw[0];
    }
    uint32_t padReads();
    void shiftPadReads(int32_t by);
    void gameSrand(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const auto mapped = g_seedMap.find(ctx->r[4].uw[0]);
        const uint32_t s = mapped == g_seedMap.end() ? ctx->r[4].uw[0] : mapped->second;
        if (traceRand)
            std::fprintf(stderr, "[jc2:rand] srand(%u) -> %u from %#x (vblank %llu, pad read %u)\n", ctx->r[4].uw[0],
                         s, ctx->r[31].uw[0], (unsigned long long)bozo::port::vblankCount(rt), padReads());
        std::memcpy(ram + randState(ram), &s, 4);
        g_seed = s, g_sinceSeed = 0;
        // The seed is the game's frame count (0x6D6190) after a load: PCSX2's loads run longer, so a mapped seed also
        // moves that count and the pad's read clock as far, the inputs then landing on the same game frames.
        if (mapped != g_seedMap.end() && *reinterpret_cast<uint32_t *>(ram + 0x6D6190u) == ctx->r[4].uw[0])
        {
            std::memcpy(ram + 0x6D6190u, &s, 4);
            const auto reads = g_seedReads.find(ctx->r[4].uw[0]);
            const int32_t by = reads != g_seedReads.end() ? int32_t(reads->second - padReads())
                                                          : int32_t(s - ctx->r[4].uw[0]);
            shiftPadReads(by);
            if (traceRand)
                std::fprintf(stderr, "[jc2:rand] frame count moved by %d, pad clock by %d\n",
                             int32_t(s - ctx->r[4].uw[0]), by);
        }
        ctx->pc = ctx->r[31].uw[0];
    }

    // JC2_PAD_CLOCK=reads: the pad script played by the game's own pad reads (its successful scePadRead calls on port 1,
    // 0x122720), a press at script frame f on read f - 270, as build/scratch/tools/pcsx2_run.py --cheat plays it in PCSX2
    // (VP2S's pcsx2_pad_pnach.py, FIRST_READ 270). The game reads no pad while it loads, so a frame-timed script lands
    // elsewhere in the port, whose loads take fewer frames; by reads one script drives both the same way.
    const bool padByReads = [] {
        const char *v = std::getenv("JC2_PAD_CLOCK");
        return v && std::strcmp(v, "reads") == 0;
    }();
    class ReadClock final : public bozo::libs::PadInput
    {
    public:
        bozo::libs::PadInput *inner = nullptr;
        // JC2_PAD_READS=N: the count at a loaded save state (it is not in the state; JC2_TRACE_RAND prints it at srand
        // and JC2_PAD_SHOW=V at vblank V, the frame a state is saved at).
        uint32_t reads = [] {
            const char *v = std::getenv("JC2_PAD_READS");
            return v ? uint32_t(std::strtoul(v, nullptr, 10)) : 0u;
        }();
        uint64_t show = [] {
            const char *v = std::getenv("JC2_PAD_SHOW");
            return v ? uint64_t(std::strtoull(v, nullptr, 10)) : ~0ull;
        }();
        // JC2_PAD_HOLD=seed@a:b,...: no buttons while the rand calls since that seed are in [a, b), the frames PCSX2's
        // game still held the player after a load the port ends sooner (it idles as long, the wanderers moving on).
        std::vector<std::array<uint32_t, 3>> holds = [] {
            std::vector<std::array<uint32_t, 3>> h;
            const char *v = std::getenv("JC2_PAD_HOLD");
            for (const char *p = v; p && *p;)
            {
                unsigned s = 0, a = 0, b = 0;
                if (std::sscanf(p, "%u@%u:%u", &s, &a, &b) == 3)
                    h.push_back({s, a, b});
                p = std::strchr(p, ',');
                p = p ? p + 1 : nullptr;
            }
            return h;
        }();
        void read(uint32_t, int player, bozo::libs::PadInputState &out) override
        {
            inner->read(reads + 270u, player, out);
            // JC2_PAD_DIGITAL=1: the sticks left centred, as PCSX2's cheat pad (digital buttons only) leaves them;
            // BozoEngine's script player pushes the left stick to its end with the D-pad, which the game's stick-hold
            // tracker (0x8780B0, a byte under 65 or from 192) counts as held.
            if (digital)
                out.lx = out.ly = out.rx = out.ry = 0x80;
            for (const auto &h : holds)
                if (g_seed == h[0] && g_sinceSeed >= h[1] && g_sinceSeed < h[2])
                {
                    out.buttons = 0;
                    out.lx = out.ly = out.rx = out.ry = 0x80;
                    out.pressure = {};
                }
        }
        const bool digital = std::getenv("JC2_PAD_DIGITAL") != nullptr;
        void rumble(int player, bool small, uint8_t large) override { inner->rumble(player, small, large); }
    };
    ReadClock g_readClock;

    // JC2_PAD_SYNC=FILE: PCSX2's pad reads against its rand calls, a seed on the first line then "read calls" lines
    // (build/scratch/tools/lcg_index.py over a pine_log.py log of the cheat counter 0xC1010 and the rand state 0x4E5B28).
    // The first read on which the port's calls since that seed reach a count PCSX2 logged becomes PCSX2's read: the
    // loads PCSX2 polls the pad through for longer then hold the script back as far.
    struct PadSync
    {
        uint32_t seed = 0;
        std::map<uint32_t, uint32_t> firstRead; // calls since the seed -> PCSX2's first read with that count
    };
    // Several files, comma-separated: one per seed.
    const std::vector<PadSync> g_padSyncFiles = [] {
        std::vector<PadSync> files;
        const char *v = std::getenv("JC2_PAD_SYNC");
        for (const char *p = v; p && *p;)
        {
            const char *comma = std::strchr(p, ',');
            const std::string path(p, comma ? comma : p + std::strlen(p));
            p = comma ? comma + 1 : nullptr;
            FILE *f = std::fopen(path.c_str(), "r");
            if (!f)
                continue;
            PadSync s;
            unsigned a = 0, b = 0;
            if (std::fscanf(f, "%u", &a) == 1)
                s.seed = a;
            while (std::fscanf(f, "%u %u", &a, &b) == 2)
                s.firstRead.emplace(b, a);
            std::fclose(f);
            files.push_back(std::move(s));
        }
        return files;
    }();
    // The last count applied, by seed: a count the port steps over (its calls offset from PCSX2's after a load of
    // different length) still applies, the latest one at or below the port's calls.
    const PadSync *g_padSyncOf = nullptr;
    uint32_t g_padSyncLast = 0;
    void syncPadReads()
    {
        const PadSync *sync = nullptr;
        for (const PadSync &s : g_padSyncFiles)
            if (s.seed == g_seed)
                sync = &s;
        if (!sync)
            return;
        auto it = sync->firstRead.upper_bound(g_sinceSeed);
        if (it == sync->firstRead.begin())
            return;
        --it;
        if (sync == g_padSyncOf && it->first <= g_padSyncLast)
            return;
        g_padSyncOf = sync;
        g_padSyncLast = it->first;
        // Forward only, and by two reads or more: PCSX2's counts are sampled through PINE a little late (a read's
        // count one short), and a stale count below the port's would replay the script.
        if (it->second >= g_readClock.reads + 2)
        {
            if (traceRand)
                std::fprintf(stderr, "[jc2:pad] read %u moved to %u at rand call %u\n", g_readClock.reads,
                             it->second, g_sinceSeed);
            g_readClock.reads = it->second;
        }
    }

    // JC2_LOAD_SYNC=FILE: the game's disc requests take longer in PCSX2, whose sceCdRead seeks first (about 100 ms a
    // read; the port's drive charges the sectors only). Nothing draws rand while the field waits on one, so
    // JC2_PAD_SYNC has no count to catch up on: the Water Forest's map (137 sectors at 0xF13EC: 3 reads in the port,
    // 11 in PCSX2) let the field start 8 frames early, its wandering enemy setting off 8 reads before PCSX2's while
    // the field's own timers kept their frames (moving the read clock on instead put those 8 reads late). The file: a
    // line "sector start end" (sector in hex, reads in decimal) a request PCSX2 made, the reads on which it saw its
    // slot's state (0x6CC7AC, 3 while the drive reads) become 3 and leave it (build/scratch/tools/cd_sync.py over a
    // pine_log.py log of 0xC1010, 0x6CE784, 0x6CC780, 0x6CC784, 0x6CC7AC). A sceCdRead of such a sector, from 8 reads
    // before PCSX2's start to its end, ends no sooner than the field before PCSX2's end (the drive's readEnd, which
    // sceCdSync waits for, and its callback's deadline): the game's CD thread then hands the request over on
    // PCSX2's read.
    struct LoadSync
    {
        uint32_t sector, start, end;
        bool used = false;
    };
    std::vector<LoadSync> g_loadSync = [] {
        std::vector<LoadSync> v;
        const char *path = std::getenv("JC2_LOAD_SYNC");
        if (FILE *f = path ? std::fopen(path, "r") : nullptr)
        {
            unsigned s = 0, a = 0, b = 0;
            while (std::fscanf(f, "%x %u %u", &s, &a, &b) == 3)
                v.push_back({s, a, b});
            std::fclose(f);
        }
        return v;
    }();
    constexpr uint32_t kCdRead = 0x124BD0u; // sceCdRead
    constexpr uint64_t kFieldCycles = 4920120; // EE cycles a field (294,912,000 / 59.94)
    bozo::libs::Libraries *g_loadLibs = nullptr;
    void cdRead(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t lbn = ctx->r[4].uw[0], n = ctx->r[5].uw[0], ra = ctx->r[31].uw[0];
        bozo::port::callLibrary(rt, ctx, kCdRead);
        ctx->pc = ra;
        if (!g_loadLibs || !ctx->r[2].uw[0])
            return;
        const uint32_t reads = g_readClock.reads;
        for (LoadSync &l : g_loadSync)
            if (!l.used && l.sector == lbn && reads + 8u >= l.start && reads + 1u < l.end)
            {
                l.used = true;
                bozo::libs::CdState &cd = g_loadLibs->cd;
                const uint64_t want = uint64_t(l.end - 1u - reads) * kFieldCycles,
                               drive = uint64_t(n) * bozo::libs::kSectorCycles;
                if (want > drive)
                {
                    cd.readEnd += want - drive;
                    if (cd.callback && g_loadLibs->dispatcher())
                    {
                        bozo::ee::QueuedHandler h;
                        h.kind = bozo::ee::kInvokeLibraryCall;
                        h.pc = cd.callback;
                        h.gp = cd.callbackGp;
                        h.sp = cd.callbackStack;
                        h.a[0] = 1; // SCECdFuncRead
                        g_loadLibs->dispatcher()->kernel().scheduleDeadline(bozo::libs::kReadDoneKey, cd.readEnd, h);
                    }
                }
                if (traceRand || std::getenv("JC2_LOAD_TRACE"))
                    std::fprintf(stderr, "[jc2:load] sector %x (%u) on read %u: the drive ends %llu fields on, for PCSX2's %u\n",
                                 lbn, n, reads, (unsigned long long)(std::max(want, drive) / kFieldCycles), l.end);
                break;
            }
    }

    void padRead(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        const uint32_t port = ctx->r[4].uw[0], slot = ctx->r[5].uw[0], ra = ctx->r[31].uw[0];
        bozo::port::callLibrary(rt, ctx, 0x122720u);
        ctx->pc = ra;
        if (port == 0 && slot == 0 && ctx->r[2].uw[0])
        {
            ++g_readClock.reads;
            syncPadReads();
            // JC2_DUMP_AT_READ=N:FILE,...: EE RAM to FILE on read N (a step of the game to diff against another).
            static const std::map<uint32_t, std::string> dumps = [] {
                std::map<uint32_t, std::string> m;
                const char *v = std::getenv("JC2_DUMP_AT_READ");
                for (const char *p = v; p && *p;)
                {
                    const char *colon = std::strchr(p, ':'), *comma = std::strchr(p, ',');
                    if (!colon)
                        break;
                    m.emplace(uint32_t(std::strtoul(p, nullptr, 10)),
                              std::string(colon + 1, comma ? comma : colon + std::strlen(colon)));
                    p = comma ? comma + 1 : nullptr;
                }
                return m;
            }();
            if (const auto d = dumps.find(g_readClock.reads); d != dumps.end())
                if (FILE *f = std::fopen(d->second.c_str(), "wb"))
                {
                    std::fwrite(ram, 1, 0x2000000u, f);
                    std::fclose(f);
                }
        }
        // JC2_WATCH=ADDR,...: an EE word's changes, by pad read (hex addresses).
        static std::vector<std::pair<uint32_t, uint32_t>> watches = [] {
            std::vector<std::pair<uint32_t, uint32_t>> w;
            const char *v = std::getenv("JC2_WATCH");
            for (const char *p = v; p && *p;)
            {
                w.push_back({uint32_t(std::strtoul(p, nullptr, 16)) & 0x1FFFFFCu, 0xDEADBEEFu});
                p = std::strchr(p, ',');
                p = p ? p + 1 : nullptr;
            }
            return w;
        }();
        if (port == 0 && slot == 0)
            for (auto &[address, last] : watches)
            {
                uint32_t now;
                std::memcpy(&now, ram + address, 4);
                if (now != last)
                    std::fprintf(stderr, "[jc2:watch] %#x %08x -> %08x (pad read %u, rand call %u)\n", address, last,
                                 now, g_readClock.reads, g_sinceSeed);
                last = now;
            }
        if (traceRand >= 3 && port == 0 && slot == 0 && ctx->r[2].uw[0])
            std::fprintf(stderr, "[jc2:padrand] %u %u %llu\n", g_readClock.reads, g_sinceSeed,
                         (unsigned long long)bozo::port::vblankCount(rt));
        if (bozo::port::vblankCount(rt) >= g_readClock.show)
        {
            std::fprintf(stderr, "[jc2:pad] %u reads at vblank %llu\n", g_readClock.reads,
                         (unsigned long long)bozo::port::vblankCount(rt));
            g_readClock.show = ~0ull;
        }
    }
    uint32_t padReads() { return g_readClock.reads; }
    void shiftPadReads(int32_t by) { g_readClock.reads += uint32_t(by); }
    void installLoadSync(bozo::libs::Libraries &l) { g_loadLibs = &l; }
    void installPadClock(bozo::libs::PadState &pad)
    {
        if (!padByReads || !pad.input)
            return;
        g_readClock.inner = pad.input;
        pad.input = &g_readClock;
    }

    // sceMcGetDir, for the save folder's listing: the game knows its three saves by their place in it (entry 6 + slot,
    // 141,940 bytes: ".", "..", icon.sys, the three icons, then the saves), the order a PS2 card keeps its files in.
    // BozoEngine lists a card kept on the PC by its files' dates, which a copied or restored save folder does not keep:
    // its saves could come before the icons, and Continue then showed three empty slots. The saves go last here.
    void cardDir(uint8_t *ram, R5900Context *ctx, Runtime *rt)
    {
        constexpr size_t kEntry = 64, kName = 32; // sceMcTblGetDir
        const uint32_t table = ctx->r[9].uw[0] & 0x1FFFFFFu, ra = ctx->r[31].uw[0];
        const int32_t max = int32_t(ctx->r[8].uw[0]);
        bozo::port::callLibrary(rt, ctx, 0x125f70u);
        ctx->pc = ra;
        const int32_t n = std::min(bozo::port::libraries(rt).mc.result, max);
        if (n < 2 || table == 0u || table + uint64_t(n) * kEntry > 0x2000000u)
            return;
        std::vector<std::array<uint8_t, kEntry>> entries(static_cast<size_t>(n));
        std::memcpy(entries.data(), ram + table, entries.size() * kEntry);
        std::stable_partition(entries.begin(), entries.end(), [](const std::array<uint8_t, kEntry> &e) {
            static const char save[] = "BASLUS-20309MAYU2";
            return std::memcmp(e.data() + kName, save, sizeof save - 1) != 0;
        });
        std::memcpy(ram + table, entries.data(), entries.size() * kEntry);
    }

    void install(Runtime &, bozo::port::Registry &r)
    {
        r.registerFunction(0x125f70u, cardDir); // sceMcGetDir
        if (!g_loadSync.empty())
            r.registerFunction(0x124bd0u, cdRead); // sceCdRead: a load as long as PCSX2's
        if (padByReads)
            r.registerFunction(0x122720u, padRead); // scePadRead
        r.registerFunction(0x134828u, gameRand); // rand
        r.registerFunction(0x134818u, gameSrand); // srand
        if (traceStream)
        {
            r.registerFunction(0x234a60u, traceCall<0x234a60u>); // the M2SOUND EE server's handler
            r.registerFunction(0x486920u, traceCall<0x486920u>);
            r.registerFunction(0x4869c0u, traceCall<0x4869c0u>);
            r.registerFunction(0x2360f0u, traceCall<0x2360f0u>);
        }
        if (traceSave)
        {
            r.registerFunction(0x152160u, poolAlloc);
            r.registerFunction(0x152240u, poolFree);
            r.registerFunction(0x166390u, saveCrc);
            r.registerFunction(0x165640u, cardPoll);
        }
        r.registerFunction(0x117cd0u, traceLibrary<0x117cd0u>); // sceMpegInit
        r.registerFunction(0x117d70u, traceLibrary<0x117d70u>); // sceMpegCreate
        r.registerFunction(0x1181d0u, traceLibrary<0x1181d0u>); // sceMpegAddCallback
        r.registerFunction(0x117490u, traceLibrary<0x117490u>); // sceMpegAddStrCallback
        r.registerFunction(0x117180u, traceLibrary<0x117180u>); // sceMpegDemuxPssRing
        r.registerFunction(0x117ff0u, traceLibrary<0x117ff0u>); // sceMpegGetPicture
        r.registerFunction(0x118108u, traceLibrary<0x118108u>); // sceMpegIsEnd
        r.registerFunction(0x155380u, probeMovieQueue);
        r.registerFunction(kSifRegisterRpc, sifRegisterRpc);
        r.registerFunction(kSifBindRpc, sifBindRpc);
        r.registerFunction(kFrameWait, frameWait);
        // Native graphics: every retired GIF/VIF/GS register access stops the run. Opt-in (JC2_NATIVE_GRAPHICS=1) until
        // the game's register sites (docs/RECOMP_NOTES.md, "Graphics register sites") are all replaced by native draws;
        // meanwhile BozoEngine's I/O library completes them without any GS behind them.
        if (const char *v = std::getenv("JC2_NATIVE_GRAPHICS"); v && v[0] == '1')
            r.nativeGraphics(&nativeInstruction);
        r.registerFunction(kIpuInit, ipuInit);
    }

    // Save states: the game's EE RPC servers, registered again on load (those of the run being replaced dropped).
    void portState(bozo::state::Archive &a, Runtime &rt)
    {
        if (a.loading())
            for (const auto &[service, server] : eeServers)
                bozo::port::libraries(&rt).sif.eeServers.erase(service);
        uint64_t n = bozo::state::count(a, eeServers.size());
        std::map<uint32_t, EeServer> loaded;
        if (!a.loading())
            for (auto &[service, e] : eeServers)
                bozo::state::fields(a, e.service, e.function, e.buffer, e.gp, e.stack);
        else
            for (uint64_t i = 0; i < n; ++i)
            {
                EeServer e;
                bozo::state::fields(a, e.service, e.function, e.buffer, e.gp, e.stack);
                loaded[e.service] = e;
            }
        if (a.loading())
        {
            eeServers.clear();
            for (const auto &[service, e] : loaded)
                registerEeServer(&rt, e);
        }
    }
} // namespace jc2
