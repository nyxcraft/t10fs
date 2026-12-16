# Word packing

Why the bottom layer of this project is not a byte-order codec, and what the
ones it does have are worth.

## The problem

A byte-addressed filesystem has one degree of freedom at the bottom: multi-byte
fields are laid down in some order, and a codec picks it. `s5fs` has three
codecs — PDP-11 middle-endian, little-endian, big-endian — and that is the whole
of the abstraction, because the *structure* is identical on every machine that
ran it and only the encoding of integers moved.

A PDP-10 file is a sequence of **36-bit words**, and 36 does not divide by 8.
There is no natural way to lay a word down in bytes, only a set of conventions,
and the container formats that carry PDP-10 data picked different ones. So the
bottom layer here is *packing*, not order: a bigger abstraction, and the first
thing built.

The interface is one group of words to one group of bytes:

```c
typedef struct {
        const char *name;
        const char *status;
        const char *desc;
        unsigned words;                              /* words per group */
        unsigned bytes;                              /* bytes per group */
        uint64_t (*get)(const uint8_t *grp, unsigned i);
        void     (*put)(uint8_t *grp, unsigned i, uint64_t w);
} t10_pack;
```

Groups rather than a single stride, because a packing need not be one word per
fixed number of bytes. A dense packing — two words in nine bytes, no waste —
drops in without any caller changing, and so does anything else that packs *n*
words into *m* bytes.

## Bit numbering

DEC's, throughout: **bit 0 is the most significant**, bit 35 the least. A word is
conventionally written as two 18-bit halves, `lh,,rh`, which is exactly the first
six and the last six digits of the twelve-digit octal — so `t10fs dump` prints
both and they line up:

```
    0  505755000000  505755,,000000  |HOM   |  |Q>h..|
```

That is not a coincidence worth hiding: 18 bits is six octal digits, which is why
a PDP-10 is written in octal and why `t10fs` parses word values as octal by
default.

## The packings

`t10fs packings` prints these along with how well each is established.

### `le64` — confirmed

One word per 8-byte little-endian container, the low 36 bits used and the top 28
zero. This is what SIMH disk images use, and it is the packing of the reference
structure. Elsewhere it is called **`data8`**, which `t10fs` accepts as an alias.

That it is *little-endian by definition* rather than by accident of running on an
x86 is worth establishing, because a reader that assumed host order would work
everywhere its author tested and nowhere else. SIMH attaches an RP with

```c
sim_disk_attach_ex (uptr, cptr, RP_NUMWD * sizeof (d10), sizeof (d10), ...)
```

— a 128-word sector and an 8-byte transfer element — and `sim_disk.c` swaps that
element only when the *host* is big-endian (`sim_buf_swap_data` returns
immediately if `sim_end`). So the file is defined little-endian per word.
`libword/data8-word.c` writes the same bytes independently, and warns on any word
with bits set above 36 — the invariant the whole-image round trip here measures
rather than assumes.

It is *measured*, not assumed. The first eight bytes of block 1 of a real RP06
structure are:

```
00 00 b4 2f 0a 00 00 00
```

which is `0505755000000` = SIXBIT `HOM   `, the first word of the HOM block. And
the [validation](validation.md) round trip confirms the container property over
the entire image rather than over a sample: 39,398,400 words decode and re-encode
byte-for-byte, which is only possible if nothing anywhere in the image sets the
28 bits outside the word.

### `dbd9` — confirmed

Two words in nine bytes, sharing byte 4 between them: a plain big-endian bit
stream where the first 36 bits are one word and the next 36 are the next. No
waste at all — 4.5 bytes per word against `le64`'s 8.

This is KLH10's disk format, and its own bit-position table is unambiguous
(`src/wfio.c`, where the same layout is the `H36` tape format):

```
H36: Tape_Hidens, Tape_FTP (9/2)
        B0  1  2  3  4  5  6  7
         8  9 10 11 12 13 14 15
        16 17 18 19 20 21 22 23
        24 25 26 27 28 29 30 31
        32 33 34 35 B0  1  2  3      <- byte 4, shared
         4  5  6  7  8  9 10 11
        12 13 14 15 16 17 18 19
        20 21 22 23 24 25 26 27
        28 29 30 31 32 33 34 35

DISK FORMATS:
        dbd9: Disk_BigEnd_Double (9/2) - Same as H36 (Tape_Hidens)
```

**It is the packing that justifies the interface.** Every other entry here is one
word per fixed number of bytes and would have fitted a simple stride; this one
does not, and it dropped in without a single caller changing. The structure layer
reads a TOPS-10 filesystem out of a `dbd9` image — where a block is 576 bytes,
not 1024 — with nothing above `image.c` aware anything is different.

The shared byte is the whole difficulty: `put()` must read before it writes, and
a group is only meaningful once *both* its words have been written. That is a
property of the packing, stated in `t10pack.h`, and `t10_put_words` is the only
thing allowed to rely on it.

There is a size cross-check that is hard to get right by accident. Converting the
reference structure gives:

```console
$ t10fs repack -P dbd9 t10.dsk t10.dbd9
39398400 words: t10.dsk (le64) -> t10.dbd9 (dbd9)
$ wc -c < t10.dbd9
177292800
```

which is byte-for-byte the size of `T10-RP06.0-dbd9`, an unrelated RP06 image
published in [that format](https://github.com/gewtnet/tops10-disks) by someone
else entirely.

#### Why it is confirmed and not merely corroborated

It sat at `corroborated` on the grounds that only KLH10 vouched for it. That was
the wrong test, for two reasons.

**There is no DEC format for it to be wrong about.** DEC packed a 36-bit word
onto tape in five frames, four, or six — `MODTBL` lists exactly those and the
TM03 guide gives the frame tables for codes 0000 and 0011 — and not one of those
modes puts two words in nine bytes. So `dbd9` is not a possibly-mistranscribed
DEC layout; it is KLH10's own container, and KLH10's source *is* its
specification. (Its `Tape_Hidens` name is KLH10's, not a DEC mode: density is a
recording property and the frame count is a formatter mode, so a 6250-bpi drive
still writes core dump in five frames.)

**And it is measured against a real artifact**, which is the bar `le64` clears.
`tsu` — a KLH10 RP06 image published by a third party, re-fetched and checked
against its published SHA-256:

```console
$ t10fs repack -f -p dbd9 -P dbd9 tsu rt.dbd9 && cmp tsu rt.dbd9
$ t10fs repack -f -p dbd9 -P le64 tsu x.le64
$ t10fs repack -f -p le64 -P dbd9 x.le64 back.dbd9 && cmp tsu back.dbd9
$ t10fs check -p dbd9 tsu
SAT: 8515 clusters in use, 22265 free; files account for 8515 of them
clean
```

Byte-identical both ways over 39,398,400 words, and the structure inside reads
with every in-use cluster accounted for by a file. That is the same evidence
`le64` has, on somebody else's emulator's container.

### `be64` — structural

The same container, big-endian. Nothing historical is being claimed here — it is
a container-level choice with no format to get wrong — but it is a real thing to
encounter, and having a second packing that differs *only* in byte order keeps
the seam honest.

### `core` — confirmed

Five frames per word: bits 0–7, 8–15, 16–23, 24–31 in the first four frames, bits
32–35 in the low four bits of the fifth. The magtape core-dump convention.

This shipped as `unverified` and spent a long time as `corroborated`, on the
grounds that three implementations agreeing is strong and none of them is a real
tape. That framing was wrong about where the authority lies. **The formatter does
the packing** — the monitor hands over words and a mode, and the hardware writes
the frames — so the thing entitled to settle it is the formatter's manual, and an
artifact would only be a second opinion on that.

*TM03 Magnetic Tape Formatter User Guide*, EK-OTM03-UG-003, 3rd printing July
1979, page 2-18, **Table 2-12, "PDP-IO Core Dump Mode – Format Code 0000"**:

| Tape frame | TP | T7 (MSB) | T6 | T5 | T4 | T3 | T2 | T1 | T0 (LSB) |
|---|---|---|---|---|---|---|---|---|---|
| 1 | P | B0 | B1 | B2 | B3 | B4 | B5 | B6 | B7 |
| 2 | P | B8 | B9 | B10 | B11 | B12 | B13 | B14 | B15 |
| 3 | P | B16 | B17 | B18 | B19 | B20 | B21 | B22 | B23 |
| 4 | P | B24 | B25 | B26 | B27 | B28 | B29 | B30 | B31 |
| 5 | P | 0 | 0 | 0 | 0 | B32 | B33 | B34 | B35 |

`B0` is the word's most significant bit in DEC numbering and `TP` is the parity
track. That is `core_put` exactly, zero nibble included. The same page gives
PDP-10 **compatibility** mode (format code 0011) as four frames carrying B0–B31
and discarding the low four bits — a different mode, lossy for a 36-bit word, and
not implemented here.

The three implementations still agree, which is now corroboration of a confirmed
fact rather than the basis for it:

- **SIMH**, `PDP10/pdp10_tu.c`: *"PDP-10 core dump: write 36b as byte 0/byte 1/
  byte 2/byte 3/0000'last nibble"*, implemented as
  `val = (v[0]<<28) | (v[1]<<20) | (v[2]<<12) | (v[3]<<4) | (b4 & 017)`.
- **libword**, `pdp10-its-disassembler`'s `libword/core-word.c`: the same shifts
  and the same low-nibble fifth byte, in `get_core_word`/`write_core_word`.
- **KLH10** names it `c36`, "Core-dump (std tape)", in the same format table that
  documents `dbd9`.

**How this was missed for so long is the useful part.** This document previously
said the bitsavers scan "has not been through OCR" and that settling `core` needed
a real tape. The scan carries a text layer; `pdftotext -layout` lifts the table
out of it in one command. A source recorded as unavailable had never been
re-checked, and the note saying so was quoted three times as though it were a
finding. **Re-test the claim that evidence cannot be had before building a
permanent gap around it.**

## What is *not* here

**SIXBIT and 7-bit ASCII.** They live in `t10text.c`, one layer up. A packing
says how a word is stored; SIXBIT says how to read a word's contents. Putting
character handling in the packer means a reader cannot dump a word it does not
know how to interpret, which is precisely backwards for a debugging tool.

The five-7-bit-bytes-per-word "industry compatible" tape mode looks like a
packing and is not one: it is a *text* encoding that happens to drop bit 35, so
it cannot represent an arbitrary word. Adding it to the packing table would put a
lossy entry next to lossless ones where `repack` could silently destroy data with
it. When tape formats arrive it belongs with the tape front end.

**Anything to do with blocks.** A block is 128 words on every TOPS-10 structure
seen so far, but that is a *structure* fact, not a packing fact — which is why
`-B` exists and why `t10_pack_bytes()` is the single place that turns a word
count into a byte count.

## The acceptance test

The whole layer stands or falls on one property: **a word that goes in comes back
out.** `t10fs repack` is that property made runnable — it decodes every word
through `get()` and re-encodes through `put()`, so if any bit of the layer is
wrong, `cmp` says so over an entire image rather than over whatever corner a unit
test happened to poke.

```console
$ t10fs repack t10.dsk rt.dsk && cmp t10.dsk rt.dsk
```

`make oracle` runs it against the real 300 MB structure, both same-packing and
through `core` and back. See [validation](validation.md).

## What settles `core`, and what does not

`core` is five 8-bit frames to a 36-bit word, and **the frame count is DEC's
own**: `TM2KON.MAC`, the monitor's driver for the TM02 and TM03 magtape
formatters, carries the table it programs them from —

```
;FRAMES/WORD,,MODE
MODTBL:	-1			;0 - ILLEGAL
	5,,0B31			;1 - CORE DUMP
	4,,3B31			;2 - BYTE (4 B-BIT BYTES/WRD)
	-1			;3 - SIXBIT...ILLEGAL
	5,,2B31			;4 - 7 BIT (ASCII)
	6,,1B31			;5 - 7 TRACK CORE DUMP
```

That is the part which has to be right to find word boundaries in a tape image at
all, and it is read out of the monitor rather than taken from another
implementation.

**Which bits go in which frame is settled by the formatter's manual**, Table 2-12
of EK-OTM03-UG-003, reproduced above. The monitor could never have settled it —
the driver hands over words and a mode number, and the hardware writes the frames
— which is why the search went to the hardware documentation in the end.

The two sources therefore divide cleanly, and neither could have done the other's
job: DEC's *software* gives the frame count, DEC's *hardware* gives the bit
placement.
