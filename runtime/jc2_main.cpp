// Jade Cocoon 2 (SLUS-20309) on BozoEngine: the game's recompiled code over native services. jc2 opens the window
// (SDL3, OpenGL 3.3: BozoEngine's platform layer); jc2-headless runs without one (checks, scripted runs).
#include "bozo/audio/wav.h"
#include "bozo/ee/dispatcher.h"
#include "bozo/host/free_host.h"
#include "bozo/libs/libraries.h"
#include "bozo/port.h"
#include "bozo/render/renderer.h"
#include "jc2_functions.h"
#include "jc2_menu.h"
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <cmath>
#include <iterator>
#include <algorithm>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>
#include <filesystem>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#ifdef JC2_WITH_WINDOW
#include "bozo/app/app.h"
#include "bozo/app/audio_device.h"
#include "bozo/app/device_pad.h"
#include "bozo/app/frame_pacer.h"
#include "bozo/app/video_settings.h"
#include "bozo/app/window.h"
#include <filesystem>
#if defined(__linux__)
#include <unistd.h>
#endif

namespace
{
    // The window follows the picture: widescreen on, a 4:3 window becomes 16:9 at the same height (960x720 ->
    // 1280x720); off, a 16:9 one goes back to 4:3. Only in a window, and only from the other aspect: a size the
    // player chose (any other shape) stays. True when it changed `s`.
    bool fitWindowToPicture(bozo::app::video::Settings &s)
    {
        if (s.mode != bozo::app::video::WindowMode::Windowed || s.width <= 0 || s.height <= 0)
            return false;
        const double from = s.widescreen ? 4.0 / 3.0 : 16.0 / 9.0, to = s.widescreen ? 16.0 / 9.0 : 4.0 / 3.0;
        if (std::abs(double(s.width) / double(s.height) - from) > 0.01)
            return false;
        s.width = int(std::lround(s.height * to / 2.0)) * 2;
        return true;
    }
}
#endif

struct Jc2Overlay
{
    uint32_t load, end;
    uint8_t identity[64];
    const BozoFunctionEntry *functions;
    const size_t *count;
    const BozoResumeEntry *resume;
    const size_t *resumeCount;
};
extern const Jc2Overlay jc2_overlays[];
extern const size_t jc2_overlay_count;

namespace jc2
{
    void install(Runtime &, bozo::port::Registry &);
    void installAudio(bozo::libs::Libraries &, bool trace);
    void installDraw(Runtime &, bozo::port::Registry &);
    void setWidescreenSource(bool (*query)(), void (*pictureAspect)(float));
    void installMeshes(Runtime &, bozo::port::Registry &);
    void installDebug(uint8_t *ram, std::function<void(const std::string &)> message);
    void requestScene(int scene, uint64_t atFrame);
    void installDebugOverrides(bozo::port::Registry &);
    void installIpu(bozo::port::Registry &);
    void installPadClock(bozo::libs::PadState &);
    void installLoadSync(bozo::libs::Libraries &);
    uint32_t padReads();
    void requestBattle(int opponent, uint64_t atFrame, bool group);
    void debugFrame(uint8_t *ram, uint64_t frame);
    void requestStory(int kind, int value, bool set);
    void requestPoke(uint32_t address, uint32_t value, uint64_t frame);
    void requestWinBattles(bool on); // 0 chapter, 1 story flag, 2 scene played, 3 forest stage, 4 sub-area, 5 exits open, 6 warp, 7 warp to the exit
    // Save states: JC2's part (jc2_port.cpp, jc2_audio.cpp, jc2_meshes.cpp, jc2_2d.cpp).
    void portState(bozo::state::Archive &, Runtime &);
    void audioState(bozo::state::Archive &);
    std::string audioUnsaveable();
    void meshesState(bozo::state::Archive &);
    void uploadsState(bozo::state::Archive &);
    void installUploads(bozo::libs::Libraries &, uint8_t *ram);
    void reset2D();
    void setDiscImage(const std::string &path); // jc2_2d.cpp: the fonts' source without extracted disc files
    void setMeshPack(const std::string &path);  // jc2_meshes.cpp
} // namespace jc2

namespace
{
    // The folder of this executable ("" when unknown).
    std::filesystem::path executableFolder()
    {
#ifdef _WIN32
        std::wstring buffer(32768, L'\0');
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0 || n >= buffer.size())
            return {};
        buffer.resize(n);
        return std::filesystem::path(buffer).parent_path();
#else
        std::error_code ec;
        const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
        return ec ? std::filesystem::path() : self.parent_path();
#endif
    }

    // A game folder staged by tools/jc2_build.py (the release's launcher builds it on the player's PC) holds what the
    // build's absolute paths name in a developer's tree, beside the executable: the game's ELF (jc2.elf, SLUS_203.09
    // from the player's disc), the symbol map (jc2_symbols.txt), the mesh pack (jc2_meshes.pack) and the disc image
    // (disc.iso, or disc_patched.iso with the player's patches). Each is taken from there when present, so the folder
    // can be moved; --elf, --iso and --symbols still come first. Only a folder the stage step made (jc2_build.json): a developer's
    // build folder is left as it is. (The other BozoEngine ports' scheme.)
    void useStagedFolder(bozo::host::FreeOptions &options)
    {
        const std::filesystem::path here = executableFolder();
        std::error_code ec;
        if (here.empty() || !std::filesystem::exists(here / "jc2_build.json", ec))
            return;
        if (std::filesystem::exists(here / "jc2.elf", ec))
            options.elf = (here / "jc2.elf").string();
        if (std::filesystem::exists(here / "disc_patched.iso", ec))
            options.iso = (here / "disc_patched.iso").string();
        else if (std::filesystem::exists(here / "disc.iso", ec))
            options.iso = (here / "disc.iso").string();
        if (std::filesystem::exists(here / "jc2_symbols.txt", ec))
            options.symbolMap = (here / "jc2_symbols.txt").string();
        if (std::filesystem::exists(here / "jc2_meshes.pack", ec))
            jc2::setMeshPack((here / "jc2_meshes.pack").string());
    }
}

#ifdef JC2_WITH_WINDOW
static bool g_reports = true; // an error writes a report in the user folder and says so (not in a test run: below)
#endif

static int run(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // nothing lost when a run ends abruptly
    bozo::host::FreeOptions options;
    options.framePeriodCycles = 294912000 / 60;
    options.elf = JC2_DEFAULT_ELF;
    options.symbolMap = JC2_SYMBOL_MAP;
    options.iso = JC2_DEFAULT_ISO;
    useStagedFolder(options); // a release's game folder: jc2.elf, disc.iso, jc2_symbols.txt, jc2_meshes.pack beside it
    bool window = false;
#ifdef JC2_WITH_WINDOW
    window = true;
    bozo::app::setIdentity({"Jade Cocoon 2", "JC2_Recomp", "jc2-recomp", "SLUS_203.09"});
    bozo::app::WindowOptions windowOptions;
    bool mute = false; // no audio device: test runs stay silent (--mute, --hidden)
    windowOptions.title = "Jade Cocoon 2 - BozoEngine";
    windowOptions.width = 960;
    windowOptions.height = 720;
#endif
    options.frames = window ? 0 : 600;
    options.printGameOutput = true;
    std::string wav;     // the mixer's output recorded (16-bit stereo, 48 kHz)
    int scene = -1;          // --scene: ask the game for this scene (jc2_debug.cpp), at --scene-at's frame
    uint64_t sceneAt = 0;
    int battle = -1;         // --battle: fight this opponent (jc2_debug.cpp), at --battle-at's frame
    uint64_t battleAt = 0;
    bool battleGroup = false; // --battle-group: N is a battle group (the game's 2000), not a hunter
    std::vector<std::array<int, 3>> story; // --chapter, --story-flag, --scene-done, --forest-stage, --subarea
    std::string dumpRam; // EE RAM at the end of the run (a fault, the frame limit): the boundary to analyse offline
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc)
            options.frames = std::stoul(argv[++i]);
        else if (a == "--pad-script" && i + 1 < argc)
            options.padScript = argv[++i];
        else if (a == "--card-dir" && i + 1 < argc)
            options.cardDir = argv[++i];
        else if (a == "--elf" && i + 1 < argc)
            options.elf = argv[++i];
        else if (a == "--iso" && i + 1 < argc)
            options.iso = argv[++i];
        else if (a == "--symbols" && i + 1 < argc)
            options.symbolMap = argv[++i];
        else if (a == "--out" && i + 1 < argc)
            options.out = argv[++i];
        else if (a == "--wav" && i + 1 < argc)
            wav = argv[++i];
        else if (a == "--dump-ram" && i + 1 < argc)
            dumpRam = argv[++i];
        else if (a == "--profile-io")
            options.profileIo = true;
        else if (a == "--load-state" && i + 1 < argc)
            options.loadState = argv[++i];
        else if (a == "--load-state-at" && i + 1 < argc)
            options.loadStateFrame = std::stoul(argv[++i]);
        else if (a == "--save-state" && i + 1 < argc)
            options.saveState = argv[++i];
        else if (a == "--save-state-at" && i + 1 < argc)
            options.saveStateFrame = std::stoul(argv[++i]);
        else if (a == "--scene" && i + 1 < argc)
            scene = std::stoi(argv[++i]);
        else if (a == "--scene-at" && i + 1 < argc)
            sceneAt = std::stoull(argv[++i]);
        else if (a == "--battle" && i + 1 < argc)
            battle = std::stoi(argv[++i]);
        else if (a == "--battle-group" && i + 1 < argc)
            battle = std::stoi(argv[++i]), battleGroup = true;
        else if (a == "--battle-at" && i + 1 < argc)
            battleAt = std::stoull(argv[++i]);
        else if (a == "--chapter" && i + 1 < argc)
            story.push_back({0, std::stoi(argv[++i]), 1});
        else if ((a == "--story-flag" || a == "--clear-story-flag") && i + 1 < argc)
            story.push_back({1, std::stoi(argv[++i]), a == "--story-flag"});
        else if ((a == "--scene-done" || a == "--scene-not-done") && i + 1 < argc)
            story.push_back({2, std::stoi(argv[++i]), a == "--scene-done"});
        else if (a == "--open-exits")
            story.push_back({5, 0, true});
        else if (a == "--poke" && i + 1 < argc)
        {
            // ADDR,VALUE,FRAME (hex or decimal)
            const std::string v = argv[++i];
            const size_t c1 = v.find(','), c2 = v.find(',', c1 + 1);
            jc2::requestPoke(uint32_t(std::stoul(v.substr(0, c1), nullptr, 0)),
                             uint32_t(std::stoll(v.substr(c1 + 1, c2 - c1 - 1), nullptr, 0)),
                             std::stoull(v.substr(c2 + 1)));
        }
        else if (a == "--win-battles")
            jc2::requestWinBattles(true);
        else if (a == "--warp-exit")
            story.push_back({7, 0, true});
        else if (a == "--warp" && i + 1 < argc)
        {
            const std::string xz = argv[++i];
            const size_t comma = xz.find(',');
            const int x = int(std::stof(xz.substr(0, comma)) * 16.0f), z = int(std::stof(xz.substr(comma + 1)) * 16.0f);
            story.push_back({6, (x << 16) | (z & 0xFFFF), true});
        }
        else if (a == "--forest-stage" && i + 1 < argc)
            story.push_back({3, std::stoi(argv[++i]), 1});
        else if (a == "--subarea" && i + 1 < argc)
            story.push_back({4, std::stoi(argv[++i]), 1});
        else if (a == "--headless")
            window = false;
#ifdef JC2_WITH_WINDOW
        else if (a == "--no-vsync")
            windowOptions.vsync = false;
        else if (a == "--fullscreen")
            windowOptions.fullscreen = true;
        else if (a == "--capture-dir" && i + 1 < argc)
            windowOptions.captureDir = argv[++i];
        else if (a == "--capture-frame" && i + 1 < argc)
            windowOptions.captureFrames.push_back(std::stoull(argv[++i]));
        else if (a == "--quit-after" && i + 1 < argc)
            windowOptions.quitAfterFrames = std::stoull(argv[++i]);
        else if (a == "--window-size" && i + 1 < argc)
        {
            // The window's size (a --hidden run's captures: 1920x1080 for screenshots); a player's video.ini wins.
            int w = 0, h = 0;
            if (std::sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w > 0 && h > 0)
                windowOptions.width = w, windowOptions.height = h;
        }
        else if (a == "--hidden")
        {
            windowOptions.hidden = true; // a test run: the window never shows, captures read the offscreen picture
            mute = true;
        }
        else if (a == "--mute")
            mute = true;
#endif
        else
        {
            std::fprintf(stderr, "Usage: jc2-headless [--frames N] [--pad-script FILE] [--card-dir DIR] [--elf FILE]\n"
                                 "                    [--iso FILE] [--symbols FILE] [--out FILE] [--dump-ram FILE] [--profile-io]\n"
                                 "                    [--load-state FILE [--load-state-at FRAME]] [--save-state FILE --save-state-at FRAME]\n"
                                 "                    [--scene N [--scene-at FRAME]] [--battle N | --battle-group N [--battle-at FRAME]]\n"
                                 "                    story: [--chapter N] [--story-flag N] [--clear-story-flag N] [--scene-done N]\n"
                                 "                           [--scene-not-done N] [--forest-stage N] [--subarea N] [--open-exits] [--warp X,Z] [--warp-exit] [--poke ADDR,VALUE,FRAME] [--win-battles]\n"
                                 "                    window: [--hidden (silent too)] [--window-size WxH] [--mute] [--capture-dir DIR --capture-frame N ...] [--quit-after N]\n");
            return a == "--help" ? 0 : 2;
        }
    }
#ifdef JC2_WITH_WINDOW
    // JC2_AUDIO_STATS in a hidden run measures the queue on the real device, fed with silence (SDL's dummy device rounds
    // its waits down to whole milliseconds: no clock to measure against).
    const bool silentDevice = windowOptions.hidden && std::getenv("JC2_AUDIO_STATS");
    if (silentDevice)
        mute = false;
    // A played run leaves a trace: what it prints goes into <user folder>/logs (the launcher's "Open game logs",
    // RecompLauncher's Logs), and a crash writes <user folder>/crashes/crash-<time>.txt and says so. Until 0.2.0 neither
    // was on, so a game that stopped just closed, with nothing to send. A test run (--hidden) has them only with a user
    // folder of its own (PS2X_USER_DIR), so it never turns over the player's logs.
    const bool played = window && !windowOptions.hidden;
    g_reports = played || (window && std::getenv("PS2X_USER_DIR"));
    if (g_reports)
    {
        bozo::app::startLogging();
        bozo::app::installCrashHandler();
        std::fprintf(stderr, "[jc2] Jade Cocoon 2 %s, BozoEngine %s\n", JC2_VERSION, JC2_ENGINE_VERSION);
    }
    // A played run keeps its saves: the user folder's memory cards unless --card-dir names others.
    if (window && options.cardDir.empty())
        options.cardDir = bozo::app::userDirectory().string();
    // The player's video settings (video.ini in the user folder, the F2 Video tab): window size and mode, render scale
    // (the 3D's resolution), anti-aliasing, texture filtering and widescreen. A test run (--hidden) keeps the defaults
    // and the environment (PS2X_WIDESCREEN), so a player's settings never change what a test sees.
    if (window && !windowOptions.hidden)
    {
        bozo::app::video::offerWidescreen(true);
        bozo::app::video::loadAtStartup(windowOptions.width, windowOptions.height);
        windowOptions.videoSettings = true;
        fitWindowToPicture(bozo::app::video::edited()); // video.ini's widescreen with a 4:3 size: opened 16:9
        static bool startWide = bozo::app::video::edited().widescreen;
        startWide = bozo::app::video::edited().widescreen;
        jc2::setWidescreenSource(
            []
            {
                const bozo::app::video::Shared shared = bozo::app::video::shared();
                return shared.open ? shared.applied.widescreen : startWide;
            },
            bozo::app::setPictureAspect);
    }
    else if (window)
        jc2::setWidescreenSource(nullptr, bozo::app::setPictureAspect);
#endif
    // The GS's colour arithmetic (Renderer::setGsArithmetic): texel x colour / 128 and the fog's / 256 truncated, as the
    // GS computes them (the models fog with F = 255, which takes a level off). Exact, the Arena read 1.7 levels brighter
    // than PCSX2; truncated, 0.2 darker. The additive blend stays exact (setGsAdditiveArithmetic off): truncated a layer
    // at a time, the Throne Room's candle glows came out 5-10 levels dimmer than PCSX2's (docs/RECOMP_NOTES.md).
    // JC2_GS_ARITHMETIC=0: exact.
    {
        const char *e = std::getenv("JC2_GS_ARITHMETIC");
        bozo::render::Renderer::instance().setGsArithmetic(!(e && *e == '0'));
    }
    // The GS's alpha blend in bytes (Renderer::setGsAlphaArithmetic): (Cs - Cd) x As / 128 + Cd truncated, as the GS
    // ends each ALPHA 0x44 layer. The Wind Forest's dust image (thousands of faint squares a frame) builds up as on the
    // console, where rounding each layer to nearest came out 7% brighter (docs/RECOMP_NOTES.md). JC2_GS_ALPHA=0: exact.
    {
        const char *e = std::getenv("JC2_GS_ALPHA");
        bozo::render::Renderer::instance().setGsAlphaArithmetic(!(e && *e == '0'));
    }
    options.realTime = window;
#ifdef JC2_WITH_WINDOW
    if (windowOptions.hidden && !std::getenv("JC2_NO_LOCKSTEP"))
        options.realTime = false; // a test run keeps the EE's clock (below)
#endif
    // A frame that waits several fields (a load, a battle's start: up to 230 ms) keeps all its sound, held for the time
    // the console took (onFrame's pacer.hold), and a PC below 60 frames a second still makes a second of sound a second.
    options.holdLeaps = options.realTime;
    options.hostTimeClock = options.realTime;
    options.gameTag = "SLUS-20309";
    jc2::setDiscImage(options.iso);
    bozo::host::FreeHost host(options);
    bozo::ee::Dispatcher d(host);
    d.setFunctions(jc2_function_table, jc2_function_count, jc2_resume_table, jc2_resume_count);
    // The code overlays: a module's code is called only while its header is at its load address.
    for (size_t k = 0; k < jc2_overlay_count; ++k)
    {
        const Jc2Overlay &o = jc2_overlays[k];
        d.runtime().functions.addModule(o.load, o.end, d.runtime().memory.ram() + o.load,
                                        std::vector<uint8_t>(o.identity, o.identity + 64), o.functions, *o.count,
                                        o.resume, *o.resumeCount);
    }
    bozo::port::Registry registry;
    jc2::install(d.runtime(), registry);
    jc2::installDraw(d.runtime(), registry);
    jc2::installMenu(registry);
    jc2::installMeshes(d.runtime(), registry);
    jc2::installDebugOverrides(registry);
    jc2::installIpu(registry);
    // JC2_TRACE_SIF=1: the IOP modules the game asks for and the RPC services it binds.
    const bool traceSif = std::getenv("JC2_TRACE_SIF") != nullptr;
    jc2::installAudio(host.libraries(), traceSif);
    jc2::installUploads(host.libraries(), d.runtime().memory.ram());
    // A disc read finishes after the drive's time, its callback then: the title menu clears its glow texture's
    // pointer right after asking for it and counts on the read's callback setting it later (otherwise the menu's
    // records land in a zero-size block and the save loaded there fails its check).
    host.libraries().cd.timedCompletion = true;
    jc2::installLoadSync(host.libraries());
    // Save states: JC2's own part (the engine saves its runtime, libraries and host).
    host.stateSections()->add({"jc2",
                               [&](bozo::state::Archive &a) {
                                   jc2::portState(a, d.runtime());
                                   jc2::audioState(a);
                                   jc2::meshesState(a);
                                   jc2::uploadsState(a); // last: older states end before it
                                   if (a.loading())
                                       jc2::reset2D();
                               },
                               [] { return jc2::audioUnsaveable(); }});
    std::string error;
    if (!host.setUp(d, jc2_external_table, jc2_external_count, &registry, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
#ifdef JC2_WITH_WINDOW
        if (g_reports)
            bozo::app::reportFatal(error);
#endif
        return 2;
    }
    jc2::installDebug(d.runtime().memory.ram(), [](const std::string &message)
    {
#ifdef JC2_WITH_WINDOW
        bozo::app::notify(message);
#else
        (void)message;
#endif
    });
    if (scene >= 0)
        jc2::requestScene(scene, sceneAt);
    if (battle >= 0)
        jc2::requestBattle(battle, battleAt, battleGroup);
    for (const auto &e : story)
        jc2::requestStory(e[0], e[1], e[2] != 0);
    bozo::audio::WavWriter recording;
    if (!wav.empty() && !recording.open(wav))
    {
        std::fprintf(stderr, "cannot open WAV %s\n", wav.c_str());
        return 2;
    }
#ifdef JC2_WITH_WINDOW
    // A hidden run (captures, tests) is reproducible: the game holds at each capture frame until the window has captured
    // it (WindowOptions::onCaptured), and the EE keeps its own clock (options.realTime above). The frame's picture is
    // published before the frame counts as ended (jc2_port.cpp's frameWait), so while the game holds there the window's
    // latest picture is that frame's and its frames-ended count is that frame. Without the hold a capture was the
    // picture of the frame asked or of the next, as the window's thread came round: the Water Orb room's capture at
    // 399050 was one or the other from run to run (its candle glows, crystals and portal a frame of animation apart),
    // with the same binary under another file name; and in real time the host charged cycles to the game whenever the
    // PC lagged two fields behind. (Not the engine's lockstep: a movie publishes its picture besides the frame's, two a
    // frame, and its window waited a second on the second.) JC2_NO_LOCKSTEP=1: as before.
    std::atomic<uint64_t> captured{0};
    std::vector<uint64_t> holdAt;
    const bool lockstep = window && windowOptions.hidden && !std::getenv("JC2_NO_LOCKSTEP");
    if (lockstep)
    {
        holdAt = windowOptions.captureFrames;
        std::sort(holdAt.begin(), holdAt.end());
        // JC2_CAPTURE_READS=1: each capture's frame with the pad read count (the game holds there, so it is stable).
        static const bool showReads = std::getenv("JC2_CAPTURE_READS") != nullptr;
        windowOptions.onCaptured = [&captured](uint64_t frames) {
            if (showReads)
                std::fprintf(stderr, "[jc2:capture] frame %llu at pad read %u\n", (unsigned long long)frames,
                             jc2::padReads());
            captured.store(frames, std::memory_order_release);
        };
    }
    bozo::app::FramePacer pacer;
    pacer.setPaced(window);
    bozo::app::DevicePad devices;
    bozo::app::AudioOptions audioOptions;
    audioOptions.stats = std::getenv("JC2_AUDIO_STATS") != nullptr; // queue, underruns and drops every 2 s
    bozo::app::AudioDevice audio(audioOptions);
    if (window && options.padScript.empty())
        host.libraries().pad.input = &devices;
#endif
    // The port's options in the game's Options page (jc2_menu.cpp): its pad wrapped, the video settings and the way out.
    jc2::installPadClock(host.libraries().pad);
    jc2::installMenuPad(host.libraries().pad);
    {
        jc2::MenuHost menu;
        menu.quit = [&] { host.requestStop(); };
#ifdef JC2_WITH_WINDOW
        if (window && !windowOptions.hidden)
        {
            namespace video = bozo::app::video;
            // Each row: its values, and the settings they stand for.
            static const float scales[] = {1.0f, 1.5f, 2.0f, 3.0f, 4.0f};
            static const int samples[] = {0, 2, 4, 8}, smoothing[] = {0, 1, 4, 16}, rates[] = {0, -1};
            auto settings = [] {
                const video::Shared shared = video::shared();
                return shared.open ? shared.applied : video::edited();
            };
            auto nearest = [](auto value, const auto &table) {
                int best = 0;
                for (int k = 0; k < int(std::size(table)); ++k)
                    if (std::abs(double(table[k]) - double(value)) < std::abs(double(table[best]) - double(value)))
                        best = k;
                return best;
            };
            menu.video = [=] {
                const video::Settings s = settings();
                return std::vector<jc2::MenuChoice>{
                    {"Widescreen", {"Off", "On"}, s.widescreen ? 1 : 0},
                    {"Resolution", {"1x", "1.5x", "2x", "3x", "4x"}, nearest(s.renderScale, scales)},
                    {"Anti-alias", {"Off", "2x", "4x", "8x"}, nearest(s.antiAliasing, samples)},
                    {"Textures", {"As PS2", "Smooth", "Smooth 4x", "Smooth 16x"}, nearest(s.textureSmoothing, smoothing)},
                    {"Display", {"Window", "Full screen", "Borderless"}, int(s.mode)},
                    {"Frame rate", {"60", "Monitor"}, s.frameRate == -1 ? 1 : 0},
                };
            };
            menu.setVideo = [=](int row, int value) {
                video::Settings s = settings();
                switch (row)
                {
                case 0: s.widescreen = value == 1; break;
                case 1: s.renderScale = scales[value]; break;
                case 2: s.antiAliasing = samples[value]; break;
                case 3: s.textureSmoothing = smoothing[value]; break;
                case 4: s.mode = video::WindowMode(value); break;
                case 5: s.frameRate = rates[value]; break;
                default: return;
                }
                video::post(s, true); // applied at the window's next frame, and saved to video.ini
            };
        }
#endif
        jc2::setMenuHost(std::move(menu));
    }
    host.onAudio = [&](uint64_t, const int16_t *pcm, size_t count)
    {
        if (recording.isOpen())
            recording.write(pcm, count);
#ifdef JC2_WITH_WINDOW
        static const std::vector<int16_t> silence(2 * 48000);
        if (window && !mute)
            audio.push(silentDevice && count <= 48000 ? silence.data() : pcm, count);
#endif
    };
    // The log of a played run keeps its last lines for a crash report, not a line a second.
#ifdef JC2_WITH_WINDOW
    const bool logFrames = !played;
#else
    const bool logFrames = true;
#endif
    std::string fatal; // why the game stopped, when it was an error (told once the window is gone)
    host.onFrame = [&](uint64_t f, const R5900Context *ctx)
    {
        jc2::debugFrame(d.runtime().memory.ram(), f);
#ifdef JC2_WITH_WINDOW
        pacer.hold(host.leapHoldSeconds());
        pacer.frameEnd();
        // Widescreen switched (Options > Video or the F2 tab): the window takes the picture's shape.
        if (window && !windowOptions.hidden)
        {
            static int lastWide = -1;
            const bozo::app::video::Shared shared = bozo::app::video::shared();
            if (shared.open)
            {
                if (lastWide != -1 && lastWide != int(shared.applied.widescreen))
                {
                    bozo::app::video::Settings s = shared.applied;
                    if (fitWindowToPicture(s))
                        bozo::app::video::post(s, true);
                }
                lastWide = int(shared.applied.widescreen);
            }
        }
        if (lockstep && std::binary_search(holdAt.begin(), holdAt.end(), f + 1)) // f + 1: the frames ended
        {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (captured.load(std::memory_order_acquire) < f + 1 && std::chrono::steady_clock::now() < limit)
                std::this_thread::yield();
        }
#endif
        if (logFrames && f % 60 == 0)
            std::printf("[jc2] frame=%llu pc=%x cycles=%llu\n", (unsigned long long)f, ctx->pc,
                        (unsigned long long)d.now());
    };
    auto play = [&]() -> int
    {
#ifdef JC2_WITH_WINDOW
        if (window && !mute)
            audio.open();
#endif
        uint64_t frames = 0;
        try
        {
            frames = host.run();
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "[jc2] native failure: %s\n", e.what());
            fatal = e.what();
            return 1;
        }
        if (!dumpRam.empty())
            if (FILE *f = std::fopen(dumpRam.c_str(), "wb"))
            {
                std::fwrite(d.runtime().memory.ram(), 1, 0x2000000u, f);
                std::fclose(f);
            }
        std::printf("[jc2] frames=%llu end=%s\n", (unsigned long long)frames, host.endReason().c_str());
        const auto &stats = host.stats();
        std::printf("[jc2] compatibility: %llu register accesses, %llu unknown; %llu native VU0 calls\n",
                    (unsigned long long)stats.ioAccesses, (unsigned long long)stats.ioUnknown,
                    (unsigned long long)stats.vu0Calls);
        std::printf("[jc2] calls: %llu kernel, %llu library, %llu port overrides\n", (unsigned long long)stats.kernelCalls,
                    (unsigned long long)stats.libraryCalls, (unsigned long long)stats.overrideCalls);
        // JC2_CALL_STATS=1: the native library calls by function, most first.
        if (std::getenv("JC2_CALL_STATS"))
        {
            std::vector<std::pair<uint64_t, std::string>> byName;
            for (const auto &[name, count] : stats.libraryByName)
                byName.emplace_back(count, name);
            std::sort(byName.rbegin(), byName.rend());
            for (const auto &[count, name] : byName)
                std::printf("[jc2:lib] %10llu %s\n", (unsigned long long)count, name.c_str());
        }
        for (const auto &[name, count] : stats.unanswered)
            std::printf("[jc2] unanswered: %s x%llu\n", name.c_str(), (unsigned long long)count);
        for (const auto &[site, counts] : stats.ioSites)
            std::printf("[jc2:io] pc=%08x address=%08x reads=%llu writes=%llu %s\n", site.first, site.second,
                        (unsigned long long)counts[0], (unsigned long long)counts[1], host.functionAt(site.first).c_str());
        if (host.endReason().rfind("FAULT:", 0) != 0)
            return 0;
        fatal = host.endReason();
        return 1;
    };
#ifdef JC2_WITH_WINDOW
    if (window)
    {
        bozo::app::Game game;
        game.run = play;
        game.stop = [&] { host.requestStop(); };
        game.framesEnded = [&] { return host.framesEnded(); };
        game.saveState = [&](int slot) { host.requestSave(bozo::app::stateSlotPath(slot)); };
        game.loadState = [&](int slot) { host.requestLoad(bozo::app::stateSlotPath(slot)); };
        host.onStateMessage = [](bool, const std::string &message)
        {
            std::fprintf(stderr, "[state] %s\n", message.c_str());
            bozo::app::notify(message);
        };
        const int result = bozo::app::runWindow(windowOptions, game, &devices);
        recording.close();
        if (!fatal.empty() && g_reports)
            bozo::app::reportFatal(fatal);
        bozo::app::flushLog();
        return result;
    }
#endif
    const int result = play();
    recording.close();
    return result;
}

int main(int argc, char **argv)
{
#if defined(JC2_WITH_WINDOW) && defined(__linux__)
    // WSL: its X server has no DRI3, so Mesa draws on the CPU (llvmpipe) unless told to use the GPU through Direct3D 12
    // (/dev/dxg); the game then runs below 60 frames a second and its sound starves. A GALLIUM_DRIVER of the player's
    // own is kept.
    if (access("/dev/dxg", F_OK) == 0)
        setenv("GALLIUM_DRIVER", "d3d12", 0);
#endif
    try
    {
        return run(argc, argv);
    }
    catch (const std::exception &e)
    {
        std::fprintf(stderr, "[jc2] setup failure: %s\n", e.what());
#ifdef JC2_WITH_WINDOW
        if (g_reports)
            bozo::app::reportFatal(e.what());
#endif
        return 1;
    }
}
