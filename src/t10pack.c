/*
 * t10pack.c -- the word packings.  See t10pack.h for the contract and for what
 * "confirmed" / "structural" / "unverified" mean.
 *
 * Reference word for the table below: 0505755000000 (SIXBIT "HOM   ", the
 * first word of the HOM block on a real structure).  As bytes:
 *
 *   le64   00 00 B4 2F 0A 00 00 00      (36 bits in a 64-bit LE container)
 *   be64   00 00 00 0A 2F B4 00 00      (the same container, BE)
 *   core   A2 FB 40 00 00               (bits 0-31 in four frames, 32-35 last)
 *
 * The le64 row is not an illustration: those are literally the first eight
 * bytes of block 1 of t10.dsk.
 *
 * le64 is what the SIMH disk image uses and is measured, not assumed: see
 * docs/validation.md.  Two independent implementations agree that this is the
 * container format rather than an artifact of running on an x86:
 *
 *   SIMH  PDP10/pdp10_rp.c attaches the drive with
 *           sim_disk_attach_ex(..., RP_NUMWD * sizeof (d10), sizeof (d10), ...)
 *         -- a 128-word sector and an 8-byte transfer element -- and sim_disk.c
 *         byte-swaps that element only when the HOST is big-endian
 *         (sim_buf_swap_data returns immediately if sim_end).  So the file is
 *         defined as little-endian per 8-byte word.
 *
 *   libword  pdp10-its-disassembler's libword/data8-word.c writes exactly this,
 *            under the name "data8", and warns on any word with bits set above
 *            36 -- the same invariant the whole-image round trip here measures.
 *
 * core is the magtape core-dump convention, and it is CONFIRMED -- against the
 * hardware that does the packing, which is the only thing entitled to settle it.
 *
 *   TM03  Magnetic Tape Formatter User Guide, EK-OTM03-UG-003 (3rd printing,
 *         July 1979), page 2-18, Table 2-12 "PDP-IO Core Dump Mode - Format
 *         Code 0000".  The frame-by-frame bit table is reproduced at core_get
 *         below and matches this implementation exactly, fifth-frame zero
 *         nibble included.
 *
 * Two software implementations agree with the manual, which is now
 * corroboration of a confirmed fact rather than the basis for it:
 *
 *   SIMH  PDP10/pdp10_tu.c: "PDP-10 core dump: write 36b as byte 0/byte 1/
 *         byte 2/byte 3/0000'last nibble", implemented as
 *           val = (v[0]<<28) | (v[1]<<20) | (v[2]<<12) | (v[3]<<4) | (b4 & 017)
 *
 *   libword  libword/core-word.c, get_core_word/write_core_word, the same
 *            shifts and the same low-nibble fifth byte.
 */

#include "t10pack.h"

#include <string.h>
#include <strings.h>

/* ---- le64: one word per 8-byte little-endian container ---- */
static uint64_t
le64_get(const uint8_t *b, unsigned i)
{
	const uint8_t *p = b + 8u * i;
	uint64_t v = 0;
	int k;

	for (k = 7; k >= 0; k--)
		v = (v << 8) | p[k];
	return v & T10_WORD_MASK;
}

static void
le64_put(uint8_t *b, unsigned i, uint64_t w)
{
	uint8_t *p = b + 8u * i;
	int k;

	w &= T10_WORD_MASK;
	for (k = 0; k < 8; k++)
		p[k] = (uint8_t)(w >> (8 * k));
}

/* ---- be64: the same container, big-endian ---- */
static uint64_t
be64_get(const uint8_t *b, unsigned i)
{
	const uint8_t *p = b + 8u * i;
	uint64_t v = 0;
	int k;

	for (k = 0; k < 8; k++)
		v = (v << 8) | p[k];
	return v & T10_WORD_MASK;
}

static void
be64_put(uint8_t *b, unsigned i, uint64_t w)
{
	uint8_t *p = b + 8u * i;
	int k;

	w &= T10_WORD_MASK;
	for (k = 0; k < 8; k++)
		p[k] = (uint8_t)(w >> (8 * (7 - k)));
}

/*
 * ---- core: five frames per word ----
 * Bits 0-7, 8-15, 16-23, 24-31 in the first four frames; bits 32-35 in the low
 * four bits of the fifth, its high nibble zero.
 *
 * THE FRAME COUNT IS DEC'S OWN.  TM2KON.MAC, the monitor's driver for the TM02
 * and TM03 formatters, carries the table it programs the hardware from:
 *
 *      ;FRAMES/WORD,,MODE
 *      MODTBL: -1              ;0 - ILLEGAL
 *              5,,0B31         ;1 - CORE DUMP
 *              4,,3B31         ;2 - BYTE (4 B-BIT BYTES/WRD)
 *              -1              ;3 - SIXBIT...ILLEGAL
 *              5,,2B31         ;4 - 7 BIT (ASCII)
 *              6,,1B31         ;5 - 7 TRACK CORE DUMP
 *
 * so core dump is five frames to the word, which is the geometry this uses and
 * the thing that has to be right to find word boundaries in a tape image at all.
 *
 * WHICH BITS GO IN WHICH FRAME is settled by the hardware manual, which is the
 * right authority: the monitor cannot settle it, because the FORMATTER does the
 * splitting -- the driver hands over words and a mode, and the hardware writes
 * the frames.  TM03 Magnetic Tape Formatter User Guide, EK-OTM03-UG-003, 3rd
 * printing July 1979, page 2-18, Table 2-12 "PDP-10 Core Dump Mode - Format
 * Code 0000":
 *
 *      Tape Frames   TP    T7    T6   T5   T4    T3    T2    T1    T0
 *                        (MSB)                                  (LSB)
 *          1         P    B0    B1   B2   B3    B4    B5    B6    B7
 *          2         P    B8    B9   B10  B11   B12   B13   B14   B15
 *          3         P    B16   B17  B18  B19   B20   B21   B22   B23
 *          4         P    B24   B25  B26  B27   B28   B29   B30   B31
 *          5         P     0     0    0    0    B32   B33   B34   B35
 *
 * B0 is the word's MSB in DEC numbering, TP is the parity track, and the fifth
 * frame's high nibble is zero -- which is exactly what core_put writes.  The
 * same page gives PDP-10 COMPATIBILITY mode (format code 0011) as four frames
 * carrying B0-B31 and dropping the low four bits entirely; that is a different
 * mode, it is lossy for a 36-bit word, and nothing here implements it.
 *
 * The bitsavers scan was recorded here as un-OCR'd and therefore useless.  That
 * was wrong: it carries a text layer, and `pdftotext -layout` lifts the table
 * out of it cleanly.  A source written off as unavailable is worth re-checking
 * before it becomes a permanent gap in the documentation.
 */
static uint64_t
core_get(const uint8_t *b, unsigned i)
{
	const uint8_t *p = b + 5u * i;

	return (((uint64_t)p[0] << 28) | ((uint64_t)p[1] << 20) |
		((uint64_t)p[2] << 12) | ((uint64_t)p[3] << 4) |
		((uint64_t)p[4] & 0x0Fu)) &
	       T10_WORD_MASK;
}

static void
core_put(uint8_t *b, unsigned i, uint64_t w)
{
	uint8_t *p = b + 5u * i;

	w &= T10_WORD_MASK;
	p[0] = (uint8_t)(w >> 28);
	p[1] = (uint8_t)(w >> 20);
	p[2] = (uint8_t)(w >> 12);
	p[3] = (uint8_t)(w >> 4);
	p[4] = (uint8_t)(w & 0x0Fu);
}

/*
 * ---- dbd9: two words in nine bytes, no waste ----
 *
 * KLH10's "Disk_BigEnd_Double".  A plain big-endian bit stream: the first 36
 * bits are word 0, the next 36 are word 1, so byte 4 is SHARED -- its high
 * nibble ends the first word and its low nibble begins the second.  KLH10's own
 * bit-position table (src/wfio.c, where it is called H36 / Tape_Hidens):
 *
 *      B0  1  2  3  4  5  6  7        byte 0   word 0, bits 0-7
 *       8  9 10 11 12 13 14 15        byte 1   word 0, bits 8-15
 *      16 17 18 19 20 21 22 23        byte 2   word 0, bits 16-23
 *      24 25 26 27 28 29 30 31        byte 3   word 0, bits 24-31
 *      32 33 34 35 B0  1  2  3        byte 4   SHARED
 *       4  5  6  7  8  9 10 11        byte 5   word 1, bits 4-11
 *      12 13 14 15 16 17 18 19        byte 6   word 1, bits 12-19
 *      20 21 22 23 24 25 26 27        byte 7   word 1, bits 20-27
 *      28 29 30 31 32 33 34 35        byte 8   word 1, bits 28-35
 *
 *   ;	dbd9: Disk_BigEnd_Double (9/2) - Same as H36 (Tape_Hidens)
 *
 * The shared byte is why put() reads before it writes, and why a group must
 * have BOTH its words written before the bytes are meaningful.  t10_put_words
 * guarantees that: a full group always gets both, and a partial final group is
 * zeroed first.  Nothing else may call put() directly.
 *
 * This is the first packing here with more than one word per group, which makes
 * it the one that actually exercises the group-based interface rather than
 * merely fitting it.
 *
 * IT IS CONFIRMED, and on two independent grounds.
 *
 * FIRST, KLH10'S SOURCE IS ITS SPECIFICATION, because there is no DEC format for
 * it to be wrong about.  DEC packed a 36-bit word onto tape in five frames, four,
 * or six -- TM2KON's MODTBL lists exactly those, and the TM03 user guide gives
 * the frame tables for format codes 0000 and 0011 -- and not one of those modes
 * puts two words in nine bytes.  So `dbd9` is not an attempt at a DEC layout that
 * might be mistranscribed; it is KLH10's own dense container, and the table above
 * comes from the program that defines it.  (KLH10 calls it H36 / Tape_Hidens.
 * "High density" there is KLH10's naming, not a DEC tape mode: density is a
 * recording property and the frame count is a formatter mode, so a 6250-bpi
 * drive still writes core dump in five frames.)
 *
 * SECOND, IT IS MEASURED AGAINST REAL ARTIFACTS, which is the bar `le64` clears
 * and the one this project actually cares about.  `tsu`, a KLH10 RP06 image
 * published by a third party and checked against its published SHA-256:
 *
 *      dbd9 -> dbd9            byte-identical over 39,398,400 words
 *      dbd9 -> le64 -> dbd9    byte-identical
 *      the structure           reads, and checks clean with every in-use
 *                              cluster accounted for by a file
 *
 * See docs/sources.md for the hashes and the commands.
 */
static uint64_t
dbd9_get(const uint8_t *b, unsigned i)
{
	if (i == 0)
		return (((uint64_t)b[0] << 28) | ((uint64_t)b[1] << 20) |
			((uint64_t)b[2] << 12) | ((uint64_t)b[3] << 4) |
			((uint64_t)b[4] >> 4)) &
		       T10_WORD_MASK;
	return ((((uint64_t)b[4] & 0x0Fu) << 32) | ((uint64_t)b[5] << 24) |
		((uint64_t)b[6] << 16) | ((uint64_t)b[7] << 8) | (uint64_t)b[8]) &
	       T10_WORD_MASK;
}

static void
dbd9_put(uint8_t *b, unsigned i, uint64_t w)
{
	w &= T10_WORD_MASK;
	if (i == 0) {
		b[0] = (uint8_t)(w >> 28);
		b[1] = (uint8_t)(w >> 20);
		b[2] = (uint8_t)(w >> 12);
		b[3] = (uint8_t)(w >> 4);
		b[4] = (uint8_t)((b[4] & 0x0Fu) | ((w & 0x0Fu) << 4));
		return;
	}
	b[4] = (uint8_t)((b[4] & 0xF0u) | (uint8_t)(w >> 32));
	b[5] = (uint8_t)(w >> 24);
	b[6] = (uint8_t)(w >> 16);
	b[7] = (uint8_t)(w >> 8);
	b[8] = (uint8_t)w;
}

/* clang-format off */	/* packing table: the columns are the documentation */
static const t10_pack packs[T10_NPACK] = {
	[T10_PACK_LE64] = { "le64", "confirmed",    "one word per 64-bit little-endian container (SIMH disk images; libword calls it data8)", 1, 8, le64_get, le64_put },
	[T10_PACK_BE64] = { "be64", "structural",   "one word per 64-bit big-endian container",                                              1, 8, be64_get, be64_put },
	[T10_PACK_CORE] = { "core", "confirmed", "five frames per word (magtape core-dump mode; TM03 user guide table 2-12)",                1, 5, core_get, core_put },
	[T10_PACK_DBD9] = { "dbd9", "confirmed",    "two words in nine bytes, no waste (KLH10 disk images; its H36 tape format)",          2, 9, dbd9_get, dbd9_put },
};
/* clang-format on */

const t10_pack *
t10_pack_for(t10_packing p)
{
	if (p < 0 || p >= T10_NPACK)
		return NULL;
	return &packs[p];
}

const char *
t10_pack_name(t10_packing p)
{
	const t10_pack *pk = t10_pack_for(p);
	return pk ? pk->name : "?";
}

t10_packing
t10_pack_parse(const char *s)
{
	if (!s)
		return T10_NPACK;
	/* "data8" is pdp10-its-disassembler's name for the same layout; accepted
	 * so that somebody arriving from that toolchain does not have to guess. */
	if (!strcasecmp(s, "le64") || !strcasecmp(s, "le") || !strcasecmp(s, "simh") ||
	    !strcasecmp(s, "data8"))
		return T10_PACK_LE64;
	if (!strcasecmp(s, "be64") || !strcasecmp(s, "be"))
		return T10_PACK_BE64;
	if (!strcasecmp(s, "core") || !strcasecmp(s, "coredump") || !strcasecmp(s, "core-dump") ||
	    !strcasecmp(s, "c36"))
		return T10_PACK_CORE;
	/* h36 is KLH10's name for the same layout on tape; dense says what it is. */
	if (!strcasecmp(s, "dbd9") || !strcasecmp(s, "h36") || !strcasecmp(s, "dense"))
		return T10_PACK_DBD9;
	return T10_NPACK;
}

size_t
t10_pack_bytes(const t10_pack *pk, size_t nwords)
{
	size_t groups = (nwords + pk->words - 1) / pk->words;

	return groups * pk->bytes;
}

void
t10_get_words(const t10_pack *pk, const uint8_t *buf, uint64_t *w, size_t n)
{
	size_t i = 0;

	while (i + pk->words <= n) {
		unsigned k;

		for (k = 0; k < pk->words; k++)
			w[i + k] = pk->get(buf, k);
		buf += pk->bytes;
		i += pk->words;
	}
	/* trailing partial group: the group is whole on disk, we want part */
	while (i < n) {
		w[i] = pk->get(buf, (unsigned)(i % pk->words));
		i++;
	}
}

void
t10_put_words(const t10_pack *pk, uint8_t *buf, const uint64_t *w, size_t n)
{
	size_t i = 0;

	while (i + pk->words <= n) {
		unsigned k;

		for (k = 0; k < pk->words; k++)
			pk->put(buf, k, w[i + k]);
		buf += pk->bytes;
		i += pk->words;
	}
	if (i < n) {
		/* zero the final group first: its unused words must be 0, not
		 * whatever the caller's buffer happened to hold */
		unsigned k;

		memset(buf, 0, pk->bytes);
		for (k = 0; i < n; i++, k++)
			pk->put(buf, k, w[i]);
	}
}
