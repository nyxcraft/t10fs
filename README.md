# t10fs

Host tools for the **TOPS-10 disk file structure** — the filesystem a PDP-10
ran, read on a machine that has never heard of a 36-bit word.

> **Status: all 8 phases done.** The word layer is proven byte-for-byte against
> three real structures, the reader lists and extracts, `check` is an independent
> checker that shares no code with it, and `write.c` is the one path that
> mutates. `mkfs` builds a structure from nothing that TOPS-10 boots to a command
> prompt, and `make prove` hands that structure to DSKRAT — DEC's own file-system
> checker — and to the monitor's own allocator. Every field offset is transcribed
> from the TOPS-10 7.04 monitor source with a citation
> ([sources](docs/sources.md)). See [the roadmap](docs/roadmap.md),
> [validation](docs/validation.md) and [PLAN.md](PLAN.md).

```console
$ t10fs info t10.dsk
file          t10.dsk
size          315187200 bytes
packing       le64 (confirmed) -- one word per 64-bit little-endian container (SIMH disk images)
word          36 bits, 1 word per 8 bytes
block         128 words = 1024 bytes
blocks        307800
words         39398400
block 1 word 0  505755000000 = SIXBIT |HOM   |  (looks like a TOPS-10 HOM block -- a hint, not a verdict)

$ t10fs dump t10.dsk 1
block 1 of t10.dsk (le64, 128 words)
    0  505755000000  505755,,000000  |HOM   |  |Q>h..|
    1  446353422000  446353,,422000  |DSKB0 |  |IN\$.|
      *  (zero words)
    4  446353420000  446353,,420000  |DSKB  |  |IN\ .|
```

## Why a separate project

TOPS-10 and TOPS-20 are different filesystems, not dialects of one, and neither
is a Unix filesystem. Three differences run deep enough that they shape the
architecture rather than fitting inside it:

- **A word is 36 bits and does not tile onto bytes.** The bottom layer is
  therefore *word packing*, not byte order — a bigger abstraction than a
  byte-addressed filesystem needs, and the first thing built.
- **Free space is a bitmap (the SAT), not a chained free list.** Freeing a block
  does not overwrite it with chain data, so recovering deleted files is
  genuinely feasible here rather than nearly impossible.
- **Directories are a two-level PPN scheme**, `[p,pn]` plus a name with bounded
  sub-directory nesting, not a general tree walked by `namei`.

## Commands

| command | what it does |
|---|---|
| `t10fs info` | describe an image at the word layer: size, packing, blocks, words |
| `t10fs dump` | print blocks as 36-bit words — octal, halfwords, SIXBIT, 7-bit ASCII |
| `t10fs packings` | the word packings, and how well each one is established |
| `t10fs repack` | rewrite an image word for word in another packing |
| `t10fs sixbit` | encode and decode SIXBIT / 7-bit ASCII, with no image involved |
| `t10fs poke` | write words into an image — word level, destructive, structure-blind |
| `t10fs ls` | list the MFD, or a directory: `ls img '[1,4]'` or `'[10,7,MON]'` |
| `t10fs cat` | print a file as text |
| `t10fs get` | copy a file out to the host |
| `t10fs free` | storage allocation summary, from the SAT |
| `t10fs check` | check a structure — shares no code with the reader |
| `t10fs manifest` | fingerprint a structure: one line per file, with a checksum |
| `t10fs verify` | diff a structure against a manifest |
| `t10fs put` | write a host file into a directory — **destructive** |
| `t10fs del` | remove a file from a directory — `rm` is the same command — **destructive** |
| `t10fs cp` | copy a file within the structure — **destructive** |
| `t10fs mv` | rename a file, or move it between directories — **destructive** |
| `t10fs mkdir` | make a UFD or an SFD — **destructive** |
| `t10fs mkfs` | create a file structure — TOPS-10 calls it REFRESH — **destructive** |
| `t10fs mkboot` | copy a boot chain into a structure so SIMH will start it — **destructive** |
| `t10fs shell` | interactive explorer — read-only unless `-w` |
| `t10fs tape` | SIMH `.tap` record framing — the container, not the archive |
| `t10fs saveset` | list or extract a DEC BACKUP save set |
| `t10fs save` | write a BACKUP save set onto a `.tap` image |
| `t10fs cksum` | the folded checksum a retrieval pointer carries |

Directories nest: `[p,pn]` is a user file directory and `[p,pn,SUB,DEEPER]` is a
sub-file directory under it, up to the monitor's own limit of five. On the
reference structure that is 138 SFDs holding **1,524 files** — nearly twice again
what the top-level directories hold.

A structure may span several units, each a separate file. Give the extra ones
with `-u`, in any order — every unit's HOM block says which logical unit it is:

```console
$ t10fs ls -p dbd9 -u DSKB1.dsk DSKB0.dsk '[1,4]'
```

Run any of them with no arguments for its own usage.

### Manifest / verify

```console
$ t10fs manifest [-p packing] [-B words] [-u unit]... image [[p,pn,sfd...]]
$ t10fs verify   [-p packing] [-B words] [-u unit]... image manifest
```

`manifest` prints one line per directory and file — type, length in words,
blocks allocated, a checksum of the contents, and the name in the same
`[p,pn,sfd]NAME.EXT` syntax the other commands parse:

```
# t10fs manifest 1
# structure DSKB, 1 unit, 307800 blocks per unit, 128 words per block
# type words blocks cksum path
d 128 40 - [1,1]
f 1843 20 cd593d86 [1,2]1.FOR
f 1024 20 3b7f0e51 [10,7,MON]COMMOD.MAC
```

`verify` walks a second structure and reports what differs — `!` changed, `+`
only in the image, `-` only in the manifest — and exits non-zero if anything
did. It compares type and length and checksum; it deliberately does **not**
compare the block count, because how many blocks a file occupies is a property
of the pack's geometry rather than of the file.

Lines come out sorted by path, so two manifests can be compared with plain
`diff` — which is the useful thing after letting a monitor run against a copy of
a structure and asking what it touched.

### Writing

```console
$ t10fs put [-p packing] [-P packing] [-B words] [-u unit]... [-a] \
            image [p,pn]NAME.EXT hostfile
$ t10fs del [-p packing] [-B words] [-u unit]... image [p,pn]NAME.EXT
```

**These change the image. Work on a copy.** `t10fs` will refuse to open an image
for writing that another process already has open — writing to a pack an emulator
has attached corrupts it, and SIMH takes no lock, so the only available signal is
that somebody else holds the file. Compared by device and inode, overridable with
`T10FS_IGNORE_INUSE=1`, and reading is never blocked.

Every store goes through
`src/write.c`, which is the only code in the project that writes to a structure;
`poke` is not an exception, because it writes *words* and knows nothing about
files.

`put` writes a file with a primary and a redundant RIB, as the monitor does,
allocates from the SAT with the RIB on a super-cluster boundary — a directory
entry is a compressed file pointer, which is a super-cluster index, so a RIB
anywhere else cannot be named — and computes each retrieval pointer's checksum.
`del` frees the clusters and clears the entry; it does **not** overwrite the
blocks, so the traces a later scavenger would want survive.

All three of those limits are gone: a file straddles units when it has to, is
broken into extents when the free space is fragmented, and chains up to eight
RIBs to describe them. Structures, UFDs and SFDs are created — by `mkfs` and
`mkdir`.

A directory grows too, one cluster at a time, so a UFD is not capped at the 512
entries its first cluster holds. TOPS-10 grades that one: `make prove` fills a
directory past its slack, then has the monitor read an entry out of the block the
growth added, create a file in it, and — in a second directory left exactly full —
extend one itself, so DEC's software and this writer each have to accept the
other's work.

What it still will not do, refusing by name rather than half-doing it: describe a
file that needs more than 616 extents, and grow a directory whose RIB already
chains. Both refuse with the number they refused at, and a refusal leaves the
structure exactly as it was — the directory entry is written last, so a file that
failed partway through never existed.

### The shell

```console
$ t10fs shell [-p packing] [-B words] [-u unit]... [-w] image
DSKB, 1 unit.  `help` lists the commands.
[1,1]> cd [10,7,MON]
[10,7,MON]> ls -l COMMOD.MAC
COMMOD.MAC      25182 words     200 blocks      RIB 10350
[10,7,MON]> quit
```

`cd`, `ls`, `pwd`, `type`, `free`, and — with `-w` — `rm` and `mv`. It reads
commands from standard input, so it scripts, which is also what makes it
testable. **Read-only unless `-w`**: an explorer is what you point at a
structure you do not trust.

### Tapes

```console
$ t10fs tape ~/tops10-in-a-box/bk.tap
6 records, 1 tape mark, 16320 bytes of data
record length 2720 = 544 core words
```

The **container** layer: SIMH `.tap` framing, with the leading and trailing
lengths checked against each other. The default packing is `core`, five frames
per word, because that is the magtape convention and `le64` is a disk-image
container.

The **archive** layer over it is `t10fs saveset`, which reads DEC BACKUP save
sets — the same line `image.c` and `structure.c` draw on the disk side:

```console
$ t10fs saveset bk.tap
DSK:[1,2]COMMON.EMP                           548 words
DSK:[1,2]LOCAL.MAC                            935 words
2 files in 1 save set
$ t10fs saveset -x out bk.tap        # or -a for the 7-bit ASCII reading
```

`t10fs save` writes one, from files on a structure:

```console
$ t10fs save t10.dsk out.tap '[1,2]COMMON.EMP' '[1,2]LOCAL.MAC'
```

Everything both commands know comes from [`src/backup.h`](src/backup.h), a
transcription of the format specification BACKUP carries in its own source —
which is on the reference structure, and was read off it with this project's own
reader. Record for record, a tape `t10fs` writes matches one another implementation wrote (`bk.tap`, whose header says `LINUX`): the
whole `O$NAME` block word-for-word, `G$SIZ` and `G$LND` exactly, and the only
differences are the ones that should differ — we compute checksums where the
sample tape sets `GF$NCH` to say it has none.

### Common options

`-p <packing>` selects the word packing (default `le64`, which is what SIMH disk
images use). `-B <words>` sets the words per block (default 128). A word value
on the command line is **octal by default** — this is a PDP-10 — with `0x` for
hex, `d:` for decimal, `lh,,rh` for the two 18-bit halves, and `sixbit:NAME` or
`ascii:HELLO` for text.

## Build

```console
$ make                  # bin/t10fs, no dependencies beyond C99 + POSIX
$ make test             # the regression suite (sh + coreutils)
$ make test-san         # the same suite under ASan + UBSan
$ sh tests/mutants.sh   # break the code on purpose; every mutant must be killed
$ make fuzz             # optional corruption fuzzer (needs python3)
```

## What is proven, and what is only claimed

This project's whole discipline is keeping those two apart.

**Proven.** Every one of the 39,398,400 words of a real 300 MB RP06 structure
decodes and re-encodes byte-for-byte identically, and survives a round trip
through a packing with a different stride:

```console
$ make oracle IMAGE=~/tops10-in-a-box/t10.dsk
IDENTICAL: the word layer round-trips the real structure
IDENTICAL: cross-packing round trip
```

That is a stronger result than it looks: because `put()` masks to 36 bits, byte
identity over the whole image also proves that nothing anywhere in it sets the
28 bits outside the word.

**Measured, not assumed.** Words are 36 bits, stored one per 8-byte
little-endian container; a block is 128 words; the HOM block is at block 1 with
a duplicate at block 10; names are SIXBIT. See
[docs/on-disk-format.md](docs/on-disk-format.md), which lists the evidence for
each.

**Sourced, and checked against the artifact.** Every field offset in
[`src/t10fs.h`](src/t10fs.h) is transcribed from `COMMOD.MAC` of the TOPS-10 7.04
monitor, in octal as the source writes it, with the monitor's own symbol named
and a marker saying whether the field has actually been seen decoding correctly
on a real structure. See [docs/sources.md](docs/sources.md).

Some of those checks are arithmetic rather than eyeball: `HOMSCU`×`HOMBSC` =
307,800, the image's exact block count; `HOMHOM` predicts the HOM copies at
blocks 1 and 10, where a full scan finds them; and the HOM block's own pointers
lead to blocks that decode as the RIBs for `SAT.SYS` and `[1,1].UFD`.

**Read on six independent packs, from three sources, in two container packings.**
Three SIMH `le64` images from two TOPS-10 builds, and three KLH10 `dbd9` images
from a third party — including one, `tsu`, written by one emulator and stored in
another's packing, which reads end to end. The remaining two are a real two-unit
structure, and they found two bugs rather than passing quietly; both are written
up in [validation](docs/validation.md).

**One artifact was manufactured.** Multi-RIB files exist nowhere in six sample
structures, so the SAT of a copy was rewritten to leave only isolated free
clusters and TOPS-10 was booted under SIMH to write one. It decoded correctly —
and exposed a bug every sample had hidden: TOPS-10 writes a *redundant copy* of
every RIB out of the file's own blocks. See [validation](docs/validation.md).

**Checked independently.** `t10fs check` walks the structure without using the
reader's code at all, so a clean check is evidence rather than the reader
agreeing with itself. All six samples pass; on three the files account for every
cluster the SAT calls in use. It found two bugs in itself and one in the test
fixture on its first run against a real disk.

That independence has a limit worth stating: both readers derive the SAT
geometry from the same monitor routine, and both inherited the same missing
bound from it — a bug the corruption fuzzer found, not the second
implementation. A second reading catches a wrong reading; it cannot catch what
the source never says.

**And checked against TOPS-10's own checker.** `DSKRAT` is on the reference
structure; run under the monitor, it agrees with `t10fs check` on a clean copy —
and on a deliberately damaged one it names the same two files, the same clusters
and the same blocks, with the same counts in all three of its categories. Two
checkers with nothing in common but the disk. See
[validation](docs/validation.md#level-2--tops-10s-own-checker-agrees).

**Fingerprinted, and the fingerprint is of the filesystem rather than the file.**
`t10fs manifest` records every file's name, length and content checksum; `verify`
diffs a structure against one. The checksum is over 36-bit **words**, not bytes,
because `repack` rewrites every byte of an image and no word of it — so a
manifest taken from an `le64` image verifies clean against the same structure in
`dbd9` or `core`, and `make oracle` proves that over all 3,312 files and
directories of the reference pack. One changed word anywhere in 300 MB is
reported, by name:

```console
$ t10fs verify t10.dsk ref.mf
! [10,7,SPEAR]SPRRET.EXE (contents differ)
1 difference
```

**Written, and checked by something that shares no code with the writer.**
`t10fs put` and `t10fs del` go through one mutation path, and every mutating
flow in the suite ends with `t10fs check` clean — which means something, because
`cmd_check.c` re-derives the format from `t10fs.h` and calls neither the reader
nor the writer.

**The retrieval pointer checksum, settled.** For four phases nothing here
verified it: `COMMOD.MAC` describes a checksum without saying how it is
computed, and guessing was refused. `FILIO.MAC`'s `CHKST1` turns out to compute
a *folded* checksum whose width is the size field of the structure's own
`HOMCKP`, over the first **data** word a pointer covers. Transcribed and then
measured: **666 of 666 retrieval pointers on the reference pack agree**, once
the 160 files carrying the monitor's own `RIPABC` "always bad checksum" bit are
excluded. `check` now verifies it — which is what holds the writer to the format
rather than to its own opinion.

**And TOPS-10 itself reads what it writes.** `make interop` writes a file with
`t10fs put`, boots the monitor on a copy of the structure under SIMH, and asks
it: `TYPE` prints the file, `DIRECT` lists it, `COPY` makes the monitor's own
copy of it — which means walking our RIB, our retrieval pointers and our
checksums — and `DSKRAT`, TOPS-10's own checker, finds nothing wrong with the
structure. Reading the monitor's copy back with `t10fs` gives our file:

```
TENFS   TXT     1  <057>   10-Aug-26    DSKB:   [1,2]
TENFS2  TXT     1  <057>   10-Aug-26
  Total of 2 blocks in 2 files on DSKB: [1,2]
```

The first line is ours and the second is the monitor's own copy of it; they are
indistinguishable in a listing. That is the honest limit of the claim — the
files *interoperate*, they are not byte-identical to what TOPS-10 would have
written, and `RIBUNI` still holds the APR serial of a processor that does not
exist here. See [validation](docs/validation.md).

**And a structure this creates from nothing boots it.** `make bootable` runs
`mkfs`, `mkdir`, four `put`s and `mkboot`; `make boot-test` starts the result
under SIMH, and TOPS-10 comes up on it to a command prompt. Getting there needed
two things no amount of reading the format would have suggested: `HOMPT1`, the
HOM block's copy of the MFD's first retrieval pointer, which is how the monitor
reaches *every* directory; and `055` rather than the default `057` on the files,
because a job runs as `[2,5]` and may not read `[1,4]` otherwise.

**And DEC's own checker passes it.** `make prove` boots that pack and hands it to
DSKRAT, TOPS-10's file-system checker: no cluster belongs to two files, no file
owns a cluster the bitmap calls free. Then the monitor is made to allocate and
write on it, DSKRAT is asked again, the files are read back byte-for-byte against
the DEC originals, `DIRECT`'s size for all eighteen files is checked against a
number computed separately, and the machine is halted and cold-booted to prove
any of it reached the platter. The only thing DSKRAT reports is 41 clusters of
reserved boot area that belong to no file — the same 41, by number and by extent,
that `t10fs check` reports. Two implementations sharing no code accounting for
the space identically. A genuine DEC-built pack carries some of these too:
`dskb.dsk` from the 7.03 distribution has fourteen.

`t10fs packings` prints the same distinction for the packings themselves —
`confirmed`, `corroborated`, `structural`, `unverified` — so a layout that has
been matched only against another implementation, or against nothing at all, says
so on its own rather than looking like the measured one.

**One of those was promoted by re-reading a source this project had written
off.** The magtape core-dump layout sat at `corroborated` for a long time behind
a note saying the bitsavers scan of the TM02/TM03 manual "has not been through
OCR", so settling it would need a real tape. The scan carries a text layer.
`pdftotext -layout` lifts Table 2-12, *"PDP-IO Core Dump Mode – Format Code
0000"*, straight out of it — five frames, `B0-B7 / B8-B15 / B16-B23 / B24-B31 /
0 0 0 0 B32-B35` — which is what the code writes, bit for bit. It is `confirmed`
now, against the hardware that does the packing rather than against other
people's emulators. The note claiming the evidence was unobtainable had been
repeated in four places and never re-tested.

`dbd9` followed, on two grounds worth separating: DEC never defined a container
that packs two words into nine bytes — `MODTBL` and the TM03 frame tables cover
every mode it had — so KLH10's source is that format's specification rather than
a second opinion on it; and a real KLH10 image, re-fetched and checked against its
published SHA-256, round-trips byte-identically both same-packing and through
`le64` and back, with the structure inside checking clean. **Every packing is now
`confirmed` or `structural`. Nothing is left at `corroborated` or `unverified`.**

`sh tests/fields.sh` applies the same scepticism to the per-field markers in
`src/t10fs.h`, and found six that claimed more evidence than could exist.

## Documentation

- [The file structure](docs/filesystem.md) — **the format itself**: what is known, and a gap register of what is not
- [Design](docs/design.md) — the layers, the invariants, and what is out of scope
- [Word packing](docs/word-packing.md) — why the bottom layer is not a byte-order codec
- [On-disk format](docs/on-disk-format.md) — confirmed facts, observations, and what a source now settles
- [Sources](docs/sources.md) — where every constant comes from, and one trap worth knowing
- [Validation](docs/validation.md) — how correctness is established, and what has been
- [Roadmap](docs/roadmap.md) — the eight phases and what ends each one
- [Handoff](HANDOFF.md) — for whoever picks this up next

## Copyright

`t10fs` is clean, original C. The TOPS-10 distribution, disk images and monitor
sources used to validate it are usable locally and **are never committed here**.
Test fixtures are built by the test suite, never copied out of an image.

Licensed under the terms in [LICENSE](LICENSE).
