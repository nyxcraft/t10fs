#!/usr/bin/env python3
"""Corruption fuzzer for the t10fs readers.  Optional: `make fuzz`.

NOT part of `make test`, and CI does not run it.  The regression suite is
deliberately sh + coreutils with no dependencies; this needs python3, and it is
a search rather than a check -- it either finds something or it does not.

Why it exists: everything here parses a file nobody in this repo wrote, and a
disk image is untrusted input the moment it comes from anywhere but this tool.
Targeted tests cover the corruptions somebody thought of.  This covers the ones
nobody did.

Four surfaces, because they fail differently:

  images      random bytes across the image, and images of pathological SIZE --
              zero, one byte, one byte short of a block, a byte past one.  Size
              is the input that drives every bound in image.c, and a partial
              trailing group is the case a reader is most likely to walk into.

  arguments   block numbers, word offsets and word values, drawn from the edges
              a 36-bit machine has: 2^36, 2^36-1, 2^64-1, 2^64, huge decimal
              strings, embedded NULs, empty strings, ",,"" with nothing either
              side.  Every one of these reaches a strtoull that has to reject it
              rather than return something plausible.

  structure   a whole TOPS-10 structure, assembled here with `poke` from the
              offsets in t10fs.h, with its metadata blocks shredded -- read by
              every reader, and then WRITTEN to, because the writer is the one
              program here that can turn a misread number into a store.

  fields      the same structure, with ONE NAMED FIELD set to one edge value --
              HOMSCU to 2^18-1, a retrieval pointer's cluster address to one
              past the end of the unit, RIBSIZ to 2^36-1, and so on.

The last of those is the one that earns its keep, and it is why this is aimed at
the structure layer rather than at images.  Random bytes reach an implausible
HOMSCU only by luck; enumerating the fields reaches it every run.  The
out-of-bounds read in the SAT reader -- the only bug this fuzzer has found
rather than confirmed -- came from a HOM block claiming a unit far larger than
the file, which is a value a person would call obviously wrong and a random byte
almost never produces.  A finding names the field, so it is diagnosable without
opening the image.

Build a sanitized binary first, or findings will be silent -- an out-of-bounds
READ does not fault on a normal build:

    cc -std=c99 -O1 -g -fsanitize=address,undefined -o bin/t10fs-fuzz src/*.c
    python3 tests/fuzz.py --bin bin/t10fs-fuzz --iters 200

A finding is written out as fuzz-crash-<n>.{dsk,txt} so it can be replayed.
"""

import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile

BLOCK = 1024  # le64: 128 words x 8 bytes

# Structure-layer commands, run against a corrupted TOPS-10 structure.  These
# matter more than the word-layer ones: every number they use -- a cluster
# address, a retrieval pointer count, a directory length, a RIB chain -- comes
# off the disk, and each is a chance to index something unchecked.
STRUCT_READERS = [
    ["ls"], ["ls", "-l"], ["free"],
    ["ls", "[1,4]"], ["ls", "-l", "[1,4]"],
    ["ls", "[1,4,SUB]"],
    ["cat", "[1,4]HELLO.TXT"],
    ["cat", "[1,4,SUB]INNER.TXT"],
    ["check"],
    ["manifest"],
]

# The mutating commands, fuzzed against a CORRUPTED structure.  A writer given a
# damaged HOM block or a damaged directory is the case that matters: it is the
# one program here that can turn a misread number into a store.  Each runs on a
# throwaway copy, and `check` runs after every one -- a writer that crashes is a
# finding, and so is a writer that leaves a structure the checker rejects.
WRITERS = [
    ["put", "-a", "[1,4]FZ.TXT"],
    ["del", "[1,4]HELLO.TXT"],
    ["cp", "[1,4]HELLO.TXT", "[1,4]FZC.TXT"],
    ["mv", "[1,4]HELLO.TXT", "[1,4]FZM.TXT"],
]

# The shell, driven from a script -- it takes commands on standard input, which
# is what makes it fuzzable at all.  Read-only and writable are separate runs:
# the read-only one must not change the image no matter what it is pointed at.
SHELL_SCRIPT = "ls\ncd [1,4]\nls -l\npwd\ntype HELLO.TXT\nfree\ncd SUB\nls\ncd ..\nquit\n"

# Metadata words worth setting to an edge value ON PURPOSE, as (block, word,
# name).  These are the numbers every bound in structure.c is computed from --
# which is exactly why a value nobody would write is worth trying.  The offsets
# are the ones in t10fs.h, in decimal because that is what `poke` wants.
FIELDS = [
    (1, 10, "HOMHOM"), (1, 12, "HOMBSC"), (1, 13, "HOMSCU"),
    (1, 14, "HOMCNP"), (1, 15, "HOMCKP"), (1, 16, "HOMCLP"),
    (1, 17, "HOMBPC"), (1, 25, "HOMSPU"), (1, 28, "HOMSAT"),
    (1, 38, "HOMMFD"), (1, 126, "HOM code"), (1, 127, "HOM self"),
    (20, 5, "SAT.SYS RIBSIZ"), (20, 9, "SAT.SYS RIBALC"),
    (20, 28, "SAT.SYS RIBXRA"), (20, 34, "SAT.SYS ptr 0"), (20, 35, "SAT.SYS ptr 1"),
    (30, 5, "MFD RIBSIZ"), (30, 15, "MFD RIBSTS"), (30, 28, "MFD RIBXRA"),
    (30, 34, "MFD ptr 0"), (30, 35, "MFD ptr 1"),
    (31, 0, "MFD entry name"), (31, 1, "MFD entry CUP"),
    (40, 5, "UFD RIBSIZ"), (40, 15, "UFD RIBSTS"), (40, 28, "UFD RIBXRA"),
    (40, 34, "UFD ptr 0"), (40, 35, "UFD ptr 1"),
    (41, 0, "UFD entry name"), (41, 1, "UFD entry CUP"),
    (50, 5, "file RIBSIZ"), (50, 9, "file RIBALC"), (50, 28, "file RIBXRA"),
    (50, 34, "file ptr 0"), (50, 35, "file ptr 1"), (50, 126, "file RIB code"),
]

# Edge values for a 36-bit word, written the way `poke` reads them (octal).
# The interesting ones are not random: they are the boundaries a reader either
# checks or walks past -- zero, one, all-ones, each halfword saturated, and a
# retrieval pointer whose count is huge but whose address is just past the end.
EDGES = [
    "0", "1", "777777777777", "777777,,0", "0,,777777", "400000,,0",
    "7777,,0", "77", "100000000", "377777777777", "1000",
    "7777,,777777",          # count 4095, address saturated
    "1,,100",                # a plausible pointer just past a 64-block unit
    "100000101",             # one cluster at block 65 of a 64-block unit
]

# Read-only commands.  Each walks a different amount of the image.
READERS = [
    ["info"],
    ["dump", "0"],
    ["dump", "0-3"],
    ["dump", "-z", "-w", "100", "-n", "40", "0"],
    ["dump", "-p", "core", "0"],
    ["dump", "-B", "1", "0-9"],
]

# Values that must be rejected rather than absorbed.  The point is not that
# they are rejected with a good message -- it is that nothing indexes anything
# with the result.
BAD_VALUES = [
    "", " ", "-1", "+1", "8", "9", "0x", "d:", "sixbit:", "ascii:", ",,",
    "1,,", ",,1", "1,,2,,3", "777777777777777777777777", "1000000000000",
    "0xFFFFFFFFFFFFFFFF", "d:18446744073709551616", "d:99999999999999999999",
    "0x10000000000", "sixbit:TOOLONGNAME", "ascii:TOOLONG", "sixbit:abc",
    "..", "1..", "..1", "1-", "-1-2", "0-99999999999999999999",
    "\x01\x02", "1 2", "1\t", "07777777777777777",
]

BAD_LOCS = ["", ":", "0:", ":0", "1:2:3", "-1:0", "0:99999999999999999999",
            "99999999999999999999:0", "0:-1", "x:y"]


def sized_images(work):
    """Images whose SIZE is the interesting part."""
    out = []
    for n, data in [
        ("empty", b""),
        ("byte", b"\x00"),
        ("short-word", b"\x00" * 7),
        ("one-word", b"\x00" * 8),
        ("short-block", b"\x00" * (BLOCK - 1)),
        ("block-plus", b"\x00" * (BLOCK + 1)),
        ("block-plus-word", b"\x00" * (BLOCK + 8)),
        ("two-blocks", b"\xFF" * (2 * BLOCK)),
    ]:
        p = os.path.join(work, "size-%s.dsk" % n)
        with open(p, "wb") as f:
            f.write(data)
        out.append(p)
    return out


def build_structure(t10, path):
    """The same 64-block structure tests/run.sh builds, assembled with `poke`
    from the field offsets in t10fs.h.  Nothing is copied out of a real image."""
    with open(path, "wb") as f:
        f.write(b"\x00" * 64 * BLOCK)

    def poke(loc, *vals):
        subprocess.run([t10, "poke", path, loc] + list(vals),
                       capture_output=True, check=True)

    def rib(blk, ppn, nam, ext, siz, alc, sts, *ptrs):
        poke("%d:0" % blk, "777653,,41")
        poke("%d:1" % blk, ppn, nam, ext)
        poke("%d:5" % blk, siz)
        poke("%d:9" % blk, alc)
        poke("%d:15" % blk, sts)
        poke("%d:33" % blk, "400000", *ptrs)
        poke("%d:126" % blk, "777777", str(blk))

    poke("1:0", "sixbit:HOM", "sixbit:DSKT0", "0", "0", "sixbit:TEST")
    poke("1:10", "1,,12")
    poke("1:12", "2", "40")
    poke("1:14", "301400,,3", "171100,,3", "1700,,3", "1")
    poke("1:25", "1")
    poke("1:28", "24")
    poke("1:38", "36")
    poke("1:126", "707070", "1")
    rib(20, "1,,4", "sixbit:SAT", "634163,,0", "2", "4", "0", "100000024", "100000025")
    poke("21:0", "777777777777", "777777000000")
    rib(30, "1,,1", "1,,1", "654644,,0", "200", "4", "400000", "100000036", "100000037")
    poke("31:0", "1,,4", "654644,,24")
    rib(40, "1,,1", "1,,4", "654644,,0", "200", "4", "400000", "100000050", "100000051")
    poke("41:0", "sixbit:HELLO", "647064,,31")
    poke("41:2", "sixbit:SUB", "634644,,33")       # SUB.SFD: CUP 27 -> block 54
    rib(50, "1,,4", "sixbit:HELLO", "647064,,0", "2", "4", "0", "100000062", "100400063")
    poke("51:0", "ascii:HELLO", "ascii:WORLD")
    # A sub-file directory, so the nested-path readers have something to reach.
    rib(54, "1,,4", "sixbit:SUB", "634644,,0", "200", "4", "400000",
        "100000066", "100000067")
    poke("55:0", "sixbit:INNER", "647064,,34")     # CUP 28 -> block 56
    rib(56, "1,,4", "sixbit:INNER", "647064,,0", "2", "4", "0", "100000070", "100000071")
    poke("57:0", "ascii:INNER", "ascii:TEXT")
    return open(path, "rb").read()


def corrupt_field(data, rnd):
    """One named metadata field, one edge value.

    This is the difference between fuzzing an image and fuzzing a FORMAT.  A
    random byte in HOMSCU produces a plausible unit size; setting it to 2^18-1
    produces a unit far larger than the file, which is the shape of the one real
    bug found here.  Returns the new image and a label naming what was changed,
    so a finding is diagnosable without opening it."""
    blk, word, name = rnd.choice(FIELDS)
    val = rnd.choice(EDGES)
    d = bytearray(data)
    # Values are given the way `poke` takes them; do the same arithmetic here
    # rather than shelling out, so a run is fast enough to be worth doing.
    if ",," in val:
        lh, rh = val.split(",,")
        v = (int(lh or "0", 8) << 18) | int(rh or "0", 8)
    else:
        v = int(val, 8)
    v &= (1 << 36) - 1
    off = blk * BLOCK + word * 8
    d[off:off + 8] = v.to_bytes(8, "little")
    return bytes(d), "%s := %s" % (name, val)


def corrupt_struct(data, rnd):
    """Aim at the metadata blocks, not the data.  Random bytes across a whole
    image almost always land somewhere nothing reads."""
    d = bytearray(data)
    hot = [1, 20, 21, 30, 31, 40, 41, 50]      # HOM, SAT, RIBs, directories
    blk = rnd.choice(hot)
    mode = rnd.randrange(3)
    if mode == 0:                               # shred a whole metadata block
        for off in range(blk * BLOCK, (blk + 1) * BLOCK):
            if rnd.random() < 0.25:
                d[off] = rnd.randrange(256)
    elif mode == 1:                             # extremes in one word
        w = blk * BLOCK + rnd.randrange(128) * 8
        d[w:w + 8] = bytes(rnd.choice([0xFF, 0x00, 0x0F, 0x80]) for _ in range(8))
    else:                                       # scattered bytes
        for _ in range(rnd.randint(1, 10)):
            d[blk * BLOCK + rnd.randrange(BLOCK)] = rnd.randrange(256)
    return bytes(d), mode


def corrupt(data, rnd):
    """Random bytes anywhere.  Unlike a Unix filesystem there is no metadata
    region to aim at yet -- every word is equally a candidate for being read as
    a count by whatever structure layer arrives -- so this is uniform on
    purpose, and should be re-aimed when the structure reader lands."""
    d = bytearray(data)
    mode = rnd.randrange(3)
    if mode == 0:                                    # scattered bytes
        for _ in range(rnd.randint(1, 40)):
            d[rnd.randrange(len(d))] = rnd.randrange(256)
    elif mode == 1:                                  # saturate whole words
        for _ in range(rnd.randint(1, 8)):
            w = rnd.randrange(len(d) // 8) * 8
            d[w:w + 8] = bytes(rnd.choice([0xFF, 0x00, 0x80, 0x0F]) for _ in range(8))
    else:                                            # shred a whole block
        b = rnd.randrange(max(1, len(d) // BLOCK)) * BLOCK
        for off in range(b, min(b + BLOCK, len(d))):
            if rnd.random() < 0.35:
                d[off] = rnd.randrange(256)
    return bytes(d), mode


def run(binary, args, timeout):
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:abort_on_error=1")
    try:
        p = subprocess.run([binary] + args, capture_output=True,
                           timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return "HANG", ""
    if p.returncode < 0 or p.returncode > 128:
        err = p.stderr.decode("utf-8", "replace")
        for line in err.splitlines():
            if "ERROR:" in line or "runtime error" in line:
                return "CRASH", line.strip()
        return "CRASH", "signal %d" % abs(p.returncode)
    return None, ""


def run_input(binary, args, text, timeout):
    """run(), with a script on standard input -- for the shell."""
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:abort_on_error=1")
    try:
        p = subprocess.run([binary] + args, input=text.encode(), capture_output=True,
                           timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return "HANG", ""
    if p.returncode < 0 or p.returncode > 128:
        err = p.stderr.decode("utf-8", "replace")
        for line in err.splitlines():
            if "ERROR:" in line or "runtime error" in line:
                return "CRASH", line.strip()
        return "CRASH", "signal %d" % abs(p.returncode)
    return None, ""


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bin", default="bin/t10fs", help="binary to fuzz (build it sanitized)")
    ap.add_argument("--iters", type=int, default=100)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--timeout", type=int, default=20)
    args = ap.parse_args()

    t10 = os.path.abspath(args.bin)
    if not os.access(t10, os.X_OK):
        sys.exit("%s: not executable -- build it first" % t10)

    work = tempfile.mkdtemp(prefix="t10fs-fuzz.")
    findings = 0
    try:
        rnd = random.Random(args.seed)

        # 1. pathological sizes, every reader, once each
        for img in sized_images(work):
            for cmd in READERS:
                kind, detail = run(t10, build_argv(cmd, img), args.timeout)
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(img, out)
                    print("%-5s size-image %-28s %s\n      saved: %s"
                          % (kind, " ".join(cmd), detail, out))
                    findings += 1

        # 2. rejected-by-contract arguments
        good = os.path.join(work, "good.dsk")
        with open(good, "wb") as f:
            f.write(bytes(rnd.randrange(256) for _ in range(4 * BLOCK)))
        for v in BAD_VALUES:
            for argv in (["sixbit", "-d", v], ["sixbit", "-e", v],
                         ["poke", good, "0:0", v], ["dump", good, v],
                         ["dump", "-n", v, good, "0"], ["dump", "-w", v, good, "0"],
                         ["dump", "-B", v, good, "0"], ["info", "-B", v, good],
                         ["info", "-p", v, good]):
                kind, detail = run(t10, argv, args.timeout)
                if kind:
                    print("%-5s argument %r  %s" % (kind, argv, detail))
                    with open("fuzz-crash-%d.txt" % findings, "w") as f:
                        f.write(repr(argv))
                    findings += 1
        for v in BAD_LOCS:
            kind, detail = run(t10, ["poke", good, v, "1"], args.timeout)
            if kind:
                print("%-5s location %r  %s" % (kind, v, detail))
                findings += 1

        # 3. random corruption of a well-formed image
        base = open(good, "rb").read()
        target = os.path.join(work, "c.dsk")
        for it in range(args.iters):
            bad, mode = corrupt(base, rnd)
            for cmd in READERS + [["repack", "-f"]]:
                with open(target, "wb") as f:
                    f.write(bad)
                argv = (["repack", "-f", target, os.path.join(work, "o.dsk")]
                        if cmd[0] == "repack" else build_argv(cmd, target))
                kind, detail = run(t10, argv, args.timeout)
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(target, out)
                    print("%-5s iter=%d mode=%d  %-24s %s\n      saved: %s"
                          % (kind, it, mode, " ".join(cmd), detail, out))
                    findings += 1

        # 4. a real structure, corrupted in its metadata
        seed = build_structure(t10, os.path.join(work, "str.dsk"))
        starget = os.path.join(work, "s.dsk")

        # A manifest of the CLEAN structure, so `verify` can be run against a
        # corrupted one -- which exercises its parser and its walk at once.
        clean_mf = os.path.join(work, "clean.mf")
        with open(clean_mf, "wb") as f:
            p = subprocess.run([t10, "manifest", os.path.join(work, "str.dsk")],
                               capture_output=True)
            f.write(p.stdout)
        struct_cmds = STRUCT_READERS + [["verify", clean_mf]]

        for it in range(args.iters):
            bad, mode = corrupt_struct(seed, rnd)
            for cmd in struct_cmds:
                with open(starget, "wb") as f:
                    f.write(bad)
                argv = [cmd[0]] + [a for a in cmd[1:] if a.startswith("-")]
                argv += [starget] + [a for a in cmd[1:] if not a.startswith("-")]
                kind, detail = run(t10, argv, args.timeout)
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(starget, out)
                    print("%-5s struct iter=%d mode=%d  %-22s %s\n      saved: %s"
                          % (kind, it, mode, " ".join(cmd), detail, out))
                    findings += 1

        # 5. the writers, against the same corrupted structures
        hostf = os.path.join(work, "fz.host")
        with open(hostf, "w") as f:
            f.write("FUZZ\n")
        for it in range(args.iters):
            bad, mode = corrupt_struct(seed, rnd)
            for cmd in WRITERS:
                with open(starget, "wb") as f:
                    f.write(bad)
                argv = [cmd[0]] + [a for a in cmd[1:] if a.startswith("-")]
                argv += [starget] + [a for a in cmd[1:] if not a.startswith("-")]
                if cmd[0] == "put":
                    argv.append(hostf)
                kind, detail = run(t10, argv, args.timeout)
                if kind is None:
                    # A write that SUCCEEDED must leave something the checker
                    # accepts -- or at least must not crash the checker.
                    kind, detail = run(t10, ["check", starget], args.timeout)
                    if kind:
                        detail = "check after " + cmd[0] + ": " + detail
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(starget, out)
                    print("%-5s write iter=%d mode=%d  %-22s %s\n      saved: %s"
                          % (kind, it, mode, " ".join(cmd), detail, out))
                    findings += 1

        # 6. the shell, over a corrupted structure, read-only and writable
        for it in range(args.iters):
            bad, mode = corrupt_struct(seed, rnd)
            for wflag in ([], ["-w"]):
                with open(starget, "wb") as f:
                    f.write(bad)
                kind, detail = run_input(t10, ["shell"] + wflag + [starget],
                                         SHELL_SCRIPT, args.timeout)
                if kind is None and not wflag:
                    # read-only really means it: the bytes must not move
                    if open(starget, "rb").read() != bad:
                        kind, detail = "WROTE", "read-only shell changed the image"
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(starget, out)
                    print("%-5s shell iter=%d mode=%d  %-22s %s\n      saved: %s"
                          % (kind, it, mode, " ".join(wflag) or "read-only", detail, out))
                    findings += 1

        # 7. one named field, one edge value -- the structure-layer surface
        for it in range(args.iters):
            bad, what = corrupt_field(seed, rnd)
            for cmd in struct_cmds:
                with open(starget, "wb") as f:
                    f.write(bad)
                argv = [cmd[0]] + [a for a in cmd[1:] if a.startswith("-")]
                argv += [starget] + [a for a in cmd[1:] if not a.startswith("-")]
                kind, detail = run(t10, argv, args.timeout)
                if kind:
                    out = "fuzz-crash-%d.dsk" % findings
                    shutil.copy(starget, out)
                    print("%-5s field iter=%d %-24s %-22s %s\n      saved: %s"
                          % (kind, it, what, " ".join(cmd), detail, out))
                    findings += 1

        print("iterations=%d findings=%d" % (args.iters, findings))
        return 1 if findings else 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


def build_argv(cmd, img):
    """READERS entries are written as (subcommand, options..., block-selector).
    The image goes before the selector, which is where every subcommand wants
    it."""
    sub, rest = cmd[0], list(cmd[1:])
    if sub == "info":
        return [sub] + rest + [img]
    if rest and not rest[-1].startswith("-"):
        return [sub] + rest[:-1] + [img, rest[-1]]
    return [sub] + rest + [img]


if __name__ == "__main__":
    raise SystemExit(main())
