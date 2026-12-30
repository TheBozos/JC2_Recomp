#!/usr/bin/env python3
"""check_recomplauncher.py <folder> <a file that is no disc>: a Linux release's folder as RecompLauncher installs it.

Its prepare step (recomplauncher.json) must start there with the release's own Python and compiler, without the system's,
and refuse the file: "not a disc image", not "the build needs gcc". The release workflow runs it on the unpacked AppImage.
"""
import json
import os
import subprocess
import sys


def main():
    folder, not_a_disc = (os.path.abspath(p) for p in sys.argv[1:3])
    with open(os.path.join(folder, 'recomplauncher.json'), encoding='utf-8') as f:
        prepare = json.load(f)['prepare']
    program = next((p for p in prepare['program'] if os.path.isfile(os.path.join(folder, p)) and not p.endswith('.exe')), None)
    if not program:
        sys.exit('none of %s is in %s' % (prepare['program'], folder))
    args = [a.replace('{install}', folder).replace('{input:game}', not_a_disc) for a in prepare['args']]
    # Only what a system without a compiler has: sh and coreutils, through links in a folder of their own.
    tools = os.path.join(folder, '.check-bin')
    os.mkdir(tools)
    for name in ('sh', 'dirname', 'env'):
        os.symlink('/bin/' + name, os.path.join(tools, name))
    r = subprocess.run([os.path.join(folder, program)] + args, cwd=os.path.dirname(os.path.join(folder, program)),
                       env={'PATH': tools, 'HOME': folder}, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       encoding='utf-8', errors='replace')
    for name in os.listdir(tools):
        os.remove(os.path.join(tools, name))
    os.rmdir(tools)
    print(r.stdout)
    if r.returncode == 0 or 'the build needs' in r.stdout or 'is not an ISO9660 disc image' not in r.stdout:
        sys.exit('the prepare step (%s) did not get as far as the disc' % program)
    print('recomplauncher.json: %s runs and reads the disc' % program)


if __name__ == '__main__':
    main()
