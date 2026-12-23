"""Read a local user-owned Mode2/2352 PS1 BIN, no modifications, no image distribution."""

import argparse, struct
from pathlib import Path

SECTOR = 2352
SYNC = b"\x00" + b"\xff" * 10 + b"\x00"


def le32(b, off):
    return struct.unpack_from("<I", b, off)[0]


class Disc:
    def __init__(self, p):
        self.f = p.open("rb")
        self.n = p.stat().st_size // SECTOR
        if p.stat().st_size % SECTOR:
            raise ValueError("not a raw 2352 sector image")
        pvd = self.form1(16)
        if pvd[:7] != b"\x01CD001\x01":
            raise ValueError("missing ISO9660 primary volume descriptor")
        r = pvd[156:190]
        self.root = (le32(r, 2), le32(r, 10))

    def close(self):
        self.f.close()

    def raw(self, i):
        if not 0 <= i < self.n:
            raise ValueError("sector outside disc")
        self.f.seek(i * SECTOR)
        s = self.f.read(SECTOR)
        if len(s) != SECTOR or s[:12] != SYNC or s[15] != 2 or s[16:20] != s[20:24]:
            raise ValueError("invalid Mode2 sector")
        return s

    def form1(self, i):
        s = self.raw(i)
        if s[18] & 0x20:
            raise ValueError("expected mode2 form1")
        return s[24:2072]

    def read(self, sector, size):
        if not 0 < size <= self.n * 2048 or sector + (size + 2047) // 2048 > self.n:
            raise ValueError("bad ISO extent")
        return b"".join(self.form1(i) for i in range(sector, sector + (size + 2047) // 2048))[:size]

    def directory(self, extent):
        if extent[1] > 1024 * 1024:
            raise ValueError("directory exceeds limit")
        b = self.read(*extent)
        i = 0
        while i < len(b):
            n = b[i]
            if not n:
                i = (i // 2048 + 1) * 2048
                continue
            if n < 34 or i + n > len(b):
                raise ValueError("malformed ISO directory record")
            r = b[i : i + n]
            i += n
            name = r[33 : 33 + r[32]]
            if name in (b"\0", b"\1"):
                continue
            text = name.decode("ascii").split(";", 1)[0]
            if "/" in text or "\\" in text or text in (".", ".."):
                raise ValueError("bad ISO name")
            yield text, (le32(r, 2), le32(r, 10)), bool(r[25] & 2)

    def resolve(self, path):
        parts = path.split("/")
        if not parts or any(not p for p in parts):
            raise ValueError("use disc-relative file name")
        extent = self.root
        for idx, part in enumerate(parts):
            found = [r for r in self.directory(extent) if r[0] == part]
            if len(found) != 1:
                raise ValueError("missing or duplicate original ISO entry")
            _, extent, is_dir = found[0]
            if is_dir != (idx < len(parts) - 1):
                raise ValueError("expected file/directory")
        return extent

    def sector_iter(self, path):
        start, size = self.resolve(path)
        if size % 2048:
            raise ValueError("expected sector-aligned XA/STR")
        for i in range(start, start + size // 2048):
            yield self.raw(i)

    def xa(self, path, channel, out):
        if not 0 <= channel < 32:
            raise ValueError("invalid XA channel")
        n = 0
        for s in self.sector_iter(path):
            if s[16] == 1 and s[17] == channel and s[18] & 4:
                out.write(s)
                n += 1
        if not n:
            raise ValueError("no original audio sectors for channel")
        return n

    def list(self, extent=None, pre="", depth=0):
        if depth > 8:
            raise ValueError("directory depth limit")
        for n, x, d in self.directory(extent or self.root):
            if d:
                yield from self.list(x, pre + n + "/", depth + 1)
            else:
                yield pre + n, *x


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("disc", type=Path)
    p.add_argument("--entry")
    p.add_argument("--channel", type=int)
    p.add_argument("--raw", action="store_true")
    p.add_argument("--output", type=Path)
    a = p.parse_args()
    d = Disc(a.disc)
    try:
        if not a.entry:
            for r in d.list():
                print(*r)
        else:
            if not a.output:
                p.error("extract requires --output (new file)")
            try:
                with a.output.open("xb") as f:
                    if a.channel is not None:
                        print("XA sectors:", d.xa(a.entry, a.channel, f))
                    elif a.raw:
                        for s in d.sector_iter(a.entry):
                            f.write(s)
                    else:
                        f.write(d.read(*d.resolve(a.entry)))
            except Exception:
                raise
    finally:
        d.close()
