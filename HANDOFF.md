# Handoff

For whoever picks this up next — including me, later, having forgotten all of it.

## What this is, in one paragraph

`t10fs` reads and writes the TOPS-10 disk file structure on a modern host. It is
built to [PLAN.md](PLAN.md), which was written before any code. Two layers
exist: the 36-bit word layer, proven byte-for-byte against three real
structures, and a structure layer above it that lists directories, extracts
files, writes them back, checks the result with code that shares nothing with
the reader, and creates a structure from nothing that TOPS-10 boots.

The thing to understand about the shape of the repo is the ORDER it was built in.
For two phases there was no `t10fs.h` at all — not a draft — because the field
offsets had not been found in a source yet, and a plausible header written from
recollection is worse than none. The header exists now because
[`COMMOD.MAC`](docs/sources.md) was found and read, and every constant in it
names the monitor symbol it came from.

## Read in this order

1. [PLAN.md](PLAN.md) — the plan, written first, unedited since.
2. [docs/design.md](docs/design.md) — the layers and the seven invariants.
3. [docs/word-packing.md](docs/word-packing.md) — why the bottom layer is not a
   byte-order codec. Short, and everything else rests on it.
4. [docs/sources.md](docs/sources.md) — where every constant comes from, what has
   been checked against a real structure, and the TOPS-20 tape that looks like
   the answer and is not. **Read this before touching `src/t10fs.h`.**
5. [docs/filesystem.md](docs/filesystem.md) — THE FORMAT, assembled: the word
   layer, clusters and units, HOM, SAT, RIBs and pointers, directories, the four
   addressing schemes, and a gap register. Read this before writing anything that
   touches the structure.
6. [docs/on-disk-format.md](docs/on-disk-format.md) — measured, observed, sourced.
7. [docs/validation.md](docs/validation.md) — what has actually been established.
8. `src/t10pack.h` then `src/t10pack.c` — 200 lines, and the whole foundation.
9. `src/t10fs.h` then `src/structure.h` — the layout, then what reads it.

## The shape of the tree

```
src/t10pack.[ch]   36-bit words <-> bytes.  Pluggable.  Knows nothing about TOPS-10.
src/t10text.[ch]   words <-> SIXBIT / 7-bit ASCII.  Deliberately NOT in t10pack.
src/image.[ch]     the only code that touches a file descriptor.  Blocks of words.
src/t10fs.h        the ON-DISK LAYOUT.  Every constant transcribed from the
                   monitor source, in octal, with its symbol named.  No structs.
src/structure.[ch] HOM, RIB chain, retrieval pointers, directories, SAT.  Read
                   only.  One definition of the pointer walk; everything uses it.
src/util.[ch]      argument parsing: packings, counts, word values, PPNs, ranges.
src/cmds.h         one prototype per subcommand.
src/t10fs.c        the only main().  Dispatch, nothing else.
src/cmd_dump.c     dump, info
src/cmd_pack.c     packings, repack
src/cmd_word.c     sixbit, poke
src/cmd_fs.c       ls, cat, get, free
src/fsutil.h       the naming and unit-opening helpers cmd_fs.c and
                   cmd_manifest.c share.  cmd_check.c must NOT use it.
src/cmd_manifest.c manifest, verify.  The checksum is over WORDS, not bytes.
src/write.c        THE ONE MUTATION PATH.  Every store to a structure is here;
                   grep t10_image_write_block and the callers are all in it.
src/cmd_write.c    put, del, cksum.  Front ends only -- they assemble nothing.
src/cmd_file.c     cp, mv.  cp makes a NEW file through write.c; mv moves no
                   data at all -- a rename is an edit of four words.
src/cmd_mkfs.c     mkfs.  Creates a STRUCTURE, so it cannot go through write.c
                   -- there is nothing to mutate until it has finished.  The
                   only judge of it is cmd_check.c, which shares nothing.
src/cmd_shell.c    shell.  Read-only unless -w.  Calls write.c like the rest.
src/tape.c         SIMH .tap record framing.  The container: it knows a tape
                   is a sequence of records and nothing about what is in one.
src/cmd_tape.c     tape.  The container command, over tape.c.
src/backup.h       the BACKUP save set format, transcribed from BACKRS.MAC --
                   which is ON the reference disk, in [10,7,BACKUP].
src/cmd_saveset.c  saveset.  The archive layer over tape.c -- reading.
src/cmd_save.c     save.  Writing one.  NOT a structure mutation: the disk is
                   opened read-only and the output is a new host file, so
                   write.c is uninvolved and should stay so.
src/cmd_check.c    check.  Does NOT include structure.h and must never start:
                   its value is that it can DISAGREE with the reader.
tests/run.sh       457 checks.  sh + coreutils.  Builds every fixture it uses --
                   including a whole TOPS-10 structure, assembled with `poke`.
tests/mutants.sh   breaks the code 154 ways; each must kill a specific named check.
tests/interop.exp  drives SIMH for `make interop`.  Read its header before
                   editing it: `sleep` in expect does NOT drain the spawned
                   process, and a backgrounded emulator fed from a pipe stalls.
tests/with-timeout.sh  the HARD cap every expect run goes under.  Read it
                   before writing another one -- see below.
tests/lint-expect.sh   `make lint-expect`.  Refuses an unescaped [ in a Tcl
                   string, because `puts "... [1,5] ..."` runs `1,5` as a
                   command and is not a syntax error.  Two runs died on that.
tests/fuzz.py      optional corruption fuzzer, four surfaces.  Not in CI.  The
                   one that finds things is `fields`: one named metadata word,
                   one edge value.  Both real bugs it has found came from that.
```

There is no `device.c` and no geometry table. Reading needs only "how many
blocks", which is the file size. Geometry is needed to *create* a structure, and
when it arrives it belongs in its own module with a citation per constant.

## Things not to do

Every one of these has already cost somebody a day, here or in `s5fs`.

**Do not write `t10fs.h` from `PLAN.md` or from
[on-disk-format.md](docs/on-disk-format.md).** Neither is a specification. Write
it from [sources.md](docs/sources.md), which names the tape, the file and the
monitor version for every field — and cite one per constant, transcribing rather
than reconstructing.

**Check the saveset label of any tape before trusting a file on it.** The first
monitor source a search returns for "TOPS-10 HOME block" is `BOOT.MAC` on tape
`BB-Y393M-SM`, and it is **TOPS-20** — the tape label says *"T20 V4.1 MONITOR
SRC"* and its neighbours are `GTJFN.MAC` and `JSYSA.MAC`. It half-matches the
TOPS-10 artifact, which is what makes it dangerous: build on it and the structure
name decodes as zero. See [sources §4](docs/sources.md).

**Word 127 of the HOM block is `BLKSLF`, the self-identifying block number — but
a copy of a block keeps the original's value.** That is why two of the four
HOM-like blocks on the reference image carry 1 rather than their own address. A
reader that treats a mismatch as corruption will reject valid copies. This one
was recorded as an unexplained observation before the source was found, and the
source confirmed it; see [on-disk-format §2.2](docs/on-disk-format.md).

**A `timeout` on an expect script guarantees nothing on its own, and two
separate things are why.** One of these ran for FORTY-ONE HOURS under a
`timeout 420`, and the emulator it had spawned sat at 95% of a core for two and
a half days -- long enough to stretch every later boot in this project from
seven minutes to twenty-five, which was written off at the time as "a busy
host".

- **expect traps SIGTERM.** Plain `timeout N` sends TERM and then waits forever
  for a process that has declined to die. Only `timeout -k`, which follows up
  with SIGKILL, caps anything. `tests/with-timeout.sh` is the one place that
  knows this; use it rather than calling `expect` directly.
- **Killing expect does not kill the emulator.** The spawn is a GRANDCHILD, and
  `timeout` signals its direct child only, so a killed expect leaves SIMH
  reparented to init and still running. Each `.exp` therefore traps SIGTERM and
  kills its own spawn before exiting. Both halves are needed; either alone
  leaves something behind.

Tested by capping a real boot at 40 seconds and confirming that neither the
emulator nor expect survived it.

**Do not spot a unit-change retrieval pointer by testing `RIPNUB`.** That bit
overlaps the checksum field, so it matches ordinary pointers too — a real file's
only data pointer was skipped exactly this way. The discriminator is a zero
cluster COUNT; `RIPNUB` exists only to keep the word non-zero so it is not
mistaken for the end of the list, which is what its comment in the source says.

**A block number is never just a number.** A TOPS-10 structure names a block four
ways -- a cluster within a unit, a compressed file pointer, a packed unit+cluster
in `RIBXRA`, and a plain block on unit 0 -- each with its own conversion in
`structure.c`. Pass a `t10_loc`, not a `uint64_t`. Every confusion between them
is correct by accident on a single-unit structure.

**On addressing, `COMMOD.MAC`'s comments are not what shipped.** They describe a
structure-wide block number and a cumulative per-unit address table; `CFP2BK`,
`GTSRB` and `FILIO` do neither. Take addressing from the code. Believing the
comments here cost this project a wrong `RIBXRA` decode and an unnecessary
refusal of mixed unit sizes -- in opposite directions, which is what makes it
worth saying twice.

**The retrieval pointer checksum is FILIO.MAC's CHKST1**, a folded checksum
whose width is the size field of the structure's own HOMCKP, computed over the
first DATA word a pointer covers -- not the first word of its first block, since
a file's allocation includes its RIBs and the first pointer's group starts with
one.  A stored zero means "not computed yet" (REFSTR's CHECK0) and cannot be
told from a real zero, so nothing may report it.  Verified 666/666 on the
reference pack with the 160 RIPABC files excluded.  `t10fs cksum` exposes it.

**THREE FIELDS DECIDE WHETHER TOPS-10 WILL MOUNT A STRUCTURE**, and a structure
missing all three is still perfectly readable here and still checks clean.  Each
was found by the monitor refusing:

  HOMVSY  must read `TOPS-10`, or CHKVSY calls it a foreign pack and takes the
          unit offline.  Twelve characters as FOUR SEVEN-BIT BYTES PER WORD at
          VOLPTT's positions -- bits 11-17, 3-9, 29-35, 21-27.  Not SIXBIT, not
          the five-per-word ASCII everything else uses.  Decoding a real pack
          with the obvious layout gives rubbish.
  HOMSRC  must be -1.  It is the position in the SYS search list, "0...N", and
          ZERO IS A POSITION -- a new structure leaving it zero claims first
          place beside the system disk and the boot prints search list errors.
  BAT     blocks, one past each HOM block (2 and 11), or "both BAT blocks are
          bad" and the boot stops to ask about initializing them.

**MXSADA IS 118 WORDS, NOT 128.**  The SAT blocks a unit needs is
`nclusters / (MXSADA * 36) + 1` from ONCMOD's GETSPU, so the answer changes at
4248 clusters and not at 4608.  Most unit sizes give the same answer either way,
which is why a mutant swapping the two survived until the test used a size
BETWEEN the thresholds.  If you touch mkfs geometry, test on 4300 clusters.

**WRITE EVERY BLOCK BETWEEN THE TWO RIBS, not just the ones the data fills.**
Allocation is by cluster, so a one-block file on a ten-block-cluster pack owns
eight blocks it never fills.  This reader cannot see them -- it stops at RIBSIZ
-- and neither can the checker.  TOPS-10 can: a directory whose spare blocks
were left alone listed correctly and was then followed by a screen of
"%WLDLKE RIB or directory read error", the monitor reading old account strings
as file names.

**The suite tests TWO cluster geometries now, and the second one exists because
of that bug.**  mkstr builds a one-block-cluster structure, where an allocation
is exactly the blocks needed and a spare block CANNOT exist -- a blind spot
shaped exactly like the bug.  mkstrc builds a two-block-cluster one.  Anything
about allocation should be tested on both.

**RIBUNI is left zero unless `put -S` is given, and the suite asserts both
ways.**  It is TWO fields -- RH the APR serial of the processor that wrote the
file, LH a bitmask of the drives that wrote it -- and there is no honest default
for either, because a pack can move to another machine.  See the `RIBUNI` passage
further down for what the monitor does with a mismatch; earlier text here
described the whole word as "an APR serial" and was wrong about that.

**RIBEST used to be on that list and should not have been.**  It is the length
in blocks, and the argument for leaving it zero -- that nothing here guessed a
size, so claiming an estimate would be inventing one -- was honest and wrong:
the MONITOR READS IT.  The lesson is worth more than the field: "this project
has no honest value for X" is a claim about us, and says nothing about whether
the other end needs X.  Check what reads a field before deciding silence is
truthful.

**The high three bits of a file's date are stored TWICE**, once inside the
15-bit value in RIBEXT's right half and again at bits 18-20 of the same word.
That looks like a transcription mistake until you decode a real RIB and find
them duplicated there too; RIBSET stores them twice, so this does.

**RIBPRV's time field is ELEVEN bits, not twelve.**  COMMOD gives the word as
0-8 access, 9-12 mode, 13-23 creation time, 24-35 date -- and RIBSET's
`LSH T1,^D12` lands minutes at 13-23 only because minutes never reach 2048.  A
twelve-bit mask would reach into the mode field.

**A$FHLN in a written O$FILE block must be ZERO, not the true header length.**
BACKRS.MAC's restore does `CAIGE T1,LN$AFH` (36 octal = 30) and treats anything
smaller as "old format, skip the attributes".  A new-format O$FILE is 200 OCTAL
words; the block written here is 31.  Claiming the new format with an old-format
block asks BACKUP to read attributes that are not there.  The sample tape writes
zero.  This was found ONLY by comparing our record with BACKUP's word for word.

**A BACKUP tape's G$CHK is usually zero, and that is not a gap.**  Every record
of the sample tape carries GF$NCH, "no checksum was computed" -- so the zero is
the format telling you there is nothing to check.  Do not "fix" a reader that
reports no checksum problems on it.

**Two checksum mutants survived a test that only proved a WRONG checksum is
caught.**  Any broken arithmetic catches a wrong one; only the right arithmetic
reproduces a right one.  The suite now carries a record whose checksum was
computed by hand from the listing.  The same trap applies to any checksum.

**A rename must change BOTH RIBs.**  The redundant copy is recognised by
matching the primary's name, extension and PPN, so renaming only the primary
makes the copy stop being recognised and start being read as DATA -- the symptom
appears in the file's contents, nowhere near the rename.

**A UFD is written with SLACK, and that is how a file gets into an empty one.**
An empty UFD on the reference pack has RIBSIZ 0 and ten blocks.  The writer takes
an entry slot out of the directory's own blocks and moves RIBSIZ in both RIBs.
When the slack runs out it GROWS the directory by one cluster -- see the next
entry, which is where the trap is.

**GROWING A DIRECTORY MUST NOT ASSUME WHERE THE REDUNDANT RIB IS.**  `write.c`
puts the copy at the END of a file's allocation, which is what leaves a
directory's slack contiguous, so growing means writing the copy at the new end
and ZEROING the block it left -- a block that still looks like one of the file's
RIBs goes on being excluded from the file's data, and an unused entry slot has to
be zero anyway.  All of that is right for a directory `write.c` laid out and
WRONG for the other two legal conventions: the monitor puts the copy immediately
after the last data block, and `REFSTR` puts it in a trailing cluster.  Run
against a directory whose last block held ENTRIES, the first version of this
zeroed them.  So the move is conditional -- the same name/extension/PPN test a
reader uses, and never the primary -- and where there is no copy at the end the
new cluster is simply more directory.  The suite's `[1,10]` fixture is exactly
that shape and is what caught it; do not "simplify" the condition away.

**A METADATA WORD OFF THE DISK THAT SIZES AN ALLOCATION IS A HOLE, and the
fuzzer finds those at depth rather than at the default 100 iterations.**  Two came
out of this session at 400 and 800 iterations, both PRE-EXISTING and both the same
shape -- a HOM-block word multiplied or handed to `calloc`:

  - HOMBSC x HOMSCU sized `check`'s byte-per-block map.  0x99120007e0 blocks is a
    657 GB allocation and an abort.  Bounded by `CK_MAXBLOCKS`, far above any real
    drive, because a structure `mkfs` made on an oversized image must still check.
  - HOMSPU sized the writer's per-SAT-block array.  64,432,901,903 SAT blocks on a
    64-block unit came back as "out of memory" -- true of the allocator and the
    wrong thing to say about the disk.  Bounded by the structure's OWN invariant:
    a SAT block is a block, so a unit cannot hold more of them than it has blocks.

Neither is about reading past the end of something, which is what the earlier
`wps > wpb` guard was; these ask for the memory.  **When adding a field, ask
whether anything multiplies it or allocates by it**, and run `make fuzz
ITERS=1000` rather than the default before believing there is nothing there.  Both
bounds exist twice on purpose -- `cmd_check.c` shares no code with the reader --
and each copy has its own mutant.

**DO NOT EDIT A SHELL SCRIPT WHILE IT IS RUNNING.**  `sh` reads a script
incrementally and keeps a byte offset, so changing the length of anything the
interpreter has already passed moves everything after it and the shell resumes
mid-token.  Done here TWICE in one session: to `tests/prove.sh` during a boot,
which survived; and to `tests/mutants.sh` during a run, which died at
`Syntax error: word unexpected` two thirds of the way through an hour-long pass.
The second time was after writing this paragraph.  A long run in the background is
a LOCK on its script -- the fix for a wrong line in it is to let the run finish, or
kill it, and neither is to edit under it.

**A NAME TOPS-10 CANNOT HOLD IS TRUNCATED BY DEC AND REFUSED BY US.**  `COPY
[1,5]DECGREW.TXT=...` produced `DECGRE.TXT`: SIXBIT is six characters and DEC's
own software silently drops the seventh.  `t10fs` refuses such a name instead,
which is the rule [design](docs/design.md) states and the reason for it -- silent
truncation in `s5fs` produced duplicate directory entries on an image its own
checker called clean.  Worth knowing that the truncation is DEC's behaviour and
not a bug in the harness; the harness bug was writing a seven-character name.

**A DIRECTORY'S RIBSIZ IS A WHOLE NUMBER OF BLOCKS.**  Not two words per entry --
that is what this writer did first, and it was legal, but it is not what DEC does.
321 directories across the three sample packs, two monitor versions, every one a
block multiple; and the monitor rounded one of OUR directories up when it added an
entry of its own.  `dir_extend` and `mkfs` both follow the rule now.  The thing to
remember when touching it: rounding EXPOSES the rest of the block as entry slots,
so all of it must be zeroed, and a test on a fresh image cannot see that because
those words are zero anyway.  The suite dirties a block first.

**A grown directory is one the MONITOR has accepted, not just `check`.**  `make
prove` fills `[1,2]` past its slack with t10fs and leaves `[1,5]` exactly full,
then has TOPS-10 read an entry out of the block growth added, create a file in
the space growth left, and extend `[1,5]` ITSELF.  Both directions are asserted,
because "our writer and our checker agree" is the failure mode this project keeps
writing down.

**Three things the writer does are invisible if you only read the file back.**
The reader is happy without the redundant RIB, without the RIB being on a super
cluster, and without the opening unit-change pointer -- so each is asserted
directly and has its own mutant.  If you change the writer, do not conclude from
a passing `cat` that it is right.

**A checksum of a PDP-10 file is over WORDS.**  `repack` rewrites every byte of
an image and not one word of it, so a byte-wise checksum fingerprints the
container rather than the filesystem, and the same structure in two packings
disagrees about every file.  `cmd_manifest.c` feeds each word to the CRC as five
bytes.  This is the one place the s5fs shape does not transfer, because a Unix
file really is bytes.

**Two implementations of the same source share the source's silences.**
`t10fs check` re-derives the format so that a clean check is not the reader
agreeing with itself -- and it still had the identical unbounded `CMCWPS` that
the fuzzer found in `structure.c`, because both were transcribed faithfully from
a routine that never states the bound. Independence catches a wrong *reading*;
only fuzzing and sanitizers catch what the source does not say. Run `make fuzz`
before believing a checker.

**Only the FIRST data pointer of `SAT.SYS` covers a RIB**, because the RIB is on
unit 0. Skipping one per unit reads the wrong SAT block on every unit but the
first, and still adds up -- it changed the free count on a real two-unit pack by
3,615 clusters without erroring.

**Do not read the SAT as an ordinary file.** Walking `SAT.SYS`'s data blocks in
order and taking the first `HOMSPU` of them reports zero free space, because the
leading blocks of the RIB's own cluster are filler. It is one SAT block per
retrieval pointer, at the first block of that pointer's cluster, skipping the
first pointer because it covers the RIB. `ONCMOD.MAC`'s `NXTSAT` is quoted in
[sources §3](docs/sources.md).

**Do not refuse a file that is shorter than its HOM block describes.** An
emulator writes a container only as far as the highest block ever used, so unit 1
of a real two-unit pack arrives 38,430 blocks short and every byte in it is
readable. Every block read is bounded individually in `image.c`; a whole-image
precondition on top of that only rejects good data. This reader had one, and a
real artifact found it.

**On a structure's second unit there is no MFD.** `HOMMFD` names a block within
the STRUCTURE, and on unit 1 that block lives on unit 0. Check `HOMLUN` and say
so, rather than following the pointer into whatever is at that offset -- which
reports "block 115490 is not a RIB" and explains nothing.

**A file's allocation contains its RIBs -- ALL of them.** TOPS-10 writes a
redundant copy of every RIB, and both the primary and the copy come out of the
file's own blocks; that is what `RIBALC`'s "INCLUDING BOTH RIBS" counts. Nothing
points at the copy, so it can only be found by reading blocks and matching
`RIBNAM`, `RIBEXT` and `RIBPPN` -- **not `CODRIB` alone**, because ordinary
binary data hits `777777` at word 126 often (seven times in one 1,240-block
file). On every sample the copy sits after the last data block, so skipping only
the primary is right by luck; on a fragmented file it lands in the middle and
every byte after it is wrong.

**Two entries may share a name.** `SUB.TXT` and `SUB.SFD` are different files;
only name AND extension identify one. Looking up a sub-file directory by name
alone finds whichever comes first in the directory.

**A file that calls itself `.SFD` need not be one.** `RIPDIR` in its RIB is what
makes it a directory; without that check its data gets walked as name/extension
pairs.

**Bound a directory by its own `RIBSIZ`, not by its allocation.** Reading to the
end of what is allocated decodes stale words into entries that look real: a first
version of this reader reported 28 PPNs where there are 16.

**Do not lay a struct over image bytes.** Not once, not "just for the HOM block",
not behind a `#pragma pack`. There is no host integer type that is a PDP-10 word,
so every word goes through `get()`/`put()` masked to 36 bits. The suite asserts
this is observable behaviour, not a coding convention.

**Do not let `poke` learn what a file is.** It writes words and knows nothing
about the structure. It exists so the test suite can build its own fixtures with
sh, and so a fuzzer can place a specific bad value at a specific word. When a
real writer arrives it goes behind one mutation path; `poke` is not the thin end
of that wedge.

**Do not truncate anything, ever.** Not a name, not a value, not a run of words
that mostly fits. `t10_sixbit_pack` refuses a seven-character name;
`parse_word` refuses a value wider than 36 bits; `poke` refuses a run that would
fall off the end rather than writing the part that fits. In `s5fs` silent
truncation produced two directory entries that looked distinct, were not, and the
checker called the image clean.

**`t10fs check` must not start using `structure.c`.** It re-derives the whole
walk from `t10fs.h` on purpose. The moment it shares the reader's interpretation,
a clean check stops being evidence and becomes the reader agreeing with itself --
and the three reader bugs found so far were all of the kind an independent walk
catches.

**The MFD lists itself.** `[1,1]` is the MFD, so any recursive walk needs a
visited set or it re-enters at every level. The first run of the checker against
a real disk reported 1,110,346 problems for exactly this reason. It is not a
cycle in the image; it is the shape of the format.

**The HOM blocks are inside the file system.** `HOME.SYS` is the file that holds
them. Reserving them as "outside" makes `HOME.SYS` look cross-linked with the
structure itself.

**Do not add a test without checking it can fail.** Add a mutant to
`tests/mutants.sh` that kills it. When that was first run here it immediately
found a check passing for the wrong reason — the aliasing guard in `repack` was
never being reached, because the clobber guard refused first. A test that has
never failed is not evidence.

**Do not commit anything out of a TOPS-10 image.** Not a fixture, not a hexdump,
not "just this one block for a test". Every fixture is built by the suite.

**Do not add a lossy packing to the `t10pack` table.** The five-7-bit-bytes tape
mode looks like a packing and is not one — it cannot represent an arbitrary word,
and putting it next to lossless entries is how `repack` silently destroys data.
It belongs with the tape front end.

## Finding your way around a running monitor, without symbols

Twice now the fastest way forward was to ask TOPS-10 a question rather than to
reason about what it might be doing, and both times the obstacle was that a
running monitor has no symbol table. It does not need one. `SYSTEM.EXE` is on
the disk this project reads, and every stopcode leaves a fingerprint in it:

```
STOPCD  ->  XCT [NAME:: PUSHJ P,DIE / SIXBIT /NAME/ / <type>,,<continue>]
```

So, entirely on the host:

1. `t10fs get` the monitor. It comes out as `le64` words -- 158,208 of them.
2. Search for `SIXBIT` of the stopcode's name. `IBZ` is `514272000000`.
3. Map that file word through the `.EXE` directory -- ten
   `file-page,,process-page` pairs at the front of the file -- to a memory
   address. That is the middle of the literal.
4. Search again for `XCT` of the literal's first word, `256000...`. The one hit
   is the instruction that raises the stopcode.

Then `break <that> / boot rp0`, and when it fires read the ACs. `F` is **AC 16**
(`S.MAC`'s `T10SYM`) and holds the DDB; `DEVFIL`, `DEVEXT` and `DEVPPN` are at
offsets 24, 25 and 26. That is how the `IBZ` fault was identified: `T1` held
`000001,,000001` at the branch, which is `[1,1]`, which meant the monitor was
reading a DIRECTORY, which led to `HOMPT1` in a few minutes.

**Two practical things.** SIMH's `examine` of an address reads PHYSICAL memory
while a breakpoint matches a VIRTUAL PC, and with `PGON` set on a KS10 those are
not the same -- so read the ACs, which are unambiguous, before trying to walk a
pointer. And do not run the test suite while an emulator is booting: the monitor
answers its own startup questions on a timer, and on a loaded host a boot that
takes seven minutes takes twenty-five and looks like a hang.

## Things to do first, if you are continuing

All eight phases in PLAN.md are done, and so is the BACKUP saveset reader that
was listed after them, and so is the thing that came after that: **a structure
this creates from nothing boots TOPS-10.**  `make bootable && make boot-test`.
The two claims deliberately NOT made are byte identity with a monitor-written
file and a BACKUP restore under the emulator, and both are described exactly
where they are refused.

Byte identity with a monitor-written file is closer than the old text here
claimed, and the remaining gap is smaller and more fixable.  Re-measured today:
**34 of 40 RIB words identical, 6 differ, and five of the six MUST** -- name,
access date, creation time, and a file at a different place with the checksum
that follows.  `RIBEST` and `RIBAUT` are identical now; earlier text calling them
blank was stale.

`RIBUNI` closed it.  "An APR serial this cannot honestly produce" was too
strong: its right half is 4097 and every boot here prints `CTY system 4097`, so
the serial is announced rather than unknown.  What was true is only that there is
no honest DEFAULT -- a pack can move to another machine, and the monitor clears
the word when it disagrees.  `put -S <octal>` is the `-C K` answer to that, and
with it **35 of 40 words are identical and all five differences MUST differ**:
name, dates, time, and a different cluster.

Reading the source properly also changed WHAT is written.  `RIBUNI` is two
fields, not one -- RH the APR serial, LH a bitmask of the drives that wrote the
file (`ORINUN`) -- and this tree had described the whole word as "an APR serial",
once as "its low fifteen bits".  Both halves go in together or not at all,
because `CLSRI9` blanks the word when the serial disagrees.

What the booted system still lacks is INSTALL content, not structure:
`SYS:SYSJOB.INI`, `SYS:TTY.INI` and `OPSER.SAV`, which the copied `SYSTEM.CMD`
asks to run.  `BOOT_FILES` is the knob.  A created structure also has none of
the skeleton files `REFRESH` would make -- see the gaps list below -- and boots
anyway.

If you add to `BOOT_FILES`, know that some monitor commands are not in the
monitor.  `COPY`, `TYPE`, `EXECUTE`, `COMPILE`, `LOAD` and `DEBUG` are
recognised and then handed whole to `SYS:COMPIL`, so without `COMPIL.EXE` every
one of them answers `?COMPIL.SAV not found` however many of the individual
programs are present.  That cost a `make prove` run: `COPY.EXE` was on the pack
and `COPY` still did not work.

**THAT INSTRUCTION USED TO SAY "do NOT spend time trying to hand a written tape
to BACKUP under the emulator", and it was wrong.**  It said MTA0: is "not
assignable" because TOPS-10 allocates tape drives through the operator and OPR
crashes at startup.  Tested:

    .ASSIGN MTA0:
    MTA0 assigned
    .ASSIGN MTA:
    MTA1 assigned

on a pack carrying no GALAXY at all.  Tape allocation never depended on OPR.
Somebody saw OPR crash and a tape fail in the same session and joined them, and
the inference sat here as a prohibition -- which is the shape of every stale
limitation found in this project: a correct observation wrapped in a wrong
explanation, and the explanation is what got written down.

DO run it.  It found things the word-for-word record comparison could not, and
what it found is in [validation](docs/validation.md).  In short: BACKUP reads our
save set, lists both files by name, and restores a SINGLE-RECORD file's contents
exactly.

**RUN THE CONTROL BEFORE BELIEVING ANY OF ITS OUTPUT.**  BACKUP here mis-prints
and mis-restores ITS OWN TAPES: `PRINT` on a DEC-written save set reports
`[0,0]`, `<777>`, garbage dates, "Unknown monitor" and 100 `%BKPIBL` errors, and
RESTORE truncates DEC's 548-word file to 2 blocks and its 935-word file to 4.
So `PRINT` output and multi-record restore fidelity are NOT usable evidence about
this project's writer.  A whole diagnosis was built on them and had to be thrown
away -- see validation.md, which records what each control took back.

AND THEN THE SOURCE SETTLED IT.  `BACKRS.MAC` has two fields that decide
whether a multi-record save set restores at all, and neither works without the
other: `NORMAL` clamps a new file's FIRST record to 400 octal = 256 data words
and discards the rest, and `CNTFIL` places every later record's data from
`F$RDW`, the relative data word -- zero means block 1, so unwritten it puts
every record on the same block.

`F$RDW` was dismissed once because it is zero on a DEC-written tape.  That was
backwards: it is zero there, and DEC's tape is precisely what does not restore.
With both written, DEC's BACKUP restores a 2048-word file this wrote to 16
blocks, BYTE-IDENTICAL to the original -- better than it manages with its own
tape.

AND %BKPSCE Size copy error WAS OURS TOO, though it appears on a DEC tape and was
written off for that reason.  A$LENG is in BYTES, and A$MODE decides whether that
means five 7-bit bytes to the word: this wrote WORDS with A$MODE zero, which is
.IOASC, so BACKUP divided by five and expected a fifth of the file.  BACKUP's own
writer fills A$MODE, A$BSIZ, A$LENG, A$ALLS and A$PROT from the RIB and IS the
specification -- see BK_IOASL in backup.h, which quotes it.

With all of them right the restore is SILENT: no warnings, 2 and 16 blocks as
they should be, both files byte-identical.

**bk.tap WAS WRITTEN BY back10**, Johnny Eriksson's host-side TOPS-10 BACKUP
utility, from https://www.pdc.kth.se/~bygg/tops/back10.tar .  Its O_SYSNAME block
type, its five-ASCII-characters-per-word text encoding, and the fact that it fills
the system name from `uname()`'s NODENAME all match -- so the `LINUX` in that
field is a HOSTNAME, not an operating system.  It is a host program's output, not
a DEC artifact, and a whole line of reasoning here rested on it being "what BACKUP
produces".

back10 is worth keeping in mind for a better reason: it INDEPENDENTLY AGREES with
what this project derived from DEC's source -- `pos[A_ALLS] = blockcount() * 128`,
`bckhdr[F_RDW] = dataoffset`, and 0400 as the first record's limit.  A third
implementation reaching the same three conclusions is the corroboration bk.tap
itself could never be.

The transcripts in the image directory say the same thing.  `bktest_transcript`
has BACKUP answering `?BKPCOM Can't OPEN mag tape` to every command, and
`tapeprobe_transcript` has `ASSIGN MTA0:` returning `?Device not assignable`
because `Device is controlled by the MDA device` -- GALAXY's tape allocator held
the drives.  NO TAPE WAS EVER WRITTEN BY BACKUP IN THAT EMULATOR.

That also rehabilitates the old refusal this file used to carry.  "TOPS-10
allocates tape drives through the operator" is TRUE when GALAXY is running -- MDA
takes the drives and ASSIGN is refused.  Tapes assign on the packs `make
bootable` builds because those carry no GALAXY at all.  The claim was
configuration-dependent, not wrong, and the configuration is what changed.

Read in INTERCHANGE mode with a save-set name -- which is how BACKUP.HLP says
distribution tapes must be read, since they omit system-dependent data on
purpose -- bk.tap restores with NO errors, though still truncated.  That
truncation is a question about that artifact, not about this project.

`make interop IMAGE=...` is the level-1 test: it boots TOPS-10 on a structure
this wrote to and has the monitor read, copy and DSKRAT it.  Run it after
touching write.c.

`make prove IMAGE=...` is the harder one, and the one to run after touching
write.c or mkfs: it runs DSKRAT against a structure this CREATED rather than one
it edited, then makes the monitor allocate and write on it and runs DSKRAT
again.  The second run is the point -- if this and TOPS-10 ever disagree about
which clusters are free, that is where it appears, as clusters owned by two
files.  Two boots, most of an hour.  Its one standing finding is 41 lost
clusters, which are the reserved boot area and are explained in validation.md;
`t10fs check` counts the same 41, so the assertion is that the two agree rather
than that the number is zero.  Multiply-used or free clusters are the failure
that matters and have never appeared.

Phase 6 is done: `src/write.c` is the one mutation path, `put`/`del` are front
ends over it, and every mutating flow in the suite ends `check` clean.  Keep
cmd_check.c out of it; the moment the checker calls the writer, "clean" stops
being evidence.

Phase 4 is done: `t10fs check` is in `src/cmd_check.c`, and it deliberately does
**not** include `structure.h` — it decodes the format a second time from
`t10fs.h`, so that a clean check is evidence rather than the reader agreeing with
itself. Keep it that way; the moment it calls into `structure.c` it stops being
an oracle. It has been checked against `DSKRAT`, TOPS-10's own checker, which
agrees with it on a clean structure and on a damaged one.

If you need an artifact the samples do not have, you can make one: `t10fs poke`
the SAT of a COPY so the free space has the shape you need, boot it under SIMH,
and let the monitor write the file. That is how the multi-RIB case was got --
docs/validation.md has the recipe, and `tests/` has no dependency on any of it.

Before any of that, run everything once so you know the baseline is green on your
machine:

```console
$ make CFLAGS="-std=c99 -O2 -Wall -Wextra -pedantic -Werror"
$ make test && make test-san && sh tests/mutants.sh
$ make oracle IMAGE=/path/to/your/t10.dsk     # if you have one
```

## Why it looks like `s5fs`

Because most of the value of `s5fs` is architecture and discipline, and both
transfer: one mutation path, an independent checker, the structure/encoding
split, self-contained fixtures, mutation testing, `make test-san`, and the CI
shape. The `.clang-format`, the workflows, the docs-site machinery and the shape
of the fuzzer were lifted from it directly.

What did **not** transfer is in [design §out of scope](docs/design.md) and
[word-packing](docs/word-packing.md): the byte-order codec becomes a word packing,
the chained free list becomes a bitmap, and the general directory tree becomes a
two-level PPN scheme. Copying any of those three would have produced something
confidently wrong.

## Known gaps, stated plainly

This list is kept honest; several entries that used to be here — no writer, no
checker, no checksum verification, multi-RIB never exercised — are gone because
those are done. What is left:

- **The writer chains at most eight RIBs.** That is `WR_MAXRIB`, and past it a
  file is refused by name. Each RIB holds 84 data pointers, so eight of them
  describe 672 extents; a file needing more than that on a structure that
  fragmented is beyond what this will write.

- **`RIBUNI` has no default, so it needs `put -S` to be filled at all.** With
  `-S` a file this writes matches a monitor-written one in 35 of 40 RIB words and
  all five differences must differ; without it the word is zero, which is not a
  lie the monitor acts on. It is worth knowing why zero is safe rather than
  assuming it — the same question `RIBEST` got wrong. `FILUUO`'s `CLSRI9`, at
  CLOSE:

  ```
  LDB   T2,UNYKNM      ;KONTROL NUMBER
  LSH   T2,17
  IOR   T2,.C0ASN      ;APR NUMBER
  HRRZ  T3,RIBUNI+1(T1)
  CAIE  T3,(T2)        ;SAME AS BEFORE?
  SETZM RIBUNI+1(T1)   ;NO, NO UNITS YET WROTE
  HRRM  T2,RIBUNI+1(T1)
  ...  PUSHJ P,ORINUN  ;LIGHT BIT
  ```

  so the right half is a MACHINE IDENTITY — kontroller number and APR serial,
  4097 on the reference pack, which is the number its CTY banner prints — and the
  left half is a bitmask of the PHYSICAL DRIVE NUMBERS that have written the
  file (`ORINUN`: `LSH T2,@UDBPDN(U)`). Neither half is a fact about the
  structure: one is the processor and one is the cabling. And the monitor
  compares the right half with the running machine's and CLEARS THE WHOLE WORD
  when it differs, so a zero is not a lie it will act on — it is a file that has
  not been written on this machine yet, which is true.
- **`mkfs` makes no `SNAP.SYS` or `RECOV.SYS`, and this is now known to be
  RIGHT rather than merely defensible.** `REFSTR.MAC` allocates each one only if
  the operator supplied a block count, and skips it otherwise:

      NOCRS:  SKIPN   T4,SNPBKN       ;SKIP OF ALLOCATE CRASH.EXE
              JRST    NOSNP           ;NO SNAP.SYS
      NOSNP:  SKIPN   T4,RCVBKN       ;SKIP OF ALLCATE RECOV.SYS
              JRST    NORCV           ;NO RECOVERYS

  Zero is the count that means skip, and a structure REFRESHed without them is
  an ordinary structure and not a deficient one.  Adding them would mean adding
  two more options like `-C`; nothing has asked, and now nothing needs to.
- ~~**The `dbd9` packing is `corroborated`, not confirmed.**~~ **Closed**, and
  the argument sketched here is the one that closed it. `MODTBL` and the TM03
  frame tables between them show DEC had no mode putting two words in nine
  bytes, so `dbd9` is KLH10's own container and KLH10's source IS its
  specification — there is no DEC layout for it to be wrong about. And the
  "no artifact has been read" half was simply out of date: `tsu` was re-fetched,
  checked against its published SHA-256 (now recorded in sources.md), and
  round-tripped `dbd9`->`dbd9` and `dbd9`->`le64`->`dbd9` byte-identically over
  39,398,400 words, with the structure inside checking clean. That is the same
  evidence `le64` has. **Every packing is now `confirmed` or `structural`;
  nothing is left at `corroborated` or `unverified`.**
- **`core` is CONFIRMED as of this session, and the thing that settled it was a
  source previously written off.** The bitsavers TM03 scan was recorded here as
  un-OCR'd and useless; it carries a text layer, and `pdftotext -layout` lifts
  Table 2-12, "PDP-IO Core Dump Mode - Format Code 0000", straight out of it.
  Five frames, `B0-B7 / B8-B15 / B16-B23 / B24-B31 / 0 0 0 0 B32-B35`, which is
  `core_put` exactly.  **Re-check sources that were written off before treating
  a gap as permanent** — this one had been quoted as needing a real tape.
- The **`HOMSDL`, `HOMOPP` and `HOMREF`** words, and the rest of the HOM block
  past what `mkfs` writes, are transcribed but never exercised: a created
  structure leaves them zero and the monitor has not objected. Marked `[s]` in
  `t10fs.h`, which is the honest label, and not the same thing as knowing.
- ~~Every row of [on-disk-format §1](docs/on-disk-format.md) is measured against
  **the reference structure**, one image.~~ **Closed.** `sh tests/measure.sh`
  re-runs the whole section per image, and it now passes on three: the 7.04
  reference and both 7.03 distribution packs, a different monitor version and a
  different build. 118,195,200 words round-tripped byte-for-byte. A fourth image
  is how the claim gets tested again, not how it gets rescued.
- `make oracle` needs an image that is not in this repo. There is no way around
  that and no intention to find one.
- The docs site (`gh-pages/`) is inherited machinery. It builds, its committed
  output is checked against a fresh build in CI, and its palette is this
  project's own -- but nothing here has designed a logo or a landing page beyond
  adapting `s5fs`'s. Its copy is generated from the Markdown, so the only thing
  that goes stale is `gh-pages/site.json`, which carries the card text and the
  status line by hand. It said "phase 1 of 8" long after all eight were done.
