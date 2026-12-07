#!/usr/bin/env python3
"""Fixes the file times of a release unzipped by hand, before CMake/ninja look at them (DC_Recomp#60). The shared form of
DC_Recomp's settle_source_times() (dc_build.py, released in DC 0.5.2): same rules, same record format, for any port.

  python fresh_mtimes.py --root <the folder release_files.txt lists, usually <release>/source> --listing <that folder>/release_files.txt
        --state <build out>/source_times.json
        [--clamp <kit folder>] [--track <kit>/deps] [--built-marker <build out>/build/build.ninja] [--dry-run]

The problem: a release zip dates every file at its commit's time in UTC, a zip has no timezone, and Explorer/7-Zip read it as
local time. Two failures follow, because ninja only compares times:
  - dated in the future (unzipped west of UTC within hours of the commit): build.ninja, regenerated, stays older than
    CMakeLists.txt forever ("manifest 'build.ninja' still dirty after 100 tries"). This holds for EVERY input of build.ninja,
    not only the source: CMake's own modules in the toolchain kit, the compiler's headers;
  - dated before the player's last build (an update unzipped over a game built after the commit): a changed file looks older
    than its object and is not compiled again.

What it does, once, before configure:
  --clamp DIR   every file under DIR dated in the future is set to now (a stat pass only; the toolchain's own times are kept).
  tracked files = the release's files (--listing: one path per line, relative to --root; key "source/<path>") plus every
                  file under each --track DIR (key "<dir name>/<path>"). The state file keeps each one's size, time and SHA-1
                  as the last run left them: a file whose content changed, or new to this release, is dated now; an unchanged
                  one gets its time back; nothing stays in the future. With no record and a build from before (--built-marker
                  exists; without the flag one is assumed) everything is dated now: built again, once. With no record and no
                  build from before, past times are kept (nothing to be older than).
  No --listing file (a git checkout: git dates the files it writes now): nothing is touched, nothing written.
  A wrong --root (the release folder instead of the folder the listing is relative to) would track nothing, silently: when more
  than half of the listed files are missing, settle() raises SettleError (the command exits 2) before touching anything.
It runs on the player's PC from the release zip: a port COPIES it into its own repo (tools/fresh_mtimes.py, so the zip carries it) and
calls it from its build script with the kit's Python; it cannot use D:\\Recomp_Tools.
Only file times and the state file are written; a file in use is never changed but its time. As a library:
settle(root, state_path, listing=..., clamp=(...), track=(...), built_marker=..., now_ns=None, dry_run=False) -> dict of counts."""
import argparse, hashlib, json, os, sys, time


class SettleError(Exception):
    pass


def sha1_file(path):
    h = hashlib.sha1()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def _utime(path, ns, dry_run):
    """Sets a file's time and returns the time the file system kept (NTFS rounds to 100 ns): the record must hold that value,
    or the next run would not recognise its own work and read every file again."""
    if dry_run:
        return ns
    os.utime(path, ns=(ns, ns))
    return os.stat(path).st_mtime_ns


def clamp_future(folder, now_ns, dry_run=False):
    n = 0
    for dirpath, _dirs, names in os.walk(folder):
        for name in names:
            p = os.path.join(dirpath, name)
            try:
                if os.stat(p).st_mtime_ns > now_ns:
                    _utime(p, now_ns, dry_run)
                    n += 1
            except OSError:
                pass
    return n


def settle(root, state_path, listing=None, clamp=(), track=(), built_marker=None, now_ns=None, dry_run=False):
    """Returns {'files', 'same', 'restored', 'dated_now', 'future', 'first_with_build', 'skipped_checkout'}. See the module doc."""
    c = {'files': 0, 'same': 0, 'restored': 0, 'dated_now': 0, 'future': 0, 'first_with_build': 0, 'skipped_checkout': 0}
    if listing and not os.path.isfile(listing):
        c['skipped_checkout'] = 1
        return c
    now = now_ns if now_ns is not None else time.time_ns()
    files = []
    if listing:
        with open(listing, encoding='utf-8') as f:
            files += [('source/' + l.strip(), os.path.join(root, *l.strip().split('/'))) for l in f if l.strip()]
        missing = sum(1 for _k, p in files if not os.path.exists(p))
        if files and missing * 2 > len(files):  # a wrong root would track nothing and fix nothing, silently
            raise SettleError('%d of the %d files in %s are missing under %s: --root is the folder the listing is relative to '
                              '(usually <release>/source), not the release folder' % (missing, len(files), listing, root))
    for folder in clamp:
        if os.path.isdir(folder):
            c['future'] += clamp_future(folder, now, dry_run)
    for folder in track:
        if os.path.isdir(folder):
            prefix = os.path.basename(os.path.normpath(folder)) + '/'
            for dirpath, dirs, names in os.walk(folder):
                dirs.sort()
                for name in sorted(names):
                    p = os.path.join(dirpath, name)
                    files.append((prefix + os.path.relpath(p, folder).replace('\\', '/'), p))
    try:
        with open(state_path, encoding='utf-8') as f:
            old = json.load(f)
        if not isinstance(old, dict):
            old = None
    except (OSError, ValueError):
        old = None
    built_before = os.path.isfile(built_marker) if built_marker else True
    record = {}
    for key, path in files:
        try:
            st = os.stat(path)
        except OSError:
            continue
        mtime = st.st_mtime_ns
        rec = old.get(key) if old else None
        if rec and rec[0] == st.st_size and rec[1] == mtime:
            digest, target = rec[2], mtime  # untouched since the last run
            c['same'] += 1
        else:
            digest = sha1_file(path)
            if rec and rec[2] == digest:
                target = rec[1]  # the same content: the time it had at the last run
                c['restored'] += 1
            elif rec or old is not None or built_before:
                target = now  # changed, new to this release, or unknown with a build from before
                c['dated_now'] += 1
                c['first_with_build'] += 1 if (old is None) else 0
            else:
                target = mtime  # a first build: nothing to be older than
        if target > now:
            target = now
            c['future'] += 1
        if target != mtime:
            mtime_kept = _utime(path, target, dry_run)
        else:
            mtime_kept = mtime
        record[key] = [st.st_size, mtime_kept, digest]
    c['files'] = len(record)
    if not dry_run:
        os.makedirs(os.path.dirname(os.path.abspath(state_path)), exist_ok=True)
        tmp = state_path + '.tmp'
        with open(tmp, 'w', encoding='utf-8') as f:
            json.dump(record, f, separators=(',', ':'))
        os.replace(tmp, state_path)
    return c


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', required=True, help='the folder the --listing paths are relative to (usually <release>/source), not the release folder')
    ap.add_argument('--listing', help="the release's file list (release_files.txt); absent file: a git checkout, left alone")
    ap.add_argument('--state', required=True, help='the record of each file (size, time, SHA-1), a file in the build folder')
    ap.add_argument('--clamp', action='append', default=[], metavar='DIR', help='folder whose future-dated files are set to now')
    ap.add_argument('--track', action='append', default=[], metavar='DIR', help='folder whose files get the same record as the release')
    ap.add_argument('--built-marker', metavar='FILE', help="a file that exists once a build was made (build/build.ninja)")
    ap.add_argument('--dry-run', action='store_true')
    a = ap.parse_args()
    try:
        c = settle(a.root, a.state, a.listing, a.clamp, a.track, a.built_marker, dry_run=a.dry_run)
    except SettleError as e:
        print('ERROR', e, file=sys.stderr)
        return 2
    if c['skipped_checkout']:
        print('no %s: a git checkout, left alone' % a.listing)
        return 0
    print('%s%d files: %d untouched, %d restored, %d dated now%s, %d were in the future' % (
        'DRY RUN: ' if a.dry_run else '', c['files'], c['same'], c['restored'], c['dated_now'],
        ' (no record, a build from before: everything is built again, once)' if c['first_with_build'] else '', c['future']))
    return 0


if __name__ == '__main__':
    sys.exit(main())
