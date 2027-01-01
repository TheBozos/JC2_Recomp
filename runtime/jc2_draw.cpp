// Jade Cocoon 2's pictures drawn natively (BozoEngine's renderer): no GS, no GIF or VIF packet read. Each family of the
// game's draws is taken from its own state at the routine that would build its packets.
//
// Movies. JC2 plays its PSS files with Sony's ezmovie sample (docs/RECOMP_NOTES.md, "Movies"): libmpeg decodes into a
// three-slot picture queue (player +0x58); the game's display side (0x20F030) uploads the oldest picture with a GIF
// image transfer and its GIF end handler (0x20F450) releases the slot; 0x20F140 then draws the uploaded picture as a
// sprite. Here libmpeg is BozoEngine's (FFmpeg): it takes the video from its own demux, so the game's IPU feeder (the
// ViBuf: its nodata, StopDMA and RestartDMA callbacks, and the video stream callback that fills it) has nothing to do.
// The display side is native: the picture is read from the game's slot (RGBA32 in 16 x 16 macroblocks, column-major,
// as libmpeg wrote it) and shown as the renderer's backdrop; the slot is released at once, as the GIF end would. The
// sound stays the game's own: its PCM callback, its audio decoder and the compiled M2SOUND/LIBSD driver.
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include "jc2_call.h"
#include "bozo/render/renderer.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>
#include <cstring>
#include <memory>

namespace jc2
{
    void flush2D();
    void gifPacket2D(const uint8_t *ram, uint32_t at, uint32_t qwords, uint32_t layer,
                     std::vector<bozo::render::Vertex> *behind = nullptr);
    std::vector<bozo::render::Vertex> &meshesBackdrop();
    void meshesFrameEnd();
    void meshesSwirlPacket(const uint8_t *ram, uint32_t at, uint32_t qwords);
    void install2D(bozo::port::Registry &);

    // Widescreen (Hor+): the picture 16:9 instead of 4:3, the game's 640 x 448 in its middle and as much again at the
    // sides. The window's build asks the player's video settings (setWidescreenSource); otherwise PS2X_WIDESCREEN.
    namespace
    {
        bool envWidescreen()
        {
            const char *v = std::getenv("PS2X_WIDESCREEN");
            return v && (v[0] == '1' || v[0] == 'o' || v[0] == 'O' || v[0] == 'y' || v[0] == 't');
        }
        bool (*g_widescreenQuery)() = nullptr;
        void (*g_pictureAspect)(float) = nullptr;
        bool g_wide = envWidescreen(); // this frame's (game thread)
        bool g_wideWanted = g_wide;     // without a query (a test run, the headless build): the port's own menu sets it
        bool g_pictureAspectSet = false;
    } // namespace

    void setWidescreenSource(bool (*query)(), void (*pictureAspect)(float))
    {
        g_widescreenQuery = query;
        g_pictureAspect = pictureAspect;
    }
    bool widescreen() { return g_wide; }
    void setWidescreen(bool on) { g_wideWanted = on; }
    bool widescreenSetting() { return g_widescreenQuery ? g_widescreenQuery() : g_wideWanted; }

    namespace
    {
        // The width the 3D shows: 640 at 4:3, 640 x 4/3 at 16:9.
        constexpr float kWideWidth = 640.0f * 4.0f / 3.0f;

        // JC2's display: 640 x 448 (NTSC, a frame of two fields), centred on the GS's 2048 origin; wider when widescreen.
        bozo::render::Screen screen()
        {
            bozo::render::Screen s;
            s.width = g_wide ? kWideWidth : 640.0f;
            s.originX = 2048.0f - s.width / 2.0f;
            s.originY = 2048.0f - 224.0f;
            s.height = 448.0f;
            return s;
        }

        // The camera update (0x13E920(camera)): the projection P (+0x170) from the camera's screen distance and aspect,
        // the guard-band volume (+0x1B0, x and y within +-2040 / +-952 of the GS's 2048), the cull volume (+0x1F0: the
        // screen plus 1 %), and those by the view V (+0x130): +0x230, +0x270 (the game's culling tests, 0x140840 and
        // 0x140880 by 0x1408C0, and the shadows) and +0x330 = P V. Widescreen: the cull volume's x row is scaled by 3/4,
        // so what lies in the wider picture's sides is kept (the guard band is wide enough: +-2040 against the 427 a
        // side the 16:9 screen needs). P stays as it is: the 640 x 448 middle draws as on the console.
        constexpr uint32_t kCameraUpdate = 0x0013E920u;
        void cameraUpdate(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t camera = ctx->r[4].uw[0];
            if (!g_wide || camera < 0x100000u || camera >= 0x2000000u - 0x2C0u)
            {
                rt->functions.generated(kCameraUpdate)(ram, ctx, rt);
                return;
            }
            callWhole(kCameraUpdate, ram, ctx, rt); // whole: the matrices changed below are its results
            // Column-major 4 x 4: the x row is the first float of each column.
            for (const uint32_t matrix : {0x1F0u, 0x270u})
                for (uint32_t column = 0; column < 4; ++column)
                {
                    float v;
                    std::memcpy(&v, ram + camera + matrix + 16u * column, 4);
                    v *= 0.75f;
                    std::memcpy(ram + camera + matrix + 16u * column, &v, 4);
                }
        }

        uint32_t read32(const uint8_t *ram, uint32_t address)
        {
            uint32_t v;
            std::memcpy(&v, ram + (address & 0x1FFFFFCu), 4);
            return v;
        }
        void write32(uint8_t *ram, uint32_t address, uint32_t value) { std::memcpy(ram + (address & 0x1FFFFFCu), &value, 4); }

        // ---- Movies ----
        constexpr uint32_t kMovieDisplay = 0x0020F030u;   // the display side: one picture to the GS a field-1 frame
        constexpr uint32_t kMovieSprite = 0x0020F140u;    // the uploaded picture drawn over the frame (flag 0x200)
        constexpr uint32_t kViBufAddDma = 0x00154020u;    // nodata: more bitstream to the IPU
        constexpr uint32_t kViBufStopDma = 0x00154330u;   // callback 2: IPU input stopped
        constexpr uint32_t kViBufRestartDma = 0x001544F0u; // callback 3: IPU input restarted
        constexpr uint32_t kVideoStream = 0x001536C0u;    // the video stream callback: bitstream into the ViBuf
        constexpr uint32_t kQueuePop = 0x00155340u;       // the picture queue's pop (releases the oldest slot)
        constexpr uint32_t kFieldWord = 0x006D618Cu;      // the flip's FIELD bit (pictures change on field-1 frames)

        std::shared_ptr<const bozo::render::Texture> moviePicture; // the picture on screen (game thread only)
        bool movieShown = false;                                   // 0x20F140 drew it this frame
        uint64_t movieVersion = 0;

        // The queue's oldest slot as a picture: RGBA32 in 16 x 16 macroblocks, macroblock (x, y) at x * rows + y.
        std::shared_ptr<const bozo::render::Texture> slotPicture(const uint8_t *ram, uint32_t queue)
        {
            const uint32_t base = read32(ram, queue) & 0x1FFFFFFu, stride = read32(ram, queue + 4);
            const uint32_t head = read32(ram, queue + 0x14), width = read32(ram, queue + 0x20),
                           height = read32(ram, queue + 0x24);
            if (!width || !height || width > 1024 || height > 1024 || (width | height) & 15u)
                return nullptr;
            const uint8_t *pixels = ram + ((base + head * stride) & 0x1FFFFFFu);
            auto texture = std::make_shared<bozo::render::Texture>();
            texture->width = width;
            texture->height = height;
            texture->rgba.resize(size_t(width) * height);
            const uint32_t rows = height / 16;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    uint32_t p;
                    std::memcpy(&p, pixels + ((size_t(x / 16) * rows + y / 16) * 256 + (y % 16) * 16 + x % 16) * 4, 4);
                    texture->rgba[size_t(y) * width + x] = p | 0xFF000000u; // a movie picture is opaque
                }
            texture->version = ++movieVersion;
            return texture;
        }

        // 0x20F030(movie): the oldest decoded picture shown on a field-1 frame (natively), its slot released; an aborted
        // movie's pictures released unshown. 1, as the game's.
        void movieDisplay(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t movie = ctx->r[4].uw[0];
            const uint32_t player = read32(ram, movie + 0x14);
            const uint32_t queue = read32(ram, player + 0x58);
            if (read32(ram, queue + 0x18) != 0 && read32(ram, movie + 0x48) == 0)
            {
                const bool aborted = (read32(ram, player) & 0x400u) != 0;
                if (aborted || read32(ram, kFieldWord) == 1u)
                {
                    if (!aborted)
                        if (auto picture = slotPicture(ram, queue))
                            moviePicture = std::move(picture);
                    const uint32_t ra = ctx->r[31].uw[0];
                    ctx->r[4].ud[0] = queue;
                    callWhole(kQueuePop, ram, ctx, rt);
                    ctx->r[31].ud[0] = ra;
                }
            }
            ctx->r[2].ud[0] = 1;
            ctx->pc = ctx->r[31].uw[0];
        }

        // 0x20F140(movie): while the player has decoded its first picture (+0x18 bit 0x200), the picture is on screen.
        void movieSprite(uint8_t *ram, R5900Context *ctx, Runtime *)
        {
            if (read32(ram, ctx->r[4].uw[0] + 0x18) & 0x200u)
                movieShown = true;
            ctx->pc = ctx->r[31].uw[0];
        }

        // sceMpegIsRefBuffEmpty(mp) (0x118118, libmpeg's own code: mp->sys->[+4] == 0). The story's movie update waits
        // for it after the picture thread ends (0x20EAB4, state 2 to 3) before closing the movie. With BozoEngine's
        // decoder nothing keeps that word of the work area, so the answer was whatever the memory held (chapter 17's
        // anime cut found 0x1349CA0 there and never closed). The decoder's reference pictures are all out once the
        // stream has ended and every picture was delivered: sceMpegIsEnd's answer (1 for a skipped movie, below).
        constexpr uint32_t kMpegIsRefBuffEmpty = 0x00118118u;
        constexpr uint32_t kMpegIsEnd = 0x00118108u;
        void mpegIsRefBuffEmpty(uint8_t *, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            bozo::port::callLibrary(rt, ctx, kMpegIsEnd);
            ctx->pc = ra;
        }

        // 0x153110(player): the skip (START, through 0x20EB90). While the picture thread runs (flag 0x100) and no abort
        // is pending, flags = (flags & 0x1F) | 0x400; the thread then stops and leaves 0x800, the 0x400 gone. Native, and
        // libmpeg told the playback was aborted, so sceMpegIsEnd answers 1: the stream of a skipped movie never ends, and
        // the boot stayed black after skipping the intro (the movie never closed, the title never came).
        constexpr uint32_t kPlayerAbort = 0x00153110u;
        void playerAbort(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t player = ctx->r[4].uw[0];
            const uint32_t flags = read32(ram, player);
            if ((flags & 0x100u) && !(flags & 0x400u))
            {
                const uint32_t aborted = (flags & 0x1Fu) | 0x400u;
                std::memcpy(ram + (player & 0x1FFFFFFu), &aborted, 4);
                bozo::port::libraries(rt).mpeg.aborted = true;
            }
            ctx->pc = ctx->r[31].uw[0];
        }

        // The IPU feeder's work: none (the decoder has the bitstream from the demux). nodata returns, as viBufAddDMA does
        // after queueing its transfers; the video stream callback reports its packet taken.
        void ipuFeederIdle(uint8_t *, R5900Context *ctx, Runtime *)
        {
            ctx->r[2].ud[0] = 0;
            ctx->pc = ctx->r[31].uw[0];
        }
        // The picture thread's yield (0x153170: RotateThreadReadyQueue(its priority + 1)), which it spins on while it waits
        // for a free picture slot. On the console each turn costs real time; here a kernel call is nearly free, so the spin
        // ran hundreds of thousands of times a frame and the game fell to ~33 frames/s. Each yield is charged 2000 EE cycles
        // (~7 us), then the game's own yield runs (a tail call: a thread switch resumes in the game's code).
        constexpr uint32_t kPlayerYield = 0x00153170u;
        void playerYield(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            bozo::port::accountCycles(rt, ctx, 2000);
            rt->functions.generated(kPlayerYield)(ram, ctx, rt);
        }

        void videoStreamTaken(uint8_t *, R5900Context *ctx, Runtime *)
        {
            ctx->r[2].ud[0] = 1;
            ctx->pc = ctx->r[31].uw[0];
        }
        // ---- Bring-up: the draw census (JC2_DRAW_CENSUS=1) ----
        // The game's packet builders take their write pointer in one of seven per-frame packet buffers (table 0x6CC5F0)
        // with 0x13DD50(buffer) (0x13DC90 for buffer 0). Every 300 frames the census lists which callers did, per buffer:
        // the builders of what is on screen, to port one family at a time.
        constexpr uint32_t kBufferPointer = 0x0013DD50u;
        constexpr uint32_t kBufferPointer0 = 0x0013DC90u;
        const bool census = std::getenv("JC2_DRAW_CENSUS") != nullptr;
        std::map<std::pair<uint32_t, uint32_t>, uint64_t> censusCounts; // (buffer, caller) -> calls
        uint64_t censusFrames = 0;

        void countCaller(uint32_t buffer, uint32_t ra)
        {
            if (census)
                ++censusCounts[{buffer, ra}];
        }
        void bufferPointer(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            countCaller(ctx->r[4].uw[0], ctx->r[31].uw[0]);
            rt->functions.generated(kBufferPointer)(ram, ctx, rt);
        }
        void bufferPointer0(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            countCaller(0, ctx->r[31].uw[0]);
            rt->functions.generated(kBufferPointer0)(ram, ctx, rt);
        }
        constexpr uint32_t kBufferBase = 0x0013DD90u;   // buffer a0's pointer (another form)
        constexpr uint32_t kBufferCommit = 0x0013DE10u; // buffer a0 advanced by a1 quadwords
        void bufferBase(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            countCaller(0x100u | ctx->r[4].uw[0], ctx->r[31].uw[0]);
            rt->functions.generated(kBufferBase)(ram, ctx, rt);
        }
        void bufferCommit(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            countCaller(0x200u | ctx->r[4].uw[0], ctx->r[31].uw[0]);
            // JC2_TRACE_PACKETS=lo-hi: the qwords a commit from a caller in [lo, hi) adds (buffer table 0x6CC5F0: +0x84
            // base, +0x88 size, +0x8C qwords used; the frame's half by 0x6CC670 & 1).
            static uint32_t traceLo = 0, traceHi = 0;
            static const bool tracePackets = [] {
                const char *v = std::getenv("JC2_TRACE_PACKETS");
                return v && std::sscanf(v, "%x-%x", &traceLo, &traceHi) == 2;
            }();
            const uint32_t ra = ctx->r[31].uw[0];
            // The forest map's two packets (0x248728, 0x249A40): drawn natively from what they write.
            const bool map = ra == 0x00248E20u || ra == 0x00249B64u;
            // The battle's entry swirl (overlay 0x4B7xxx): list 1's GS packet, read by jc2_meshes.cpp.
            const bool swirl = ra == 0x004B7E30u && ctx->r[4].uw[0] == 1u;
            const bool traced = tracePackets && ra >= traceLo && ra < traceHi;
            if (map || swirl || traced)
            {
                auto rd = [&](uint32_t a) { uint32_t v; std::memcpy(&v, ram + (a & 0x1FFFFFFu), 4); return v; };
                const uint32_t entry = 0x6CC5F0u + 16u * ctx->r[4].uw[0];
                const uint32_t half = (rd(entry + 0x88) >> 1) * (rd(0x6CC670u) & 1u);
                const uint32_t at = rd(entry + 0x84) + (rd(entry + 0x8C) + half) * 16u, n = ctx->r[5].uw[0];
                if (map && n < 4096u)
                    gifPacket2D(ram, at, n, 31);
                if (swirl)
                    meshesSwirlPacket(ram, at, n);
                if (traced)
                {
                    std::printf("[jc2:packet] buffer %u from %#x: %u qwords at %#x\n", ctx->r[4].uw[0], ra, n, at);
                    for (uint32_t q = 0; q < n && q < 256; ++q)
                        std::printf("[jc2:packet]   %08x %08x %08x %08x\n", rd(at + 16 * q + 12), rd(at + 16 * q + 8),
                                    rd(at + 16 * q + 4), rd(at + 16 * q));
                }
            }
            rt->functions.generated(kBufferCommit)(ram, ctx, rt);
        }
        // The battle results' backdrop: 0x2C460C and 0x2C48A4 write plain GS packets straight into buffer 0 (DMA tag,
        // FLUSHA, DIRECT, then A+D: FRAME, XYOFFSET, SCISSOR, TEST, and Gouraud strips over the whole field: dark blue at
        // the top to grey-blue in the middle), closed by 0x13DCA0(end), the packet's start at sp+0x22C / sp+0x234.
        // Drawn natively under the frame's 3D. The starry screens' backdrop (the naming screen after a hatch, the newborn
        // Divine Beast's panel: 0x2C2FA0, start in s5, closed from 0x2C359C) is drawn the same way.
        // So is the Arena's menus' backdrop (the lady's dialogue and test menus: 0x2C1Dxx-0x2C2430, start at sp+0x190, a
        // strip from (26,8,2) at the top to (102,52,21) at the bottom, under the embers).
        // And the shop's and the Warehouse's screens' (0x2C2D44, closed from 0x2C2EE8, start at sp+0x178).
        // And the Kumari Gate's forest picker's (0x2C3664 to 0x2C38AC, closed from 0x2C388C, start in s2).
        constexpr uint32_t kBufferEnd0 = 0x0013DCA0u;
        void bufferEnd0(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            countCaller(0x300u, ra); // the census: buffer 0's packets by the caller that closes them (768)
            if (ra == 0x002C48A0u || ra == 0x002C4B34u || ra == 0x002C359Cu || ra == 0x002C2430u ||
                ra == 0x002C2EE8u || ra == 0x002C388Cu)
            {
                auto rd = [&](uint32_t a) { uint32_t v; std::memcpy(&v, ram + (a & 0x1FFFFFFu), 4); return v; };
                const uint32_t start = ra == 0x002C359Cu ? ctx->r[21].uw[0]
                                     : ra == 0x002C388Cu ? ctx->r[18].uw[0]
                                                         : rd(ctx->r[29].uw[0] + (ra == 0x002C48A0u ? 0x22Cu : ra == 0x002C2430u ? 0x190u : ra == 0x002C2EE8u ? 0x178u : 0x234u));
                const uint32_t end = ctx->r[4].uw[0];
                if (end > start && (end - start) / 16u < 4096u)
                {
                    static const bool trace = std::getenv("JC2_TRACE_GS_PACKETS") != nullptr;
                    if (trace)
                    {
                        std::printf("[jc2:gs] buffer 0 from %#x: %u qwords at %#x\n", ra, (end - start) / 16u, start);
                        for (uint32_t a = start; a < end; a += 16)
                            std::printf("[jc2:gs]   %08x %08x %08x %08x\n", rd(a + 12), rd(a + 8), rd(a + 4), rd(a));
                    }
                    gifPacket2D(ram, start, (end - start) / 16u, 0, &meshesBackdrop());
                }
            }
            rt->functions.generated(kBufferEnd0)(ram, ctx, rt);
        }
        // The battle's entry swirl runs its own 120 frames (0x4B4420, its counter at gp - 0x6A14 up by one a frame, the
        // picture faded to black by then, black after) while the battle loads: on the PS2 the disc's load outlasts it.
        // The battle's step 0x1A05E0 stops it (0x4B4350) once the load is done; here the load takes a few frames, which
        // cut the swirl at its 33rd, still bright yellow. So the step waits, drawing the swirl's frame, until it is over.
        // JC2_SWIRL_WAIT=0: the game's own timing. JC2_SWIRL_WAIT=N: wait while the counter is at most N (the default
        // 120); a PCSX2 run's load can end the swirl sooner (115 frames into the Water battle's), and a run synced to it
        // must draw as many swirl frames, each one 8 rand calls (0x4B4530 to 0x4B4958).
        constexpr uint32_t kBattleSwirlStop = 0x001A05E0u;
        constexpr uint32_t kSwirlDraw = 0x004B4420u;
        void battleSwirlStop(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            static const float waitTo = [] {
                const char *v = std::getenv("JC2_SWIRL_WAIT");
                return v ? float(std::atof(v)) : 120.0f;
            }();
            const bool off = waitTo <= 0.0f;
            const uint32_t gp = ctx->r[28].uw[0];
            const uint32_t active = read32(ram, gp - 0x6A10u), counterBits = read32(ram, gp - 0x6A14u);
            float counter;
            std::memcpy(&counter, &counterBits, 4);
            // The overlay's code as this was read: the stop's call and the swirl's first instruction.
            const bool known = read32(ram, kBattleSwirlStop + 0x14u) == (0x0C000000u | (0x004B4350u >> 2)) &&
                               read32(ram, kSwirlDraw) == 0x27BDFE20u;
            if (!off && active && known && counter <= waitTo)
                if (const auto draw = rt->functions.generated(kSwirlDraw))
                {
                    draw(ram, ctx, rt); // a tail call: it may stop before its end, and goes on in the game's code
                    return;
                }
            rt->functions.generated(kBattleSwirlStop)(ram, ctx, rt);
        }
        void censusFrameEnd()
        {
            // JC2_DRAW_CENSUS=n lists every n frames (1 or a non-number: every 300).
            static const uint64_t every = [] {
                const uint64_t n = std::strtoull(std::getenv("JC2_DRAW_CENSUS") ? std::getenv("JC2_DRAW_CENSUS") : "", nullptr, 10);
                return n > 1 ? n : 300ull;
            }();
            if (!census || ++censusFrames % every != 0)
                return;
            std::printf("[jc2:census] frames %llu-%llu: buffer caller calls\n", (unsigned long long)(censusFrames - every + 1),
                        (unsigned long long)censusFrames);
            for (const auto &[key, calls] : censusCounts)
                std::printf("[jc2:census]   %u 0x%06x %llu\n", key.first, key.second, (unsigned long long)calls);
            censusCounts.clear();
        }
    } // namespace

    // The game's frame ended (the frame wait): what was drawn for it is published, the next frame begins.
    void drawFrameEnd()
    {
        auto &renderer = bozo::render::Renderer::instance();
        const bozo::render::Screen s = screen();
        if (movieShown && moviePicture)
            renderer.setBackdrop(moviePicture, s, 2048.0f - 320.0f, s.originY, 640.0f, s.height, true); // 4:3, bars when wide
        else
            renderer.clearBackdrop();
        movieShown = false;
        censusFrameEnd();
        meshesFrameEnd();
        flush2D();
        renderer.publishOverlay();
        renderer.endFrame();
        // The widescreen switch, read between frames (the window's settings may change it at any time).
        const bool wide = widescreenSetting();
        if (wide != g_wide || !g_pictureAspectSet)
        {
            g_wide = wide;
            if (g_pictureAspect)
                g_pictureAspect(wide ? 16.0f / 9.0f : 0.0f);
            g_pictureAspectSet = true;
        }
        renderer.beginFrame(screen());
    }

    void installDraw(Runtime &, bozo::port::Registry &r)
    {
        install2D(r);
        auto &renderer = bozo::render::Renderer::instance();
        renderer.setEnabled(true);
        renderer.setStreamDraws(false);
        renderer.setPresentsAlone(true);
        renderer.beginFrame(screen());
        r.registerFunction(kCameraUpdate, cameraUpdate);
        r.registerFunction(kMovieDisplay, movieDisplay);
        r.registerFunction(kMovieSprite, movieSprite);
        r.registerFunction(kMpegIsRefBuffEmpty, mpegIsRefBuffEmpty);
        r.registerFunction(kPlayerAbort, playerAbort);
        r.registerFunction(kViBufAddDma, ipuFeederIdle);
        r.registerFunction(kViBufStopDma, ipuFeederIdle);
        r.registerFunction(kViBufRestartDma, ipuFeederIdle);
        r.registerFunction(kVideoStream, videoStreamTaken);
        r.registerFunction(kPlayerYield, playerYield);
        r.registerFunction(kBufferPointer, bufferPointer);
        r.registerFunction(kBufferPointer0, bufferPointer0);
        r.registerFunction(kBufferBase, bufferBase);
        r.registerFunction(kBufferCommit, bufferCommit);
        r.registerFunction(kBufferEnd0, bufferEnd0);
        r.registerFunction(kBattleSwirlStop, battleSwirlStop);
    }
} // namespace jc2
