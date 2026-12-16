# Validation

How correctness is established here, what has actually been established so far,
and what a maintainer can re-run.

## The standard

The bar is **byte fidelity**, not "it looks right" and not "our own checker is
happy". A tool that reads or writes a foreign filesystem has a large space of
outputs that pass every check you would naturally write and are still wrong, so
the checks have to come from outside the code being checked.

Three levels of evidence, strongest first:

1. **Byte-identical.** Build a structure with `t10fs`, build the same one under
   the real monitor, `cmp`. Nothing can argue with this.
2. **Accepted by native tools.** Let TOPS-10's own utilities validate what we
   wrote, and let the monitor mount it.
3. **Self-consistent.** Round trips, and a clean internal check.

Level 3 is the weakest and the easiest to fool — it is a tautology if the reader
and the writer share code, which is why the checker, when it exists, will share
none.

## The oracle

`~/tops10-in-a-box` is a running TOPS-10 under SIMH with a real 300 MB RP06
(`t10.dsk`). That makes all three levels reachable, which is a better position
than s5fs was in at the same stage.

**Copyright.** The TOPS-10 distribution, the disk image and the monitor sources
are usable locally for validation and **are never committed to this repo**.
`t10fs` is clean, original C. Every test fixture is built by the test suite, none
is copied out of an image. Nothing in `make test` reads the reference image; a
suite that needed it would be a suite only its author could run.

**Work on a copy.** `make oracle` copies the image before touching it. `repack`
opens its input read-only so the original is not at risk either way, but the rule
for touching the reference structure is a copy, and a target that quietly relies
on a tool being well-behaved is not worth the saved disk space.

---

## What has been established

### Level 3 — the word layer round-trips a real structure

**This is the phase-1 acceptance test, and it passes.**

```console
$ make oracle IMAGE=~/tops10-in-a-box/t10.dsk
copying ~/tops10-in-a-box/t10.dsk ...
size          315187200 bytes
blocks        307800
words         39398400
repacking le64 -> le64 ...
39398400 words: ref.dsk (le64) -> rt.dsk (le64)
IDENTICAL: the word layer round-trips the real structure
repacking le64 -> core -> le64 ...
IDENTICAL: cross-packing round trip
```

Every one of the 39,398,400 words of the reference structure is decoded through
`get()` and re-encoded through `put()`, and the result is byte-for-byte identical
to the original. Then the same image is converted to a packing with a different
stride (5 bytes per word instead of 8) and back, and *that* is byte-identical
too.

Two things this proves beyond "the codec works":

- **Nothing in the image sets the 28 bits outside the word.** `put()` masks to 36
  bits, so any container anywhere in the file with junk in its top bits would
  come back changed and `cmp` would fail. Byte identity over the whole image is
  therefore also a measurement of the container property — over 39 million words,
  not a sample.
- **The pluggable seam is real, not notional.** A packing with a different
  group size round-trips through the same code path with no caller changes.

This is the property the plan asks for before anything is built on top: *if that
is not byte-identical, nothing above it can be trusted.*

### Level 3 — an independent artifact agrees on the size

`t10fs repack -P dbd9` converts the reference structure into KLH10's dense disk
packing and produces **177,292,800 bytes** — byte-for-byte the size of
`T10-RP06.0-dbd9`, an unrelated RP06 image published in that format by someone
else. Two words in nine bytes is an unforgiving ratio; a wrong layout gives a
wrong size.

That is not proof the *bits* are right — for that, see the bit-position table
KLH10 publishes in `src/wfio.c`, which this implementation matches — but it is a
check that came from outside this project entirely.

### Level 3 — the suite, and the suite's own credibility

`make test` is 457 checks, sh + coreutils, every fixture built in the test --
including a whole TOPS-10 structure assembled with `poke` from the offsets in
`t10fs.h`, so the reader is tested against a fixture it did not produce and
nothing is copied out of a real image.
`make test-san` runs the same suite under AddressSanitizer and UBSan with
`abort_on_error` — which matters because by default ASan prints and exits 1, and
a check asking "did it fail?" reads that as an ordinary error return instead of a
finding. Leak detection is on.

`sh tests/mutants.sh` breaks the code on purpose, 154 ways, and requires
a **specific named check** to fail for each. A selection — the full run prints
every line:

```console
$ sh tests/mutants.sh
  killed le64 put byte order                by: repack le64->le64 byte-identical
  killed core packing loses bits 32-35      by: repack le64->core->le64 byte-identical
  killed dbd9 clobbers the shared byte      by: repack le64->dbd9->le64 byte-identical
  killed retrieval ptr tests RIPNUB         by: cat reads a file end to end
  killed SAT bits read from the wrong end   by: SAT free-space accounting
  killed CUP scaled by cluster, not supercluster by: ls lists a UFD
  killed unit-change pointer ignored        by: a file whose data is on the other unit
  killed RIBXRA read as a block number      by: a RIB chain that crosses units
  killed redundant RIB copy read as data    by: cat reads a file end to end
  killed unit sizes taken from unit 0       by: a pointer past the smaller unit is bounded by that unit
  killed SFD nesting unbounded              by: SFD nesting is bounded
  killed PPN parsed as decimal              by: PPN 9 is not octal
  killed check: no directory cycle guard    by: the MFD naming itself is walked once
  killed check: SAT never held against the files by: check catches a used cluster marked free
  killed check: per-cluster SAT listing uncapped by: the per-cluster SAT listing stops at ten
  ...
killed 97, survived 0
```

**Every round of this has found something**, which is the argument for doing it
at all. Five so far:

- The `repack refuses infile == outfile` check was passing for the wrong reason.
  The "will not clobber" guard refused first, so the aliasing guard was never
  reached and disabling it left the suite green. The check now passes `-f` so it
  tests what its name says.
- The `RIPNUB` mutant survived, because the fixture's retrieval pointers all had
  a zero checksum and so never collided with that bit — the exact collision that
  makes testing `RIPNUB` a bug in the first place. The fixture now carries a
  pointer whose checksum sets it.
- The PPN-parsed-as-decimal mutant survived: the test used `[1,9]`, and 9 fails
  under both readings. The fixture now has a directory at octal `[1,10]`, which
  a decimal parser looks for in the wrong place.
- A mutant that disabled the checker's per-file SAT reporting survived, because
  *detection* and *listing* had become separate code: the summary line says "not
  marked in the SAT" too, so the check asserting that text still passed. Two
  mutants now, one per site — and the split is why the listing could be capped
  without weakening the count.
- Two mutations turned out to be genuinely *equivalent* and are recorded in
  `mutants.sh` rather than left for the next person to rediscover: reading five
  bytes of an 8-byte container (masking makes it identical), and using a
  compressed file pointer where its super-cluster remainder belongs (they differ
  only for a unit this reader refuses anyway).

`make fuzz` is an optional corruption fuzzer (python3, not in CI). It fuzzes
four surfaces that fail differently: image *sizes* — empty, one byte, one short
of a block, one past; *argument* values at the edges a 36-bit machine has; a
whole TOPS-10 structure, built the same way the suite builds one, with its
metadata blocks corrupted; and the same structure with **one named field set to
one edge value** — the HOM block's geometry words, a RIB's size and allocation,
a retrieval pointer's count and cluster address. That last surface is the one
that finds things, and both real bugs here came out of it.

It has been verified to catch a real out-of-bounds read: with the `dump`
word-window clamp removed, it reports the UBSan finding within three iterations.

**And it has found one that was actually there.** `t10fs free` on a structure
whose HOM block had been corrupted:

```
CRASH struct iter=18 mode=1  free
  src/structure.c:920: runtime error: load of address 0x519000000e80 with
  insufficient space for an object of type 'uint64_t'
```

ONCMOD's `CMCWPS` derives the number of *words of SAT bits per block* from
`HOMSCU`, `HOMBSC`, `HOMBPC` and `HOMSPU` — four words that come off the disk —
and nothing bounded the result against the size of a block. A HOM block claiming
a 16,384-block unit makes it 456 words, and the SAT reader walks 328 words past
the end of the block it just read. On a normal build that returns whatever was
next in memory and the free-space total is quietly wrong; only the sanitizer
turns it into a failure, which is the argument for `make fuzz` building
sanitized.

`t10fs check` had **the same bug in its own copy of the arithmetic** — which is
what an independent second implementation is supposed to expose, and here did
not, because both were transcribed from the same monitor routine and inherited
the same missing bound. Independence catches a wrong *reading* of the source; it
cannot catch something the source does not say. Both are fixed, both have a
mutant, and the regression test breaks one HOM word and asserts each refuses.

That is the first bug the fuzzer found rather than confirmed.

**Then it was re-aimed, and found a second.** Random bytes in a metadata block
almost always produce a plausible value; the interesting inputs are the ones a
person would call obviously wrong. So the fuzzer now enumerates *named fields* —
`HOMSCU`, `HOMBPC`, `RIBSIZ`, `RIBXRA`, a retrieval pointer's cluster address —
and sets one of them to one edge value, naming the field in any finding:

```
CRASH field iter=44 HOMCNP := 100000101   free
  src/structure.c:895: runtime error: index 20 out of bounds for type 't10_unit [8]'
```

`HOMCNP` is the byte pointer that says how wide a retrieval pointer's *count*
field is. Widening it turns ordinary pointers into pointers whose count reads
as zero — which is the encoding of a **unit-change pointer**, whose low six bits
name the unit that follows. Six bits can say 63, COMMOD's `LIMNUS` really does
allow that many units, and this build handles eight. The SAT walk read
`st->units[20].nblocks` off the end of the array.

Two things are worth recording about it. The block walk was *safe*, because
`t10_clu_block` bounds the unit it is handed — the same value, checked on one
path and not the other, which is the argument for bounding a field where it is
decoded rather than where it is used. And `cmd_check.c` was safe too, because
its `rd()` checks the unit before touching an image: the independent
implementation caught this one, which is exactly what it is for and exactly what
it failed to do for the SAT width. Independence is worth something and is not
worth everything.

### The manifest, and what it is a fingerprint *of*

`t10fs manifest` records one line per file; `t10fs verify` diffs a structure
against one. The property that makes it worth having is that **the checksum is
over 36-bit words rather than bytes**, so it fingerprints the filesystem and not
the container. `make oracle` measures it on the real pack:

```console
fingerprinting it, and verifying that through a different packing ...
manifest: 3312 files and directories
0 differences
IDENTICAL: the same structure, five bytes per word instead of eight
```

The `core` copy shares no byte with the `le64` original — five bytes per word
against eight — and every one of the 3,069 files and 243 directories verifies.
A byte-wise checksum would have reported all 3,312 as changed.

It can also fail. One word poked into a 300 MB image:

```console
$ t10fs poke tweak.dsk 100000:5 777777777777
$ t10fs verify tweak.dsk ref.mf
! [10,7,SPEAR]SPRRET.EXE (contents differ)
1 difference
```

The directory count is one higher than `check`'s, and the difference is
definitional rather than a disagreement: `check` counts a directory when it
walks the ENTRY that names one, and the MFD is entered directly rather than
through an entry. The file counts match exactly.

### Level 3 — the structure reads, on three independent packs

One image is evidence, not a specification. There are now six, from three
sources, in two different container packings:

| image | packing | structure | unit | PPNs | files | free | |
|---|---|---|---|---|---|---|---|
| the reference RP06 | `le64` | `DSKB` | `DSKB0` | 16 | 811 | 11.9% | |
| `dskb.dsk` | `le64` | `DSKB` | `ONC312` | 20 | 1398 | 16.5% | |
| `dskc.dsk` | `le64` | `DSKC` | `HELLO` | 12 | 34 | 94.2% | |
| `tsu` | `dbd9` | `TSU` | `TSU0` | 8 | 126 | 72.2% | |
| `T10-RP06.0` + `.1` | `dbd9` | `DSKB` | `DSKB0`+`DSKB1` | 17 | 951 | 26.0% | one structure, two units |

The first three are SIMH images from two different TOPS-10 builds. The last three
are **KLH10** images, in KLH10's dense packing, fetched from
[a third party](https://github.com/gewtnet/tops10-disks) and verified against
their published SHA-256 — a different emulator, a different container format, and
a different person's TOPS-10.

`tsu` reads end to end, which is the result that matters: a structure written by
one emulator, stored in another emulator's packing, read by this code with
nothing between them. `DSKC` being 94% free and `tsu` 72% free are the checks a
storage-allocation decode that just answered "everything is in use" would fail.

The last row is a genuine **two-unit structure**, read as one. 607 of its 951
files have their RIB on unit 1 and were unreachable until multi-unit support
existed; it is also what found the three bugs below rather than passing quietly.

#### Findings from real artifacts

**A short file is not a broken one.** `T10-RP06.1-dbd9` holds 269,370 blocks
while its own HOM block describes 307,800: KLH10 writes a container only as far
as the highest block ever used. This reader refused to open it — a whole-image
precondition that was stricter than anything the format requires, since every
block read is bounded individually anyway. It now records the shortfall, reports
it, and reads everything that is there. The regression test truncates the suite's
own fixture.

**A structure's second unit has no MFD.** `HOMMFD` names a block within the
*structure*, and on unit 1 that block is on unit 0 — so following it landed on
whatever happened to sit at that offset and reported `block 115490 is not a RIB`,
which explains nothing. A lone unit 1 is now refused as "no unit 0", which is
what it actually is.

**The SAT skip was wrong, and it still added up.** Only the first data pointer of
`SAT.SYS` covers a RIB, because the RIB is on unit 0; the first multi-unit
rewrite skipped one per *unit*. That reads the wrong SAT block on every unit but
the first — and produces a plausible total, not an error. On this pack it gave
19,636 free clusters where the answer is 16,021. `ONCMOD.MAC` steps past the RIB
pointer once, *before* its per-unit loop, and reading that carefully is the only
thing that catches it.

**Directory entries have to resolve lazily.** A structure's MFD names every UFD
on every unit, so resolving each entry's compressed file pointer while reading
the directory made unit 0 unreadable *on its own* — it could not open even its
own files. An entry on a unit that was not supplied is now listed and marked, and
refused only if somebody asks for that file.

Every field decodes the same way on all six, and the C reader agrees with an
independent Python transcription of the same offsets, file for file.

`DSKC` being 94% free is doing real work in that table: a storage-allocation
decode that simply returned "everything is in use" looks plausible on the two
full packs, and only the near-empty one catches it. That is also why the suite's
own fixture has a SAT word that is neither all ones nor all zeros — with a
uniform word, the bit *order* inside it cannot be observed.

Cross-checks that are arithmetic rather than eyeball, and so cannot be satisfied
by a decode that is merely self-consistent:

- `HOMSCU` × `HOMBSC` = 307,800, the image's exact block count, from two fields
  that both had to be read correctly to agree.
- `HOMHOM` names blocks 1 and 10 as the HOM copies, which is where a scan of all
  307,800 blocks finds them.
- The three retrieval-pointer byte pointers give field widths of 12, 9 and 15
  bits — which sum to exactly 36.
- The HOM block's system-file table and the `[1,4]` directory agree on the RIB
  block of `SAT.SYS`, `HOME.SYS`, `SWAP.SYS`, `BADBLK.SYS` and `CRASH.EXE`, on
  all three structures. Those are two entirely different paths to the same
  numbers.

### Level 2 — TOPS-10 was made to write a file this reader could not read

Multi-RIB files were the one part of the format transcribed from the source and
never seen: **1,888 RIBs across all six sample structures have a zero `RIBXRA`.**
No file anywhere needs a second RIB, because a second RIB is not about size — a
single one holds 85 retrieval pointers of up to 4,095 clusters each — it is about
**fragmentation**, and distribution disks are written contiguously.

So one was made, by cornering the allocator on a copy of the reference structure:

1. Measure the free space with `t10fs`. It was 3,662 clusters in **15 runs**, one
   holding 96.7% of it — a file there can never need more than 15 pointers.
2. Rewrite the SAT with `t10fs poke` so the only free clusters are **320 isolated
   singletons**, no two adjacent. Nothing else is touched; marking free space as
   in-use is invisible to everything but the allocator.
3. Boot the image under SIMH and let TOPS-10 copy a 1,240-block file into it. The
   monitor now has no contiguous space and must spend one retrieval pointer per
   cluster.

TOPS-10 wrote `FRAG.TMP`, and it has what nothing else had:

```
RIBXRA           401000065425
  extended-RIB flag (DEC bit 0) = 1
  DESRBC  count of RIBs         = 1
  DESRBU  logical unit          = 0
  DESRBA  cluster address       = 27413   -> block 274130
```

Block 274130 is a RIB, with `RIBNAM` `FRAG`, `RIBEXT` `TMP`, `RIBPPN` `[1,2]`.
**The `RIBXRA` layout transcribed from `FILIO.MAC` decodes a real one correctly**
— including the extended-RIB flag and the RIB counter, which had never been seen
set.

#### And it found a bug that every sample had hidden

Reading the file gave the right bytes for 838 blocks and wrong ones after. The
second RIB's `RIBFLR` is 838; the first RIB's pointers cover 840 blocks. Two of
those blocks are not data — and only one of them is the RIB itself.

**TOPS-10 writes a redundant copy of every RIB, and both come out of the file's
own allocation.** That is what `RIBALC`'s "# OF BLOCKS ALLOCATED TO FILE
INCLUDING BOTH RIBS" has been saying all along. `FRAG.TMP` has four RIB blocks:
272450 and 274119 (both `RIBFLR` 0), 274130 and 274919 (both `RIBFLR` 838).

Nothing points at the copies, so they can only be recognised by reading them —
and not by their `CODRIB` word alone, because seven of this file's *data* blocks
carry `777777` at word 126. A RIB of this file is one whose `RIBNAM`, `RIBEXT`
and `RIBPPN` all match.

On every sample structure the copy happens to sit *after* the last data block, so
a reader that skips only the primary is right by luck. On a fragmented file it
lands in the middle. With the fix, the extracted file is byte-for-byte identical
to the one it was copied from:

```console
$ t10fs get work.dsk '[1,2]FRAG.TMP' frag.words     # 158208 words
$ t10fs get work.dsk '[1,4]SYSTEM.EXE' system.words # 158208 words
$ cmp frag.words system.words && echo identical
identical
```

That is the first level-2 evidence in this project: the monitor produced an
artifact, and this reader had to be corrected to agree with it.

### The structure carries its own documentation

With sub-file directories readable, `[10,7,MON]` on the reference structure turns
out to hold the monitor sources — including **`COMMOD.MAC`**, the file every
constant in `src/t10fs.h` was transcribed from. It had been on the disk all
along, inside a directory the reader could not name.

That makes a cross-check possible that needs nothing from the network. The copy
on the disk is V722, 22-Mar-88; the copy the header was written from came off the
`BB-JR93K-BB` tape, 704B, 1990. Comparing every symbol they both define:

```
on-disk COMMOD.MAC  : 328 symbols
trailing-edge copy  : 336 symbols
defined in both     : 327
DISAGREE            : 0
only in the newer   : ACCABC BAFELB DPEDSK HOMSDL HOMSIC LOGIC RIBELB RIBFLR ...
```

**Zero disagreements**, and the newer copy only adds — the same additive drift
measured between monitor 6.03 and 7.04. `XP MAXLVL,5` and `XP BLKSIZ,^D128` are
identical in both.

So the header is not merely transcribed from *a* source; it agrees with the
source found on the artifact it reads.

### Level 2 — TOPS-10's own checker agrees

`DSKRAT` is the era's damage-assessment program for exactly this filesystem, and
it is on the reference structure — in `[1,4]`, with its own help file in `[2,5]`,
which `t10fs cat` reads and which gives the recipe:

```
To run DSKRAT, you must be logged in as [1,2].  Type:
         .ASSIGN NAME STR
where "NAME" is the name of the file structure to  be  checked.   Then
type:
         .R DSKRAT

DSKRAT reports all lost blocks - marked in  the  SAT  block,  but  not
used;  free blocks - not marked as in use but in some file;  multiply
used blocks - in use by more than 1 file.
```

Those are the same three categories `t10fs check` computes. Run under the real
monitor, on a copy of the reference structure:

```
THERE ARE NO LOST CLUSTERS (MARKED IN USE, BUT IN NO FILE).
THERE ARE NO FREE CLUSTERS (NOT MARKED IN USE, BUT IN SOME FILE).
THERE ARE NO MULTIPLY USED CLUSTERS (BELONG TO MORE THAN ONE FILE).
END OF PASS 1  NO NEED FOR PASS 2
```

and on the same image:

```console
$ t10fs check t10.dsk
3069 files, 242 directories, 270900 blocks in files
SAT: 27090 clusters in use, 3690 free; files account for 27090 of them
clean
```

Agreement on a clean structure is worth less than agreement on a broken one:
two programs that both print "no problems" agree trivially if neither is
looking. So the same comparison was run again on a copy with two clusters
deliberately un-marked in the SAT and one marked but unused, using `t10fs poke`
to flip the bits.

DSKRAT:

```
FILE  1,1.UFD [1,1] CLUSTER 26436 ( =BLOCK 341454)  USED BUT NOT MARKED IN SAT
FILE  SAT.SYS [1,4] CLUSTER 3 ( =BLOCK 36)  USED BUT NOT MARKED IN SAT
TOTAL NUMBER OF LOST CLUSTERS = 1.
TOTAL NUMBER OF FREE CLUSTERS = 2.
```

`t10fs check`:

```
[1,1]: cluster 11550 (block 115500) is used but not marked in the SAT
[1,4]SAT.SYS: cluster 3 (block 30) is used but not marked in the SAT
2 clusters are used by a file but not marked in the SAT
1 clusters are marked in use that no file claims
```

DSKRAT prints octal, so `26436` is 11,550 and `341454` is 115,500. **The same
two files, the same two clusters, the same two block numbers, and the same
counts in all three categories** — including which *file* owns each damaged
cluster, which requires having walked the same retrieval pointers to the same
place.

Attributing the disagreement to the owning file is DSKRAT's idea, adopted here
after seeing its output: a bare cluster number tells a maintainer a structure is
damaged, and the file name tells them what they lost.

**Two checkers, agreeing on all three categories, with nothing in common but the
disk.** One was written in MACRO-10 by DEC and runs on the monitor that created
the structure; the other was written here from a transcription of that monitor's
source. "Files account for 27,090 of 27,090" is the same statement as "there are
no lost clusters", arrived at independently.

This is the first level-2 evidence for the checker, and the strongest evidence in
the project so far that the reader understands the format rather than merely
being self-consistent.

### The retrieval pointer checksum

For four phases this was the largest thing the project knew it did not know.
`COMMOD.MAC` describes the field — "CHECKSUM OF FIRST CHKNUM WORDS IN FIRST
BLOCK OF GROUP" — and defines neither `CHKNUM` nor the arithmetic. A reader can
ignore a checksum. A writer cannot, so phase 6 could not start without it.

`FILIO.MAC`'s `CHKST1` has it, and it is not a sum over CHKNUM words at all:

```
CHKST1: MOVE T4,STYCKP(T4)       ;the structure's own checksum byte pointer
        LDB  T3,[POINT 6,T4,11]  ;its SIZE field
        MOVNS T3                 ;negated, for LSH
        TLZA T4,770000           ;force P to 0 -- the byte is the LOW S bits
                                 ;...and skip the ADD on the first pass
CHKSM1: ADD  T2,T1               ;fold the byte back in
        LDB  T1,T4               ;take the low S bits
        LSH  T2,(T3)             ;shift them off
        JUMPN T2,CHKSM1          ;until nothing is left
```

A *folded* checksum, whose width is a property of the structure rather than of
the monitor. And the word it covers is the first **data** word the pointer
covers, not the first word of its first block: a file's allocation includes its
RIBs, the first pointer's group begins with one, and `REFSTR.MAC` names the
routine that fills it in "COMPUTE CHECKSUM FOR 1ST DATA BLOCK OF FILE".

Transcribed, then measured against the artifact **before any writer code
existed**:

```
RIPABC files skipped 160
pointers agree 666   disagree 0   (100.0%)
```

666 of 666, on the reference pack. The 160 excluded files are the ones whose
`RIBSTS` carries `RIPABC`, the monitor's own "always bad checksum" bit — so the
exclusion is the format's, not a fudge to make the number work.

Across all six sample packs the only remaining disagreements were **nine
pointers whose stored checksum is zero**. That is `CHECK0`, the value `REFSTR`
writes into a pointer when it allocates it and before there is data to compute
from. Since `cksum(0)` is itself zero, an unset checksum and a real one cannot be
told apart, so `t10fs check` does not report a stored zero — a rule taken from
the source, not from the wish for a clean run.

`t10fs cksum` exposes the arithmetic on its own, so the suite can check it
against values worked out from the listing rather than only against whatever the
writer produces.

### Level 3 — the writer, checked by something that did not write it

`t10fs put` and `t10fs del` are the first code here that changes a filesystem.
PLAN.md's acceptance test for the phase is one sentence — *every mutating flow
ends `check` clean* — and it is worth something only because `cmd_check.c`
re-derives the format from `t10fs.h` and calls neither `structure.c` nor
`write.c`. Three implementations of the format have to agree before a `put` test
passes: the writer makes the file, the reader reads it back, and the checker
accepts the structure.

On a copy of the 300 MB reference pack:

```console
$ t10fs put -a t10.dsk '[1,2]TENFS.TXT' hello.txt
[1,2]TENFS.TXT: 11 words, RIB at unit 0 block 242710
$ t10fs check t10.dsk | tail -2
SAT: 27091 clusters in use, 3689 free; files account for 27091 of them
clean
$ t10fs del t10.dsk '[1,2]TENFS.TXT' && t10fs verify t10.dsk before.mf
0 differences
```

Three of the things the writer does are invisible to a test that only reads the
file back, because the reader is perfectly happy without them — the redundant
RIB, the super-cluster placement, and the opening unit-change pointer. Each has
a test that asserts it directly, and a mutant that removes it. The super-cluster
one is the instructive case: the fixture's first free cluster is on a boundary
anyway, so removing the rule changed nothing and the mutant survived. The test
now marks a cluster in use first, so that the first free one is **odd**.

Turning the checksum verification on also found that the suite's own fixture
carried an invented checksum — the third time the checker has caught the tests
making a value up. See [the roadmap](roadmap.md).

### Level 3 — a directory that outgrows its blocks

A UFD is one cluster. Two of its ten blocks are the RIBs, so eight hold entries,
so 512 files fill it — and past that the writer used to refuse by name. Growth
takes one more cluster, which is the smallest thing the SAT can hand out, and
tries the cluster **after the last one first**: a directory that grows repeatedly
then stays one extent whose count goes up, rather than collecting a retrieval
pointer per growth.

Both branches are reached by ordinary use and both are in the suite, which is the
only reason to trust either:

| what the test does | which branch | why |
|---|---|---|
| 200 `put`s into a 3-block UFD | a new pointer each time | `put` allocates data as it goes, so the cluster after the directory is always taken |
| 100 `mv`s into the same UFD | the existing pointer's count | `mv` allocates nothing, so the next cluster is free |

```console
$ t10fs mkfs -c 1 -b 20000 -s GROW d.dsk        # one block per cluster: 64 entries
$ for i in $(seq 1 400); do t10fs put -a d.dsk "[1,2]F$i.TXT" f; done
$ t10fs ls -l d.dsk | grep '\[1,2\]'
[1,2]	800 words	9 blocks	RIB 96	dir
$ t10fs check d.dsk | tail -1
clean
```

Nine blocks from three, 400 files read back byte-identical, and `check` — which
requires `RIBALC` to equal the blocks the pointers cover — clean throughout.

**The bug was in moving the redundant RIB, and an existing test caught it.** This
writer puts the copy at the end of the allocation, so growing means writing it at
the new end and zeroing the block it left: a block that still looks like one of
the file's RIBs goes on being *excluded* from the file's data, and an unused entry
slot has to be zero anyway. All of that is right for a directory this writer laid
out and wrong for [the other two legal conventions](filesystem.md) — the monitor
puts the copy immediately after the last data block, `REFSTR` in a trailing
cluster. The suite's `[1,10]` fixture is a directory whose last block holds
entries, and the first version of this zeroed them. The check that had been
asserting the old refusal is what failed, which is a test earning its place twice:
once for the refusal and once for the feature that replaced it. It now asserts the
poked words are still there afterwards, and a mutant restores the unconditional
zeroing.

**The order of the writes is the rest of the argument.** SAT, then the new cluster
zeroed, then the new copy, then the old copy erased, and the primary RIB *last* —
so until that final write the directory is exactly what it was, one block of slack
shorter. Two failure sequences are tested rather than reasoned about, because
growth allocates *before* the file's data does:

| the disk has | what happens | afterwards |
|---|---|---|
| no free cluster | growth refused by name | directory untouched, `check` clean |
| three free clusters | directory grows, the file has nowhere to go | directory one cluster bigger, `check` clean, nothing leaked |

The second is the one worth having. A refusal that leaks a cluster is how "check is
clean" stops meaning anything, and this one does not: 1036 clusters in use before a
run of growths, 1085 after 48 more files — 48 for the files and exactly one for the
directory.

### Two holes the fuzzer found, at depth

`make fuzz` defaults to 100 iterations. At 400 and at 800 it found two aborts, both
predating this work and both the same shape: **a HOM-block word that sizes an
allocation**.

| the word | what it sized | what a damaged one asked for |
|---|---|---|
| `HOMBSC` x `HOMSCU` | `check`'s byte-per-block map of who claims what | 0x99120007e0 blocks — a 657 GB `calloc`, and an abort |
| `HOMSPU` | the writer's one-entry-per-SAT-block array | 64,432,901,903 SAT blocks on a 64-block unit |

Neither is a read past the end of anything — that was the earlier `wps > wpb`
guard, from an earlier fuzz run. These *ask for the memory*, and the second one is
the more instructive: a normal build answered `out of memory`, which is a true
statement about the allocator and the wrong thing to say about a disk. It now says
what is actually wrong, and the bound is the structure's own invariant rather than a
number chosen here — a SAT block is a block, so a unit cannot hold more of them than
it holds blocks.

Both bounds exist in two places, because `cmd_check.c` shares no code with the
reader and that independence is the point; each copy has its own mutant. The
checker's version matters for a second reason: without it the damage was still
noticed, as every file appearing unmarked in the SAT, which is a cascade of
consequences rather than the one cause.

The lesson recorded in [HANDOFF](../HANDOFF.md) is the transferable part: when a
field is added, ask whether anything multiplies it or allocates by it, and run the
fuzzer deeper than its default before concluding there is nothing there.

### Round trips that compare bytes

PLAN.md validates the front-end phase with one phrase — *round-trips compare
bytes* — so they do. On a copy of the 300 MB reference pack, taking the largest
source file on it:

```console
$ t10fs get  t10.dsk '[10,7,MON]COMMOD.MAC' orig.words
25182 words
$ t10fs cp   t10.dsk '[10,7,MON]COMMOD.MAC' 'CMOD2.MAC'
$ t10fs mv   t10.dsk '[10,7,MON]CMOD2.MAC'  '[1,2]CMOD2.MAC'
$ t10fs get  t10.dsk '[1,2]CMOD2.MAC' moved.words
$ cmp orig.words moved.words && echo identical
identical
$ t10fs rm   t10.dsk '[1,2]CMOD2.MAC'
$ t10fs verify t10.dsk before.mf
0 differences
```

A file copied, moved to another directory, read back byte-for-byte, and removed
to leave the structure content-identical to where it started — with `check`
clean at every step.

The interesting failure mode here is one bytes alone would not catch. A rename
has to change the name in **both** RIBs, because the redundant copy is
recognised by matching the primary's name, extension and PPN; change only the
primary and the copy stops being recognised and starts being read as *data*.
The file then reads back wrong at a point unrelated to the rename. There is a
test that reads the second RIB's name word directly, and a mutant that renames
only the first.

### The tape container, measured against another implementation's tape

> **`bk.tap` IS NOT A DEC ARTIFACT, and several claims below were written as
> though it were.** It was written by **`back10`**, Johnny Eriksson's host-side
> TOPS-10 BACKUP utility ([`back10.tar`](https://www.pdc.kth.se/~bygg/tops/)).
> Its save-set system-name word is `462231652660`, 7-bit ASCII for `LINUX` — and
> `back10` fills that field from `uname()`'s **`nodename`**, so that string is a
> hostname, not an operating system. Its `O_SYSNAME` block type and its
> five-characters-per-word ASCII encoding match `back10`'s `w_text()` exactly.
>
> The transcripts beside it in the image directory confirm it: every attempt to
> use a tape there failed. `bktest_transcript.txt` shows BACKUP answering
> `?BKPCOM Can't OPEN mag tape` to every command, and `tapeprobe_transcript.txt`
> shows `ASSIGN MTA0:` returning `?Device not assignable` with the reason —
> `Device is controlled by the MDA device` — because GALAXY's tape allocator held
> the drives. No tape was ever written by BACKUP in that emulator.
>
> What survives unaffected is the CONTAINER arithmetic: 2,720 bytes is 544 words
> in `core` packing, which is 32 words of header and 512 of data. That is a
> structural fact about the file and does not depend on who produced it. What does
> not survive is calling it "a real tape" or treating its field conventions as
> BACKUP's.

`t10fs tape` reads SIMH `.tap` framing and nothing above it. On `bk.tap`:

```console
$ t10fs tape bk.tap
6 records, 1 tape mark, 16320 bytes of data
record length 2720 = 544 core words
```

2,720 bytes divides exactly by five — the magtape convention of five frames per
word — into **544 words**, which is a BACKUP block: 32 words of header and 512
of data. That is a real cross-check of the container reading, arrived at without
interpreting a single field of the archive above it, and it is where this stops:
decoding the saveset is a different job and is not claimed. `mt.tap`, written by
something else, comes out at 548 words.

The suite builds its own `.tap` fixtures byte by byte, including one with an
**odd-length** record — padded to an even boundary, with the pad counted by
neither length. A reader that does not skip the pad reads it as the start of the
trailing length and misframes everything after it, and until the fixture had one
the mutant that removes the padding survived.

### The BACKUP save set, checked across media

`t10fs saveset` reads DEC BACKUP tapes. What it knows comes from `BACKRS.MAC`,
which documents the tape format in its own comments — and which is *on the
reference structure*, in `[10,7,BACKUP]`, and was read off it with this
project's own reader. So the specification arrived through the tool it
specifies, which is a closed loop of a nicer kind than usual.

The interesting validation is not that it lists the sample tape, but that both
files on that tape are **still on the disk they were saved from**:

```console
$ t10fs saveset bk.tap
DSK:[1,2]COMMON.EMP                           548 words
DSK:[1,2]LOCAL.MAC                            935 words
2 files in 1 save set
```

`COMMON.EMP` extracts **byte-identical** to the disk copy over every word the
tape holds. `LOCAL.MAC` does not — and the reason is the satisfying part:

```diff
  6a7
+ ;       CALL OUTSTR(STR)        TYPE AN ASCIZ STRING
  16c17
- 	ENTRY	OUTCHR,LSH,GETTAB,SLEEP,MSTIME,ILDET,DECPRT
+ 	ENTRY	OUTCHR,OUTSTR,LSH,GETTAB,SLEEP,MSTIME,ILDET,DECPRT
  36a39,42
+ OUTSTR:	HRRZ	T0,0(16)	;ADDRESS OF THE ASCIZ STRING
+ 	.OUSTR	(T0)		;TTCALL 3, = OUTSTR
```

The disk copy grew an `OUTSTR` routine, its `ENTRY` and its `OPDEF`, after the
tape was written. The tape is older. **A reader that were wrong would not
produce a coherent earlier version of the same file** — it would produce
rubbish, or rubbish after the first record. This is the strongest kind of
evidence available for an archive reader short of writing one back.

The record checksum is `BACKRS.MAC`'s `CHKSUM` — a 36-bit add and a 36-bit left
rotate by one, per word, over all 544, with the stored word zero throughout.
Every record of the sample tape carries `GF$NCH`, "no checksum was computed",
which is exactly why every `G$CHK` on it is zero: the tape says so rather than
the reader failing to find one. The suite therefore builds a record with a
**correct** checksum — computed by hand from the listing, independently of the
C — because two mutants (drop the rotate; sum the stored word in as well)
survived while the only test was that a *wrong* checksum gets noticed. Any
broken arithmetic notices a wrong checksum. Only the right one reproduces a
right checksum.

### Writing a save set, compared word for word with BACKUP's

`t10fs save` writes a BACKUP tape. It round-trips byte-identically through
`t10fs saveset` — but that is a weaker test than it looks, because there is one
transcription of the format and both commands read it, so they cannot disagree
with each other.

**The comparison below was labelled "against the same record BACKUP wrote". It
is not.** It is against `bk.tap`, which a Linux program wrote — see the warning
above. As a second implementation's output it is still worth something, and the
`A$FHLN` discrepancy it exposed was a real one; as evidence of what DEC's BACKUP
produces it is worthless, and two later conclusions were built on it and had to
be retracted. The column is renamed to what it actually is.

```
word  bk.tap (Linux)   t10fs wrote      meaning
   0  000000000004     000000000004     G$TYPE           same
   5  000000000727     000000000727     G$SIZ            same
   6  000000000051     000000000051     G$LND            same
  32  000001000012     000001000012     O$NAME control   same
  34  422471300000     422471300000       'DSK'          same
  36  305306200000     305306200000       '1,2'          same
  38  416371546636     416371546636       name           same
  41  426332000000     426332000000       'EMP'          same
  42  000002000037     000002000037     O$FILE control   same
   3  140000000000     040000000000     G$FLAG           (we compute checksums)
   4  000000000000     751713401235     G$CHK            (so we have one)
  48  000000001044     000000001045     A$LENG           (the file has grown)
```

Every structural word agrees. The three that differ are the three that should:
the sample sets `GF$NCH` to say it has no checksum and we compute ours, and the
file is one word longer than it was when BACKUP saved it.

#### The comparison caught an invented value

`A$FHLN` is the "fixed header length" attribute. Writing the true length there
is the obvious thing to do, and it is what this did — 30, the number of
attribute words. It is wrong, and the sample tape says so by writing **zero**.

`BACKRS.MAC`, on a restore:

```
        MOVE  T1,A$FHLN(P1)     ;GET LENGTH OF HEADER
        CAIGE T1,LN$AFH         ;IS THIS TAPE THE OLD FORMAT?
        JRST  RSTRI1            ;YES.  SKIP THE FILE ATTRIBUTE INFO
```

`LN$AFH` is 36 octal — 30. So thirty or more means "this is a new-format tape,
read the extended attributes", and a new-format `O$FILE` in that same source is
**200 octal words**, not the 31 being written here. Putting the true header
length into a 31-word block invites BACKUP to read attributes out of a block
that does not have them. Zero takes the old-format path, which is the path the
one tape known to be restorable by this exact BACKUP takes.

Nothing but a word-for-word comparison with a real artifact would have found
that: the value was plausible, self-consistent, and read back perfectly by our
own reader.

### Level 1 — TOPS-10 reads, lists, copies and checks what we wrote

The highest level of evidence this project defined for itself, and the one it
could not claim until now: **the operating system that owns the format reading a
file it did not write.**

`make interop` copies a bootable structure, writes a file into it with
`t10fs put`, boots TOPS-10 on the copy under SIMH, and hands the monitor the
questions. All of this is one command; the transcript below is its output.

**It reads it:**

```
.TYPE TENFS.TXT
HELLO FROM T10FS.
THIS FILE WAS WRITTEN BY A HOST TOOL,
NOT BY TOPS-10 ITSELF.
```

**It lists it**, with a date and a protection:

```
.DIRECT TENFS.TXT
TENFS   TXT     1  <057>   10-Aug-26    DSKB:   [1,2]
```

That listing used to read `<000>` and `(undated)`, because the writer left the
date and privileges words zero — the monitor reporting a blank RIB accurately
rather than rejecting the file. Both are written now, from `CLOCK1.MAC`'s
`THSDA` and `REFSTR.MAC`'s `RIBSET`; see below.

**And it follows a RIB CHAIN.** `make interop` fragments a copy of the reference
pack with `tests/fragment.sh` — ORing the SAT with an alternating mask, which
marks clusters and never frees one, so every file already there stays exactly
where it is and the free space becomes isolated single clusters — and then writes
a file needing 106 extents where a RIB holds 84. The target asserts `RIBXRA` is
non-zero before it boots anything, because the first version of this test was one
cluster short of chaining and would have gone on reporting a chain it never saw.

```
CHAIN.TXT spans two RIBs: RIBXRA = 401000065175

.DIRECT CHAIN.TXT
CHAIN   TXT  1050  <057>   11-Aug-26    DSKB:   [1,2]
.COPY CHAIN2.TXT=CHAIN.TXT
.DIRECT CHAIN*.TXT
CHAIN   TXT  1050  <057>   11-Aug-26    DSKB:   [1,2]
CHAIN2  TXT  1050  <057>   11-Aug-26
  Total of 2100 blocks in 2 files on DSKB: [1,2]
```

To make that copy the monitor walked 106 retrieval pointers across two RIBs,
followed `RIBXRA` from the first to the second — decoding it as a logical unit and
a CLUSTER, which is the thing a reader gets wrong — accepted every checksum, and
read 1048 data blocks. Reading its copy back with `t10fs` gives our file, byte
for byte. DSKRAT finds nothing wrong with any of it.

**It copies it**, which is the strong one. A copy means the monitor walked our
`RIBFIR`, followed our retrieval pointers, accepted our checksums, read every
data block, and then allocated a new file out of the same SAT we had marked:

```
.COPY TENFS2.TXT=TENFS.TXT
.DIRECT TENFS*.TXT
TENFS   TXT     1  <057>   10-Aug-26    DSKB:   [1,2]
TENFS2  TXT     1  <057>   10-Aug-26
  Total of 2 blocks in 2 files on DSKB: [1,2]
```

The first line is ours and the second is the monitor's own copy of it. They are
now indistinguishable in a directory listing.

**Its own checker passes the structure**, with our file on it:

```
.R DSKRAT
DSKB    BLOCKS PER CLUSTER = 10.        ANALYSIS BEGUN AT  12:42:45
THERE ARE NO LOST CLUSTERS (MARKED IN USE, BUT IN NO FILE).
THERE ARE NO FREE CLUSTERS (NOT MARKED IN USE, BUT IN SOME FILE).
THERE ARE NO MULTIPLY USED CLUSTERS (BELONG TO MORE THAN ONE FILE).
END OF PASS 1  NO NEED FOR PASS 2
```

**And the loop closes.** Back on the host, `t10fs` reads the copy *the monitor*
made and compares it with the file *we* made:

```console
IDENTICAL: the monitor's copy of our file matches our file
clean
```

We wrote a file; TOPS-10 read it and wrote its own copy of it; we read that copy
back and it is our file. There is no remaining step at which the two disagree
about anything.

#### What actually blocked this for a phase

Nothing about the filesystem. Two facts about driving SIMH, both recorded in
`tests/interop.exp` so the next person does not pay for them again:

- **`sleep` in expect does not read the spawned process.** Everything the
  monitor printed while the script slept stayed in the buffer and never
  appeared, so a script built out of sleeps looks exactly like a machine that
  booted and then ignored every command typed at it. `expect -timeout N
  { timeout {} }` drains as it waits; `sleep` does not.
- **Do not background the emulator and pipe a script into it.** A pipeline whose
  reader is waiting and whose writer has finished simply sits. Two of those were
  found still running four hours later, each holding the image open — which is
  also why their logs were empty.

And one about DSKRAT: it prints to the line printer, and an unattached LPT makes
it ask OPR for help forever. `ASSIGN TTY LPT` puts the report on the terminal.

#### What this does not establish, for the TAPE

**That BACKUP will read a tape `t10fs` wrote.** The disk writer has that
evidence and the tape writer does not, and the difference should not be glossed
over by the two sitting in the same document.

It is not pursued. Handing a tape to BACKUP is blocked before the tape is
involved: `MTA0:` exists on the running system but is "not assignable", because
TOPS-10 allocates tape drives through the operator. `MOUNT` queues a request —
the queue manager answers, so that much works — and it waits for `OPR`, which
crashes at startup here with a `GLXLIB` stopcode. Getting past that means
repairing a GALAXY installation, which would teach nothing about the format.

So the claim for the tape writer rests on the word-for-word comparison above,
and it is worth saying that this is not a consolation prize: the comparison is
what found `A$FHLN`, and a successful restore might well have hidden it, since
BACKUP would have taken the old-format path on the sample and the new-format
path on ours without either failing loudly.

### Level 1 — BACKUP restores a save set we wrote

> **Where this ended up, before the archaeology.** DEC's BACKUP restores a save
> set `t10fs save` writes with **no warnings at all**, and the files come back
> byte-identical: `SYSTEM.CMD` at 162 words in one record, `HELP.EXE` at 2048 in
> five. Getting there needed four fields nobody had read the source for —
> `F$RDW`, the 256-word first-record clamp, `A$LENG` in *bytes*, and `A$MODE` —
> and cost four retracted conclusions, all of them from trusting output instead of
> source. The rest of this section is that history, kept because the method
> failure is more instructive than the fix.

This test was forbidden. HANDOFF said not to attempt it, because `MTA0:` was
"not assignable" — TOPS-10 allocates tape drives through the operator, and OPR
crashed at startup. The first half of that is false:

```
.ASSIGN MTA0:
MTA0 assigned
.ASSIGN MTA:
MTA1 assigned
```

on a pack carrying no GALAXY software at all. Tape allocation never depended on
OPR. What happened originally is that OPR crashed and a tape failed in the same
session, and the two were joined into an explanation that then became a
prohibition. Running it produced findings the existing word-for-word record
comparison could not reach, because that comparison covers the parts that are
right.

**What BACKUP does with our save set.** `PRINT TTY:` after `TAPE MTA0:` and
`REWIND`:

```
!Start of save set on , reel
System  Unknown monitor  APR#0
Unknown BPI 9 track ...  BACKUP  tape format 0
 SYSTEM CMD     137588716       <702>   ...  DSK:    [0,0]
 HELP   EXE     0               ...
End of save set on , reel
```

It finds the save set, its start and end markers, and **both file names,
correctly**. Everything it says *about* them is wrong: the PPN reads `[0,0]`, the
protection `<702>` or `<000>`, the dates are garbage, and the system header is
"Unknown monitor / tape format 0".

**And a restore half-works, which is the useful part.** `[0,0]` cannot be used as
a filter — TOPS-10 rejects it outright with `?SCNIPJ Improper project number 0` —
so the input side has to wildcard and the output side name a real directory:

```
/RESTORE DSK:*.*[1,2]=DSK:*.*[*,*]
%BKPSCE Size copy error  DSK:SYSTEM.CMD[1,2]
%BKPPBR Prior block repeated rewriting from DSK:[0,0]HELP.EXE (BLOCK=1)   (x3)
%BKPSCE Size copy error  DSK:HELP.EXE[1,2]
"Done
```

| file | words | records | restored |
|---|---|---|---|
| `SYSTEM.CMD` | 162 | 1 | **contents exact** — `TYPE` shows the file verbatim |
| `HELP.EXE` | 2048 | 5 | **1 block of 16** — truncated |

So a file that fits in one save-set record comes back byte-correct, and a file
that spans records does not.

#### The controls, and what they took away

Almost everything the first pass concluded from BACKUP's output was wrong,
because the output was never checked against a known-good input. Three separate
observations turned out to be confounded, and each was corrected by a control
that should have been run first.

**`PRINT`'s garbage is not about our tape.** The conclusion was "the PPN reads
`[0,0]`, the protection `<000>` and the dates are nonsense because `t10fs save`
fills four of 31 attribute words". Then BACKUP was pointed at **its own tape**:

```
 COMMON EMP     202910868       <777>   5iJuls]KP]N%]Jn{]&  ...  DSK:  [0,0]
 LOCAL  MAC     -183197631      <073>   25-Sep-139
System  Unknown monitor  APR#0 ... BACKUP  tape format 0
```

Same `[0,0]`, same nonsense, same `Unknown monitor`, and the same 100 ×
`%BKPIBL`. `PRINT` in this environment is broken for **any** tape, so it was
never evidence about the writer.

**`%BKPSCE Size copy error` is not ours either.** It appears on a DEC-written
tape restored in the same session.

**And multi-record restore truncates for DEC's tapes too**, which is the finding
that closes the investigation. Both tapes restored into empty directories that
exist, one session:

| file | words | expected | restored |
|---|---|---|---|
| `COMMON.EMP` — DEC's tape | 548 | 5 blocks | **2** |
| `LOCAL.MAC` — DEC's tape | 935 | 8 blocks | **4** |
| `SYSTEM.CMD` — ours | 162 | 2 blocks | **2** ✓ |
| `HELP.EXE` — ours | 2048 | 16 blocks | **2** |

So BACKUP here truncates every multi-record restore regardless of who wrote the
tape. **No defect in `t10fs save` has been demonstrated.** What has been
demonstrated is that restore fidelity cannot be measured in this environment
until whatever breaks it for DEC's own tapes is understood.

#### What survived

- **Tapes assign with no operator software.** Unaffected by any of this, and it
  is what makes the rest of these tests possible at all.
- **BACKUP reads our save set** and lists both files by name.
- **A single-record file restores exactly** — `SYSTEM.CMD`, verified by `TYPE`
  showing the file verbatim, and by its restored block count.
- **`A$ALLS` was in the wrong units and is fixed.** This one is independent of
  the broken oracle: a DEC tape carries `1044` octal in *both* `A$LENG` and
  `A$ALLS` for a 548-word file, so allocated size is in words. This wrote the
  RIB's block count. The correction comes from comparing artifacts, not from
  BACKUP's output.
- **One real difference remains, unexplained**: `%BKPPBR Prior block repeated`
  appears three times on our multi-record file and not at all on DEC's. Cause
  unknown. It is the only signal left that distinguishes our tape from theirs,
  and it is recorded as open.

#### Then the source explained it, and both tapes

Reading `BACKRS.MAC` rather than BACKUP's output turned the whole thing around.
Two fields, and the reason neither had worked alone:

- **`NORMAL` clamps a new file's first record to 400 octal = 256 data words.**
  Anything beyond that is discarded by the READER, whatever the writer put there.
- **`CNTFIL` places a continuation record's data from `F$RDW`** — "relative data
  word of file" — via `ASH T1,-7 / AOS T1`. Zero means "block 1", so with it
  unwritten every record lands on the same block.

`F$RDW` had been dismissed earlier *because it is zero on a DEC-written tape*.
That inference was backwards: it is zero there, and DEC's tape is exactly what
does not restore. Modelling `CNTFIL`'s arithmetic against the measurements
reproduces every observation:

| tape | records (F$RDW, words) | model | observed |
|---|---|---|---|
| DEC `COMMON.EMP` | (0,471) (0,77) | 2 blocks, 0 warnings | 2 blocks, none |
| DEC `LOCAL.MAC` | (0,471) (0,464) | 4 blocks, 0 warnings | 4 blocks, none |
| ours, before | (0,472) (0,512)×3 (0,40) | 3 warnings | 3 warnings |
| ours, fixed | (0,256) (256,512) … | **16 blocks, none** | **16 blocks, none** |

**Both changes were required**, which is why the cap alone did nothing earlier and
why dropping it was also wrong: capping without `F$RDW` moves the misplacement
around, and `F$RDW` without capping leaves a gap the reader has discarded.

#### And it restores byte-identically

With both in place, DEC's BACKUP restores what `t10fs save` wrote, and the result
is compared against the originals on the host:

```console
$ t10fs get -f t10.dsk '[1,4]HELP.EXE' orig.exe        # 2048 words
$ t10fs get -f tape.dsk '[10,1]HELP.EXE' restored.exe  # after BACKUP RESTORE
$ cmp orig.exe restored.exe && echo identical
identical
```

`HELP.EXE` at 2048 words in five records, and `SYSTEM.CMD` at 162 in one, both
byte-for-byte. **A save set this project wrote now restores correctly under DEC's
own archiver — which its own tapes, in this environment, do not.**

#### And then the size copy error, from the same source

`%BKPSCE` appeared on DEC's tape too, so it was written off as not ours. It was
ours. `CNTFIL`'s size check compares the restored file against `CWSIZE`, and
`CWSIZE` is built like this:

```
MOVE  T1,A$LENG(T4)  ;GET LENGTH IN BYTES
MOVE  T3,A$MODE(T4)  ;GET MODE FROM TAPE
CAIG  T3,.IOASL      ;SEE IF ASCII
IDIVI T1,5           ;CALCULATE LENGTH IN WORDS
```

**`A$LENG` is in bytes**, and `A$MODE` decides whether that means five 7-bit
bytes to the word. This wrote words and left `A$MODE` zero — and zero is
`.IOASC`, so BACKUP divided by five and expected a file one fifth the size.

BACKUP's own writer is the specification, and it fills four fields from the RIB:

| field | from | ours before |
|---|---|---|
| `A$MODE` | `RIBPRV`'s `RB.MOD` | **0** |
| `A$BSIZ` | 36, or 7 in an ASCII mode | always 36 |
| `A$LENG` | `RIBSIZ`, ×5 in an ASCII mode | words |
| `A$ALLS` | `RIBALC` × 128 — the ALLOCATION | block count, then length |
| `A$PROT` | the protection | unwritten |

`.IOASC==0`, `.IOASL==1`, `.IODMP==17` come from DEC's `UUOSYM.MAC` rather than
from inference.

**With all of it right, the restore is silent:**

```
/RESTORE DSK:*.*[3,3]=DSK:*.*[*,*]
!0,0    DSK
"Done

SYSTEM  CMD     2  <772>   12-Aug-26    DSKB:   [3,3]
HELP    EXE    16  <772>   12-Aug-26    7(100)
```

No `%BKPSCE`, no `%BKPPBR`, correct block counts, and both files byte-identical
to the originals on the host — 1,296 and 16,384 bytes. **DEC's BACKUP restores a
save set this project wrote with no complaint at all.**

#### `bk.tap` is not a control, and BACKUP is not broken

The previous version of this section said BACKUP "does not manage" its own tape
and "violates its own reader's rule" — that DEC's archiver could not read DEC's
archive. That is a large claim on thin evidence and it does not survive.

**`bk.tap` cannot have been written by the BACKUP whose source is on this disk.**
Its writer, quoted above, multiplies the word count by five for an ASCII-mode
file. `bk.tap`'s `COMMON.EMP` carries `A$MODE` 0 (ASCII), `A$BSIZ` 7 (7-bit
bytes, consistent with ASCII) and `A$LENG` 548 — with 548 words of data actually
on the tape. This BACKUP would have written 2740 there. It did not write this
tape.

It is not an old `t10fs` tape either: that wrote `A$BSIZ` 36 and `A$ALLS` in
blocks, and `bk.tap` has 7 and 548.

So `bk.tap`'s provenance is unknown, and **every conclusion drawn from treating
it as "what BACKUP produces" was unsound** — including the claim that BACKUP
mis-reads its own output. Two things follow:

- Its errors under a normal-mode restore are the expected result of reading a
  tape that lacks system-dependent fields. `BACKUP.HLP` says distribution tapes
  are made in **interchange** mode precisely "to avoid including system dependent
  data", and `BACKRS` skips the size check for them (`SKIPE S.INTR`). Read in
  interchange mode with a save-set name, `bk.tap` restores **with no errors** —
  though still truncated, which remains unexplained and is now a question about
  that artifact rather than about this project.
- **The correctness of `t10fs save` does not rest on `bk.tap` at all.** It rests
  on following BACKUP's own writer, field for field, and on the result: a silent
  restore and byte-identical files. That evidence is independent of whatever
  `bk.tap` is.

#### What was tried and is not the answer

- **A 256-word cap on the first record.** `BACKRS`'s `NORMAL` reads
  `CAILE P1,400 / MOVEI P1,400`, which is octal, so 256 words — and we wrote up
  to 472. A cap was added and the warnings vanished. **That was confounded**: the
  restore target already contained those files from an earlier run, so BACKUP was
  superseding rather than creating. Under a clean test the cap changes nothing,
  and a DEC tape carries 471 words in its own first record, which the reading
  forbids. The contradiction was visible at the time and explained away instead
  of believed. The cap is removed.
- **`F$RDW`.** Zero in every record of a DEC-written tape, so not writing it
  cannot be the cause.

### The date, and why it is not guesswork

TOPS-10's date is 15 bits, and `CLOCK1.MAC` says how:

```
THSDA:: MOVE T1,LOCYER / SUBI T1,^D1964 / IMULI T1,^D12
        ADD  T1,LOCMON / IMULI T1,^D31  / ADD  T1,LOCDAY
        SUBI T1,^D32   / MOVEM T1,THSDAT
```

Every month is 31 days long whether it is or not, which is what makes the
arithmetic reversible without a calendar. Where it goes is `RIBSET`'s business,
and the odd part is worth stating: **the high three bits of the date are stored
twice**, once as part of the 15-bit value at bits 21-35 of `RIBEXT`'s right half
and again at bits 18-20. That looks like a transcription error until you decode
a real RIB and find them duplicated there too.

Checked against the artifact before a line of it was written. `[1,2]1.FOR` on
the reference pack carries `465762,,555313` in `RIBEXT` and `057055645313` in
`RIBPRV`:

```
RIBEXT RH = 555313 -> high3=5 low12=5313 -> date15=23243
   decodes to 2026-06-25
RIBPRV low 12 = 5313  (same as RIBEXT's low 12: True)
RIBPRV bits 0-8 (protection) = 057
```

25 June 2026 is when that pack was built, and `057` is the protection `DIRECT`
reports for it. Two independent fields of a real file decoding to the right
answer is what made it safe to write them.

`RIBPRV`'s time field is **eleven** bits, not twelve — `t10fs.h` has it as
"0-8 access, 9-12 mode, 13-23 creation" — and `RIBSET`'s `LSH T1,^D12` lands
minutes at 13-23 only because a count of minutes never reaches 2048. Masked to
eleven here, so it cannot reach into the mode field.

### TOPS-10 mounts a structure `t10fs` created

```
System File Structures:
Name    Free    Mount
DSKN    307540  0
DSKB    36370   2
```

`DSKN` is a structure `t10fs mkfs` made from nothing, attached as a second RP06
and found by the monitor at startup. `DSKB` is the system disk.

**Getting there took three findings, and every one of them came from the monitor
refusing.** A structure can be perfectly readable by everything in this project
— `check` clean, files written and read back — and still be something TOPS-10
will not touch. Nothing here could have predicted which fields mattered; the
boot messages named them one at a time.

**1. `% Unit RPA1 foreign pack mounted (considered offline)`, `Type = unknown`.**

ONCMOD's `CHKVSY` reads `HOMVSY` and requires it to say `TOPS-10`:

```
        CAMN T1,[ASCII .TOPS-.]   ;IS IT 'TOPS-10'?
        CAME T2,[ASCII .10   .]
        JRST CHKVS2               ;NO
```

The awkward part is the packing. `HOMVID`, `HOMOWN` and `HOMVSY` are twelve
characters each, stored as **four seven-bit bytes per word** at the positions
`VOLPTT` gives — `POINT 7,0,17 / POINT 7,0,9 / POINT 7,0,35 / POINT 7,0,27`,
which is bits 11-17, 3-9, 29-35, 21-27, in that order. COMMOD calls them "12
PDP-11 BYTES". It is neither SIXBIT nor the five-per-word ASCII the rest of the
format uses, and decoding a real pack with the obvious layout gives rubbish.
With `VOLPTT`'s pointers the reference pack reads `DSKB0`, `SYSTEM`, `TOPS-10`.

**2. `% System search list errors:` with both structures at position 0.**

`HOMSRC` is "LOGICAL POSITION OF THIS STR IN 'SYS' SEARCH LIST (0...N); -1 MEANS
NOT IN SYS SEARCH LIST". Zero is a *position*, not an absence — so a new
structure that leaves it zero is claiming first place next to the system disk.
A created structure is not in the system search list, and says so with -1.

**3. `% Unit RPA1 - both BAT blocks are bad`.**

The bad-allocation table. `LBOBAT` is 1, so they sit one block past each HOM
block — blocks 2 and 11. An empty one is four words, and the one `mkfs` writes
is word for word what a real pack carries: SIXBIT `BAT`, then `777606,,000004`,
where `777606` is −122 and 122 is `BLKCOD` minus `BAFREG` — computed here rather
than copied.

With those three, the boot is silent and the structure is mounted.

**One number does not agree**, and it took the skeleton files to see what it
was. The monitor reported 307540 blocks free where our SAT contained 307680 —
140 blocks — and the SAT looked unchanged, so it seemed to be counting
differently. It is not: **it is allocating inside the swapping area.**

Diffing the SAT of a freshly created pack against the same pack after a boot,
cluster by cluster, shows exactly three changes that are not ours: the monitor
put `AVAIL.SYS` at block 38480 and freed the two clusters at 38490–38509. All
three are inside the region `HOMK4S` and `HOMSLB` hand to swapping, which the
SAT marks in use.

This had been happening on every boot. It could not be *seen* until `mkfs`
learned to make `SWAP.SYS`, because until some file claimed those clusters the
checker could only say "in use, and claimed by nobody" — which is also what a
swapping area legitimately looks like. Now it says

```
  unit 0 block 38480 is claimed twice; [1,4]AVAIL.SYS is one of the claimants
  [1,4]SWAP.SYS: cluster 3849 (block 38490) is used but not marked in the SAT
```

which is a statement someone can act on — and acting on it fixed it.

**The swapping area was in the wrong place, and "wrong" is precise.** A SAT block
maps `cps` clusters, so a unit falls into `spu` regions of `cps*bpc` blocks each,
and on the reference pack **every SAT block sits inside the region it maps, at
its first cluster**:

| SAT | at block | its region starts at |
|---|---|---|
| 0 | 20 | 0 |
| 1 | **38480** | 38480 |
| 2 | 76960 | 76960 |
| 3 | 115440 | 115440 |
| 4 | 173130 | 153920 |
| 5–7 | 192400, 230880, 269360 | the same |

`38480` is where the monitor put `AVAIL.SYS` on our pack. Our swapping area —
about one region's worth, placed immediately after the front matter — was lying
on top of the start of region 1.

A region is `nclu/spu` clusters and the swapping area is `nclu/8`, so when `spu`
is 8 they are the same size and there is exactly **one** place a contiguous area
that big fits without covering a region start: one cluster past one. `mkfs` puts
it there now, mid-unit. And the reference pack shows the same tension resolved
the same way from the other side — its swapping area runs from block 134672 to
173127, and its SAT 4, which "should" be at 153920, was moved to **173130, just
past the end of it**.

With the area moved, the monitor allocates `AVAIL.SYS` at block 3070 — ordinary
first fit, right after the files — and **`check` on a booted pack is clean**. No
blocks claimed twice, nothing used but unmarked. The oldest unexplained number in
the project is closed.

**And it boots.** `make bootable` runs `mkfs`, one `mkdir`, four `put`s and
`mkboot`, and `make boot-test` starts the result under SIMH; TOPS-10 comes up on
it to a command prompt. Two things stood between a *mountable* structure and a
*bootable* one, and neither is visible in the format:

- **`HOMPT1`.** The HOM block's copy of the MFD's first retrieval pointer, and
  the only route the monitor has into any directory: `FILFND`'s `UFBLP2` takes
  it from `STRPT1` — loaded once at mount from `HOMPT1` — and `SETFST` turns its
  cluster address into a block with no other input. Zero there is a read of
  block 0, which `FILIO`'s `UUOPWY` stops the job for with `IBZ`, "I/O to Block
  Zero". Every user program died and the monitor itself did not, because `BOOT`
  had opened its files before any of this. `check` compares it now.
- **`055` on the files.** A job runs as `[2,5]`; against `[1,4]` neither its
  project nor its programmer number matches, so `PRVFIL`'s third field applies —
  `7`, `PR.NAF`, no access — and the answer is `?Lookup error 2`, `PRTERR`.
  281 of the 295 files in `[1,4]` on the reference pack carry `055`.

The address of `UUOPWY` was found without an emulator: `STOPCD` expands to
`XCT [NAME:: PUSHJ P,DIE / SIXBIT /NAME/ / type]`, so searching `SYSTEM.EXE` for
`SIXBIT "IBZ"`, mapping the file word through the `.EXE` directory, and then
searching for the `XCT` of the literal gives it. See
[HANDOFF](../HANDOFF.md).

With both fixed, `make boot-test` gets this — a monitor at command level,
answering, and then loading and running a user program out of `SYS:`:

```
KS10 00:55:45 CTY system 4097
Connected to Node CENTRA(0) Line # 42
.DAYTIME
Tuesday 11-Aug-126 :55:56

.R LOGIN
[LGNJSP Other jobs same PPN]
Job 2  User OPSER  [1,2]
Logged-off CTY  at  0:56:36  on 11-Aug-126
Runtime: 0:00:00, KCS:0, Connect time: 0:00:50
Disk Reads:133, Writes:0, Blocks saved:0
```

`R LOGIN` is the strong line. `LOGIN.EXE` was written by `t10fs put` into a
`[1,4]` made by `t10fs mkdir` on a structure made by `t10fs mkfs`, and the
monitor found it, checked its protection, walked its RIB and retrieval pointers,
read 133 blocks and ran it. `126` for the year is the emulated front-end clock,
not anything on the disk.

### The bug only a wildcard could find

`mkfs` left `RIBUFD` — the RIB block of the directory a file appears in — zero in
everything it created. **Nothing in this project noticed.** Both readers find a
file through its directory *entry*, so neither needs the field; `check` had no
opinion about it; the reference pack has it filled in but nothing compared that
column. Files written by `put` had it right all along, because `write.c` sets it.

TOPS-10 noticed, the first time anything asked for a wildcard:

```
.R DIRECT
*SYS:*.EXE
RIB error on DSKB0:[1,4].UFD[1,1]
%WLDLKP RIB or directory read error directory DSKB:[1,4]
```

A plain lookup of any one of those files worked, and still does — which is why
the system booted, ran programs and passed every check with the field empty. With
it filled in:

```
.R DIRECT
*SYS:*.EXE

SYSTEM  EXE  1236  <057>   11-Aug-26    704(33461)      DSKB:   [1,4]
INITIA  EXE    52  <055>   11-Aug-26    12(343)
LOGIN   EXE   132  <055>   11-Aug-26    65(3010)
PIP     EXE    52  <055>   11-Aug-26    33D(546)
DIRECT  EXE   136  <055>   11-Aug-26    7A(503)
...
  Total of 1888 blocks in 11 files on DSKB: [1,4]
```

### The file list, and how it was arrived at

`BOOT_MIN` is four files — `SYSTEM.EXE`, `SYSTEM.CMD`, `INITIA.EXE`,
`LOGIN.EXE` — and that is enough to reach a command prompt and run a program.
It is not enough to be quiet: `INITIA` logs out, the TTY stomper does not start,
and `SYSTEM.CMD` asks for a program that is not there.

`BOOT_OPR` is the rest, and **every entry in it was added because a boot named
it out loud**, one round trip at a time:

| the machine said | so | which then wanted |
|---|---|---|
| `Can't read SYS:SYSJOB.INI` | `SYSJOB.INI` | `FILDAE ACTDAE DAEMON QUASAR MIC` |
| `INTTNF SYS:TTY.INI not found` | `TTY.INI` | `OPR`, since it makes the CTY a GALAXY console |
| `?OPSER.SAV not found` | `OPSER.EXE` | |
| `?OPR.SAV not found` | `OPR.EXE` | |
| `? GLXINI - Unable to obtain run-time system` | `GLXLIB.EXE` | |

The last one is the only entry that did not name its own file, and it did not
need guessing either: `GLXINI.MAC` prints that message when a `GETSEG` of
`OTSNAM` off `SYS:` fails, and four lines of `GLXMAC.MAC` give
`OTSNAM==SIXBIT /GLXLIB/`. Reading the source beat trying files.

With those thirteen the boot is **silent** — no `?`, no `%` — and the CTY comes
up as an operator console with `%%TTY STOMPER - Starting` rather than
`Not starting`. Which also means the CTY belongs to OPR from then on, so the
monitor commands the boot test types go to OPR instead; both arrangements are
correct and the test prints what answers rather than asserting who did.

### A created structure, with a real disk's geometry

`t10fs mkfs` writes a structure — TOPS-10 calls it REFRESH. It cannot be judged
by anything that trusts the HOM block, because it *writes* the HOM block, so the
test is `t10fs check`, which re-derives the format from `t10fs.h` and shares no
code with it, and then putting files into what it made.

The evidence that it got the geometry right is sharper than that. Only three
numbers matter, and only one is a choice:

| | | |
|---|---|---|
| blocks per cluster | a **choice** | the ONCE dialogue asks the operator; every sample pack uses 10 |
| blocks per super cluster | set equal to the cluster | which all five real packs do, and which makes every cluster boundary a legal RIB address |
| SAT blocks per unit | **computed** | ONCMOD `GETSPU`: `nclusters / (MXSADA * 36) + 1`, `MXSADA == 118` |

Asked for an RP06's 307800 blocks, it writes:

```
BSC 12   SCU 74074   BPC 12   SPU 10        (octal)
```

and a real RP06 reads `12 74074 12 10`. **Word for word.** 30780 clusters over
118×36 is 7, plus one is 8. A formula transcribed out of the ONCE dialogue,
reproducing a real disk's geometry exactly, is the same class of evidence as the
byte-identical round trip in phase 1 — with the difference that this one was
predicted before it was measured.

The suite tests the *boundary* rather than one value, because that is where a
transcription error hides. `MXSADA` is 118 words, not the 128 a whole block
holds, so the answer changes at 4248 clusters and not at 4608. A structure of
5000 clusters wants two SAT blocks under either number and proves nothing — the
mutant swapping 118 for 128 survived against it. The test now uses 4300
clusters, which lies between the two thresholds.

What it does not invent: cylinders, tracks, sectors, unit types, bad-block
tables, swapping space, a search list. A structure that holds files needs a HOM
block, a SAT and an MFD; the rest is the monitor's furniture, and writing it
would mean inventing facts about a drive that does not exist. Nor has TOPS-10
been asked to mount one — that needs the ONCE-only structure dialogue, the same
operator-services territory that blocked the tape.

### The bug only the monitor could find

`t10fs mkdir` makes a directory, and the first one it made on the reference pack
listed correctly under `DIRECT`:

```
.DIRECT [27,100]
INDIR   TXT     1  <057>   10-Aug-26    DSKB:   [27,100]
%WLDLKE RIB or directory read error file DSKB:[27,100]IV:=2*.FHA
%WLDLKE RIB or directory read error file DSKB:[27,100]J670F..@S)
%WLDLKE RIB or directory read error file DSKB:[27,100]D18<MT.B18
```

Our file is there, and then a screen of rubbish. `IV:=2*` is SIXBIT out of some
earlier file's account string: the monitor was reading **stale blocks inside the
new directory's own allocation** as directory entries.

Allocation is by cluster. A one-block file on a ten-block-cluster pack owns
eight blocks it never fills, and the writer wrote only the ones the data
reached; the rest kept whatever the disk had before. **This project's reader is
structurally incapable of noticing** — it stops at `RIBSIZ`, so the stale blocks
are outside everything it looks at. So is the checker: an allocation the SAT
agrees with is clean whatever the blocks contain.

The fix is a line: write every block between the two RIBs. The interesting part
is why nothing here could have caught it.

**The suite's only structure fixture had one block per cluster.** With `bpc` of
one, an allocation is exactly the blocks needed and a spare block cannot exist.
Every real pack has more — the reference has ten. So the suite had a systematic
blind spot shaped exactly like this bug, and no amount of testing within it
would have helped.

There is now a **two-block-cluster fixture**, built the same way as the others,
with a test that pokes a recognisable value into the block that will become the
spare and requires it to come back zeroed. The mutant that restores the old loop
dies against it. That fixture is worth more than the one bug: it is the first
time this suite has exercised the geometry every real pack actually has.

### The two RIBs, side by side

`make interop` leaves a disk carrying *our* file and *the monitor's own copy of
it* — same content, same directory, written minutes apart. Their RIBs can be
compared word for word, which is the same technique that found `A$FHLN` on the
tape and is the sharpest instrument this project has:

```
  0  ours 777653000041   monitor 777653000041  same     RIBFIR
  1  ours 000001000002   monitor 000001000002  same     RIBPPN
  2  ours 644556466300   monitor 644556466322  DIFFERS  RIBNAM (different names)
  3  ours 647064555372   monitor 647064555372  same     RIBEXT + date
  4  ours 057016345372   monitor 057016615372  DIFFERS  RIBPRV (a minute apart)
  5  ours 000000000021   monitor 000000000021  same     RIBSIZ
  8  ours 000000000000   monitor 000000000001  DIFFERS  RIBEST
  9  ours 000000000012   monitor 000000000012  same     RIBALC
 11  ours 000000000000   monitor 000001010001  DIFFERS  RIBUNI
 14  ours 446353422000   monitor 446353422000  same     RIBDEV
 22  ours 000000000000   monitor 000001000002  DIFFERS  RIBAUT
 26  ours 000000010220   monitor 000000010220  same     RIBUFD
 29  ours 000000000000   monitor 167516520230  DIFFERS  RIBTIM
 32  ours 777770000166   monitor 777770000166  same     RIBACT
 33  ours 000000400000   monitor 000000400000  same     unit-change pointer
 34  ours 000150057317   monitor 000150057617  DIFFERS  first retrieval pointer
```

That is the comparison *before* this round of work. Two things in it are worth
pulling out.

#### Re-measured, and it has moved

The table above is history. Re-running the same comparison today — `t10fs put` of
`DIRECT.EXE`'s exact contents beside DEC's own copy of it on the reference pack,
`[1,4]DIRCTZ.EXE` against `[1,4]DIRECT.EXE`:

```
  2  DEC 445162454364   ours 445162436472   RIBNAM             (different names)
  3  DEC 457045255313   ours 457045555374   RIBEXT + access date
  4  DEC 055413751730   ours 055007355374   RIBPRV             (055 both; time differs)
 11  DEC 000001010001   ours 000000000000   RIBUNI
 29  DEC 154623307366   ours 167520377165   RIBTIM
 34  DEC 001600750457   ours 001600764566   first retrieval pointer (different cluster)

34 words identical, 6 differ.
```

**Five of those six must differ.** Different file name, different dates, a
different creation time, and a file at a different place on the disk with the
checksum that follows from it. `RIBEST` and `RIBAUT` are in the identical column
now; the prose below still called them blank and was out of date.

**One does not, and it is `RIBUNI`** — and the standing reason for leaving it
blank does not survive being looked at. It was "an APR serial number of a
processor that does not exist here". The processor exists: its right half is
`010001` octal, **4097**, and every boot of a pack this project builds prints

```
KS10 18:09:29 CTY system 4097
```

so the serial is not unknown, it is announced. DEC's files on the reference pack
carry the same 4097 because they were written on the same emulated KS10 model.

What is genuinely true is narrower: **there is no honest DEFAULT**, because a
structure could be carried to a differently-configured machine, and the monitor
clears the word when it disagrees with the running processor. That is the same
shape as `CRASH.EXE`'s size, where this project's answer is `-C K` — an option
with no default and the reference pack's value named in the help. The same answer
fits here, and is implemented now: `put -S <octal>`, `cp -S`, `mkdir -S`.

With the serial given, the comparison closes:

```
  2  DEC 445162454364   ours 445162436472   RIBNAM (different names)
  3  DEC 457045255313   ours 457045555374   RIBEXT + access date
  4  DEC 055413751730   ours 055007475374   RIBPRV (a different minute)
 29  DEC 154623307366   ours 167520402472   RIBTIM
 34  DEC 001600750457   ours 001600764566   first retrieval pointer (different cluster)

35 words identical, 5 differ -- and every one of the five MUST.
```

**Nothing is left that differs for a reason other than "these are two different
files".** A different name, written on a different day at a different minute, and
living at a different place on the disk with the checksum that follows from it.

And reading the source properly changed what gets written. `RIBUNI` is TWO
fields, not one: the right half is the APR serial, and the LEFT half is a bitmask
of the drives that wrote the file — `ORINUN`'s `MOVSI T2,1 / LSH T2,@UDBPDN(U)`.
This project had recorded the whole word as "an APR serial number" and even as
"its low fifteen bits", both wrong. The drive bit is now set from the units the
extents actually landed on, which is why the word matches DEC's `000001,,010001`
exactly rather than only in its right half.

The two halves are written together or not at all, because `CLSRI9` compares the
stored serial against the running processor and `SETZM`s the whole word when they
differ — a mask without a matching serial is discarded, not partially believed.

**The retrieval pointer's checksum field is identical** — `500` in both, at word
34, where only the cluster address differs because the two files are in
different places. The monitor computed that checksum from the same data with its
own code. `CHKST1` was transcribed and verified against 666 stored pointers
earlier; this is the monitor computing a *fresh* one and agreeing.

**`RIBEXT` is identical, date and all**, which is the date work of the previous
commit landing.

Of the four blanks this section was first written about, all four are written now:

- **`RIBAUT`**, "PROJ-PROG # OF AUTHOR OF FILE, IE USER DOING CREATE OR
  SUPERSEDE. (USUALLY THE SAME AS OWNER...)" — written as the owner, since
  there is no logged-in user here and the usual answer is the only defensible
  one.
- **`RIBTIM`**, the creation time in the "new date format", which `SUDATE`
  builds as days since 17 November 1858 in the left half and the fraction of the
  day in the right, in GMT. The Unix epoch is day 40587 of that count. Verified
  the same way as everything else: the monitor's own `167516520230` decodes to
  2026-08-10 15:45 GMT, the minute that interop run happened.
- **`RIBUNI`**, both halves, when `put -S <octal>` names the processor. There is
  no honest *default* — a pack can move to another machine — but there is nothing
  unknowable about it either: the serial is announced at every boot, and the drive
  mask follows from the units the extents landed on. The suite asserts both the
  value with `-S` and the zero without it.
- **`RIBEST`**, the length in blocks. This section used to argue for leaving it
  zero — nothing here guessed a size, so claiming an estimate would invent one —
  and that argument was honest and wrong, because **the monitor reads it**. "This
  project has no honest value for X" is a claim about us and says nothing about
  whether X is required.

#### What this does not establish

That two files with the same contents occupy the same *place*. Allocation depends
on what the free space looked like, and no claim is made that this writer chooses
the clusters the monitor would have chosen.

The RIB itself is a settled matter now, and this heading used to say otherwise.
**35 of its 40 words are identical to a monitor-written file's, and all five that
differ must differ**: the name, two dates, the time, and the cluster address with
the checksum that follows from it. The earlier version of this paragraph counted
four blanks "this project has no honest way to produce"; two of them turned out to
be announced rather than unknowable, and reading `FILUUO` is what settled which.

The one destructive tool that does exist, `poke`, writes *words* and knows
nothing about the structure. It is not a stepping stone to a writer and will
never grow a notion of a file.

---

### Level 1 — DEC's own checker, on a structure we created

`make interop` had run DSKRAT before, but always on a *copy of a real pack* that
`t10fs` had written into. `make prove` runs it on a structure `t10fs` built from
nothing, and that is a different claim: on the interop pack, every word `t10fs`
did not write was DEC's, so a mistake in the parts we build from scratch — the
HOM block, the SAT, the MFD, the four system files — had a real structure
underneath it to hide in. Here there is nothing underneath.

DSKRAT reports three conditions, and they are not equally serious:

| DSKRAT's finding | what it means | on our pack |
|---|---|---|
| multiply used clusters | two files own the same space; data loss | **none** |
| free clusters | a file owns space the SAT will hand out again | **none** |
| lost clusters | space marked in use that no file owns; wasted, nothing more | 41 |

The 41 are the boot area. `mkboot` copies 400 blocks of boot chain to block
244511 and marks the clusters covering it in use so nothing is ever allocated on
top of the bootstrap. 400 blocks starting mid-cluster touch 41 clusters —
`057603` through `057653` — and DSKRAT lists exactly those, which is also exactly
what `check` counts. **Two implementations sharing no code walk the same bitmap
and the same retrieval pointers and account for the space identically.**

**This was first written up here as a divergence from what a real pack looks
like, and that was wrong.** The claim rested on the 7.04 reference structure,
where all 27090 in-use clusters do belong to some file — one structure, and the
same mistake §1 warns about. The 7.03 distribution packs say otherwise:

| structure | clusters in use | claimed by a file | unowned |
|---|---|---|---|
| reference, 7.04 | 27090 | 27090 | **0** |
| `dskb.dsk`, 7.03 | 25681 | 25667 | **14** |
| `dskc.dsk`, 7.03 | 1751 | 1751 | **0** |
| ours, created | 5174 | 5133 | **41** |

(Ours grew from 4115 clusters when `bootable` carried only the boot chain: it now
also fills two directories to set up the growth tests. The forty-one did not move,
which is the point — they are the boot area and nothing else.)

So a genuine DEC-built structure can carry space that is marked in use and owned
by nothing, and DSKRAT would report `dskb.dsk`'s fourteen exactly as it reports
our forty-one. Having some is ordinary; ours is larger because the reserved boot
area is larger, and that is the whole of the difference.

Nothing breaks either way — by DSKRAT's own taxonomy lost space is wasted and not
dangerous, and 410 blocks of a 307800-block pack is 0.13%. Giving the bootstrap
an owning file, the way `[1,4]KSBOOT.EXE` and its siblings do on the reference,
would mean teaching the writer to allocate a *named* extent: a change to the one
mutation path for a cosmetic gain. It has not been made, and it now has even less
reason to be.

#### Then the monitor is made to allocate, and DSKRAT is asked again

The interesting run is the second one. `t10fs` allocated almost the whole pack;
TOPS-10 then allocates the rest, twice — a two-block file and a 140-block one, so
both the single-pointer and the many-cluster paths go through DEC's allocator
reading a SAT we wrote. If the two disagreed anywhere about which clusters are
free — a region base off by one, a bit order reversed, a cluster counted from the
wrong origin — the second DSKRAT is where it surfaces, as clusters belonging to
more than one file. It does not surface. The count is still 41.

Both files are then read back by `t10fs` and compared with the DEC originals they
were copied from: the `.EXE` byte for byte through 17408 words, the text file on
content, since `COPY` moved it in ASCII mode and is entitled to re-pack the final
partial word.

#### And the numbers are checked against a program that computes them separately

`DIRECT`'s size column is the *written* size in blocks — `ceil(RIBSIZ words /
128)` — and not the allocation, which is why its numbers sit a few blocks under
what `t10fs ls` calls blocks. That distinction is the point of the comparison: a
project that had confused size with allocation would be off by exactly one
cluster on every line. Eighteen files agree, including the four `mkfs` invents
sizes for.

#### Directory growth, graded from both sides

The pack is built with two directories set up for this: `[1,2]` filled to 520
entries so that **`t10fs` has grown it**, and `[1,5]` filled to exactly 512 — one
cluster, eight data blocks, 1024 words — so that it is full and **ungrown**. Then
the monitor is asked to do four things, and none of the answers is this project's
opinion:

| asked of TOPS-10 | answer |
|---|---|
| `DIRECT G520.TXT` — an entry in a block our growth added | found it |
| `TYPE G520.TXT` — the file's data, through that entry | printed it |
| `COPY GROWN.TXT=SYS:SYSTEM.CMD` — create a file in the slack we added | created; `t10fs` reads it back with the same text |
| `COPY [1,5]DECGRW.TXT=` — into a directory with no room, so the monitor must extend it itself | extended it, and `t10fs` reads the file and lists all 513 entries |

DSKRAT then walks the whole pack again: no multiply-used clusters, no
free-but-used, and the same 41 lost as before any of it. The machine is halted and
cold-booted, and both files are still there — the one in the directory we grew and
the one in the directory DEC grew.

**And it answers a question that reading the source could not.** Growing means
choosing an increment and a place for the redundant RIB, and nothing in `COMMOD` or
`FILUUO` says what the monitor picks. Now measured, side by side on one pack:

|  | `[1,2]`, grown here | `[1,5]`, grown by TOPS-10 |
|---|---|---|
| new clusters | one | one |
| new retrieval pointers | one, appended | one, appended |
| `RIBALC` | 20 blocks | 20 blocks |
| `RIBSIZ` *(as first written)* | 1040 — two words per entry | **1152 — a whole block** |

The shape agreed; `RIBSIZ` did not. The monitor applied its convention to *our*
directory too, taking a `[1,2]` left at 1040 and setting 1152 — the end of the block
its new entry fell in, not 1046.

That prompted a check against the artifacts rather than a shrug, and it is
unanimous: **321 directories across the three sample packs — 48 UFDs and 273 SFDs,
two monitor versions — every one a whole number of blocks**, empty ones included at
zero. So this writer now rounds too, in `dir_extend` as a directory fills and in
`mkfs` for the skeleton. Both conventions were legal and each side read the other's
directories; being the only thing on the disk that does it differently is not worth
the distinctiveness.

The result is that the two are no longer distinguishable. On the same pack, after
the change, `[1,2]` grown here and `[1,5]` grown by the monitor carry the same
`RIBSIZ`, the same `RIBALC` and the same number of retrieval pointers — and
`make prove` is 23 of 23 with the new rule in place, so nothing about being
identical to DEC cost anything elsewhere.

One consequence carries a test of its own. Rounding brings the rest of the block
into range as entry slots, so everything it exposes must be zeroed — and a fresh
image cannot demonstrate that, because those words are zero already. The test
dirties a block first, which is what a cluster handed back and reissued looks like,
and then requires the directory to list one file rather than sixty-four invented
ones. See [filesystem §5.2](filesystem.md).

#### One name this got wrong, and DEC's answer to it

The first version of this asked for `DECGREW.TXT`, seven characters. `COPY` created
`DECGRE.TXT`: SIXBIT holds six, and **DEC's own software silently drops the
seventh**. `t10fs` refuses such a name instead — the rule is in
[design](design.md), and the reason is that silent truncation in `s5fs` produced
duplicate directory entries on an image its own checker called clean. The harness
now uses a name the format can hold.

#### And then the machine is switched off

The last thing `prove` does is halt and cold-boot. The files TOPS-10 wrote are
still there, still the right size, `TYPE` still prints their text, and DSKRAT is
still at 41 — and that now includes the entries in both grown directories, which is
the case where an in-core answer and an on-platter one can differ. There is no clean TOPS-10 shutdown without OPR, which this pack
deliberately does not carry — so what this survived was a halt, which is the
harsher test.

#### The two bugs this found

Neither was in the structure, which is the honest summary, but one was a real
defect in the delivered pack:

- **`COPY`, `TYPE`, `EXECUTE` and `COMPILE` all answered `?COMPIL.SAV not
  found`.** They are not built into the monitor: it recognises the line and hands
  it to `SYS:COMPIL`. `COPY.EXE` being present is necessary and not sufficient,
  and no amount of reading the disk format would have revealed it — only asking
  TOPS-10 to do something ordinary. `COMPIL.EXE` is now in `BOOT_USE`.
- **The harness read a directory listing as empty.** Every line off the CTY is
  preceded by a `\177`, so every `^`-anchored pattern matched nothing and the size
  comparison reported "could not parse any sizes" over a log containing a perfectly
  good listing. `bootable.exp` had already paid this tax in its prompt regex; this
  was the parsing half of the same fact, and it is why `prove.sh` strips DEL as
  well as CR before it reads anything.

---

### The evidence markers, audited against the code

Every field in `src/t10fs.h` carries `[v]` — *seen to decode correctly on a real
structure* — or `[s]` — *transcribed, not yet exercised*. Those are claims about
evidence, and until now nothing checked them. `sh tests/fields.sh` does.

It can only refute, never confirm, and the asymmetry is the whole design. A field
**with** a reader is not thereby verified — `make oracle` against a real image is
what earns `[v]`, and a grep has no way to know whether that was ever run. But a
field that **no line of code reads** cannot have been seen to decode correctly on
anything, whatever else is true. So the tool fails on that one contrapositive and
reports everything else as information.

It found six markers claiming more than they had. Three were aliases — the same
word transcribed under two names because `COMMOD.MAC` defines both, with the
reader on the other one:

| transcribed as | the name the code uses |
|---|---|
| `T10_BLKSIZ` | `T10_WORDS_PER_BLOCK`, in `t10pack.h`, because the word layer needs it and must not depend on the structure layer |
| `T10_BLK_NAM` | `T10_HOM_NAM` and `T10_BAT_NAM` |
| `T10_HOM_TAB` | `T10_HOM_SAT` — the header's own comment already said `HOMTAB == HOMSAT` |

Those now say `[v==SYM]`, which names the symbol carrying the evidence and makes
the claim checkable: the tool verifies that the named symbol really does have a
reader, so a rename cannot quietly turn the marker back into a shrug. The other
three — `T10_BAT_NBS`, `T10_BAT_CNT`, `T10_HOM_NXT` — had never been read by
anything and are now `[s]`.

Going the other way, three fields were promoted to `[v]` because DEC's own
software has now been seen to decode values this project wrote:

- **`RIBPRV`** — `DIRECT` prints the access bits back as `<055>`, and the monitor
  *enforces* them: `057` earns `?Lookup error 2`.
- **`RIBUFD`** — left zero, individual lookups worked, and only the monitor's
  wildcard scan noticed.
- **`RIBTIM`** — `DIRECT` prints the creation date we wrote in its own listing.

Twenty-three `[s]` fields do have readers and are reported as candidates rather
than promoted. Promotion is a judgement about what the reader *does* with the
field, and a grep is not entitled to make it.

---

## What a maintainer can re-run

| command | what it establishes | needs |
|---|---|---|
| `make test` | 457 checks over the word layer, the structure layer and the tools | nothing |
| `make test-san` | the same, where an out-of-bounds read is a failure rather than a passing test | a sanitizer-capable compiler |
| `make lint` | 17 warning options at zero, and the formatting rule .clang-format states — CI runs the format half with a pinned binary | a compiler; clang-format for the second half |
| `sh tests/mutants.sh` | that the checks above are not decoration | nothing |
| `sh tests/mutants.sh -s` | the same, sanitized — kills mutants a normal build cannot see | as above |
| `make fuzz ITERS=500` | no crash on corrupt images or hostile arguments | python3 |
| `make oracle IMAGE=...` | byte identity over a real 300 MB structure | your own copy of a TOPS-10 image |
| `make interop IMAGE=...` | **TOPS-10 itself reads, copies and DSKRATs what we wrote** | that, plus SIMH and expect |
| `make bootable IMAGE=...` | a pack that boots, and every file on it read back byte-identical | your own copy of a TOPS-10 image |
| `make boot-test IMAGE=...` | that pack coming up to a monitor prompt in an emulator | that, plus SIMH and expect |
| `make prove IMAGE=...` | **DSKRAT on a structure we created, the monitor allocating in it, and both surviving a cold boot** | as above; two boots, most of an hour |
| `sh tests/measure.sh bin/t10fs [-p packing] <image>...` | every general row of [on-disk-format §1](on-disk-format.md), re-measured per structure — 5 checks each. `-p dbd9` runs the same five against a KLH10 container | one or more real images |
| `sh tests/fields.sh` | that `src/t10fs.h`'s per-field evidence markers do not claim more than the code can support | python3 |
| `sh tests/version-diff.sh` | that every offset transcribed here is the same in the 1977, 1978, 1985 and 1989 monitor sources | python3, and the network |

CI runs the first three on gcc, clang and macOS with `-Werror`. The fuzzer is
deliberately not in CI: the suite stays sh + coreutils, and a search that either
finds something or does not is not a gate.

---

## What would falsify the current claims

Worth writing down, because a claim nobody can imagine breaking is usually
under-specified:

- **A TOPS-10 disk image whose containers carry non-zero high bits.** Then `le64`
  as implemented is lossy for that image and the round trip fails loudly — which
  is the correct outcome, and the reason `put()` masks rather than trusts.
- **A structure whose block is not 128 words.** `-B` exists for this; nothing in
  the code hard-codes 128 outside a default.
- **A real magtape in core-dump format that does not match the `core` packing.**
  Less likely than it was: the layout now comes from Table 2-12 of the TM03
  formatter's own user guide rather than from agreement among emulators, and the
  formatter is the thing that writes the frames. A tape that disagreed with its
  own hardware manual would be the interesting artifact, not the refutation.
- **A fourth image that contradicts any row of
  [on-disk-format §1](on-disk-format.md).** This was written when every row there
  was a measurement from a single structure. Three now agree, two of them from a
  different monitor version — `sh tests/measure.sh` is how a fourth gets asked.
  Three images are better evidence; they are still not a specification.
- **A DSKRAT run on a created pack reporting multiply-used or free clusters.**
  That would mean this project and TOPS-10 disagree about which space is spoken
  for, and it is the one DSKRAT finding that cannot be explained away —
  `make prove` exists to keep asking. Lost clusters are a different matter and
  are accounted for above.
