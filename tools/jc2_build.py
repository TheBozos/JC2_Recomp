#!/usr/bin/env python3
# Adapted from The Bozos TMB_Recomp (MIT); see launcher/LICENSE for original attribution.
"""Prepare Jade Cocoon 2 (USA, SLUS-20309) from the player's own disc.

The TMB / DC / TTA / Onimusha / Shinobido / Duelists launcher and build-kit workflow (adapted from
YuGiOh_The_Duelists_Of_The_Roses_Recomp's tools/dotr_build.py): verify the executable; extract what the build reads (the
ELF, CDDATA.000 and CDDATA.LOC: the code overlays and the 3D models, and the sound modules' IRX files), as
scripts/extract_iso.sh does for a developer; configure the pinned native engine; recompile the game's code, its overlays
and its sound modules, convert its models into the mesh pack and compile the game; stage a relocatable game folder
(jc2.exe finds the game's ELF, jc2.elf, the symbol map, jc2_symbols.txt, the mesh pack, jc2_meshes.pack, and the disc
image, disc.iso, beside it). No game data or generated game code is distributed. ISO and BIN/CUE use the engine's disc
reader.

  python tools/jc2_build.py --disc "Jade Cocoon 2 (USA).iso" --out D:/JC2Build
  kit/python/python.exe -I -X utf8 source/tools/jc2_build.py --disc IMAGE --out build --game game

The bundled kit builds offline without MSYS2, git or an installed Python. --check validates a disc
without building. PROGRESS/PERCENT/SKIP/DONE/ERROR/RESULT lines use the same launcher protocol as TMB;
--progress-lines adds RecompLauncher's "progress <0 to 1> <text>" (recomplauncher.json at the repo's top).

On Linux the game is jc2 and play_jc2.sh (jc2.exe and "Play Jade Cocoon 2.cmd" on Windows). The Linux release's kit
has deps/ only: the compiler, Python and FFmpeg are the system's. The AppImage's has them too (toolchain/, ffmpeg/:
BozoEngine's tools/appimage), and then nothing of the system's is used. Else the build first checks for GCC, CMake, Ninja,
pkg-config and the FFmpeg, X11 or Wayland, OpenGL and audio development files, and names the packages to install
(ERROR verify) when one is missing.
"""
import argparse
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import jc2_patch  # noqa: E402  (disc patches: tools/jc2_patch.py)


def configure_gcc_paths(env, compiler_bin):
    """Keep MinGW's linker paths on the ASCII alias, even if GCC resolves its executable's junction.

    GCC_EXEC_PREFIX also selects startup objects; LIBRARY_PATH selects the native static libraries.
    See https://gcc.gnu.org/onlinedocs/gcc/Environment-Variables.html .
    """
    prefix = os.path.dirname(os.path.abspath(compiler_bin))
    gcc = os.path.join(prefix, 'lib', 'gcc')
    versions = sorted(p for p in glob.glob(os.path.join(gcc, '*', '*')) if os.path.isdir(p))
    if os.name != 'nt' or not versions:
        return
    env['GCC_EXEC_PREFIX'] = gcc.replace('\\', '/') + '/'
    libraries = versions + [os.path.join(prefix, 'x86_64-w64-mingw32', 'lib'), os.path.join(prefix, 'lib')]
    env['LIBRARY_PATH'] = os.pathsep.join(p.replace('\\', '/') for p in libraries if os.path.isdir(p))
ENGINE = os.path.join(ROOT, 'BozoEngine')  # --engine replaces it
ps2_disc = None  # BozoEngine's tools/native_pack/ps2_disc.py, imported by load_engine()

ELF_NAME = 'SLUS_203.09'
ELF_SHA1 = 'fa778a8dcb5a16e8146976fe4ab444856f04c47b'
# Other releases of the game by their boot executable (none recorded yet: any other disc is "not the USA disc").
OTHER_RELEASES = {}
# Disc inputs the build reads: the ELF (tools/jc2_bozo_prepare.py), CDDATA.000 and CDDATA.LOC (the code overlays,
# tools/jc2_bozo_overlays.py, and the 3D models, tools/jc2_mesh_pack.py) and the sound modules (tools/jc2_bozo_audio.py:
# IRX/*.IRX). The game reads everything else from disc.iso.
DISC_FILES = ('SLUS_203.09', 'SYSTEM.CNF', 'CDDATA.000', 'CDDATA.LOC')
DISC_PATTERNS = (re.compile(r'^IRX/[^/]+\.IRX$'),)
DISC_HASHES = {'SLUS_203.09': ELF_SHA1}
STEPS = ['verify', 'extract', 'configure', 'tools', 'recompile', 'models', 'compile', 'stage']
# FetchContent sources (BozoEngine's runtime/CMakeLists.txt): <name>-src in the kit's deps/.
FETCH_NAMES = ['sdl3', 'imgui']
GAME_EXE = 'jc2'
EXE = '.exe' if os.name == 'nt' else ''
KIT_MANIFEST = 'kit_manifest.json'


class BuildError(Exception):
    pass


# --progress-lines: RecompLauncher's setup step (recomplauncher.json's prepare) reads "progress <0 to 1> <text>" lines.
PROGRESS_LINES = False
# Each step's share of the bar: its seconds on a first build from the disc (estimates; YuGiOh's measured
# configure 56 and tools 10 s; JC2's recompile and models are a few minutes of Python, its compile the main program in 32
# parts and 1,383 code overlays). The launcher's kSteps
# (launcher/src/build_model.cpp) are the same.
STEP_WEIGHTS = {'verify': 2, 'extract': 20, 'configure': 60, 'tools': 10, 'recompile': 120, 'models': 150, 'compile': 600, 'stage': 3}


def emit(*parts):
    print(' '.join(str(p) for p in parts), flush=True)
    if PROGRESS_LINES:
        line = progress_line(parts)
        if line:
            print(line, flush=True)


def progress_line(parts):
    """RecompLauncher's line for a PROGRESS (a step starts) or PERCENT (it moves on) line, else None: the share of the
    whole build done, and the step's title (recomplauncher.com/sdk, prepare)."""
    if len(parts) < 3 or parts[0] not in ('PROGRESS', 'PERCENT') or parts[1] not in STEP_WEIGHTS:
        return None
    step = parts[1]
    pct = int(parts[2]) if parts[0] == 'PERCENT' else 0
    before = sum(STEP_WEIGHTS[s] for s in STEPS[:STEPS.index(step)])
    done = (before + STEP_WEIGHTS[step] * min(max(pct, 0), 100) / 100) / sum(STEP_WEIGHTS.values())
    return 'progress %.3f %s%s' % (min(done, 0.999), STEP_TITLES[step], ' (%d%%)' % pct if parts[0] == 'PERCENT' else '')


def load_engine(path=None):
    """BozoEngine's tree (--engine, else the release cmake/bozo_engine.json pins, in BozoEngine/: a release's source
    has it, a git checkout fetches it) and its disc reader."""
    global ENGINE, ps2_disc
    if path:
        ENGINE = os.path.abspath(path)
    tools = os.path.join(ENGINE, 'tools', 'native_pack')
    fetch = os.path.join(ROOT, 'cmake', 'bozo_engine_fetch.cmake')
    if not path and os.path.exists(os.path.join(ROOT, '.git')) and shutil.which('cmake'):
        # A checkout follows cmake/bozo_engine.json (nothing is downloaded while BozoEngine/.release matches it).
        subprocess.run([shutil.which('cmake'), '-P', fetch], check=False)
    if not os.path.isfile(os.path.join(tools, 'ps2_disc.py')):
        raise SystemExit('ERROR verify BozoEngine is missing (%s): the release is incomplete, or in a git checkout run '
                         '"cmake -P cmake/bozo_engine_fetch.cmake"' % ENGINE)
    sys.path.insert(0, tools)
    import ps2_disc as module  # noqa: E402
    ps2_disc = module


def sha1_file(path):
    h = hashlib.sha1()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def fingerprint(*items):
    return hashlib.sha1(json.dumps(items, sort_keys=True, default=str).encode()).hexdigest()[:16]


def built_stamp_name():
    """game/built_<VERSION>.ini: the file recomplauncher.json's prepare lists as done (see write_built_from)."""
    with open(os.path.join(ROOT, 'VERSION'), encoding='utf-8') as f:
        return 'built_%s.ini' % f.read().strip()


def file_stamp(path):
    try:
        st = os.stat(path)
        return [os.path.normcase(os.path.abspath(path)), st.st_size, st.st_mtime_ns]
    except OSError:
        return [path, None]


def tree_stamp(folder, exts=None):
    """Sizes and mtimes of a source tree (cheap; changes when the source is updated)."""
    out = []
    for dirpath, dirnames, filenames in os.walk(folder):
        dirnames[:] = sorted(d for d in dirnames if not d.startswith('.') and d not in ('build', '__pycache__'))
        for name in sorted(filenames):
            if exts and not name.lower().endswith(exts):
                continue
            p = os.path.join(dirpath, name)
            st = os.stat(p)
            out.append((os.path.relpath(p, folder), st.st_size, st.st_mtime_ns))
    return fingerprint(out)


SOURCE_EXTS = ('.cpp', '.h', '.hpp', '.inl', '.c', '.txt', '.cmake', '.rc', '.ico', '.manifest', '.in', '.py')


# ---- PE imports (the DLLs the game needs, found in the toolchain's bin) ----

# windres (the game's icon, version and UTF-8 manifest resources) runs its preprocessor through popen, that is
# cmd /c: by default as "<its own folder>\gcc" -E ... "<the .rc>". With a space in the toolchain's path (C:\Users\Jean
# Dupont\..., D:\Games\TTA Recomp\kit) and a second quoted argument, cmd strips the outer quotes and runs
# "D:\Games\TTA" ("preprocessing failed"). The bare name, found on the PATH jc2_build puts the toolchain first on, has no
# quotes for cmd to strip.
RC_FLAGS = '--preprocessor=gcc --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED'


def cmake_rc_flags():
    return ['-DCMAKE_RC_FLAGS=' + RC_FLAGS] if os.name == 'nt' else []


def pe_imports(path):
    with open(path, 'rb') as f:
        data = f.read()
    if data[:2] != b'MZ':
        return []
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        return []
    nsec, opt_size = struct.unpack_from('<H', data, pe + 6)[0], struct.unpack_from('<H', data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    dd = opt + (112 if magic == 0x20b else 96)
    sections = []
    for i in range(nsec):
        s = pe + 24 + opt_size + 40 * i
        vsize, va, rsize, roff = struct.unpack_from('<IIII', data, s + 8)
        sections.append((va, max(vsize, rsize), roff))

    def off(rva):
        for va, size, roff in sections:
            if va <= rva < va + size:
                return rva - va + roff
        return None

    def cstr(o):
        return data[o:data.index(b'\0', o)].decode('latin-1')

    names = []
    for index, stride, name_at in ((1, 20, 12), (13, 32, 4)):  # import table, delay-load table
        rva = struct.unpack_from('<I', data, dd + 8 * index)[0]
        o = off(rva) if rva else None
        while o is not None and o + stride <= len(data):
            name_rva = struct.unpack_from('<I', data, o + name_at)[0]
            if not name_rva:
                break
            no = off(name_rva)
            if no is not None:
                names.append(cstr(no))
            o += stride
    return names


def runtime_dlls(exe, search_dirs):
    """The DLLs exe loads (recursively) that one of search_dirs has: what must sit next to it."""
    found, queue = {}, [exe]
    while queue:
        for name in pe_imports(queue.pop()):
            key = name.lower()
            if key in found:
                continue
            for d in search_dirs:
                p = os.path.join(d, name)
                if os.path.isfile(p):
                    found[key] = p
                    queue.append(p)
                    break
            else:
                found[key] = None  # a Windows DLL
    return sorted(p for p in found.values() if p)


# ---- the build ----

def use_linux_kit(env):
    """The compiler set an AppImage brings (kit/toolchain) finds its own headers and libraries: none of the player's
    settings may point it at others."""
    for name in ('CC', 'CXX', 'CFLAGS', 'CXXFLAGS', 'CPPFLAGS', 'LDFLAGS', 'CPATH', 'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH',
                 'LIBRARY_PATH', 'LD_LIBRARY_PATH', 'LD_PRELOAD', 'GCC_EXEC_PREFIX', 'COMPILER_PATH', 'PKG_CONFIG_PATH',
                 'PKG_CONFIG_LIBDIR', 'PKG_CONFIG_SYSROOT_DIR', 'CMAKE_PREFIX_PATH', 'CMAKE_TOOLCHAIN_FILE', 'CMAKE_GENERATOR'):
        env.pop(name, None)


class Build:
    linux_kit = None  # the AppImage's compiler set (kit/toolchain)

    def __init__(self, args):
        self.args = args
        self.out = os.path.abspath(args.out)
        self.game = os.path.abspath(args.game) if args.game else os.path.join(self.out, 'JadeCocoon2')
        self.disc_dir = os.path.join(self.out, 'disc')
        self.cmake_build = os.path.join(self.out, 'build')
        self.logs = os.path.join(self.out, 'logs')
        self.state_path = os.path.join(self.out, 'jc2_build_state.json')
        os.makedirs(self.logs, exist_ok=True)
        try:
            with open(self.state_path) as f:
                self.state = json.load(f)
        except (OSError, ValueError):
            self.state = {}
        if self.state.get('engine') != 'bozo':
            # A work folder of the fork's build (generated/, its CMake cache): its step records mean nothing here.
            self.state = {'engine': 'bozo'}
        self.toolchain_bin = None
        self.env = dict(os.environ)
        self.step = None
        self.kit = find_kit(args)
        self.ffmpeg_root = None
        if self.kit:
            # The kit's parts unless the command line names others. A Linux kit has deps/ only, the AppImage's all.
            bundled = os.path.join(self.kit, 'toolchain')
            if os.name != 'nt' and not args.toolchain and os.path.isfile(os.path.join(bundled, LINUX_KIT_CMAKE)):
                self.linux_kit = args.toolchain = bundled
                use_linux_kit(self.env)
            if os.path.isdir(os.path.join(self.kit, 'ucrt64')):
                args.toolchain = args.toolchain or os.path.join(self.kit, 'ucrt64')
            args.fetch_cache = args.fetch_cache or os.path.join(self.kit, 'deps')
            if os.path.isdir(os.path.join(self.kit, 'ffmpeg')):
                self.ffmpeg_root = os.path.join(self.kit, 'ffmpeg')
        elif os.path.isfile(os.path.join(ROOT, 'build', 'ffmpeg', 'lib', 'libavcodec.a')):
            self.ffmpeg_root = os.path.join(ROOT, 'build', 'ffmpeg')  # a developer's (scripts/build_ffmpeg.sh)
        if args.debug_info is None:  # a player's build (the kit): no debug information
            args.debug_info = 'no' if self.kit else 'yes'

    def save_state(self):
        tmp = self.state_path + '.tmp'
        with open(tmp, 'w') as f:
            json.dump(self.state, f, indent=1)
        os.replace(tmp, self.state_path)

    # -- helpers

    def log_path(self):
        return os.path.join(self.logs, self.step + '.log')

    def run(self, cmd, cwd=None, env=None, percent=None, append=False):
        """Runs cmd with its output in the step's log; percent(line) -> 0-100 or None for PERCENT lines."""
        with open(self.log_path(), 'a' if append else 'w', encoding='utf-8', errors='replace') as log:
            log.write('$ %s\n' % subprocess.list2cmdline(cmd))
            log.flush()
            try:
                p = subprocess.Popen(cmd, cwd=cwd, env=env or self.env, stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, bufsize=1, universal_newlines=True,
                                     encoding='utf-8', errors='replace')
            except OSError as e:
                raise BuildError('cannot start %s: %s' % (cmd[0], e.strerror))
            last = -1
            for line in p.stdout:
                log.write(line)
                if percent:
                    v = percent(line)
                    if v is not None and v != last:
                        last = v
                        emit('PERCENT', self.step, v)
            code = p.wait()
        if code != 0:
            with open(self.log_path(), encoding='utf-8', errors='replace') as f:
                tail = f.readlines()[-25:]
            sys.stderr.write(''.join(tail))
            raise BuildError('%s failed (exit %d); the full output is in %s'
                             % (os.path.basename(cmd[0]), code, self.log_path()))

    def cmake_build_targets(self, *targets, percent=None):
        self.run([self.tool('cmake'), '--build', self.cmake_build, '--target'] + list(targets) +
                 ['-j', str(self.args.jobs)], percent=percent)

    # -- inputs

    def find_toolchain(self):
        if self.toolchain_bin:
            return self.toolchain_bin
        cands = []
        if self.args.toolchain:
            t = os.path.abspath(self.args.toolchain)
            cands.append(t if os.path.isfile(os.path.join(t, 'g++' + EXE)) else os.path.join(t, 'bin'))
        else:
            gxx = shutil.which('g++')
            if gxx:
                cands.append(os.path.dirname(gxx))
            if os.name == 'nt':
                cands.append('C:/msys64/ucrt64/bin')
        for c in cands:
            missing = [t for t in ('g++', 'gcc', 'cmake', 'ninja') if not os.path.isfile(os.path.join(c, t + EXE))]
            if not missing:
                self.toolchain_bin = os.path.normpath(c)
                break
        else:
            raise BuildError('no compiler toolchain found (looked in %s): pass --toolchain <dir> with g++, gcc, cmake '
                             'and ninja in its bin folder (an MSYS2 UCRT64 prefix: C:/msys64/ucrt64)'
                             % (', '.join(cands) or 'PATH'))
        self.env['PATH'] = self.toolchain_bin + os.pathsep + self.env.get('PATH', '')
        configure_gcc_paths(self.env, self.toolchain_bin)
        return self.toolchain_bin

    def tool(self, name):
        return os.path.join(self.find_toolchain(), name + EXE)

    def toolchain_key(self):
        self.find_toolchain()
        return fingerprint(file_stamp(self.tool('gcc')), self.env.get('GCC_EXEC_PREFIX', ''),
                           self.env.get('LIBRARY_PATH', ''))

    def disc_input(self):
        src = os.path.abspath(self.args.disc)
        if not os.path.exists(src):
            raise BuildError('%s does not exist' % src)
        return src

    def elf(self):
        return os.path.join(self.disc_dir, ELF_NAME)

    # -- steps

    def key(self, step):
        a = self.args
        prev = lambda name: self.state.get(name, {}).get('key')
        if step == 'verify':
            src = self.disc_input()
            inputs = [file_stamp(os.path.join(src,n)) for n in DISC_HASHES] if os.path.isdir(src) else file_stamp(src)
            return fingerprint(inputs, DISC_HASHES)
        if step == 'extract': return fingerprint(prev('verify'), DISC_FILES, [p.pattern for p in DISC_PATTERNS], self.game)
        if step == 'configure':
            return fingerprint(self.find_toolchain(), a.build_type, a.debug_info, a.fetch_cache, self.ffmpeg_root,
                               self.toolchain_key(), cmake_rc_flags(), ROOT, ENGINE, sys.executable, prev('extract'),
                               [file_stamp(os.path.join(ROOT,n)) for n in ('CMakeLists.txt','VERSION')],
                               [file_stamp(os.path.join(ENGINE,n)) for n in ('CMakeLists.txt','runtime/CMakeLists.txt')],
                               file_stamp(os.path.join(self.kit,KIT_MANIFEST)) if self.kit else None)
        if step == 'tools': return fingerprint(prev('configure'), tree_stamp(os.path.join(ENGINE,'recompiler'),SOURCE_EXTS),tree_stamp(os.path.join(ENGINE,'tools','externals'),SOURCE_EXTS))
        if step == 'recompile':
            return fingerprint(prev('tools'), *[tree_stamp(os.path.join(ROOT,d),SOURCE_EXTS+('.py','.csv','.patches')) for d in ('runtime','recomp','tools')],
                               tree_stamp(os.path.join(ENGINE,'tools','native_irx'), SOURCE_EXTS))
        if step == 'models': return fingerprint(prev('recompile'),tree_stamp(os.path.join(ENGINE,'tools','native_pack'),SOURCE_EXTS))
        if step == 'compile': return fingerprint(prev('models'),tree_stamp(os.path.join(ROOT,'runtime'),SOURCE_EXTS),tree_stamp(os.path.join(ENGINE,'runtime'),SOURCE_EXTS))
        if step == 'stage': return fingerprint(prev('compile'),self.game,[file_stamp(p) for p in self.patches()])
        raise AssertionError(step)

    def step_verify(self):
        src = self.disc_input()
        disc = None
        try:
            if not os.path.isdir(src):
                try: disc = ps2_disc.Disc(src)
                except ps2_disc.DiscError as e: raise BuildError('%s: %s' % (os.path.basename(src),e))
                boot = disc.boot_elf()
                if not boot or boot.upper()!=ELF_NAME: raise BuildError(self.wrong_disc(boot,src))
            for name,expected in DISC_HASHES.items():
                try: digest = sha1_file(os.path.join(src,name)) if disc is None else hashlib.sha1(disc.read(name)).hexdigest()
                except (OSError,ps2_disc.DiscError): raise BuildError('%s: required disc file %s is missing' % (os.path.basename(src),name))
                if digest!=expected:
                    raise BuildError('%s is not the supported North American executable (SHA-1 %s, expected %s). Use an unmodified SLUS-20309 disc image.' % (name,digest,expected))
        finally:
            if disc is not None: disc.close()
        emit('INFO','verify','North American disc (SLUS-20309), executable SHA-1 ok')

    @staticmethod
    def wrong_disc(boot, src):
        if boot and boot.upper() in OTHER_RELEASES and boot.upper() != ELF_NAME:
            what = OTHER_RELEASES[boot.upper()]
            return ('%s is %s of Jade Cocoon 2; JC2_Recomp only supports the North American disc (SLUS-20309).'
                    % (os.path.basename(src), what))
        if boot:
            return ('%s boots %s: not Jade Cocoon 2 (USA, SLUS-20309), the only disc JC2_Recomp supports.'
                    % (os.path.basename(src), boot))
        return ('%s: no %s found: not the North American disc of Jade Cocoon 2 (SLUS-20309), or not a PS2 disc image.'
                % (os.path.basename(src), ELF_NAME))

    def step_extract(self):
        src = self.disc_input()
        image = src
        if os.path.isdir(src):
            image = self.find_folder_image(src)
            if not image:
                raise BuildError('the game reads the disc image itself: no .iso of the North American disc in %s or the folders '
                                 'above it. Pass the .iso (--disc <image>) instead.' % src)
        os.makedirs(self.game, exist_ok=True)
        marker = os.path.join(self.disc_dir, '.extracted')
        if os.path.exists(marker):
            os.remove(marker)
        self.extract_files(src)
        for name, expected in DISC_HASHES.items():
            if sha1_file(os.path.join(self.disc_dir,name)) != expected:
                raise BuildError('extracted %s differs from the verified disc; retry extraction' % name)
        # Mark the verified extraction complete.
        with open(marker, 'w') as f:
            f.write('extracted by tools/jc2_build.py\n')
        self.place_image(image)

    def find_folder_image(self, folder):
        """An extracted folder: the .iso it came from, in it or up to three folders above (as the runtime looks)."""
        d = os.path.abspath(folder)
        for _ in range(4):
            for name in sorted(os.listdir(d)):
                if not name.lower().endswith('.iso'):
                    continue
                try:
                    disc = ps2_disc.Disc(os.path.join(d, name))
                except ps2_disc.DiscError:
                    continue
                try:
                    if (disc.boot_elf() or '').upper() == ELF_NAME and \
                            hashlib.sha1(disc.read(ELF_NAME)).hexdigest() == ELF_SHA1:
                        return os.path.join(d, name)
                finally:
                    disc.close()
            parent = os.path.dirname(d)
            if parent == d:
                break
            d = parent
        return None

    def place_image(self, src):
        """The game reads the disc from a 2048-byte-sector image of it, <game>/disc.iso (dc.exe --iso; it also finds
        it walking up from the ELF's folder). A hard link to the player's .iso when it is on the same drive, else a
        copy; a .bin / .cue is converted."""
        dest = os.path.join(self.game, 'disc.iso')
        disc = ps2_disc.Disc(src)
        try:
            img = disc.image
            total = img.size // img.sector_size
            if os.path.exists(dest) and img.sector_size == 2048 and os.path.samefile(src,dest):
                return
            if os.path.exists(dest):
                os.remove(dest)
            if img.sector_size == 2048:
                try:
                    os.link(src, dest)
                    return
                except OSError:
                    pass
            free = shutil.disk_usage(self.game).free
            if free < total * 2048 + (2 << 30):
                raise BuildError('not enough free space on %s for the disc image: %.1f GB free, about %.1f GB needed'
                                 % (self.game, free / 2**30, (total * 2048 + (2 << 30)) / 2**30))
            tmp = dest + '.part'
            with open(tmp, 'wb') as f:
                lba = 0
                while lba < total:
                    n = min(4096, total - lba)
                    f.write(img.read_sectors(lba, n))
                    lba += n
                    emit('PERCENT', 'extract', lba * 100 // total)
            os.replace(tmp, dest)
        finally:
            disc.close()

    @staticmethod
    def wanted(rel):
        rel = rel.replace('\\','/').upper()
        return rel in DISC_FILES or any(p.match(rel) for p in DISC_PATTERNS)

    def extract_files(self, src):
        """Only what the build reads: the ELF and the IRX modules (resumable: finished files stay)."""
        os.makedirs(self.disc_dir, exist_ok=True)
        if os.path.isdir(src):
            files = []
            for dirpath, _dirs, names in os.walk(src):
                for n in names:
                    rel = os.path.relpath(os.path.join(dirpath, n), src)
                    if self.wanted(rel):
                        files.append(rel)
            total = sum(os.path.getsize(os.path.join(src, f)) for f in files) or 1
            done, last = 0, -1
            for rel in files:
                s, d = os.path.join(src, rel), os.path.join(self.disc_dir, rel)
                os.makedirs(os.path.dirname(d), exist_ok=True)
                size = os.path.getsize(s)
                if not (os.path.exists(d) and os.path.getsize(d) == size and
                        (rel.upper() not in DISC_HASHES or sha1_file(d) == DISC_HASHES[rel.upper()])):
                    if os.path.exists(d):
                        os.remove(d)
                    try:
                        os.link(s, d)  # same volume: no copy
                    except OSError:
                        shutil.copy2(s, d)
                done += size
                pct = done * 100 // total
                if pct != last:
                    last = pct
                    emit('PERCENT', 'extract', pct)
            return
        disc = ps2_disc.Disc(src)
        try:
            files = [e for e in disc.entries() if not e.is_dir and self.wanted(e.path)]
            total = sum(e.size for e in files) or 1
            free = shutil.disk_usage(self.out).free
            if free < total + (3 << 30):
                raise BuildError('not enough free space on %s: %.1f GB free, about %.1f GB needed (the disc\'s files '
                                 'and the build)' % (self.out, free / 2**30, (total + (3 << 30)) / 2**30))
            done, last = 0, -1
            for e in files:
                dest = os.path.join(self.disc_dir, e.path)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                if not (os.path.exists(dest) and os.path.getsize(dest) == e.size and
                        (e.path.upper() not in DISC_HASHES or sha1_file(dest) == DISC_HASHES[e.path.upper()])):
                    tmp = dest + '.part'
                    with open(tmp, 'wb') as f:
                        for chunk in disc.image.read_extent(e.lba, e.size):
                            f.write(chunk)
                    os.replace(tmp, dest)
                    if e.mtime is not None:
                        os.utime(dest, (e.mtime, e.mtime))
                done += e.size
                pct = done * 100 // total
                if pct != last:
                    last = pct
                    emit('PERCENT', 'extract', pct)
        finally:
            disc.close()
        emit('INFO', 'extract', '%d files, %.0f MB' % (len(files), total / 1e6))

    def fetch_args(self):
        if not self.args.fetch_cache:
            return []  # CMake downloads the pinned archives (SHA-256 checked)
        cache = os.path.abspath(self.args.fetch_cache)
        out = ['-DFETCHCONTENT_FULLY_DISCONNECTED=ON'] if self.kit else []  # never the network
        for n in FETCH_NAMES:
            d = os.path.join(cache, n + '-src')
            if os.path.isdir(d):
                out.append('-DFETCHCONTENT_SOURCE_DIR_%s=%s' % (n.upper(), d.replace('\\', '/')))
            elif self.kit:
                raise BuildError('the build kit has no deps/%s-src: the kit is incomplete or of an older release' % n)
        return out

    def step_configure(self):
        # A build folder configured from another path (the release folder moved or renamed, or reached once through
        # the non-ASCII aliases and once not), or a fork build's: CMake refuses its cache; start that folder afresh.
        cache = os.path.join(self.cmake_build, 'CMakeCache.txt')
        stamp = os.path.join(self.cmake_build, '.jc2-toolchain-key')
        toolchain_key = self.toolchain_key()
        try:
            with open(stamp, encoding='utf-8') as f:
                previous_toolchain = f.read().strip()
        except OSError:
            previous_toolchain = ''
        if os.path.isfile(cache):
            with open(cache, encoding='utf-8', errors='replace') as f:
                text = f.read()
            m = re.search(r'^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$', text, re.M)
            moved = m and os.path.normcase(os.path.normpath(m.group(1))) != os.path.normcase(os.path.normpath(ROOT))
            if moved or previous_toolchain != toolchain_key or not re.search(r'^BOZO_ENGINE_DIR:PATH=', text, re.M):
                emit('INFO', 'configure', 'the build folder was configured %s: configured again'
                     % ('from %s' % m.group(1) if moved else 'with another toolchain configuration'))
                os.remove(cache)
                shutil.rmtree(os.path.join(self.cmake_build, 'CMakeFiles'), ignore_errors=True)
        fwd = lambda p: p.replace('\\', '/')  # noqa: E731
        cmd = [self.tool('cmake'), '-S', ROOT, '-B', self.cmake_build, '-G', 'Ninja',
               '-DCMAKE_BUILD_TYPE=' + self.args.build_type,
               '-DBOZO_ENGINE_DIR=' + fwd(ENGINE),
               '-DJC2_GAME_DIR=' + fwd(self.disc_dir), '-DJC2_ISO=' + fwd(os.path.join(self.game,'disc.iso')),
               '-DBOZO_BUILD_TOOLS=OFF', '-DBUILD_TESTING=OFF', '-DJC2_GUI_SUBSYSTEM=ON', '-DJC2_WINDOW=ON',
               '-DBOZO_REQUIRE_FFMPEG=ON',  # the opening movie needs native decoding
               '-DPython3_EXECUTABLE=' + fwd(sys.executable),
               '-DCMAKE_C_COMPILER=' + self.tool('gcc'), '-DCMAKE_CXX_COMPILER=' + self.tool('g++'),
               '-DCMAKE_MAKE_PROGRAM=' + self.tool('ninja')] + cmake_rc_flags()
        if self.args.debug_info == 'no' and self.args.build_type != 'Release':
            # The configuration's own flags without -g: the same code (GCC's -g never changes it).
            flags = {'RelWithDebInfo': '-O2 -DNDEBUG', 'Debug': '-O0'}[self.args.build_type]
            cmd += ['-DCMAKE_%s_FLAGS_%s=%s' % (lang, self.args.build_type.upper(), flags) for lang in ('C', 'CXX')]
        if self.linux_kit:
            cmd.append('-DCMAKE_TOOLCHAIN_FILE=' + os.path.join(self.linux_kit, LINUX_KIT_CMAKE))
        if self.ffmpeg_root:
            cmd.append('-DJC2_FFMPEG_ROOT=' + fwd(self.ffmpeg_root))
        else:
            pkg = os.path.join(self.find_toolchain(), 'pkg-config' + EXE)
            if os.path.isfile(pkg):
                cmd.append('-DPKG_CONFIG_EXECUTABLE=' + pkg)
        self.run(cmd + self.fetch_args())
        with open(stamp, 'w', encoding='utf-8') as f:
            f.write(toolchain_key + '\n')

    def step_tools(self):
        self.cmake_build_targets('bozo-recomp', 'bozo-externals', percent=ninja_percent)

    def step_recompile(self):
        self.cmake_build_targets('jc2_generate', 'jc2_overlays_generate', 'jc2_native_audio', percent=ninja_percent)

    def step_models(self):
        self.cmake_build_targets('jc2_meshes_pack', percent=ninja_percent)

    def step_compile(self):
        self.cmake_build_targets(GAME_EXE, percent=ninja_percent)

    def exe_path(self):
        return os.path.join(self.cmake_build, GAME_EXE + EXE)

    def step_stage(self):
        exe = self.exe_path()
        if not os.path.isfile(exe):
            raise BuildError('no game at %s' % exe)
        os.makedirs(self.game, exist_ok=True)
        staged = [exe]
        dest = os.path.join(self.game, os.path.basename(exe))
        strip = os.path.join(self.find_toolchain(), 'strip' + EXE)
        if os.path.exists(dest):
            os.remove(dest)
        if self.args.debug_info == 'no' and os.path.isfile(strip):
            self.run([strip, '--strip-debug', '-o', dest, exe])
            shutil.copystat(exe, dest)
        else:
            shutil.copy2(exe, dest)
        if os.name == 'nt':
            for dll in runtime_dlls(exe, [os.path.dirname(exe), self.find_toolchain()]):
                shutil.copy2(dll, os.path.join(self.game, os.path.basename(dll)))
                staged.append(dll)
        # The game's ELF (SLUS_203.09 from the player's disc: the image the runner loads), the symbol map (the
        # repository's recomp/jc2_symbols.txt: the engine binds the library stubs by these names) and the mesh pack (the
        # game's 3D models converted, tools/jc2_mesh_pack.py, from the player's disc).
        shutil.copy2(self.elf(), os.path.join(self.game, 'jc2.elf'))
        shutil.copy2(os.path.join(ROOT, 'recomp', 'jc2_symbols.txt'), os.path.join(self.game, 'jc2_symbols.txt'))
        shutil.copy2(os.path.join(self.cmake_build, 'jc2_meshes.pack'), os.path.join(self.game, 'jc2_meshes.pack'))
        # Remove obsolete dynamic compiler runtimes from a previous build (kept when a staged DLL needs them: the
        # system's FFmpeg DLLs, without the kit). By name: `staged` holds the toolchain's paths, not the game folder's.
        staged_names = set(os.path.basename(p).lower() for p in staged)
        for old in ('libstdc++-6.dll', 'libgcc_s_seh-1.dll', 'libwinpthread-1.dll'):
            p = os.path.join(self.game, old)
            if os.path.isfile(p) and old.lower() not in staged_names:
                os.remove(p)
        name = os.path.basename(exe)
        if os.name == 'nt':
            lines = ['@echo off', 'rem Made by tools/jc2_build.py: Jade Cocoon 2, native PC port (BozoEngine).',
                     'cd /d "%~dp0"',
                     'start "" "%%~dp0%s" %%*' % name, '']
            with open(os.path.join(self.game, 'Play Jade Cocoon 2.cmd'), 'w', newline='\r\n') as f:
                f.write('\n'.join(lines))
        else:
            sh = os.path.join(self.game, 'play_jc2.sh')
            with open(sh, 'w', newline='\n') as f:
                f.write('#!/bin/sh\ncd "$(dirname "$0")"\nexec ./%s "$@"\n' % name)
            os.chmod(sh, 0o755)
        with open(os.path.join(self.game, 'jc2_build.json'), 'w') as f:
            json.dump({'built': time.strftime('%Y-%m-%d %H:%M:%S'), 'engine': 'BozoEngine', 'elf_sha1': ELF_SHA1,
                       'build_type': self.args.build_type, 'debug_info': self.args.debug_info,
                       'toolchain': self.find_toolchain(), 'kit': self.kit, 'exe': name,
                       'files': [os.path.basename(p) for p in staged],
                       'patches': [os.path.basename(p) for p in self.patches()]}, f, indent=1)
        emit('INFO', 'stage', '%s, %.1f MB, %d DLLs staged' % (name, os.path.getsize(dest) / 1e6, len(staged) - 1))
        self.stage_patches()

    def patches(self):
        return [os.path.abspath(p) for p in (getattr(self.args, 'patch', None) or [])]

    def stage_patches(self):
        """--patch: <game>/disc_patched.iso, a copy of disc.iso with the patches applied in order (tools/jc2_patch.py);
        the game plays it when it is there. Without patches it is removed. disc.iso, often a hard link to the player's
        own image, is never written."""
        out = os.path.join(self.game, 'disc_patched.iso')
        paths = self.patches()
        if not paths:
            for p in (out, out + '.part'):
                if os.path.exists(p):
                    os.remove(p)
            return
        image = os.path.join(self.game, 'disc.iso')
        try:
            patches = [jc2_patch.Patch(p) for p in paths]
            touched = jc2_patch.check(patches, image, protected_file)
        except jc2_patch.PatchError as e:
            raise BuildError(str(e))
        need = os.path.getsize(image) + (1 << 30)
        free = shutil.disk_usage(self.game).free + (os.path.getsize(out) if os.path.isfile(out) else 0)
        if free < need:
            raise BuildError('not enough free space on %s for the patched disc image: %.1f GB free, about %.1f GB needed'
                             % (self.game, free / 2**30, need / 2**30))
        for p, files in zip(patches, touched):
            emit('INFO', 'stage', 'patch %s (%s): %s' % (p.name, p.format, ', '.join(sorted(files)) or 'no file'))
        if os.path.exists(out):
            os.remove(out)
        jc2_patch.apply(patches, image, out, lambda pct: emit('PERCENT', 'stage', pct))
        emit('INFO', 'stage', 'disc_patched.iso: %d patch%s applied' % (len(patches), '' if len(patches) == 1 else 'es'))

    def write_built_from(self):
        """<game>/built_from.ini: the release stamp (<JC2_Recomp>/release.ini, written by tools/make_release.py) of the
        code this game folder was built from, after every successful run, even one where every step was skipped (a
        release that changed nothing the build reads). The launcher compares it with the source's to offer Rebuild
        after an update. Without a stamp (a git checkout) the commit is git's when git is there, else empty."""
        stamp = os.path.join(ROOT, 'release.ini')
        if os.path.isfile(stamp):
            with open(stamp, encoding='utf-8') as f:
                text = f.read()
        else:
            commit = ''
            try:
                commit = subprocess.run(['git', '-C', ROOT, 'rev-parse', 'HEAD'], stdout=subprocess.PIPE,
                                        stderr=subprocess.DEVNULL, universal_newlines=True).stdout.strip()
            except OSError:
                pass
            text = 'version = dev\ncommit = %s\n' % commit
        body = '\n'.join(l for l in text.splitlines() if l and not l.startswith('#')) + '\n'
        with open(os.path.join(self.game, 'built_from.ini'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# The JC2_Recomp code this game folder was built from (tools/jc2_build.py writes this file).\n')
            f.write(body)
        # The same, named after the version: recomplauncher.json's prepare waits for this one (its done), so after an
        # update RecompLauncher finds it missing and builds the game again. Older versions' files are removed.
        name = built_stamp_name()
        for old in os.listdir(self.game):
            if re.fullmatch(r'built_\d[\w.\-]*\.ini', old) and old != name:
                os.remove(os.path.join(self.game, old))
        with open(os.path.join(self.game, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# The game folder is built from this version (tools/jc2_build.py; RecompLauncher waits for this file).\n')
            f.write(body)

    def outputs_present(self, step):
        expected = {
            'extract': [self.elf(), os.path.join(self.game,'disc.iso')],
            'configure': [os.path.join(self.cmake_build,'CMakeCache.txt')],
            'recompile': [os.path.join(self.cmake_build,'jc2_gen',n) for n in ('jc2_table.cpp','jc2_functions.h')],
            'models': [os.path.join(self.cmake_build,'jc2_meshes.pack')],
            'compile': [self.exe_path()],
            'stage': [os.path.join(self.game,n) for n in ('jc2'+EXE,'jc2.elf','jc2_symbols.txt','jc2_meshes.pack','disc.iso','jc2_build.json')] +
                     ([os.path.join(self.game,'disc_patched.iso')] if self.patches() else []),
        }
        return all(os.path.isfile(p) for p in expected.get(step, []))

    # -- driver

    def main(self):
        if os.name != 'nt':
            missing = [] if self.linux_kit else linux_missing(self.args.toolchain)
            if missing:
                emit('ERROR', 'verify', linux_missing_message(missing))
                return 1
        redo_from = STEPS.index(self.args.redo) if self.args.redo else len(STEPS)
        n = len(STEPS)
        dirty = False
        ran = False
        total_start = time.time()
        for i, step in enumerate(STEPS, 1):
            self.step = step
            try:
                key = self.key(step)
                st = self.state.get(step, {})
                if not dirty and i - 1 < redo_from and st.get('done') and st.get('key') == key and self.outputs_present(step):
                    emit('SKIP', step, '%d/%d' % (i, n))
                    if step == self.args.stop_after:
                        emit('INFO', 'stopped', 'after ' + step)
                        return 0
                    continue
                dirty = ran = True  # every later step runs again (Ninja only redoes what changed)
                emit('PROGRESS', step, '%d/%d' % (i, n), STEP_TITLES[step])
                t = time.time()
                self.state[step] = {'done': False}
                self.save_state()
                getattr(self, 'step_' + step)()
                secs = round(time.time() - t, 1)
                self.state[step] = {'done': True, 'key': self.key(step), 'seconds': secs}
                self.save_state()
                emit('DONE', step, '%d/%d' % (i, n), secs)
                if step == self.args.stop_after:
                    emit('INFO', 'stopped', 'after ' + step)
                    return 0
            except BuildError as e:
                emit('ERROR', step, e)
                return 1
            except KeyboardInterrupt:
                emit('ERROR', step, 'interrupted (run again to resume)')
                return 1
            except Exception as e:  # an unexpected failure: still one clear line, details in the log
                with open(os.path.join(self.logs, step + '.log'), 'a') as log:
                    import traceback
                    traceback.print_exc(file=log)
                emit('ERROR', step, '%s: %s (details in %s)' % (type(e).__name__, e, self.log_path()))
                return 1
        self.write_built_from()
        launcher = os.path.join(self.game, 'Play Jade Cocoon 2.cmd' if os.name == 'nt' else 'play_jc2.sh')
        emit('INFO', 'total', '%.1f s' % (time.time() - total_start))
        emit('RESULT', self.game, launcher)
        if PROGRESS_LINES:
            print('progress 1 %s' % ('Ready to play' if ran else 'Already built'), flush=True)
        return 0


# A compiler job on the game's generated code takes up to about 3 GB (the overlays' units; 2 jobs measured at 3.5 GB in
# all). One job per core ran a 16-core machine's Docker VM (16 GB) out of memory, and 6 jobs a 10 GB container: on
# Linux the default is no more jobs than the free memory (or a container's limit) allows.
JOB_GB = 3


def linux_free_bytes():
    """MemAvailable, or less when a cgroup (a container) limits the memory; None when neither can be read."""
    free = None
    try:
        with open('/proc/meminfo') as f:
            for line in f:
                if line.startswith('MemAvailable:'):
                    free = int(line.split()[1]) * 1024
    except (OSError, ValueError):
        pass
    for path in ('/sys/fs/cgroup/memory.max', '/sys/fs/cgroup/memory/memory.limit_in_bytes'):
        try:
            with open(path) as f:
                limit = f.read().strip()
        except OSError:
            continue
        if limit.isdigit() and int(limit) < (1 << 60):
            free = min(free, int(limit)) if free else int(limit)
        break
    return free


def default_jobs():
    cores = os.cpu_count() or 4
    if os.name == 'nt':
        return cores
    free = linux_free_bytes()
    return max(1, min(cores, free // (JOB_GB << 30))) if free else cores


def find_kit(args):
    """The build kit: --kit, else <JC2_Recomp>/kit or its parent's kit/ when it has kit_manifest.json."""
    if args.no_kit:
        return None
    if args.kit:
        kit = os.path.abspath(args.kit)
        if not os.path.isfile(os.path.join(kit, KIT_MANIFEST)):
            raise SystemExit('ERROR kit %s has no %s' % (kit, KIT_MANIFEST))
        return kit
    for kit in (os.path.join(ROOT, 'kit'), os.path.join(os.path.dirname(ROOT), 'kit')):
        if os.path.isfile(os.path.join(kit, KIT_MANIFEST)):
            return kit
    return None


LINUX_KIT_CMAKE = 'bozo_toolchain.cmake'  # in the AppImage's kit/toolchain (BozoEngine's tools/appimage)
LINUX_TOOLS = ('gcc', 'g++', 'cmake', 'ninja', 'pkg-config')
LINUX_MODULES = (('FFmpeg', ('libavcodec', 'libavutil')),
                 ('X11 or Wayland', ('x11|wayland-client',)),
                 ('OpenGL', ('gl|egl',)),
                 ('PipeWire, PulseAudio or ALSA', ('libpipewire-0.3|libpulse|alsa',)))
LINUX_X11_EXTENSIONS = ('xext', 'xcursor', 'xi', 'xfixes', 'xrandr', 'xscrnsaver', 'xtst')
LINUX_PACKAGES = {
    'debian': 'sudo apt install build-essential cmake ninja-build pkg-config python3 libavcodec-dev libavutil-dev '
              'libx11-dev libxext-dev libxrandr-dev libxcursor-dev '
              'libxi-dev libxss-dev libxtst-dev libxfixes-dev libxkbcommon-dev libwayland-dev libdecor-0-dev libegl-dev libgl-dev '
              'libpipewire-0.3-dev libpulse-dev libasound2-dev libudev-dev',
    'fedora': 'sudo dnf install gcc-c++ cmake ninja-build pkgconf python3 ffmpeg-free-devel libX11-devel libXext-devel '
              'libXrandr-devel libXcursor-devel libXi-devel libXScrnSaver-devel libXtst-devel libXfixes-devel libxkbcommon-devel wayland-devel '
              'libdecor-devel mesa-libEGL-devel mesa-libGL-devel pipewire-devel pulseaudio-libs-devel alsa-lib-devel '
              'systemd-devel',
    'arch': 'sudo pacman -S --needed base-devel cmake ninja pkgconf python ffmpeg libx11 libxext libxrandr libxcursor '
            'libxi libxss libxtst libxfixes libxkbcommon wayland libdecor mesa libpipewire libpulse alsa-lib',
    'suse': 'sudo zypper install gcc-c++ cmake ninja pkg-config python3 ffmpeg-7-libavcodec-devel '
            'ffmpeg-7-libavutil-devel '
            'libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXi-devel libXss-devel libXtst-devel libXfixes-devel libxkbcommon-devel '
            'wayland-devel libdecor-devel Mesa-libEGL-devel Mesa-libGL-devel pipewire-devel libpulse-devel '
            'alsa-devel systemd-devel',
}


def linux_family():
    try:
        with open('/etc/os-release', encoding='utf-8') as f:
            fields = dict(l.rstrip('\n').split('=', 1) for l in f if '=' in l)
    except OSError:
        return None
    ids = ' '.join(fields.get(k, '').strip('"') for k in ('ID', 'ID_LIKE')).split()
    for family, names in (('debian', ('debian', 'ubuntu')), ('fedora', ('fedora', 'rhel', 'centos')),
                          ('arch', ('arch', 'archlinux')), ('suse', ('suse', 'opensuse'))):
        if any(i in names or i.startswith('opensuse') and family == 'suse' for i in ids):
            return family
    return None


def linux_missing(toolchain=None):
    """What the Linux build needs and this system lacks: tools on the PATH and pkg-config modules."""
    missing = []
    if not toolchain:
        missing += [t for t in LINUX_TOOLS if not shutil.which(t)]
    elif not shutil.which('pkg-config'):
        missing.append('pkg-config')
    if shutil.which('pkg-config'):
        for what, modules in LINUX_MODULES:
            lacking = [m for m in modules if not any(
                subprocess.run(['pkg-config', '--exists', alt]).returncode == 0 for alt in m.split('|'))]
            if lacking:
                missing.append('%s (%s)' % (what, ', '.join(m.replace('|', ' or ') for m in lacking)))
        if subprocess.run(['pkg-config', '--exists', 'x11']).returncode == 0:
            lacking = [m for m in LINUX_X11_EXTENSIONS if subprocess.run(['pkg-config', '--exists', m]).returncode != 0]
            if lacking:
                missing.append('X11 extensions (%s)' % ', '.join(lacking))
    return missing


def steamos():
    try:
        with open('/etc/os-release', encoding='utf-8') as f:
            return re.search(r'^ID="?steamos"?$', f.read(), re.M) is not None
    except OSError:
        return False


def linux_missing_message(missing):
    if steamos():   # its system is read-only: naming packages would not help
        return ('the build needs %s, which SteamOS does not have. Use the AppImage instead (the file ending in '
                '-x86_64.AppImage on https://github.com/TheBozos/JC2_Recomp/releases/latest): it brings its own compiler.'
                % ', '.join(missing))
    family = linux_family()
    install = LINUX_PACKAGES.get(family)
    return ('the build needs %s. %s' % (', '.join(missing),
            'Install them with: %s' % install if install else
            'Install your distribution\'s packages for them (GCC, CMake, Ninja, pkg-config, the FFmpeg, X11, Wayland, '
            'OpenGL and audio development files); on Debian or Ubuntu: %s' % LINUX_PACKAGES['debian']))


STEP_TITLES = {
    'verify': 'Checking the disc',
    'extract': 'Reading the disc\'s files',
    'configure': 'Configuring the build',
    'tools': 'Preparing the recompiler',
    'recompile': 'Recompiling the game\'s code',
    'models': 'Converting the game\'s 3D models',
    'compile': 'Compiling (this takes a while)',
    'stage': 'Assembling the game folder',
}

NINJA_RE = re.compile(r'^\[(\d+)/(\d+)\]')


def texture_percent(line):
    m = re.search(r"^TEXTURE_PROGRESS (100|[0-9]{1,2})$", line.strip())
    return int(m.group(1)) if m else None


def ninja_percent(line):
    m = NINJA_RE.match(line)
    if m and int(m.group(2)):
        return int(m.group(1)) * 100 // int(m.group(2))
    return None


def protected_file(path):
    """A disc file the build compiles or reads (a patch must leave it alone)."""
    return Build.wanted(path)


def check_patch(path, disc, game):
    """--check-patch: the patch read and checked against the player's disc (its 2048-byte-sector image: the .iso,
    or for a .bin the game folder's disc.iso once prepared). OK <format> <files> or ERROR patch <message>."""
    image = disc
    if not disc.lower().endswith('.iso'):
        image = os.path.join(game, 'disc.iso') if game else ''
        if not os.path.isfile(image):
            emit('ERROR', 'patch', 'prepare the game once from your disc before adding a patch')
            return 1
    try:
        p = jc2_patch.Patch(path)
        touched = jc2_patch.check([p], image, protected_file)[0]
    except jc2_patch.PatchError as e:
        emit('ERROR', 'patch', e)
        return 1
    except Exception as e:  # noqa: BLE001 (an unreadable file: still one line)
        emit('ERROR', 'patch', '%s: %s' % (os.path.basename(path), e))
        return 1
    emit('OK', '%s, changes %s' % (p.format, ', '.join(sorted(touched))))
    return 0


def check_disc(path):
    """--check: the verify step alone, for a launcher checking the image the player picked."""
    b = Build.__new__(Build)
    b.args = argparse.Namespace(disc=path)
    try:
        b.step_verify()
    except BuildError as e:
        emit('ERROR', 'verify', e)
        return 1
    except Exception as e:  # noqa: BLE001 (an unreadable file: still one line)
        emit('ERROR', 'verify', '%s: %s' % (os.path.basename(path), e))
        return 1
    emit('OK', 'North American disc (SLUS-20309)')
    return 0


def main():
    ap = argparse.ArgumentParser(description='Builds Jade Cocoon 2 (USA) as a native PC game from your own disc.')
    ap.add_argument('--disc', help='the disc image (.iso, .bin, .cue) or an extracted disc folder (default: the '
                    'disc.iso an earlier build left in the game folder)')
    ap.add_argument('--out', default='jc2_build', help='the work folder; the game ends up in <out>/JadeCocoon2')
    ap.add_argument('--game', help='the game folder to stage (default: <out>/JadeCocoon2)')
    ap.add_argument('--check', action='store_true', help='only check the disc (no work folder): OK <message> or '
                    'ERROR verify <message>')
    ap.add_argument('--engine', help='BozoEngine\'s source tree (default: the release cmake/bozo_engine.json pins, in '
                    'BozoEngine/)')
    ap.add_argument('--kit', help='the build kit folder (default: <JC2_Recomp>/kit or <its parent>/kit if present)')
    ap.add_argument('--no-kit', action='store_true', help='do not use a build kit even if one is found')
    ap.add_argument('--toolchain', help='compiler folder (with bin/g++, cmake, ninja), default: the kit, PATH, '
                    'C:/msys64/ucrt64')
    ap.add_argument('--fetch-cache', help='folder with the FetchContent sources (sdl3-src, imgui-src) instead of the '
                    'download')
    ap.add_argument('--build-type', default='Release', choices=['Release', 'RelWithDebInfo', 'Debug'])
    ap.add_argument('--debug-info', choices=['yes', 'no'], help='debug information in the game (default: no with '
                    'the build kit, a player build; yes without it)')
    ap.add_argument('--jobs', type=int, default=default_jobs(), help='compiler jobs at once (default: one per core, '
                    'on Linux no more than the free memory allows, %d GB a job)' % JOB_GB)
    ap.add_argument('--patch', action='append', default=[], metavar='FILE', help='a disc patch (PPF) applied to a copy '
                    'of the disc image the game plays, <game>/disc_patched.iso; repeat for several, applied in order. '
                    'Without --patch the copy is removed (tools/jc2_patch.py)')
    ap.add_argument('--check-patch', metavar='FILE', help='only check a patch against the disc: OK <message> or '
                    'ERROR patch <message>')
    ap.add_argument('--redo', choices=STEPS, help='run this step and the ones after it again')
    ap.add_argument('--stop-after', choices=STEPS, help='stop once this step is done')
    ap.add_argument('--progress-lines', action='store_true', help='also print "progress <0 to 1> <text>" lines, for '
                    'RecompLauncher (recomplauncher.json)')
    args = ap.parse_args()
    global PROGRESS_LINES
    PROGRESS_LINES = args.progress_lines
    if not args.disc:
        # Built before: the game folder keeps the disc image (a link to the player's, or a copy), so an update builds
        # again without it (RecompLauncher's keeps_copy, after the player deleted their own).
        kept = os.path.join(os.path.abspath(args.game) if args.game else os.path.join(os.path.abspath(args.out),
                                                                                       'JadeCocoon2'), 'disc.iso')
        if not os.path.isfile(kept):
            emit('ERROR', 'verify', 'no disc image given (--disc) and none kept from an earlier build: pick your '
                 'Jade Cocoon 2 disc image (USA, SLUS-20309)')
            sys.exit(1)
        args.disc = kept
    load_engine(args.engine)
    if args.check:
        sys.exit(check_disc(args.disc))
    if args.check_patch:
        sys.exit(check_patch(args.check_patch, args.disc, os.path.abspath(args.game) if args.game else
                             os.path.join(os.path.abspath(args.out), 'JadeCocoon2')))
    os.makedirs(os.path.abspath(args.out), exist_ok=True)
    if not os.environ.get(ALIAS_ENV):
        remove_stale_sources()
        settle_source_times(os.path.abspath(args.out), find_kit(args))
    if needs_ascii_aliases(args):
        sys.exit(run_through_aliases(args))
    sys.exit(Build(args).main())


def remove_stale_sources():
    """A release's source folder lists its files (release_files.txt, tools/make_release.py). A newer release unzipped
    over an older one leaves the files it no longer has; CMake globs some folders (runtime/*.cpp, BozoEngine's
    sources), so they are removed here: regular files under the source folder only, never through a link, never
    Python's caches; then the folders left empty."""
    listing = os.path.join(ROOT, 'release_files.txt')
    if not os.path.isfile(listing):
        return
    with open(listing, encoding='utf-8') as f:
        keep = set(l.strip() for l in f if l.strip())
    removed = 0
    # PS2Recomp was a managed source component in previous releases. It is absent from the new manifest, so deriving
    # traversal roots solely from that manifest would leave the entire retired runtime behind after an update.
    retired = {'PS2Recomp'}
    tops = sorted(set(rel.split('/', 1)[0] for rel in keep if '/' in rel) | retired)
    linked = lambda p: os.path.islink(p) or (hasattr(os.path, 'isjunction') and os.path.isjunction(p))
    for top in tops:
        if top in ('', '.', '..') or os.path.isabs(top) or '\\' in top or ':' in top:
            raise BuildError('invalid source manifest directory: %r' % top)
        base = os.path.abspath(os.path.join(ROOT, top))
        if os.path.normcase(os.path.commonpath([os.path.abspath(ROOT), base])) != os.path.normcase(os.path.abspath(ROOT)):
            raise BuildError('source cleanup escaped its root: %s' % base)
        if linked(base):
            if top in retired:
                if os.path.islink(base):
                    os.unlink(base)
                else:
                    os.rmdir(base) # the retired junction only, never its target
            continue
        visited = []
        # Prune links before descending. A bottom-up walk cannot prevent traversal of a Windows junction.
        for dirpath, dirs, names in os.walk(base, topdown=True, followlinks=False):
            visited.append(dirpath)
            dirs[:] = [d for d in dirs if (d != '__pycache__' or top in retired) and
                       not linked(os.path.join(dirpath, d))]
            for n in names:
                p = os.path.join(dirpath, n)
                rel = os.path.relpath(p, ROOT).replace('\\', '/')
                if rel not in keep and not linked(p) and os.path.isfile(p):
                    os.remove(p)
                    removed += 1
        for dirpath in reversed(visited):
            if not os.listdir(dirpath):
                os.rmdir(dirpath)
    if removed:
        emit('INFO', 'update', '%d files of an earlier release removed from %s' % (removed, ROOT))


SOURCE_TIMES = 'source_times.json'


def settle_source_times(out, kit, now_ns=None):
    """A release zip dates every file at its commit's time (tools/make_release.py), which an unzip takes as local
    time. Two failures follow for ninja, which only compares times:
      - dated in the future (unzipped west of UTC within hours of the commit): build.ninja, regenerated, stays older
        than CMakeLists.txt forever ("manifest 'build.ninja' still dirty after 100 tries");
      - dated before the player's last build (an update unzipped over a game built after the commit): a changed file
        looks older than its object and is not compiled again.
    So the release's source files (release_files.txt) and the kit's FetchContent sources (deps/) are re-dated here,
    from <out>/source_times.json (each file's size, time and SHA-1 as the last run left them): a file whose content changed,
    or new to this release, is dated now; one unchanged gets its time back; nothing stays in the future. Without that
    record and with a build folder from before, every file is dated now: everything is built again, once. The rest of
    the kit (the toolchain: CMake's own modules are build.ninja's inputs too, the compiler's headers every object's)
    only comes back from the future. A git checkout (no release_files.txt) is left alone: git dates the files it
    writes now."""
    listing = os.path.join(ROOT, 'release_files.txt')
    if not os.path.isfile(listing):
        return
    now = now_ns if now_ns is not None else time.time_ns()
    future = 0
    if kit and os.path.isdir(kit):
        for dirpath, _dirs, names in os.walk(kit):
            for n in names:
                p = os.path.join(dirpath, n)
                try:
                    if os.stat(p).st_mtime_ns > now:
                        os.utime(p, ns=(now, now))
                        future += 1
                except OSError:
                    pass
    files = []
    with open(listing, encoding='utf-8') as f:
        files += [('source/' + l.strip(), os.path.join(ROOT, *l.strip().split('/'))) for l in f if l.strip()]
    deps = os.path.join(kit, 'deps') if kit else None
    if deps and os.path.isdir(deps):
        for dirpath, dirs, names in os.walk(deps):
            dirs.sort()
            for n in sorted(names):
                p = os.path.join(dirpath, n)
                files.append(('deps/' + os.path.relpath(p, deps).replace('\\', '/'), p))
    record_path = os.path.join(out, SOURCE_TIMES)
    try:
        with open(record_path, encoding='utf-8') as f:
            old = json.load(f)
        if not isinstance(old, dict):
            old = None
    except (OSError, ValueError):
        old = None
    built_before = os.path.isfile(os.path.join(out, 'build', 'build.ninja'))
    record, changed = {}, 0
    for key, path in files:
        try:
            st = os.stat(path)
        except OSError:
            continue
        mtime = st.st_mtime_ns
        rec = old.get(key) if old else None
        if rec and rec[0] == st.st_size and rec[1] == mtime:
            digest, target = rec[2], mtime  # untouched since the last build
        else:
            digest = sha1_file(path)
            if rec and rec[2] == digest:
                target = rec[1]  # the same content: its time at the last build
            elif rec or old is not None or built_before:
                target = now  # changed, new to this release, or unknown with a build from before
                changed += 1
            else:
                target = mtime  # a first build: nothing to be older than
        if target > now:
            target = now
            future += 1
        if target != mtime:
            os.utime(path, ns=(target, target))
        record[key] = [st.st_size, target, digest]
    tmp = record_path + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(record, f, separators=(',', ':'))
    os.replace(tmp, record_path)
    if changed or future:
        emit('INFO', 'update', '%d source files dated now (%d changed or new, %d were dated in the future)'
             % (changed + future, changed, future))


# ---- folders whose path is not ASCII (Windows) ----
#
# MSYS2's binutils open files in the ANSI code page: ld cannot open an object or library whose path, read from the
# response file CMake writes in UTF-8, has a non-ASCII character (C:\Users\Jérôme\..., D:\Jeux\Été\...): "cannot find
# ...obj". GCC itself copes; ld does not, and it is not ours to rebuild. So when the code, the work folder, the game
# folder or the kit has such a path, jc2_build runs itself again through directory junctions with plain names
# (%ProgramData%\JC2_Recomp\paths\<hash>-<name>, the same each time so CMake's cache stays valid) and removes the
# junctions afterwards (only the links: os.rmdir on a junction never touches its target). A junction needs no
# administrator rights; the disc image is read by Python only and keeps its path.

ALIAS_ENV = 'JC2_BUILD_ALIASED'


def is_ascii(path):
    try:
        path.encode('ascii')
        return True
    except UnicodeEncodeError:
        return False


def needs_ascii_aliases(args):
    if os.name != 'nt' or os.environ.get(ALIAS_ENV):
        return False
    kit = find_kit(args)
    paths = [ROOT, ENGINE, os.path.abspath(args.out), os.path.abspath(args.game) if args.game else '', kit or '',
             os.path.abspath(args.toolchain) if args.toolchain else '']
    return not all(is_ascii(p) for p in paths)


def alias_folder():
    base = os.path.join(os.environ.get('ProgramData') or r'C:\ProgramData', 'JC2_Recomp', 'paths')
    if is_ascii(base):
        return base
    return os.path.join(os.path.splitdrive(os.path.abspath(ROOT))[0] + os.sep, 'JC2_Recomp_paths')


def make_alias(target, name):
    import _winapi
    target = os.path.abspath(target)
    os.makedirs(target, exist_ok=True)
    folder = alias_folder()
    os.makedirs(folder, exist_ok=True)
    link = os.path.join(folder, hashlib.sha1(os.path.normcase(target).encode('utf-8')).hexdigest()[:10] + '-' + name)
    if os.path.lexists(link):
        remove_alias(link)
    _winapi.CreateJunction(target, link)
    return link


def remove_alias(link):
    """Removes a junction this script made: the link only."""
    if os.path.lexists(link) and (os.path.islink(link) or getattr(os.path, 'isjunction', lambda _p: True)(link)):
        os.rmdir(link)


def run_through_aliases(args):
    kit = find_kit(args)
    links = []
    try:
        root = make_alias(ROOT, 'source')
        links.append(root)
        argv = [sys.executable, '-I', '-X', 'utf8', os.path.join(root, 'tools', 'jc2_build.py')]
        out = make_alias(args.out, 'build')
        links.append(out)
        game = None
        if args.game:
            game = make_alias(args.game, 'game')
            links.append(game)
        rest = sys.argv[1:]
        # The same command line, the folders replaced by their aliases.
        replace = {'--out': out, '--game': game}
        if args.toolchain:
            t = make_alias(args.toolchain, 'toolchain')
            links.append(t)
            replace['--toolchain'] = t
        if kit:
            k = make_alias(kit, 'kit')
            links.append(k)
            replace['--kit'] = k
        if args.engine:
            e = make_alias(ENGINE, 'engine')
            links.append(e)
            replace['--engine'] = e
        new = []
        i = 0
        while i < len(rest):
            a = rest[i]
            key = a.split('=', 1)[0]
            if key in replace and replace[key]:
                new += [key, replace[key]]
                i += 1 if '=' in a else 2
                continue
            new.append(a)
            i += 1
        if kit and '--kit' not in [n.split('=', 1)[0] for n in new]:
            new += ['--kit', replace['--kit']]
        emit('INFO', 'paths', 'non-ASCII folders: building through %s' % alias_folder())
        env = dict(os.environ)
        env[ALIAS_ENV] = '1'
        sys.stdout.flush()
        # The links disappear at exit. Protocol paths shown to the launcher/CLI must point at the real folders.
        display = [(root, ROOT), (out, os.path.abspath(args.out))]
        if game:
            display.append((game, os.path.abspath(args.game)))
        if kit:
            display.append((replace['--kit'], kit))
        proc = subprocess.Popen(argv + new, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, encoding='utf-8', errors='replace')
        for line in proc.stdout:
            for alias, real in display:
                line = line.replace(alias, real).replace(alias.replace('\\', '/'), real.replace('\\', '/'))
            print(line, end='', flush=True)
        return proc.wait()
    except OSError as e:
        emit('ERROR', 'verify', 'could not make plain-named links to the folders (%s): move the game\'s folder to a '
             'path with plain letters, such as C:\\Games\\JC2_Recomp' % e)
        return 1
    finally:
        for link in links:
            try:
                remove_alias(link)
            except OSError:
                pass


if __name__ == '__main__':
    main()
