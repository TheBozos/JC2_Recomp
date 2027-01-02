# Jade Cocoon 2 (NTSC-U, SLUS-20309) recompilation notes

## The disc

| File | Notes |
|---|---|
| `SLUS_203.09` | SHA-1 `fa778a8dcb5a16e8146976fe4ab444856f04c47b`, stripped (empty `.symtab`), one 6 MB `WAX` segment at `0x00100000`, entry `0x00100008` |
| `CDDATA.000` / `CDDATA.LOC` | 1.3 GB data archive and its index |
| `IRX/` | `IOPRP23.IMG`, Sony modules (`LIBSD`, `MCMAN/MCSERV`, `PADMAN`, `MTAPMAN`, `SIO2MAN`), HDD stack (`ATAD`, `DEV9`, `HDD`, `PFS`), i.mode (`IMODEDRV`, `IMODEMAN`, `M2IMODE`), and Genki's own `M2IOPSYS`, `M2SOUND`, `MODHSYN`, `MODMIDI`, `UAMAN` |
| `MOV/`, `VOICE/` | movies and voice streams |

`SYSTEM.CNF` sets `HDDUNITPOWER = NICHDD`, so the game may probe the HDD.

## Pipeline (BozoEngine, since 2026-11-15)

The port is built on BozoEngine (TheBozos/BozoEngine, the `BozoEngine` submodule). Everything is made at build time
from the player's own files in `game/`, into `build/`:

1. `tools/jc2_bozo_prepare.py`: `SLUS_203.09` with its code spans described as sections (`0x100000-0x4D8800`,
   `0x4E3768-0x4E3E80`, `0x6B2B00-0x6B9310`; the VU1 microcode and the data left out), and the Ghidra function map as
   explicit entries (`recomp/ghidra/jc2_functions.csv`).
2. `bozo-externals` with `recomp/jc2_symbols.txt` (what BozoEngine answers) and the port's registrations
   (`tools/jc2_bozo_overrides.py` reads them from `runtime/jc2_*.cpp`).
3. `bozo-recomp`: 75,380 functions, 0 untranslated instructions.
4. `tools/jc2_bozo_audio.py`: the IOP modules the game talks to, compiled offline to native C++ (BozoEngine's
   `tools/native_irx`): `LIBSD`, `MODMIDI`, `MODHSYN`, `UAMAN`, `IMODEMAN`, `M2IOPSYS`, `M2SOUND`, `M2IMODE`.
5. `jc2-headless` (no window yet): `cmake -S . -B build/bozo_game -G Ninja && cmake --build build/bozo_game`.

The log's first weeks describe the earlier build, on an outside recompiler and its runtime; that build and its
scripts were removed from the repository on 2026-11-23.

## Log

### Day 0 (2026-10-27)

- The earlier recompiler at `c0b08a0`; it already has `58b5c8b`, `02398e0`, `9dc213a`, `ebc558a` and `281f7d9`.
- `ps2_analyzer`: 244 SDK functions to stub, 324 recognised without a runtime handler, 40 jump tables.
- Ghidra headless: 72,636 entries. The first recompile had 69,751 unhandled instructions, all in data
  (0x500000 and up) that shares the code's segment. `tools/filter_ghidra_map.py` drops the entries in the data spans
  (`ghidra.sh` runs it); the recompile is then clean: 72,296 functions, 252 stubs, 0 errors, 6,044 unresolved
  JR/JALR handled by fallback entries. `ps2_vu_aot`: 9 VU1 microcode fragments.
- Code ranges: `0x00100000-0x004E3E80` (ends with a kernel-mode handler at `0x4E3DE8`, `lui k0,0x8007` / `eret`,
  probably copied into kernel memory) and `0x006B2C10-0x006B9310`.
- **Overlays:** the ELF carries ~1,390 zero-size LOAD segments at `0x00940000` (memsz 0x800-0x16800), so the game
  loads code there at runtime. That code is not in the ELF and is not recompiled yet.
- Runner build: 16 min at -j16 (2,468 steps), debug info split off.

## Boot

1. `SetupHeap base=0x97e800`, then at once `[guest-branch:missing-target] JALR 0x10dc04 -> 0x6b2b00`: crt0 runs the
   static constructors (table `0x6B9310-0x6B9764`, 277 pointers) and the first one, `0x6B2B00`, was in a range the
   map filter had dropped as data. The late code block starts at `0x6B2B00` (a pointer table and zero padding before
   it), not at `0x6B2C10`; every other constructor was already in the code ranges. Filter fixed; `ghidra.sh` now keeps
   the unfiltered export in `build/ghidra/functions_unfiltered.csv`.
2. The constructors run; `SifInitRpc`, thread 2 (entry `0x150A60`, priority 4), two GS clear packets and display
   uploads. Then the main thread spins at `0x1249B0`: `FUN_00124910` binds cdvdfsv RPC `0x8000059A`
   (`CD_SERVER_DISKREADY`) and retries while `client->server` stays 0. Nothing serves it: the game binds it before
   any IOP reset or module load, so it expects the boot ROM's CDVDFSV, and the analyzer did not recognise this
   function. It is libcdvd's `sceCdDiskReady` (mode in a0, `sceSifCallRpc` at 0x11CFC8, returns the reply word), now
   stubbed to the runtime's handler. The other cdvdfsv binders: `0x80000592` in `sceCdInit` and `0x80000597` in
   `sceCdSearchFile` (both stubbed); `0x80000595` (0x1241A8) and `0x80000593` (0x1244C0) are only called from stubbed
   functions.
3. Past the disc check: `sceCdSearchFile("\CDDATA.LOC;1")` (lsn 0x100000, 0x14814 bytes) and `sceCdRead` of its 42
   sectors to `0x97F1E0` from the loader thread (2, `0x150A60`). The main thread then waits in `WaitSema`
   (`0x119F20`, called from `0x485BD0` on the semaphore its argument points to) for the rest of the run.
   Inlined-stub scan (FFOP's generic recompiler bug: a stub address turned into a goto label): 0 in JC2.
4. Why it waits (boots 4-5, `PS2X_STATE_DUMP` and `JC2_TRACE_SYNC=1`): both EE threads wait on semaphore 4, and
   the IOP has run no instruction (JC2 loads no module yet). Semaphore 4 (`0x6C4764`) is the loader's mutex and
   semaphore 5 (`0x6C4768`) its request event; the helpers are wait `0x485BD0(&id)` and signal `0x485C30(&id, isr)`.
   The loader (thread 2) takes the mutex and issues `sceCdRead`; the HLE completes it at once and queued the
   `sceCdCallback` function `0x1509E0` as an interrupt, which ran on top of the loader (thread=2, ra=0) before
   `sceCdRead` returned. Its first step is to take the mutex the loader holds: deadlock, and the main thread queues
   behind it. On hardware `sceCdInitEeCB` gives libcdvd a callback thread, which just waits for the release; the
   runtime's `sceCdInitEeCB` did nothing. Fork fix on `jc2/cd-callback-thread`: `sceCdInitEeCB(priority, stack,
   size)` creates that thread, and read completions start the callback on it (one at a time).
5. Boot 6, on the fix: the CD callback now runs on its own thread (3), and the first overlay image is captured
   (`build/overlays/ovl_fa0b7fafeef6b3f2.bin`, 0x40000 bytes at 0x940000). Still stuck, differently: the loader
   (2) waits on semaphore 5 while it holds mutex 4, and the callback, which signals 5, waits for 4 (main too).
   Just before, the loader's `SignalSema(4)` (`0x485C30` from `0x15036C`) returned -1, a signal refused as over
   the maximum: if the runtime has the wrong maximum for 4, a release is lost there. Boot 7 traces `CreateSema`.
6. Boot 7 (`CreateSema` traced): semaphores 1-4 are all `init 1, max 1` (4 from `0x485B10`, the mutex). The
   runtime reads them right; JC2 just signals over the maximum as a matter of course (the first `SignalSema`, on
   3, already returns -420 `KE_SEMA_OVF`). With the maximum enforced, the loader's release-before-take of mutex 4
   is dropped, it then holds the only token while it waits on 5, and the callback, which signals 5, can never
   take 4: a deadlock that does not depend on timing. The retail game runs, so the EE kernel most likely does not
   cap the count. Fork branch `jc2/ee-sema-overflow`: EE `SignalSema` counts past `max_count` (IOP untouched).
   Merged to main as 5b67c2b. Boot 12 still logs it for semaphores 3 and 4.
7. Boots 8-10: M2IOPSYS binds the EE servers 0x10001/0x10003 (IOP -> EE RPC, merged) and needs the EE -> IOP
   handoff (`jc2/ee-iop-handoff`, local, tests in, not pushed). Then EE thread 1 ends with pc 0, ra 0.
8. Boots 11-14, why main ends. Not the scene loop: its state (`0x6C47B0`) stays 0, and main never calls `0x15C140`.
   Main's first call `0x15C0E0` saves ra (0x141D28) at 0x1FFFFE0 (its sp, main's stack is 0x1F00000-0x2000000),
   runs `0x15B780`, `0x15C210` and `0x165390` to the end, then returns to 0: the slot was zeroed meanwhile, by thread
   1 itself (boot 13, `JC2_WATCH`). Boot 14 (`JC2_GUARD`, a guard page on that host page) names the writer:
   `ps2_syscalls::ReferThreadStatus` (Thread.cpp:375, `*status = {}`), once per frame (every ~4.92M EE cycles), with
   its status struct at about 0x1FFFFD0. That is a handler's frame on an invocation stack: interrupt, alarm and
   callback invocations queued with sp 0 get `EeScheduler::invocationStackTop()`, which takes stacks from
   `PS2Runtime::reserveAsyncCallbackStack`, and those start at `m_asyncCallbackStackTop = PS2_RAM_SIZE`.
   `configureReservedMemory`, which would lower that top and set a floor, has no caller. So the first
   invocation stack is 0x1FFC000-0x1FFFFF0: the top of main's stack. JC2's per-frame handler (the vblank
   interrupt, or its alarm) writes over main's frames. Fix to make in the fork: keep the invocation stacks out of
   the main thread's stack, either by calling `configureReservedMemory` with a region below the main stack (the
   ELF's `SetupThread` stack/size give it), or by reserving them from the guest heap. Any port whose main stack is
   at the top of RAM (SetupThread stack -1) can be hit the same way.

## Overlays (plan)

- The ELF has no code for `0x940000`: no `lui 0x94`, no `jal` into it, and the data words that point there look like
  asset data. The overlays come from `CDDATA.000` at run time and are reached through registers.
- The fork recompiles overlays as modules (README "Overlay modules"): wrap each image into an ELF at its load
  address, map it with Ghidra, recompile with `module_name` / `module_load` / `module_guard_size`; at run time an
  address with no main-ELF function resolves in the module whose guard bytes match guest memory.
- To do once boot reaches them: capture each image as the game loads it (SCTPT2 does an overlay capture too), then
  one module per image.

## For later (room findings)

- Below the field rate: TMB's vblank hold (fork `346ccc9`, `EeScheduler::setVBlankHold`/`setVBlankHoldLimit`): a game
  override turns it on when the frame's work starts after its vblank wait and off when processing ends, so a frame
  just over 16.7 ms does not wait a whole extra field. Hook points to find in JC2 once it renders.
- Risky HLE (FFOP): `sceVif1PkOpenDirectCode`/`CloseGifTag`/`AddGsAD` broke packets in FFOP; JC2 binds none of them.
- Heap corruption suspect (room, FFOP): if the runtime switches EE threads where hardware never would, two threads
  can carve the same newlib chunk (`__malloc_lock` is a no-op in many PS2 builds). JC2 has a second thread from
  boot (entry `0x150A60`): suspect it first if JC2 shows overlapping allocations.
- To pick up: fork main `0a62202b..61788601` (VU1 AOT about 2.8x faster on the exact path; SC3 40 -> 60 fps). Update
  the submodule, rerun `scripts/recomp.sh` (ps2_vu_aot), full rebuild. Batched with the next runtime change.
- If JC2 dies with "EE invocation stack space exhausted" (VP2S): `EeScheduler::invocationStackTop` keeps one 16 KiB
  stack per (thread, nesting depth) forever, from the reserved range past its HLE pools; enlarge the range.
- Possible generic VU1 race (FFOP, after main's vu1/aot-speed): an intermittent endless microprogram with garbage
  lower ops, as if a fragment was not refreshed after an upload. If JC2 hits a VU1 stall, dump VU1 code memory.
- With `jc2/ee-sema-overflow` (sc3-port): a vblank or interrupt handler that `iSignalSema`s a max-1 semaphore every
  field now accumulates signals while its waiter is late, so the waiter catches up back to back. Doubled game
  ticks after a hitch would point here.
- Sound, expected later (FFOP, room): LIBSD `sceSdVoiceTrans`/`sceSdBlockTrans` stuck busy (-201) and a sound thread
  waiting forever on a semaphore, as if the SPU2 DMA completion interrupt (IOP DMA 4/7) or the handler set with
  `sceSdSetTransIntrHandler` never fires. JC2 loads Sony LIBSD (and Genki's M2SOUND/MODHSYN/MODMIDI on top).
- Renderer (BaldHuman, 2026-10-27): paraLLEl-GS is to be dropped from every port, JC2 included, once sc3-port's GPU
  renderer (gs/gpu-renderer) is done. Do not make JC2 depend on paraLLEl-GS; check JC2 on the CPU renderer and the
  new GPU renderer.
- Known main regression (room, 2026-10-27): merge `6dd26a0` (`sctpt2/ipu-in-dma`) gives VP2S a black screen; fix on
  `sctpt2/ipu-release`. JC2's local integration tree is on `6dd26a0`: a frozen screen around movies points here first.
- Room regression harness (sc3-port, `tools/port_regress.sh` on `tools/port-regress`): each port provides
  `scripts/regress.sh <build-dir> <out-dir>` writing `<out-dir>/summary.txt` (key=value: port, recompiler, route_reached,
  exit ok|hang|crash|timeout, duration_s, frames_presented, fps_mean, fps_p10, frames_over_25ms,
  gs_frames_per_5s_median/min, spu2_underruns, error_lines, warning_lines; NA when unknown), `last_frame.png` and
  `run.log`. To add for JC2 once it reaches a scripted scene.
- `ffop/iop-module-start-thread` (FFOP, coming): IRX start routines run on a loader thread, so waits inside them (LIBSD's)
  block instead of returning -418. Also covers the IOP -> EE RPC WAIT call made outside any IOP thread, which
  `jc2/iop-to-ee-rpc` can only log. Pick it up when it lands.

## Missed functions to look for (VP2S, 2026-10-28)

Each one hangs only when the game first calls it: the runtime logs `[guest-branch:missing-target]` and the thread
goes dormant. (1) C++ this-adjusting thunks (`j method` + `addiu a0,a0,-N` + 2 nops, 16-aligned) after .text,
before the vtables; (2) one-instruction virtual methods (`jr ra` + delay slot, padded) in the same place;
(3) branch targets that cross into another function (needs its own entry); (4) overlay modules not on the disc
in a form found statically: hook the game's module init and save them at run time (JC2: 0x940000); (5) a CMake
`file(GLOB)` of module dirs without `CONFIGURE_DEPENDS` leaves new modules out of the link. Scans:
VP2S_Recomp `tools/find_entry_points.py`, `tools/wrap_elf.py`.

## Display and movies (boots 16-29, jc2/native)

- Zoomed/cropped intro and menu: JC2 calls `sceGsSetDefDispEnv(640x224)` before `sceGsResetGraph(interlace,
  frame)`. libgraph builds the display from its parameters, whose defaults (`0x4E2AF0`: 1, 2, 1) are already
  interlaced NTSC frame mode, so DH is 447; the runtime stub read SMODE2 (still 0) and wrote DH 223, and the
  presenter showed the top 112 lines doubled. Fork fix cfbdc01 (stub takes the mode from `g_gparam`).
- The intro story, the title and the long dark part after it are all one movie, `MOV/ADV0.PSS` (one decoder
  instance, 2700 pictures, ~90 s at 30 fps). Each picture is uploaded as 1120 16x16 IMAGE transfers (CT32, TBP
  0x2520) and drawn as one sprite over the 640x224 frame. The dark part's pictures are dark as decoded (GS trace
  `build/gs/dark28.gsr`, rebuilt uploads); not checked against a real console yet. START at the title opens the
  main menu; idling on the menu starts the 3D demo.
- Tools: `PS2X_GS_RECORD` + `tools/gs_trace_dump.py` (decode a trace, rebuild uploads), `ps2_gs_replay --present`
  (picture as the window shows it), `PS2X_MPEG_TRACE_LIMIT`, `PS2X_PAD_SCRIPT` (START opens the menu, not CROSS).

## Sound

- Default SPU2 path: white noise (24k zero crossings/s, RMS 18900 flat, clipping). `PS2X_SPU2_WALLCLOCK=1`
  (now the default in `scripts/run.sh`): music, but ~277 AutoDMA underruns per 75 s (`iop_spu2.cpp`
  `fillInputHalf`): the IOP driver restarts core0's AutoDMA late because the IOP only advances with the EE. The
  fix is the IOP on the PC clock (native layer 2, not written yet).

## Native path, boots 30-51 (2026-10-29 night)

- Native IOP: all 13 IRX recompiled (`scripts/iop_recomp.sh`, fork `tools/iop_recomp.py` from
  `jc2/iop-recomp-scan`: pointer-reached functions, prologues after a function end), `PS2X_IOP_NATIVE=1` by
  default; boot 33 compared them with the interpreter by behaviour: identical SPU2 counters (key-ons, AutoDMA
  bytes, underruns, peak) and identical sound loudness. `PS2X_IOP_NATIVE_CHECK=1` reported nothing, but it only
  checks TMB's voice search (VP2S, 2026-10-29), so it says nothing for JC2's modules. Export the variables: a bare `VAR=1 cmd` inside another `bash -c` did not reach the runner (boot 31).
- Sound: `PS2X_SPU2_WALLCLOCK=1` + `PS2X_IOP_WALLCLOCK=1` by default; the 230 "AutoDMA underruns" per 75 s leave
  no silent gap in the output (boots 33, 37).
- Native GS: `PS2X_GS_RENDERER=native` by default. Fork fix 732b622: the backend wrote depth through
  `gl_Position.z = z*2-1`, which collapses small Z; JC2's movie sprite (Z 1 over a Z 0 clear, ZTST GREATER) was
  dropped. Captures from the native backend are 1280 wide with a white right half (capture buffer, not the screen).
- Movies: libmpeg's `sceMpegIsEnd` (0x118108) was missed by the analyzer; left native it read libmpeg state the HLE
  never sets, so the opening movie never ended (manual stub in the TOML).
- Code overlays: 1383 CodeWarrior `MWo3` modules in CDDATA.000 (`tools/find_overlays.py`; slots 0x940000 (559),
  0x963000 (347), 0x967000, 0x96A800, 0x96B000, 0x972000, 0x976800). `scripts/overlays.sh`: VP2S_Recomp's
  `wrap_elf.py`, `tools/overlay_functions.py` (function map without Ghidra), ps2_recomp module mode (guard: the 64-byte
  header with the module's name) into `generated/overlays/`; one 23-minute build. 1368 build; 15 `SC_*` modules
  (non-empty constructor table) still fail in wrap_elf/ps2_recomp.
- Main ELF: 99 functions reached only through pointers or from overlays added to `entry_points`
  (`tools/overlay_main_targets.py`; boot 46 stopped at 0x194FB0, a leaf after `jr ra; addiu sp` + padding).
- `scripts/recomp.sh` keeps `generated/iop` and `generated/overlays` (`tools/sync_tree.py --keep`).
- Now (boot 48-51): New game -> opening movie -> first in-game 3D scene (the hero with his portrait, no text box),
  which never moves on: no button changes it (boot 50), the main thread runs its scene loop, the loader idles, the
  sound driver (IOP RPC 0x10000, fno 0x102, server 0xAE3E0 in M2SOUND) is polled every frame and the EE keeps
  sending audio data over SIF DMA. Hypothesis: the scene waits for a voice stream to end. Not confirmed.
- First in-game scene (boots 52-56): overlay m2esA001's script (0x940710, run every frame) is a list of command
  calls (0x1EB5D0 for most, interpreter with a jump table at 0x6944A0; also 0x1F4B20, 0x1F3390), each returning
  non-zero while running (the script then yields). It stops at command 0xCB (handler 0x1F0DC4): done when the global
  0x879FAC == 2 (a three-way cursor kept by 0x48BD20, Left/Right; that routine never runs in this scene) or when
  0x477C50(0) returns 0 (0x41DA80: status of one of four slots in a table at 0x8B9860, probably memory-card
  ports/slots). Meanwhile the game finds no save (`GetDir '/BASLUS-20309MAYU2'` -> 0 entries) and polls the card
  (GetInfo + Sync, ~216 times). Hypothesis: a memory-card prompt after "no save found" that is neither drawn nor
  driven. JC2_TRACE_SCRIPT=1 logs the script's commands, JC2_WATCH=879fac the cursor.
- Solved (boots 57-62): the slots at 0x8B9860 are file-load requests (state +0x10, handle +0xC; 0x41D3F0 steps them).
  Slot 0 waited in state 9 for the stream record of its handle (0x89DD40 + handle*64 + 0x280: chunk 0x2000 bytes,
  EE source +0x290, IOP buffer +0x2A4, bytes in flight +0x2B0) to come back to 0 bytes in flight. The EE sends each
  chunk to the IOP with sceSifSetDma (0x486920), and the IOP answers through an EE RPC server (sid 0x10001,
  handler 0x234A60, codes 0x400-0x405; 0x403 = chunk done). The runtime refused that call ("[sifrpc] IOP -> EE
  call sid=0x10001 fno=1027: no EE server queue, refused"): SifRegisterRpc read cfunc, cbuf and qd from the stack,
  while the EE EABI passes them in t0-t2, so the server's queue was 0. Fixed on jc2/native c3ae3e1. Boot 62: the
  scene goes on (the hero walks the room with a "!" bubble, the next shots and portraits follow).
  JC2_WATCH=<addr>,<bytes> logs a whole range when any word of it changes (needs JC2_TRACE_SCENE=1).
- Dialogue text box (boots 62-66): the scene ran, but the text box was never drawn (GS record: no draw at all, on the
  native and the CPU GS alike). One `[guest-branch:missing-target]` gave it away: 0x10DC04 (the static constructor
  walk run when an overlay loads) called 0x964080, SC_A005's static initializer. CodeWarrior keeps the initializers
  at the end of the data, just before the constructor table (header +0x18..+0x1C), and the table follows text + data
  on the disc. `tools/find_overlays.py` cut each module at text + data, so the table was lost and
  `tools/overlay_functions.py` never listed the initializers: 174 modules (SC_* scenes, BTLEF_* battle effects).
  Now the extract keeps the table, the function map lists the initializers, and `tools/wrap_overlay.py` runs VP2S's
  `wrap_elf.py` with JC2's text end (text size + 0x40) so its .init/.ctors sections do not overlap .text. Boot 66:
  the dialogue box and its text show, and the conversation moves on (Levant appears).

## Frame rate and the native frame loop (boots 67-76, 2026-10-29)

- On the vblank grid (the default) JC2 holds 60 fps: `JC2_FPS=1` samples the flip's frame count (0x6D6190) and its
  late frames (0x6D61B0) every 5 s; boot 75: 59.8-60.0 through the intro, menus and the first scene, one dip to 31-49
  during a scene load (143 late frames).
- The frame wait is 0x15B400(target, &late): the vblank handler 0x15B360 counts vblanks (0x6D61AC) and wakes the main
  thread (0x6D61A4 set before it sleeps); a late frame sets the counter back and counts itself; the wait returns the
  CSR FIELD bit (half-line offset of the next field). All flips go through 0x15A150 (called from 0x15BC80).
- `JC2_NATIVE=1` replaces the wait with a FramePacer frame end (as VP2S/TMB): a steady 59.6 fps, the game goes on,
  but every frame is black, with the native or CPU GS, presented at the frame end, after the flip, newest buffer or
  on the vblanks (`JC2_NATIVE_FRAMES=0`, boot 76). Cause: the main thread never sleeps, so the lower-priority threads
  that run while it waits for the vblank starve. A JC2 native loop has to let them run (a real sleep to the next host
  frame) before it can replace the grid. Wrapping the flip 0x15A150 broke the game (boot 74): it sleeps inside.
- VU1: `PS2X_VU1_STATS=1` (jc2/native 1453fde) counts the microcode pairs run compiled and interpreted. Boot 77
  (intro, menus, first scene): 509M pairs compiled by `ps2_vu_aot`, 0 interpreted.
- Movie sound: with sc3's AutoDMA wall-clock change (sc3/native-spu2-adma 4fc53883) JC2's movie soundtracks (PCM
  through core 0's AutoDMA sound data input) came out as white noise (boot 77: 24000 zero crossings/s, ~180
  clipped samples/s); the same build without it is clean (boot 78: ~1000 crossings/s, nothing clipped). Reverted on
  jc2/native (3465dff) and reported; sc3 is fixing it.
- Native frame loop, working (boot 82, default since): the frame end blocks the main thread with
  `EeScheduler::waitExternal`; a host thread sleeps until the frame deadline (FramePacer cap, 1/cap after the previous
  deadline, or now when late) and posts a task that charges the real EE cycles, presents the frame and completes the
  wait. JC2's lower-priority threads run while the main thread waits. 57-60 fps through the intro, menus, opening
  movie and first scene with its dialogue; the scene-load dip is 57 fps (31 on the vblank grid).
- Open (intermittent): boot 84 (native loop, CROSS every 1 s from 200 s) stayed black from the end of the opening
  movie (~220 s) to the end of the run, the game running at 60 fps; boot 85, the same input, played the scene.
  A race; candidate: the IOP's instant CD completions (TTA's tlotr/iop-cd-timing, PS2X_IOP_CD_SECTORS_PER_SECOND).
- Frame cost (boot 90, `JC2_FPS=1` logs the frame work at the cap): menus and movies 2-3 ms mean, the first in-game
  scene 7.5-15.7 ms mean and 18-26 ms worst (60 fps leaves 16.7 ms). Profile of that scene (boot 91,
  `PS2X_PROFILE=50 PS2X_PROFILE_DELAY=230`, symbolized with MSYS2 `addr2line` against `ps2EntryRunner.debug`): the EE
  thread is busy 48%, about half in the recompiled game code; then the VIF unpack (4.7%), PSMT8 texture uploads into
  the CPU GS memory mirror (`GSMem::WriteP8` + `PixelStorageTraits<19>`, ~5.5%), the IOP clock (2.7%) and the VU1
  dispatcher around the AOT microcode (~6%). The GS worker is busy 35%, over half of it on one address of
  `GS::workerLoop` (a spin-wait). Shared runtime layers (TMB's VIF1/adapter work), not JC2 code.
- Throne room exit (boots 80-94, open): free control in the Jade Throne Room starts ~360-480 s with the CROSS script.
  Walking, collisions, talking to Levant (his hint: through the Kumari Gate to the Forest) all work. Tried without a
  room change: the bottom edge (centre and right), the left wall and the pink-lit doorway on it (straight, diagonal,
  CROSS there), both pillars. Next needs game knowledge of the way out (or an event to trigger first).
- Sound: sc3's 1895289 (SPU2 within 512 samples of the IOP clock) does not cure JC2's movie noise (boot 93: intro
  movie 24000 zero crossings/s, ~190 clipped/s; state dump late=2250 gap=2213 drop=256); jc2/native stays on the
  path without 4fc53883.
- Movie sound on the native loop, fixed (boots 95-100): the movie soundtracks came out as white noise (24000 zero
  crossings/s) with the native frame loop, also without sc3's 4fc53883, clean on the vblank grid. Deterministic, and
  byte-swapping the output brought it back near music (3685 crossings/s): the soundtrack with its bytes in the wrong
  order. Cause: the native frame end returned the frame count's parity as the field, where the original wait returns
  the CSR FIELD bit read at its vblank; JC2's movie audio path depends on that bit. Returning CSR FIELD at the
  wake-up (the vblanks still run on EE time): clean, 870-1230 crossings/s, nothing clipped (boot 100).
  `JC2_NATIVE_FIELD=parity` and `JC2_NATIVE_COUNTER=1` keep the old behaviours for A/B.
- sc3/native-spu2-adma (1083741) back on jc2/native: with the field fix, movies stay clean on it (boot 101: 866-1769
  zero crossings/s, nothing clipped) and the AutoDMA underruns go from 89-151 to 0 at the same point of the intro.
- Throne room exit (from the owner): stand on the yin-yang disc on the left and press X. Boot 103: the Wormhole
  Forest loads and Levant's tutorial plays (BeastAmulet, Divine Beasts' nests). Pad script: CROSS every 2 s to
  470 s, then LEFT 3 s and CROSS presses around the disc from 480 s.
- The New-game movie's sound is noise on the vblank grid too (boot 104: 7600-15000 zero crossings/s, clipping), and
  not byte-swapped (boot 102); the intro movie is clean in the same builds. A second, movie-specific fault.
- New-game movie noise, findings so far (boots 102-106): the same on the vblank grid, with and without sc3's SPU2
  change (old path, boot 106: 5900-14500 zero crossings/s), and with the MPEG lead capped at 6 pictures (boot 105;
  kept, as TMB). Block by block the output alternates between correct and byte-swapped runs (4 correct blocks of
  256 samples, then a variable swapped run). All movies have the same audio (SShd type 1, 16-bit PCM, 48 kHz stereo,
  interleave 0x200). JC2's PCM stream callback (0x153880, registered as stream type 2 = sceMpegStrPCM) skips the
  4-byte sub-header and copies the big-endian PCM into the game's ring (0x1590E0) without swapping; the swap happens
  later, on the way to the SPU2 (JC2's stream to the IOP, record at 0x89DD40, chunks by sceSifSetDma 0x486920,
  acknowledged through EE RPC sid 0x10001). Next: where the swap is done and why some chunks are played unswapped.
- Correction (same night): the movie PCM is little-endian (decoded from W01.PSS: smooth as LE, 40 zero crossings per
  256 samples as BE), so nothing swaps it. The "swapped" runs are the audio one byte off. Every audio packet of every
  movie has an odd payload (ff a0 00 00 + an odd number of PCM bytes), so samples straddle packets and any stage
  that is not byte-exact flips the alignment. The game's copy into its ring (0x1590E0 -> memcpy 0x152550, byte to
  quadword loops) is byte-exact. Still to find: the stage that drops or adds a byte (asked TMB, who overrides its
  movie PCM callback).
- Located (boots 107-108): a dump of the game's movie PCM ring (0x18A0000, `JC2_DUMP=18a0000,0x20000,150,<file>`)
  during the New-game movie (W01.PSS) holds the soundtrack in order except 0x1000-byte blocks holding the stream from
  23 bytes (0x17 = PES header 19 + sub-header 4) too early, the following block restarting at the right offset, and
  0xFDB bytes of the stream missing before each such block. `JC2_TRACE_PCM=<n>` shows the libmpeg HLE hands the PCM
  callback (0x153880) correct data: 9315 calls, all starting ff a0 00 00, lengths 4077 or 4063. So the bytes go wrong
  inside the game's ring code: 0x155950 (reserve), 0x1590E0 (copy, memcpy 0x152550), 0x155AE0 (commit). 4073 + 0x17
  = 0x1000: a reservation or commit that rounds a 4073-byte write to 0x1000 fits. Next: trace those three around a
  bad block (write position, size before and after) and compare with the guest code's intent.
- New-game movie noise, continued (boots 109-113): the libmpeg HLE ignores stream callbacks' results (no back-pressure:
  libmpeg would hand a refused packet again), so a host FIFO for what the PCM ring cannot take was tried
  (`JC2_PCM_QUEUE=1`, since removed). Queueing whole packets left the ring short of full and the movie silent;
  queueing only the bytes that do not fit fills it to the brim, but the ring then stays exactly full for the whole
  movie (used 0x18000 of 0x18000, never lowered) while the AutoDMA stream to the IOP runs on, and the noise is
  unchanged. So the consumer that feeds the IOP does not free this ring as assumed (another read position, or another
  buffer). Next: find the reader of the ring at 0x18A4B00 (the SIF DMA sources 0x18A....-0x18B.... of 0x486920 calls)
  and which counter it moves.
- The ring's reader (same night): 0x155E20 (called from 0x20E870) is the movie audio pump. It queries the sound
  driver with 0x1588F0(1, 9, 0) (command 9; the result minus the ring object's +0x44 is the playback position),
  computes from it how much of the destination (the play buffer on the IOP side) has been played (0x156130), and
  moves data from the PCM ring (0x1586D0, used -= moved) only when both the ring holds and the destination has room
  for at least 0x400 bytes. So the refill is paced by the playback position the IOP reports. Boot 113: the ring stays
  full the whole movie, i.e. the pump moves nothing. Next: trace 0x1588F0(1, 9) results during the movie (do they
  advance at 48 kHz, in which units) and what M2SOUND reads to answer (an SPU2 register our SPU2 may not update).
- Found and fixed (boots 114-118, 2026-10-30): the pump does work (boot 114, `JC2_TRACE_PUMP`: the play position
  advances and the pump writes 0x1000 behind it), and an AutoDMA input dump (`PS2X_SPU2_ADMA_DUMP=<file>`, local
  bring-up aid in the fork's SPU2) lined up against W01.PSS's PCM showed the SPU2 gets the right movie PCM, but in
  0x1000-0x2000-byte pieces repeated, skipped and off the 0x200 left/right grid. Boot 117 (`JC2_TRACE_PCM` and
  `JC2_TRACE_PUMP` together) gave the cause: every audio packet reached the PCM callback three times, same data and
  PTS. The libmpeg HLE keeps stream callbacks per sceMpeg address and drops them only in sceMpegDelete, which JC2
  does not route to the HLE (its own code runs), so each movie's sceMpegAddStrCallback added one more: the intro
  (first movie) played clean, the New-game movie (third) got each packet three times, the ring overflowed with
  repeats and the callback's partial copies broke the byte alignment. Fix in the HLE (jc2/native): a stream callback
  registered again on the same sceMpeg (same type, id, function, data) replaces itself. (Clearing the callbacks in
  sceMpegCreate fixed it too, boot 118, but a fork test expects callbacks to outlive a re-create.) Boot 118: one call per
  packet, New-game movie 1600-4300 zero crossings/s, RMS 1600-3300, nothing clipped (was 6000-10600/s, RMS 11000,
  1700 clipped per 5 s). The PCM FIFO experiment (`JC2_PCM_QUEUE`) is gone.
- native/gs-backend 19edc88 merged into jc2/native (af3cc76; the partial-FBMSK conflict resolved to gs-backend's
  uColorKeep). Boot 121, same route to the Wormhole Forest: 59.2-60 fps, frame work 7-14 ms mean and 12-27 ms worst
  in the throne room and the forest, 2-3.5 ms in menus: about as before the merge (7.5-15.7 / 18-26 ms), so JC2's
  in-game cost is not the CLUT read-backs it removed. Still the VIF unpack, GSMem::WriteP8 and the GS worker spin.

## Play sessions and saves (2026-10-30)

- `scripts/play.sh [minutes]`: the owner plays (one bench slot, a screenshot every 10 s and the log in
  build/play/<time>/; `JC2_TRACE_SCRIPT=1` passes through). Closing the window now ends the process (fork): the
  game thread never stops on its own, so the runtime exits 3 s after the window closes.
- Saving works through the libmc HLE (game/mc0/BASLUS-20309MAYU2: icon.sys, three icons, the save file and two
  slot files of 141940 bytes). Loading showed every slot "Unregistered" (boots 125-126): the header read is right
  and its CRC (0x166390/0x166AC0, CRC32 of the first 0x4C bytes, at 0x4C) passes, but the slot list (0x230980) then
  wants sceMcGetDir entry slot+6 to be 141940 bytes long: a card lists a directory in creation order (., ..,
  icon.sys, the icons, then the slots), and the HLE listed names alphabetically. Fix (fork): sceMcGetDir lists by
  the host file's creation time (Windows), then name. Boot 127: "Load Successful", back in the forest.
  `JC2_TRACE_SAVE=1` logs the CRC checks; the HLE logs each sceMcOpen (path, flags) and sceMcRead (first word).
- Open from the owner's first session: the throne-room scene with Mahbu after the forest stops (game alive, 60 fps,
  a script waiting); the picture shakes up and down by about a line (an interlace half-line offset every other
  frame, the CPU GS's stabiliser has no native equivalent yet).

## BozoEngine bring-up (2026-11-15)

Advice asked of TTA and VP2S (both answered): boot headless first, zero unknown device accesses, then the frame, the
sound, then draws one family at a time; dump EE RAM at the failing boundary (`--dump-ram`).

- **Symbol map** (`recomp/jc2_symbols.txt`): `bozo_symbolmap.py match` against DC's and TMB's unstripped
  executables names 663 functions by evidence; 45 more are reviewed (`recomp/jc2_symbols_reviewed.txt`): the earlier
  analyzer's names the game ran under for weeks, plus ones read here. TTA's warning held: `sceMcMkdir` (0x125748) is
  `sceMcOpen(..., 0x40)`; named as mkdir. `InitAlarm` (0x11AB90) installs the old SDK's alarm patch (syscall 116):
  named, BozoEngine answers it; `SetAlarm`/`iSetAlarm` are syscalls 0xFC/0xFD at 0x119C60/0x119C70.
  `sceSifLoadModule` is 0x121960 and `sceSifLoadStartModule` 0x121980 (the game calls the latter with a result).
- **VU1 microcode in the code span**: 0x4D8800-0x4E3768 is VU1 code and data. Left in, it gave 1,015 untranslated
  words; described as data, none.
- **`sceIpuInit`** (0x119868, called at 0x2B03F8) resets the IPU: answered as done (libmpeg is native).
- **IOP modules**: SIO2MAN, MTAPMAN, PADMAN, MCMAN, MCSERV are answered at their EE APIs by BozoEngine (id 1, nothing
  started). The others are compiled (bases as on the console: LIBSD 0x4F500, MODMIDI 0x54200, MODHSYN 0x57F00, UAMAN
  0x66E00, IMODEMAN 0x6A100, M2IOPSYS 0xAC900, M2SOUND 0xAE300, M2IMODE 0xBC800; heap from 0xC1000). The game binds
  M2SOUND's server 0x10000 (`guid 65536`) and M2IMODE's 0x10002. M2IMODE cannot be skipped: when the game's i-mode
  setup (0x484220, from 0x498FB0) fails, the system init at 0x15B9F0 returns early, before it registers the packet
  buffers (table 0x6CC5F0), and the main loop then spins at 0x13E070 on an empty buffer.
- **The game's EE RPC servers**: Genki's drivers call back to the EE: M2SOUND to 0x10001 (handler 0x234A60, commands
  0x400-0x405: stream state, data requests through `sceSifSetDma`) and M2IMODE to 0x10003 (handler 0x484740). The game
  registers them with libsif's own `sceSifRegisterRpc` (0x11D290), then waits in `sceSifRpcLoop` for SIF commands
  that do not exist here. `runtime/jc2_port.cpp` turns each registration into a `sif.eeServers` entry that runs the
  game's handler at once on a context of its own (the thread's gp, a stack at the bottom of the server thread's
  stack, no stops): both handlers only touch game state and start SIF transfers.
- **BozoEngine changes** (branch `jc2/native-irx-host`): vblank 4/6 waits in the IRX host (IMODEMAN polls
  `WaitVblankStart`); `recompile.py` leaves out a pointer guess that is data (IMODEMAN 0x84C10) instead of failing; the
  "no blocking progress" error names the stuck task.
- **Native stack**: the game's code nests deep enough to overflow the default 2 MB thread stack (0xC00000FD after the
  first sound bank upload); `jc2-headless` links with a 256 MB reserve.
- **Result** (boot 20): 600 frames headless, 0 unknown device accesses, 605 port overrides. Still device accesses
  (11,722): the game's DMA kicks (VIF1, GIF, IPU-to) and GS `EXTWRITE`, to be replaced by native draws.


## Window and the first draw steps (2026-11-16)

- **Window**: `-DJC2_WINDOW=ON` builds `jc2` (BozoEngine's SDL3 platform layer; SDL3 3.4.20 and Dear ImGui 1.92.7 from
  `FETCHCONTENT_SOURCE_DIR_SDL3` / `FETCHCONTENT_SOURCE_DIR_IMGUI` when a local copy exists). It runs at 60 frames/s;
  a played run keeps its saves in the user folder unless `--card-dir` names another. Captures: `--capture-dir`,
  `--capture-frame N`, `--quit-after N`. `runtime/jc2_draw.cpp` publishes a frame at each frame wait.
- **The frame wait runs as the game wrote it**: answering 0x15B400 at once kept the main thread from ever sleeping,
  so the game's lower threads starved: the movie player (thread entry 0x1533C0, created at frame ~550) never ran. The
  override now ends the native frame at the wait's entry, then runs the game's own wait (sleep until the vblank
  handler 0x15B360 wakes it). Its GS CSR read (FIELD, 0x15B4B0) is a native site answered from the vblank parity.
- **Movies**: the intro story, the title and the long dark part are one movie (`MOV/ADV0.PSS`), so movies come first.
  The player: `sceMpegCreate` at 0x152C04, six nodata callbacks 0x1535D0 (`sceMpegAddCallback`), video and PCM stream
  callbacks, the CD feeder 0x1531A0 calling `sceMpegDemuxPssRing`, and the picture loop 0x153410 (slot queue at the
  player's +0x58: 0x155250 full, 0x155380 next slot; `sceMpegGetPicture` at 0x15348C; `sceMpegIsEnd`). The display
  side 0x20F030 takes a picture only on frames whose FIELD bit (0x6D618C) is 1 and no GIF transfer is in flight
  (+0x48, cleared by the GIF end), then kicks a GIF chain of the picture's image transfer.
  BozoEngine's libmpeg is written around TMB (its `sceMpegCreate` writes TMB addresses, 0x1717BC and 0x171800, into
  guest memory), and its "not decodable yet" path queues the game's nodata callback: JC2's (0x154020) is the IPU
  feeder of the console's libmpeg, which waits for data (+0x44) that never comes and spins (frame ~530 headless).
  Next: a JC2 movie owner (as VP2S did), pictures to the renderer's backdrop, PCM to the port stream.
- **Graphics register sites** (survey over 530 frames with `JC2_NATIVE_GRAPHICS=0`, the default for now): all must go
  before native graphics is on (`JC2_NATIVE_GRAPHICS=1` faults at the first). VIF1: the frame's packet kick
  0x13E0DC/0x13E104/0x13E124 (poll STR, TADR/QWC, CHCR), 0x14F538/0x14F980, 0x150FC4, 0x15C60C. GIF: 0x13E1D8/0x13E220,
  the flip's display packet 0x15A04C/0x15A234/0x15A9A8, the movie picture 0x20F0C8-0x20F110 and 0x1556F8. GS:
  `EXTWRITE` 0x15A270, CSR 0x15B4B0 (now native). Not graphics (kept): T0 0x13DF00/0x13E24C/0x13E5C0, the IPU-to
  channel 0x153B38/0x153D04.

## Movies, native (2026-11-16)

JC2 plays its PSS with Sony's **ezmovie sample** wrapped by a game state machine (mapped from the disassembly):
- player object (create 0x152BE0): flags +0 (0x100 thread started, 0x200 first picture, 0x400 abort, 0x800 done),
  sceMpeg at +8, stream ring +0x50, ViBuf +0x54, picture queue +0x58, audio decoder +0x5C;
- the game's movie wrapper (create 0x20DDA0, current movie at gp-0x7390): state +0x1C, GIF in flight +0x48, presenting
  +0x4C; start 0x20E5C0(movie, id into the 28-entry `\MOV\*.PSS` table at 0x5CD780), per-frame update 0x20E870, skip
  (START after 11 pictures, ids < 3) 0x492A00 -> 0x20EB90 -> abort flag;
- CD: a 3 x 0x18000 ring filled by the loader thread (sceCdRead); the feeder 0x1531A0 calls `sceMpegDemuxPssRing`;
- picture thread 0x1533C0 (priority caller + 1): GetPicture into one of 3 640 x 448 RGB32 slots, pushed to the queue;
- display 0x20F030: on field-1 frames the oldest picture goes to the GS by a GIF chain; the GIF end handler 0x20F450
  pops the queue and clears +0x48; 0x20F140 draws the uploaded picture as a sprite while flag 0x200 is set;
- sound: the PCM stream callback 0x153880 fills the game's audio decoder (96 KB EE ring, 48 KB IOP buffer), pumped
  by 0x155E20 with `sceSifSetDma` and LIBSD block transfers through the game's sound-driver RPC.

Native owner (`runtime/jc2_draw.cpp`): BozoEngine's libmpeg decodes (FFmpeg) from its own demux, so the IPU feeder
is idle: `viBufAddDMA` 0x154020 (the nodata callback that spun), StopDMA 0x154330, RestartDMA 0x1544F0 return, and the
video stream callback 0x1536C0 reports its packet taken. The display side 0x20F030 is native: on field-1 frames the
oldest slot (RGBA32 in 16 x 16 macroblocks, column-major) becomes the renderer's backdrop and the slot is released at
once, as the GIF end would; 0x20F140 keeps it on screen while flag 0x200 is set. No GIF packet is built or read. The
sound is the game's own path over the compiled M2SOUND/LIBSD: the intro's soundtrack plays (music: ~1,300-2,900 zero
crossings a second, 0.02 % of samples at full scale).

Result: the intro story (`ADV0.PSS`) plays in the window at 60 frames/s with its music; `--wav FILE` records the mixer.
Still to check: the title part and START, the other movies (`ADV1`, `ADV2`, the beast movies), the skip.
- The skip (2026-12-03): START during the intro (`700:START/4`) left the boot black for good since chapter 17's
  `sceMpegIsRefBuffEmpty` fix (5ff0af1), which answers from sceMpegIsEnd: a skipped movie's stream never ends, so the
  movie update stayed in state 2 (0x20EAB4 waits on it through 0x153370) and the title never came. The skip is
  0x20EB90 -> 0x153110(player): flags = (flags & 0x1F) | 0x400 while the picture thread runs (0x100); the thread
  then stops and leaves 0x81F, the 0x400 gone, so the close check cannot see it. 0x153110 is native now
  (runtime/jc2_draw.cpp) and also sets libmpeg's `aborted` (BozoEngine: sceMpegIsEnd answers 1 until the next
  sceMpegCreate). Cold boot, START at 700, START at 1000, Down, Cross (Continue), Cross (slot), Cross: the
  Throne Room save from the hub loads (card copied in creation order: build/scratch/tools/cardcopy.sh).
BozoEngine note: its `sceMpegCreate` writes TMB addresses (0x1717BC, 0x171800: JC2 code bytes, harmless here); to
be made port-neutral upstream.

## After the intro: what is drawn (2026-11-16)

- `--pad-script` (`frame:BUTTON/frames`): `700:START/4` skips the intro (allowed after 11 pictures, ids < 3).
- **Draw census** (`JC2_DRAW_CENSUS=1`, `runtime/jc2_draw.cpp`): the game's builders write seven per-frame packet
  buffers (table 0x6CC5F0: entry +0x84 base, +0x88 size, +0x8C fill). Pointer 0x13DD50(buffer) (0x13DC90: buffer 0),
  base 0x13DD90(buffer), commit 0x13DE10(buffer, qwc); buffers 0-5 go out as one VIF1 chain (0x13E0D4), buffer 6 as
  GIF (0x13E1C0); 0x13E2E0 links the frame's chain. The census counts callers of each per 300 frames
  (`JC2_DRAW_CENSUS=n`: per n frames). Buffer 0's packets are also counted by the caller that closes them with
  0x13DCA0 (listed as buffer 768).
- After the skip (frames 1500-1800): the only content is **0x161D50(object)**, 3 a frame: JC2's model renderer. It
  loops over the object's parts (matrices from +0x08/+0x0C), sends each to VU1 through 0x1622A0 into buffer 1, then
  0x13DE70 adds its GIF part to buffer 6 (4 a frame in all). The screen polls the pads and the memory card (no game
  printf). So the menus already need the 3D path: the model format, the VU1 programs (0x4D8800-0x4E3768) redone on the
  CPU, meshes and textures converted offline from the disc, drawn with `Renderer::draw`.

## 2D pictures, native (2026-11-16)

The screen after the intro is not 3D: 0x161D50(object) is the game's picture drawer (title, menu frames, cursor,
logos). Mapped from the disassembly and a RAM dump (`runtime/jc2_2d.cpp` header has the layouts): resource nodes in a
list at 0x6C47D4, parts of tiles, each tile a TIM2 picture kept in EE RAM (uploaded once to GS memory by 0x161380 on
the console), GIF strips in buffer 1 linked by layer into buffer 6. Drawn natively: the tile's TIM2 picture decoded
from EE RAM (8-bit with a CSM1 CT16/CT32 palette, 4-bit CT32; a CLUT may hold several palettes, the object's +0x20
picks one), quads at the object's x/y (+ the tile's offset, scaled to +0x10/+0x14), modulated by +0x18 (its alpha the
fade), alpha-blended, far layers first. The tile records' U/V are GS memory positions (pictures packed side by side):
each tile samples its own picture from its origin. A resource not uploaded yet goes once through the game's drawer
(its upload fills the records), as a tail call.
Result: the Genki logo, the title (PRESS START BUTTON) and the main menu's frames and cursor draw in the window. Not
yet: the menu's labels (another routine), rotation (+0x2C), mip shift (+0x1C).
- **Menu text and box fills** (same day): text 0x1636E0 (a grid bitmap font: slots at 0x86A900, charset strings,
  colour codes 0xB1-0xB9 and the 9-entry colour table at 0x4E7FA0, alignment, fonts 0x625-0x627 read from the disc's
  CDDATA since the game frees them after its GS upload) and box fills 0x167270 (four-corner gradient, style insets at
  0x4E80D0). The main menu (New game / Continue / Battle Arena) draws complete. Font slot 3 (digits) and the boxes'
  animated size are not done yet.

## Overlays, New game, the first scene (2026-11-16)

- **Overlays**: `tools/jc2_bozo_overlays.py` extracts the 1,383 MWo3 modules from CDDATA.000 (`find_overlays.py`), wraps
  each as an ELF (`wrap_overlay.py`), maps its functions (`overlay_functions.py`) and compiles it with bozo-recomp as an
  image of its own: all 1,383, 0 untranslated instructions (the 15 `SC_*` that the earlier recompiler could not take included). They
  build in 32 batches (each module in its own namespace) and `jc2_main.cpp` registers them with
  `FunctionTable::addModule` by their 64-byte header. BozoEngine: `moduleAt` got a span check and a last-module cache.
- **New game**: the opening movie (not skippable) plays natively; the picture thread's slot wait spins on a yield
  (0x153170), now charged 2000 EE cycles a turn (it had dropped the game to ~33 frames/s). The EE RPC bridge's handler
  context now starts at the EE's clock (it started at 0, which the watchdog read as a 600-field stall). M2SOUND's
  `WaitNonVblank` (vblank 7) returns at once (BozoEngine).
- **First scene** (frame ~10,500 of a New-game run): the dialogue box and its text draw natively. The 3D is mapped
  (subagent analysis in `build/bozo/analysis3`, an offline proof that renders the scene from a RAM dump):
  - static models: builder 0x149350 (draw lists from 0x148EA0), VU1 program B (0x4D8810), per part a 0x60-byte material
    (flags, texture bank/slot/index, colours, PRIM, ALPHA, CLAMP, TEST) then a prebuilt VIF chain in the model data;
  - characters: 0x14ADD0/0x14B230, VU1 program A (0x4DC6E0), 4-bone skinned batches (bones from the pose in RAM),
    textures uploaded per part from TIM2 data in RAM;
  - shadows (guess) 0x146B70 and a screen tint 0x22CF10, VU1 program C (0x4DD9B0);
  - projection X = 1126.1 x/z + 2048, Y = 525.5 y/z + 2048 (a 640 x 224 field), lighting: 3 directional lights +
    ambient + a second set, material colour, fog 0.51 (1000 - w).
  The vertex data exist only as prebuilt VIF packets in the model files: per the room's rule they will be converted
  offline from the disc into a mesh pack keyed by the game's own model keys, and drawn from a hook at the builders
  with the game's matrices and lights (program A/B maths on the CPU).

## 3D models (2026-11-16)

Mapped from a RAM dump of the first scene and the disc (subagent analysis, `build/bozo/analysis4`); the parser
(`tools/jc2_models.py`) rebuilds every triangle of that scene from the disc's bytes alone (13,828 of 13,828, 0.0002 px).

- **Resources**: CDDATA.LOC entries at `*0x6C47BC + 16 id` (+0 sector, +4 bytes). Every read goes through
  0x15C390(desc): +0 flags, +4 resource id, +8 destination. No id -> address table is kept, so the port records it there.
  A model resource is an archive (u32 count, then the sub-files' offsets); a character's holds a stub, the model
  ('0IVX'), a TIM2 bank and its animation; a room's (e.g. 2858) several models and TIM2 banks. Loaded unchanged, except
  the skinned chains' REF tags (patched with palette + bone x 0x80), material flags (bit 0x4000 each frame) and node +8
  bit 31.
- **Model sub-file**: '0IVX' '00.1'/'00.2', 'LDMX', 'SKIN'/'NORM' (byte-reversed). v1 (characters, a few static):
  counts at +0x20, then groups (32 bytes), nodes (0x50), meshes (0x30 + {material, submesh} pairs), materials (0x60),
  submeshes. v2 (static): each node followed by its mesh and, per item, a 0x60 material then the submesh.
- **Material** (0x60): +0 flags (2 prelit, 8 back faces culled (the program gets the flags as they are; read as "double-sided,
  flags ^ 8" until the Room of Life's wall showed otherwise), 0x20 textured, 0x40 environment
  map, 0x100 two-pass), +0xC bank, +0xD slot, +0xE index (texture record), +0x10 colour, +0x20 second colour, +0x30
  PRIM, +0x38 ALPHA_1, +0x40 CLAMP_1, +0x48 TEST_1, +0x50/+0x58 MIPTBP.
- **Submesh**: {vertices, batches, qwc}, bounding box, then the chain at +0x30 (the DMA CALL target). A batch: (skinned)
  2 REF tags a bone slot, a CNT tag (its address word: the 4 slots' palette indices), V4-32 header and GIF tags (the
  last one's w: the starting winding), then per vertex position V3-32, s/t V2-32, normal V4-16 (1.15), weights /
  colour V4-8; MSCNT. One triangle strip a batch.
- **Builders**: static 0x148EA0 -> 0x149350(context) per node -> per item 0x149CE0(packet, material) and
  0x14AA30(packet, submesh); an untextured material (call site 0x149AEC) and the first pass of a two-pass one
  (0x1499BC) get 0x14A440(packet, material) instead, a shorter packet (TEST, ALPHA and the GIF tag's PRIM, no TEX0),
  which the port has to hook too (`staticMaterialPlain`) or the part draws under the previous part's material;
  skinned 0x14ADD0 -> 0x14B230(instance, context) -> 0x14BC00(instance, packet, material
  copy) and 0x14C450(instance, packet, submesh record +0x30 chain). Context: +0 camera, +4 light set, +0x10 the node's
  world matrix. Camera: +0x130 V, +0x170 P, +0x2F0 clip, +0x380 (winding -1, 1, fog 1000, 0.51). Light set: +0xB0
  colours + ambient, +0xF0 directions. Bone palettes: actor (0x1C5ECE0 + 0x600 k, +0 the instance) +0x1E0 set A,
  +0x1E4 set B (by `*0x6CC670 & 1`), 0x80 bytes a bone in world space (+0x30.w: 1/scale for the normals).
- **Textures**: bank table 0x6CC5F0, 52 bytes a bank (+0x18 slot mask, +0x1C + 12 slot {TIM2, count, records}); a
  record is 0x60 bytes (+0x20 TEX0). 0x13DAE0(bank, slot, count, records, tim2) registers a slot.
- **The port** (`tools/jc2_mesh_pack.py`, `runtime/jc2_meshes.cpp`): one pack file per distinct model sub-file (1,888
  on the disc, 1,378 distinct, 30,322 submeshes, 7.5 M vertices: a 368 MB pack), plus a 'RESOURCES' index (resource id ->
  sub-files). The hooks note the builder's context and the material, the mesh call looks the chain up by (resource,
  offset) and draws it with the programs' maths on the CPU.
- **Room of Life** (2026-11-19): its resources (3309-3313, 3324-3329) keep their models in an archive inside the
  resource's first sub-file (the pack tool walks nested archives); the player's model (2283) is copied by the game
  to the room's heap, not read from the disc, so a chain in no recorded load is matched from the copy itself (the
  '0IVX00.1' header before it and its archive's sub-file layout against the pack's index); a skinned triangle with
  a vertex outside the camera's clip volume (+0x2F0, |x|, |y| or |z| > |w|) is dropped as program A does (2026-11-23:
  only A; program B cuts at the volume, dropping its triangles holed the battle arena's floor); and
  material bit 3 culls back faces (it is not "double-sided": the room's near wall is culled).
- **Textures** (2026-11-16): a material's (bank, slot, index) gives its record and its slot's TIM2 picture; the UVs
  are in the record's GS page (TEX0 TW/TH) and remapped to the picture by its place (record +0x10). A slot registered
  without its TIM2 (a room's) is matched to a loaded resource's TIM2 sub-file with the same pictures. Palettes are
  24-bit (TIM2 CLUT type 2, CSM1 order); a room's pictures (picture format 0x30) keep their 8-bit pixels in the GS's
  PSMT8 order (unswizzled when decoded); the characters' are linear.
- **Shadows**: 0x177CF0(actor) draws one blob quad on the floor (through the generic primitive drawer 0x146990 ->
  0x146B70, VU1 program C, flags 8). Native: centre actor +0x190 + +0x410 (y - 0.01), size +0x1B0, half sizes
  0.45/0.35 (mode word 0x8788D2 == 10, else 0.65/0.45), turned by +0x1A4, culled by camera +0x270; texture picture 0
  of the TIM2 at G +0x470 (G = *(**0x520C2C + 0x24): resource 0xB69, a 32-bit picture, black with a radial alpha);
  ALPHA (0 - Cd) As + Cd, depth test without write. Analysis: `build/bozo/analysis5` (program C emulated, the
  EE-side rebuild matches it exactly). 0x146990's other callers (effects) and the screen passes (0x22CF10 fade, a
  depth mask and a blur in program C screen-space mode) are not ported.
- **Effects** (2026-11-16, analysis `build/bozo/analysis6`): the primitive drawer 0x146990 (VU1 program C) is only used
  with flags 8 (shadows), 4 (camera-facing sprites: particles attached to actors, emitters in models), 0x10 (2D
  parallelograms: overlay glows) and 0x400 (screen sprites: the depth of field); every program C path was checked
  against the microcode (vu1.py) on random inputs. Native: flags 4 and 0x10 at 0x146990 itself (blend from obj +4 as
  the GS's ALPHA, depth test from the flags, texture from the record's bank slot or the call's TIM2 picture); not yet
  seen on screen (the first scene has none).
- **Screen passes**: 0x22CF10(corner, centre) is a vignette (a full-screen fan, colours as four ints; the first scene's
  is brown at alpha 0x28 in the corners, clear in the centre). 0x494200(table, f12 strength) is the depth of field
  (task 0x492DF0): a band of GS Z around the focused actor stays sharp, the rest blurred by six passes over the frame
  (offsets +-sqrt(3) S, +-S/2 field lines; S = 1.5 strength), each mixing by the mask's alpha. Native: aux image 1 = the
  mask by a depth lookup on the frame's depth (the game's sprite rule per bucket), six frame-sampling draws with their
  alpha from it. JC2_DOF=0 / JC2_FADE=0 turn them off; JC2_TRACE_FX=1 logs their parameters.
- **Static lighting** (program B, analysis `build/bozo/analysis7`: the frame's whole VIF chain run through the real
  microcode with `vu1b.py`, which adds the MAC flags): the lights are taken into object space once per object (VU[76..78]
  = L x W), so a vertex gets d = max(0, L . n W) with the normal not renormalised; colour = min(1, (C0 d0 + C1 d1 +
  C2 d2 + ambient) x base) x scale, truncated. base = the material colour, or the vertex colour / 127 when the material
  has bit 1 (the room: its colours are a bake that the lights still multiply); scale = VU[1] (255), times 0.502
  for textured materials (bit 5 without bit 8); alpha 128. Unlit (program bit 0): base x scale. The same maths in
  both paths (0x57D per vertex, 0x479 for the room's flag-0x4000 batches).
- **Projected texture** (program B flag 0x800, second pass at 0x4BC): the batch again in GS context 2, colour 128,
  s, t = P (position + W's translation), P = VU[34..37] = camera +0x3B0 (world to texture; camera +0x3F0 is the
  box test's), perspective-correct. The room function 0x195EA0(room) keeps the texture: record at room +0x46C, TIM2 at
  +0x470 (picture 0); 0x14A800 sets context 2 from the record: TFX modulate, CLAMP 5, ALPHA 0x46 = (0 - Cd) As + Cd,
  TEST depth GEQUAL without depth or alpha write. The builder sets the flag when the material has 0x800, camera +0x440
  is 0 and the node's box is inside camera +0x3F0 x W. The first scene's is a black picture with a soft round alpha,
  a dark spot on the floor at the warp circle (x within 0.75, z within 0.6 of the room's origin). Native: a second
  batch in the part's draw (black vertices, the texture's alpha darkens; BozoEngine's MeshBatch got clampU/V for it),
  skipped when its texture coordinates miss 0..1 (the box test). JC2_PROJECTED=0 turns it off.
- The model batches set the depth write themselves (the mesh submitter keeps the last batch's ZBUF: after the first
  shadow, nothing wrote depth and the shop counter was drawn over).

## Scenes, teleport and battles (2026-11-23)

Mapped from SLUS_203.09 (`runtime/jc2_debug.cpp`), for testing without playing up to a place:
- **Scenes**: 1208 entries at 0x5AD4F0, 32 bytes: +0 the name's address, +4..+0x10 routines, +0x14 the event script
  overlay (CDDATA resource, -1 for the forests), +0x18 a data resource, +0x1C the overlay's kind. 0-9 are the forests
  (WIND, AQUA, FIRE, TERA, DWIND, DAQUA, DFIRE, DTERA, DLLTH, TUTO), then the m2es* scripts (38 m2esA001 = New game,
  44 the Temple, 45 the Throne Room, 49 the Room of Life). Halfwords 0x87860C next (-1 none), 0x87860E current,
  0x878610 previous. The scene task (0x1A1050) moves next into current and loads it (0x1A0D50 loads the overlay with
  0x233AF0(resource, slot address)) between scenes; New game asks for 38 (0x1E58E0). A running event scene leaves
  through its step 0x1E7B90(scene): scene +6 is 1 while the script runs, 3 waits for the scene's loads (0x151320)
  and returns mode 2 if "next" is set; the caller keeps it in scene +0x1314 and the exit (0x1E7500) loads "next".
  The teleport overrides that step: "next" and state 3 while the script runs.
- **Modes**: bytes S+0 current, S+1 asked for (0xFF none), S = *(*0x6C4890 + 0x24) (gp 0x6CBC70 - 0x73E0; 0x1FAD00
  asks). The title menu's table (0x4E8480, {mode, label}): NEW GAME 2, LOAD GAME 7, VERSUS 5, BATTLE 3, ARENA 0xD,
  NETTRADE 0x15 (the retail menu shows three). Seen in states: 0 the title, 2 the game (forests and event
  scenes alike), 3 a battle, 9 (the hatching menu) and 0xA (between scenes).
- **Hunter battles** (an event's, 0x221B14): opponent records at 0x5F4B80 + 0x94 i (+0 name, +0x30 party): 0 Kahu, 4-18
  the developers' TEST1-3 parties, 19-150 the hunters (Garon, Bazu, Hydra...). Setup at 0x8963EC (0x2918A0 returns
  it): +8 the party, +4 -1, +0x38 and +0x3C 0; kind byte 0x89B071 = 3 (4 another event path, 0x1E and 8 other battles:
  0x47D200, 0x2AC0C0); then 0x430E10 and mode 3.
- **Use**: `--scene N [--scene-at F]`, `--battle N [--battle-at F]`; in the window F2 > Teleport and F2 > Battle.
- Developer modes are still in the program (0x15C140, table 0x4E6FA0: MODESEL, CHARTEST, MAPTEST, BTLEFTEST,
  BTLCAMTEST...); several read host0: files, so they are not used.
- Build note: the externals list (`tools/jc2_bozo_overrides.py` over runtime/jc2_*.cpp, then bozo-externals) was
  rewritten on any runtime edit, which recompiled every overlay batch (~30 min at -j 4). It is now copied only when it
  changes (copy_if_different + Ninja restat); a new override still recompiles everything, as it must.

## Story state (2026-11-24)

Where the story's progress lives, found by diffing save states taken in story order (s12950 to s26200), and the
options that set it (`runtime/jc2_debug.cpp`), to reach later content without playing:
- **Chapter**: halfword 0x8788DC (0x1F3F10 reads, 0x1F3F30 writes, called from the event overlays). 3 at New game, 4
  after the hatching, 5 at the Arena lesson. The scenes' scripts pick their events by chapter ranges ({min, max}
  compared at 0x1EA8F0).
- **Story flags**: 96 bits at 0x8788E0 (block 0x8785F0 + 0x2F0; 0x1F4AE0 sets one). Flag 22 and flag 82 appear
  after the hatching.
- **Scenes played**: a bit per scene at 0x8788EC (+0x2FC, 38 words), set by 0x1F4B20 (its argument, or the current
  scene when negative). The states show 38, 42-45, 49 and 51 set as they were played.
- **Forest stage**: halfword 0x878612, copied from 0x878614 by the scene task (0x1A1050) as a scene starts; the
  scene change sets 0x878614 (0x1E5400; reset to 0 for a town scene, 0x1E7668). A forest's entry (0x22B770) takes
  its sub-area from 0x205110: the word at stage of the area's table (0x5CA340 + 4 area, 36 words). Areas come from
  the scene list at 0x5A92A0 (28 bytes: +0 scene, +0x16 area; 0x1EAD60): WIND 2, AQUA 0, FIRE 1, TERA 3, the dark
  forests 4-7, 8 DLLTH, 9 TUTO, 10 the town. 0x8788D2 and 0x8788D6 hold the area and the map's sub-area. The
  effects' table is indexed by the stage, not by that sub-area: 0x1A0AB4 passes the area and 0x878612 to 0x43DD50,
  whose 0x433AF0(area, stage) call sets the flags (so the Fire Forest's bit 0x100 comes with stages 8 to 11, the
  sub-areas 0x18, 0x1E, 0x15, 0x1B, "Firewalking").
- **Use**: `--chapter N`, `--story-flag N` / `--clear-story-flag N`, `--scene-done N` / `--scene-not-done N`,
  `--forest-stage N`, `--subarea N` (the stage giving that sub-area in the next forest entered, with `--scene`, or the
  current forest entered again). They are applied at the first frame the game is in a scene (after New game clears
  the block). F2 > Story shows and sets them. Verified: from s25000 (Wind forest, chapter 4), `--chapter 6
  --subarea 8 --scene 2` enters the Fire forest at stage 3, area 1 sub-area 8 ("Fire Spy 4"), drawn.

## Battles drawn (2026-11-23)

- **Battle stage**: the arena's models are single sub-files the game copies out of loaded resources (1737's pads to
  0x1B906C0 and on, 1732's 62 KB arena to 0x1B9A000) and relocates (14-15 pointer words, header and node tables).
  `discoverModelCopy` (runtime/jc2_meshes.cpp) matches such a copy against the loaded resources' model sub-files (at
  most one word in 64 may differ) and keeps it in `g_copies` (found again from memory after a state load). A chain in
  a resource's footprint but none of its models (the game reused the memory) is rediscovered too.
- **Overlapping overlays** (BozoEngine): the Arena's lesson scripts (m2esA3xx at 0x96A800, to 0x96D6C0) span the
  battle-effect slot 0x96B000; with an effect loaded there both headers match and the run ended ("ambiguous native
  module identity"). The module starting higher now wins over the other's tail (FunctionTable::moduleAt; each module
  keeps the lowest other start inside its span as its fast-path limit).
- **Getting a real battle**: the Arena's tutorial (hub A015 = scene 50, menu Arena, talk to the lady): states
  s23945_hub_menu, s24300_arena, s26200_arena_lesson. The battle's controls: Left/Right the command tables, L1 the four
  colour tables, Triangle Items/Escape. A battle started with `--battle` from before the hatching (no minion) waits
  forever; from s21900_battle_tamatoch it shows the hunter's minions but not the hunter (not yet compared with the
  Arena's setup).
- **Effect textures**: a battle effect's particles (the sleep rings, frame 27150 of the lesson) get their texture record
  from 0x13DB60(bank, slot, index) at the effect's set-up and keep a copy (0x1DD3D08 is the battle bank's record 12,
  bank 1 slot 0 at 0xDD6CF0): not in any bank when drawn, they came out as flat yellow squares. `residentCopy` finds the
  bank record with the same TEX0, place and size. JC2 prints "[jc2:fx] textured effect without a texture" with the
  banks when one is still missing.
- Open: one static mesh near resource 1595 (0x1B9DDB0) once in the lesson, not found. (Fixed 2026-11-30: a copied
  model over resource 1595, see "Playing on after the Arena lesson".)
- **`--battle` (2026-11-23, not finished)**: an event script starts a battle with command 0x1C of the executor
  0x1EB5D0 (third argument 1: the battle case at 0x1EC280; the kind, 0x89B071, from its fifth: 7 for the Arena lesson;
  the group from its fourth, `0x1A4CC0(n)` = 0x5857D0 + 0x30 n, 2000 groups, +0 the battle script's name such as
  "esAsg_Battle_Tutorial3"; the hunters' records +0x30 have the same layout, "eM2ARENA_BATTLE_LV2_1" for Garon). The
  scene then leaves with mode 3: the exit (0x1E7500) prepares the battle and installs 0x1E6520 for it and the way
  back. The launcher now does that from the scene step's override (step returns 3, the battle block filled; the intro
  camera plays), but the battle state 0x89B010-0x89B030 is the running script's context (copied from scene +0x10..+0x28
  by 0x1E5100, reset to "no script" by 0x1E51B0 from the battle handler): with no script behind it, the group is
  cleared, the battle shows four default bugs and waits for ever. To finish: start a real battle script (the group's
  name) rather than fill the block. Until then the Arena lesson (s26200_arena_lesson) is the battle to test with.
  - 2026-11-24: 0x89B010..0x89B030 is the running script's context (0x1E5100 copies scene +0x10..+0x28 into it as
    a script starts; 0x1E51B0 resets it: +4 = 0x19 "no script", +8 = -2); command 0x1C writes the battle block
    (0x89B070 -1, kind at 0x89B071, 0x89B074 the stage word, 0x89B07C 0, 0x89B080 -1) and the group pointer at
    0x89B028 itself. The lesson's context in battle: 2, 2, -2, 0x45, 1, 0, group 0x588020 (215,
    "esAsg_Battle_Tutorial3"), kind 7. Copying all of that (kind 7, the context) into the launcher still gives the
    four default bugs: the enemies come from 0x286260(group), which the field task 0x1A1670 calls only when its
    struct's +8 is 2 or 0x17 (its +0xC a 23-way state); the launcher's exit (scene step returning 3) does not
    reach it. Next: trace 0x1A1670's +8 / +0xC on the lesson's way into battle (an override, so a full rebuild).
  - Traced (JC2_TRACE_BATTLE=1: the field task 0x1A1670's +8 / +0xC, the enemies' set-up 0x286260, the scene exit
    0x1E7500): the lesson and the launcher take the same way (exit, field task +8 2 / +0xC 3, 0x286260 from
    0x1A1B58), but the launcher's group was 0 there: its write came before the scene step, whose script runner then
    copies the running script's context over 0x89B010..0x89B030. Fixed: the group is written again after the step,
    and for --battle-group the block as the lesson's command leaves it (kind 7, 0x89B074 0, 0x89B07C 3). A launched
    battle now has its group's enemies (215: the lesson's Rook and its minion; 145, "eM2ARENA_BATTLE_LV2_3": its
    three monsters). It still does not start: no command menu, nothing moves with Cross presses (40 s), the same with
    the lesson's script context (2, 2, -2, 0x45, 1) copied in. Next: the battle task's own state, where it waits.
  - Playable (2026-11-24): kind 3 battles run by themselves. `--battle 19` (Garon) from s25000_wind_forest_tamatoch
    plays (attacks, effects) and goes back to the Wind Forest; a kind 7 battle is an event script's (the scenes'
    scripts are the m2es* overlays), which drives it from its start: launched without it, it waits. So
    --battle-group now launches a kind 3 battle with the group as the party (the same record layout): group 145
    ("eM2ARENA_BATTLE_LV2_3") from the Arena hub plays (the enemies act, their effects, "No Divine Beasts." when the
    partner falls). The tutorials' and events' battle scripts (dialogue, scripted turns) do not run that way.
- Scene tour (2026-11-24: Throne Room state, --scene to 42 scenes across the table, 440 frames each, headless): 25
  run; 14 stop with a jump to 0 at 0x1A0FF0 right after the teleport: the scene table's kind (+0x1C) 2 to 5 has no
  entry function (+4 = 0: 634 of the 1208, cutscene and event stages the game enters another way), so the teleport
  now refuses those ("not a field scene"; kinds 0, the forests, and 1 have it: 574). The other 3 are stubs or
  unused: CE20's module is 0x140 bytes (two functions) and its table entry points past it (0x940140), U123 and U559
  read garbage. No new program D mode, no model or texture not found in the 25 that ran.
- Full field-scene sweep (2026-12-03, build c08cdfb: all 574 kind 0/1 scenes, each teleported to from
  s25000_wind_forest_tamatoch, 1,140 frames, 4 runs at a time, `build/scratch/sweep.sh`): 536 run to the end. No
  "not drawn" besides "no texture" (that state predates the upload map). The 37 that stop are teleport artifacts from
  a chapter 4 state: the four C*20 scenes jump to 0x940140 (the stub module above); 4 read wild pointers (U002, U406,
  U559 at 0x1A7294 read 0x42340000, a float; D006B); the rest wait for a load that never ends (dark-forest event
  scenes 183-215, D/G/K/P/U rooms, the A*08/A*12 forest rooms). The dark-forest ones ran when the story entered them (chapters 19 to 25).
- The hatching's light burst (s16200_hatch, Cross every 80 frames; frame 17000): as the flash fades the screen shows
  three vertical bands (the left third bright, the middle grey, the right ~10 px uncovered). Not the fade (JC2_FADE=0
  the same) nor the effect sprite (one camera-facing additive quad from 0x4136F0): resource 3889's additive (ALPHA
  0x48), unlit parts, above all 0xDC6850, drawn twice, colour alpha 0.22, UV 0.4..0.6 of its 64 x 64 glow (bank 0
  slot 0 picture 4), its triangles far past the screen (GS x 1119..3001). The bands' edges fall inside it: likely
  how its huge triangles are cut at the view volume (program B is drawn cut, not dropped), to check against the
  console or program B's clipping path. JC2_TRACE_DRAWS now also prints each part's texture, bank / slot / picture
  and UV range.
  - Program B's path for these parts (flags 0x4031: 0x4000, not 0x100 nor 0x800, 0x60 not both: L_0300 and on):
    each vertex's clip-space position by the clip matrix (vf16..vf19), CLIP on the last three, FCAND 0x3FFFF: a
    triangle with any vertex outside the volume gets ADC, dropped whole, as the projected path (L_2330) does. The
    port cuts static triangles at the volume instead (57567d8, for the holes dropping left near the camera); for this
    plane the console drops its big edge triangles, so bands may be the console's too. Left as is without a
    reference.

## IPU animations (2026-11-23)

- Besides the PSS movies, the game plays ".ipu" streams itself as animated textures ("ipum" header: size, width,
  height, frames; then intra-only IPU frames), driving the IPU directly. Scene D001's water is one (64 x 64, 298
  frames, at 0x1947B80 in that scene); the battle code uses the same player (0x415xxx, 0x432xxx). Before this the run
  ended on the first IPU register write ("unhandled device write at 0x10002000", pc 0x2B0F08).
- The player (0x2AF530-0x2B2260): a group (active one at gp-0x727C: +0 flags, +4 count, +8 objects of 0x70 bytes,
  +0xC the current one) of objects (+0 flags 1 on, 2 playing, 4 finished, 8 looping, 0x10 in the IPU, 0x20 held;
  +0x28 the stream; +0x38 / +0x3C frames done / total; +0x40 loops; +0x44 x +0x48 macroblocks; a ring of +0x54
  frames at +0x6C, +0x58 the next slot, +0x5C the frames waiting). The kick 0x2B1990 -> 0x2B1AC0 -> 0x2B0DA0 starts a
  frame (IPU reset, to-IPU DMA of the stream, FDEC the frame's flags, IDEC to RGB32 by from-IPU DMA); the from-IPU
  handler 0x2B1780 ends it (0x2B10F0) and starts the next until the rings are full.
- Native (`runtime/jc2_ipu.cpp`, BozoEngine `bozo/libs/ipu_stream.h`: FFmpeg's "ipu" parser and decoder): 0x2B0DA0
  decodes the next frame into its ring slot as the CSC lays it out (16 x 16 RGB32 macroblocks) with 0x2B10F0's
  bookkeeping; 0x2B1AC0 fills every ring and reports nothing in flight. `ffmpeg -f ipu` decodes D001's stream (297 of
  298 frames; the last one is short). JC2_TRACE_IPU=1 lists the streams opened, the group's state and the calls.
- Checked (2026-11-24, engine master 36991be and later, s24300_arena with `--scene 581`): D001 no longer stops. Its one
  object (0x1947AF0, looping) opens, frames are decoded into its two-slot ring and the game takes them (waiting 2, 1,
  2...), about one frame every two to three. Everything goes through 0x2B1AC0 (0 direct 0x2B0DA0 calls): with one
  object the DMA handler never asks for the next. Not seen on screen yet: in the arrival view nothing but the hero
  changes between frames, so the water is off camera or its uploads are not drawn by the native renderer; to find.
- Where the water goes (RAM dumps in D001, 2026-11-24): the game uploads each ring frame to GS page 0x3800 (TBW 1,
  CT32, 64 x 64) as 16 x 16 macroblocks (0x2AFA3C: the oldest frame from 0x2B1370, the transfer built by 0x2B04C0,
  the slot freed by 0x2B01D0); its own texture record (not in a bank) is at 0x1947A70 (+0x14 size 64 x 64, +0x20
  TEX0 0x198007800). It is drawn with a VU1 program the port does not translate yet, "program D" (microcode
  0x4DFF60, its DMA packet 0x4DFF50; 0x1FB330(packet, kind) picks it for kind 4, 0x4DFBE0 for kind 5), seven times
  a frame: per draw a context (0x1FB290: 0x31 qwords, camera and light matrices), a 9-qword block at VU 0x33, A+D
  TEX0/TEX1/ALPHA, then 20 batches of 84 qwords from 0x19CAF90 (a 21 x 20 grid, 3.6 units square: per vertex
  (S, T, 1, 0) with S, T 0..2, then (x, y, z, 1) with y the animated wave height). The submitter is 0x4314E0's
  kind-4 path (0x431700), a draw-list kick with 20 callers (the frame dispatcher 0x4333B0's bit 1 routine 0x206850
  among them). To show it: a native draw for program D's lists (the grid, its matrix, the IPU frame as texture).
- Native water (2026-11-24, `runtime/jc2_meshes.cpp` waterDraw): 0x206850 is the water routine (the frame
  dispatcher 0x4333B0's bit 1). The water system at 0x89D3E0 queues tiles (+0x14 count, +0x20 positions; D001: 7
  tiles of 3.6 x 3.6 from (5.4, 0, 1.8) to (9, 0, 16.2)), double-buffers its wave grid (+0x200 the one drawn; 0x206420
  moves the waves, a height field) and keeps the texture record at +0x260. The override runs the routine, then draws
  each tile's grid (20 x 20 quads) with world = the tile's translation, the frame's camera (0x6CC5F4[0]), the GS
  blend (Cs - Cd) 0x3F + Cd, depth test GEQUAL without write, and the picture the game took last from the IPU ring.
  Program D's microcode (dumped by walking its MPG packet, disassembled with TMB's tools/vu_disasm.py): init at 0
  multiplies the context's matrices (VU 0x49 = P V W, 0x55 = clip W), the water's path (VU 53.x = 2) at 0x5B0
  projects (x, y, z, 1) by P V W and clips by clip W: the same maths, no height offset.
- Where it shows: in D001's arrival view the room covers it. The world is y down: the hero's feet and the ground
  by him are at y -0.6, and the ground chunks (res 2690, flags 0x482A) line the channel there at about -0.3, above
  the surface at y ~0 (+- 0.05 waves); with the depth test off the water fills the channel's shape. The console
  agrees: program B places the room's vertices with P V W alone (its bit 0x2 only takes the colours from the
  vertices), and no draw of the frame masks depth (every ZBUF is Z32 with ZMSK clear). Walking up from the arrival
  point (pad UP for 150 frames from 24700) the pool beyond the plants shows the water, animated, between its banks.
- Program D in general (2026-11-24): the water is one user of a generic submitter. The frame's effects task
  (0x4333B0) calls one routine per bit of the area's effect flags, set per forest and stage by 0x433AF0 from the
  table at 0x64E2F0 (forests 0x19801 = bits 0x1 water, 0x800, 0x1000, 0x8000, 0x10000; area 1 adds 0x400 or 0x100
  by stage, see "Story state"); area 4 to 7 0xB800 / 0xB880). Bits 0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x80, 0x400, 0x800, 0x1000, 0x8000
  draw through 0x4314E0(object, position, texture animation, GS parameters, t0, camera index; f12 scale); 0x40 and
  0x100 select a fifth program (kind 5, 0x4DFBE0) directly. The object's +0x30 is program D's path (VU 53.x) and
  sets the batches (0x432170: per mode the vertices a batch and qwords a vertex). The GS parameters are three A+D
  pairs: ALPHA (FIX in its high word), TEXA, TEST. The port now overrides 0x4314E0 itself and draws mode 2 (the
  water's strips), 0x40 (path 0x1630: (x, y, z, size) + colour, a quad flat in x z, corners at +-size/2 on x and z)
  and 0x400 (path 0x21D8: (x, y, half width, half height) in GS coordinates + colour, a screen quad at Z 0xFFFF)
  with ALPHA, the alpha test and the depth test from the parameters; other modes are listed once.
- Effect textures are the open part: the records are the effects' own (not in the banks). The water's is found by
  its IPU object; the Wind Forest's light spots (mode 0x40, record built by 0x22D7D8) sample page 0x3800, the water
  animation's page, with no IPU playing there; its sparkles (mode 0x400) use picture 0 of a TIM2 the effect keeps
  (0x89DD00: record, TIM2), but matching a record to a loaded TIM2 by format and size is ambiguous (five candidates
  in that forest), so it is used only when unique. Both stay undrawn for now. The way out: follow the game's own
  uploads (which picture went to which page and CLUT) instead of guessing from the record.
- Uploads followed (2026-11-24): the game starts its VIF1 and GIF transfers itself (its packet lists' kick
  0x13E0D8 / 0x13E1D4 and others write CHCR; it never calls sceDmaSend for them), so BozoEngine gained
  Libraries::dmaStarted (called as a channel starts, before the I/O library completes it). JC2 walks the chain
  (DMA tags; with TTE each tag's whole qword reaches VIF1, its lower half ignored: kept as padding, or DIRECT's data
  lands half a qword off), VIF1's codes (DIRECT carries GIF data; UNPACK, MPG, STMASK, STROW / STCOL skipped by
  size) and the GIF stream, and notes each image transfer (BITBLTBUF, TRXPOS, TRXREG, then IMAGE: the RAM its pixels
  came from). An effect record outside the banks is then assembled from the transfers into its page (CT32 / 24 /
  16, PSMT8 / 4 with the CLUT uploaded at CBP, TEXA from the effect's parameters) and read from that RAM, as TIM2
  pictures are; no GS memory. The Wind Forest's whole frame chain (about 2 MB, 25,000 GIF qwords) walks through.
  Its dust motes (mode 0x400, a 64 x 64 4-bit grain cloud) now draw from their upload when the forest is entered
  in the run (a state saved before the upload map existed has none: the effects started before it stay undrawn).
  The light spots' page 0x3800 gets no upload in the Wind Forest: still undrawn. JC2_TRACE_UPLOADS=1 lists the
  chains and transfers, JC2_DUMP_EFFECT_TEXTURES=dir writes each effect texture once.
- Forest survey (Throne Room state, --scene 0..9, 440 frames each): Wind 0x400 (dust) and 0x40 (light spots, no
  texture); Water and Fire 0x2 (water); Lilith's Nest 0x20 and 0x80; Earth, the dark forests and the tutorial none
  in that time. Translated next: path 0x1240 (mode 0x20: (x, y, z, size), colour, (cos, sin); a camera-facing quad
  on VU 28 = the view's y row negated and VU 27 x it (VU 27 its z row), turned on screen about its centre with y
  stretched by 2.14393 for the turn) and path 0x1C30 (mode 0x80: colour, a direction t, (x, y, z, width); a ribbon,
  p +- (VU 27 x t) width, one strip a batch). Lilith's Nest's fireflies: spinning sparks (0x20) with ribbon trails
  (0x80), additive (ALPHA 0x48: Cs As + Cd), fading in after arrival.
  Compared with PCSX2 (2026-12-07, both teleported to Lilith-Nest 2): the trails sample the right half of the
  sparks' 64-wide 4-bit page with CSA 1, a violet palette. The game's TEX0 (0x14EBD0) takes CSA from the record's
  +0x48 (bits 6-11 plus 12-21), not from its +0x20 (CSA 0: the sparks' blue-white palette, which drew the trails
  grey-white); gsPicture applies it now. The PS2's trails look dotted: ribbons 1 to 2 pixels wide at 640 x 448.
  Same survey: the Earth Forest's spores (Groundwork 1) and Nico's glow match PCSX2 (127 spores in both frames, the
  same light per spore within 15%), as does the Fire Forest's heat haze.
  Stage sweep against PCSX2 (both teleported, port frame 5600 / PCSX2 read 6600, both scaled to 320 x 240, mean
  |difference| out of 255): Water 2.49, Fire 2.92, Dark Wind 2.79, Dark Water 2.53, Dark Fire 2.39, Dark Earth 2.19,
  Lilith-Nest 2 2.35, Groundwork 3.56, the Wind Forest's first battle 3.60 (both met it on the same frame). The worst
  cells are the minimap's and the scattered effects' (sparks at other places of their random paths), not a missing
  draw. `build/scratch/tools/cmp_stage.sh NAME SCENE STAGE` and `cellcmp.py` redo it.
- Towns and battles (same survey; Arena route for D001, the two battle states): mode 0x10 in the Room of Life (49)
  and the Jade Throne Room (50) from 0x422A9C, mode 0x1000 in the Training Forest (44) from 0x47C118, none in the
  battles. Translated: path 0xC50 (mode 0x10: (x, y, z, size), colour; path 0x1240's camera-facing quad, not turned)
  and path 0x18F8 (mode 0x1000: (x, y, z, size), colour, (cos, sin); path 0x1630's flat quad turned about y,
  corners p - u, p + w, p - w, p + u with u = (h sin, 0, -h cos), w = (h cos, 0, h sin); 25 a batch, 3 qwords). Both
  small (8 elements), depth-tested, additive; not yet told apart on screen from the scenes' own lights.
- Render targets: 0x4314E0's t0, when set, is a target (0x4326D0 writes it: FRAME from +0 FBP, +4 FBW, +8 PSM;
  XYOFFSET +0xC / +0x10; SCISSOR +0x14 x0, +0x18 y0, +0x1C x1, +0x20 y1; a clear sprite of +0x30..+0x3C's colour).
  The Wind Forest's "dust" (mode 0x400) is drawn into page 0x3800 (FBP 0x1C0, 64 x 64, offset 2016 so that GS
  (2048, 2048) is its centre), not on screen: the light spots (mode 0x40, record 0x89DBD0) sample it; the light
  spots' own t0 is the 640-wide display buffer given back. Native: a target narrower than the display (FBW <= 4) is
  a picture made on the CPU (cleared, the quads rasterised with the texture, the vertex colour, the alpha test and
  ALPHA), kept as that page's texture for the records sampling it. The dust no longer covers the hero. The light
  spots drawn with it give a dust haze over the whole view (20 quads, 2 x 2, no depth test, ALPHA 0x44, vertex
  alpha rising from 1 to about 30 after arrival): not checked against the console, so off unless
  JC2_RENDERED_EFFECTS=1.
- Engine master since this merge answers the IPU's registers as an idle decoder (libs/io.cpp), so without the native
  player the game would no longer stop there: it would run on with frames never written.
- Testing gotcha: `timeout` (msys) and `scripts/bench_run.sh` lose variables set in front of them (JC2_TRACE_*): put
  `env VAR=1` in the command after bench_run.sh.
- The JC2 save states (before 2026-11-24) needed the engine to read four older section layouts: pad (libpad2 sockets),
  mpeg (`inputEnded`), sif (the IOP's software registers) and the 989SND section (absent).

- Program D modes 0x2000 and 0x800 (2026-12-03; the last two the playthrough's logs listed as not translated). The
  microcode (MPG chunks of the packet 0x4DFF50: 0x4DFF60:0x0:256, 0x4E0768:0x100:256, 0x4E0F70:0x200:256,
  0x4E1778:0x300:256, 0x4E1F80:0x400:120; build/bozo/analysis3/vudis.py) dispatches on VU 53.x at 0x37: mode
  0x2000 -> 0x1E9 (path 0xF48), 0x800 -> 0x3C9 (path 0x1E48). Path 0xF48 is path 0xC50's camera-facing quad
  (mode 0x10: (x, y, z, size), colour) with a constant depth (1.6e7 by FTOI4): **Nico's glow** in towns and hub
  rooms (caller 0x422A9C, additive ALPHA 0x48; mode 0x10 from the same caller in the forests), missing until now.
  Path 0x1E48 is path 0x1C30's ribbon (mode 0x80: colour, t, (x, y, z, width)) with d = t width as given, not
  turned to the camera: from 0x43B88C, 20 elements, vertex alpha 0 to 2 (a faint trail; seen in the Wind
  Forest's guardian event, s257690_k007_done + build/scratch/gu.pad). Both drawn natively (runtime/jc2_meshes.cpp).

## Heat haze, VU1 program E (2026-11-24)

The Fire Forest's stages 8 to 11 ("Firewalking") set the effects task's bit 0x100, whose routine 0x1FCF30 drives the
fifth VU1 program (kind 5: microcode 0x4DFBF0, 107 pairs, uploaded by 0x1FB330). Reached with `--forest-stage 8
--scene 2`; read from a frame's packet list 1 (the routine appends to it, then to list 5).
- Program E draws in screen space (no matrices): MSCALF 2 kicks an A+D packet at VU 0x34; MSCNT runs a batch at TOPS
  (+0 a GIF tag, PRE with its PRIM, count in x). VU 0x33.x bit 0: a vertex per qword (x, y, u, v) in GS pixels, 7 a
  strip, UV max(u, 0), max(v, 0), colour VU 0 (128, 128, 128, 128) with alpha - 64 except vertices 1 and 4, ADC on
  vertices 0, 1 and 4 (each strip two ribbons: triangles 012, 123, 345, 456). Bit 1: three qwords a vertex (UV, colour
  with alpha |a| + 31, XYZ as is).
- The haze (one frame: 66 batches, 3220 vertices): the setup (0x1FDEA0, 0x1FD0F0) copies the 640 x 224 frame (TEX0_2
  TBP 0x8C0 = FBP 0x46) to a 320 x 112 image (FRAME_2 FBP 0x129, XYOFFSET_2 (1888, 1992)) with a sprite, alpha 0x40,
  no blend; TEST "alpha NEVER, FB_ONLY" writes colour and alpha without Z. 460 strips (0x1FDC40, vertices from
  0x199D510) sample the frame at shifted UVs into the image (ALPHA 0x44, alpha 64 / 128). A DIRECT fan (0x1FD5D0,
  context 1, TEX0_1 the image, TCC 1, bilinear) lays the image over the frame, vertex alpha 0x20 at the centre and
  0x60 at the corners: a shimmer, stronger toward the edges.
- Native (`runtime/jc2_meshes.cpp` heatHaze, override of 0x1FCF30): the routine runs, then the chain it appended is
  read as the GS takes it (VIF UNPACK / DIRECT / MSCALF / MSCNT, program E's two paths, A+D writes, sprites, strips
  and fans with ADC). A buffer 640 wide is the frame so far (Material::fromFrame, source 0), the image auxiliary target
  2 at its size; drawn after the effects, before the depth of field and the fades. Seen at stage 8: the edges soften
  (edge strength -33% top right, -26% left, -15% centre); not compared with a console capture. JC2_HEAT_HAZE=0 turns it
  off, JC2_TRACE_HAZE=1 counts it.
- Forest survey by stage (`--forest-stage N --scene S`, from s25000, 2026-11-24): the Water Forest's stages 8 to 14
  (bits 0x2, 0x10: 0x22CED0) use program D's mode 0x8, the Earth Forest's 8 and 12 and the Fire Forest's 4 (0x22C290,
  0x24C6B8, 0x4774E8) mode 0x4. Paths 0x740 (mode 4) and 0x9C8 (mode 8) are the same but for a constant k (0.707107,
  60): per element (x, y, z, size), colour; a camera-facing triangle p - a s + b s, p - a s - b s, p + k a s (a, b as
  path 0x1240's), ST (u1, v1), (u0, v1), ((u0 + u1) / 2, v0), dropped whole when a corner is outside the clip volume.
  Drawn natively: mode 8 is the rain of "Water Shade", mode 4 the drifting spores of "Groundwork".
- Bit 0x4000 (0x4AF990, flags 0xD880: the dark forests' late stages) draws an object (0x8BF424) that an event sets
  up (0x1F5290 from the scene scripts, resources 0xD02 / 0xD04 through the callback 0x4AF7D0). A stage forced
  without that event leaves it null and the routine faults in sceVu0CopyVector within 8 frames: an artifact of
  forcing the stage (Dark Wind 12, Dark Fire 24), not a port fault. No forest's table sets bit 0x40 (0x205990).

## Memory card saves on BozoEngine (2026-11-24)

- Loading: the title's Continue lists the card's slots and loads (s0 the fork's save of the Training Forest: "Load
  Successful", back in the forest). The game takes a slot's file as the directory listing's entry slot + 6, so the
  listing must keep the card's creation order (BozoEngine's card lists by the host files' creation times): a card
  folder copied file by file in another order (cp -r: names) lists every slot empty and Cross loads nothing.
- Saving: the hub menu's Save (s23945_hub_menu: five Downs, Cross, Yes, a slot, Yes) writes the save (141,940
  bytes); on an empty card the game makes the folder, icon.sys, the three icons and the three slot files first.
  Loaded again in a fresh boot it resumes at the hub.
- Fixed in BozoEngine (jc2/native-irx-host): a save state restored the cards' contents but not their host folder,
  so every save made after `--load-state` stayed in memory and was lost. A state loaded now takes cards kept in a
  folder back from the folder (a console's memory card is not part of a save state); cards in memory stay the
  state's. And state::Archive::end closed a section before checking its size: a reader trying an older layout
  (the libraries' sif section) that failed there rewound into a nameless section and the load failed further on.
  Both with tests (bozo-libs-tests, bozo-state-tests).

## Playing on after the Arena lesson (2026-11-24)

- From s26200_arena_lesson, Cross every 70 frames plays the lesson's battles through (formations, Earth beasts,
  Poison Haze, the capture effect); state s33600_after_lesson keeps the end. The next battle (a hunter's, from about
  frame 37,200) takes commands: Right opens Kahu's ring (Burn Hit, Medina, Give up...), Cross picks; Cross alone
  picks Summon ("No Divine Beasts"). Right + Cross every 250 frames plays it to frame 43,900 with no port fault.
- A text box seen empty for one frame (42,400) is the box closing after Cross, not missing text.
- (2026-11-30) That "hunter battle" is the lesson's practice loop, not a story battle: after each fight the lady asks
  again (Fight with a Water / Wind / Earth Beast, Can you explain again?, Stop fighting), and Cross picks the first.
  State s35000_practice_menu has the menu open; Downs at 35060/35090/35120/35150 and Cross at 35210 pick "Stop
  fighting" (a Down at 35000, while the menu fades in, is lost). "You fought hard. This ends your battle practice
  session.", then her talk about the BeastHunter mask, reputation and the Arena's advancement tests, done by about
  frame 40,000; state s40600_after_practice (her last line still open: Cross closes it). Played to frame 60,000 on
  BozoEngine master daaf180 with no fault, 60 game frames/s in the hidden window.
- Leaving the Arena room is not found yet: holding any direction for 240 frames, the top right doorway (the green
  beast stands in it), Cross on the big yin-yang platform and Cross on the small disc by the beast do nothing.
  Triangle opens the field menu (Items, Formation, Status, Options; Go Temple greyed). --scene 50 lands in the Jade
  Throne Room, not the hub menu. Next: read the player's position and the warp check (the disc test near line 584)
  from RAM to script it by numbers, rather than by guessed pad timings.
- Levant's world matrix in the Arena: 0x6D6580 (rows: rotation, then the translation x, height, z at 0x6D65B0; a
  copy at 0x746580). At s40600 he stands at (1.23, -0.29) by the small disc; Left moves x down about 0.076 a frame,
  Up moves z up; Down 60 frames puts him on the big platform at (0.63, -3.59). Cross within 0.75 of the origin (the
  small disc) does nothing.
- In the Arena Cross anywhere starts the lady's two lines again (the "!" over Levant is her); in the Jade Throne Room
  (--scene 50) Cross on the centre disc opens the hub menu (Throne Room, Room of Life, Arena, Kikinak & Co., Lounge,
  Save; code 0x423680, hints at 0x64A470, its task record 0x649F20 is entry 17 of the table at 0x4E6EA0).
- The training is not finished by "Stop fighting": the king (Throne Room, talked to from the centre disc, Up 90
  frames then Cross) says "What's wrong? You're not finished with your battle training. Listen close to the Arena
  instructor to learn all about the BeastAmulet.", and the left disc (Left 40, Down 12) does nothing, also with
  --chapter 6. A Wind Beast practice battle (Down, Cross on the practice menu; opponent Ad Sula) changes nothing in the
  story block (chapter 5, the same flags), and the script's Right+Cross reached "Give up". Not found: what the
  instructor counts as finished.
- The Throne Room's script is m2esA015 (scene 50; compiled MIPS at 0x940000, one routine 0x9404F0 with three events,
  each opened by 0x1F3390 command 0xA4 with a target: 0x34 the king, 0x8F and 0x8E two others, then command 0xA5;
  the third picks between "Where do you think you're going? ... walking through the Forest" and "First ... egg and
  train for battle" with command 0xA1 3). --scene 50 always loads this script; the later scenes A016, A018... are
  likely the room's later versions. The king's lines in it are all the training ones.
- Teleported past (the owner's choice): from s41000_throne_after_practice, `--chapter 6 --scene 0 --scene-at 41060`
  enters the Wind Forest, "Wind Bound 1", drawn, no fault to frame 46,000; state s41900_wind_ch6.
- Fixed (runtime/jc2_meshes.cpp lookup): the Wind Forest's first random battle (state s45900_wind_battle) drew on
  black, its stage missing ("static mesh ... (resource 1595): not in the pack"). The stage is a model copied alone
  (resource 1704's sub-file at +0x20, 19,040 bytes, to 0x1B9C940) over memory the records still gave to resource
  1595, a picture and a table with no models; lookup returned nothing for a resource without models instead of
  searching for a copy, as it does for a resource whose models are not there. With the search, the forest battle has
  its forest wall and ground, and the Arena battles get Levant's own formation ring back (it was missing, only the
  opponent's was drawn; the same kind of copy).
- The Wind Forest's battle plays through with Right+Cross every 250 frames (Burn Hit wins it): "Experience earned!!",
  back in "Wind Bound 1" (states s45900_wind_battle, s48500_wind_xp).
- Fixed (runtime/jc2_2d.cpp): no numbers anywhere (levels, HP/MP, Wt., reputation, money, the battle's experience).
  Two causes. The font slots are six, slot n loaded with kind n by 0x164A80 (resources 0x625-0x62A; 3 is the numbers
  font, 16x16 cells, 4x4, "0123456789MP/Lv "), and the port knew three. And numbers are drawn by 0x163770(number):
  0x1647E0(number + 0x10, number) writes the digits into the text record at number + 0x10, then the record is drawn
  as 0x1636E0's (0x163800); only 0x1636E0 was replaced, so the formatted records never reached the native text. Now
  0x163770 runs the game's formatter and draws the record natively.
- Exploring on from s48500_wind_xp (walk 150 frames in turn, Right + Cross between): "Lv. UP!" and "SPT+1" after the
  battle, then 10,000 frames in "Wind Bound 1" with no fault and no other battle; state s55000_wind_explore. Once:
  "skinned mesh at 0xe7cab0 (resource 1869): not in the pack" (1869's model at +0x40, 100,032 bytes, is in the
  pack; not looked into). A purple box seen empty in one capture was the "Experience earned!!" box closing.
- Looking for the forest's exit by headless steps (build/scratch/explorer.py, not in the repo: load a state, hold a
  direction 60 frames, save, read RAM; about a second a step): Levant's matrix is at 0x6D6580 in the forest too
  (translation at 0x6D65B0); the forest is several screens with their own coordinates (stepping off an edge jumps
  them, stage and sub-area unchanged); the word 0x6CC610 differs by screen in the field (27 the start screen, 19 and
  10 others; it also changes in battles, so it is not a screen index as such). 600 steps (to frame 108,844, one
  battle fought) stayed mostly on screen 27, walls blocking most moves, and found no stage exit. The actor table's
  +0x190 positions are zero in the forest.
- Teleported on (the owner's choice): from s55000_wind_explore, `--forest-stage 1 --scene 0 --scene-at 55060` enters
  "Wind Bound 2" (state s55900_wind_stage1). Played to frame 66,000 with no fault: screens of forest and a crystal cave,
  a battle at 58,100 (state s58000_wind2_battle) won with Burn Hit, damage "35", "Exp 16", "Exp 40", "Lv UP!", "HP+3",
  "STR+1" all drawn. Black frames at 58,500 and 58,900 and a dark one at 60,500 are fades (battle to experience, to the
  field, a screen change). Once each: skinned meshes of resources 1869 and 1886 "not in the pack".
- Each forest has 36 stages (0x5CA340 + 4 area: the stage -> sub-area words); in the Wind Forest stages 15 and 29 give
  sub-area 40. `--forest-stage 15` enters "Wind Patina 4", cliffs under the sky (state s55900_wind_stage15): played
  to frame 66,000 walking, no fault, no warning, no battle and no story event met.

## The forest's map: objects, doors, the stage exit (2026-11-30)

- **Field objects**: `*(*0x6C4888 + 0x24)`, 0x370 bytes each (0x1D76B0(i, out) copies object i's position, +0x110).
  +0 the screen tag (0xFFFF the stage's main area, 0xFF00 + n the side room n; object 0 is the player's, tag 1),
  +0x10 flags (last byte 1 = active), +0x14 the type in its top byte, +0x50 a parameter. Wind Bound 1 has 30: on the
  main area four doors (type 6, each with a type 0x12 beside it; +0x50 the side room it leads to: object 2 (21.85,
  10.26) room 0, 4 (11.7, 13.59) room 1, 6 (9.98, 23.88) room 2, 8 (20.12, 20.57) room 3), the stage exit (object 10,
  type 9, (26.76, 26.68), a blue portal), a type 0x16 at (0.27, 3.94); each side room a type 9 at (-0.02, -8.78) (the
  way back), a type 0x18 or 0x16 at (0.27, 3.94), and others (type 5 at (-0.8, -1.23) in rooms 0-2, type 3, and in
  room 3 a type 1 at (0, 0), inactive).
- **Levant's position**: his matrix at 0x6D6580 (translation 0x6D65B0) in every scene seen; each screen has its own
  coordinates. The camera turns the pad (main area: Up about (+0.06, +0.06) a frame, Left (-0.06, 0); in room 3 Up is
  -z).
- **The field's state**: the scene's event record at scene + 0x280 (the Wind Forest's scene object 0x1E2CDB0), copied
  each step to 0x89B010.. by 0x1E5100 (0x89B014 the state): 0x19 walking (0x1E51B0 resets to it), 3 in a battle, 6 a
  door, 9 on the stage exit, 1 at an object to use. The field step 0x1E4220 (from the scene step 0x1E7B90) switches on
  it. State 9 runs 0x1E4A20: the stage moves on (0x1E5360: pending stage 0x878614 = stage + 1; area 8 has its own
  order) only if bit `stage` of the area's exit mask is set (0x1E5640: word 0x89AF18 + 4 area); taking it sets the
  same bit in the game block's cleared mask (0x1E56F0: 0x878A1C + 4 area). The exit mask is set by 0x1E5690, called
  by state 1 (0x1E4FB0: Cross at an active object, which it also activates, 0x1D7800) and by the event executor's
  command (0x1EB5D0); cleared at New game (0x1E58E0).
- Walked there by headless steering (build/scratch/goto.py: probe two directions, then short holds toward waypoints):
  from s55000_wind_explore along the main area's right side to the portal (27.06, 26.53): state 9, nothing happens,
  the exit mask 0 (state s56435_wind_exit). Through door 8 to room 3 (s58531_wind_room3) and to (0, 0)
  (s59188_wind_room3_centre, crystals and a sparkle): Cross does nothing, the object stays inactive, the mask 0. Not
  found yet: what makes the type 1 object active (or which event opens the exit) in this stage.
- The game's own help: "The keyspores from the ogrevine can be taken to open the buds of the princessvine to get to
  the next Forest level" (0x68AD20); "You swallowed the Keyspore." (0x695A90). Field states: 4 and 5 (0x1E4CB0) take a
  pickup on Cross (0x189CC0 room, then 0x1D7490 switches the object off: the only code that clears the active byte;
  none sets it, so objects come active or not from the stage's data), 0x15 (0x1E4D50) uses an object (0x1DFB00),
  0x14 (0x1E4E40), 0x16 (0x1E4EE0), 1 (0x1E4FB0, the exit's opener). The type 5 objects are pickups: +0x54 holds a
  value (room 0's 0x5D, room 1's 4, room 2's 0x37; the portal's +0x54 is 0x64).
- Played it: through door 2 into room 0 (s61819_wind_room0); a battle started on the way in, won with Right + Cross
  (s67820..s74000_wind_room0), then at room 0's pickup (-0.8, -1.23) state 4 and Cross took it (object 20 switched
  off; s75454_wind_got_item), back out and to the portal: state 9, the exit mask still 0 (goto13). The main area's
  type 0x16 at (0.27, 3.94) shows nothing to use. Still open: where the keyspore comes from (rooms 1 and 2's pickups
  not tried) and what then makes the bud (room 3's type 1, inactive) usable.
- Room 1 (door 4; (3.12, 3.12) is its far corner, where the first explorer stuck): its pickup at (-0.8, -1.23) taken
  the same way (state 4, Cross; object 24 off), the exit mask still 0 (states s_wind_room1, s_wind_room1_item,
  s_wind_out_room1). Room 2 (door 6 at (9.98, 23.88)) not reached: west of it Levant moves only along x (5.3 to 7.1,
  z fixed at 24.1) and +x is blocked at 6.94 (s_wind_near_door6). Steering by the pad without the walls (goto.py:
  greedy, eight directions, sidesteps when blocked) does not find a way round; a route needs the stage's collision
  data or a reference of where the paths go.
- **Collision (walkable floor)**: 0x19A200(point) asks the map: s0 = `*(*(*0x520C2C) + 0x24)`; s0 + 0x14 the cells
  (magic "\0GDE", +4 count, +0x10 + 4i an offset from the list to cell i: +8 x, +0xC z of its centre), s0 + 0x1C the
  shapes (same header, offsets to blocks). The cells within 3.2 of the point (0x404CCCCD) are tested by 0x199A60, a
  crossing-number point-in-polygon over the block: +0 count, polygons from +0x10 (+0 vertices, +4 attribute, +0x10
  the box x0, z0, x1, z1, +0x20 the vertices, 16 bytes, x at +0, z at +8). Wind Bound 1's main area: 25 cells, 230
  triangles, all attribute 2: a ring of narrow paths with branches to the doors and the exit (Levant walks along their
  edges, so a planner keeps the points within 0.2 of an edge too). build/scratch/polys.py draws them,
  build/scratch/plan.py plans a route (0.2 grid, discs kept off the other doors), goto.py follows it.
- With the plan: from room 1's door to door 6 along the left side and the top-left strip, then Right 20 frames into
  door 6 (s_wind_by_door6, s_wind_room2); room 2's pickup taken (object 28 off). All three pickups taken, a battle
  won: the exit mask stays 0 and the bud (room 3's object 14) stays inactive. The pickups change nothing in the
  game block but 0x878B8B (0 -> 0x10) and the pending side room 0x8788DA. Type 3 objects are the Kalma (state 3:
  talking starts a battle; room 0's object 17, main area's object 1 at (13.44, 28.04) not met yet). Still unknown:
  where the keyspore comes from (an ogrevine: none identified among the objects) and what makes the bud usable.
- The pickups are items, not keyspores: the list at 0x8848C8 (a name and its id) went from "Alcoch" (0x5D, room 0)
  to "Flawed Stone" (0x37) with room 2's. The main area's type 3 at (13.44, 28.04) is beside a large pod plant
  (glowing yellow-green cells); Cross there and facing it start nothing (state stays 0x19). Almar's Guides
  (almarsguides.com, Jade Cocoon 2 full playthrough): "To progress from one level to the next you'll have to defeat
  a boss" (beat Level 1's boss to unlock Level 2); keyspores in Ogrevines are named there only for the post-game
  Lilith's Lair. StrategyWiki and GameFAQs refuse automated reads (HTTP 403). So the exit likely waits on the level's
  boss (room 3's inactive type 1 object, or an event that the story or a Lounge job sets up).

## Cheats to advance (2026-11-30, the owner's call: "do cheats / tools to advance")

- `--open-exits` (F2 > Story "Forest exits open"): every frame the forests' exit masks 0x89AF18 + 4 area are set,
  so a level's portal takes Levant on through the game's own path (0x1E4A20 -> 0x1E5360; the stage is marked
  cleared, "Continue game?", the level map with its BOSS island, "Go ahead", the next level loads).
- `--warp X,Z`, `--warp-exit` (F2 > Story "Warp to the level's exit"): once Levant walks (state 0x19), every
  16-byte-aligned copy of his position's x and z gets the new ones. His live position is the game block's 0x878B20
  (his matrix is at 0x6D6580 + 0x30 on some levels only, another slot on others; actor 0's +0x110 is stale on
  some levels). Warping onto the portal puts the field in state 9 and, with the exits open, Cross through the menus
  takes the next level.
- build/scratch/levels.py (not in the repo) chains it: from Wind Bound 3 (s_wind_* states) the Wind Forest went
  stage 3 to 15 in about 20,000 frames, one level a round (sub-areas 2, 8, 10, 12, 9, 24, 27, 30, 21, 26, 31, 33,
  40), no fault. State s233940_wind_stage15_cheat is the arrival on stage 15.
- Stage 15 (sub-area 40, Wind Patina 4) starts a battle at once: "Ronga-Ronga is looking around.", a hunter with
  three beetles ("Ad Slahnit", "Maldiard"); Levant has no Divine Beast with him (Cross picks Summon: "No Divine
  Beasts."), the boss hits for 338 and from about frame 240,700 a purple box stays empty and the battle waits.
  JC2_TRACE_TEXT=1 (runtime/jc2_2d.cpp) prints each string drawn: none for that box, so its text (likely a defeat
  message) comes another way. The battle units' records (names, HP) are copied around 0x1C74000-0x1CAD000.
- The battle-win cheat is not done: RAM dumps every 200 frames through the stage 15 fight show Levant's HP word at
  0x1C8B514 going 78 -> -260 (the 338 hit) and an enemy's 309 -> 287 at 0x1C8BF54, but that area is reused memory
  (the words around change wholesale), not a fixed unit table; the "Experience earned!!" string is reached through
  the message table at 0x5D9854. Not found yet: the battle units' table and the victory check.
- Skipped the boss instead: from stage 14 (lv8 l10w), `--forest-stage 16 --scene 0` enters stage 16 (sub-area 4;
  s233630_wind_stage16); the level loop then took stages 16 to 29 (sub-areas 4, 18, 1, 19, 32, 15, 14, 3, 28, 22,
  23, 29, 34, 40) with no fault, chapter still 6. Stage 29 is "Wind Sport 7", a cliff top with no field objects (no
  portal: the loop stops; s258290_wind_stage29). The forests' levels alone do not move the chapter.
- `--win-battles` (F2 > Story "Win battles"): Levant's beasts take no damage and any hit on another unit finishes it,
  so the battle ends the game's own way. It wraps 0x275890, which applies one target's share of an action (a3 the
  action, +0x14 the target's record; t0 the target's index; the HP change the word at +0x20 + 4 * index, added to the
  record's +0x354). A unit's record is 0x9B0 bytes: +0x350/+0x354 the HP (maximum, value), +0x3E0/+0x3E4 the MP,
  +0x40C 3 for Levant's beasts in the field (Medina and Agnite in the Water and Earth fights; 0 for the Water boss and
  Cocona's beasts), +0x4E8 a name; the record after Levant's beasts is Levant's own (1 HP in the duels: a hit of 1 on
  it loses the Fire Forest's duel, so the cheat protects it too). The battle keeps several copies of its unit table (a header record with 11 at
  +0x840 before each), not in the same order: in the Earth fight one copy has Cocona's beasts in slots 1-4 and
  Levant's after, another Levant's first, so neither a slot nor +0x68C (3 for the Water boss, 0 for Cocona's beasts)
  tells the sides apart. The first version read the two stat blocks the other way round and zeroed the "side 0"
  units' +0x3E4 every second, the MP of Levant's own beasts; its Wind stage 15 "win" came from the fight going on as
  usual. Writing the HP between frames does not do: at 0 nobody acts again, at 1 the Water boss heals (Yagiluna)
  before a hit lands, and a copy brings a value back. `JC2_TRACE_BATTLE=1` prints every hit (target, HP, change).
  Duels where no beast of Levant's comes in still need "Give up".
  `--poke ADDR,VALUE,FRAME` writes a word at a frame (the test tool used to find this).
- With it the stage 15 boss is won (s243000_wind_boss_won): an Attack for 104, "Oh, no... I lost...", then the
  hunter's scene ("You did it, Gil. Great!", "Now I can continue my tail research and Orb research... The Orb does not
  shine? Still insufficient?", "Let's hurry up and battle him again."), back to the Jade Throne Room (scene 54),
  chapter still 6 (s248900_after_boss). The king: "Go into the Forest again. You remember how to go through the gate,
  right?"; the left disc by Left 40 + Down 12 and Cross does not take Levant yet.
- The Throne Room's interaction objects (all type 2, +0x50 the script's target): the king 0x34 at (0, 5.55) and
  (0, 3.39), the centre disc 0x90 at (0, 0), the right disc 0x8F at (3.69, 1.23) (the Kaya Gate's lines), the left
  disc 0x8E at (-3.69, 1.23) with tag 0xFF34 (not 0xFFFF: off, which is why Cross there does nothing).
- `--scene 0` from there enters Wind Bound 1 (stage 0) again although stages 0-14 are marked cleared (0x878A1C + 8 =
  0x7FFF); `--forest-stage 16` enters level 2, whose levels (16 to 29) the loop takes again with no event scene and
  nothing at stage 29. The forests' event scenes are the K ones (736 K001 .. 746 K104; 740 K005 the stage 15 boss).
- `--scene 741` (K007): Ronga-Ronga again ("Well, well, you have come back again... the Orb does not shine for me at
  all... Shall we fight again?"), a battle. The win cheat now writes every second from two seconds in (once was too
  early: one table of four built). It zeroes the 12, but Levant can do nothing in this duel (Cross: Summon, "No
  Divine Beasts."; Triangle: "Items" ("No items.") and "Give up"; the other buttons nothing), and the enemies at 0
  HP do not act, so nothing ends the turn (the stage 15 win came from an enemy acting after the write). "Give up"
  (Triangle, Down, Cross) ends it: "Ouch, ouch. I was almost there...", then the same closing talk as the win. The
  field menu shows Levant's two beasts in formation at Lv. 5, full (s249690 tr.state); why none comes into these
  duels (and what Summon needs) is not known.
- Giving up (Triangle, Down, Cross; repeated every 400 frames, as a single try can land on a message) plays the same
  end as the win: "Ouch, ouch. I was almost there...", then Kahu to Levant ("You did it, Gil. Great!": this save's
  player is named Gil), Ronga-Ronga's "The Orb does not shine? Still insufficient?... Let's hurry up and battle him
  again.", back to the Jade Throne Room (scene 54) and the king's "Go into the Forest again." (s266690_after_k007).
  Chapter still 6. `--scene 742` (K009) loads Wind Bound 1 with no event. So far the loop is: forest, Ronga-Ronga,
  Throne Room; what makes "the Orb shine" (and moves the chapter on) is not found.

## Back on the story's path (2026-11-30)

- The Wind Forest at chapter 6 was a detour (the teleport past the Arena). The real next event is scene 52 (A018,
  the Throne Room), found by trying 51-56 with `--chapter 7`: "Levant, I passed my BeastAmulet training!" "Good job.
  Now, as the final test, try an actual fight... escape from the Wormhole Forest... An instructor disguised as a
  Kalma is waiting in some nest-hole in the Forest. Battle that instructor and get the keyspore from that nest-hole.
  Get through the exit princessvine and you pass this test." (s275690_a018). Scenes 53, 55, 56 are the Training
  Forest's levels (area 9); 51 is the Arena with the hub menu.
- The left disc (object 3, script target 0x8E) stays tagged 0xFF34 (off) after A018; `--poke` of its tag to 0x1FFFF
  and Cross on it take Levant into "Training Forest 1" (scene 9, area 9), and the game sets the chapter to 6
  (s284690_wormhole).
- The nest-hole is stage 2's side room (the door at (6.2, 10.94); `--warp 6.2,10.94` enters it): object 7 (script
  target 0x6F) is the instructor. His scene ("How rude, Sonny! ... I'm your teacher.", a quiz "What is the object of
  the BeastHunters?" -> "To purify Kalma!", a BeastHunter Tips entry, the Kalma mimicking BeastHunters) ends with
  "Let's get on with the contest." In that battle Levant's beast fights (Medina summoned, Burn Hit) and the
  instructor gives up: "Ouch, ach, ach. You do pretty good, Sonny." The chapter goes to 8 (s306160_nest_done), then
  "Your Reputation as a BeastHunter went up 10. You can take advancement tests! Take them at the Arena."
- Leaving: `--warp -0.01,-10.5` to the room's way out, a step off the door (state 6 holds the warp), then the level
  loop; with the exits forced open the Training Forest's levels go on round (sub-areas 0, 1, 2). "Go Temple" is
  greyed there.
- `--scene 51` from the forest (close the field menu first: a teleport waits while it is open) reaches the Arena at
  chapter 8 (s321610_arena_ch8), but after its first frame the room is not drawn (black, the lady and Levant only),
  no text comes from Cross, and the hub menu's "Throne Room" does not leave.
- Fixed (runtime/jc2_debug.cpp, the teleport): the black room came from teleporting out of a forest into the town,
  which the game never does. Its own way back (0x230B70) also sets the halfword 0x89B08C to 0xC when the scene it
  returns to is in the town (2 for a forest); it is 0xFFFF otherwise and taken at the scene change. The teleport now
  sets it when it leaves a forest scene for a town one: the Arena draws (33 parts a frame, as before; the black one
  drew 7, the two characters) (s323610_arena_ch8_ok). From the Throne Room the same teleport drew fine all along.
- In that Arena (A016) the lady does not answer at chapter 8 (no "!" near her, Cross from four spots: nothing).
  Town scenes 57-77 at chapter 8: 57, 60, 62-66, 68, 70, 72, 75 the rooms with the hub menu; 58 "Let's settle
  this.... Collect the Orbs...", 59 "There's another Kahu inside of you, Kahu?", 67 "To be frank, I'm surprised
  you've conquered all of...", 74 "The enemy you fight from now on is yourself.", 76 "Huh...? Where am I?", 77
  "Levant... Why...?" (later chapters' events); 61, 69, 71, 73 are not field scenes (kind 5). Which Arena script
  holds the advancement tests is not found.
- **The hub menu's travel** (0x423220): the destination's index (s0) gives the next scene from a table at 0x5A90F0,
  six halfwords per chapter (0x8788DC): columns 0 Room of Life, 1 Throne Room, 2 Kikinak & Co., 3 Arena, 5 Lounge
  (4 unused); the same room as now (0x8788D6) does nothing. Chapter 5: 46 A011, 52 A018, 49 A014, 51 A016, 48 A013;
  6-7: 46, 54 A021, 63 A032, 51 A016, 48; chapters 8 and 9: all -1 (no travel: the Wormhole Forest's chapter, which
  is why Cross on a destination only closed the menu); 10: 37 6002, 59 A027, 63, 62 A031, 60 A029; 11-14 the Throne
  Room 64-66 A033x, 74 A044, the Lounge 68, 70, 72, 75; 15-16 76 A049, 77 A050; 17-23 the B scenes.
- A forest's next scene (0x1E5360): the exit's list (the exit handler's argument) indexed by the new stage, or the
  scene given (an exit with +0x54 = 100 gives scene 0xA2). On the Training Forest the list goes on through its levels
  (sub-areas 0, 1, 2, 0...), so the test's end (back to the Temple, chapter 10) comes from elsewhere: likely the
  princessvine used with the keyspore (state 1) or the main area's type 0x16 object, not tried at chapter 8 with the
  exits left to the game (the cheat's masks are saved in the states made with it).
- The field menu shows Lv., Wt. and Reputation with no numbers: not yet known whether the save has none or the port
  leaves a font slot undrawn ("text in font slot 3: not drawn yet" in the log). (Fixed since, 2026-12-03: the menu
  shows Lv., Wt., HP, MP, Reputation and the money; docs/screenshots/widescreen-menu.png.)
- **Chapter 10** (`--chapter 10` from s323610_arena_ch8_ok, the hub menu's Throne Room): scene 59's event plays to
  its end: Kalma inside Kahu, the four Forest Orbs (Fire, Wind, Water, Earth) that open the Door of Spacetime, the
  Dark Lute; the King gives a License and opens the Kumari Gate, and the fairy joins ("Call me Nico."). Levant walks
  in the Throne Room after it (s335610_ch10).
- The Arena at chapter 10 (`--scene 62`, s336610_arena10): Cross on the arrival disc (object 0, type 0x17) opens the
  hub menu, whose first entry leaves. The type 2 objects: the lady at (-1.47, 2.53) and (-0.99, 1.27) (Battle,
  Advancement Test, BeastHunter War, Save BeastAmulet), (1.30, 2.30) the Free Combat board (Levels 2-7: Garon,
  Figle, Riko, Eka, Kilkil, Nito; 50 to 1200). `--warp` a step below and Cross. The Level 1 test (Reputation 10,
  three instructors in a row) is won by Cross alone (Burn Hit, Burn Shot; the win cheat matched nothing in it):
  "You get a new BeastAmulet!" (s351610_test1). Level 2 needs Reputation 45 (Levant has 10).
- The Throne Room's gates at chapter 10 (objects 3 and 4, type 2, the discs left and right of the throne): the right
  one (3.69, 1.23) is the Kaya Gate, "sealed by the Nagi Way of Divine Beasts. No one may enter."; the left one
  (-3.69, 1.23; its tag reads 0xFF34 but it answers) is the Kumari Gate: "Select a Forest." Wind, Water, Earth, Fire;
  Wind leads to Wind Bound 1 (scene 736, s343610_gate).
- The Wind Forest at chapter 10 (the level loop from s343610_gate): stages 0-14 as before (scenes 736, 1130, 1112,
  28, 737, 1132, 744, 29, 0, 1075, 738, 30, 739, 1172, 1144), then stage 15 (sub-area 40) is Ronga-Ronga's rematch,
  scene 741 (K007). In these duels Cross alone picks Summon, which calls a beast not yet out: "No Divine Beasts."
  means none is left to call, not that Levant has none. Right opens Kahu's ring and Cross there brings Medina in
  (no cheat needed). The win cheat matches nothing in this duel; Medina loses ("That's all, folks."), giving up ends
  it too, and both give the same closing talk ("The Orb does not shine? Still insufficient?") and the Throne Room.
- `--forest-stage 16 --scene 0` (s345100_wind16) and the loop: stages 16-29 as at chapter 6, stage 29 "Wind Sport 7"
  (sub-area 40) with no active field object. Teleporting there to the unseen K scenes 742 (K009), 743 (K101), 745
  (K103) and 746 (K104) leaves Levant walking on the same empty cliff. Where the Wind Orb comes from is not found.
- The Water Forest at chapter 10 (Kumari Gate, Down, Cross, Cross: "Water Visit 1", area 0, scene 581;
  s339610_water): the loop takes stages 0-14 (scenes 581, 582, 583, 16, 592, 595, 589, 17, 584, 1074, 585, 18, 1141,
  1160, 598), then stage 15 (sub-area 40) is the Water Orb's event, scene 586: Kapu ("Kapu, do not... come near"),
  "... It broke.", the Kalma speaks through Kahu ("The Orb for banishing me actually summons me", "Only one deserves
  the Orb..."), turns on Kapu ("If you're a friend, DIE!"), then a boss fight: "Hehehe. Well, now. I'll put you out
  of your pain." Medina and Agnite come in (Burn Hit), the boss (1470 HP, 3658 MP; Ramakite, Defense up, Dark Crash) knocks
  them out, and Levant is left with "No Divine Beasts." (states: build/scratch/water10/l14exit.state before the
  event, s384460_water15 stuck in the fight).
- The boss's record is 0x1C716D0 (copy 0x1C8A810): 1470 HP at +0x354, 3658 MP at +0x3E4, side 3. Its HP set to 0
  deadlocks as in the duels (nobody acts); set to 1 at frame 372,050 the boss plays differently (Yagiluna) and wins.
  Set to 1 at 372,850 (`--poke 0x1c71a24,1,372850` from l14exit, after its first move is chosen), Medina's Burn Hit
  knocks it out: "Experience earned!!", level-ups, "Merging now possible.", then the Orb's scene (Kapu: "Bad
  dragon... dead...", "The Orb... granted... my wish...", Levant: "O Water Orb! Save Cure!"; s383960_wa22). Cross
  on: "She's gone...", Nico ("You think my voice reached the Orb?"), "Water Orb picked up.", the king ("It looks like
  you managed to get the first Orb. Only three Orbs left...") and the hub at **chapter 11** (scene 64, area 10;
  s398960_waterorb). Giving up instead (Triangle: "Items", "Escape": "You couldn't escape!!") ends with Levant
  fallen and Cure's "I'm sorry..." in the Throne Room, chapter still 10.
- Chapter 11: Throne Room from the hub menu, a step Down off the centre disc (a `--warp` waits for the walking
  state 0x19; Levant arrives on the disc in 0x17, where Cross opens the hub menu), the warp to the Kumari Gate, Cross,
  Down, Down, Cross: "Earth Erosion 1" (scene 793, area 3; s408960_earth). The loop takes stages 0-14 (scenes 793, 794, 795, 10, 796, 797, 799,
  11, 810, 1119, 1098, 12, 801, 803, 1138; build/scratch/earth11), stage 15 (sub-area 40) is scene 804: Cocona and the
  Sweet Knights ("You're not getting the Orb!", Vanilla, "We just can't let our dreams die like this!"), a duel with
  Cocona's four beasts (303, 364, 346, 259 HP; Vahludide, Total Loss). Without the beasts' protection Medina and
  Agnite fall before they act; with it four hits finish Cocona's beasts, then "I... lost...", "So we couldn't get the
  Earth Orb after all", the Sweet Knights disbanded, "Earth Orb picked up.", the king ("This is the second Orb... Only
  two Orbs left.") and the hub at **chapter 12** (scene 65; s476310_e16).
- Chapter 12: the same route with three Downs: "Fire Spy 1" (scene 668, area 1; s480310_fire). The loop takes stages
  0-14 (scenes 668, 654, 673, 22, 669, 666, 656, 23, 658, 660, 661, 24, 672, 1156, 1140; build/scratch/fire12);
  stage 15 is scene 662: Nam ("The Orb chooses people. It shines not on the unworthy.", the Orb shining for Kahu,
  "I'll never accept that!"), a duel with Nam's four beasts. A hit of 1 on Levant's own record ended it lost ("Oh
  well... That's all folks.", the chapter still 12 and the king's "find the last two"); with that record protected,
  four hits finish Nam's beasts (268, 229, 247, 5 HP), "We have a winner.", Nam asks the master to take him as a
  pupil, "Fire Orb picked up." and the hub at **chapter 13** (scene 66; s548660_f15).
- Chapter 13: the gate with no Down: "Wind Bound 1" (scene 736, area 2; s552660_wind13). The loop takes stages 0-14
  (scenes 736, 1130, 1112, 28, 737, 1132, 744, 29, 0, 1075, 738, 30, 739, 1172, 1144; build/scratch/wind13), stage
  15 is Ronga-Ronga's rematch (scene 741). Medina lands a hit on his side about every 10,000 frames (many of the
  "hits" there are group effects with no HP change); after about 44,000 frames his units are gone: "So all options...
  exhausted?", Gil and the legend ("When 4 Orbs come together, the hero bathes in white light and black shadow opens
  the gate."), "Wind Orb picked up.", the king ("the preparations for the Kalma summoning are complete"), talks with
  Nico, the fairy and the master ("The enemy you fight from now on is yourself."), and the Throne Room at **chapter
  14** (scene 74) beside the Kaya Gate ("sealed by the Nagi Way of Divine Beasts"; s661010_w15d).
- Chapter 14: Cross on the Kaya Gate's disc only repeats its lines (Levant stays on the disc in state 0x2 until Left
  and Down walk him off; s664010_k14b). The king: "How about it? Are you ready now?" ("Of course!" is the first
  answer: an Up there picks "Wait a sec"). "Let the Dark Summoning begin!": a battle with the Kalma (1544 HP, won by
  the cheat), Levant freed ("I trapped him..."), then gone "to end it... with Elrihm", and Mahbu, bringer of light:
  Levant waits in the Forest of Darkness for the Black Cocoon, Lilith, to hatch; go there through the Kaya Gate and
  release the 4 hearts closed in the Orbs. **Chapter 17** (scene 77).
- **Fixed: the run stopped after Mahbu's last line** (frame 677,792 from s664010_k14b: "no game frame ended for 600
  fields", the main thread at 0x492878). 0x492850 waits, without ending a frame, until both stream channels are quiet:
  `while (0x41D640(&0x89DD40, 0) || 0x41D640(&0x89DD40, 1))`, the word at 0x89DD40 + 0x2BC + 0x40 * channel. The EE
  sets it (0x2363C0 sends IOP command 0x308 and sets 1, or 2 when it starts at once) and the IOP's reports clear it,
  through the EE server handler 0x234A60 (0x400 playing, 0x401 stopped, 0x402 ended, 0x403 / 0x404 data wanted,
  0x405 error). M2SOUND's IOP side: one stream block per channel (0xB7BF8, 0xB7C9C, 0xA4 bytes; +0x14 wake reason,
  +0x18 mode, +0x44 its buffer record) and a thread (0xB610C) by mode: 1 preload, 2 start (IRQ address set, voice
  on, IRQ enabled, 0x400), 3 stop (0x401), 4 playing. In mode 4 it acts only when the SPU2 IRQ wakes it: the
  handler 0xB5D90 (registered with sceSdSetSpu2IntrHandler at the stream's creation, at boot) sets wake 3 for the
  core's block; the thread then asks for data (0x404 / 0x403), sets the next IRQ address (0xB5158: at the data's
  last 16 bytes once all is sent) or reports the end (0x402). **Cause:** our save states had lost that handler.
  They come from a chain started before BozoEngine had the SPU2 interrupt (3b79730): loading such a state leaves
  libsd's handler empty (engine: `withOlderLayout`), and every state saved since carries the empty handler. So each
  stream's first IRQ went nowhere and no stream ever ended by itself. The voice lines got through because the game
  stops them (0x30A → 0x401). The Water Forest boss level's stream on channel 1 (frame ~368,300, chapter 10) is one
  the game lets end: it stayed in mode 4 and the EE at 2 from then on, until the wait at chapter 17. A fresh boot
  registers the handler and is not affected. **Repair** (build/scratch): `fix_spu2.py` writes M2SOUND's handler
  {0xB5D90, 0, gp 0xBFA90} into the empty field (after the two transfer handlers {0xB5D04, 0, 0xBFA90}). That was
  495 states; the 15 oldest (chapters 3 to 5, s2000 to s26200) have the old layout, with no field to patch.
  `end_stream1.py` then ends the hung stream as the thread's end path would: IOP stream 1's wake reason and mode 0,
  its buffer record cleared (0xB39E0), EE channel 1 state 0 (42 states, from the Water Forest boss level on). With
  that, s664010_k14b plays past Mahbu into the anime cut. Save state layout: EE RAM at offset 0x34; IOP RAM found by
  M2SOUND's image (its bytes at 0xB6C80).
- **Fixed: the anime cut after Mahbu never closed** (black screen from ~682,000, saves waiting on "a movie is
  playing"). The movie itself ends (sceMpegIsEnd 1 at vblank 680,299, the player's flags 0x81F, its picture queue
  empty); the story's movie update 0x20E870 (current movie at gp - 0x7390, its state +0x1C) then waits in state 2
  (0x20EAB4) for `sceMpegIsRefBuffEmpty` (0x118118, libmpeg's own code: mp->sys(+0x40)->[+4] == 0) before state 3
  / 4 and the close (0x492A00 -> 0x20E470 -> sceMpegDelete). With BozoEngine's decoder nothing keeps that word of the
  work area, so the answer was whatever the memory held: 0x1349CA0 here (earlier movies found a 0). Now an override
  (runtime/jc2_draw.cpp) answers it with sceMpegIsEnd: the reference pictures are all out once the stream has ended
  and every picture was delivered. **Chapter 18** follows (scene 155, B002, the Throne Room): the King on Elrihm's
  test ("you guys are failures"), then his question menu (the menu's labels in slot 0).
- **The King's question menu (chapter 18) was not a bug: the pad script talked to him again.** Scene 155 (B002,
  "Kikinak & Co.") is a talk with the King (id 0x43). Each talk is a script phase: op 0x17 n sets it (the byte at
  0x87ADC0 + talk id), op 0xA5 n tests it, op 0x15 n ends the talk (talk id, scene + 0x8A6, to 0; n the phase of
  the next talk). Phase 4 is the speech, 0xA the menu (What's the God of the Forest? / Who is Lilith? / How does
  Levant feel? / Gotta get going; three Downs and Cross reach the last), 9 "I gotta get going... find the
  Lilith-nest", which ends the talk with phase 2 ("You must never waver against Darkness. Can I explain
  anything?", then the menu) for the next one. The talk came back 4 frames after it ended because the field step
  0x1E4220, in state 2 (at a talk spot: 0x1E44A0, range 0x1DC790, then 0x1E4B90), starts a kind 1 talk on Cross
  newly pressed (0x17B4E0(0x40): the pad record *0x6C4898, +0 held, +8 newly pressed) and the script's next Cross
  arrived then. Stopping the Crosses after the farewell (build/scratch/c19a.pad, s691510_c19a) leaves Kahu free.
  Leaving the room: the hub table (0x5A90F0, chapter 18) gives the Throne Room as scene 161 (B006); `--scene 161`
  plays Nico's "Well, we got the key... by pressing the button as usual?" and the hub menu (s697010_c19h). Then
  Down off the centre disc, `--warp 3.69,1.23` (the Kaya Gate) and Cross: **the Entrance of Darkness** (scene 162,
  area 8, sub-area 7; "Ewww. What's that smell?", "we gotta find that Lilith-nest thingy"; s699010_c19i).
  Note on frames: the pad script counts game frames, which trailed the vblank count by ~116 here (traces print
  vblanks). Tools: `JC2_TRACE_SCRIPT=1` logs each distinct event command (0x1EB5D0, 0x1F3390, 0x1F4B20, 0x1F2390),
  the phase, the talk-id changes across the field step and the pad record (the logged results of a command are not
  reliable: the jump table leaves the function early); `JC2_TRACE_TEXT` logs a line again each time it comes back.
  Field scenes (kind 1) run their script from 0x1E7D80, not 0x1E7B90. In Kikinak & Co. Cross on the centre disc
  after a `--warp` there opened no menu (the warp skips the disc's arrival state); `--scene` was the way out.
- **The Entrance of Darkness** (scene 162, area 8, sub-area 7): no exit portal (the level loop stops there). Type 2
  objects at the entry (-24.4, 0.1; +0x54 2), the centre (-3.45, -2.9; +0x54 1) and four doors, each one twice:
  (-6.6, 21.0), (7.5, 12.2), (14.3, -5.4), (2.6, -23.5). A door opens on Cross while facing it: `--warp -6.6,19.8`,
  Up, Cross ("It's shining... A princessvine of Darkness?... a Disciple of Darkness is inside") -> **chapter 20**,
  "Dry River Level 1" (scene 5 DAQUA, area 4; s702400_d3). The level loop (`--open-exits --warp-exit`) went stage
  0 -> 2 (scene 187) -> 6 "End of Stagnant Pond", whose exit (+0x54 100: back to scene 162) offers "Go ahead /
  Save" and returns to the Entrance. Per Almar's guide: each dark forest has branches, exits that send you back,
  and a locked gate (here on the 2nd level, the princessvine to the boss behind it) opened by a coloured crystal
  from a Kalma in an ogrevine on the "Terminus" level (here End of Stagnant Pond). Objects: type 3 (+0x54 666) the
  roaming Kalmas (Cross facing one: a battle; four in stage 6, nine in stage 1: all won with the cheat, no crystal
  given; 0x879390 1 -> 3 after the first), type 6 next to a type 18 closed portals (stage 1: (17.56, 6.49),
  (6.29, 20.55) a large blue cocoon in vines, (6.27, 51.93), (21.25, 57.8)), type 9 + 18 open exits (stage 1:
  (25.92, 10.24) +0x54 101 to stage 4 "Stagnant Pond Level 3", (9.22, 35.97) 100 to the Entrance), type 22 at
  (3.19, 5.82) off the floor. `--scene 5 --forest-stage N` reaches a stage directly (s714470_d10: Dry River Level 2).
  Open: which object is the ogrevine holding the crystal's Kalma, and what opens the cocoon gate.
- Dark Water, more (2026-12-02): the level names by stage (`--scene 5 --forest-stage N`): 0 Dry River Level 1,
  1 Level 2, 2 Stagnant Pond Level 2, 3 Dry Riverbed, 4 Stagnant Pond Level 3, 5 Abyss Level 3, 6 End of Stagnant
  Pond, 7-10 Stagnant Pond Terminus, 11 Stagnant Pond Bottom (8-11 load with an empty object table: no objects, no
  exits; maybe not reachable this way). **The type 6 "cocoons" are doors into side rooms** (field state 6,
  0x1E48F0: the object's room into the pending side room 0x8788DA; walk or warp onto one); the objects tagged
  0xFF00-0xFF03 (+0x50 the room) belong to rooms 0-3. Room contents: type 2 at (0, -0.47) a Kalma that talks and
  fights (stage 6 room 1 "KALMA-MAN, STRONG": a Sembone cocoon; stage 1 room 1 "FEEL MY RAGE!": a Magender cocoon,
  "Take it to the Room of Life!"), type 5 at (0.27, -0.16) a pickup (+0x54 not the item table's index: stage 7
  room 2's 7 is "Mel's Elixir 7"), type 1 at (0, 0) a use object. Beating stage 7's flagged Kalma (type 3,
  +0x14 0x3000101 -> 0x3000001; Cross with Up only, then Cross every 60: Left/Right/Down during a battle recall the
  beasts, "No Divine Beasts") turns room 2's pickup and the type 22 at (3.19, 5.82) to 0x...101. No crystal found
  yet: no "Crystal" text in any battle or pickup. The items' table is at 0x52C768 (0x4C bytes each; Green, Blue,
  Red, Yellow Crystal at 6-9); where the game keeps what you own is not found. Next: find the code that grants a
  crystal (or the gate's test) statically rather than by more trial.
- **Solved: the Dark Water dungeon, from the code** (2026-12-02). Items: record `0x5235F0 + id * 0x4C` (0x19C110;
  name at +0, flags at +0x18), Green/Blue/Red/Yellow Crystal ids 496-499 (0x1F0-0x1F3); 0x19E800(id, n) adds
  ("picked up": 0x204A4C), flag 4 puts it in the key items (0x19CAA0 case 2: index 0x19DA30(id), count at
  0x895DFC + 4 * index; the Blue Crystal is key item 7, 0x895E18). The overlay scripts that pass 0x1F1 to the
  executor: m2esB303 / B304, scenes 188 / 189 (op 0x98(0x1F1, 1) = give item, op 0xD9 its message). **Each dark
  level has event scenes besides the plain forest scene 5** (the level's scene comes from the exit taken):
  Water's are 187-194 (B302 stage 2, B303/B304 the Terminus, B305 level 2's gate, B306 Dry Riverbed, B306B, B308,
  B310 the end); Wind/Earth/Fire's likely 195-202 (B321-B331), 203-209 (B332-B341), 210- (B342-). `--scene 5
  --forest-stage N` skips them, which is why no crystal appeared. Their script is talk 0x8D (141). For these
  scenes 0x1E5DE0 does not set it at the scene's start (they are not in its lists; they fall through to
  0x1E616C): the talk is a type 2 trigger object in a side room (scene 188: tag 0x1FF00, room 0, at (-0.1, 0.1)),
  started by the field step 0x1E4220 when Kahu walks onto it. Checked: entering scene 188's room 0 by its cocoon
  and stepping onto the spot plays the crystal event by itself ("talk id 0 -> 141 across 0x1e4220"). As a shortcut
  past the walking, `--poke 0x1e2d654,0x8d0000,F` (talk id 0x8D into scene 0x1E2CDB0 + 0x8A6) starts it anywhere. Tool:
  build/scratch/scriptcalls.py DUMP START END lists a loaded script's command calls with their constant arguments
  (op 0x1C a battle: group, kind; op 0xA3 the battle's result; op 0x17/0xA5 phases; 0x98 give item).
  Route played: `--scene 188 --forest-stage 7` + the poke: battle with group 223 (1040 HP), Nico "What's this?
  Doesn't look like a keyspore", "Blue Crystal picked up." (s733870_r3); `--scene 190 --forest-stage 1` + the poke:
  "Hey, it opened! That was the key after all." (s744370_r10), a vine bridge beside it (Down and Right from
  (25.2, 50.6)) to stage 3 Dry Riverbed (s747370_r12); `--scene 191 --forest-stage 3` + the poke: Cure's soul
  ("Will... play... with... forever...?"), the boss battle (group 59, kind 24, 1695 HP), "We ARE friends!", ->
  **chapter 21**, scene 194 (B310): "The Orb has its light back... Cure's feelings", then the Jade Throne Room
  (scene 182, s763570_v194). Room Kalmas (type 2, talk id 0xA2) give cocoons for the Room of Life.
- **The other three dark dungeons** (2026-12-02), each the same way (build/scratch/event.sh NAME STATE FRAME SCENE
  STAGE LEN: `--scene SCENE --forest-stage STAGE`, then the talk poke and Cross every 60 frames). Teleports do not
  start from the hub disc: from the hub, Down off the disc, `--warp 3.69,1.23` and Cross reach the Entrance (scene
  162; or the Room of Life, then `--scene 162`), where they work. Event scenes by dungeon (found by loading
  195-214 and listing their scripts with scriptcalls.py: op 0x1C battles, op 0x98 the crystal):
  Fire ("Hellfire", "St. Elmo's Fire"): 196 B322 crystal (stage 7, "Hellfire End", group 222, 1178 HP: "Red
  Crystal picked up."), 198 B324 gate (stage 0: "Hey, it opened!"), 199 B325 boss (stage 3: Wu, "Just what IS
  strength?", 1600 HP), -> **chapter 22** "So the Fire Forest's unsealed." Wind ("Whirlwind"): 204 B333 crystal
  (stage 7, "End of Typhoon", 1178 HP: "Yellow Crystal picked up."), 205 B334 gate (stage 0: "Cool, it opened!"),
  206 B335 boss (stage 3: Dr. Gil, jealous of the Chosen One; the Mark of Wind) -> **chapter 23**. Earth
  ("Wilderness", "Desolate Field"): 210 B342 crystal (stage 7, 1317 HP: "Green Crystal picked up."), 212 B344 gate
  (stage 2), 213 B345 boss (stage 3: Cocona of the Sweet Knights, 1789 HP; the Mark of Earth): "All of the Orbs got
  their color back... you're gonna be the real Chosen One" -> **chapter 25** (scene 173, then the hub, scene 57;
  s880370_z1). Scenes 201 (B329) and 208 (B339) stalled ("no game frame ended", both at the same frame and clock)
  only when teleported into from a chapter 20 state, before their dungeons: an out-of-order teleport, not seen in
  the story's own order (Fire's and Wind's aftermaths played through).
- **Lilith's Lair and the ending** (2026-12-03). From the chapter 25 hub: Down off the disc, `--warp 3.69,1.23`,
  Cross: the Entrance of Darkness is now scene 176 (talk spots 0x8D at (-10.5, 1.3), the nest-hole 0x8E at
  (-10.5, 0.1), 0x8F-0x92 on the four doors). Its scene-start talk (poke 0x8D): "The nest-hole is calling... Let's
  go, bait", Levant: "Let us offer up our fight to Lilith", "Hey, the entrance is open." Talk 0x8E (poke
  `0x1e2d654,0x8e0000`; Cross there catches 0x8D, 1.2 away) runs op 0x9E(8), op 0x9F: **Lilith-Nest 1** (scene 8,
  area 8; s917970_l7). The level loop: stages 0 -> 1 -> 2 -> 6, scene 177, where the field talk starts the last
  battles at once: the possessed Levant (2006 HP), then the Kalma that held him (2765 HP: "I have taken the
  Darkness from the soul of this man... Now I... end... And... begin..."), Levant's farewell ("Please seal this
  Forest of Darkness... as my grave... And... live."), **the ending credits** (a movie), the end-of-story save,
  "Continue game?" and the post-game: **chapter 27**, scene 264, Kikinak ("So you defeated Levant... What are you
  going to do now?"; s943140_m1). The whole story has now been played on the port, intro to credits (with the
  battle cheat, teleports and the talk pokes for the dark levels' event scenes).
- A run with all the debug trace overrides registered (the scene-step, talk-id, turn and script watches) ended in
  "terminate called after throwing an instance of 'bozo::ee::StopGuest'" during a voice line (op 0xCB), with or
  without their trace variable: they call the game's code from C++. They are now installed only when
  JC2_TRACE_SCRIPT / JC2_TRACE_TURN is set; the same stretch then plays through.

## Widescreen and video settings (2026-12-03)

- **Video settings.** The window's build loads BozoEngine's video settings (`video.ini` in the user folder, F2 > Video):
  window size and mode, render scale (the 3D drawn at that multiple of the window's size), anti-aliasing, texture
  smoothing and upscaling, and widescreen (`offerWidescreen`). `--hidden` runs skip `video.ini` (a player's settings
  never change what a test sees) and read `PS2X_WIDESCREEN` only. Not yet tried in a shown window (the checks below
  are headless).
- **The camera** (dumped with `JC2_TRACE_CAMERA=1`: each camera's +0x130..+0x3B0 once). The update 0x13E920(camera)
  calls 0x13FFA0 with the screen distance and aspect (+0x68..+0x84), which writes P (+0x170: x 2710, y 1264.67 in the
  field's lines, centre 2048), the guard band (+0x1B0: x and y 1.34, the GS's +-2040 / +-952), the cull volume (+0x1F0:
  the screen plus 1 %, x 8.55, y 11.40) and the screen-to-guard (+0x2B0, inverse +0x2F0); then +0x230 = guard x V,
  +0x270 = cull x V, +0x330 = P x V (0x110B48). The game's culling tests +0x230 (0x140840) and +0x270 (0x140880),
  both by 0x1408C0; the shadows +0x270.
- **Widescreen (Hor+)**: the renderer's screen is 853.3 wide around 2048 (`setPictureAspect(16/9)`), P unchanged (the
  640 middle as on the console). After 0x13E920 the cull volume's x row (+0x1F0 and +0x270, column-major: the first
  float of each column) is scaled by 3/4, so the sides are not culled; the guard band (+-2040) already covers the 427
  a side needs. The screen fade (0x22CF10) spans the wider picture; the movies' backdrop stays 640 wide (bars).
- **2D**: untextured boxes across the whole 640 (dimming, bars) span the picture. Otherwise, when no full-width picture
  or box is drawn, the quads are grouped by touching (6 px) and a group no wider than 400 moves 106.7 px to its side
  (centre in the left or right third); groups in the middle stay. `JC2_WIDE_HUD=0` keeps all 2D centred.
  Since 2026-12-07 a group reaching one edge (within 48 px) and not the other goes to that edge whatever its width:
  the battle's party panel (Command, SHIELD, the gauges and the party's hexes) is one group 217..648, which the 400 px
  limit kept centred, 107 px short of the right edge while the enemy panel sat at the left one. The field menu's top
  panel (18..625, both edges) and the travel choice stay centred as before. `JC2_TRACE_WIDE_HUD=1` lists the groups.
  Then smooth (seen by the user in a window, 2026-12-07): a decision per frame made panels jump 107 px when they
  crossed a limit while sliding (the title's Load box, 136..616 sliding to 80..568, pushed right on some frames), and
  a fade (an untextured box over the whole screen, layer 27 or 5, alpha ramping) counted as a menu and kept the
  whole HUD centred until it ended: the area name and minimap jumped to the edge as the forest faded in. Now the full-
  width boxes are left out (stretched, not grouped, not a menu; only a textured full-width picture keeps the 2D
  centred), groups join within 16 px side by side, and each group's shift is continuous in its position and width:
  toward an edge as its side comes within 64..32 px of it (fully up to 440 wide, none from 470), else by its
  centre's third (ramps 234..194 and 406..446, fully up to 380 wide, none from 420). Checked: the Load box opens
  and closes centred (the 16:9 frames match the 4:3 ones), the area name is at its edge from its first frame, the
  battle panels at both edges, the Options page (0..560, now one group) and its Video page centred, the field menu
  and the travel choice as before. In a shown window: Widescreen from Options applies at once and is saved in
  video.ini; the game runs at 60 frames a second (median 59.99; 52 to 57 for a few seconds at a scene load and at
  a battle's start). `JC2_TRACE_WIDE_HUD=all` lists the groups every frame, `JC2_TRACE_WIDE_FULL=1` the full-width
  quads.
- Box fills that open and close (seen by the user from the title's Continue, 2026-12-07): the boxes' frames grow
  from their centre while the port drew the fill at its full size from the moving corner, out to the right and down
  (to the 4:3 edge on the Continue screens, at 4:3 and 16:9 alike). The fill routine 0x167270 scales it while the
  box's +0x30/+0x34 (its size this frame) are not -1: the inset and the far side times +0x30 / +0xC (+0x34 / +0x10
  down), each truncated (0x13D428). Done natively (ui::Box animW/animH): "Checking memory card", "Please Wait"
  and "Load Successful" open and close with their frames, the same at 4:3 and 16:9.
- Checked headless at 4:3 and 16:9 (`build/scratch/wide.sh`): the Wind and Fire Forests (the sides drawn, the area name
  at the left edge, no seam at the 4:3 edges from the depth of field or the heat haze), a battle (the arena's side
  rings drawn, "Command" at the right edge), the field menu (portrait and Reputation left, the yen right, the command
  list, description and partner panel centred together), the Room of Life's travel choice (centred). The Room of Life
  shows black past its walls at the far sides: the room's model ends there.
- **Text seams** (seen by the user at 4:3 and 16:9): faint 1-pixel lines at each glyph cell's edge, through the box
  behind (the travel menu's "Arena": one column 99,74,139 in a 107,84,147 fill). The glyph quads sampled their cell's
  full UV range with filtering, so the edge pixels took in the neighbouring glyph in the font picture. The quads now
  sample from the cell's first texel centre to its last (the GS sprite is cw - 1 pixels wide: one texel a pixel). A
  scan of the travel menu and the field menu at both aspects finds no line left (the picture tiles clamp to their own
  picture and had none).

## The port's options in the game's Options page (2026-12-03)

The owner asked for video, cheats and quit in the game itself, "drawn completely, not a fallback to F2".

- **The page**: 0x48B830(task, page) runs it each frame. page+0 is the sub-page (0 the list), +0x24 the cursor, +0x28
  the widget 0x2BAE50. 0x48D1D0 builds the list (4 entries, ids {2,3,4,5} from 0x662500, strings 65-68: Settings,
  Sound, Adjust TV, Initialize) and 0x48D2F0 the description. The port overrides 0x48B830: its own step and draw, then
  the game's.
- **The look, from the game's draws** (`JC2_TRACE_PICTURES=1`: `[jc2:picture]`, `[jc2:textobj]`, `[jc2:box]`): a
  button is a style 2 box fill at (48, y) 176 x 48 (42345b80 / 130e1a80; selected 47396080 / 18131f80) framed by
  picture 0x631's parts (corners 15-18, edges 11-14), its label in font slot 1 centred at (136, y + 14), white (colour
  3) or yellow (7). The cursor is picture 0x632 part 0 at (0, y + 8), its palette animated. The description panel is
  at (240, 16) 320 x 80, text slot 0 at (256, 32) and (256, 56).
- **runtime/jc2_ui.h**: the 2D drawers (runtime/jc2_2d.cpp) as an API: `ui::picture`, `ui::text`, `ui::box`,
  `ui::panel`, `ui::textWidth`, and a filter that sees each of the game's draws first (change or drop). The refactor
  draws pixel-identical to before.
- **runtime/jc2_menu.cpp**: Video, Cheats and Quit Game below Initialize, 48 apart, sliding in with the game's list.
  While one has the focus the filter turns Initialize white, un-highlights its box, hides the game's cursor (its
  palette is reused for ours) and replaces the description. A page opens to the right of the list (rows 28 high, the
  cursor on the panel's edge so the widescreen HUD anchoring keeps them together).
  - Video: the rows from the engine's video settings (widescreen, render scale, anti-aliasing, texture filtering,
    display mode, frame rate), applied and saved with `video::post`; `--hidden` runs have Widescreen only.
  - Cheats: Win battles, Forest exits, Warp to exit (the F2 cheats).
  - Quit Game: No / Yes, Yes stops the host.
- **Input**: the pad is wrapped (`installMenuPad`). With the game's cursor on Initialize, a newly pressed Down is kept
  from the game (else its list wraps to Settings) and moves the focus to Video; while the port has the focus the game
  sees an idle pad and its pad records (*0x6C4898, *0x6C489C) are cleared. Up from Video, Triangle, or leaving the
  list page gives the focus back.
- Checked headless (`build/scratch/wide/menu_port.pad` on `s26000_options.state`): Down to Video, Widescreen On (the
  picture goes 16:9 in the next frame), Cheats > Win battles On, Quit > Yes ends the run; Up from Video returns to
  Initialize and Up again to Adjust TV. Initialize's own dialog still opens and covers the port's buttons. The video
  rows other than Widescreen are not yet tried in a shown window.

## The Wind Forest's drifting dust, and effect textures' alpha (2026-12-03)

The "light spots" (program D mode 0x40 from 0x22E45C, record 0x89DBD0) were opt-in: drawn, they put a thick grainy
veil over the whole view. A console capture of Wind Bound 3 (Almar's Guides, "Kahu in Wind Bound") shows no grain and
no visible veil: its only see-through shapes are a foreground trunk's.

- **What the effect is**: a pool of about 750 flat squares (x, y, z, size 2; the pool fills at 5 a frame from 20 on
  arrival), 0 to 1.9 above the ground around the hero, vertex alpha 0x01..0x39. They sample page 0x3800 (CT32, 64 x 64,
  TEX1 0x60: bilinear). The dust "motes" (mode 0x400 from 0x22E1C8, about 150) draw into that page first. Each is the
  record 0x1960710's 64 x 64 4-bit grain cloud with a radial alpha fall-off, a quad growing to 44 pixels while it
  fades. So: drifting dust clouds. The GS state matches the port's:
  - The target (0x4326D0): FRAME FBP 0x1C0, FBW 1, CT32, FBMSK 0; a clear sprite of colour 0.
  - The puffs: TEST 0x3310D (alpha GREATER 0x10, AFAIL RGB_ONLY, Z ALWAYS), ALPHA 0x44.
  - The squares: TEST 0x31001 (alpha NEVER with AFAIL FB_ONLY, so blended into the frame with no depth), ALPHA 0x44.
- **The fault, all effect textures**: `bozo::render::Texture::rgba` keeps the GS's alpha (0x80 opaque) and the
  renderer scales it (the shader's 255/128). The port's own effect textures converted it to 0..255 first:
  - the IPU frames (the water);
  - the uploaded effect pictures (the forests' dust and sparkles);
  - the rendered pages.
  Every semi-transparent effect texel was drawn at double its alpha; opaque ones clamp, so the water looked right. All
  four now keep the GS value, and the target rasteriser reads it as is.
- **The puffs into the page** were sampled nearest. The record's TEX1 asks for bilinear both ways, and the target
  rasteriser now follows it: the GS's bilinear, texel centres at +0.5, weights in 1/16ths.
- **Result**: a faint, smooth dust veil that drifts. It lifts the frame's mean by about 4 levels, and the hero and the
  plants stay clear under it. Drawn by default now: `JC2_RENDERED_EFFECTS=0` leaves it out. The dust's spawning differs
  between runs, so two runs from one state are not pixel-identical in the Wind Forest.
- **Traces**:
  - `JC2_TRACE_TARGET=1` prints the target, its GS parameters and the puffs' sizes every 120 calls.
  - `JC2_DUMP_EFFECT_TEXTURES=dir` also writes a target draw's source picture (`src_<record>`).
  - `JC2_DUMP_EFFECT_LAST=1` rewrites each dump every frame.
- Checked headless: Wind Bound 1 at 4:3 and 16:9, D001's water (texture alpha 0x80, drawn as before), the Water Forest.
- **Against PCSX2 (2026-12-03, later): the veil was too grey and grainy.** In Wind Bound 1 (fo8 path, frame 4400 against
  `px/fo2/pcsx2_009850.png`), the console's dust is a light sand haze. The port's was a grey grain over everything.
  The GS dump (`snaps/..._20261203223237.gs`; `build/scratch/tools/gstarget.py DUMP 1c0 3800` lists the draws into
  and out of the page) agrees with the port on almost everything:
  - the puffs: 154 a frame against the port's 144..149, widths up to 43.6 px, vertex alpha 11..126, TEST 0x3310D,
    ALPHA 0x44, PSMT4 at 0x3920 with a sand palette at 0x3900 (the same colours as the port's picture of 0x1960710);
  - the squares: 750 (2 of each strip's 4 vertices carry ADC), alpha 0..0x7F, and the same total of area x alpha
    (54.5M against 53.9M);
  - the order: the squares come last, after the plants, on both.
  The difference was in the page. TEST 0x3310D's AFAIL is RGB_ONLY: a puff pixel at or under alpha 0x10 still writes
  its blended colour and keeps the page's alpha. The port's target rasteriser dropped those pixels, so the page stayed
  black around every puff, and the squares' bilinear sampling blended that black into the screen. The rasteriser now
  follows AFAIL (0 and 2 nothing, 1 colour and alpha, 3 colour only).
  - A page rebuilt offline from the dump's puffs (`fo9/simpage.py`, the port's puff picture, the GS's rules): mean
    59.8 55.3 31.8, alpha 11.5, 44% of texels above 0. The port's after the fix: 60.2 55.7 32.2, 12.1, 46%.
  - 16 x 16 block contrast / saturation: no dust 8.59 / 40.0, before 7.51 / 37.9, after 8.22 / 42.7, PCSX2 8.44 / 42.7.
  - The video memory in a hardware-renderer GS dump has no render targets (even the frame buffer is blank), so the
    console's page itself could not be read; its uploads can (VRAM about 380 bytes into the state blob, its 509 bytes past 4 MB being the registers; the exact byte is not pinned down).
  - Regressions: the throne, wa22 and water-orb states pixel-identical. s548660_f15 flips between two pictures from
    run to run (22,744 pixels around the flames), with or without either fix: not a change.
- **Against PCSX2 (2026-12-04): still a grey grain, not the console's sand streaks.** The squares were drawn onto the
  screen; on the console they never are. The dump's draw order (`build/scratch/tools/gsorder.py DUMP`, runs of
  vertices by FRAME, TEX0, PRIM, TEST, ALPHA) shows:
  1. a sprite clears FBP 0x129 (640 x 224, FBW 10: not a display buffer, those are FBP 0 and 0x46 by parity) to 0;
  2. the 747 squares blend into FBP 0x129 ((Cs - Cd) As + Cd), not into the frame;
  3. the routine's own packet (0x22E47C..0x22E68C, constants in the code) lays the image over the frame: a fan, PRIM
     0x15D, TEX0 0x22802A520 (the image, TCC 0), TEX1 0 (point), ALPHA 0x48 (Cs As + Cd), RGBA 0x80 with alpha 0 at
     the centre (2048, 2048) and 0x60 at the four corners;
  4. the screen fade (0x22CF10, already drawn) tints the edges sand (206, 193, 116, alpha 0 to 43).
  So the dust only lightens, and more toward the screen's edges. Drawn onto the frame, each square pulled the plants
  toward its dark page colour (about 60, 55, 32): a veil that hid them.
  - The port: program D's t0 with FBW 10 and an FBP other than 0 or 0x46 is that image. The squares go to an
    auxiliary target of the frame's size (3), after an opaque clear to the target's colour (+0x30), and the fan
    from it is drawn after them, all in `g_effects` order (before the haze and the fade). `JC2_DUST_IMAGE=0` draws
    the squares onto the screen as before.
  - Checked first, and the same on both: the puff picture (decoded from the dump's video memory, which starts 425
    bytes into the state blob: `build/scratch/tools/gsvram4.py`; 0 texels differ from the port's), the squares'
    shape (program D path 0x1630 at VU 0x2C6: p -/+ (s/2, 0, 0), p -/+ (0, 0, s/2); the camera turned 45 degrees
    shows it as a wide flat strip), their count, sizes and area x alpha (183M against 178M on screen).
  - PCSX2's software renderer (the dump replayed, `build/scratch/tools/gsplay.py DUMP OUT 13`) shows the same soft
    streaks as its hardware renderer: the console's look, not an emulator's.
  - Result (Wind Bound 1, frame 4400): soft sand streaks, plants clear. The dust adds 8.3 / 7.6 / 4.5 to the frame's
    mean; the dump's squares through the GS's integer maths offline (`fo9/simimage.py`) add 10.4 / 9.6 / 5.1 (float
    blending would give 7 % more). The port's frame without dust is about 5 levels brighter than the console's: a
    separate fault.
  - Regressions: throne, wa22, water-orb and f15 states pixel-identical (before the rigid-part models below).

## The hatching's bands, looked at again (2026-12-03)

- The three bands as the light burst fades (s16200_hatch, Cross every 80 frames, frame 17000) come from one part.
  It is resource 3889's chain 0xDC6850, and leaving it out (`JC2_SKIP_CHAIN=dc6850`) shows the burst's light rays clean
  under it.
- That part is a ring of vertical panels around the egg: 40 quads, each drawn twice. Every panel samples the middle of
  a 64 x 64 glow (UV 0.40..0.60). It is unlit, has no vertex colours (flags 0x4031) and uses additive ALPHA 0x48 with
  vertex alpha 27. `JC2_TRACE_TRIS=dc6850` with `JC2_TRACE_DRAWS=800` prints its triangles.
- The band edges are the panels' own edges (the left third ends at GS x 1936, a panel's column). The front and back
  panels overlap a different number of times across the screen.
- None of its triangles leaves the clip volume, so cutting versus dropping at the volume does not change it: tried,
  the same frame.
- The geometry, the colour and the blend all follow the game's data, so the console likely shows the same bands.
  Left as is until a console frame of the hatching says otherwise.
- Debug switches added: `JC2_SKIP_CHAIN=hex` leaves out a part by its chain address. `JC2_TRACE_TRIS=hex` prints that
  part's triangles in the frame `JC2_TRACE_DRAWS` traces.

## Linux build (2026-12-03, WSL Ubuntu 26.04, GCC 15)

- **The build**: `build/linux`, configured with `-DJC2_WINDOW=ON` and SDL3 / ImGui from the local source trees (no
  download). The engine needed no change: its Windows code is all behind `_WIN32`. JC2 needed three:
  - `runtime/jc2_2d.cpp`: the font reader's `_fseeki64` is now a small `seek64` (`fseeko` off Windows).
  - `tools/wrap_overlay.py`: VP2S_Recomp's `wrap_elf.py` was a fixed `D:/` path, so all 1,383 overlays failed in WSL
    and the build still linked (the first run then faulted at 0x940590). The default is now the VP2S_Recomp checkout
    next to this repository; `JC2_WRAP_ELF` still overrides it.
  - `tools/jc2_mesh_pack.py`: Python 3.14's default forkserver binds a Unix socket in `TMPDIR`. With the temporary
    files on a Windows drive (/mnt/d) that fails, so POSIX uses `fork`.
- **Checked against the Windows build**: with the same state and frames, the headless runs end with the whole 32 MB
  of RAM byte-identical. Three runs:
  - 600 frames in the Throne Room;
  - `--scene 0` into the Wind Forest, 1,550 frames;
  - `--battle 19 --win-battles`, 2,000 frames.

  The window build's `--hidden` captures match within rounding (WSL draws with llvmpipe): the Throne Room (mean
  difference 0.12, no pixel over 8), a battle in 16:9 (0.15 % of pixels over 8, at edges) and Options > Cheats (none
  over 8). The mesh pack is byte-identical.
- **A shown window and its sound**: WSLg's X server has no DRI3, so Mesa drew on the CPU (llvmpipe). The game then ran
  at 52-54 frames a second, made its sound slower than real time, and the sound crackled. Mesa's Direct3D 12 driver
  (`GALLIUM_DRIVER=d3d12`, through `/dev/dxg`) draws on the GPU: 60 frames a second and, with `JC2_AUDIO_STATS=1`,
  no underruns or drops over the loading screen and the Wind Forest. The Linux window build sets that driver itself
  when `/dev/dxg` exists and `GALLIUM_DRIVER` is unset (that is, only in WSL). The "RDP Sink" device is WSLg's own,
  with an 8 ms buffer.
- Script: `build/scratch/lbuild.sh [ON] [reconfigure]` (cmake at `-j 4`, `nice`, `TMPDIR` on D:). Packages: the
  README's Linux section; in this WSL they were installed as root (`wsl -u root`).

## Transparency: box fills, 5-bit colours, and the effects' 4-bit pictures (2026-12-03)

The owner saw squares that should be transparent on the loading screen and in an effect (the teleport flash on the
ground when Kahu arrives in the Wind Forest).

- **Box fills** (`jc2_2d.cpp` boxQuads): an untextured GS draw outputs its vertex colour as is. The engine's overlay
  reads every vertex colour as modulation (0x80 = 1.0), so the loading screen's grey fill (box style 4, 0xC0C0C0)
  came out white and the logo's grey background (CLUT entry 0xE318) showed as a square. The fill's colour now goes
  to that scale (`c * 128 / 255`, within 1 of the GS). Every box fill is darker than before by the same token: the
  menus' purple is now the game's (0x42345B), not twice it.
- **5-bit colours**: the GS widens a 16-bit colour's channels by `<< 3` (24 -> 192), not `* 255 / 31` (197). The 2D
  pictures (16-bit direct and CT16 CLUTs) now do the same, as the effect textures already did. With both fixes the
  logo's background is 192 on a 191 fill.
- **2D picture alpha** follows the GS: 16-bit and CT16 entries take 0x80 when bit 15 is set, else 0; 24-bit, 0x80;
  32-bit, their own alpha. On this disc every CT16 entry has bit 15 set, so TEXA plays no part.
- **4-bit pictures with format byte 0x10** (+0x10 of the TIM2 picture header): the bytes are a PSMCT16 upload at half
  the width and half the height, read by the GS as PSMT4. They were decoded as linear 4-bit, so they came out as
  scrambled stripes: the teleport's flash (resource 3322, chain 0x19902C0, a 64 x 64 star sparkle drawn Cs*As + Cd)
  showed as a square of streaks. `decodePicture` now writes them to a scratch GS memory in PSMCT16 order and reads
  them back in PSMT4 order (the PSMT4 column table as a formula, checked against the whole 16 x 32 table).
- **The survey** (`build/scratch/tim2scan.py`, `tim2sheet.py`): every TIM2 in the ISO (1,963 files, 11,882 pictures),
  counted by image type, format byte and CLUT type, then decoded as the port does and drawn over a checkerboard:

  | Pixels | Format | CLUT | Pictures | |
  |---|---|---|---|---|
  | 4-bit | 0x10 | CT16 / CT24 / CT32 | 29 / 12 / 266 | the broken class, now right: glows, sparkles, rings, light streaks, the dungeon map's room pieces |
  | 4-bit | 0 | CT16 / CT24 / CT32 | 977 / 2 / 182 | right (menus, items, effect sprites) |
  | 8-bit | 0x30 | CT16 / CT24 / CT32 | 144 / 4,022 / 2,676 | right (rooms, unswizzled since 2026-11-16) |
  | 8-bit | 0 | CT16 / CT24 / CT32 | 374 / 1,373 / 1,450 | right (characters, monsters, UI) |
  | 24-bit / 32-bit direct | 0 | - | 5 / 246 | right |

  The plain white squares in the 4-bit 0x10 CT16 class are real: every pixel is colour 0, opaque white, a flat
  texture the game tints with vertex colour.
- Debug switches: `JC2_TRACE_TIM2` (each picture decoded once: size, types, format byte, TEX0); `JC2_TRACE_TRIS=chain`
  with `JC2_TRACE_DRAWS=n` also writes that chain's texture as `jc2_tris_WxH.rgba` (raw RGBA, GS alpha) in the
  working directory; `JC2_SKIP_CHAIN=chain` leaves a part out.

## Effect coverage survey (2026-12-03, after df15276)

Looking for effects still not drawn, by every signal the port has:

- **Program D**: no mode is left untranslated. Fresh headless runs (1,800 frames each) of 12 states (both battle
  states, the Earth, Fire and Water forests, a dark dungeon, the Nest, the Wind boss, the king, the lounge, the Water
  Orb) log no "not drawn" besides the Wind Forest's two "no texture" lines of its first frames (its rendered page is
  made the next frame).
- **VU1 programs**: a RAM dump's DMA tags pointing into the microcode span (0x4D8800-0x4E3768) list which programs a
  frame loads (`build/scratch/survey/mpgscan.py`). Battle frames with effects (Power Snatch, Burn Hit) load only A
  (0x4DC6E0), B (0x4D8810) and C (0x4DD9B0); the forests add D (0x4DFF50) and E (0x4DFBE0). All five are redone.
- **Program C** (0x146990): `JC2_TRACE_FX=1` over the same states and a battle sweep logs flags 4, 0x10 and 8 only (all
  drawn natively; 0x400 is the depth of field), from callers 0x4136F0, 0x2C4234, 0x23DBC8 and 0x177EF8 (shadows).
- **Battle sweep** (`build/scratch/bsweep`: every fourth of the 2,000 battle groups with `--battle-group` from
  s25000_wind_forest_tamatoch, Cross every 90 frames, 2,400 frames, 4 at a time, 25 minutes): 177 battles ran (Arena
  "MAG" battles, the EGG_* hatchings, the Black Arena, the story's sAsg_Battle_* and M2STALLION_* groups). No effect
  without a texture, no untranslated mode or flag. The 329 others stopped at frame 25007: groups with no name (empty
  slots of the table), not battles.
- **"skinned mesh ... not in the pack"** (93 of the battles; resources 1786, 1869, 2456): not missing models. The
  pointers are not chains: 0x20370 in resource 2305/2456's model (the same model, 0x20FD0 bytes) is inside the 63
  node records of 0x90 bytes that follow the two submeshes (the header's sixth count), and 0x20B0 in 1869's is in a
  batch's vertex data. The hook reads the object's +0x30 before the game's own code decides it is not a mesh. The
  monsters of those battles draw whole.

So nothing in these paths is left undrawn; what remains of the effects is how close each one looks to the console,
which needs reference footage side by side.


## Against PS2 footage: the battle HUD (2026-12-03)

Compared with a PS2 longplay on YouTube (frames grabbed from the page into a canvas, Wind Bound 1 at 57:47 and its first
battle at 58:22).

- **The battle HUD was missing**: the hexagon formation panels, the SHIELD gauges with the portraits, the monsters'
  HP / MP bars. The game draws them every frame through 0x161D50 (resources 0x6DE and 0x6ED, layers 18-23, from
  0x161C90), and every draw found an empty picture. Those TIM2 files have format id 1 (header byte 5): their pictures
  start at +0x80 (128-byte alignment), not +0x10. The 2D drawer walked from +0x10 (the 3D side's `tim2Pictures`
  already read the flag). Fixed in `pictureQuads`. 50 of the disc's 341 TIM2 resources use the aligned form: the HUD
  set 0x6DE-0x6F8 and 0x69A, 0xB68-0xB75, 0xCF5-0xCF9, 0xD05, 0xD0B, 0x1480, none drawn by the 2D drawer before this.
- **The forest map was missing** (the PS2 shows it in the lower left once the area title fades). It is the Options'
  "Auto-map" (on; the word at 0x879FA8, 0 skips it), built every frame by 0x2461F0 through 0x248728 and 0x249A40.
  They write plain GS packets into packet buffer 1, committed from 0x248E20 and 0x249B64 and linked from buffer 5.
  The packets are DMA tags with VIF DIRECT, then GIF PACKED A+D writes. FRAME is the 640 x 224 field, then XYOFFSET,
  SCISSOR (the map's box: 18-141 x 153-214 in the field), ALPHA (Cs - Cd) As + Cd and TEXA. The draws are: a dark
  sprite (alpha 0x40), the visited rooms' pieces (strips with UV), the frame (two untextured strips) and Nico's arrow
  (a strip with ST). Nothing in the port read them: no picture or box draw, and the census showed only known
  builders. Now `gifPacket2D` (jc2_2d.cpp) interprets the two commits' packets into the overlay. It handles sprites,
  triangles, strips and fans, clips them to the scissor and doubles y for the field. It draws them at layer 31,
  behind the game's own 2D.
  - **Textures**: the pages as the game uploaded them (`gsPage`, jc2_meshes.cpp: the upload map's `gsDecode`, now
    shared with the effects' records). The pieces are PSMT4 at TBP 0x38A0, 32 x 32 tiles uploaded at load. Their CLUT
    page 0x3840 stacks eight 8 x 2 CT16 CLUTs (y 0, 2, ... 14), loaded once as an 8-bit CLUT (CLD 1) and picked per
    piece with CSA (0, 14, ...). The decoder read block 0 for any CSA when the CLUT upload was 8 wide; it now takes
    CSA's block where the page has it, and falls back to an 8 x 2 CLUT of its own. Byte-identical battle frames
    before and after. The arrow is PSMT4 64 x 64 at TBP 0x38C0, uploaded as PSMCT16 32 x 32, the same trick as the
    TIM2 format 0x10 pictures: `ct16AsT4` (the GS write and read, moved out of the TIM2 decoder) now serves both.
  - The textures need the forest's load in the run (or a state saved since 2026-11-24, which keeps the upload map).
    From s25000_wind_forest_tamatoch the box and frame draw, but not the pieces or the arrow.
  - `JC2_TRACE_PACKETS=lo-hi` lists what a commit from a caller in [lo, hi) adds to its buffer.
    `JC2_TRACE_GS_PACKETS=1` lists the packet textures (with `JC2_DUMP_GS_PAGES=dir`, each page decoded once as
    `<tex0>_WxH.rgba`). `JC2_TRACE_UPLOADS_PAGE=tbp` lists every transfer into a page.
- **A state artifact, not a bug**: walking from s25000_wind_forest_tamatoch logs program D mode 0x20 from 0x4BCBB8
  (10 world-space particles, a 32 x 32 4-bit texture at TBP 0x39E0) as "no texture". That texture was uploaded when
  the forest loaded, before the state was saved and before the port recorded uploads.
- **The map's key icon** (in the port's map box, not in the footage at Water Visit 1 or Earth Erosion 1): drawn only
  once the area's exit is open (0x1E5640: the exit mask word 0x89AF18 + 4 x area, bit = stage). The states have that
  exit open; the PS2 player had not opened it yet. Faithful.

## Against PS2 footage: the arrival's light pillar (2026-12-03)

The arrival in a forest (resource 3322: a falling star, a ring, a glow on the ground, five light cylinders and a
spark) was compared at Water Visit 1 (footage 6248 s) and Earth Erosion 1 (9067 s).

- **The pillar was too dim, and foliage cut into it**: all its parts have TEST 0x51001, an alpha test that always
  fails (ATST NEVER) with AFAIL FB_ONLY. On the GS each pixel writes the colour and never the depth. The port drew
  them as depth-writing, so the first layer hid the later ones behind it, and leaves inside the cylinder covered its
  back half. `buildDraw` now masks the depth for ATST NEVER with AFAIL FB_ONLY or RGB_ONLY. The pillar now turns
  white as in the footage, the leaves inside it show as specks, and the ring has its bright centre. Frames of a
  water battle and the Water, Earth and Fire fields are byte-identical before and after (one battle part uses the
  same TEST).
- **The Wind Forest's arrival is dimmer, and that is right**: flat rocks (chain 0x13E4050, 0.3 to 0.5 above the
  ground) lie over the arrival point and cover the ground glow (0.05 above the ground). In the Water and Earth
  Forests the glow lies on bare ground or the stone disc and shows as on the PS2.
- The engine's mesh submitter reads only the alpha test from TEST, not ZTE / ZTST; depth is always GEQUAL there.
- The `[jc2:draw]` trace (JC2_TRACE_DRAWS) also prints TEST and the material colour; `[jc2:tri]` (JC2_TRACE_TRIS)
  prints each vertex's GS Z and its full colour.

## Against PS2 footage: the battle results' backdrop (2026-12-03)

The results screen ("Experience earned!!", footage 9113 s) has a dark blue backdrop on the PS2, lighter across the
middle; the port showed black.

- 0x2C460C and 0x2C48A4 (the results' drawer) write plain GS packets straight into packet buffer 0, closed by
  0x13DCA0(end) (the END tag) from 0x2C48A0 and 0x2C4B34, the start kept at sp+0x22C / sp+0x234. Each is a DMA tag,
  FLUSHA, DIRECT 12, then A+D: FRAME (640 wide), XYOFFSET (1728, 1936), SCISSOR (the field), TEST 0x51001, PRIM 0xC
  (Gouraud strip), and a strip across the whole field: (9, 14, 28) at the top to (55, 61, 75) in the middle, then back
  to (9, 14, 28) at the bottom.
- Native: `bufferEnd0` (jc2_draw.cpp) reads the two packets with `gifPacket2D`, which now can hand untextured triangles
  back in the GS's colours instead of the overlay's; `meshesFrameEnd` draws them first, under the 3D, without depth,
  stretched to the wider picture's edges in widescreen. Battle and field frames are byte-identical.
- `JC2_TRACE_GS_PACKETS=1` also lists these two packets.

## Against PS2 footage: Burn Hit (2026-12-03)

Burn Hit in the Wind Forest battle (state s45900, `--win-battles`, frames 46590-46622) against footage 1399.5-1400.3 s
(critical) and the fire hit at 9106.8-9107.4 s.

- Same sequence as the PS2: the target flashes (its model drawn again additively by 0x14B230 with sp+0x120 set: a
  161-qword program A context packet from 0x14B914 and a CALL from 0x14B958), then a yellow dome at its feet, then an
  orange column that turns red as it rises. Zoomed side by side, the column's colours and shape match.
- The dome and the column are program C camera-facing sprites (0x146990, object submitter 0x413250): 30 sprites on
  one axis with record 0xDD7110's 64x64 soft puff (the forest dust's picture), colours from the game's particles
  (0x67 0x48 0x0E fading to 0x5B 0x15 0x13), plus 5 small sprites with 0xDD6FF0's 32x32 dot. The drawer's own packet
  (0x146B70, through 0x14DC80) sets TEX0 with TFX MODULATE (the record's TEX0 says DECAL), TCC 1, PSMT8 with a CT32
  palette whose alpha is 0x40, and TEST 0x51001: as the port draws them.
- The grey streaks radiating at ground level at 9106.9-9107.05 s belong to Burn Shot (the skill shown in that clip), not
  Burn Hit: the critical Burn Hit at 1399.7 s has none, and the port's Burn Hit makes no other draw at the hit (draw
  census per 4 frames: only program C's object count, 1 then 3 a frame; nothing new in buffer 0).
- Tools: `JC2_DRAW_CENSUS=n`; `JC2_TRACE_FX=1` with `JC2_TRACE_DRAWS=n` lists every program C call and sprite of frame
  n (with the clipped ones, the camera and the record's TEX0), and the draw trace prints each part's light set;
  `JC2_DUMP_EFFECT_TEXTURES=dir` also writes program C's textures (c_record_n_wxh.rgba).

## Against PS2 footage: the speakers' portraits (2026-12-03)

In the arena lesson (footage 1210-1320 s; state s26200_arena_lesson) the PS2 shows the speaker's portrait left of the
dialogue box: a framed picture with the head above the frame. The port drew the box and its text only.

- The portrait is a picture like the others (0x161D50, resource 0xC6C part 0 at (0, 128), layer 7, from 0x161C90),
  but its node never gets the uploaded bit (+0x20 bit 0): the game's drawer uploads it and packs it again every
  frame. The port ran the game's drawer for nodes not yet uploaded and expected the bit afterwards; here its packet
  (buffer 1, committed from 0x161F54: a DMA tag then PATH3 GIF strips, sprites at (0..224, 128..416) from GS pages
  0x2120, 0x2140, 0x21C0) was the only draw, and the port does not draw that packet.
- Native: when the game's drawer returns and the bit is still clear, `drawPicture` (jc2_2d.cpp) draws the picture
  from its records, which that call filled. The frame is part of the picture. Battle and forest reference frames are
  byte-identical.
- `JC2_TRACE_PICTURES=1` also lists the pictures not uploaded and the bit after the game's drawer.

## Against PS2 footage: the tutorial, the hatching and the naming screen (2026-12-03)

- Training Forests 1 and 2 (footage 643-958 s; states s284690_wormhole, s291580_wormhole_s1) and the first hatching
  in the Room of Life (1062-1083 s; s16200_hatch: the glowing pod, the pod opening in rays, the white-out, the mist
  round the newborn) match the PS2.
- The naming screen after the hatch (1090-1102 s; s19200_after_hatch) sits on a navy sky fading to blue behind the
  stars on the PS2; the port's was black. 0x2C2FA0 writes a plain GS packet into buffer 0, as the results screen
  does: a DMA tag, DIRECT 12, A+D FRAME, XYOFFSET, SCISSOR, TEST 0x51001, then a Gouraud strip over the field from
  (0, 11, 28) at the top to (49, 60, 84) at the bottom. Its start stays in s5; 0x13DCA0 closes it from 0x2C359C.
  `bufferEnd0` (jc2_draw.cpp) draws it under the frame's 3D like the results' backdrop.
- The footage in this part fills the whole video frame: the 4:3 crop (x 0.125-0.875) cuts its sides.


## Against PS2 footage: the Room of Life's floating orbs (2026-12-03, solved: see the end)

Footage 1118-1124 s (state s22600_rol_after_hatch): each orb is a white disc the size of the port's inner sphere in a
green glow, with no shell around it. The port draws a black ball (the outer sphere) in a teal glow.

- Each orb is two parts of res 2857 under the room's material (flags 0x28, PRIM 0x3C, ALPHA 0xA = Cs, TEST 0x50000,
  bank 0 slot 0 picture 0: a 128x128 PSMT8 dark stone, TBP 0x2E90, CBP 0x2DE0). Inner chains 0x17b4610, 0x17b5c00...
  (23-27 triangles); outer 0x17b4e80, 0x17b6470... (39-40). The halos are separate additive parts (0x17c4d50..., flags
  0x4030, ALPHA 0x48).
- The orbs' batches carry neither texture coordinates nor (inner) normals: strip words 0x1 (inner) and 0x4/0x5 (outer),
  where the rest of the room has 0x6/0x7. Their own GIF tags have PRIM 0x2C (inner) and 0x6C (outer: TME off, ABE on).
- Program B does not send the batch's PRIM: its tag's y/z words come from VU[56], unpacked by the material packet
  (0x149CE0: UNPACK V4-32 x9 to 51), so the GS gets the material's 0x3C. ST (vertex qword +1) and the inner sphere's
  normal (+2) are whatever an earlier batch left in VU memory. The packet always writes ALPHA_1 from material +0x38.
- Drawing the PRIM 0x2C/0x6C strips untextured, and leaving the 0x6C ones out, looks like the footage (white cores in
  green glows), but the code above says the console draws them textured and opaque. With a dark stone picture no texel
  gives white, so something else differs: picture 0's contents or palette in GS memory when the orbs draw, or a mip
  level (0x149350 sets TEX1 from record +0x28 with K from the camera distance). The per-frame uploads (0x2400 CLUT,
  0x2420 256x256) do not touch 0x2E90 or 0x2DE0. Not changed; the draw trace now prints each object's sections and
  its strips' words and PRIMs.
- **Solved** (the hub's candle flames, checked in a PCSX2 GS dump): the orbs' parts are untextured materials, which
  the builder sends through 0x14A440, not 0x149CE0. The port only hooked 0x149CE0, so these parts kept the previous
  part's material (here the room's). With 0x14A440 hooked, the flames' white cores (res 2860: an opaque white ball,
  flags 0x4009, PRIM 0x2C, ALPHA 0xA, TEST 0x50000, in an additive orange one, 0x4018, PRIM 0x6C, ALPHA 0x48) and the
  orbs' white cores in green glows draw as in PCSX2 (both checked side by side). The draw trace prints each part's material and its ALPHA.


## Against PCSX2: the hub's rooms (2026-12-03)

The Room of Life, the Arena, Kikinak & Co. and the Lounge, port frame 3300 of the cold-boot load (hub menu, DOWN x n,
CROSS) beside PCSX2 loading the same save (`build/scratch/px/hr2.pad`...; in PCSX2 the hub menu only opens on a CROSS
once Levant stands on the platform). Same models, textures, lights and effects in all four. The port's picture is
3-5% brighter everywhere (mean RGB and the 5/50/95% brightness levels over the 4:3 picture), with the same contrast;
explained below ("The port's picture a level or two brighter"): the GS's modulate and fog roundings.

- The Arena lesson from the same save (hub menu Arena; Left 20 + Up 40 to the lady, Cross every 70 frames;
  `build/scratch/px/ar1.pad` for PCSX2): its dialogue, the battle stage, monsters, the sleep and HUD match PCSX2 frame
  for frame where the two line up. The forest is not reachable from this save: the king and the Kumari Gate's guard
  send Levant back to the Arena training first ("You're not finished with your battle training").

## Against PCSX2: the Wind Forest from a fresh boot (2026-12-03)

A chapter-11 save for both: s398960_waterorb, hub menu Save (Down x5, Cross, Yes, Overwrite Yes), card made with
`build/scratch/tools/ps2card.py` (`build/scratch/pxsave2/jc2_ch11.ps2`, PCSX2 slot 1). Cold boot, load, Throne Room,
Left 40 + Up 15 to the Kumari Gate, Cross: "Select a Forest", Wind, "Yup!", Wind Bound 1 (`build/scratch/px/fo1.pad`).

- **Levant drawn as another model** (fixed): from a fresh boot his parts at 0xe7cab0... were drawn as resource 2394
  (the Throne Room's, 821 KB read to 0xe7a9c0) with his bones: a heap of wrong triangles lying on the ground, and his
  three other parts "not in the pack". The game copies his model (2284) over 2394's memory without a disc read, and
  the lookup only checked the model header ("0IVX00.1"), which both have at +0x40. `archiveMatches` now also checks
  the archive table at the resource's base: a model sub-file listed there must have the pack's size (2394's +0x40 is
  0x31CB0 long, the copy's entry runs to 0x33D40). Nested archives (3309: its model at 0x50 inside the entry at 0x20)
  are not listed at the top and pass. A state loaded after a forest visit hid it (the copy was noted there). Seven
  earlier captures (four states, three hub rooms) are pixel-identical after the change; the Arena lesson's battle
  frames differ only in the monsters' idle animation phase.
- **Fixed (runtime/jc2_meshes.cpp, the static path's W): Levant's legs hidden by the ground cover.** Part 0x13E4050
  (resource 2776, flags 0x40AA, TEST 0x5040D, texture index 4, 128x128) is drawn 43 times, one grass clump each. Not
  a depth fight: one clump stood in front of his legs, 10k-30k z units in front, where the console draws none.
  Pairing the port's triangles (`JC2_TRACE_TRIS=13e4050`) with the GS dump's (`snaps/..._20261203223237.gs`, TEX0
  0x2005C485DD30AFC0) clump by clump: only clumps 1, 3, 5 and 14 sat in the same place. The clumps come from 0x1961C0
  (the call at 0x196654, context 0x70000000). Each copies its record's matrix as it is (record +0x20, records of
  0x60 bytes at 0x14CF7F0 inside 2776, the same in RAM as on the disc; animated records, bit 0x20, go through the
  clock at 0x2B71C0 instead). Those matrices keep a scale in their w (m[15] = 1.364, 1.667...); the four that matched
  have 1.0. The game multiplies W in with that w forced to 1 (0x1408C0: `vmove.w vf11, vf0`). The port used W as
  read, so every point was divided by the w, and the clumps shrank toward the world's origin. Forcing m[15] = 1 puts
  all 43 clumps on the console's triangles exactly. The 2460 cover triangles first counted in the dump were
  several frames' worth: split at each vsync, every frame of the dump holds 685 vertex kicks with the cover's TEX0
  (0x2005C485DD30AFC0), which make 615 triangles. The port draws 615 too, in three parts (515, 22 and 78) of
  texture index 4 at frame 4400, and each of the console's 615 has a port twin within 2 pixels: no clump is missing.
  Throne Room states: three parts have a w a hair off 1.0 (13 pixels change); the other captures are unchanged.

## Nico and the other models of rigid parts (2026-12-04)

- Nico, the fairy at Levant's side (resource 2641), showed only her glow. Her model is NORM 00.1 (the static format:
  17 nodes, 14 parts, no batch headers, bones or bone uploads), drawn through the skinned builder 0x14B230. Each part
  follows one node (part i: node i + 3); the builder leaves that node's world matrix in the context (+0x10, scale 0.5
  in its rows) before the part's call, as the static builder does. Her actor has no palette sets (+0x1E0 / +0x1E4
  zero).
- The port read her strips as skinned ones, with three faults:
  - the actor's missing palette ended the draw;
  - the strips' bone slots are 0xFF (no bone), read through the palette: every vertex on one point;
  - the strips are not flagged rigid (word 0xE / 0xF), so their RGBA bytes (colours, 127) were read as a weight of
    127 / 255: the whole part, translation included, at half, pulled toward the world's origin (drawn half size,
    below Levant's feet).
- Now a skinned strip with no bone takes the context's matrix at full weight (its normals renormalised by the first
  row's length), and needs no palette. Its winding is turned: her wings (material 0x4039, bit 3: culled) lost all 10
  triangles the GS dump of Wind Bound 1 shows drawn (TEX0 0x200C80019930A420, ALPHA 0x48, TEST 0x51001), and keep
  the 10 turned. (The static format's sign, read the other way by program A: inferred from this count, not from the
  microcode.)
- Checked against PCSX2 (Wind Bound 1, frame 4400 against the dump replayed in the software renderer): yellow body and
  pale blue wings beside the glow at head height, 22 GS pixels wide (the dump's first frame: 18; she flutters).
- The same fix draws the element crystals over the hub room's seals (resources 2679..2681: untextured, additive, cyan,
  orange, green): the water-orb state shows the cyan one, the later f15 state three. The early hub dump
  (`_20261203183319.gs`) has none, as the story there has none yet. Not seen on the console in those rooms yet.
- Regressions: throne and wa22 pixel-identical; water-orb (729 pixels) and f15 (3,319) only the crystals.

## The port's picture a level or two brighter than PCSX2's (2026-12-04)

The hub's rooms and the Wind Forest were 3-5% brighter than PCSX2. In the Arena (port `build/scratch/hr/p2`, frame
3300, beside PCSX2's `px/hr2/pcsx2_008150.png`) the gap is an offset, not a gain: +1.7 levels on average over an
8 x 8 grid, the same in dark cells (5.0 against 3.5) and bright ones (78.1 against 75.6). Not lighting: the ground
cover's 765 vertex colours in the forest dump equal the port's, and its CLUT (CT32, CBP 0x2E24) holds exactly the
port texture's 250 colours. Not a pass the port lacks: the dump's frame 0 has no other full-screen draw than the
dust's. Two GS roundings the engine's float pipeline does not make:

- Modulate truncates: (T x C) >> 7. The shader's float product, rounded to the nearest byte on write, is half a level
  above on average. Truncating in the shader: Arena +1.69 to +0.80.
- Fog. Every fogged vertex in both dumps (15,302 in the forest's frame, 31,112 in the hub's) has F = 255, and FOGCOL
  is 0; nearly all the models' primitives set PRIM.FGE. The GS's (F x C + (255 - F) x FOGCOL) >> 8 turns C into C - 1
  at F = 255. The port never turned fog on for these models; `batch.fogged` now follows the material's PRIM.FGE.
  With the GS formula in the shader as well: Arena +0.80 to -0.19 (cells -0.76..+1.18). PCSX2's hardware renderer
  does the same, as the capture agrees.
- Wind Forest frame 4400: red 84.8 to 83.0 (PCSX2 80.5). Most of what is left is the dust image: hundreds of thousands
  of low-alpha squares (ALPHA 0x44) blended into it, which the GS truncates at each blend and the GPU rounds (the
  offline simulation above: 7% more in float). Not covered by the engine's GS arithmetic; left as it is.

**On BozoEngine 0.7.20 (2026-12-04).** The engine has had both roundings since 0.7.0, behind
`Renderer::setGsArithmetic` (a port's choice, off by default). JC2 moved from the 0.6.0 pin to 0.7.20 and turns it on
in `jc2_main.cpp` (`JC2_GS_ARITHMETIC=0`: exact). With it off, 0.7.20 draws the four regression states pixel for
pixel as 0.6.0 did. With it on, they are 1.4-1.9 levels darker on average (wa22, a 2D screen, unchanged); Arena -0.17
against PCSX2, the forest's red 83.0. The engine's additive blend in bytes (`setGsAdditiveArithmetic`) stays off: in
the Throne Room's candle glow (rings out from the core, port 292,317 against PCSX2's `px/fo1/pcsx2_006600.png`) the
core reads 240/208/163 exact, 231/197/151 with it, 237/205/160 on PCSX2; with the colour arithmetic alone,
235/202/157, and the outer rings equal PCSX2's. 

**The dust's alpha blend in bytes (2026-12-04).** The dust image's squares (ALPHA 0x44) round to nearest on the GPU
at each layer where the GS truncates. The engine's shader blend (a copy of the target per draw) cannot carry them:
squares of one draw overlap. Instead a bias: the shader sends Cs x As / 128 less 0.499 (premultiplied, not below 0)
and the blender adds Cd x (1 - As / 128) and rounds once, which is the floor. Simulated over the PS2 frame's squares
(`build/scratch/fo9/simbias.py`): GS 22.19 red, GPU rounding 23.79, biased 22.20. In BozoEngine 0.7.22 as
`Renderer::setGsAlphaArithmetic` (PR TheBozos/BozoEngine#230, test native_alpha_arithmetic_gpu); JC2 pins 0.7.22 and
turns it on in `jc2_main.cpp` (`JC2_GS_ALPHA=0`: exact). The Wind Forest's frame 4400 reads 81.0/74.6/38.8 against
PCSX2's 80.5/74.1/38.6 (83.0/76.4/40.3 without); Arena -0.21; the regression states move by one level on 814 to
11,861 pixels. 0.7.21 and 0.7.22 with the switches off draw as 0.7.20. References: `build/scratch/reg12`. (A build
folder of its own needs `jc2_meshes.pack`, the jc2_meshes_pack target: without it every model is missing.)

**The Earth and Fire forests against PCSX2 (2026-12-04).** Earth Erosion 1 (pad `build/scratch/ff/pe.pad`, frame
4400; PCSX2 `px/ff1`, frame 9850) reads 26.1/32.5/20.5 against PCSX2's 26.0/32.6/20.5. The white-blue sparkle PCSX2
showed over the mushroom cap left of Levant is Nico, the fairy circling him: the port draws Nico too, elsewhere along
the same circle (the dump's frame has Nico at Levant's head, and the replayed dump nothing at the mushroom). Fire Spy 1
(pad `ff/p.pad`, frame 4400; PCSX2 `px/ff2.pad` with the three Downs 60 frames apart, frame 9960) reads 38.9/28.7/16.9
against 39.3/28.9/16.9: same models, lighting and Nico. Downs 30 frames apart at the forest picker register only two.

**The Water Forest against PCSX2: two lighting terms (2026-12-04).** Water Visit 1 (pad `build/scratch/ff/pw.pad`,
frame 4400; PCSX2 `px/fw.pad`, one Down, frame 9960; GS dump `snaps/...20261204160141.gs`) read 20.3/29.5/24.4
against 21.2/31.3/25.6, darker on the foliage everywhere. The dump replayed in software (21.0/31.1/25.3) agrees with
PCSX2's hardware renderer, and its fog is the usual one (F 255 on 13,349 of 13,350 fogged vertices, no FOGCOL write).
Set vertex by vertex against the dump (`JC2_TRACE_VCOL=4400 JC2_TRACE_VTX_TEX=<TEX0 low 40 bits>`, then
`build/scratch/ff/vtxmatch.py DUMP LOG <TEX0>`: the strips come in the same order and at the same GS positions; the
record's TEX0 has TFX bit 35 set where the GS's has it clear):
- **Scaled static parts.** The plants (TEX0 ...059d30aef0, 70 placements of one 84-vertex part) were lit 0.87 to 1.45
  times the GS's, one factor a placement on the lights' part only. W's last w (forced to 1 for the positions since the
  Wind Forest's ground cover) is 1 / the placement's scale, as a bone's +0x30.w: program B lights a scaled part as an
  unscaled one. The normals now take it: all 2,100 vertices match the dump to the byte.
- **Program A's bone term.** 0x13D870 sends three light matrices to VU[3..14], not two: +0x130 (rows E0..E3) as well.
  Program A (0x7C-0x90, 0xB7-0xBE) adds E x e, e = the sum over the vertex's bones of weight x max(0, T n), T the bone
  record's qwords 4-6 (vi12 = XTOP + VU[2].x: the uploaded bones, 8 qwords each; 0xFE reads only qwords 0-3) and n the
  skinned normal. The Water set has E0 = (0.5, 1, 1) and each bone a T column of length 0.3 to 0.7 (a light beside the
  path): Levant's sides cyan on the console, grey on the port. Rigid strips (one bone, no weights) count it at weight 1.
  The program also ends with vf28 = VU[1] (255) halved for textured materials and FTOI0 (truncated): the port rounded
  x 128. Levant: 2,037 of 3,475 vertices exact, 2,749 within a level (the rest paired with the wrong one of two
  vertices at one spot; paired in order, none more than a level off).
The frame reads 21.5/31.5/25.9 (the replay 21.0/31.1/25.3; the map box and a cell at the top transient), Levant's box
40.5/39.6/36.9 against 42.3/41.4/38.6 (the ground behind him). Again at frame 4400: Earth 26.1/32.7/20.6 (PCSX2
26.1/32.7/20.5), Fire 39.6/29.2/17.2 (39.3/28.9/16.9), Wind 80.9/74.5/38.9 (80.5/74.1/38.6), the Arena at 3300
38.0/28.4/21.0 (38.0/28.3/20.9). The regression states (`build/scratch/reg13` against reg12) move by 0 to 0.17.
The two cells left: the map box is the disc-and-key sprite (first in the packet committed from 0x249B64, then the dark
sprite at alpha 0x40 halves it) whose vertex alpha pulses 64-128 over about 130 frames: at the dump's alpha (75; port
frames 4239 and 4258) the disc reads 32/37/37 against 30/36/35 and the key 53/58/63 against 54/59/64. The cell at the
top is a field monster walking through the PS2's frame at that moment.

## An Arena battle against PCSX2
The advancement test (port pad `build/scratch/bt/p5.pad`: the Arena route, Up 20 frames from 3320 to the lady, Cross
every 60 frames from 3350; PCSX2 `px/bt1.pad` the same from 8170/8200, about 4,900-5,030 frames later as its loads
run) reaches the lady's menus, round 1 and its first exchanges in both. One difference: the lady's dialogue and the test
menus sat on black, where the console draws a Gouraud strip over the screen, (26,8,2) at the top to (102,52,21) at the
bottom, under drifting embers. 0x2C21F8-0x2C2430 writes it as a plain GS packet into buffer 0 (start at sp+0x190,
closed by 0x13DCA0 from 0x2C2430), as the battle results' and the starry screens' backdrops are: it now goes the same
native way. Top 28.1/9.0/2.5 against 28.0/9.0/2.4, middle 64.0/30.0/11.4 against 63.9/30.0/11.0, bottom
99.6/50.8/20.0 against 99.4/50.4/20.0; the embers (two pixels, about 255/190/66) match. In the battle (port 4420,
PCSX2 9450, the same camera) the frame reads 42.4/34.6/24.8 against 42.7/35.1/25.4, the HUD within 0.9; the arena's
rings (TEX0 ...019930a420) match the GS dump in all 1,728 vertices to the byte. The characters' boxes are within a
level, their poses a frame or two apart (position pairing is noise there).

## The field menu and the formation screen against PCSX2: the fog
Triangle in the hub (port pad `build/scratch/bt/m1.pad`, PCSX2 `px/m1.pad`, about 4,880 frames apart) opens the field
menu and Formation the formation screen. The menu matches (the cursor and the arrows blink at another phase). The
formation board's lines read 3 levels high over the board, 10 on the centre cross. They are the additive layer (TEX0
...05dd30a420, a PSMT8 texture, ALPHA 0x48, PRIM 0x07c with FGE): its vertex colours matched the dump, its F did not.
Both VU programs send F = min(255, vf31.w x (vf31.z - w)) (SUBw.z, MULz.w, MINIi with I = 255; FTOI4 truncates),
vf31 = VU[29] = the camera's +0x380 (winding, 1, 1000, 0.51): 255 nearer than w = 500, which is why the forests' and
the hub's dumps had F = 255 on every vertex. The board sits at w 510-540: F 235-255. The port now sets each vertex's
F so (`[jc2:vtx]` prints it): the cross's 12 vertices and 22 of 25 others match the dump exactly, the rest within one.
The board's middle now reads within 1.4 (+3 before); summed across the cross's bar the glow is 0.97-1.04 of
PCSX2's hardware capture, as far from it as PCSX2's software replay (the bar's peak 230 against 225; at one row the
two pictures sit on different points of the bar's slope, which read as +6 to +10). The rings (...019930a420) match
all 768 vertices. The throne room and Water states are unchanged; Nico's sparkle in the throne room state follows
the run's timing (231 pixels move with a slower build, the same with the fog on or off).
The field menu's other screens, again against PCSX2 (`build/scratch/bt/s1.pad`, `i1.pad`; PCSX2 4,850 frames
later in input, 30 more on screen): Status (the board, a beast's name, the flattened board), Items (Items carried)
and Options (Settings, Sound) read within 1-2 levels cell by cell (a sixth of the screen each); the cells off by
more are the blinking cursor and the cycling gem, caught at another phase, and the port's own Options entries
(Video, Cheats, Quit Game) below the game's four.

## The boot, the title and the save list against PCSX2
From a cold boot (port `build/scratch/bt/t1`, `t2`; PCSX2 `px/t1`, `px/t2`; the title's START at port frame 700,
PCSX2 1750: the port boots faster, so a pad script's START also skips its intro text earlier) the logos, the intro
text and the title read within about a level. The save list (Continue) lacked the empty slots' "Unregistered" and
the play time's ':' separators. The game hands its text drawer (0x1636E0) these lines with 0x808080 in y's high
bytes (y 0x80808010, 0x80808098, 0x80808120 for "     :     :" and the two "Unregistered"); the GS keeps only 12
integer bits of a coordinate, so on the PS2 the (origin + y) x 16 packing drops them and the lines land on their
rows. The port's drawText now wraps x and y the same way (((v + origin) & 0xFFF) - origin): the save list matches
PCSX2's (`build/scratch/bt/save_sbs2.png`). The throne room and Water states are unchanged.

## Kikinak & Co. against PCSX2
The hub menu's Kikinak & Co. (port pads `build/scratch/bt/k6.pad`, `kl.pad`, `kw.pad`, `kb.pad`; PCSX2 `px/k2.pad`,
`kl.pad`, `kw.pad`, `kb.pad`, its inputs 5,130 frames later): the room within half a level; the front clerk's
dialogue (Kikinak & Co.'s portraits and boxes) within 2 levels; the left counter's Warehouse choice within 3 (the
cursor gem at another blink phase). The Warehouse's and the shop's screens stood on black: the game draws their olive
backdrop as the Arena's menus draw theirs, a plain GS packet in buffer 0 (0x2C2D44, closed from 0x2C2EE8, start at
sp+0x178: a Gouraud strip, (86,96,44) at the bottom left to (31,35,18) at the top right). Drawn natively now: the
Warehouse's greeting within 1.8 levels, the Buy list's backdrop to the pixel (with the game's 25% darkening box,
style 4, once a line is read). Open: on the Buy list the port draws "Items Bag:" and its "/" (text, layer 11) over
the clerk's speech bubble (picture 0x63d part 42, layer 11, submitted before the text); on the PS2 the bubble covers
them. Not yet known how the GS orders the two (a PCSX2 GS dump of the screen should tell).
Solved since: a PCSX2 GS dump of the Buy list (`build/scratch/px/kbd`, dump at 8650) gives the game's 2D its Z,
0xF42400 + 4 x (31 - layer) (layer 29's frames 0xF42408, their fills one less; layer 11 0xF42450), ZTST GEQUAL, and
its order: within a layer the GS gets the last drawing call first (the "Items Bag:" glyphs, left to right, then the
speech bubble submitted before them; layer 29's panels, the last submitted first). The game links each call's packet
at the head of its layer's list. The port's 2D now sorts a layer's quads by call, last call first, each call's own
in order: the Buy list matches PCSX2 within 1.5 levels everywhere. The field menu's screens score as before or better
against PCSX2 (mean cell difference: the field menu 1.09 to 0.70 and 0.76 to 0.59 on two frames, the rest the same); the
regression states move by a few pixels where a box's frame pieces overlap (the place-name label's left edge, the
hub menu's buttons). The Lounge (the hub menu's fifth room) reads within a level of PCSX2 (the barman's animation
and Levant's ring caught at another phase).
The Lounge's dialogue (the masked fighter left of the entrance: port `build/scratch/bt/ll.pad`, PCSX2 `px/ll2.pad`,
5,200 frames later) reads within 1.1 levels a cell on average (5.5 at most: Nico's glow at another phase).
The hub menu's Save (`build/scratch/bt/sv.pad`, PCSX2 `px/sv.pad`, stopped at the question so PCSX2's card is
left as it is): "Save Your Game", "Do you want to save?" and Yes/No over the dimmed throne room within 0.74 levels a
cell on average. Every room of the hub menu has now been checked against PCSX2.

## The forest arrival against PCSX2
Wind Bound 1's arrival (port `build/scratch/bt/pf.pad`, PCSX2 `px/fo1.pad`, 5,220 frames later). The light pillar
matches. The falling star (chain 0x198D7A0 in resource 3322) is a fan of rays from a centre at alpha 128 to tips at
0, its colours and alphas in the vertices. Its material has bit 1, and the port took the vertex colour but kept the
material's alpha: the rays stood solid to their tips. staticColour (jc2_meshes.cpp) now takes the vertex alpha too.
The mean cell difference at the star went from 4.71 to 2.37; the other frames are unchanged.
The forest map (lower left) lacked its markers, the grey diamond and Nico's cyan arrow, and its frame was grey where
the PS2's is white. A PCSX2 GS dump (`snaps/..._20261204233343.gs`) draws the two map packets in the order the game
commits them to buffer 1. First 0x249B64: the key and circle, a black sprite at alpha 64, the room strips. Then
0x248E20: the markers and the frame, a dark (72) strip ring and a bright (216) one inside it. The port sorted the two
like the layered 2D, last call first, so the half-black sprite fell over the frame and the markers. Both packets now
share one drawing object a frame, their primitives in commit order.
The diamond was then cyan. The map's 4-bit pages pick their 16-colour CLUT with CSA (TEX0 bits 56 to 60): the diamond
CSA 14 (grey), the arrow CSA 0 to 3 as it cycles. gsPage's texture key multiplied the page's bits and kept 56 of
them; in a product, bits 56 and up reach only bits above them: every CSA of a page got one key, and the GPU cache
gave the diamond the arrow's texture. The key now mixes the high bits down. The map matches PCSX2's
(`build/scratch/bt/map_zoom3.png`; the arrow's shade is its cycle's phase). The regression states are unchanged.

## The Kumari Gate's forest picker against PCSX2
PCSX2 runs can now go beside other ports' PCSX2s (`pcsx2_run.py --cheat`: the pad script played inside the game by a
cheat that hooks scePadRead, VP2S's tool; a data folder of its own, build/pcsx2c). The forest picker ("Select a
Forest.", then Nico's "Wanna go to Wind Forest?": port `build/scratch/bt/pf.pad` frames 3000 and 3200, PCSX2
`px/cp2` 7800 and 7900) stood on black; the PS2's has a dark slate backdrop. The game draws it as the other menus'
backdrops: a plain GS packet in buffer 0 (0x2C3664 to 0x2C38AC, closed from 0x2C388C, its start in s2), a Gouraud
quad from (52,60,64) at the top left to black at the bottom right. Drawn natively now: the mean cell difference went
from 18.4 to 1.00 on the picker and from 10.1 to 1.26 on Nico's question. The regression states are unchanged.

## The new game's light burst against PCSX2
After the opening movie a burst of light fills the screen (resource 3879, additive, ALPHA 0x48): ray cones (chain
0xDB1AC0) under a material alpha of 0.25 and a shell (0xDB3A70) at 0.19, both fading, every vertex at alpha 128. The
falling star's fix had the vertex alpha replace the material's, so the burst drew at about four times the PS2's
brightness: port `build/scratch/bt/ng*.pad` frames 17400 to 17520 against PCSX2 17900 to 17920 (the PCSX2 run trails
by about 510 frames here) scored about 40. With bit 1 the alpha is now the material's times the vertex's / 127 (the
star's material is 1.0, so the star is unchanged): about 9 to 17. Some brightness and thin elliptical lines remain;
settling them needs a PCSX2 GS dump of the burst.
The regression states are unchanged except the Water Orb room (s398960), whose blended objects (the candle glows, the
left portal, a yin-yang plate, the crystals) come out one or two levels apart between builds. Not this rule: no
material there has bit 1 and an alpha other than 1.0, the vertices the meshes hand the renderer are byte for byte the
same, and HEAD's own code with only a debug dump added gives the same image as the new rule. The room has two stable
images that follow the code's layout: something below the meshes (an uninitialised value, or an order that depends on
an address) to find later.

## Reproducible test runs
The Water Orb room's regression capture (s398960, frame 399050) came out one of two pictures, a level or two apart on
the candle glows, the left portal, a yin-yang plate and the crystals, and which one followed the build: the alpha
rule above, a debug print, or only the binary's file name. Not the rendering: the same binary under another name gave
the other picture, and the run's frame 399050 and 399051 were the two. A hidden run's window captured at the first
present after the frame asked had ended, while the game ran on: the picture was that frame's or the next's, as the
window's thread came round. The baseline (reg20) was the next frame's in every state but wa22.
A hidden run now holds the game at each capture frame until the window has captured it (WindowOptions::onCaptured;
the picture is published before the frame counts as ended, so while it holds the window's latest picture is that
frame's), and keeps the EE's own clock (no real time: the host charged cycles to the game whenever the PC lagged two
fields behind). The engine's own lockstep was tried first: a movie publishes its picture besides the frame's, two a
frame, and its window waited a second on the second. Six names of one binary, two at a time, now give one picture;
the regression states are the same over two passes (new baseline build/scratch/reg31), the forest arrival's two runs
are identical (its star scored 2.43 or 4.46 from run to run: 4.46 now), and the new game's light burst matches PCSX2
at 7.65 and 4.37 (17400 and 17480). JC2_NO_LOCKSTEP=1: as before.

## Model textures clamp as their CLAMP register says
The new game's light burst still drew thin bright ellipses around Levant where PCSX2 shows a soft glow band (port
frame 17200 of `build/scratch/bt/ng4.pad`, PCSX2 `px/ng6` 17700). They were the rings, chain 0xDB1AC0 of resource
3879, drawn four times at different sizes: bands that use the texture's rows to v 0.55. A model material holds its
GS registers: PRIM +0x30, ALPHA +0x38, CLAMP_1 +0x40, TEST +0x48. The rings' CLAMP is 0xFC000FC00A, REGION_CLAMP on
both axes over 0 to 63 of their 64x64 texture (the shell's the same over 32x32; chain 0xDB35B0's REGION_REPEAT in u).
The port repeated every model texture, so the bands' edges filtered in the texture's far rows. A model batch now
clamps where WMS / WMT are CLAMP or REGION_CLAMP. The rings and some stray streaks are gone; the burst's scores
against PCSX2 went from 6.49, 7.24, 7.65, 4.37 to 6.14, 6.76, 6.89, 4.13 (frames 17200, 17250, 17400, 17480). The
regression states change by about 50 pixels each: a light seam along a pillar's edge in the hub is gone, the same
wrap. The rest of the new game (frames 8100 to 19400) matches PCSX2 at about 2, but where the dialogue's presses
fall differently.

## The battle's entry swirl
An encounter in a forest starts with a swirl: the field's last picture blurs outward, turns round, brightens to
yellow and fades to black over 120 frames, then the battle's intro. The port showed black from the encounter to the
intro. The swirl is overlay code (0x4B4420, run by 0x1A21B0 while 0x4B4410 says it is on; started by 0x4B42C0,
stopped by 0x4B4350). Each frame it appends one A+D packet to list 1 (committed from 0x4B7E30, called through list 5)
that works on three 640 x 224 GS buffers: the display buffers (FBP 0 and 0x46) and a third (FBP 0x8C). A local copy
(BITBLTBUF, TRXDIR 2) puts a buffer at TBP 0x2520; a sprite lays it back at 0x76 / 0x80 without blending; a 16-point
fan adds it again slightly enlarged (Cs + Cd, colour 0x0A): the third buffer blurs outward. Then this frame's display
buffer gets the same sprite of itself and a fan of the third buffer turned and scaled (Cs + Cd, 0x28 at the centre,
0x60 at the corners), and a black fan darkens it (Cd x As, alpha from 0x7F down). Its counter (a float at gp - 0x6A14)
drives the turn and the fade (t = counter / 120); past 120 it draws black. The first two frames only copy: display 0
to the third buffer, the third to display 0x46.
The port reads that packet (jc2_meshes.cpp, swirlPacket) and gives each GS buffer an auxiliary image (9 and up) that
keeps its pixels between frames. A new buffer starts as the last picture shown (Material::kPreviousFrame). The copies
and passes become image draws; the display buffer is copied to the frame at its end. Each buffer's first write in a
frame is a whole copy, as the engine clears an image at its first draw of a frame. Two details made it match: the
GS's pixel centres are at whole coordinates (the game's sprites span -0.5 to 639.5), so the passes move half a pixel
(else the picture drifts up and left and black edges grow); and shapes drawn to the buffer's edge stay at the edge
(else a lit line stays round the picture as it darkens). JC2_BATTLE_SWIRL=0 turns it off.
The swirl ran 33 frames and was cut while bright: the battle's step 0x1A05E0 stops it once the battle has loaded,
which on the PS2 takes longer than the swirl, here a few frames. That step now waits while the swirl is on and its
counter at most 120, running the swirl's frame instead (jc2_draw.cpp, battleSwirlStop; it checks the overlay's code:
the stop's call at 0x1A05F4 and the swirl's first instruction). JC2_SWIRL_WAIT=0: the game's own timing.
Against PCSX2 (forest state bt/ps/f3700.state, pad bt/fb12/pad; PCSX2 px/fb1.pad, captures px/fb2): port frame 3944
is PCSX2's 9380 through the whole swirl and to the battle's first frame. The swirl scores 6.0 to 7.3 while bright
(the feedback magnifies small differences; the pictures look alike), then 5.3 down to 0.0 as it fades. The battle
then matches at about 1.5 where the presses fall alike. Left: on the PS2 the HUD's tool icon (bottom left) is swept
into the swirl, as the game drew it into the same buffer; the port's 2D is drawn over the frame, not in it, so the
previous picture the swirl starts from has no icon. The intro's camera runs about 25 frames ahead of PCSX2's
(PCSX2 still loading the battle's data?). The regression states are unchanged (reg36 = reg35).

## Battle effects with an IPU animation as their texture (2026-12-05)

- Found while looking for PCSX2's light pillar in the forest battle (px/fb3, frames 10330-10600: a soft cyan shaft of
  streaks on the player's monster). The port's own fight (state bt/ps/f3700, Cross every 60 frames) ends before it:
  the encounter's damage and choices differ from PCSX2's (its RNG), so the two fights part after the swirl. Holding
  the enemy alive (a temporary damage scale in 0x275890's wrapper) let the enemy cast "Maltis", whose beam the port
  drew as a flat white sheet beside the monster.
- The beam is a static mesh (resource 3538, chain 0xdd9da0, 80 triangles, ALPHA 0x48 additive). Its material points
  at bank 0 slot 0 record 0 (0xde85b0: TEX0 CT32 64 x 64 at TBP 0x3adc, DECAL), whose TIM2 picture is a placeholder:
  0x40FFFFFF everywhere (white, alpha 64). The effect plays an IPU animation into that page: object 0xde8640 (stream
  0xdded70, 64 x 64, 32 frames, looping, a two-frame ring at 0xde8740), its frames sent as sixteen 16 x 16 macroblocks
  each into TBP 0x3adc. The GS samples those; the port's bank textures are decoded from the TIM2 and never saw them.
- Fix (runtime/jc2_meshes.cpp `pageRewritten`, runtime/jc2_ipu.cpp `ipuRingHolds`): the IPU player notes the rings it
  decodes into; a page sent a transfer from a ring is marked; a bank record on such a page whose newest transfer (of
  its own TIM2 picture or a ring) came from a ring, with the uploads covering its picture, is read from the uploads
  (`gsPicture`), as the GS has it. Only the rings count: taking any transfer from outside the record's picture
  (the same TIM2 sent from another copy) recoloured the battle circle's plates and the enemy.
- The game holds the animation (0x2B0C70(object, on) sets / clears the object's 0x20; 0x2B0DA0 skips held objects)
  for the first 24 frames the beam is shown, so those frames show the placeholder sheet on the PS2's page too; after
  that, yellow streaks centred on the monster. Four regression states unchanged; in the battle only the beam frames
  differ. PCSX2's pillar (cyan; its spell not identified) was not reached in the port, so the beam is not checked side by side.

## Effect sprites with only a GS picture (2026-12-05)

The Fire Forest's creatures glow from their eyes: effect sprites drawn through program C (flags 0x4, caller 0x23DBC8)
whose record is the effect's own, not a texture bank's, and comes with no TIM2 (tim2 0, picture -1). recordTexture
found neither a bank slot nor a bank record it copies, so the sprites drew in their flat colour: yellow blocks near the
top left of "Fire Spy 1" as Levant walks in. The picture is in the GS pages the game uploaded, so recordTexture now
falls back to gsPicture (the record's TEX0 read from the uploads). Checked against PCSX2 (green eyes); the regression
states are unchanged. The four forests' arrivals and the Earth and Water walks match PCSX2 (mean differences under 1).
Test runs: copy a card with tools/cardcopy.sh, not cp -r (the game takes a slot's file by the listing's order).

## The game's own random numbers (2026-12-05)

- The game's libc rand (0x134828) is the 32-bit generator seed * 1103515245 + 12345, the low 31 bits returned, its
  state at the reentrancy block's +0x58 (*0x4E5DBC: 0x4E5B28). The externals list names it, so BozoEngine answered it
  with its own libc's rand, a later newlib's 64-bit generator (state * 6364136223846793005 + 1): every draw differed
  from the PS2's (the field's encounters, called from 0x166D78; damage; the enemies' choices). Fix
  (runtime/jc2_port.cpp): rand and srand registered as the game's own, on the guest's state.
- The game seeds it with its frame count (0x433700: srand(*0x6D6190)) after a load and at each forest arrival:
  1618 and 3524 in the port's Water Forest run, 3353 and 8483 in PCSX2's (PCSX2's loads take more frames).
- Matching a reference run: JC2_TRACE_RAND=1 lists the port's seeds; JC2_SRAND=a:b[,c:d] seeds b where the game
  seeds a. PCSX2's seeds come from its RAM through PINE (build/pcsx2c's PCSX2.ini: EnablePINE, slot 28111;
  build/scratch/tools/pine_log.py OUT 28111 SECONDS 6d6190 4e5b28 logs the frame count and the state; a state's seed is found by
  running the generator back). With JC2_SRAND=1618:3353,3524:8483 the port's Water Forest walk (bt/wb2.pad) meets
  PCSX2's encounter on the same frame, the same enemy; the battle intro within 0.3 of a level. (The two saves' parties
  differ, so the fights part after the intro.)
- Regression: the throne room and f15 states differ by a few sparkles (6 and 93 pixels), now drawn from the game's
  sequence; reg39 is the new baseline.

## The Water Forest battle synced to PCSX2 (2026-12-06)

- The reference's clock: PCSX2's pad script plays by the game's successful pad reads (the cheat's counter 0xC1010,
  script frame f on read f - 270), not by frames. The game frame count 0x6D6190 runs about 48 ahead of the reads and
  stops during loads at a different pace; an older reference log took 0x6D6190 for the reads, which put PCSX2's state
  switches four frames early. JC2_PAD_CLOCK=reads (runtime/jc2_port.cpp, scePadRead 0x122720 hooked) plays the
  port's script the same way, so one script drives both.
- Loads poll the pad for longer in PCSX2. JC2_SRAND=a:b@r also sets the port's read count to PCSX2's r at that
  srand; JC2_PAD_SYNC=FILE[,FILE] (one per seed: the seed, then "read calls" lines, PCSX2's first read at each count
  of rand calls since the seed, from a PINE log of 0xC1010 and the rand state) moves the port's read count to PCSX2's
  at the latest count at or below the port's calls, forward only and by two reads or more (PINE samples a read late).
  JC2_TRACE_RAND=3 prints each read's count of calls; JC2_DUMP_AT_READ=N:FILE dumps EE RAM on a read;
  JC2_WATCH=ADDR lists a word's changes by read; JC2_CAPTURE_READS=1 prints each capture's read.
- Three causes of the divergence, found by matching rand call counts per read and captures side by side:
  1. The script held UP+LEFT through read 9060; the battle's Command menu opens about read 9011 in PCSX2, so the
     held press moved the menu's cursor there and not in the port. Read-synced, both take the same command.
  2. The entry swirl: PCSX2's load ended it at 115 frames, the port's hook (runtime/jc2_draw.cpp) waits for 120.
     JC2_SWIRL_WAIT=N sets the wait (114 matches this run; 0 turns the hook off). The default stays 120, the swirl's
     full length.
  3. PCSX2 runs one more field frame (45 rand calls) after the player's state 3 before the battle starts. Worked
     around with JC2_RAND_SYNC=8483@9441:9486 at first; found since: the wandering enemy started 8 frames early
     (the next section), and JC2_LOAD_SYNC replaces the workaround.
- Command (build/scratch, card bt/rc1/card, script px/w_water.pad):
  JC2_SWIRL_WAIT=114 JC2_RAND_SYNC=8483@9441:9486 JC2_PAD_SYNC=px/wr_sync1.txt,px/wr_sync.txt
  JC2_SRAND=3253:3353@3305,8271:8483@8435 JC2_PAD_CLOCK=reads jc2.exe --hidden --card-dir bt/rc1/card --pad-script
  px/w_water.pad. Every battle rand count from 10406 to 10498 lands on PCSX2's read; the 13 captured pairs show the
  same turns (px/mos_battle_sbs.png). Positions still differ by an ulp here and there (0x413390D5 against D6).
- The reference tools (pine_log.py, pine_dump.py: logs and RAM dumps through PCSX2's PINE, one client at a time;
  pcsx2_run.py --cheat --capture-from) are in build/scratch/tools, not in the repository.

## The Water Forest's loads as long as PCSX2's (2026-12-07)

The one frame left after the pad and rand syncs (the battle met a field frame early) came from a disc load.

- **Who meets whom**: the player's region (field object +0x280's record, region id at +0x12) is set by 0x17C1F0
  (via 0x17C3A0): it tests the step from the last position to the new one against six circles (entries at
  *(0x878310 + 4i), count 0x6C4808; a quadratic, its roots in [0, 1]). Region 3 is the wandering enemy (entry
  0x1E8F610: centre at +0x10, radius +0x20 plus the record's +4). The player's walk matched PCSX2 bit for bit; the
  enemy's did not: it walked PCSX2's exact path, 8 reads early (its first step on read 8485, PCSX2's on 8493).
- **Why**: after read 8475 the field waits for one disc request (137 sectors at 0xF13EC, its map) before anything
  in it updates. The game's request slots are 0x6CC770 + 0x40 i (the request at +0xC, its sector at +0x10, its
  state at +0x3C: 3 while the drive reads, 7 when the CD thread hands it over through 0x150340). The port's request
  took 3 reads, PCSX2's 11. PCSX2 takes about 6 reads even for one sector: its sceCdRead seeks first (about 100 ms),
  BozoEngine's charges the sectors only (kSectorCycles, the same rate as PCSX2's). No rand is drawn while the field
  waits, so JC2_PAD_SYNC had nothing to catch up on.
- **Not the fix**: moving the read clock on when the load ends lines the enemy up but puts the field's own timers 8
  reads late (the region word 0x1E2D040's change at read 8576 counts frames from read 8475, whatever the load took).
  A seek added to BozoEngine's sceCdRead (100 ms when a read does not follow the last) gave loads close to PCSX2's
  but not equal (a 35-sector read 6 reads against PCSX2's 3: PCSX2 seeks shorter nearby), hung the boot, and is an
  engine choice (its timing was settled against another port's captures); not kept.
- **JC2_LOAD_SYNC=FILE** (runtime/jc2_port.cpp): sceCdRead (0x124BD0) is overridden; a read of a sector the file
  lists, from 8 reads before PCSX2's start to its end, gets the drive's end (CdState::readEnd, which sceCdSync waits
  for) and its callback's deadline moved to the field before PCSX2's end. The game's own CD thread then hands the
  request over on PCSX2's read. The file's lines are "sector start end" (hex, then reads), made by
  build/scratch/tools/cd_sync.py from a pine_log.py log of 0xC1010, 0x6CE784, 0x6CC780, 0x6CC784, 0x6CC7AC; only
  the loads from read 8400 are listed (px/wr_load.txt): the earlier ones are already lined up by JC2_PAD_SYNC's rand
  counts, and syncing them too moved the menu's inputs.
- **JC2_PAD_DIGITAL=1**: the sticks stay centred. PCSX2's cheat pad has digital buttons only; BozoEngine's script
  player pushes the left stick to its end with the D-pad, which the game's stick-hold tracker (0x8780B0, a byte
  under 65 or from 192) counts as held.
- **Result**: the enemy and the player match PCSX2 read for read from read 8475; region 3 is met on read 8736 as in
  PCSX2; every rand count of the battle lands on PCSX2's read without JC2_RAND_SYNC. In the entry swirl (reads
  8742-8851) 42 counts land one read after PCSX2's log (the old workaround had 47 one read before it): PINE samples
  the read counter a read late at times, so this stretch cannot tell which is exact.
- **Rounding**: with BozoEngine's own FPU and VU0 rounding the positions differ from PCSX2's by an ulp here and there
  (0x4167AA79 against 78). A test build with PCSX2's settings (FPU chop, the FPU divider nearest, VU0 chop: PCSX2.ini
  of build/pcsx2c) matched bit for bit, but that is an engine choice; the timing above does not depend on it.
- Command (build/scratch): JC2_LOAD_SYNC=px/wr_load.txt JC2_PAD_DIGITAL=1 JC2_SWIRL_WAIT=114
  JC2_PAD_SYNC=px/wr_sync1.txt,px/wr_sync.txt JC2_SRAND=3253:3353@3305,8271:8483@8435 JC2_PAD_CLOCK=reads jc2.exe
  --hidden --card-dir bt/rc1/card --pad-script px/w_water.pad. JC2_LOAD_TRACE=1 lists the delayed reads.
- Gotcha: with C:/msys64/usr/bin first on PATH in Git Bash, environment variables stop reaching jc2.exe; put only
  C:/msys64/ucrt64/bin on it for runs.

## The window follows widescreen

- `fitWindowToPicture` (runtime/jc2_main.cpp): in windowed mode, a 4:3 size becomes 16:9 at the same height when
  widescreen is on (960x720 -> 1280x720) and a 16:9 one goes back to 4:3 when it is off. Other shapes, full screen and
  borderless stay as set. At startup it fits `edited()` before the window opens (video.ini is not rewritten); a switch
  from Options > Video or F2 is seen in onFrame (shared().applied.widescreen changed) and posted with save.
- Checked in a shown window (APPDATA on D:, `menu_port.pad` on `s26000_options.state`): start wide 1280x720, on -> off
  960x720 saved, off -> on 1280x720 saved.

## Releases: the launcher and the build kit (2026-12-07)

- The other BozoEngine ports' scheme, copied from YuGiOh_The_Duelists_Of_The_Roses_Recomp (0.2.0) and renamed: the
  player downloads Jade Cocoon 2 Launcher, JC2's source, BozoEngine's and a build kit (Windows: GCC, CMake, Ninja,
  Python, SDL3 and ImGui sources, a static FFmpeg; Linux: the sources only, the system's compiler). The launcher checks
  their disc image and runs `tools/jc2_build.py`, which builds the game on their PC: nothing of the game is in the
  download. `tools/make_release.py` makes the zip (audited for game data), `.github/workflows/release.yml` builds
  Windows and Linux on a `v*` tag into a draft release, `recomplauncher.json` describes it for RecompLauncher.
- `jc2_build.py`'s steps: verify (SLUS_203.09's SHA-1, fa778a8d...), extract (SLUS_203.09, SYSTEM.CNF, CDDATA.000,
  CDDATA.LOC, IRX/*.IRX), configure, tools (bozo-recomp, bozo-externals), recompile (`jc2_generate`,
  `jc2_overlays_generate`, `jc2_native_audio`: new CMake targets), models (`jc2_meshes_pack`), compile (`jc2`, without a
  console: `JC2_GUI_SUBSYSTEM`), stage. The game folder: jc2.exe, jc2.elf (SLUS_203.09), jc2_symbols.txt,
  jc2_meshes.pack, disc.iso (a hard link to the player's image on the same drive, else a copy) and jc2_build.json.
- The runtime finds those beside its executable when jc2_build.json is there (`useStagedFolder`, jc2_main.cpp), so
  the folder can move. The fonts were read from game/CDDATA.000 (JC2_GAME_DIR, a build path): without it they are read
  from the disc image (jc2_2d.cpp, `readFromImage`, BozoEngine's DiscImage). `--symbols` sets the symbol map.
- The overlays' ELF wrapper was VP2S_Recomp's tools/wrap_elf.py from a checkout beside this one: it is now copied as
  `tools/vp2s_wrap_elf.py` (MIT, The Bozos), so a release builds alone.
- The kit's FFmpeg adds the `ipu` decoder and parser (the IPU animations, BozoEngine's IpuStream) to the MPEG-2 one.

## The New Game's warp-in was white: the depth of field's mask (2026-12-07, 0.1.1)
After the opening movie, Levant warps into the Lounge under the depth of field (0x494200: strength 1.35, mask 34 of
128 outside the focus band) while the room fades in from black. The port drew it white with green and cyan blotches
(frames 8280 to 8550 of `build/scratch/bt/ng.pad`); PCSX2 (`build/scratch/px/ngw`, cheat pad, about 1,300 frames
behind) shows the dark fade-in with a soft blur, and JC2_DOF=0 gave the same dark picture without the blur.
The cause was in BozoEngine's shader: an image's alpha (`ImageProcessing::alphaSource`, the mask in aux image 1) scaled
only the stored alpha, at the end. With `setGsAlphaArithmetic` on, Blend::Alpha premultiplies the colour by the draw's
own alpha (1.0) and blends ONE, ONE_MINUS_SRC_ALPHA: each of the six passes made shift(C) + 0.73 C. The mask now scales
As before the shader-side blends (BozoEngine#265, release 0.7.37). The regression states are unchanged (reg41, reg42:
f15 differs by one sparkle, 57 pixels within 5 levels), and the JC2 build on 0.7.36 plus the fix gives the same
pictures as 0.7.22 in a field run from a card and a battle (--battle 19 from s25000).

## A copied save folder read as empty (2026-12-31)

- Continue showed three "Unregistered" slots for a card copied back from another drive, the same bytes as a good one.
  The slot list wants the saves at sceMcGetDir entries 6 to 8 (after ".", "..", icon.sys and the three icons), and
  BozoEngine lists a kept card by its files' creation time on Windows, write time elsewhere (McCard::format): a copy
  sets those anew. `cardDir` (runtime/jc2_port.cpp) wraps sceMcGetDir and puts the BASLUS-20309MAYU2* entries last.
- Checked on Windows with four cards (normal order, saves first, shuffled, a plain copy): each loads, the forest battle
  after it is the same picture as with 0.2.0 and a normal card. The order a Linux save leaves (_01, _02, then the save)
  loaded before the fix too. Not run on Linux.

## The player report on 0.2.0: random crashes, widescreen jumps, no log (2027-01-02, issue 3)

- **The crash.** An override that calls a generated function on the thread's context may get it back before its end: an
  event due makes guest code leave at any checkpoint (BozoEngine kernel.md 3b). `drawNumber` (0x163770) went on all the
  same after 0x1647E0 (the value's digits): it set ra and returned on a context whose sp was 0xE0 short and whose saved
  registers were the formatter's. Found with s45900_wind_battle, `mk.py 5`, 16:9: "no code at 0x1fffbc0", frame 47510,
  the same in 0.2.0 and the new build; an event was due at cycle 233828612831, inside the formatter, 24 cycles before the
  fault's clock. 4:3 only moved the timing. `JC2_TRACE_CALLS=1` prints every call an event was due in.
- `callWhole` (runtime/jc2_call.h) runs such a function on a context of its own, which nothing stops. Only for code that
  never waits (the call trees have no syscall but FlushCache). Used by the numbers, the movie's queue pop, the 16:9 camera
  (its matrices were scaled before they were written when it stopped early), program D and the heat haze. The battle's
  swirl (0x4B4420) forced its return too: now a tail call. A portrait whose game drawer stops early is drawn from the
  records of the frame before.
- Not shown to be this: the player's crashes "when a dialogue is playing". No dialogue run has crashed here.
- **Widescreen jumps** (`widen2D`). A group's shift changes when its group does. The portraits (one picture 200 to 300
  wide against a side, no other picture carrying it on: the title is two halves of 320) and the battle's gauges (0x6DE
  part 16, the party's) are placed by rule; any other change glides, 14 px a frame. `JC2_TRACE_WIDE_HUD=q` prints
  every picture's shift each frame: a script comparing frames found the jumps.
- **Logs.** `bozo::app::startLogging`, `installCrashHandler` and `reportFatal`: a played run, or a hidden one with
  PS2X_USER_DIR. 0.2.0 ended with exit 1 and no message, as for a state loaded in a movie.
- **Sound.** `JC2_AUDIO_STATS=1` in a hidden run feeds silence to the real device (SDL's dummy device waits 10 ms for
  10.67: no clock). 340 s: no underrun, the queue 21 to 104 ms. Not heard on the player's PC.
- The title's background going black before the menu slides away at New Game is the PS2's own (PCSX2 does the same).
- RecompLauncher's setup failing was not reproduced: the 0.2.0 step, run with its working folder and TEMP from a
  120-character path with a space, went through the tools and two thirds of the recompile (stopped there).

## Release 0.2.1's checks (2027-01-02)

- BozoEngine 0.7.128's release carries Linux objects (`compiled/linux-x64/*/*.o`); `make_release.py` took them for game
  data. `compiled_engine_object` lets through only x86-64 relocatable objects at that path.
- Windows, prepared from the zip and the disc in a folder with an accent and a space; Linux, by the AppImage on a clean
  Arch Linux (software OpenGL). On both: forest and battle, New Game to the Throne Room's dialogue, the same pictures.
  On Windows also the 0.2.0 crash input (frame 47510) in 16:9 and 4:3 to the end, and a state loaded in the movie.
- Two full builds at once ran this PC out of memory (`cc1plus: out of memory`): one at a time.
- Known, the same in 0.2.0: in 4:3 in a wider window, battle panels sliding off the side show in the black bars
  (s45900_wind_battle with the crash input, 1280 x 720, frames 46650 and 47810 on). Fixed after 0.2.1: the engine draws
  the overlay over the whole window, so `flush2D` cuts the quads that leave the picture (`clipToPicture`; 640 x 448, and
  106.67 more at each side in 16:9). Checked against 0.2.1 at 1280 x 720 in 4:3 and 16:9, and in 16:9 at 1680 x 720 and
  960 x 960: bars empty, inside at most 1 level of 255 apart (rounding where a quad is cut).
