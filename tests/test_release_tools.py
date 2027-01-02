"""Player-facing migration and timing regression checks; no game data required."""
import contextlib
import json
import os
import re
import sys
import tempfile
import io
import subprocess
import tarfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import apply_update
import make_release
import make_build_kit
import jc2_build
from unittest.mock import patch
from types import SimpleNamespace

REQUIRED = (
    'Jade Cocoon 2 Launcher.exe', 'README.txt', 'CHANGELOG.md', 'recomplauncher.json', 'LICENSES/TMB_Recomp/LICENSE',
    'LICENSES/BozoEngine/LICENSE', 'LICENSES/JC2_Recomp/LICENSE', 'source/VERSION', 'source/release.ini', 'kit/kit_manifest.json',
    'kit/python/python.exe', 'source/tools/jc2_build.py', 'source/BozoEngine/CMakeLists.txt',
    'kit/deps/sdl3-src/CMakeLists.txt', 'kit/deps/imgui-src/imgui.cpp',
)


class ReleaseTests(unittest.TestCase):
    def test_retry_drops_failed_feature_checks_after_toolchain_relocation_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            cache = root / 'CMakeCache.txt'
            cache.write_text('CMAKE_HOME_DIRECTORY:INTERNAL=' + jc2_build.ROOT +
                             '\nBOZO_ENGINE_DIR:PATH=engine\nHAVE_XINPUT_H:INTERNAL=\n', encoding='utf-8')
            (root / 'CMakeFiles').mkdir()
            (root / 'CMakeFiles/old-check').write_bytes(b'failed check')
            stamp = root / '.jc2-toolchain-key'
            stamp.write_text('before relocation fix', encoding='utf-8')
            build = jc2_build.Build.__new__(jc2_build.Build)
            build.cmake_build = folder
            build.disc_dir = folder
            build.game = folder
            build.args = SimpleNamespace(build_type='Release', debug_info='no')
            build.ffmpeg_root = folder
            build.toolchain_key = lambda: 'relocated compiler'
            build.tool = lambda name: name
            build.elf = lambda: str(root / 'own-elf')
            build.fetch_args = lambda: []
            def configure(_command):
                self.assertFalse(cache.exists())
                self.assertFalse((root / 'CMakeFiles').exists())
            build.run = configure
            build.step_configure()
            self.assertEqual(stamp.read_text(encoding='utf-8').strip(), 'relocated compiler')


    def test_source_export_drains_archive_padding_before_waiting(self):
        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder)
            archive = base / 'source.tar'
            content = b'native source archive\n'
            with tarfile.open(archive, 'w') as tar:
                entry = tarfile.TarInfo('source.txt')
                entry.size = len(content)
                tar.addfile(entry, io.BytesIO(content))
            producer = base / 'producer.py'
            producer.write_text('import sys\nfrom pathlib import Path\n'
                                'sys.stdout.buffer.write(Path(sys.argv[1]).read_bytes())\n'
                                'sys.stdout.buffer.write(bytes(1048576))\n', encoding='utf-8')
            command = [sys.executable, str(producer), str(archive)]
            code = ('import sys; sys.path.insert(0, %r); import make_release; '
                    'make_release.extract_tar_stream(%r, %r, %r)' %
                    (str(ROOT / 'tools'), command, str(base / 'out'), folder))
            subprocess.run([sys.executable, '-c', code], check=True, timeout=15)
            self.assertEqual((base / 'out/source.txt').read_bytes(), content)


    def test_source_cleanup_cannot_escape_the_installation(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            outside = Path(folder) / 'outside'
            outside.mkdir()
            (outside / 'keep.txt').write_bytes(b'outside source')
            (root / 'release_files.txt').write_text('../outside/keep.txt\n', encoding='utf-8')
            with patch.object(jc2_build, 'ROOT', str(root)), self.assertRaises(jc2_build.BuildError):
                jc2_build.remove_stale_sources()
            self.assertEqual((outside / 'keep.txt').read_bytes(), b'outside source')


    def test_update_removes_the_retired_source_component_and_keeps_player_data(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            (root / 'release_files.txt').write_text('tools/kept.py\n', encoding='utf-8')
            for name in ('tools/kept.py', 'tools/removed.py', 'PS2Recomp/runtime.cpp', 'PS2Recomp/__pycache__/old.pyc',
                         'custom/untouched.txt', 'game/save.dat'):
                file = root / name
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(b'preserve or retire by ownership')
            with patch.object(jc2_build, 'ROOT', str(root)):
                jc2_build.remove_stale_sources()
            self.assertFalse((root / 'PS2Recomp').exists())
            self.assertFalse((root / 'tools/removed.py').exists())
            for name in ('tools/kept.py', 'custom/untouched.txt', 'game/save.dat'):
                self.assertEqual((root/name).read_bytes(), b'preserve or retire by ownership')


    def test_update_never_follows_a_source_directory_link(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            external = Path(folder) / 'external'
            root.mkdir()
            external.mkdir()
            (root / 'tools').mkdir()
            (root / 'release_files.txt').write_text('tools/kept.py\n', encoding='utf-8')
            (external / 'keep.txt').write_bytes(b'outside source')
            if sys.platform == 'win32':
                import _winapi
                _winapi.CreateJunction(str(external), str(root / 'PS2Recomp'))
                _winapi.CreateJunction(str(external), str(root / 'tools/linked'))
            else:
                (root / 'PS2Recomp').symlink_to(external, target_is_directory=True)
                (root / 'tools/linked').symlink_to(external, target_is_directory=True)
            with patch.object(jc2_build, 'ROOT', str(root)):
                jc2_build.remove_stale_sources()
            self.assertEqual((external / 'keep.txt').read_bytes(), b'outside source')
            self.assertFalse((root / 'PS2Recomp').exists())
            self.assertTrue((root / 'tools/linked').exists())


    @staticmethod
    def release_source(folder, files):
        """A release's source folder: the files, dated as an unzip of the release zip dates them, and its listing."""
        root = Path(folder) / 'source'
        for name, data in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_bytes(data)
        (root / 'release_files.txt').write_text(''.join(n + '\n' for n in sorted(files)) + 'release_files.txt\n',
                                                encoding='utf-8')
        return root

    @staticmethod
    def date(root, ns):
        for p in root.rglob('*'):
            if p.is_file():
                os.utime(p, ns=(ns, ns))

    def settle(self, root, out, now, kit=None):
        with patch.object(jc2_build, 'ROOT', str(root)), contextlib.redirect_stdout(io.StringIO()):
            jc2_build.settle_source_times(str(out), kit, now_ns=now)

    def test_source_dated_in_the_future_is_dated_now(self):
        # Issue 60: the zip's commit time, read as local time west of UTC, is hours ahead; ninja then never settles.
        now = 1_800_000_000 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'CMakeLists.txt': b'project', 'runtime/a.cpp': b'a'})
            kit = Path(folder) / 'kit'
            (kit / 'deps/sdl3-src').mkdir(parents=True)
            (kit / 'deps/sdl3-src/CMakeLists.txt').write_bytes(b'sdl')
            module = kit / 'ucrt64/share/cmake/Modules/FindPython.cmake'  # build.ninja's input too
            module.parent.mkdir(parents=True)
            module.write_bytes(b'module')
            self.date(root, now + 3 * 3600 * 10**9)
            self.date(kit, now + 3 * 3600 * 10**9)
            out = Path(folder) / 'build'
            out.mkdir()
            self.settle(root, out, now, str(kit))
            for p in (root / 'CMakeLists.txt', root / 'runtime/a.cpp', kit / 'deps/sdl3-src/CMakeLists.txt', module):
                self.assertEqual(p.stat().st_mtime_ns, now)
            record = json.loads((out / jc2_build.SOURCE_TIMES).read_text(encoding='utf-8'))
            self.assertIn('source/runtime/a.cpp', record)
            self.assertIn('deps/sdl3-src/CMakeLists.txt', record)

    def test_first_build_keeps_past_times(self):
        now = 1_800_000_000 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/a.cpp': b'a'})
            self.date(root, now - 10**12)
            out = Path(folder) / 'build'
            out.mkdir()
            self.settle(root, out, now)
            self.assertEqual((root / 'runtime/a.cpp').stat().st_mtime_ns, now - 10**12)

    def test_update_dates_changed_files_now_and_restores_unchanged_ones(self):
        # An update unzipped over a game built after the update's commit: its files are older than the build's.
        built, commit, now = 1_800_000_000 * 10**9, 1_799_990_000 * 10**9, 1_800_100_000 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/same.cpp': b'same', 'runtime/fixed.cpp': b'old'})
            self.date(root, built - 10**12)
            out = Path(folder) / 'build'
            out.mkdir()
            self.settle(root, out, built)
            (root / 'runtime/fixed.cpp').write_bytes(b'new')
            (root / 'runtime/added.cpp').write_bytes(b'added')
            with open(root / 'release_files.txt', 'a', encoding='utf-8') as f:
                f.write('runtime/added.cpp\n')
            self.date(root, commit)
            self.settle(root, out, now)
            self.assertEqual((root / 'runtime/same.cpp').stat().st_mtime_ns, built - 10**12)
            self.assertEqual((root / 'runtime/fixed.cpp').stat().st_mtime_ns, now)
            self.assertEqual((root / 'runtime/added.cpp').stat().st_mtime_ns, now)

    def test_update_without_a_record_over_a_build_rebuilds_everything(self):
        # 0.3.0 and earlier wrote no record: an update over their build cannot tell what changed.
        commit, now = 1_799_990_000 * 10**9, 1_800_100_000 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/a.cpp': b'a'})
            self.date(root, commit)
            out = Path(folder) / 'build'
            (out / 'build').mkdir(parents=True)
            (out / 'build/build.ninja').write_bytes(b'')
            self.settle(root, out, now)
            self.assertEqual((root / 'runtime/a.cpp').stat().st_mtime_ns, now)

    def test_checkout_is_left_alone(self):
        now = 1_800_000_000 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            (root / 'CMakeLists.txt').write_bytes(b'project')
            os.utime(root / 'CMakeLists.txt', ns=(now + 10**12, now + 10**12))
            self.settle(root, Path(folder), now)
            self.assertEqual((root / 'CMakeLists.txt').stat().st_mtime_ns, now + 10**12)
            self.assertFalse((Path(folder) / jc2_build.SOURCE_TIMES).exists())


    def test_engine_is_a_pinned_release(self):
        # BozoEngine comes from its releases (cmake/bozo_engine.json, fetched by cmake/bozo_engine_fetch.cmake), no
        # longer from a submodule.
        self.assertFalse((ROOT / '.gitmodules').exists())
        pin = json.loads((ROOT / 'cmake/bozo_engine.json').read_text(encoding='utf-8'))
        self.assertRegex(pin['version'], r'^[0-9]+\.[0-9]+\.[0-9]+$')
        self.assertRegex(pin['sha256'], r'^[0-9a-f]{64}$')
        fetch = (ROOT / 'cmake/bozo_engine_fetch.cmake').read_text(encoding='utf-8')
        self.assertIn('EXPECTED_HASH SHA256=${bozo_engine_sha256}', fetch)
        self.assertIn('TLS_VERIFY ON', fetch)
        self.assertIn('/BozoEngine/', (ROOT / '.gitignore').read_text(encoding='utf-8').splitlines())


    def test_release_rejects_game_executables(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'bad.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                for name in REQUIRED:
                    archive.writestr('JC2_Recomp_Bozo/' + name, b'fixture')
                archive.writestr('JC2_Recomp_Bozo/source/hidden.dat', b'\x7fELF' + b'\0' * 100)
            self.assertTrue(any('an ELF file' in error for error in make_release.verify_zip(path)))

    def test_only_the_engines_compiled_objects_may_be_elf_files(self):
        linux = b'\x7fELF\x02\x01\x01' + b'\0' * 9 + b'\x01\x00\x3e\x00'  # 64-bit, relocatable, x86-64
        mips = b'\x7fELF\x01\x01\x01' + b'\0' * 9 + b'\x02\x00\x08\x00'  # a game's program
        at = 'source/BozoEngine/compiled/linux-x64/bozo_app/app.cpp.o'
        self.assertTrue(make_release.compiled_engine_object(at, linux))
        self.assertTrue(make_release.compiled_engine_object(at[len('source/'):], linux))
        self.assertFalse(make_release.compiled_engine_object(at, mips))
        self.assertFalse(make_release.compiled_engine_object('source/runtime/app.cpp.o', linux))

    def test_launcher_default_size_is_the_games(self):
        # The launcher's "Game default" names and writes the window size the game opens with when video.ini has none.
        runtime = (ROOT / 'runtime' / 'jc2_main.cpp').read_text(encoding='utf-8')
        w = re.search(r'windowOptions\.width = (\d+);', runtime).group(1)
        h = re.search(r'windowOptions\.height = (\d+);', runtime).group(1)
        launcher = (ROOT / 'launcher' / 'src' / 'main.cpp').read_text(encoding='utf-8')
        self.assertEqual(re.findall(r'Game default \((\d+) \\xC3\\x97 (\d+)\)', launcher), [(w, h)])
        self.assertIn(f'out.width = {w};', launcher)
        self.assertIn(f'out.height = {h};', launcher)

    def test_launcher_steps_are_the_builds(self):
        # The launcher's bar counts a step jc2_build never runs as never done: the same steps, the same weights.
        model = (ROOT / 'launcher' / 'src' / 'build_model.cpp').read_text(encoding='utf-8')
        table = re.search(r'kSteps\[\] = \{(.*?)\};', model, re.S).group(1)
        steps = [(n, float(w)) for n, w in re.findall(r'\{"(\w+)", ([\d.]+)\}', table)]
        self.assertEqual([n for n, _ in steps], jc2_build.STEPS)
        self.assertEqual(dict(steps), {k: float(v) for k, v in jc2_build.STEP_WEIGHTS.items()})

    def linux_release(self, folder, extra=()):
        stage = Path(folder) / 'stage'
        for name in make_release.LINUX_REQUIRED:
            file = stage / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(b'\x7fELF launcher' if name == 'jc2-launcher' else b'version = 0.1.1\n')
        (stage / 'jc2-launcher').chmod(0o755)
        for name, data in extra:
            (stage / name).parent.mkdir(parents=True, exist_ok=True)
            (stage / name).write_bytes(data)
        path = Path(folder) / 'JC2_Recomp-0.1.1-linux.tar.gz'
        make_release.tar_dir(str(stage), str(path), 'JC2_Recomp_Bozo', 1700000000)
        return path

    def test_linux_release_has_one_folder_the_launcher_and_no_other_elf(self):
        with tempfile.TemporaryDirectory() as folder:
            good = self.linux_release(folder)
            self.assertEqual(make_release.verify_tar(str(good)), [])
            with tarfile.open(good) as tf:
                if sys.platform != 'win32':
                    self.assertEqual(tf.getmember('JC2_Recomp_Bozo/jc2-launcher').mode, 0o755)
                self.assertEqual(tf.getmember('JC2_Recomp_Bozo/README.txt').mode, 0o644)
            bad = self.linux_release(folder, [('source/tool', b'\x7fELF other'), ('game/SLUS_203.09', b'x')])
            problems = make_release.verify_tar(str(bad))
            self.assertTrue(any('source/tool: an ELF file' in p for p in problems), problems)
            self.assertTrue(any('SLUS_203.09' in p for p in problems), problems)

    def test_linux_release_is_reproducible(self):
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            self.assertEqual(self.linux_release(a).read_bytes(), self.linux_release(b).read_bytes())

    def test_update_installs_a_linux_release_with_its_launcher_executable(self):
        with tempfile.TemporaryDirectory() as folder:
            path = self.linux_release(folder)
            make_release.write_sha256(str(path))
            install = Path(folder) / 'install'
            (install / 'game').mkdir(parents=True)
            (install / 'game/keep.txt').write_bytes(b'player')
            out = subprocess.run([sys.executable, '-I', str(ROOT / 'tools/apply_update.py'), '--zip', str(path),
                                  '--sha256', str(path) + '.sha256', '--version', '0.1.1', '--install', str(install),
                                  '--keep-zip'], stdout=subprocess.PIPE, universal_newlines=True)
            self.assertEqual(out.returncode, 0, out.stdout)
            self.assertIn('done 0.1.1', out.stdout)
            self.assertTrue(os.access(install / 'jc2-launcher', os.X_OK) or sys.platform == 'win32')
            self.assertEqual((install / 'game/keep.txt').read_bytes(), b'player')

    def test_update_refuses_a_link_in_a_linux_release(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'linked.tar.gz'
            with tarfile.open(path, 'w:gz') as tf:
                link = tarfile.TarInfo('JC2_Recomp_Bozo/source/escape')
                link.type, link.linkname = tarfile.SYMTYPE, '/etc'
                tf.addfile(link)
            with self.assertRaises(apply_update.UpdateError):
                apply_update.Archive(str(path))


class LinuxBuildTests(unittest.TestCase):
    def test_missing_tools_are_named_with_the_distribution_command(self):
        with patch.object(jc2_build.shutil, 'which', lambda name, **_k: None if name == 'ninja' else '/usr/bin/' + name), \
                patch.object(jc2_build.subprocess, 'run', lambda cmd, **_k: SimpleNamespace(
                    returncode=1 if cmd[-1] in ('libavutil', 'x11', 'wayland-client') else 0)):
            missing = jc2_build.linux_missing()
        self.assertEqual(missing, ['ninja', 'FFmpeg (libavutil)', 'X11 or Wayland (x11 or wayland-client)'])
        with patch.object(jc2_build, 'linux_family', lambda: 'fedora'):
            self.assertIn('sudo dnf install', jc2_build.linux_missing_message(missing))
        with patch.object(jc2_build, 'linux_family', lambda: None):
            self.assertIn('sudo apt install', jc2_build.linux_missing_message(missing))
        with patch.object(jc2_build, 'steamos', lambda: True):
            message = jc2_build.linux_missing_message(missing)
            self.assertIn('AppImage', message)
            self.assertNotIn('Install them with', message)

    def test_a_linux_kit_gives_the_libraries_sources_and_keeps_the_system_toolchain(self):
        with tempfile.TemporaryDirectory() as folder:
            kit = Path(folder) / 'kit'
            (kit / 'deps').mkdir(parents=True)
            (kit / 'kit_manifest.json').write_text('{"platform": "linux"}')
            args = SimpleNamespace(out=str(Path(folder) / 'out'), game=None, toolchain=None, fetch_cache=None,
                                   debug_info=None, kit=str(kit), no_kit=False)
            build = jc2_build.Build(args)
            self.assertEqual(build.kit, str(kit))
            self.assertIsNone(args.toolchain)
            self.assertIsNone(build.ffmpeg_root)
            self.assertEqual(args.fetch_cache, str(kit / 'deps'))

    @unittest.skipIf(sys.platform == 'win32', 'the AppImage is for Linux')
    def test_a_linux_kit_with_a_compiler_uses_it_and_nothing_of_the_players(self):
        with tempfile.TemporaryDirectory() as folder:
            kit = Path(folder) / 'kit'
            (kit / 'deps').mkdir(parents=True)
            (kit / 'ffmpeg').mkdir()
            (kit / 'toolchain' / 'bin').mkdir(parents=True)
            (kit / 'toolchain' / jc2_build.LINUX_KIT_CMAKE).write_text('')
            (kit / 'kit_manifest.json').write_text('{"platform": "linux"}')
            args = SimpleNamespace(out=str(Path(folder) / 'out'), game=None, toolchain=None, fetch_cache=None,
                                   debug_info=None, kit=str(kit), no_kit=False)
            with patch.dict(jc2_build.os.environ, {'CXXFLAGS': '-O0', 'CPATH': '/x', 'PKG_CONFIG_PATH': '/y'}):
                build = jc2_build.Build(args)
            self.assertEqual(build.linux_kit, str(kit / 'toolchain'))
            self.assertEqual(args.toolchain, build.linux_kit)
            self.assertEqual(build.ffmpeg_root, str(kit / 'ffmpeg'))
            for name in ('CXXFLAGS', 'CPATH', 'PKG_CONFIG_PATH'):
                self.assertNotIn(name, build.env)


class DiscBuildTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        jc2_build.load_engine()

    def test_a_modified_executable_is_rejected(self):
        import hashlib
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in jc2_build.DISC_HASHES:
                (root / name).write_bytes(name.encode())
            hashes = {n: hashlib.sha1((root/n).read_bytes()).hexdigest() for n in jc2_build.DISC_HASHES}
            b = jc2_build.Build.__new__(jc2_build.Build)
            b.args = SimpleNamespace(disc=folder)
            with patch.object(jc2_build, 'DISC_HASHES', hashes):
                b.step_verify()
                (root/jc2_build.ELF_NAME).write_bytes(b'modified')
                with self.assertRaisesRegex(jc2_build.BuildError, jc2_build.ELF_NAME): b.step_verify()

    def test_only_required_disc_inputs_are_extracted(self):
        for name in jc2_build.DISC_FILES: self.assertTrue(jc2_build.Build.wanted(name.lower()))
        for name in ('IRX/LIBSD.IRX', 'irx/modmidi.irx', 'IRX/M2SOUND.IRX', 'CDDATA.000', 'cddata.loc'):
            self.assertTrue(jc2_build.Build.wanted(name), name)
        for name in ('save.dat', 'MOV/OPENING.PSS', 'VOICE/VOICE.000', '../SLUS_203.09', 'MODULES/UNUSED.IRX',
                     'IRX/X/DEEP.IRX', 'IRX/IOPRP23.IMG'):
            self.assertFalse(jc2_build.Build.wanted(name), name)

    def test_same_sized_old_image_is_replaced(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            selected = root / 'selected.iso'; selected.write_bytes(b'new image')
            game = root / 'game'; game.mkdir()
            (game/'disc.iso').write_bytes(b'old image')
            disc = SimpleNamespace(image=SimpleNamespace(size=2048, sector_size=2048), close=lambda: None)
            b = jc2_build.Build.__new__(jc2_build.Build); b.game = str(game)
            with patch.object(jc2_build.ps2_disc, 'Disc', return_value=disc): b.place_image(str(selected))
            self.assertEqual((game/'disc.iso').read_bytes(), b'new image')

    def test_archive_requires_tmb_attribution_and_version(self):
        with tempfile.TemporaryDirectory() as folder:
            p = Path(folder)/'release.zip'
            with zipfile.ZipFile(p,'w') as z:
                for name in REQUIRED: z.writestr('JC2_Recomp_Bozo/'+name,b'fixture')
            self.assertEqual(make_release.verify_zip(p), [])
            with zipfile.ZipFile(p,'a') as z: z.writestr('JC2_Recomp_Bozo/source/E01C01.SCP',b'game')
            self.assertTrue(any('E01C01.SCP' in e for e in make_release.verify_zip(p)))

class ResumeTests(unittest.TestCase):
    def test_deleted_game_assets_force_staging_again(self):
        with tempfile.TemporaryDirectory() as folder:
            b = jc2_build.Build.__new__(jc2_build.Build)
            b.args = SimpleNamespace(patch=None)  # (no disc patch: the stage's outputs without disc_patched.iso)
            b.game = b.cmake_build = b.disc_dir = folder
            self.assertFalse(b.outputs_present('stage'))
            for name in ('jc2'+jc2_build.EXE, 'jc2.elf', 'jc2_symbols.txt', 'jc2_meshes.pack', 'disc.iso', 'jc2_build.json'):
                p = Path(folder)/name; p.parent.mkdir(parents=True,exist_ok=True); p.write_bytes(b'fixture')
            self.assertTrue(b.outputs_present('stage'))
            (Path(folder)/'jc2.elf').unlink()
            self.assertFalse(b.outputs_present('stage'))

class CleanEnvironmentTests(unittest.TestCase):
    def test_windows_system_variables_survive_uppercase_keys(self):
        import os
        values = {'SYSTEMROOT':r'C:\Windows','WINDIR':r'C:\Windows','COMSPEC':r'C:\Windows\System32\cmd.exe',
                  'PATH':r'C:\msys64\ucrt64\bin','MSYSTEM':'UCRT64'}
        for clean in (make_release.clean_env, make_build_kit.clean_env):
            with patch.dict(os.environ,values,clear=True): env = clean()
            for name in ('SYSTEMROOT','WINDIR','COMSPEC'): self.assertEqual(env[name],values[name])
            self.assertNotIn('MSYSTEM',env)
            self.assertNotIn('msys64',env['PATH'])


class RecompLauncherTests(unittest.TestCase):
    """recomplauncher.json (RecompLauncher's manifest, recomplauncher.com/sdk) and what it runs."""

    def test_built_stamps(self):
        # A build writes built_from.ini (Jade Cocoon 2 Launcher) and built_<VERSION>.ini (RecompLauncher's done), and
        # removes an older version's file: after an update, RecompLauncher finds its done file missing and rebuilds.
        with tempfile.TemporaryDirectory() as game:
            Path(game, 'built_0.1.4.ini').write_text('version = 0.1.4\n', encoding='utf-8')
            Path(game, 'built_from.ini').write_text('version = 0.1.4\n', encoding='utf-8')
            jc2_build.Build.write_built_from(SimpleNamespace(game=game))
            names = sorted(os.listdir(game))
            self.assertEqual(names, sorted(['built_from.ini', jc2_build.built_stamp_name()]))
            self.assertEqual(Path(game, 'built_from.ini').read_text(encoding='utf-8').splitlines()[1:],
                             Path(game, jc2_build.built_stamp_name()).read_text(encoding='utf-8').splitlines()[1:])

    def manifest(self):
        return json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))

    def test_progress_lines_follow_the_steps(self):
        self.assertEqual(jc2_build.progress_line(('PROGRESS', 'verify', '1/7', 'Checking the disc')),
                         'progress 0.000 Checking the disc')
        before = sum(jc2_build.STEP_WEIGHTS[s] for s in jc2_build.STEPS[:jc2_build.STEPS.index('compile')])
        half = (before + jc2_build.STEP_WEIGHTS['compile'] / 2) / sum(jc2_build.STEP_WEIGHTS.values())
        self.assertEqual(jc2_build.progress_line(('PERCENT', 'compile', 50)),
                         'progress %.3f Compiling (this takes a while) (50%%)' % half)
        for other in (('SKIP', 'verify', '1/7'), ('DONE', 'stage', '7/7', 1.0), ('INFO', 'total', '1 s'),
                      ('ERROR', 'compile', 'x')):
            self.assertIsNone(jc2_build.progress_line(other))
        self.assertEqual(set(jc2_build.STEP_WEIGHTS), set(jc2_build.STEPS))
        shares = []
        for step in jc2_build.STEPS:
            for parts in (('PROGRESS', step, '', ''), ('PERCENT', step, 37), ('PERCENT', step, 100)):
                shares.append(float(jc2_build.progress_line(parts).split()[1]))
        self.assertEqual(shares, sorted(shares))
        self.assertTrue(0 <= shares[0] and shares[-1] < 1)

    def test_a_missing_disc_says_why_and_an_earlier_build_keeps_one(self):
        with tempfile.TemporaryDirectory() as folder:
            def run(*extra):
                return subprocess.run([sys.executable, '-I', '-X', 'utf8', str(ROOT / 'tools' / 'jc2_build.py'),
                                       '--out', str(Path(folder) / 'build'), '--game', str(Path(folder) / 'game')]
                                      + list(extra), capture_output=True, text=True, encoding='utf-8')
            r = run('--progress-lines')
            self.assertEqual(r.returncode, 1)
            self.assertIn('ERROR verify no disc image given', r.stdout.strip().splitlines()[-1])
            # No --disc: the disc image an earlier build kept in the game folder (keeps_copy). Here it is not a disc.
            (Path(folder) / 'game').mkdir()
            (Path(folder) / 'game' / 'disc.iso').write_bytes(b'\0' * 65536)
            r = run('--check')
            self.assertEqual(r.returncode, 1)
            self.assertIn('ERROR verify disc.iso', r.stdout)

    def test_manifest_runs_what_the_release_ships(self):
        m = self.manifest()
        self.assertEqual(m['format'], 1)
        disc = m['inputs'][0]
        self.assertEqual(disc['id'], 'game')
        self.assertEqual(disc['check']['iso9660'], jc2_build.ELF_NAME)
        self.assertEqual(disc['check']['ids'], ['SLUS-20309'])
        # The image this port is made with (USA, SLUS-20309): its size and CRC-32 (not checked against Redump).
        self.assertEqual(disc['dumps'], [{'name': 'USA', 'size': 3099557888, 'crc32': '5a3a4361'}])
        prepare, start = m['prepare'], m['start']
        # Windows: the kit's Python; Linux: kit/python3, the system's (the first that exists runs).
        self.assertEqual(prepare['program'], ['kit/python/python.exe', 'kit/python3'])
        self.assertIn('kit/python/python.exe', REQUIRED)
        self.assertIn('kit/python3', make_release.LINUX_REQUIRED)
        self.assertTrue(make_release.LINUX_PYTHON3.startswith('#!/bin/sh'))
        self.assertIn('{install}/source/tools/jc2_build.py', prepare['args'])
        self.assertIn('source/tools/jc2_build.py', REQUIRED)
        # The disc as one argument: RecompLauncher leaves it out when the player's copy is gone (keeps_copy).
        self.assertTrue(prepare['keeps_copy'])
        self.assertEqual([a for a in prepare['args'] if '{input:game}' in a], ['--disc={input:game}'])
        help_text = subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'jc2_build.py'), '--help'],
                                   capture_output=True, text=True, check=True).stdout
        for flag in (a.split('=', 1)[0] for a in prepare['args'] if a.startswith('--')):
            self.assertIn(flag, help_text)
        self.assertIn('--progress-lines', prepare['args'])
        # Named after the version, so RecompLauncher builds the game again after an update (bump it with VERSION).
        version = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
        self.assertEqual(prepare['done'], ['{install}/game/built_%s.ini' % version])
        self.assertEqual(jc2_build.built_stamp_name(), 'built_%s.ini' % version)
        self.assertEqual(start['program'], ['game/' + jc2_build.GAME_EXE + '.exe', 'game/' + jc2_build.GAME_EXE])
        self.assertEqual(set(m['system']), {'windows'})  # Windows first; Linux later
        # The game folder holds the prepared ELF (jc2.elf), the symbol map and disc.iso, not the disc's SLUS_203.09.
        self.assertEqual(start['args'], ['--elf', '{install}/game/jc2.elf', '--iso', '{install}/game/disc.iso',
                                         '--symbols', '{install}/game/jc2_symbols.txt'])
        built = (ROOT / 'tools' / 'jc2_build.py').read_text(encoding='utf-8')
        self.assertIn("'jc2.elf'", built)
        self.assertIn("'jc2_symbols.txt'", built)
        # Everything the game writes (cards, settings, logs, save states) in RecompLauncher's {data}.
        self.assertEqual(start['env'], {'PS2X_USER_DIR': '{data}'})
        self.assertEqual(m['saves'], ['{data}/mc0', '{data}/mc1'])

    def test_settings_are_keys_the_game_reads(self):
        m = self.manifest()
        configs = {c.get('id', 'main'): c for c in m['config']}
        self.assertEqual(configs['main'], {'format': 'ini', 'file': [{'path': '{data}/video.ini'}]})
        self.assertEqual(set(configs), {'main'})  # the port has no settings file of its own
        engine = ROOT / 'BozoEngine' / 'runtime' / 'app' / 'video_settings.cpp'
        if not engine.is_file():
            self.skipTest('BozoEngine not fetched (cmake -P cmake/bozo_engine_fetch.cmake)')
        # video.ini: BozoEngine's writer, keys in [video].
        written = {'main': set(re.findall(r'<< "([a-z_]+) = "', engine.read_text(encoding='utf-8')))}
        ids = [s['id'] for s in m['settings']]
        self.assertEqual(len(ids), len(set(ids)))
        for setting in m['settings']:
            where = setting.get('in', 'main')
            keys = set(setting['defaults'])
            for choice in setting['choices']:
                self.assertEqual(set(choice['set']), keys, setting['id'])
            for key in keys:
                if where == 'main':
                    section, name = key.split('/')
                    self.assertEqual(section, 'video')
                else:
                    self.assertNotIn('/', key)
                    name = key
                self.assertIn(name, written[where], setting['id'])
            values = [c['set'][k] for c in setting['choices'] for k in keys]
            self.assertEqual(len(values), len(set(values)), setting['id'])
            self.assertIn(setting['defaults'], [c['set'] for c in setting['choices']], setting['id'])

    def test_release_zip_carries_the_manifest_at_its_top(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'no_manifest.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                for name in REQUIRED:
                    if name != 'recomplauncher.json':
                        archive.writestr('JC2_Recomp_Bozo/' + name, b'fixture')
            self.assertIn('JC2_Recomp_Bozo/recomplauncher.json is missing', make_release.verify_zip(path))

if __name__ == '__main__': unittest.main()
