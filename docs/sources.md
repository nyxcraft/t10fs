# Sources

Where the structure facts come from, so that every constant this project ever
writes can name the file it came from.

`s5fs`'s `pdp11fs.h` cites the 2.9BSD header each field offset came from. This
document is the equivalent groundwork: it is the result of phase 2's first task —
*find the sources* — and it exists so the header that follows is a transcription
with a citation per line rather than a reconstruction from memory.

> **Copyright.** Everything below is read locally for validation. None of it is
> reproduced in this repo beyond the short symbol quotations needed to cite a
> constant, and no monitor source, disk image or DEC document is ever committed
> here. See [validation](validation.md).

---

## 1. The primary source

**`COMMOD.MAC`** — the TOPS-10 monitor's common *definitions* module. It carries
a titled section per on-disk structure and defines every word offset as an
assembler symbol with a comment. This is the file the header should be
transcribed from.

| | |
|---|---|
| tape | `BB-JR93K-BB`, saveset *"TSU 01 TOPS UPDATE … TOPS-10 monitor 704B(33714)"*, 16-Feb-1990 |
| path | `10,7/mon/commod.mac` |
| url | http://pdp-10.trailing-edge.com/bb-jr93k-bb/01/10,7/mon/commod.mac.html |
| version | **TOPS-10 monitor 7.04** |

Its table of contents names the sections that matter:

```
;    5. LIMITS OF VARIOUS FIELD WIDTHS IN FILE STRUCTURES.........  19
;    7. BLK - PARAMETERS WHICH APPEAR IN MORE THAN ONE DISK BLOCK.  22
;   14. HOM:    WORD POSITIONS IN HOME FILE DATA BLOCK............  54
;   19. MFD     WORD POSITIONS IN MASTER FILE DIRECTORY...........  79
;   22. PTR:    COPY OF RETRIEVAL POINTERS KEPT IN CORE ...........  83
;   24. RIB     WORD POSITIONS FOR RETRIEVAL INFORMATION BLOCK....  86
;   25. SAT BLOCKS................................................  91
;   31. UFD:    USER FILE DIRECTORY BLOCK......................... 113
```

The same tape carries the rest of the 7.04 monitor (`filfnd.mac`, `filio.mac`,
`filuuo.mac`, `oncmod.mac`, `refstr.mac`) and, in sibling directories, the
period's own utilities — including **`dskrat`**, TOPS-10's filesystem checker,
which is the level-2 validation oracle when `t10fs check` exists.

## 2. The version-drift question, answered

[on-disk-format §3](on-disk-format.md) listed "which of this changed across
monitor 5.x/6.x/7.x" as an open research question, and warned against assuming
TOPS-10 gives a stable format for free the way s5fs legitimately claims for
V7/2.8/2.9/2.10.

It is now measured rather than assumed. Diffing the `HOM` symbol definitions
between two monitors twelve years apart:

| tape | version | source |
|---|---|---|
| `dec-10-omona-u-mc9` | **monitor 6.03** (15717) | http://pdp-10.trailing-edge.com/dec-10-omona-u-mc9/01/commod.mac.html |
| `bb-jr93k-bb` | **monitor 7.04** (33714) | as above |

**Every symbol present in 6.03 has the same offset in 7.04.** The changes are
purely additive — 7.04 appends fields in the previously unused tail:

```
7.04 adds:  HOMFEB 61  HOMFEL 62  HOMFEA 101  HOMFES 102  HOMTCS 103
            HOMSDL 107  HOMOPP 110  HOMMSU 111  HOMCUS 112  HOMCUL 115
6.03 HOMEND 106  ->  7.04 HOMEND 115      (the end marker moves, nothing shifts)
```

The two apparent differences in shared symbols are spelling, not layout: 6.03
writes `HOMCOD==176` and `HOMSLF==177` as literals, while 7.04 writes them
through the shared block symbols `BLKCOD` and `BLKSLF` — which are defined in
the same file as `BLKCOD==:176` and `BLKSLF==:177`. Identical.

**What this licenses:** a reader written from the 7.04 definitions handles 6.03
structures for every field 6.03 knows about. **What it does not:** 5.x is still
unexamined, and this compares the HOM block only. The same diff should be run for
the RIB, SAT and UFD sections before the claim is widened.

## 3. What the source says, checked against the artifact

Every row below was read from `COMMOD.MAC` **and** verified against the reference
RP06 with `t10fs dump`. Offsets are octal, as the source writes them; the
`t10fs dump` column is decimal, as the tool prints them.

### The HOM block

| symbol | oct | dec | source comment | measured on the image |
|---|---|---|---|---|
| `HOMNAM` | 0 | 0 | `"HOM" IN SIXBIT` | `HOM   ` ✓ |
| `HOMHID` | 1 | 1 | `SIXBIT UNIT ID` | `DSKB0 ` ✓ |
| `HOMSRC` | 3 | 3 | position of this STR in the `SYS` search list | 0 ✓ |
| `HOMSNM` | 4 | 4 | `SIXBIT FILE STRUCTURE NAME` | `DSKB  ` ✓ |
| `HOMLUN` | 10 | 8 | logical unit number within structure | 0 ✓ |
| `HOMHOM` | 12 | 10 | `LH=` LBN of 1st home block, `RH=` LBN of the redundant one | `000001,,000012` — **blocks 1 and 10** ✓ |
| `HOMBSC` | 14 | 12 | blocks per super cluster | 10 |
| `HOMSCU` | 15 | 13 | super clusters per unit | 30780 |
| `HOMCNP` | 16 | 14 | byte pointer: cluster **count** in a retrieval pointer | `301400,,3` |
| `HOMCKP` | 17 | 15 | byte pointer: **checksum** in a retrieval pointer | `171100,,3` |
| `HOMCLP` | 20 | 16 | byte pointer: cluster **address** in a retrieval pointer | `001700,,3` |
| `HOMBPC` | 21 | 17 | blocks per cluster | 10 |
| `HOMSAT` | 34 | 28 | LBN within STR of the 1st RIB for `SAT.SYS` | 30 ✓ |
| `HOMHMS` | 35 | 29 | " for `HOME.SYS` | 50 |
| `HOMMFD` | 46 | 38 | " for the MFD, `[1,1].UFD` | 115490 ✓ |
| `BLKCOD` | 176 | 126 | self-identifying code, `RH` only | `707070` ✓ |
| `BLKSLF` | 177 | 127 | logical block within **unit** identifying itself | 1 / 10 ✓ |

Two of those are independent arithmetic confirmations that the layout is the
right one for this image, not merely a plausible reading:

- `HOMSCU` × `HOMBSC` = 30780 × 10 = **307,800** — exactly the block count of the
  image, computed from two fields that had to be read correctly to agree.
- `HOMHOM` = `1,,10` predicts home blocks at 1 and 10, which is exactly where a
  scan of all 307,800 blocks finds the primary pair.

### The retrieval pointer

`HOMCNP` / `HOMCKP` / `HOMCLP` are PDP-10 byte pointers, so the *format* of a
retrieval pointer is not fixed by the monitor — it is written into the HOM block
per structure. Decoding the three from this image (bits 0–5 = `P`, the count of
bits to the right of the byte; bits 6–11 = `S`, the byte size):

| field | P | S | bits |
|---|---|---|---|
| cluster count | 24 | 12 | 0–11 |
| checksum | 15 | 9 | 12–20 |
| cluster address | 0 | 15 | 21–35 |

12 + 9 + 15 = **36**: the three fields tile the word exactly, which is the check
that the decode is right. A 15-bit cluster address at 10 blocks per cluster
addresses 327,670 blocks, comfortably covering the unit's 307,800.

`COMMOD.MAC` §5 bounds all three — `LIMCNP` 18, `LIMCKP` 34, `LIMCLP` 23 — and
warns that exceeding the count size runs into a *unit change bit*, which a reader
must account for before treating the count field as a plain integer.

### The RIB

```
RIBFIR==:0    ;AOBJN POINTER TO FIRST RETRIEVAL POINTER IN THIS RIB
              ; LH=-MAX. POSSIBLE NO. POINTERS, RH=REL ADR OF FIRST PTR
RIBPPN==:1    ;PROJECT,PROGRAMMER # ... OF UFD IN WHICH THIS FILE APPEARS
RIBNAM==:2    ;6 CHAR FILE NAME IN SIXBIT (OR OCTAL PPN IF THIS FILE IS MFD OR UFD)
RIBEXT==:3    ;LH 3 CHAR FILE EXTENSION IN SIXBIT; BITS 24-35 ACCESS DATE
RIBPRV==:4    ;0-8 ACCESS CODE, 9-12 MODE, 13-23 CREATION TIME, 24-35 CREATION DATE
RIBSIZ==:5    ;WRITTEN LENGTH IN WORDS
RIBALC==:11   ;# OF BLOCKS ALLOCATED TO FILE INCLUDING BOTH RIBS
```

Verified by following `HOMSAT` and `HOMMFD` to the blocks they name:

- block 30 — `RIBFIR` = `777653,,000041` (an AOBJN pointer: 85 slots, first at 33),
  `RIBPPN` = `[1,4]`, `RIBNAM` = SIXBIT `SAT   `, `RIBEXT` LH = `SYS`. **`SAT.SYS`.**
- block 115490 — `RIBPPN` = `[1,1]`, `RIBNAM` = `1,,1`, `RIBEXT` LH = `UFD`.
  **The MFD**, and note `RIBNAM` holding the PPN rather than SIXBIT, exactly as
  the comment says it does for the MFD and UFDs.

### Directories

```
UFDNAM==:0    ;SIXBIT FILE NAME
UFDEXT==:1    ;LH=SIXBIT EXTENSION, RH=CUP
UFDCFP==:1    ;RH=COMPRESSED FILE POINTER TO RETRIEVAL BLOCK OF FILE (RIB)
              ; CONTAINS LOGICAL UNIT # WITHIN STR & SUPER CLUSTER ADDRESS.
              ;TO GET CLUSTER ADDRESS: DIVIDE BY NO. OF SUPER CLUSTERS PER UNIT
```

Entries are **word pairs**, and the MFD has the same format as a UFD — "NEITHER
THE MFD NOR THE UFD NAME APPEAR IN THE UFD". The compressed file pointer (CUP)
is not a block number: it must be divided by the super-clusters-per-unit to
separate the logical unit from the super-cluster address, then multiplied by
blocks-per-super-cluster. That arithmetic is a prime candidate for the "one
definition of any layout arithmetic" rule in [design](design.md).

### Limits worth having early

From `COMMOD.MAC` §5, which settles several questions outright:

```
XP BLKSIZ,^D128   ;NO. OF WORDS IN A DISK BLOCK (MUST BE POWER OF 2)
XP MAXLVL,5       ;ABSOLUTE MAX NUMBER OF NESTED SFD'S
XP LIMUFD,^D9     ;MAX. NO. OF BLOCKS IN MFD OR UFD
XP LIMNUS,^D6     ;NO. OF UNITS IN A RH FILE STRUCTURE
XP LIMWPS,^D7     ;MAX. NO. OF WORDS PER SAT BLOCK
```

`BLKSIZ` = 128 words confirms from the source what was previously only measured.
`MAXLVL` = 5 bounds SFD nesting, which matters directly for the cycle-guard
question in [on-disk-format §4](on-disk-format.md): a bounded depth is a real
bound to enforce, though it is a bound on what the monitor *writes*, not on what
a corrupt image can contain — so a reader must still enforce it rather than trust
it.

### The SAT

```
;PREFIX IS "SAB" (FOR STORAGE ALLOCATION DATA BLOCK)
;ALL 128 WORDS ARE USED FOR BITS
;ONE BIT FOR EACH CLUSTER OF BLOCKS ON UNIT
```

One bit per **cluster**, not per block — with `HOMBPC` = 10 on this structure,
one SAT bit covers ten blocks. **There is no on-disk header.** The `SAB*` symbols
describe the in-core form; a proposed on-disk header sits in the source behind
`REPEAT 0,<;POSTPONE TO LEVEL E>` and was never implemented.

**How many of the 128 words are bits is computed, not stored.** `ONCMOD.MAC`'s
`CMCWPS`:

```
COMLC1: nclusters = blocks per unit / blocks per cluster
SOS T2                  ; t = nclusters - 1
IDIV T2,<HOMSPU>        ; t = t / SAT blocks per unit
HRRM/AOS UNICPS         ; clusters per SAT = t + 1
IDIVI T2,^D36 / ADDI 1  ; words per SAT    = t / 36 + 1
```

On the reference RP06 that is 3848 clusters and **107** words — and those SAT
blocks do have words 107..127 zero, which is how the transcription was checked.

**And the SAT is not read as an ordinary file.** This cost a wrong answer before
the source was consulted: walking `SAT.SYS`'s data blocks in order and reading
the first `HOMSPU` of them reports *zero* free space, because the leading blocks
of the RIB's own cluster are filler. `ONCMOD.MAC`'s mount path
(`NXTSIS` → `MOVPTR` → `NXTSAT`) does this instead:

```
AOBJN T1,.+2      ;SKIP OVER 1ST. PTR. AS IT IS A "RIB"
MOVPTR: ... LDB T2,STYCLP ;GET CLUSTER ADR.
        DPB T2,SPYCLA     ;STORE IN SPT TABLE FOR THIS UNIT
NXTSAT: LDB T1,SPYCLA     ;GET CLUSTER ADR. OF THIS SAT BLOCK
        LDB T2,UNYBPC     ;GET # BLOCKS PER CLUSTER
        IMUL T2,T1        ;COMPUTE LOGICAL BLOCK # FOR THIS SAT
```

One SAT block per retrieval pointer, at the **first block of that pointer's
cluster**, skipping the first data pointer because it covers the RIB. The rest of
each cluster is not part of the table.

## 4. A trap, recorded

The first monitor source a search turns up for "TOPS-10 HOME block" is
`BOOT.MAC` on tape `BB-Y393M-SM`, which defines `HOMNAM`, `HOMID`, `HOMSNM`,
`HOMLUN`, `HOMRXB` and `CODHOM==707070` — and looks exactly like what is wanted.

**It is TOPS-20.** The tape's own saveset label is *"T20 V4.1 MONITOR SRC ATPCH
18"*, and the directory alongside it holds `GTJFN.MAC`, `JSYSA.MAC`, `JSYSF.MAC`
and `FORK.MAC` — JSYS and JFN are TOPS-20, not TOPS-10.

What makes it dangerous rather than merely wrong is that it half-works: its
`HOMNAM` is right, and `CODHOM==707070` at `+176` matches the TOPS-10 artifact
exactly. But `HOMSNM==+3` puts the structure name one word before where a TOPS-10
structure actually carries it, and a reader built on it would decode the pack ID
correctly and the structure name as zero.

This is [PLAN.md §8](../PLAN.md)'s "TOPS-10 and TOPS-20 are different filesystems,
not dialects of one" arriving as a concrete near-miss on the first search.
**Check the saveset label of any tape before trusting a file on it.**

## 5. Secondary sources

Useful for orientation and for cross-checking a reading, but the monitor source
is the authority.

| document | what it is | url |
|---|---|---|
| TOPS-10 Monitor Tables (AA-BJ92B-RB, Apr 1986) | DEC's own reference to the monitor's tables; names `HOM`, `MFD`, `UFD`, `RIB`, `SAT.SYS` but does not give the on-disk layouts | https://bitsavers.org/pdf/dec/pdp10/TOPS10_softwareNotebooks/vol18/AA-BJ92B-RB_TOPS-10_Monitor_Tables_Apr86.pdf |
| the same, as text, monitor 7.02 | the `montab` source of that manual, greppable | http://pdp-10.trailing-edge.com/bb-ee87b-sb/01/10,7/doc/montab.mem.html |
| TOPS-10 V7.04 Monitor Internals Course (Jun 1989) | course notes for the same monitor version as the primary source | http://www.bitsavers.org/pdf/dec/pdp10/TOPS10_monitorInternalsCourse/TOPS-10_Version_7.04_Monitor_Internals_Course_Jun89.pdf |

Note that bitsavers refuses automated fetches (HTTP 403); those two are listed
for a human to download, and nothing here depends on them.

## 6. Corroboration from other implementations

The monitor source says what TOPS-10 wrote. These say what other people, working
independently, believe the *containers* are — which is a different question and
the one the packing layer answers. Agreement among several is what
`corroborated` means.

**With one exception, which is worth stating precisely rather than leaving as a
loophole.** None of these is DEC, so none of them settles a layout DEC defined.
But a container DEC never defined has no DEC layout to be wrong about, and for
those the implementation that invented it *is* the specification. `dbd9` is that
case: two words in nine bytes is no DEC tape mode — `MODTBL` and the TM03 frame
tables account for every mode DEC had, and none of them packs that way — so
KLH10's own bit table is primary for it, not corroborating. The test is whether
a DEC format exists to be checked against, not whether the source is DEC's.

| claim | corroborated by |
|---|---|
| a disk image is one word per **8-byte little-endian** container | SIMH `PDP10/pdp10_rp.c` attaches with `sim_disk_attach_ex(..., RP_NUMWD * sizeof (d10), sizeof (d10), ...)`, and `sim_disk.c` byte-swaps that element only on a big-endian **host** — so the file is little-endian by definition. `pdp10-its-disassembler`'s `libword/data8-word.c` writes the same bytes and calls it `data8`. |
| a sector is **128 words** | SIMH `#define RP_NUMWD 128 /* 36b words/sector */` |
| the top 28 bits of a container are **never used** | `libword/data8-word.c` warns `"garbage in data8 word"` on any word with bits above 36 — the same invariant `make oracle` measures over 39,398,400 words |
| the magtape **core-dump** layout — *superseded, see below* | SIMH `PDP10/pdp10_tu.c` (`(v[0]<<28)|(v[1]<<20)|(v[2]<<12)|(v[3]<<4)|(b4 & 017)`); `libword/core-word.c`; KLH10 calls it `c36` |
| the dense **two-words-in-nine-bytes** layout | KLH10 `src/wfio.c` publishes the bit-position table, names the disk format `dbd9: Disk_BigEnd_Double (9/2)` and the identical tape format `H36` |
| an RP06 drive is **815 cylinders** | SIMH `#define RP06_CYL 815`, agreeing with the monitor's own `BLKPUM` maintenance-mode figure of 309,700 blocks |

**The core-dump row is no longer the basis for anything.** It is kept because the
agreement is real and because the history matters, but the layout is now settled
by a primary source: *TM03 Magnetic Tape Formatter User Guide*, EK-OTM03-UG-003,
3rd printing July 1979, page 2-18, Table 2-12, which gives the five frames bit by
bit. See [word-packing](word-packing.md). The lesson is worth more than the fact:
this project had recorded the bitsavers scan as un-OCR'd and therefore useless,
repeated that in four places, and never re-checked it. It has a text layer.

Two things that came out of this and were not expected:

- **`dbd9` is not hypothetical.** `t10pack.h` had described a dense packing as the
  reason the interface takes a group of words rather than a stride, with no such
  packing implemented. KLH10 uses one, and an RP06 image published in it —
  `T10-RP06.0-dbd9`, 177,292,800 bytes — is *exactly* the size `t10fs repack -P
  dbd9` produces from the reference structure. It is implemented now, and it is
  the first entry with more than one word per group.

- **The 810/815 distinction**, which is [on-disk-format §2.3](on-disk-format.md).
  This project had "geometry is RP06: 810 cylinders" recorded as a confirmed fact.
  It is confirmed about the *structure* and wrong about the *drive*, and the two
  had been conflated.

### Other formats these tools know about, not implemented here

KLH10's `WF_TYPENAMDEFS` lists `u36` (Unixified), `h36` (high density — this is
`dbd9`), `c36` (core dump — this is `core`), `a36` (ANSI ASCII, 7-bit), `s36`
(SIXBIT, 7-track) and `tnl` (text). `libword` additionally implements a 7-track
6-bit word and several machine-specific ones.

`a36` and `s36` are *text* encodings that cannot represent an arbitrary word, and
so must not go in the packing table — see [word-packing](word-packing.md). The
7-track word could, and will when there is a tape front end to want it.

### A neighbouring filesystem, for contrast

`pdp10-its-disassembler` includes `dskdmp.c`, which reads **ITS** disks — a
different PDP-10 filesystem again, with `UFD`/`URNDM` directories and **1024-word
blocks** rather than TOPS-10's 128. It is not a cross-check on anything here, but
it is a reminder that "PDP-10 disk image" names a container and not a filesystem,
which is why `-B` exists.

## 7. Other samples

One image is evidence, not a specification. Two more independent RP06 packs are
in the [TOPS-10 7.03 R1.4 pre-built image](https://steubentech.com/~talon/pdp10/)
(`tops10-1.4.tar.bz2`, 92 MB): `dskb.dsk` and `dskc.dsk`. They are a different
build from the reference — different unit IDs (`ONC312`, `HELLO`), a different
structure name (`DSKC`), and `DSKC` sits at position 1 in the search list rather
than 0.

Every field in §3 decodes the same way on all three, and the reader's results
agree with an independent Python transcription of the same offsets:

| structure | unit | PPNs | files | free |
|---|---|---|---|---|
| `DSKB` (reference) | `DSKB0` | 16 | 811 | 11.9% |
| `DSKB` | `ONC312` | 20 | 1398 | 16.5% |
| `DSKC` | `HELLO` | 12 | 34 | 94.2% |

`DSKC` being 94% free matters as a check: a SAT decode that simply returned
"everything is allocated" would look plausible on the two full packs and is
caught by the empty one.

Three more come from [gewtnet/tops10-disks](https://github.com/gewtnet/tops10-disks),
in KLH10's `dbd9` packing rather than SIMH's `le64`, fetched through the git-LFS
API and checked against their published SHA-256:

| object | bytes | SHA-256 | what it is |
|---|---|---|---|
| `tsu` | 177,292,800 | `ef2a09f2a632350ac364aab150c80b290249141688fab042adc17fa1a9136650` | structure `TSU`, unit `TSU0` — reads end to end |
| `T10-RP06.0-dbd9` | 177,292,800 | `1da719b0b03df849523bf6a5f6945bcb6cf6cba2afd3a2c85e2913373de59c7e` | structure `DSKB`, unit 0 of **two** |
| `T10-RP06.1-dbd9` | 155,157,120 | `269aba89bc549b37eba01160262cde1c678f524f79d1c04f5578e8a642711cec` | the same structure's unit 1, and a **short file** |

The hashes are written down because "checked against their published SHA-256" is
not a reproducible claim without them. They are the `oid` from each git-LFS
pointer, which is what `git lfs` verifies against, so they can be re-read from the
upstream repository as well as re-computed here. Fetch one without a git-lfs
client by asking the batch API for it:

```console
$ curl -sS -X POST https://github.com/gewtnet/tops10-disks.git/info/lfs/objects/batch \
    -H 'Accept: application/vnd.git-lfs+json' -H 'Content-Type: application/vnd.git-lfs+json' \
    -d '{"operation":"download","transfers":["basic"],
         "objects":[{"oid":"ef2a09f2...","size":177292800}]}'
```

The pair is a real multi-unit structure, and it is what multi-unit support was
built and tested against: 951 files, 607 of them with their RIB on unit 1.

Like the reference image, none of these is **committed here**.

## 8. Addressing, from the code rather than the comments

A structure names a block four different ways, and this is the one place the
comments in `COMMOD.MAC` and the code in `FILFND`/`FILIO`/`ONCMOD` disagree. The
code is what shipped, so the code wins; the disagreements are recorded because
the comments are what a reader finds first.

| encoding | what it is | source |
|---|---|---|
| cluster in a retrieval pointer | relative to the unit named by the preceding unit-change pointer | ONCMOD `MOVPTR` |
| compressed file pointer (CUP) | `IDIV` by the structure-wide `STRSCU`: quotient is the unit, remainder × `STRBSC` is the block | **`FILFND` `CFP2BK`** |
| `RIBXRA` | a packed unit + **cluster**, the same word as the monitor's `DEVRIB` | **`FILIO` ~5540**, fields in `COMMOD` `DEVRIB` |
| `HOMSAT` / `HOMMFD` | a plain block number **on unit 0** | **`ONCMOD` `GTSRB`** → `REDRUN`, with `U` still the structure's first unit |

```
CFP2BK::HRRZ	T4,UNISTR(U)	;LOC OF STR DATA BLOCK
	HRRZ	T3,STRSCU##(T4)	;NO. OF SUPER CLUSTERS/UNIT
	IDIV	T1,T3		;CONVERT TO UNIT, SUPER CLUSTER NO.
	JUMPE	T2,CPOPJ##	;BLOCK 0 IS ILLEGAL
	...
	HLRZ	T2,STRBSC##(T4)	;NO. OF BLOCKS/SUPER CLUSTER
	IMUL	T2,T1		;CONVERT SUPER CLUSTER TO BLOCK ADR
```

Three things follow that a careful reading of the comments alone would have got
wrong:

- **`STRSCU` and `STRBSC` are per-STRUCTURE**, not per-unit — `STRSCU` is
  "COMPUTED BY ((UNIBPU-1)/STRBSC)+1". So the CUP conversion does not depend on
  how big any particular unit is, and **structures of mixed unit sizes need no
  special handling at all**. This project refused them until `CFP2BK` was read.
- **A super-cluster remainder of zero is invalid** — `JUMPE T2,CPOPJ ;BLOCK 0 IS
  ILLEGAL`. It is the front of a unit, not a file.
- **`RIBXRA` is not a block number.** `FILIO` builds it with
  `LDB T1,STYCLP ;EXTRACT CLUSTER ADDRESS FROM POINTER / DPB T1,DEYRBA /
  DPB T3,DEYRBU ;INSERT EXTENDED RIB LOGICAL UNIT NUMBER`, so it packs a 4-bit
  unit at DEC bit 12 and a 23-bit *cluster* at DEC bit 35. Note that unit field
  is **four** bits while the unit-change pointer's is six (`LIMNUS`).

And one comment that is simply not what ships: `COMMOD` calls the HOM block's
file table "LOGICAL BLOCK NO. WITHIN STR (NOT UNIT)", and describes converting a
CUP by searching a cumulative per-unit table. `GTSRB` reads `HOMSAT` from unit 0,
and `CFP2BK` divides. On every sample both readings agree, because the values are
smaller than one unit — so only the source distinguishes them.

## 9. What is still open

- ~~**Multi-RIB files.**~~ **Settled.** No file on any sample structure needed a
  second RIB, so one was *manufactured*: the SAT of a copy was rewritten to
  leave only isolated free clusters and TOPS-10 was booted under SIMH to write
  the file. It decoded correctly and exposed a bug every sample had hidden —
  the redundant RIB copy, which comes out of the file's own allocation. See
  [validation](validation.md).

  **`RIBFLR` was recorded here as "read in the source and used nowhere". That
  was wrong**, and wrong in the direction that matters: it is the field a writer
  needs in order to CHAIN RIBs, so dismissing it would mislead exactly the person
  who takes that on. `FILUUO`, `FILFND` and `FILIO` all read it —

  ```
  SETZM  RIBFLR+1(T1)     ;BLOCK 0 STARTS PRIME RIB
  MOVE   T2,RIBFLR+1(T1)  ;GET FIRST BLOCK NUMBER IN RIB
  SKIPE  RIBFLR+1(T1)     ;SKIP IF EXTENDABLE RIB
  SETZM  (P)              ;NOT EXTENDABLE, RIBFLR IS GARBAGE
  SKIPN  RIBFLR+1(P1)     ;NOT EXTENDED, NON-0 RIBFLR MEANS OLD FILE
  ```

  — and the artifact agrees: the manufactured multi-RIB `FRAG.TMP` has four RIB
  blocks, the prime pair carrying `RIBFLR` 0 and the extended pair carrying 838,
  which is where the second RIB's pointers start. Zero in a prime RIB, the
  file-relative first block in an extended one.
- ~~**Multi-unit structures.**~~ **Settled.** Fully supported, including units
  of different sizes; a real two-unit pack is among the samples and found two
  bugs. The refusal this entry describes was removed once `CFP2BK`, `GTSRB` and
  `FILIO` were read in the source rather than inferred from COMMOD's comments,
  which describe an addressing scheme that is not what shipped.
- ~~**The RIB / SAT / UFD version diff.**~~ **Settled, and by measurement.**
  Every symbol `t10fs.h` cites — 84, with the list taken out of the header's own
  comments rather than kept beside them — compared across four `COMMOD.MAC`:

  | | date | tape |
  |---|---|---|
  | 6.03 | 1977-03-22 | `dec-10-omona-u-mc9` |
  | 6.03A | 1978-09-21 | `de-10-omona-v-mc9` |
  | 7.03 | 1985-11-13 | `BB-X140B` |
  | 7.04 | 1989-11-29 | `BB-JR93K-BB` — read off the disk with `t10fs cat`, not downloaded |

  **82 are identical in all four**: every word offset, every block code, every
  status bit, every field width, across twelve years. Two changed, and both are
  MONGEN protection *defaults* rather than layout — `SYRDPR` 555000 → 355000 and
  `SYNRPR` 557000 → 357000, between 6.03 and 6.03A. This project carries the
  later pair, which is what the reference pack was refreshed with — and nothing
  needs to select between them. Those two symbols occur in four places in the
  entire monitor: their definition in `COMMOD`, and the two lines of `REFSTR` that
  stamp them into a file when it is created. **Nothing reads them back.** The
  monitor enforces whatever access code each file's own `RIBPRV` carries, so the
  value on a disk records which refresher made it and is not compared against
  anything. A 6.03 monitor handed a pack made here sees system files with
  slightly different access codes than its own `REFRESH` would have written, and
  honours them.

  `sh tests/version-diff.sh` re-runs it. It needs the network, so it is not part
  of `make test`; it reads the 7.04 source out of `[10,7,MON]COMMOD.MAC` on the
  structure whose format it describes, and fetches the other three from the
  archive the citations already point at.

  **Three bugs in that script are worth more than the result**, because each one
  produced a *wrong answer that looked right*. The first version, in awk, matched
  nothing and reported "0 disagreeing" over four files of dashes. Adding a
  minimum-definitions guard caught that; then `MFDPRV` came back "not defined in
  any version", because 7.04 writes it as `ND MFDPRV,555000` and the regex only
  knew `==:`. Then six protection defaults came back "added after 1977", because
  6.03 writes them as `IFNDEF PRVFIL,<PRVFIL==057>`. And `HOMUN1` came back added,
  because 6.03 writes `HOMUN1=50` with one `=`. Only after all four forms were
  handled did the two real changes appear. None of them was visible from reading
  the code; every one came from checking a surprising line by hand.

  **5.x is not in the archive.** That 1977 file is the oldest `COMMOD.MAC` in it,
  and 5.x is the era in which this structure was still moving: the disk service
  was rewritten in 5.01 and again in 5.02, and sub-file directories arrived in
  5.06. So nothing here claims 5.x, and that is a statement about what changed
  rather than a formality.
- ~~**Checksums.**~~ **Settled in phase 6.** `FILIO.MAC`'s `CHKST1` computes a
  *folded* checksum whose width is the size field of the structure's own
  `HOMCKP`:

  ```
  CHKST1: MOVE T4,STYCKP(T4)       ;the structure's checksum byte pointer
          LDB  T3,[POINT 6,T4,11]  ;its SIZE field
          MOVNS T3                 ;negate, for LSH
          TLZA T4,770000           ;force P to 0 -- the byte is the LOW S bits
                                   ;...and skip the ADD on the first pass
  CHKSM1: ADD  T2,T1               ;fold the byte back in
          LDB  T1,T4               ;take the low S bits
          LSH  T2,(T3)             ;shift them off
          JUMPN T2,CHKSM1          ;until nothing is left
  ```

  The word it covers is the **first data word the pointer covers** — not the
  first word of its first block, because a file's allocation includes its RIBs
  and the first pointer's group begins with one. `REFSTR.MAC` says so in the
  name of the routine that computes it: "COMPUTE CHECKSUM FOR 1ST DATA BLOCK OF
  FILE".

  **Verified against the artifact: 666 of 666 retrieval pointers on the
  reference pack agree**, once the 160 files carrying `RIPABC` — the monitor's
  own "always bad checksum" bit — are excluded. Across all six sample packs the
  only remaining disagreements are pointers whose stored checksum is **zero**,
  which is `CHECK0`, the placeholder `REFSTR` writes when it allocates a pointer
  and before `CHKFDB` fills it in. Because `cksum(0)` is itself zero, an unset
  checksum and a legitimate one cannot be told apart, so `t10fs check` does not
  report a stored zero. `t10fs cksum` exposes the arithmetic on its own.
- ~~**Two extra copies of the HOM block**, at blocks 4139 and 245979.~~
  **Settled, and they are not copies of the HOM block in any interesting sense.**
  The question recorded here was whether `HOME.SYS` owned them. It does not: its
  retrieval pointers cover clusters 0, 1, 5 and 6 and nothing else.

  Asking `t10fs check` instead — clear those two SAT bits on a copy and it names
  whoever claims them — gives the owners at once:

  ```
  [1,4]CRASH.EXE:    cluster 413   (block 4130) is used but not marked in the SAT
  [10,1]SER001.EXE:  cluster 24597 (block 245970) is used but not marked in the SAT
  ```

  Both files are 524,800 words, which is 4,100 data blocks, which is `HOMK4C`:
  512K for `CRASH.SAV`, times eight blocks to the K, plus the four `ONCMOD` adds
  for an `.EXE` directory page. **They are 512K memory dumps** — and the HOM
  image sits at *relative block 4070 of both*, the same offset, so the same
  memory address. `SER001.EXE` in `[10,1]` is a saved one.

  So these are the monitor's own in-core copy of the HOM block, captured in two
  crash dumps. They are byte-for-byte identical to each other and differ from the
  live HOM block in exactly two words.

  **And the two words explain themselves.** They are `HOMCNP` and `HOMCLP`, and
  the difference is the byte pointer's `Y` field: `3` live, `5` in the dumps.
  `Y` is not a disk offset — `COMMOD` defines the in-core pointers as
  `STYCNP::!POINT 0,T2,0`, so `Y` is an ACCUMULATOR NUMBER, and `T2` is AC 3
  while `T4` is AC 5. Whichever accumulator the monitor that wrote a HOM block
  happened to be using ends up on the disk.

  It cannot matter, either, because `ONCMOD`'s `MOVSTR` takes only the left half
  back out:

  ```
  HLLZ  T1,HOMCNP##(P1)
  TLZ   T1,77
  HLLM  T1,STYCNP##(P2)
  ```

  — `P` and `S`, with the `I`, `X` and `Y` fields masked off and the monitor's own
  `Y` left in place. The right half of those three words on disk is decoration.

- ~~**`.SFD` sub-file directories.**~~ **Settled.** 138 of them on the reference
  structure, read and written, nesting bounded by the monitor's own `MAXLVL` of
  5 — enforced rather than trusted, because that bounds what the monitor
  *writes*, not what a corrupt image can contain.
