# Roadmap

Eight phases. Each ends somewhere useful, and **nothing is written before it can
be validated** — which is why the structure header was written from the monitor
source, after the source was found, rather than drafted from recollection first.

| phase | deliverable | validated by | state |
|---|---|---|---|
| **0** | repo, `.clang-format`, CI, docs site, `make test` skeleton | CI green | **done** |
| **1** | word-packing layer + SIXBIT | round-trip every word of a real structure byte-for-byte | **done** |
| **2** | structure constants from **sources**, cited per field | HOM block decodes to known values | **done** — `src/t10fs.h`, a citation per constant |
| **3** | read-only reader: HOM, SAT, MFD/UFD, RIB, file read | list and extract files, compared against the same files read under the monitor | **done** for three real structures, and compared against the monitor's own output: `DIRECT`'s size for all 18 files of a created pack equals ours |
| **4** | `t10fs check` — independent checker | clean on a real structure; flags injected corruption | **done** |
| **5** | analysis + `manifest`/`verify` + the fuzzer aimed at the structure | fuzz the reader under ASan/UBSan | **done** |
| **6** | writer core, then the mutation engine | every mutating flow ends `check` clean | **done** — `src/write.c` is the one mutation path |
| **7** | front ends: file commands, shell, tape/container formats | round-trips compare bytes | **done** |
| **8** | native-tool interop | the monitor mounts what we wrote | **done** — and boots a structure `mkfs` created, which was not on the list |

Phases 1–5 are entirely read-only and carry no risk to a reference image. Work on
a copy regardless.

**All eight are done**, and so is the work that followed them: a BACKUP save-set
reader and writer, a structure `mkfs` builds from nothing that TOPS-10 boots to a
command prompt, and `make prove`, which hands that structure to DSKRAT — DEC's
own file-system checker — and to the monitor's own allocator. Each section below
records where its phase actually landed, which is not always where it was aimed.

## Where phase 1 actually landed

Built and proven:

- `t10pack` — the pluggable word packing, three packings, each labelled with how
  well it is established. [Why it is a packing and not a byte-order codec.](word-packing.md)
- `t10text` — SIXBIT and 7-bit ASCII, refusing what they cannot represent.
- `image` — the only code that touches a file descriptor; blocks of words, every
  block number bounded before it becomes an offset.
- `info`, `dump`, `packings`, `repack`, `sixbit`, `poke`.
- a self-contained suite, a sanitized run of the same, mutants that must all be
  killed, and a corruption fuzzer verified to catch a real out-of-bounds read.
- `make oracle`: 39,398,400 words of a real RP06 structure round-tripped
  byte-for-byte, and again through a packing with a different stride.

`dump` is the tool every later phase will be debugged with, which is why it
interprets nothing and shows a word four ways at once.

## Where phase 2 stands

**Done — the research.** [sources.md](sources.md) records it:

1. **The sources are found.** `COMMOD.MAC` from the TOPS-10 **7.04** monitor
   defines every on-disk word offset as a commented assembler symbol, section by
   section — HOM, RIB, SAT, MFD, UFD, and the field-width limits.
2. **The version span is measured, not assumed.** Every `HOM` symbol in monitor
   **6.03** has the same offset in 7.04; the changes are purely additive. The
   same diff still has to be run for the RIB, SAT and UFD sections, and 5.x is
   unexamined — so the claim stays exactly that narrow.
3. **The observations on record are explained.** Word 127 is `BLKSLF`, a
   self-identifying block number that a *copy* inherits — which is why two of the
   four HOM-like blocks carry 1. The two byte-pointer words are `HOMCNP` and
   `HOMCLP`, agreeing in format between all four.
4. **The source is checked against the artifact.** `HOMSCU` × `HOMBSC` = 307,800,
   the image's exact block count; `HOMHOM` predicts home blocks at 1 and 10,
   where they are; and following `HOMSAT` and `HOMMFD` lands on two blocks that
   decode as RIBs for `SAT.SYS` and `[1,1].UFD`.

**Done — the header.** [`src/t10fs.h`](../src/t10fs.h) is a transcription of
`COMMOD.MAC`: offsets in octal as the source writes them, the monitor's own
symbol named in each comment, and a marker per field saying whether it has been
seen decoding correctly on a real structure or only read in the source.

Every row of the verification table in [sources §3](sources.md) was produced with
the phase-1 tools — `t10fs dump` over a copy of a real structure, and
`t10fs sixbit` to check a word by hand.

## Where phase 3 landed

A read-only structure layer, and the front ends over it: `ls`, `cat`, `get`,
`free`.

- `structure.c` — HOM block, RIB chain, retrieval pointers, directories, the SAT.
  One definition of the pointer walk, and everything that needs a file's blocks
  goes through it.
- Read on **three independent RP06 packs** — the reference, plus two from a
  different TOPS-10 build. 16, 20 and 12 directories; 811, 1398 and 34 files.
- The suite builds a whole TOPS-10 structure with `poke`, from the offsets in
  `t10fs.h`, so nothing is copied out of a real image and the reader is tested
  against a fixture it did not produce.

Two things the source settled that guessing would have got wrong, both of which
the reader had wrong first:

- **A retrieval pointer with a zero cluster count is the unit-change pointer.**
  Testing `RIPNUB` instead looks right and is a bug — that bit overlaps the
  checksum field, so it also matches ordinary pointers. A real file's only data
  pointer was skipped this way.
- **The SAT is not read as an ordinary file.** One SAT block per retrieval
  pointer, at the first block of that pointer's cluster, skipping the first
  because it covers the RIB. Reading `SAT.SYS`'s data blocks in order reports
  zero free space.

## Multi-unit, which was deferred and is not any more

[The plan](../PLAN.md) put multi-unit structures on the "defer deliberately and
say so" list, and they stayed there through phase 3: a directory entry naming
another unit was refused by name rather than resolved to the wrong block.

They are implemented now, because a real one turned up — `T10-RP06.0/.1-dbd9`,
`DSKB` across two RP06 packs, 951 files of which **607 have their RIB on unit 1**
and were unreachable. Give the extra units with `-u`, in any order:

```console
$ t10fs free -p dbd9 -u T10-RP06.1-dbd9 T10-RP06.0-dbd9
structure     DSKB, 2 units
  unit 0      DSKB0, 307800 blocks
  unit 1      DSKB1, 307800 blocks (38430 absent from the file)
clusters      61560 total, 16021 free, 45539 in use
```

Each unit's HOM block says which logical unit it is, so the order they are given
in does not matter and the caller cannot get it wrong. A set that is not a
structure is refused for its own reason: a missing unit 0, a gap, the same unit
twice, units of different structures. Units of *different sizes* are not refused
— nothing in the addressing divides by a unit size, which the monitor's code
settled after its comments had suggested otherwise.

What it cost, and what it found:

- **Three address encodings** had to be separated — see [design](design.md).
  Reading a `CUP` as a block number, or a structure-wide block as a unit-relative
  one, is right on a single-unit structure by accident.
- **The SAT skip was wrong.** Only the first data pointer of `SAT.SYS` covers a
  RIB, because the RIB is on unit 0; the first rewrite skipped one per unit,
  which read the wrong SAT block on every unit but the first and still added up.
  It changed the answer on the real pack from 19,636 free clusters to 16,021.
- **Directory entries resolve lazily.** A structure's MFD names every UFD on
  every unit, so resolving them all eagerly made unit 0 unreadable on its own —
  it could not even open its own files. An entry on an absent unit is now listed
  and marked, and refused only if somebody asks for that file.

**Mixed unit sizes are supported too**, and the reason they were refused turned
out to be a misreading. `COMMOD.MAC`'s MFD section describes converting a
compressed file pointer by searching a cumulative per-unit table; `FILFND`'s
`CFP2BK` — the code that actually does it — divides by a single structure-wide
`STRSCU`. Nothing in the addressing depends on how big a given unit is, so
different-sized units need no special handling. Reading the code instead of the
comment removed a restriction rather than adding one.

The same reading corrected two things that *were* wrong here: `RIBXRA` is a
packed unit-and-cluster, not a block number, and the HOM block's file table is
unit 0, not structure-wide. See [sources §8](sources.md).

## Sub-file directories

Phase 3 was not finished until these were readable. An SFD is an ordinary
directory file whose entry carries the `SFD` extension and whose RIB has
`RIPDIR`; what was missing was only a way to *name* one. `[p,pn,SUB,DEEPER]`
does it, bounded by `COMMOD.MAC`'s own `XP MAXLVL,5`.

It matters more than it sounds: the reference structure has **138 SFDs holding
1,524 files**, against 811 in the top-level directories. Two thirds of the
filesystem was invisible.

Two things the fixture had to be made to show, because a happy-path test would
not:

- **A file may share a name with an SFD.** `SUB.TXT` and `SUB.SFD` are different
  entries; only name *and* extension identify one. The fixture lists the plain
  file first, so a lookup by name alone picks the wrong entry.
- **A file may merely call itself `.SFD`.** Walking one as a directory reads its
  data as name/extension pairs. `RIPDIR` in its RIB is what makes it a directory,
  and that is checked.

## Where phase 4 landed

`t10fs check`, in [`src/cmd_check.c`](../src/cmd_check.c), which **does not
include `structure.h`** — it decodes the HOM block, the RIB chain and the SAT
again from `t10fs.h`. That is the whole point: a clean check is evidence only if
it is not the reader agreeing with itself. It does the job as scoped:

- recomputes the SAT from the files that claim blocks and compares it against the
  stored one, rather than walking a chain;
- every block claimed exactly once, nothing claimed outside its unit;
- every directory entry resolving to a RIB whose `RIBNAM` matches it;
- `RIBALC` and `RIBSIZ` against the blocks actually reachable.

Four things it caught, in order, none of which the reader or the suite had
noticed:

- The **MFD lists itself** as `[1,1]`, so a directory walk that trusts the disk
  recurses forever — 1,110,346 spurious problems before the cycle guard.
- Pre-claiming the HOM blocks made `HOME.SYS` look cross-linked with itself.
- Not claiming the **MFD's own blocks** let a zeroed SAT word pass unnoticed.
- **Every `RIBALC` in the test fixture was invented.** The suite had built a
  structure the monitor would never have written, and three phases of tests
  passed on it.

**Level 2 reached.** `DSKRAT`, TOPS-10's own checker, is on the reference
structure; run under the monitor it agrees with `t10fs check` on a clean copy
*and* names the same two files, clusters and blocks on a deliberately damaged
one. Per-file attribution of a SAT disagreement is DSKRAT's idea, adopted here
after reading its output. The full comparison is in
[validation](validation.md#level-2--tops-10s-own-checker-agrees).

## Where phase 5 landed

`manifest` and `verify`, in [`src/cmd_manifest.c`](../src/cmd_manifest.c), and a
fuzzer aimed at the format rather than at images.

**The checksum is over words, not bytes**, and that is the whole design. A
PDP-10 file is a sequence of 36-bit words; `repack` rewrites every byte of an
image and not one word of it. A byte-wise checksum — the obvious one, and the
one s5fs uses because a Unix file *is* bytes — would make a manifest a
fingerprint of the container, so the same structure in `le64` and in `dbd9`
would disagree about every file. Each word is instead fed to the CRC as five
bytes in the `core` convention, so a manifest survives repacking. `make oracle`
now proves that over all 3,312 files and directories of the reference pack: the
fingerprint taken from the `le64` image verifies clean against the `core` copy,
which shares no byte with it.

Recorded but **not compared**: the block count. How many blocks a file occupies
is a property of the pack's geometry, not of the file — the same file on a pack
with a different cluster size legitimately differs. This is the same call s5fs
makes about mtime, and it is a test rather than a comment so that the next
person does not "fix" it.

The two commands share `ls`'s idea of a name (`src/fsutil.h`, implemented in
`cmd_fs.c`) so that a path out of a manifest is a path back into `cat` — with a
test that says so. They do **not** share anything with `cmd_check.c`, which
still re-derives the format alone.

**The fuzzer now enumerates fields rather than shredding bytes.** It sets one
named metadata word — `HOMSCU`, `RIBSIZ`, a retrieval pointer's cluster
address — to one edge value, and names the field in any finding. That is a
different search from random corruption, and it paid for itself immediately:

- the unbounded SAT width found at the end of phase 4, and
- **a unit-change pointer naming logical unit 20 of a one-unit structure.** The
  field is six bits, so it can say 63; the SAT walk indexed `st->units[20]`
  straight past the end of an array of 8. The block walk was safe only because
  `t10_clu_block` happens to check its own argument, and `cmd_check.c` was safe
  because `rd()` checks the unit — so this one the independent implementation
  really did catch, which is the opposite of the SAT-width case.

Both are bounded now at the single place the value is decoded, both have a
regression test, and both have a mutant.

## Where phase 6 landed

A writer, behind one mutation path: [`src/write.c`](../src/write.c) is the only
code in the project that stores to a block of a structure, and `t10fs put` and
`t10fs del` are front ends over it that assemble nothing themselves.
PLAN.md's acceptance test for this phase is one sentence — *every mutating flow
ends `check` clean* — and it holds, which means something only because
`cmd_check.c` shares no code with either the reader or the writer.

**The gate was the retrieval pointer checksum.** A reader can ignore one; a
writer has to produce it. `docs/sources.md` had carried it as an open question
since phase 2, because `COMMOD.MAC` describes the field without saying how it is
computed and guessing was refused. `FILIO.MAC`'s `CHKST1` settles it: a folded
checksum, its width taken from the size field of the structure's own `HOMCKP`,
over the **first data word the pointer covers** — which is not the first word of
its first block, because a file's allocation includes its RIBs and the first
pointer's group begins with one.

Transcribed, then measured before a line of writer code existed: **666 of 666
pointers on the reference pack agree**, once the 160 files carrying `RIPABC` —
the monitor's own "always bad checksum" bit — are excluded. Across all six sample
packs the only other disagreements are nine pointers whose stored checksum is
zero, which is `CHECK0`, the placeholder `REFSTR` writes on allocation; since
`cksum(0)` is zero, an unset checksum is indistinguishable from a real one and
the checker does not report it.

`t10fs check` verifies checksums now, in its own arithmetic. That is what makes
a clean check a statement about the writer's checksums rather than about
nothing.

What the writer does, taken from `REFSTR.MAC` rather than invented:

- a **primary and a redundant RIB**, differing only in `RIBSLF`, both out of the
  file's own allocation — `RIBALC` counts both;
- the RIB at the **start of a super cluster**, because a directory entry is a
  compressed file pointer and a CUP is a super-cluster index;
- a **unit-change pointer** opening the pointer list, as every RIB on every
  sample pack has;
- the checksum of each pointer, and `CHECK0` where there is no data.

Three of those are invisible if you only test that the file reads back — the
reader is happy without any of them — so each has a test that asserts it
directly, and a mutant that removes it.

What it refuses rather than half-does: a file never straddles units, a full
directory is not grown, and structures and directories are not created (that
needs geometry, which `image.h` keeps out on purpose).

**The fixture was wrong again.** Turning on checksum verification showed that
the suite's hand-built RIB carried an invented checksum of `4` — chosen years
of phases ago to set the bit `RIPNUB` occupies, for an unrelated test. The real
checksum of that block's first data word is `577`, which sets the same bit, so
the fixture is now faithful and the older test still works. This is the third
time the checker has found a value the fixture had made up.

## Where phase 7 landed

The three things PLAN.md names for this phase — file commands, a shell,
container formats — validated the way it asks, by round-tripping and comparing
bytes.

**`cp` and `mv`.** A copy is a NEW file, made through `t10_wr_put` like any
other: its own RIBs, its own allocation, its own checksums. It is deliberately
not a block-for-block duplicate, because the destination may land anywhere and
`RIBALC` would then be a copy of a number that is not true of it. `mv` moves no
data at all — a file's name lives in its directory entry and its RIBs, and its
home lives in `RIBPPN` and `RIBUFD`, so a rename is an edit of four words.

Both RIBs are renamed. The redundant copy is recognised by *matching* the
primary's name, extension and PPN, so a rename that changed only the primary
would make the copy stop being recognised and start being read as data — a
corruption whose symptom shows up in the file's contents, nowhere near the
rename. That has a test and a mutant.

**Directory slack.** Writing into an empty directory did not work at all until
this phase, and the reason is worth recording: a UFD is written with slack — an
empty one on the reference pack has `RIBSIZ` 0 and *ten blocks* — and the writer
only ever looked for a free slot *inside* `RIBSIZ`. It now takes a slot from the
directory's own blocks and moves `RIBSIZ` (in both RIBs). It still does not
allocate, so a directory whose blocks are full is refused by name.

**The shell** is one structure, however many units, with `cd`/`ls`/`pwd`/`type`/
`free` and — only with `-w` — `rm` and `mv`. **Read-only by default**: an
explorer is the tool you point at a structure you do not trust. It assembles
nothing; the mutating commands call `write.c` like everything else.

**Tapes, at the container layer.** `t10fs tape` reads SIMH `.tap` framing and
checks the leading length against the trailing one, which is the one structural
error a container reader can find on its own. It does *not* interpret what the
records mean. That line is the same one `image.c` and `structure.c` draw, and it
pays immediately: on `bk.tap` -- a Linux-written save set, not a DEC one -- the records are 2,720 bytes, which is
exactly **544 `core` words** — the size of a BACKUP block, 32 words of header
and 512 of data. Knowing that is the container's business; decoding the header
is the archive's, and is not claimed.

Also in the fixture, again: the suite's empty UFD owned exactly one block — its
own RIB — where every real empty UFD owns ten. It now owns two, which is both
more faithful and what makes the slack path reachable at all.

## Where phase 8 landed

**TOPS-10 reads, lists, copies and checks a file `t10fs` wrote.** `make interop`
is the whole thing in one command: copy a bootable structure, `t10fs put` a file
into it, boot the monitor on it under SIMH, and ask.

- `TYPE` prints our file's contents.
- `DIRECT` lists it — as `(undated)`, which is the monitor correctly reporting
  that this writer leaves the creation-date words zero.
- `COPY` makes the monitor's *own* copy of it, which means it walked our
  `RIBFIR`, followed our retrieval pointers, accepted our checksums, read every
  data block, and allocated a new file from the SAT we had marked.
- `DSKRAT`, its own checker, finds no lost, free-but-used, or multiply-used
  clusters on the structure we changed.
- And back on the host, `t10fs` reads *the monitor's* copy and it is identical
  to the file we wrote.

That is the last of the three evidence levels PLAN.md defined, and it closes the
question the writer opened: the two implementations do not merely fail to
disagree, they hand files back and forth.

**Nothing about the filesystem was what blocked this.** Two facts about driving
SIMH were, and both are written into `tests/interop.exp` rather than left to be
rediscovered: `sleep` in expect does not read the spawned process, so a script
built out of sleeps looks exactly like a machine ignoring every command; and a
backgrounded emulator fed from a pipe simply stalls — two were found still
running four hours later, holding the image open, which is why their logs were
empty. DSKRAT needs `ASSIGN TTY LPT` or it asks OPR for a printer forever.

## What was on the list after phase 8

- ~~A BACKUP saveset reader.~~ **Done.** `t10fs saveset`, over `tape.c`. The
  research turned out to be a search rather than a puzzle: `BACKUP.MAC` and
  `BACKRS.MAC` are on the reference structure, in `[10,7,BACKUP]`, and BACKRS
  documents the tape format in a long comment block — record types, header
  layout, flag bits, overhead blocks, the lot. `t10fs` read them off the disk
  itself, which is a pleasing way to have obtained them. `src/backup.h` is the
  transcription, with a symbol per constant the way `t10fs.h` is.

  Validated against `bk.tap` (Linux-written, not DEC's) and then across media: both files it holds
  are still on the disk they were saved from. `COMMON.EMP` extracts
  byte-identical to every word the tape has of it. `LOCAL.MAC` does *not* —
  and the diff says why, which is the satisfying part: the disk copy has an
  `OUTSTR` routine, an extra `ENTRY` and an extra `OPDEF` that the tape copy
  does not. The tape is simply older. A reader that were wrong would not
  produce a coherent earlier version of the same file.
- **Byte identity with a monitor-written file**, which is a stricter claim than
  interoperability and has still not been made — but is closer. The creation
  date, the time and the protection are written now, from `CLOCK1.MAC`'s
  `THSDA` and `REFSTR.MAC`'s `RIBSET`, and verified against a real RIB before
  being written; `DIRECT` no longer distinguishes our file from the monitor's
  own copy of it. `RIBAUT` and `RIBTIM` are written too, so of the sixteen RIB
  words that carry anything, all but four now agree with the monitor's — and
  two of those four are the name and the time, which should differ.

  **`RIBEST` is no longer among them** — `write.c` sets it, and a re-measurement
  puts it in the identical column. Only `RIBUNI` is left blank, and the reason
  given here for leaving it — "inventing a fact about a machine that does not
  exist" — did not survive checking. Its right half is 4097, and every boot of a
  pack built here prints `CTY system 4097`. The machine exists and announces
  itself; what is missing is not the fact but an option to state it, the way
  `-C K` states CRASH.EXE's size. See [validation](validation.md).

  So byte identity is not reachable without lying, and the gap can now be
  described exactly rather than gestured at. See
  [validation](validation.md#the-two-ribs-side-by-side).
- ~~Creating a UFD or an SFD.~~ **Done.** `t10fs mkdir`. A directory is a file
  with `RIPDIR` set, so there is no separate creation path and there should not
  be one — an empty directory is a file of no words, which is exactly what an
  empty UFD on a real pack is. TOPS-10 lists a directory made this way and the
  files put into it.

  **The monitor found a bug that no test here could have.** A directory made on
  the reference pack listed correctly under `DIRECT` and was then followed by a
  screen of

  ```
  %WLDLKE RIB or directory read error file DSKB:[27,100]IV:=2*.FHA
  ```

  — the monitor reading *stale blocks inside the file's own allocation* as
  directory entries, `IV:=2*` being SIXBIT out of some previous file's account
  string. Allocation is by cluster, so a one-block file on a ten-block-cluster
  pack owns eight blocks it never fills, and this wrote only the ones the data
  reached. **This reader is structurally incapable of seeing that**, because it
  stops at `RIBSIZ`. Every block between the two RIBs is written now.

  The suite could not have caught it either, and that was the real defect: its
  only structure fixture had **one block per cluster**, so an allocation was
  always exactly the blocks needed and a spare one never existed. Every real
  pack has more. There is now a two-block-cluster fixture, and the mutant that
  restores the old loop dies against it.

- ~~Creating a structure.~~ **Done.** `t10fs mkfs`, in its own module, which
  TOPS-10 calls REFRESH.

  The geometry turned out to be less frightening than "it needs geometry"
  suggested, because most of what a HOM block records is *logical*. Only three
  numbers matter, and only one of them is really a choice:

  - **blocks per cluster** is a choice — the ONCE dialogue asks the operator,
    and it trades space wasted per file against the size of the SAT. Every
    sample pack uses 10, so that is the default.
  - **blocks per super cluster** is set equal to the cluster. All five real
    packs have them equal, and it is what makes every cluster boundary a legal
    place for a RIB — which matters because a directory entry names a RIB by a
    compressed file pointer, and a CUP is a super-cluster index.
  - **SAT blocks per unit** is computed, by ONCMOD's own arithmetic. `GETSPU`
    offers as its minimum and default `nclusters / (MXSADA * 36) + 1`, with
    `MXSADA == 118`.

  **And the result matches a real RP06 exactly.** Asked for 307800 blocks, it
  writes `BSC 12, SCU 74074, BPC 12, SPU 10` — octal, and word for word what
  every one of the five sample packs carries. 30780 clusters over 118×36 is 7,
  plus one is 8. That is a transcribed formula reproducing a real disk's
  geometry, which is the same class of evidence as the byte-identical round
  trip in phase 1.

  What it does *not* invent: cylinders, tracks, sectors, unit types, bad-block
  tables, swapping space, a search list. A structure that can hold files needs
  a HOM block, a SAT and an MFD. The rest is the monitor's furniture, and
  writing it would mean inventing facts about a drive that does not exist.

  **And TOPS-10 mounts one.** It took three findings, each of them the monitor
  refusing and naming what it wanted: `HOMVSY` must read `TOPS-10` (in a
  four-seven-bit-bytes-per-word packing used nowhere else in the format, at
  `VOLPTT`'s positions); `HOMSRC` must be −1 rather than 0, because zero is a
  *position* in the system search list and not an absence; and the BAT blocks,
  one past each HOM block, must exist. With those, the boot is silent and
  `SYSTAT` lists the structure beside the system disk. See
  [validation](validation.md#tops-10-mounts-a-structure-t10fs-created).

  One number is unexplained: the monitor reports 140 blocks fewer free than the
  SAT contains, without having altered the SAT.

  **And SIMH boots one.**

  ```
  BOOT V4(76)
  BOOT>
  [Loading from DSKB:SYSTEM.EXE[1,4]]
  KS10 07-Oct-88
  ```

  `t10fs mkfs` makes the structure, `mkdir` and `put` install a monitor at
  `[1,4]SYSTEM.EXE`, and `t10fs mkboot` copies the boot area from a pack that
  already boots. TOPS-10 then starts from it, reading `SYSTEM.EXE` out of a
  filesystem this project created.

  What the front end needs, none of which is filesystem:

  - **HOM word 0103** (`HOMTCS`, "TRACK/CYL/SECTOR FOR KS10") names a page of
    pointers, and **word 4 of that page** names the code SIMH loads at 1000 and
    jumps to. Both are **physical** addresses — cylinder in bits 24 and up,
    track and sector in the low sixteen — a fourth addressing scheme in this
    format, the drive's rather than the filesystem's, which is why `mkboot`
    takes the geometry.
  - **`HOMFEA`/`HOMFES`** (0101, 0102) are the KS10's front-end file, and
    `HOMFEA` is a *logical* block where `HOMTCS` beside it is physical. Two
    addressing schemes in adjacent words; on the reference pack both resolve to
    the same block, which is how each was confirmed.

  **The pointer page understates what the bootstrap reads, and that cost the
  most time.** Copying every region it names, at its stated page count, gives a
  machine that runs seven thousand instructions identically to the reference —
  the same disk reads, the same wait loops — and then jumps, through a pointer
  it computes to the *same value*, into memory that is empty here and holds code
  there. `mkboot` therefore copies a contiguous span, and `-n` sets it. The
  extent is **not** derived from any field, which is stated in the code rather
  than dressed up: a structure that boots is the test.

  **How far it gets: into the monitor, and no further.** `make bootable` builds
  a pack and `make boot-test` starts it. BOOT reads `SYSTEM.EXE` out of the
  filesystem, TOPS-10 loads, and the startup dialogue runs to the end --
  answering its own questions, rebuilding the search list -- before stopping at

  ```
  % Insufficient swapping space allocated
    Swapping space = 0K, memory size = 512K
  ```

  That was the gap the 128-word HOM diff predicted, and **it is closed**:
  `mkfs` now sets `HOMK4S` (K words of the unit given to swapping) and `HOMSLB`
  (the first of them) and marks the area in the SAT. An eighth of an RP06 comes
  to 4808K, the same order as the 4807K a real pack carries. With that, the boot
  goes further:

  ```
  [Rebuilding the active swapping list from the HOM blocks]
  [Rebuilding the system dump list from the HOM blocks]
  Job 1 on CTY running INITIA User [2,5]
  ```

  -- the monitor comes up and starts its first job. It then takes a stopcode,
  because `INITIA` is not on the pack: only `SYSTEM.EXE`, `SYSTEM.CMD` and
  `BOOT.EXE` were copied, and it has no `CRASH.SYS` to dump to either.

  **What is left is an operating-system install, not a filesystem gap** -- and
  it is not finished. `make bootable` takes a `BOOT_FILES` list, and with
  `INITIA.EXE` and `LOGIN.EXE` added the monitor gets past its startup and
  starts job 1. Every *user* program then faults identically:

  ```
  ?Stopcode IBZ, type=JOB   Job 1 running INITIA User [2,5]
  UUO is 076000,,000000 at exec PC 000000
  ?Unable to find a file on which to dump
  [Aborting job] [Continuing system]
  ```

  -- INITIA, then CRSCPY, in a loop, with the system continuing between them.
  `SYSTEM.EXE` came through the same `get`/`put` and runs, so it is not the
  copy, and it is not a missing file either: CRSCPY was never copied and fails
  the same way INITIA does after being copied.

  **And the stopcode names it.** `IBZ` is not a mystery: `STOPCD.MEM` gives it
  as *"I/O to Block Zero"*, and `FILIO.MAC`'s `UUOPWY` raises it when

  > Block 0 is requested, but the file is not `HOME.SYS[1,4]` or the drive is
  > not an RP04.

  So the monitor asked for **block 0 of a file**. That is a filesystem bug in
  how this writes a RIB, not a missing program and not the `[2,5]` directory --
  which is worth knowing, because both of those were the obvious guesses and
  both are wrong.

  Where a zero could come from is a short list, and every item on it is
  something this writer leaves blank or arranges differently from the monitor:
  `RIBFLR`, the file-relative block a RIB starts at, which
  [sources](sources.md) has recorded as *read in the source and used nowhere*
  since phase 3; `RIBPOS`, the last allocated group; and the fact that this
  writer's **first retrieval pointer covers the cluster holding the RIB
  itself**, so a naive mapping of file-relative block 0 lands on the RIB rather
  than on data. Our own reader never notices because it skips RIB blocks by
  identity.

  Pulling that thread: our `INITIA.EXE`'s RIB, diffed against the monitor's own
  copy of the same file, agrees everywhere that matters -- `RIBSIZ`, `RIBALC`,
  `RIBPPN`, and the retrieval pointer down to its count of 6 and checksum of 7,
  differing only in the cluster address, which it must. The only substantive
  differences were the two fields left deliberately blank, and one of them was a
  mistake: **`RIBEST`**, the length in blocks. The monitor's `INITIA.EXE`
  carries 64 octal for a 52-block file; ours carried zero, on the argument that
  nothing here had guessed a size. That argument was about us, not about what
  reads the field. It is written now.

  It was **not** the cause -- the stopcode is unchanged -- but the RIB is right
  and the field is one fewer place to look. What remains different between the
  two RIBs is `RIBUNI`, an APR serial number -- 4097, as it turns out, which the
  emulated KS10 announces at every boot; what is missing is an option to state
  it, not the fact itself.

  So the RIBs of the FILES agree and the monitor still asks for block 0. The
  next object to diff was the directory the files live in -- and that one was
  wrong in three ways, each of which is a real bug independent of the boot:

  | word | ours | the reference | |
  |---|---|---|---|
  | `RIBPRV` 0-8 | `057` | `775` | the file default written into a UFD |
  | `RIBSTS` RH | `400000` | `420000` | `RIPABC` missing |
  | `RIBQTF`/`RIBQTO` | `0` | `377777777777` | a quota of no blocks |

  The protection is the interesting one. Those nine bits are not the same KIND
  of number in the two cases: in a data file they are three access LEVELS
  (`PR.NAF`=7 no access ... `PR.CPR`=0 change protection), and in a directory
  they are three sets of three INDEPENDENT capability bits -- `RIRXLK` lookup,
  `RIRXCR` create, `RIRXRD` read-as-data. So `057`, which in a file means "owner
  everything, project read, world nothing", means in a UFD "anyone whose
  programmer number matches may not even look a file up in here". Same bits,
  different meaning, no error message.

  `RIPABC` is "always bad checksum", and `COMMOD.MAC` names the pair itself:
  `RIPNCK==:RIPDIR!RIPABC ;DIRECTORIES HAVE BAD CHECKSUMS`. A retrieval
  pointer's checksum covers the first word it reaches and the monitor rewrites
  directory blocks in place without going back to fix it, so leaving the bit
  clear asks the monitor to check a number that nothing keeps true.

  All three are fixed, along with the MFD (`MFDPRV`, the full skeleton status
  word) and `SAT.SYS` (`SYRDPR`), which `mkfs` had been writing with no
  protection at all -- and zero, in a directory, is nine capability bits off.

  None of it changed the stopcode. **So I stopped guessing and asked the
  monitor.**

  ### Asking the monitor which file it means

  The stopcode is raised at `UUOPWY`, and at that instruction `F` holds the DDB
  -- so `DEVPPN(F)` says whose directory the file is in. Getting a breakpoint
  there needs `UUOPWY`'s address, and a running monitor has no symbol table.
  It can be found **host-side, with no emulator at all**:

  1. `STOPCD` expands to `XCT [NAME:: PUSHJ P,DIE / SIXBIT /NAME/ / type]`, so
     the running monitor contains the word `SIXBIT "IBZ"` -- `514272000000`.
  2. `SYSTEM.EXE` is 158,208 words of `le64` after `t10fs get`. Search it for
     that word: file word 92,931.
  3. Its `.EXE` directory is ten `file-page,,process-page` pairs. Map the page
     and the word is at **`437403`**, so the literal begins at `437402` -- and
     the word before it is `260040412373`, `PUSHJ P,412373`, which is `DIE`.
  4. Search again for `XCT 437402` = `256000437402`: one hit, **`431533`**.

  `break 431533` and boot. It hit, and `AC2` -- `T1`, which the instruction
  before the branch loaded with `DEVPPN(F)` -- held **`000001,,000001`**.

  **[1,1]. The monitor is not reading a file at all. It is reading a
  DIRECTORY.**

  ### HOMPT1

  `FILFND.MAC`'s `UFBLP2` is the path to every UFD on the structure:

  ```
  UFBLP2: ...
          MOVE    T2,STRPT1##(T3) ;1ST MFD POINTER FOR STR
  UFBLPX: MOVE    T1,STRUN1##(T3)
          PUSHJ   P,SETFST        ;SET UP FOR READING MFD
  ```

  and `SETFST` turns that pointer into a block with no other input:

  ```
          LDB     T2,STYCLP##(T3) ;CLUSTER ADDRESS
          IMUL    T2,T4           ;LOC OF RIB
          MOVEM   T2,DEVBLK##(F)
          MOVEM   T2,DEVDMP##(F)
  ```

  `STRPT1` is loaded once, at mount, from **`HOMPT1`** -- "COPY OF 1ST RETRIEVAL
  POINTER FOR MFD". Ours was zero. Cluster address zero, times blocks per
  cluster, is block zero; `MFDLUP` sets `DEVPPN` to `MFDPPN` before reading, so
  `DEVPPN` is `[1,1]`; and `UUOPWY` fires.

  That is the whole fault, and it explains its shape exactly. The monitor
  itself keeps running because `BOOT` opened its files before any of this. Every
  *user* program dies, whatever the program is and whether or not it is on the
  pack, because every one of them looks a file up, and looking a file up starts
  here.

  `HOMPT1` is written now, along with three more words `MOVUNI` copies straight
  out of the HOM block into the unit data block and the monitor then uses
  without looking back:

  | word | was | now | what reads it |
  |---|---|---|---|
  | `HOMPT1` | `0` | the MFD's 1st pointer | `SETFST`, for every directory read |
  | `HOMLOG` | `0` | the unit's name | `UNILOG`; zero means "not in a file structure" |
  | `HOMGRP` | `0` | `30` | `UNIGRP`; blocks a four-word `ENTER` allocates |
  | `HOMPRV` | `0` | the unit itself | the one-unit ring `HOMWR1` walks |

  `HOMGRP`'s 30 is not invented: `ONCMOD`'s own `GRPDEF` table gives it, in the
  row `X (RP , 30, 10, ...)` whose 10 is the blocks per cluster we already use.
  `HOMPRV` looks like it should be zero -- `HOMNXT` is, and both are "0 if this
  is the only unit" -- but `HOMWR1` hunts for the unit whose successor is this
  one and on a one-unit structure finds this one, which is what the reference
  pack carries.

  With `HOMPT1` written, the stopcode was gone and the fault behind it moved on
  to `?Lookup error 2`. That is `PRTERR`, protection failure, and it was ours
  too: a job runs as `[2,5]`, and against `[1,4]` neither its project nor its
  programmer number matches, so `PRVFIL`'s third field applies -- `7`, `PR.NAF`,
  no access. 281 of the 295 files in `[1,4]` on the reference pack carry `055`
  instead, readable by everybody. `put` and `mkdir` grew a `-m` for this rather
  than the writer learning that `[1,4]` is special; `cp` carries the source's
  protection, since a copy is not the place to change who may read a file.

  ### It boots

  ```
  KS10 23:59:01 CTY system 4097
  Connected to Node CENTRA(0) Line # 42
  .
  Monitor KS10
  System uptime 58.46
  ```

  -- a structure `mkfs` created from nothing, carrying four files `put` wrote,
  booting TOPS-10 to a command prompt that answers. `check` also learned to
  catch a zero `HOMPT1`, because it called that pack clean.

  What the monitor still misses is install content rather than structure:
  `SYS:SYSJOB.INI` (so `INITIA` logs out rather than starting the operator job),
  `SYS:TTY.INI`, and `OPSER.SAV`, which the copied `SYSTEM.CMD` asks to run.
  `BOOT_FILES` is the knob; the four in it are the fewest that reach a prompt.

  Found with SIMH breakpoints rather than boots — `break 1000 / boot rp0 /
  step N / examine pc` costs seconds, and bisecting on it turned "it does not
  boot" into "these eight bytes of memory are zero" in a few minutes.

## The skeleton, and the bug it made visible

`mkfs` now builds what `REFRESH` builds: `HOME.SYS`, `SAT.SYS`, `BADBLK.SYS`,
`SWAP.SYS`, the MFD and `[1,4]` with all four entered in it. Before this a
created structure had a `SAT.SYS` whose RIB no directory pointed at, and
`HOMHMS`, `HOMBAD` and `HOMSWP` naming nothing. It mounted, booted and held
files, and it was not finished.

Three of the four come out identical to the reference pack — `SAT.SYS` 11392
words in 100 blocks, `HOME.SYS` 3712 in 40, `BADBLK.SYS` 1152 in 20 — because
`RIBSIZ` is `REFSTR`'s `CMPSIZ` transcribed, run *before* the redundant RIB is
allocated so that it counts the clusters up to but not including the copy.

**Three places put the redundant RIB in three different places**, and all three
are legal, because nothing points at a copy — it is found by reading:

| | |
|---|---|
| `REFSTR`, for skeleton files | the first block of a trailing cluster (30/40, 50/60) |
| the monitor, for an ordinary file | immediately after the last data block (`INITIA.EXE`: offsets 0 and 53) |
| `write.c` | the end of the allocation — and this one is load-bearing, because `dir_extend` grows a directory into the blocks after its data |

**And the checker immediately found something.** With `SWAP.SYS` a real file,
`check` on a booted pack reported blocks claimed twice: the monitor had put
`AVAIL.SYS` at block 38480, inside the swapping area. That had been happening on
every boot and could not be *seen* before, because until a file claimed those
clusters the checker could only say "in use, claimed by nobody" — which is also
what a swapping area legitimately looks like.

**It is fixed, and it was the ~140 blocks.** A SAT block maps `cps` clusters, so
the unit falls into `spu` regions, and on the reference pack every SAT block sits
at the first cluster of the region it maps — 38480 is where SAT 1 belongs. Our
swapping area, about one region's worth placed just after the front matter, was
lying on top of it. There is exactly one place a contiguous area that size fits
without covering a region start: one cluster past one. With it there, the monitor
allocates normally and a booted pack checks clean. The reference pack shows the
same tension resolved from the other side: its swapping area ends at block
173127 and its SAT 4, which "should" be at 153920, sits at 173130.
See [validation](validation.md).

## Extents: a file that fits, but not in one piece

The writer demanded a **single contiguous run of clusters on a single unit** and
refused otherwise. Two consequences, and the second is the one the gaps list
named:

- a structure with plenty of free space but none of it in one piece could not
  take a file at all;
- a multi-unit structure could be **read** but never filled past its largest
  single free run.

It gathers extents now. One contiguous run on one unit is still tried first and
separately — a file whose blocks are together reads in one seek, it is what the
monitor's own allocator aims for, and it keeps the layout of every file this has
ever written unchanged. Only when no unit can hold the file in one piece is it
broken up: first fit, unit by unit, with a **unit-change pointer** emitted at
each change, which is the same word the reader has decoded since phase 2.

Three details that are not obvious and each of which has a test:

- **Only the first extent has to begin a super cluster.** It carries the RIB,
  and a directory entry names a RIB by a compressed file pointer, which is a
  super-cluster index. Requiring it of the others would refuse files that fit.
  This is invisible on anything `mkfs` makes, because `mkfs` sets the super
  cluster equal to the cluster and then every cluster is aligned — so the test
  for it uses the hand-built fixture where a super cluster is two clusters, and
  a free-space shape whose later runs begin at ODD clusters.
- **Each pointer carries its own checksum**, over the first word of the first
  block it covers that is not one of the file's own RIBs. `check` recomputes
  every one of them with its own arithmetic, so a straddling file checking clean
  is the independent statement and not the writer agreeing with itself.
- **Deleting has to free on every unit the file touched.** The callback ignored
  any unit but the file's first, on the grounds that this writer never allocated
  on another — which stopped being true, and would have leaked every cluster
  past the first unit change.

Pointing `check` at the two-unit fixture for the first time also found two
things wrong with the FIXTURE: unit 1's HOM block named a redundant copy that was
never written, and unit 1's SAT called free the seven clusters its own files sit
in. The second one bit immediately — the first straddling write landed on
`BIG.TXT`'s second RIB.

## Chaining RIBs

Past what one RIB can describe, the writer now chains them. The extents are cut
into **spans**, one per RIB: a span begins with its RIB, ends with that RIB's
redundant copy, and holds the data between — the shape a single-RIB file has,
repeated. That is `FILIO.MAC`'s `EXTRIB`, and its `GETALC` states the model
outright: *"2 NON-DATA BLOCKS PER RIB"*.

**The two fields it turns on were both misdescribed here until now.** `RIBFLR`
was recorded in [sources](sources.md) as "read in the source and used nowhere";
it is read all over `FILUUO`, `FILFND` and `FILIO`, and it is the field that
decides whether a RIB is extendable at all. And `EXTRIB` computes it as

```
PUSHJ P,GETALC          ;GET "REAL" ACCALC
MOVE  P1,T1             ;RIBFLR=ACCALC - 2 RIB BLOCKS
SUBI  P1,2
```

where `GETALC` has *already* taken off two per RIB written — which is what makes
`RIBFLR` a count of **data** blocks rather than of allocation, and what makes the
arithmetic generalise past the second RIB.

**Source and artifact agree on the number.** `EXTRIB` says the first extended
RIB's `RIBFLR` is the prime span's allocation less two. A prime RIB filled with
single-cluster pointers on a ten-block-cluster pack holds 84 of them: 840 blocks,
less two, **838**. The monitor-written `FRAG.TMP`, manufactured under SIMH two
phases ago, carries exactly 838. This writer, driven from the source rather than
from that number, produces 838.

`RIBXRA` is the extended bit, the RIB number, the logical unit and the **cluster**
address — not a block number, which is the thing a reader gets wrong.

The allocation is the awkward part, because a span costs two blocks and so the
size of the file depends on how many RIBs it will take, which depends on how
fragmented the free space turns out to be. It assumes one RIB, allocates,
partitions, and if the pointers need more it gives the clusters back — in core,
nothing having been written — and goes round with the larger figure.

`tests/fragment.sh` is the new lever: it ORs a structure's SAT with an
alternating mask, marking clusters and never freeing one, so every file already
there stays exactly where it is and a long run of free space becomes isolated
singletons. That is how both the extent tests and the chain test get a structure
that forces the behaviour, and it reads the geometry and the SAT locations out of
the structure with the tool under test rather than assuming the reference pack's
layout.

## The rest of the skeleton, and CRASH.EXE

`mkfs` makes all seven UFDs `REFRESH` makes, in `REFSTR`'s order, and the
reference pack's MFD begins with exactly those seven ahead of the ones `CREDIR`
added later:

| | PPN | protection | from |
|---|---|---|---|
| `MFDPPN` | `[1,1]` | `555` `MFDPRV` | the MFD, which lists itself first |
| `SYSPPN` | `[1,4]` | `775` `SYSPRV` | `SYS:` |
| `SPLPPN` | `[3,3]` | `777` | GALAXY spooling — *"infinitely writeable"* |
| `XPNPPN` | `[10,1]` | `750` | crash dumps — *"dont want people reading"* |
| `FFAPPN` | `[1,2]` | `775` `UFDPRT` | full file access, the operator |
| `NEWPPN` | `[1,5]` | `775` `SYSPRV` | the experimental `SYS` |
| `OLDPPN` | `[1,3]` | `775` | the old `SYS` — `REFSTR` leaves `CURPRT` as it was |

Every PPN is a `COMMOD` symbol and every protection is a `REFSTR` line, and each
one is then confirmed against the pack. **The PPNs are octal**, and writing
`XPNPPN`'s `10` as a decimal C literal produced `[12,1]` — a directory that looks
entirely plausible, is not the one the monitor dumps crashes into, and would have
been caught by nothing but the comparison.

`CRASH.EXE` comes with `-C K` and has **no default**, because `ONCMOD` asks the
operator for it (`GETK4C`) and the MONGEN entry for an RP is `-1`, meaning ask.
Given the K, everything else is derived: `ONCMOD` turns it into blocks with
`LSH T1,BLKSPK` and then `ADDI T1,4 ;ALLOCATE 1 MORE PAGE FOR EXE DIRECTORY`, so
512K is 4100 data blocks — and `-C 512` reproduces the reference pack's
`CRASH.EXE` to the word: 524,800 words, 4110 blocks, protection `357`, status
`260000`, redundant RIB immediately after the last data block rather than at the
end of the allocation, because `REFSTR` creates it with `FILDO` as an ordinary
file. `HOMCRS`, `HOMK4C` and `HOMPUF` are written now too.

One disagreement recorded rather than resolved: `REFSTR` ORs `RIPDMP` into the
status word with the comment *"SHOW THAT FILE NEED NOT BE CONTIGUOUS"*, and the
reference pack's `CRASH.EXE` carries `260000`, without it. The artifact wins.

## Growing a directory

The last thing standing between this and ordinary use was arithmetic, not
knowledge: a UFD is one cluster, eight of its ten blocks hold entries, and 512
files filled it. Past that the writer refused by name. Everything needed to go
further was already there — the SAT allocator, the retrieval-pointer builder, and
a `create()` that had deliberately put the redundant RIB at the END of the
allocation *"so that a directory can grow into the blocks between"*.

**One cluster at a time, and the cluster after the last one first.** A directory
that grows repeatedly then stays a single extent with a single pointer whose count
goes up, instead of collecting one pointer per growth; only when that cluster is
taken does a second pointer appear. Both branches happen in practice and both are
in the suite: `put` allocates data as it goes, so growth during a fill is always
fragmented, while `mv` allocates nothing, so growth after a rename extends the
existing run.

**And the redundant RIB has to move**, which is where the bug was. Moving it means
writing a copy at the new end and zeroing the block it left — a block that still
looks like one of the file's RIBs goes on being excluded from the file's data, and
an unused entry slot has to be zero regardless. That is correct for a directory
this writer laid out, and wrong for the other two legal conventions in
[filesystem §5.2](filesystem.md): the monitor puts the copy immediately after the
last data block, `REFSTR` puts it in a trailing cluster. The suite's `[1,10]`
fixture is a directory whose last block holds entries, and the first version of
this zeroed them. **A writer must not assume the copy's position any more than a
reader may** — the same lesson, from the other side, and the test that had been
asserting the old refusal is what caught it.

The order of writes is the rest of it: SAT, then the new cluster zeroed, then the
new copy, then the old copy erased, and the primary RIB LAST. Until that last
write the directory is exactly what it was, one block of slack shorter. There is
no point in the sequence where a reader cannot walk it.

**TOPS-10 grades it, in both directions.** `make prove` now builds a pack with
`[1,2]` grown by t10fs to 520 entries and `[1,5]` left exactly full at 512, and
asks the monitor to read an entry out of a block growth added, create a file in
the slack growth left, and extend `[1,5]` itself. DSKRAT walks the result twice
and our reader has to list all 513 entries of the directory DEC extended. The
question "does the convention this writer adopted match theirs" has an answer that
is not this project's opinion.

## What is left

Nothing on the original plan. The eight phases are done, so are the four things
listed after them, and so is the one that came after those: a structure this
creates from nothing boots TOPS-10 to a command prompt.

What remains is a short list of real gaps in [HANDOFF](../HANDOFF.md): writing
across units is implemented but never validated by the monitor, the skeleton files
`REFRESH` would create and `mkfs` does not, and 140 blocks the monitor counts
differently from our SAT. The two claims this project used to decline — byte
identity with a monitor-written file, and a BACKUP restore under the emulator —
are both made now, at 35 of 40 RIB words with all five differences necessary, and
a save set BACKUP restores byte-identically.

## Rules that were recorded before they could be broken

Both were written down while this was still read-only, so that they would
constrain the design rather than be retrofitted to it. Both are in force now,
and both are argued in [design](design.md):

- **Exactly one mutation path.** `src/write.c` is it: `t10_image_write_block`
  has callers only there, plus `poke` in `cmd_word.c`, which writes words and
  knows nothing about files. `mkfs` is the other exception, and a narrow one —
  it creates a structure, so there is nothing to mutate until it has finished.
- **An independent checker.** `src/cmd_check.c` does not include `structure.h`
  or `write.h` and calls nothing in either. The job differs from s5fs's because
  the SAT is a bitmap rather than a chain, but the independence is the part that
  makes a clean check evidence rather than a tautology — and it has paid,
  repeatedly, including three times when the thing it caught was the test
  fixture inventing a value.
