# On-disk format

What is known about the TOPS-10 disk file structure, what is only observed, and
what is not known at all. Keeping those three apart is the point of this
document.

> **This document is not a specification, and `src/t10fs.h` was not written from
> it.** §1 is what has been *measured*; §2 is what has been *observed*; §3 points
> at the monitor source, which is where every constant in the header actually
> came from. If those three ever disagree, the source wins and this document is
> what needs correcting.

The reference structure throughout is the SIMH RP06 image that
[`tops10-in-a-box`](https://github.com/nyxcraft) boots: 315,187,200 bytes,
structure name `DSKB`. It is **not in this repo and never will be** — see
[validation](validation.md) for the copyright rule.

---

## 1. Confirmed

Measured against real structures, reproducible with the tools in this repo. Each
row says how.

**Every general row here is now measured on three structures, not one.**
`sh tests/measure.sh bin/t10fs <image>...` re-runs the whole section per image.
For a long time this section rested on the reference pack alone, which is exactly
what its own preamble warns against; the other two come from the **7.03**
distribution, a different monitor version and a different build:

| structure | version | unit | files | outcome |
|---|---|---|---|---|
| the reference RP06 | 7.04 | `DSKB0` | 3069 | 5/5 |
| `dskb.dsk` | 7.03 | `ONC312` | 3226 | 5/5 |
| `dskc.dsk` | 7.03 | `HELLO` | 34 | 5/5 |

118,195,200 words round-tripped byte-for-byte, and again through the magtape
packing and back. The rows that are *about* the reference pack — its name, its
PPNs — are facts about one artifact and were never general claims; they stay
where they are and `measure.sh` does not check them.

| fact | evidence |
|---|---|
| Words are **36 bits** | `make oracle`: all 39,398,400 words re-encode byte-for-byte after being masked to 36 bits, so nothing in the image sets the other 28 |
| Stored **one word per 8-byte little-endian container** | first 8 bytes of block 1 are `00 00 b4 2f 0a 00 00 00` = `0505755000000` = SIXBIT `HOM   `; and the whole-image round trip above |
| A block is **128 words = 1024 bytes** | 315,187,200 = 307,800 × 1024 exactly; every structure landmark found so far sits on a 1024-byte boundary |
| The unit is an RP06's **usable** area | 307,800 = 810 cylinders × 19 tracks × 20 sectors — and the drive has 815; see below |
| Names are **SIXBIT**, six characters | `t10fs dump` of the HOM block yields `HOM   `, `DSKB0 `, `DSKB  ` with no decoding heuristics |
| The structure is named `DSKB` | SIXBIT in the HOM block, and `DSKB0` — a unit within it — beside it |
| A **HOM block is at block 1** | `t10fs info` reports it; word 0 is SIXBIT `HOM   ` |

Reproduce the last one on any image:

```console
$ t10fs dump t10.dsk 1 | head -3
block 1 of t10.dsk (le64, 128 words)
    0  505755000000  505755,,000000  |HOM   |  |Q>h..|
    1  446353422000  446353,,422000  |DSKB0 |  |IN\$.|
```

---

## 2. Observed, and not yet explained

These are measurements, not interpretations. They are recorded because they are
what phase 2 has to account for, and because an observation written down before
a theory is worth more than one recalled afterwards.

### 2.1 There are four HOM-like blocks, not two

Scanning all 307,800 blocks for a word 0 of SIXBIT `HOM   ` finds **1, 10, 4139
and 245979**. The plan for this project recorded two (1 and a duplicate at 10);
the image has four.

They are not all copies of one another:

| blocks | relationship |
|---|---|
| 4139 and 245979 | byte-for-byte identical to each other |
| 1 and 10 | differ in exactly one word: word 127 |
| 1 and 4139 | differ in exactly two words: 14 and 16 |

### 2.2 Word 127 varies across the copies

| block | word 127 | words 14 / 16 |
|---|---|---|
| 1 | `000000000001` | `301400000003` / `001700000003` |
| 10 | `000000000012` | `301400000003` / `001700000003` |
| 4139 | `000000000001` | `301400000005` / `001700000005` |
| 245979 | `000000000001` | `301400000005` / `001700000005` |

Word 127 of block 10 is octal 12, which is decimal 10 — its own block number.
Word 127 of block 1 is 1, which is *also* its own block number. But blocks 4139
and 245979 both carry 1, which is neither.

**RESOLVED — and the caution was worth issuing.** The monitor source
([sources](sources.md)) defines word 127 as `BLKSLF`, *"logical block within
unit (not STR) to identify self"*. So it **is** a self-identifying block number,
and the reason blocks 4139 and 245979 carry 1 is that they are *copies of block
1* — the identifier travels with the copy rather than describing where the copy
landed. `HOME.SYS` is documented in the same file as a sparse file holding
home-block data, which made it the obvious owner of those two blocks — and it is
not. **Settled in [sources §9](sources.md): the owners are `[1,4]CRASH.EXE` and
`[10,1]SER001.EXE`, two 512K memory dumps, each carrying a HOM image at the same
relative block 4070.** `HOME.SYS`'s pointers cover clusters 0, 1, 5 and 6 and
nothing else.

The original warning here — *do not conclude word 127 is the block's own
address* — would have produced a reader that rejected two valid copies as
corrupt. Recording the observation before having a theory is what made the
source's answer immediately checkable.

Words 14 and 16 are `HOMCNP` and `HOMCLP`, the byte pointers that define the
cluster-count and cluster-address fields of a retrieval pointer. Between the two
pairs of blocks they agree in `P` and `S` — the format is the same — and differ
only in the byte pointer's address field, 3 against 5.

**RESOLVED, from the source: that field is not part of the format.** `ONCMOD`
reads all three byte pointers with `HLLZ`, which keeps the left half and zeroes
the right, then clears the index and indirect bits out of what is left:

```
	HLLZ	T1,HOMCNP##(P1)
	TLZ	T1,77
	HLLM	T1,STYCNP##(P2)
```

So the monitor takes `P` and `S` and rebuilds everything else. The address half is
whatever the in-core byte pointer happened to hold when the block was written,
which is why two HOM images captured inside memory dumps at different moments
differ there and the two real HOM blocks do not. A reader must mask it; a writer
may put anything in it.

### 2.3 810 cylinders, not 815 — and that is not a truncated image

All three sample structures are 307,800 blocks, but an RP06 drive is **815**
cylinders, which SIMH models as `RP06_CYL 815` (`PDP10/pdp10_rp.c`) for a
capacity of 309,700 blocks. The image files being smaller is not damage and not
a sparse-file artifact.

The monitor says so itself, in `RPXKON.MAC`'s device tables:

```
;BLOCKS PER UNIT
BLKPRU:	DEC	307800		;(RP06) 810 CYLINDERS
;BLOCKS PER UNIT IN MAINTENANCE MODE
BLKPUM:	DEC	309700		;(RP06) 815 CYLINDERS
;BLOCKS PER TRACK,,BLOCKS PER CYLINDER
BLKPTC:	XWD	^D20,^D380	;(RP06)
```

TOPS-10 uses 810 cylinders and holds the last five back; they are reachable only
in maintenance mode. So "the RP06 is 307,800 blocks" is a statement about the
*file structure*, and "the RP06 is 309,700 blocks" is a statement about the
*drive*. Both are true and they are not the same claim — which is exactly the
sort of thing that becomes a one-cylinder bug in a writer.

The same table gives the other units, and it is the citation the geometry module
will need in phase 6: RP04/05 154,280 (406 cyl), RM03 123,150 (821), RP07
865,504, RM05 467,970, RM80 234,780 — each with its maintenance-mode counterpart
and its blocks-per-track/cylinder pair.

### 2.4 About 30% of the structure is untouched

93,310 of 307,800 blocks are entirely zero, and block 0 is entirely zero. That
last is worth noting for whoever writes the allocator: whatever block 0 is for on
this structure, it is not in use here.

### 2.5 Directory-shaped data exists where expected

Blocks sampled in the low 300s contain SIXBIT name/extension word pairs —
`SYSDPY`/`EXE%5>`, `NETLDR`/`SFD" Q` — and the `.SFD` extension confirms that
sub-file directories are present on this structure. No entry layout is claimed
from that; it is evidence that the directories are there to be read.

---

## 3. Sourced

The list that used to live here — HOM layout, RIB, SAT, MFD/UFD, SFD nesting,
cluster size, version drift — has a primary source: **`COMMOD.MAC` from the
TOPS-10 7.04 monitor**, which defines every on-disk word offset as a commented
assembler symbol.

[**sources.md**](sources.md) is the citation record: which tape, which version,
what each section says, and — for every field — whether it has been checked
against the reference structure. In brief, now established there:

- the **HOM block** layout, field by field, with two independent arithmetic
  confirmations against this image;
- the **retrieval pointer** format, which is not fixed by the monitor but written
  into the HOM block per structure as three byte pointers — here 12-bit cluster
  count, 9-bit checksum, 15-bit cluster address, tiling the word exactly;
- the **RIB** header, verified by following the HOM block's own pointers to
  `SAT.SYS` and to the MFD and finding both decode as the source predicts;
- **directory entries** as name/extension word pairs, the MFD having the same
  format as a UFD, and the compressed file pointer that is *not* a block number;
- **`BLKSIZ` = 128 words**, **`MAXLVL` = 5** nested SFDs, **one SAT bit per
  cluster** — and on this structure a cluster is 10 blocks;
- **version drift**: every `HOM` symbol in monitor 6.03 has the same offset in
  7.04, the changes being purely additive. Measured by diff, not assumed.

Still genuinely open — see [sources §6](sources.md) — are the on-disk SAT block
header, the RIB tail and multi-RIB chaining, the same version diff for the RIB /
SAT / UFD sections, and 5.x.

**The rule is unchanged.** None of this is in code yet. When the header is
written it carries a citation per constant, and a field that has been read in a
source but not yet seen on a real structure says so.

---

## 4. Structural consequences already decided

Three of the differences from a Unix filesystem are deep enough to shape the
architecture, and are settled even though the details above are not. They are
argued in [design](design.md); in brief:

- **Free space is a bitmap, not a chained list.** Freeing a block does not
  overwrite it with chain data, so recovery of deleted files is genuinely
  feasible here and worth designing for rather than retrofitting. The checker's
  job becomes "compare a computed bitmap against the stored SAT" rather than
  "prove a chain partitions the disk into three sets".

- **Directories are a two-level PPN scheme**, not a general tree: `[p,pn]` plus a
  name, with SFDs as a bounded extension. There is no `namei` walking arbitrary
  depth. The recursive-walker cycle guards that s5fs needed may be unnecessary —
  **but verify that before omitting them.** s5fs learned it the hard way: four
  commands segfaulted on a cyclic image, and `fsck -p` could *create* the cycle.

- **File identity is `name.ext` in SIXBIT** — six plus three characters. Refuse a
  name the format cannot represent; never truncate one. Silent truncation in
  s5fs produced duplicate directory entries on an image its own checker called
  clean.

- **Hard links have no obvious analogue**, because no RIB is shared the way a
  Unix inode is. What `.SFD` and multiple directory entries actually imply needs
  checking before any link counting is designed.
