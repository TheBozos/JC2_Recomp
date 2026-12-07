"""Disc patches (fan mods such as the Japanese artwork restoration) applied to a copy of the player's disc image.

The game reads its data from the disc image while it runs (<game>/disc.iso), so a patch that changes only data (card
pictures, models, text in data files) needs no rebuild: tools/jc2_build.py's stage step copies the disc to
<game>/disc_patched.iso, applies the patches to the copy in order and the game plays the copy. The player's own image
is never written (disc.iso is often a hard link to it). A patch that changes what the build compiles or reads (the
executable, the code overlays, the IOP modules) is refused: the port is built from the original code.

Formats: PPF 1.0, 2.0 and 3.0 (PPF-O-Matic, PPF Studio). A PPF made for a .bin (2352-byte sectors) does not fit the
2048-byte-sector image: its changes land outside the disc's files or past its end, and the check says so.

  python tools/jc2_patch.py PATCH.ppf DISC.iso            describe the patch and check it against the disc
  python tools/jc2_patch.py PATCH.ppf DISC.iso --apply OUT copy DISC to OUT and apply it
"""
import bisect, os, struct, sys


class PatchError(Exception):
    pass


PPF_DIZ_END = b'@END_FILE_ID.DIZ'
PPF_DIZ_BEGIN = b'@BEGIN_FILE_ID.DIZ'


class Patch:
    """A parsed patch: name, its format, its description, and its records (image offset, bytes)."""

    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        try:
            with open(path, 'rb') as f:
                data = f.read()
        except OSError as e:
            raise PatchError('%s: %s' % (self.name, e.strerror or e))
        self.records = []
        self.check_block = None  # (image offset, 1024 bytes) a PPF 2/3 checks against the image
        self.image_size = None   # PPF 2's recorded image size
        if data[:3] == b'PPF':
            self._ppf(data)
        elif data[:5] == b'PATCH':
            raise PatchError('%s is an IPS patch: not supported (IPS cannot address a whole disc image)' % self.name)
        elif data[:4] == b'\xd6\xc3\xc4\x00':
            raise PatchError('%s is an xdelta (VCDIFF) patch: not supported yet; a PPF version of the patch works'
                             % self.name)
        elif data[:4] == b'BPS1':
            raise PatchError('%s is a BPS patch: not supported yet' % self.name)
        else:
            raise PatchError('%s is not a patch this port reads (PPF 1.0, 2.0 or 3.0)' % self.name)
        if not self.records:
            raise PatchError('%s changes nothing' % self.name)

    def _ppf(self, data):
        version = data[3:5]
        self.description = data[6:56].decode('latin-1').strip(' \0')
        end = len(data)
        # FILE_ID.DIZ at the end: "@BEGIN_FILE_ID.DIZ" text "@END_FILE_ID.DIZ" and its length (2 bytes in PPF 3.0,
        # 4 in PPF 2.0).
        for tail in (2, 4):
            if len(data) >= len(PPF_DIZ_END) + tail and data[-(len(PPF_DIZ_END) + tail):-tail] == PPF_DIZ_END:
                begin = data.rfind(PPF_DIZ_BEGIN)
                if begin > 0:
                    end = begin
                break
        if version == b'10':
            self.format, pos, wide, undo = 'PPF 1.0', 56, False, False
        elif version == b'20':
            self.format = 'PPF 2.0'
            self.image_size = struct.unpack_from('<I', data, 56)[0]
            self.check_block = (0x9320, data[60:1084])
            pos, wide, undo = 1084, False, False
        elif version == b'30':
            self.format = 'PPF 3.0'
            image_type, block_check, undo = data[56], data[57], bool(data[58])
            pos, wide = 60, True
            if block_check:
                self.check_block = (0x80A0 if image_type == 1 else 0x9320, data[60:1084])
                pos = 1084
        else:
            raise PatchError('%s: unknown PPF version %r' % (self.name, version))
        size = 9 if wide else 5
        while pos < end:
            if pos + size > end:
                raise PatchError('%s is cut short (a record at byte %d)' % (self.name, pos))
            offset = struct.unpack_from('<Q' if wide else '<I', data, pos)[0]
            n = data[pos + size - 1]
            pos += size
            if pos + n > end:
                raise PatchError('%s is cut short (a record at byte %d)' % (self.name, pos))
            self.records.append((offset, data[pos:pos + n]))
            pos += n * (2 if undo else 1)

    def span(self):
        return min(o for o, _ in self.records), max(o + len(b) for o, b in self.records)

    def changed_bytes(self):
        return sum(len(b) for _, b in self.records)


def disc_files(image):
    """(start byte, size, path) of each file of an ISO 9660 image, by start."""
    f = open(image, 'rb')
    try:
        def sectors(lba, count):
            f.seek(lba * 2048)
            return f.read(count * 2048)
        pvd = sectors(16, 1)
        if pvd[1:6] != b'CD001':
            raise PatchError('%s is not a 2048-byte-sector ISO 9660 image' % os.path.basename(image))
        out = []

        def walk(lba, size, prefix, depth):
            if depth > 16:
                return
            data = sectors(lba, (size + 2047) // 2048)
            at = 0
            while at < len(data):
                length = data[at]
                if length == 0:
                    at = (at // 2048 + 1) * 2048
                    continue
                rec = data[at:at + length]
                extent, = struct.unpack_from('<I', rec, 2)
                bytes_, = struct.unpack_from('<I', rec, 10)
                name = rec[33:33 + rec[32]]
                if name not in (b'\0', b'\1'):
                    path = prefix + name.decode('latin-1').split(';')[0]
                    if rec[25] & 2:
                        walk(extent, bytes_, path + '/', depth + 1)
                    else:
                        out.append((extent * 2048, bytes_, path))
                at += length
        root_lba, = struct.unpack_from('<I', pvd, 158)
        root_size, = struct.unpack_from('<I', pvd, 166)
        walk(root_lba, root_size, '', 0)
        return sorted(out)
    finally:
        f.close()


def check(patches, image, protected):
    """Raises PatchError unless every patch fits this image and leaves the protected files (the build's inputs:
    `protected(path)` is true for them) alone. Returns, per patch, the disc files it changes {path: bytes}."""
    files = disc_files(image)
    size = os.path.getsize(image)
    starts = [s for s, _, _ in files]

    report = []
    with open(image, 'rb') as f:
        for p in patches:
            if p.check_block:
                at, want = p.check_block
                f.seek(at)
                if f.read(len(want)) != want:
                    raise PatchError('%s was made for another copy of the disc (its check block differs from %s)'
                                     % (p.name, os.path.basename(image)))
            lo, hi = p.span()
            if hi > size:
                raise PatchError('%s writes past the end of the disc image (%.0f MB, the image is %.0f MB): it was '
                                 'made for another dump, probably a .bin. Use the patch made for the .iso.'
                                 % (p.name, hi / 1e6, size / 1e6))
            touched = {}
            outside = 0
            for offset, data in p.records:
                i = bisect.bisect_right(starts, offset) - 1
                if i >= 0 and offset < files[i][0] + max(files[i][1], 1):
                    touched[files[i][2]] = touched.get(files[i][2], 0) + len(data)
                else:
                    outside += len(data)
            code = sorted(path for path in touched if protected(path))
            if code:
                raise PatchError('%s changes %s: the game\'s code, which this port compiles from the original disc. '
                                 'Only patches that change the game\'s data (pictures, models, text in data files) '
                                 'work.' % (p.name, ', '.join(code)))
            if outside and outside * 10 > p.changed_bytes():
                raise PatchError('%s does not fit this disc image: most of its changes fall outside the disc\'s files '
                                 '(made for another dump, a .bin, or another region?)' % p.name)
            report.append(touched)
    return report


def apply(patches, image, out, progress=None):
    """Copies image to out (through out.part) and applies the patches in order."""
    tmp = out + '.part'
    if os.path.exists(tmp):
        os.remove(tmp)
    total = os.path.getsize(image)
    with open(image, 'rb') as src, open(tmp, 'wb') as dst:
        done = 0
        while True:
            chunk = src.read(16 << 20)
            if not chunk:
                break
            dst.write(chunk)
            done += len(chunk)
            if progress:
                progress(done * 90 // total)
    with open(tmp, 'r+b') as dst:
        for i, p in enumerate(patches):
            # Records that follow each other on the disc are written as one (a PPF holds at most 255 bytes a record).
            run_at, run_end, run = None, None, []
            for offset, data in p.records:
                if offset == run_end and len(run) < 4096:
                    run.append(data)
                    run_end += len(data)
                    continue
                if run:
                    dst.seek(run_at)
                    dst.write(b''.join(run))
                run_at, run_end, run = offset, offset + len(data), [data]
            if run:
                dst.seek(run_at)
                dst.write(b''.join(run))
            if progress:
                progress(90 + (i + 1) * 10 // len(patches))
    os.replace(tmp, out)


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('patch')
    ap.add_argument('disc')
    ap.add_argument('--apply', metavar='OUT')
    a = ap.parse_args()
    try:
        p = Patch(a.patch)
        touched = check([p], a.disc, lambda path: False)[0]
        print('%s: %s, %d changes, %.1f MB' % (p.name, p.format, len(p.records), p.changed_bytes() / 1e6))
        for path, n in sorted(touched.items()):
            print('  %s: %.1f MB' % (path, n / 1e6))
        if a.apply:
            apply([p], a.disc, a.apply)
            print('written', a.apply)
    except PatchError as e:
        sys.exit('ERROR %s' % e)


if __name__ == '__main__':
    main()
