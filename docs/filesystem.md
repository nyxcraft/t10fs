# The TOPS-10 disk file structure

What the format *is*, assembled from everything this project has established, with
the remaining gaps named. It is the document a second implementation could be
written from — and the one that says where such an implementation would still be
guessing.

> **This is a design document, not a specification.** DEC wrote the specification
> and it is `COMMOD.MAC`. Every offset here is transcribed from the monitor source
> ([sources](sources.md)); everything *interpretive* is this project's reading,
> and the reading has been wrong before. Where a claim rests on measurement rather
> than source, it says so.

**Evidence markers**, the same ones `src/t10fs.h` and `t10fs packings` use:

| | |
|---|---|
| **confirmed** | measured on a real structure, or given by the manual for the hardware that produces it |
| **sourced** | transcribed from DEC's own code, and read back correctly on a real structure |
| **corroborated** | an independent implementation agrees; no artifact read |
| **observed** | measured but not explained |
| **open** | not established. Listed in §12 rather than hidden here |

---

## 1. The word, and why it is the bottom layer

A PDP-10 word is **36 bits**, and 36 does not divide by 8. There is no natural
byte encoding, only conventions, and the container formats that carry PDP-10 data
chose different ones. So the bottom layer of any implementation is *word packing*,
not byte order — a larger abstraction than a byte-addressed filesystem needs.

Bit numbering is DEC's throughout: **bit 0 is the most significant**, bit 35 the
least. A word is written as two 18-bit halves, `lh,,rh`, which is exactly the
first and last six digits of the twelve-digit octal. Values are octal because
18 bits is six octal digits.

Four packings, all now **confirmed** or structural
([word-packing](word-packing.md)):

| packing | layout | where |
|---|---|---|
| `le64` | one word per 8-byte little-endian container, top 28 bits zero | SIMH disk images; `data8` elsewhere |
| `be64` | the same container, big-endian | structural — a choice, not a historical format |
| `core` | five tape frames per word: `B0-7 / B8-15 / B16-23 / B24-31 / 0 0 0 0 B32-35` | magtape core-dump mode. TM03 user guide, table 2-12 |
| `dbd9` | two words in nine bytes, sharing byte 4 | KLH10 disk images |

The `core` layout is the formatter's, not the monitor's: the driver hands over
words and a mode number and the hardware writes the frames, so the TM03 manual is
the primary source and `TM2KON.MAC`'s `MODTBL` only fixes the frame *count*.

**A whole-image round trip is the test that matters.** 118,195,200 words across
three real structures re-encode byte-for-byte, which is only possible if nothing
anywhere sets the 28 bits outside the word.

---

## 2. Blocks, clusters, units, structures

```
word ─── 36 bits
block ── 128 words                         (1024 bytes in le64, 576 in dbd9)
cluster ─ HOMBPC blocks                    the allocation unit
supercluster ─ HOMBSC blocks               the RIB-placement unit
unit ─── HOMBSC x HOMSCU blocks            one drive, one host file
structure ─ one or more units              named by HOMSNM, identical on each
```

- **A cluster is the unit of allocation.** Ten blocks on every sample pack.
- **A super-cluster is the unit of RIB placement**, and on all five sample packs
  it equals the cluster. That equality is what makes every cluster boundary a
  legal place for a RIB — which matters because a directory entry names a RIB by a
  *super-cluster index* and a RIB anywhere else cannot be named at all.
- **A unit is a whole host file**; a multi-unit structure is several files given
  together, in any order, because each unit's HOM block states which logical unit
  it is.
- `307,800` blocks is an RP06 *file structure*; the *drive* is `309,700`. The
  monitor holds five cylinders back and reaches them only in maintenance mode
  (`RPXKON.MAC`'s `BLKPRU`/`BLKPUM`). Confusing the two is a one-cylinder bug in
  any allocator.

---

## 3. The HOM block — the anchor

Every read starts here. Block **1**, with a redundant copy whose location the
block itself gives (`HOMHOM` = `LH,,RH` = primary,,secondary — 1 and 10 on every
sample). Word 0 is SIXBIT `HOM   `; word 126 is a self-identifying code
(`0707070`); word 127 is `BLKSLF`, the block's own number *within the unit*.

**`BLKSLF` travels with a copy.** A copy of block 1 keeps the value 1, so a reader
that treats a mismatch as corruption rejects valid copies. This was recorded as an
unexplained observation before the source was found, and the source confirmed it.

What the HOM block carries, in four groups:

**Identity** — `HOMNAM`, `HOMHID` (unit ID), `HOMSNM` (structure name),
`HOMLUN`/`HOMLOG` (logical unit number), `HOMPRV`/`HOMNXT` (unit chain),
`HOMSRC` (position in the `SYS:` search list).

**Geometry** — `HOMBPC`, `HOMBSC`, `HOMSCU`, `HOMSPU` (SAT blocks per unit).
`HOMSCU × HOMBSC` must equal the unit's block count: an independent arithmetic
check that the layout was read correctly.

**Retrieval-pointer format** — `HOMCNP`, `HOMCKP`, `HOMCLP`: three PDP-10 *byte
pointers*. **The pointer format is not fixed by the monitor** — it is written into
each structure. See §5.

**System-file locations** — `HOMSAT`, `HOMHMS`, `HOMBAD`, `HOMSWP`, `HOMMFD`,
`HOMCRS` and the rest of `HOMTAB`: plain block numbers within the *structure*.

And one field that is easy to miss and fatal to omit:

> **`HOMPT1` is a copy of the MFD's first retrieval pointer**, and `FILFND` turns
> it into a block for *every* directory read. Leave it zero and the monitor
> computes block 0, every user program dies with an illegal-instruction stopcode,
> and nothing in the structure looks wrong. This cost this project a phase.

---

## 4. Space: the SAT

Free space is a **bitmap**, not a chained free list — one bit per cluster, one
meaning "in use". Two consequences: recovering deleted files is genuinely feasible
(freeing a cluster does not overwrite it), and an allocator must read the bitmap
rather than follow a chain.

The bitmap is split across `HOMSPU` blocks, and the division is the monitor's own
arithmetic (`ONCMOD`'s `CMCWPS`):

```
clusters per SAT block   cps = (nclu - 1) / spu + 1
words per SAT block      wps = (cps - 1) / 36 + 1
```

**Each SAT block sits at the first cluster of the region it describes.** That is
the fact that makes a swapping area placed at a region boundary look like a
corrupt structure — and it is why `mkfs` puts the swap area mid-unit.

`SAT.SYS` is an ordinary file whose data blocks *are* those SAT blocks. Its first
data pointer covers its own RIB's cluster; the rest are the SAT blocks in order,
which is the rule both readers here and the monitor's `GTSRB` follow.

---

## 5. Files: the RIB

A file is a **Retrieval Information Block** plus the data its pointers describe.
The RIB carries identity, sizes, and the pointers.

**Identity and metadata** (all *sourced*): `RIBPPN`, `RIBNAM`, `RIBEXT` (extension
in the left half, access date in bits 24-35), `RIBPRV` (protection 0-8, mode 9-12,
creation time 13-23, creation date 24-35), `RIBSIZ` (length in **words**, a full
36-bit count), `RIBALC` (blocks allocated, **including both RIBs**), `RIBDEV`,
`RIBAUT`, `RIBTIM`, `RIBUFD`, `RIBEST`, `RIBSTS`, `RIBQTF`/`RIBQTO`.

Three worth calling out:

- **`RIBUFD`** names the UFD's data block. Leave it zero and individual lookups
  still work; only the monitor's *wildcard* scanner notices. Found that way.
- **`RIBUNI`** is two fields, not one: the left half a bitmask of physical drives
  that wrote the file, the right half the processor's APR serial. `FILUUO` zeroes
  the whole word when the serial disagrees with the running machine, so a mask
  without a matching serial is discarded rather than partly believed.
- **`RIBEST`** is the size the writing program guessed in advance, and the monitor
  reads it.

### 5.1 Retrieval pointers

A pointer is one word, three fields, and **the field widths come from the HOM
block's byte pointers rather than from the format**. On every sample structure:

| field | position | width |
|---|---|---|
| cluster count | bits 0-11 | 12 |
| checksum | bits 12-20 | 9 |
| cluster address | bits 21-35 | 15 |

12 + 9 + 15 = 36 — the three fields tile the word exactly, which is the check that
the decode is right. A 15-bit cluster address at ten blocks per cluster reaches
327,670 blocks, comfortably covering a unit's 307,800.

`RIBFIR` is an **AOBJN pointer**: left half a negative count of pointer slots,
right half the word offset of the first. A reader must bound both against the
block size before indexing.

**The checksum** is `CHKST1`'s folded checksum over the *first data word the
pointer covers* — not over the pointer, and not over the whole run. `RIPABC`
marks a pointer whose checksum is deliberately bad; `RIPNCK` (`RIPDIR` and
`RIPABC` together) marks a directory's, which go stale the first time the monitor
writes an entry.

**A unit-change pointer** has a zero cluster *count* and names the next unit in
its low six bits. The discriminator is the count, **not** the `RIPNUB` bit —
that bit overlaps the checksum field and so matches ordinary pointers too. A real
file's only data pointer was skipped exactly that way.

### 5.2 The redundant RIB

Every file has a second copy of its RIB, and **nothing points at it** — it is
found by reading. Which means its position is a convention, and there are three
legal ones, all seen:

| convention | where the copy sits | seen in |
|---|---|---|
| `REFSTR`, sparse system files | first block of a trailing cluster | `SAT.SYS`, `HOME.SYS` on the reference pack |
| the monitor, ordinary files | immediately after the last data block | `INITIA.EXE`: RIBs at offsets 0 and 53 |
| `t10fs write.c` | end of the allocation | so a directory can grow into the blocks between |

A reader must recognise a copy rather than assume a position: match the primary's
name, extension and PPN. Change only the primary and the copy stops being
recognised and starts being read as *data* — the file then reads back wrong at a
point unrelated to the rename.

**HOW THE MONITOR ITSELF GROWS A DIRECTORY**, measured rather than read: a UFD
left exactly full at 512 entries was handed to TOPS-10, which was asked to create
a file in it. It extended the directory by **one cluster** and appended **one
retrieval pointer** — the same shape this writer produces — and `RIBALC` came out
at 20 blocks either way. Side by side, `[1,2]` grown here and `[1,5]` grown by the
monitor are the same structure.

`RIBSIZ` was the one place they differed, and it no longer is.

**A directory's `RIBSIZ` is a whole number of blocks.** The experiment showed the
monitor rounding up in both directions — extending `[1,5]` from 1024 to 1152, and
writing its own three entries into a `[1,2]` this writer had left at 1040, again
landing on 1152, the end of the block the new entry fell in rather than 1046. That
prompted a look at the artifacts, and the rule holds without exception:

| pack | UFDs | SFDs | not a whole number of blocks |
|---|---|---|---|
| the reference RP06, 7.04 | 16 | 153 | **0** |
| `dskb.dsk`, 7.03 | 20 | 101 | **0** |
| `dskc.dsk`, 7.03 | 12 | 19 | **0** |

321 directories, two monitor versions, every one a block multiple — including the
empty ones, which are 0. **This writer now does the same**, in `dir_extend` as a
directory fills and in `mkfs` for the skeleton it lays down. Two words per entry
was legal and read correctly on both sides; a whole block is what DEC writes, and
there is no reason to be the only thing on the disk that does it differently.

With that, the two are the same object. On the pack `make prove` builds, `[1,2]`
grown by this writer and `[1,5]` grown by TOPS-10 agree in every structural field:

```
RIB 280 (ours): RIBSIZ 2200  RIBALC 24  data pointers 2
RIB 290 (DEC's): RIBSIZ 2200  RIBALC 24  data pointers 2
```

The consequence to keep hold of: rounding brings the whole rest of the block into
range as entry slots, so **everything it exposes has to be zeroed**. On a fresh
image those words are zero anyway, which is exactly why the test dirties a block
first — a cluster handed back and reissued is where the old contents would
otherwise be read as entries nobody wrote.

**A writer must not assume a position either**, and this cost a bug. Growing a
directory in `write.c` means moving the copy to the new end of the allocation and
zeroing the block it left, because a block that still looks like one of the file's
RIBs goes on being excluded from the file's data. That is correct for a directory
`write.c` laid out, and wrong for every other convention in the table above: run
against a directory whose last block held *entries*, the first version of that
code zeroed them. So the move is conditional on there actually being a copy at the
end — the same name/extension/PPN test a reader uses — and on it not being the
primary. Where there is no copy to move, the new cluster is simply more directory
and nothing is overwritten.

### 5.3 Chained RIBs

One RIB holds a bounded number of pointers, so a fragmented file needs more.

- **`RIBXRA`** names the next RIB: an extended-address bit, a RIB number, a unit,
  and a cluster. Decoding it as a plain block number is the classic error; on a
  single-unit structure it is even *usually right*, which is what makes it
  dangerous.
- **`RIBFLR`** is the cumulative count of **data** blocks in every earlier span —
  not the cumulative allocation. `EXTRIB`/`GETALC` compute it as `ACCALC - 2`
  with `GETALC` already subtracting two per RIB.
- `RIBSIZ` for a system file follows `REFSTR`'s `CMPSIZ` exactly:
  `(clusters_before_the_second_RIB × bpc − 1) × wpb`, computed *before* the second
  RIB is allocated.

---

## 6. Names and directories

A name is **SIXBIT**, six characters, plus a three-character extension in a
half-word. SIXBIT is `ASCII − 32` in six bits: no lowercase, and no `.` — which
is why a dot in a path can only be a file's extension separator and never part of
a directory name.

A directory is identified by a **PPN**, `[project,programmer]`, **written in
octal wherever TOPS-10 writes one**. Reading `[10,7]` as decimal opens a different
directory, silently. This project once created `[12,1]` from a decimal literal.

```
MFD  [1,1]   lists every UFD, and lists itself
UFD  [p,pn]  a user's directory
SFD  [p,pn,NAME,...]   sub-file directories, nested to MAXLVL = 5
```

**A directory is a file with `RIPDIR` set** in its status, and an empty one is a
file of no words. Entries are four words: name, extension-and-pointer, and access
data. The pointer to a file's RIB is a **compressed file pointer** — a
super-cluster index, not a block number — which is the reason a RIB must sit on a
super-cluster boundary.

On the reference structure the SFDs hold 1,524 files, nearly twice what the
top-level directories hold, so an implementation that stops at UFDs sees a third
of the disk.

---

## 7. A block is named four ways

This is the part most likely to produce a reader that is correct by accident on a
single-unit structure and wrong on a real one. The same physical block is
addressed differently depending on who is pointing at it:

| scheme | used by | conversion |
|---|---|---|
| cluster within a **unit** | retrieval pointers | `× HOMBPC`, on the pointer's current unit |
| **compressed file pointer** (super-cluster index) | directory entries | `× HOMBSC`, plus the unit from the entry |
| `RIBXRA`'s packed unit + cluster | RIB chains | unpack, then per-unit |
| plain block within the **structure** | `HOMSAT`, `HOMMFD`, `RIBUFD` | resolve across units |
| physical cylinder/track/sector | the boot chain only | drive geometry |

**On this, `COMMOD.MAC`'s comments are not what shipped.** They describe a
structure-wide block number and a cumulative per-unit address table; `CFP2BK`,
`GTSRB` and `FILIO` do neither. Take addressing from the code. Believing the
comments cost this project a wrong `RIBXRA` decode.

Pass a typed location, never a bare integer.

---

## 8. The system files

`REFRESH` creates these, and a structure without them is one whose own SAT has no
directory entry:

| file | what it is |
|---|---|
| `HOME.SYS` | the home area — both HOM blocks, the BAT blocks, the obsolete ISW blocks, the boot blocks. It owns **block 0**, and is the one file `FILIO` lets do I/O there without a stopcode |
| `SAT.SYS` | the allocation bitmap, as data |
| `BADBLK.SYS` | the bad-block table |
| `SWAP.SYS` | the swapping area |
| `CRASH.EXE` | a memory dump, `HOMK4C` K words. No default size: `ONCMOD` asks the operator |
| `SNAP.SYS`, `RECOV.SYS` | **optional.** `REFSTR` skips each unless the operator gave a block count, and zero is the count that means skip. Their absence is not a deficiency |

A **BAT block** sits one past each HOM block and holds the bad-region table.
`mkfs` writes them empty, which is legal.

---

## 9. Booting

The front end reads a bootstrap from physical blocks and then `BOOT` reads
`SYS:SYSTEM.EXE` *through the filesystem*. Three things must be right, and only
the first is obvious:

1. A boot chain in the reserved boot area, with the HOM block's boot word pointing
   at it.
2. **`HOMPT1`** — see §3. Without it every directory read computes block 0.
3. **File protection** — `055`, not the `057` default. A job runs as `[2,5]` and
   may not read `[1,4]` otherwise: `?Lookup error 2`, with nothing wrong on disk.

The boot area is marked in use in the SAT with **no owning file**, so DEC's own
checker reports it as "lost" clusters. That is wasted space and nothing more —
and real packs carry such clusters too: a 7.03 distribution pack has fourteen.

---

## 10. Dates, protection, quotas

- **Dates** are the monitor's own encoding, not an epoch offset, and `RIBTIM`
  carries a universal date-time while `RIBPRV`/`RIBEXT` carry the older split
  fields. Both are written.
- **Protection** is three octal digits in `RIBPRV` bits 0-8. The MONGEN defaults
  (`PRVFIL`, `PRVUFD`, `MFDPRV`, `SYSPRV`, `SYRDPR`, `SYNRPR`) are *patchable at
  build time*, so a structure's protections are a statement about its
  installation, not about the format.
- **Quotas** live in `RIBQTF`/`RIBQTO` and only for a UFD; `QTAINF` is how
  TOPS-10 spells "no limit".

---

## 11. The tape and archive layers

Not part of the disk structure, but the same discipline applies.

- A SIMH `.tap` is `<length><data><length>` records, odd lengths padded with the
  pad counted by neither length, tape marks as zero-length, and `0xFFFFFFFF` for
  end of medium.
- A **BACKUP save set** layers on those records: a 32-word header (`G$TYPE`,
  `G$SEQ`, `G$FLAG`, `G$CHK`, `G$SIZ`, `G$LND`, and `F$RDW` for a file record)
  plus 512 words of data area, in which optional blocks carry the path name and
  the file attributes.
- Two constraints only DEC's source states, and both are load-bearing: **a file's
  first record may carry at most 256 data words** (`BACKRS`'s `NORMAL` clamps it
  and discards the rest), and **`F$RDW` places every continuation record's data**
  — left zero, every record lands on block 1.
- **`A$LENG` is in bytes**, and `A$MODE` decides whether that means five 7-bit
  bytes to the word. `A$ALLS` is the allocation in words, `RIBALC × 128`.

---

## 12. The gap register

Everything above is either sourced or measured. This is what is not.

### 12.1 Fields transcribed but never exercised

Present in the header, marked `[s]`, and read by no code here — so nothing in this
project has seen them decode. Going through the monitor source settled **what each
one is**, which is a smaller gap than "unknown":

| field | `COMMOD` says | status |
|---|---|---|
| `HOMPHY` | physical address of this home block on this unit, LH; the other in RH | the only field here that needs drive geometry |
| `HOMPPN` | PPN of the user who refreshed the structure | an installation fact, not a format one |
| `HOMMNT`, `HOMSNP`, `HOMRCV` | the `HOMTAB` slots for `MAINT.SYS`, `SNAP.SYS`, `RECOV.SYS` | zero when the file does not exist, which is the normal case |
| `HOMNXT` | SIXBIT unit ID of the next unit in the structure | only meaningful multi-unit |
| `RIBVER` | *"(ENT) VERSION NUMBER (LIKE JOBVER)"* | zero on DEC's own files |
| `RIBPOS` | *"(ENT) logical block within STR of the last allocated group"* | **vestigial**: defined in `COMMOD` and referenced by no other monitor module. Zero on DEC's files |
| `BAFNBS`, `BAFCNT` | the two bad-region counts — see §12.3 | now documented; still not populated here |
| `MLACTS` | maximum account-string characters | a limit, not a field |

**`HOMUN1` has left this list.** It was here, and it is the field the monitor
*trusts* to decide whether a unit has an MFD at all:

```
	LDB	T2,UNYLUN##	;LOGICAL UNIT IN FILE STRUCTURE
	CAME	T2,HOMUN1##(P1)	;SKIP IF MFD STARTS ON THIS UNIT
	POPJ	P,		;IT DOESN'T
```

`t10fs check` now reads it and cross-checks it against where `HOMMFD` lands, and
against the other units' copies. Which is worth noting for a second reason: this
project hit that exact question from the other side — resolving `HOMMFD` across
units and landing on whatever sat at the offset — and solved it without ever
looking at the field that answers it.

### 12.2 Fields written but not independently verified

Twenty written by `write.c` or `mkfs` and marked `[s]` because no oracle has
confirmed the *value*, only that the monitor accepts it: `MAXLVL`, `HOM_LOG`,
`HOM_GRP`, `HOM_SIC`, `HOM_PUF`, `RIB_EST`, `RIB_DEV`, `RIB_AUT`, `RIB_FLR`,
`XRA_CNT_P/S`, `RIP_NDL`, `RIP_NFS`, `RIP_ABC`, and the six protection defaults.
`sh tests/fields.sh` keeps the list honest; promoting one needs a reason, not a
grep.

### 12.3 Structural questions still open

- ~~**Words 14 and 16 of the HOM block** differ in the byte pointer's address
  field, 3 against 5.~~ **Closed from the source.** `ONCMOD` reads all three with
  `HLLZ` — left half only — then `TLZ`s out the index and indirect bits, so it
  uses `P` and `S` and rebuilds the rest. The address half is not part of the
  format; it is whatever the in-core pointer held when the block was written,
  which is why two HOM images captured inside memory dumps differ there.
- ~~**`HOMSDL`, `HOMOPP`, `HOMREF`**: transcribed, never populated, never read.~~
  **Defined, from the source.** `HOMSDL` is this structure's position in the
  System Dump List, stored one-based with −1 meaning "not in it" (`ONCMOD`
  converts on the way in and out). `HOMOPP` is the structure's owner PPN, project
  in the left half and programmer in the right. `HOMREF` is the refresh flag,
  which this project already reads. What remains is that `mkfs` writes none of
  them — an omission with a known meaning rather than an unknown field.
- ~~**The bad-block table's real contents.**~~ **Documented.** `COMMOD` gives the
  BAT block in full, and the important part is that there are *two* counts,
  because two different programs write it:

  ```
  BAFFIR  1   LH = -max words available for the map, RH = where the pairs start
  BAFNBS  2   bad blocks found by the MAP program        \ subfields of word 2,
  BAFKDC  2   controller device code MAP used            / reached by byte pointer
  BAFCNT  3   distinct bad-region pairs the MONITOR added
  BAFREG  4   the first pair
  ```

  Each entry is **two words**: block count minus one, an "also bad on the other
  unit" bit, physical unit bit, controller number and processor number in the
  first; a three-bit entry version and the error bits in the second. The monitor
  walks them by building an AOBJN pointer from `BAFFIR`'s right half with a count
  of `BAFNBS + BAFCNT` — MAP's findings plus its own. **Addresses are logical, not
  physical**, which `COMMOD` states outright.

  So the format is no longer the gap — and the machinery is now **read and
  checked**, using damage invented for the purpose. `t10fs check` validates each
  BAT block's code word, that its pairs begin inside the block, and that
  2 × (`BAFNBR` + `BAFCNT`) fits the space `BAFFIR` declares. The suite fabricates
  five plausible regions (accepted), 258 impossible ones (caught), pairs starting
  outside the block, and a BAT block with the wrong code word.

  Two things came out of doing it. `mkfs` already writes `BAFFIR` **byte-identical
  to a real pack** — `777606,,000004`, meaning 122 words from word 4, which lands
  exactly on `BLKCOD`. And the suite's own hand-assembled fixtures had **no BAT
  blocks at all**, because nothing had ever read one; they have them now, which
  makes them more faithful structures than they were.

  **And `BAFELB` is settled too**, by `ONCMOD`'s `CHKBAT` — the routine that
  prints the operator's bad-block table, whose "First block" column has to decode
  it:

  ```
  MOVE  T1,BAFELB##(P2)  ;GET START OF REGION
  TLZ   T1,BATMSK##      ;MASK OUT ALL BUT ADDR
  MOVEI T2,BAPNTP##      ;IF OLD STYLE
  TDNN  T2,BAFAPN##(P2)  ;CHECK IT
  HRRZS T1               ;ONLY 18 BITS COUNT
  ```

  So **there are two entry formats.** `BATMSK` (777000) clears the top nine bits
  of the left half, which is where `BAFVER` and `BAFERR` live, leaving the low
  nine plus the whole right half — a 27-bit address. Then `BAPNTP`, bit 21 of the
  entry's *first* word, says whether to keep it: absent, `HRRZS` reduces the
  address to the right 18 bits.

  **The two widths explain each other.** Eighteen bits reaches 262,143 blocks and
  an RP06 is 307,800 — an old-style entry physically cannot address the whole of
  the drive this project's reference pack came off, which is presumably why a new
  style exists at all. That arithmetic is the closest thing to a confirmation
  available without a damaged drive.

  `check` decodes both formats and bounds each region against the unit, which is
  the only conclusion that needs no invented invariant: a region outside the unit
  is corruption whichever format it is in. The suite exercises the pair with *the
  same address word and one flag bit changed* — new-style out of range, old-style
  in range.

  Two positions had to be pinned down by elimination rather than read off, and
  both were briefly wrong here: `BAPNTP` is given only as a value, and it fits the
  single spare bit between `BAFKNM` (18-20) and `BAFAPN` (22-35); `BAFNBB` is bits
  0-8, the *top* nine of the left half, so it is `(word >> 27) & 777`. Marked
  `[s]`: no artifact here has a bad region, so this is transcription plus
  arithmetic, and the checker treats it as such.
- ~~**Physical geometry** beyond the block count.~~ **Closed from
  `RPXKON.MAC`**, and it turned out not to be a disk-format question at all.
  Three parallel tables indexed by unit type:

  | drive | blocks | maintenance | blocks/track | blocks/cyl | ⇒ cyl × trk |
  |---|---|---|---|---|---|
  | RP04/05 | 154,280 | 156,180 | 20 | 380 | 406 × 19 |
  | RP06 | 307,800 | 309,700 | 20 | 380 | 810 × 19 |
  | RM03 | 123,150 | 123,450 | 30 | 150 | 821 × 5 |
  | RP07 | 865,504 | 866,880 | 43 | 1,376 | 629 × 32 |

  Every row is self-consistent — 810 × 380 = 307,800, 406 × 380 = 154,280,
  821 × 150 = 123,150, 629 × 1,376 = 865,504 — which is the check that the table
  was read correctly. The conversion is `CONEC2` plus the sector split at
  `RPXDGO`:

  ```
  cylinder = blk / blocks_per_cylinder
  track    = (blk % blocks_per_cylinder) / blocks_per_track
  sector    = blk % blocks_per_track
  ```

  **And nothing on the disk stores any of it.** `HOMPHY` is the one field that
  claims to — "physical address of this home block on this unit" — and it is
  **zero on all three real structures**, with exactly one appearance in the
  monitor sources: its own definition. Physical addressing lives only in the
  driver, which is why a structure is portable between drives of the same size.
  `t10fs info` now names the drive when the block count identifies one.
- ~~**`bk.tap`'s provenance.**~~ **Answered: `back10` wrote it.** Johnny
  Eriksson's host-side TOPS-10 BACKUP utility,
  [`back10.tar`](https://www.pdc.kth.se/~bygg/tops/). Three things identify it:
  its `O_SYSNAME` block is type 4, the same number this project transcribed as
  `O$SYSN`; its `w_text()` writes 7-bit ASCII five characters to the word, which
  is why the system word decodes as ASCII and not SIXBIT; and it fills that field
  from `uname()` — specifically `me.nodename`, so **the `LINUX` in `bk.tap` is a
  hostname, not an operating system**. This machine is not called `linux`, so the
  tape was written elsewhere or in a container.

  It was not DEC's BACKUP: the transcripts beside the file show BACKUP answering
  `?BKPCOM Can't OPEN mag tape` to every command. It did not ship with the
  distribution either — that zip holds five files and no tape. And its contents
  were typed into the emulator through PIP the same afternoon, so it was made
  locally rather than downloaded.

  **And `back10` independently corroborates two findings this project made from
  DEC's source today**, which is worth more than the provenance:

  ```c
  pos[A_ALLS] = blockcount() * 128;   /* allocation in WORDS, not blocks */
  bckhdr[F_RDW] = dataoffset;         /* F_RDW == 015, on continuations */
  ```

  A third implementation, written by someone who had the manuals, agrees that
  `A$ALLS` is an allocation in words and that `F$RDW` must be written — the two
  fields whose absence broke `t10fs save`. `back10` also passes `0400` — 256 — as
  the first record's limit, the same constant as `BACKRS`'s `CAILE P1,400` clamp.

  **Still unresolved:** `bk.tap`'s continuation record carries `F$RDW` = 0 even
  though `back10`'s source sets it. Whether that is a different version, a code
  path not taken, or something else is a question about `back10`, not about this
  project, and it is the reason that tape does not restore cleanly.

### 12.4 Limits chosen rather than discovered

Not gaps in knowledge, but places where this implementation stops:

- **Eight chained RIBs**, 616 extents. Past that, a refusal naming the number.
- **A directory grows one cluster at a time**, and only while one RIB describes
  it — a directory whose RIB already chains is refused by name. One cluster is
  the smallest unit the SAT can hand out, and taking the cluster after the last
  when it is free keeps a directory that grows repeatedly down to one retrieval
  pointer instead of accumulating one per growth. The monitor grows one by exactly
  the same increment, and its `RIBSIZ` convention — a whole number of blocks — is
  measured in §5.2 and followed here.
- **`RIBUNI` needs `-S`**, because a pack can move to another machine and there is
  no honest default.
- **One image is evidence, not a specification.** §1 of
  [on-disk-format](on-disk-format.md) is measured on three structures now; three
  is better than one and still not a specification.

---

## 13. Traps

Each of these produced a reader or writer that worked until it didn't.

1. **The first monitor source a search returns for "TOPS-10 HOME block" is
   TOPS-20.** It half-matches, which is what makes it dangerous: build on it and
   the structure name decodes as zero.
2. **`RIPNUB` does not identify a unit-change pointer.** The zero count does.
3. **`RIBXRA` is not a block number.**
4. **PPNs are octal.**
5. **A copy of a block keeps the original's `BLKSLF`.**
6. **`COMMOD.MAC`'s addressing comments describe something that did not ship.**
7. **A tool's output is not evidence about your code until you have fed that tool
   a known-good input.** Four conclusions were retracted in one afternoon for want
   of a control, and the artifact at the bottom of it had been trusted for months.
