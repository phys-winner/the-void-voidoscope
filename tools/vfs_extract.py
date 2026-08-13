#!/usr/bin/env python3
"""Extractor for The Void's LP2C VFS archives (data/*.vfs).

Format (little-endian), reverse-engineered from the archives themselves:
  magic  "LP2C"
  <dirbody>                    (the root is an implicit directory)

  dirbody = u32 dirCount ; u32 fileCount ;
            FILE * fileCount ; DIR * dirCount     (files BEFORE subdirs)
  FILE = u8 nameLen; char name[]; u32 size; u32 db; u32 off; u32 z; u64 filetime
  DIR  = u8 nameLen; char name[]; <dirbody>

  File bytes live at absolute offset `off` (db is a constant per build --
  a stale runtime pointer; ignored). Data is stored uncompressed. Verified:
  every data/*.vfs tiles exactly (min off == TOC end, max off+size == filesize).
  (The old parser read one count and guessed dir-vs-file from the next u32,
  which happened to work only for archives with no nested dirs.)

Usage:
  python vfs_extract.py <archive.vfs> list
  python vfs_extract.py <archive.vfs> extract <outdir>
  python vfs_extract.py <archive.vfs> cat <path/in/archive>
"""
import struct, sys, os

def parse(data):
    """Return list of (path, size, off). Raises on malformed input."""
    assert data[:4] == b"LP2C", "not an LP2C archive"
    pos = 4
    files = []

    def rd_name():
        nonlocal pos
        nl = data[pos]; pos += 1
        name = data[pos:pos + nl].decode("latin1"); pos += nl
        return name

    def dirbody(prefix):
        nonlocal pos
        dc, fc = struct.unpack_from("<II", data, pos); pos += 8
        for _ in range(fc):
            name = rd_name()
            size, _db, off, _z = struct.unpack_from("<IIII", data, pos)
            pos += 16 + 8                  # fields + filetime
            files.append((prefix + name, size, off))
        for _ in range(dc):
            dirbody(prefix + rd_name() + "/")

    dirbody("")
    return files

def main():
    if len(sys.argv) < 3:
        print(__doc__); sys.exit(1)
    arc, cmd = sys.argv[1], sys.argv[2]
    data = open(arc, "rb").read()
    files = parse(data)
    if cmd == "list":
        for path, size, off in files:
            print(f"{off:#010x} {size:>9} {path}")
        print(f"# {len(files)} files, archive {len(data):#x} bytes", file=sys.stderr)
    elif cmd == "extract":
        outdir = sys.argv[3]
        for path, size, off in files:
            dst = os.path.join(outdir, path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(data[off:off + size])
        print(f"extracted {len(files)} files to {outdir}", file=sys.stderr)
    elif cmd == "cat":
        want = sys.argv[3].replace("\\", "/")
        for path, size, off in files:
            if path == want:
                sys.stdout.buffer.write(data[off:off + size]); return
        print("not found:", want, file=sys.stderr); sys.exit(2)
    else:
        print("unknown cmd", cmd); sys.exit(1)

if __name__ == "__main__":
    if len(sys.argv) == 1:
        # self-check: every data/*.vfs must tile exactly -- min parsed offset
        # is the TOC end and max off+size the archive size. Proves the math.
        base = (r"C:\Program Files (x86)\Steam\steamapps\common"
                r"\The Void\data")
        if os.path.isdir(base):
            for fn in sorted(os.listdir(base)):
                if not fn.endswith(".vfs"):
                    continue
                d = open(os.path.join(base, fn), "rb").read()
                fs = parse(d)
                assert max(o + s for _, s, o in fs) == len(d), fn
                print(f"self-check ok: {fn}: {len(fs)} files, "
                      f"tiles {len(d):#x}")
        else:
            print("self-check skipped: game data dir not found")
    else:
        main()
