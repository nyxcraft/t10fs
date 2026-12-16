/*
 * t10fs check -- an independent checker for the TOPS-10 file structure.
 *
 * INDEPENDENT IS THE WHOLE POINT.  This file does not include structure.h and
 * calls nothing in it.  It re-derives the HOM block, the compressed file
 * pointer, the retrieval pointers, the RIB chain and the directory tree from
 * t10fs.h -- which is a transcription of the monitor source, not an
 * interpretation of it -- and from image.c, which is the word layer and is
 * proven byte-for-byte against a real structure.
 *
 * If the checker shared the reader's walk, "clean" would mean only that the
 * reader agrees with itself.  It has to be possible for the two to DISAGREE, or
 * a clean check is not evidence.  s5fs's fsck shares no code with its writer for
 * the same reason, and it caught real bugs there.
 *
 * The reader has had three interpretation bugs so far, every one of them found
 * by an artifact rather than by the code:
 *
 *   - the SAT read as an ordinary file (zero free space)
 *   - a directory read past its RIBSIZ (entries invented from stale words)
 *   - the redundant RIB copy read as data (every byte after it wrong)
 *
 * The first and third are exactly what an allocation audit finds immediately: a
 * block claimed by a file the SAT says is free, or claimed twice.  This is the
 * tool that would have found them without needing the right artifact to turn up.
 *
 * IT CHECKS THE RETRIEVAL POINTER CHECKSUMS, which for four phases it could not:
 * COMMOD.MAC describes one without saying how it is computed, and guessing would
 * have put an invented rule into the one tool whose value is inventing none.
 * FILIO.MAC's CHKST1 settled it -- see cksum() below -- and this is now the
 * check that holds the WRITER to the format rather than to its own opinion.
 * The arithmetic is written out again here for that reason.
 *
 * usage: t10fs check [-p packing] [-B words] [-u unit]... [-v] image
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h"
#include "t10fs.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>

#define CK_MAXUNIT 8

/*
 * A CEILING ON HOW BIG A UNIT MAY CLAIM TO BE.
 *
 * `nblocks` is HOMSBC * HOMSCU, both read off the disk, and their product sizes
 * a one-byte-per-block map of who claims what.  A damaged HOM block can claim
 * anything: the fuzzer produced one asking for 0x99120007e0 blocks, which is a
 * 657 GB calloc and an abort rather than a report.
 *
 * The bound is deliberately far above anything real -- the largest unit TOPS-10
 * supports is an RP07 at 865,504 blocks (`RPXKON.MAC`, quoted in
 * docs/on-disk-format.md §2.3), and this allows 64 million, or 64 GB of disk --
 * because a structure `mkfs` created on an oversized image is not damage and must
 * still be checkable.  What it rules out is only the absurd.
 *
 * NOT a bound on a SHORT image.  A unit legitimately arrives smaller than its HOM
 * block claims -- unit 1 of a real two-unit structure is 38,430 blocks short and
 * everything in it reads -- so the claim is what is bounded here, never compared
 * with the file's size.
 */
#define CK_MAXBLOCKS 64000000
#define CK_MAXRIB 512
#define CK_MAXLVL T10_MAXLVL
#define CK_MAXENT 8192
#define CK_MAXDIR 4096

struct ck {
	t10_image im[CK_MAXUNIT];
	int present[CK_MAXUNIT];
	unsigned nunits;
	char strname[7];
	unsigned wpb;

	/* geometry, from unit 0's HOM block */
	uint64_t bpc, bsc, scu, spu, nblocks, mfd, sat, cps, wps;
	unsigned cnt_p, cnt_s, ck_p, ck_s, cl_p, cl_s;
	uint64_t pt1; /* HOMPT1: the HOM block's copy of the MFD's first pointer */
	uint64_t un1; /* HOMUN1: the logical unit the MFD begins on */
	uint64_t hom1, hom2;

	/* what the files claim, and what the SAT says */
	uint8_t *claimed[CK_MAXUNIT]; /* one byte per block: 0/1 */
	uint8_t *satbits[CK_MAXUNIT]; /* one byte per cluster: 0/1 */

	uint64_t problems;
	uint64_t files, dirs, blocks;
	uint64_t satlost; /* clusters used by a file but free in the SAT; see CK_MAXSAT */

	/*
	 * Directories already walked.  The MFD lists ITSELF -- [1,1] is the MFD
	 * -- so a walk without this re-enters it at every level and reports the
	 * whole structure as claimed several times over.  That is not a cycle in
	 * the image; it is how the format is shaped, and s5fs's warning about
	 * cyclic images applies to a perfectly healthy one here.
	 */
	unsigned dseen_u[CK_MAXDIR];
	uint64_t dseen_b[CK_MAXDIR];
	size_t ndseen;
	int dseen_full;

	int verbose;
};

static void problem(struct ck *c, const char *fmt, ...);

/* 1 if this directory has already been walked; records it if not. */
static int
seen_dir(struct ck *c, unsigned unit, uint64_t blk)
{
	size_t i;

	for (i = 0; i < c->ndseen; i++)
		if (c->dseen_u[i] == unit && c->dseen_b[i] == blk)
			return 1;
	if (c->ndseen == CK_MAXDIR) {
		if (!c->dseen_full) {
			c->dseen_full = 1;
			problem(c, "more than %d directories; the rest are not checked", CK_MAXDIR);
		}
		return 1;
	}
	c->dseen_u[c->ndseen] = unit;
	c->dseen_b[c->ndseen] = blk;
	c->ndseen++;
	return 0;
}

static void
problem(struct ck *c, const char *fmt, ...)
{
	va_list ap;

	c->problems++;
	fputs("  ", stdout);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fputc('\n', stdout);
}

/*
 * Counted, not printed.
 *
 * There is no global cap on output, deliberately: every other finding here is
 * one per file or one per directory entry, each naming something different, and
 * a cap on the stream as a whole would let a flood of one kind bury a single
 * finding of another.  Exactly one finding is per-CLUSTER -- a block a file uses
 * that the SAT calls free -- and on a structure whose SAT is damaged wholesale
 * that is every cluster of every file.  So the cap is here, at the one site that
 * can produce it, and everything else prints in full.
 *
 * The count, the totals and the exit status are unaffected; only the listing
 * stops.  DSKRAT does the same thing -- a page of detail, then totals.
 */
#define CK_MAXSAT 10

static void
note(struct ck *c, const char *fmt, ...)
{
	va_list ap;

	if (!c->verbose)
		return;
	fputs("  . ", stdout);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	fputc('\n', stdout);
}

/* Read a block of a unit; returns 0 on success. */
static int
rd(struct ck *c, unsigned unit, uint64_t blk, uint64_t *w)
{
	char err[T10_ERRSZ];

	if (unit >= CK_MAXUNIT || !c->present[unit])
		return -1;
	return t10_image_read_block(&c->im[unit], blk, w, err, sizeof err);
}

static void
sixname(uint64_t w, char out[T10_SIXBIT_CHARS + 1])
{
	int i;

	t10_sixbit_unpack(w, out);
	for (i = T10_SIXBIT_CHARS - 1; i >= 0 && out[i] == ' '; i--)
		out[i] = '\0';
}

static void
sixext(uint64_t extword, char out[4])
{
	char six[T10_SIXBIT_CHARS + 1];
	int i;

	t10_sixbit_unpack(T10_LH(extword) << 18, six);
	memcpy(out, six, 3);
	out[3] = '\0';
	for (i = 2; i >= 0 && out[i] == ' '; i--)
		out[i] = '\0';
}

/* ------------------------------------------------------- the HOM block ---- */

static int
hom_ok(const uint64_t *w)
{
	char six[T10_SIXBIT_CHARS + 1];

	t10_sixbit_unpack(w[T10_HOM_NAM], six);
	return strcmp(six, "HOM   ") == 0 && T10_RH(w[T10_BLK_COD]) == T10_CODHOM;
}

static int
check_hom(struct ck *c)
{
	uint64_t *w, *w2;
	unsigned u;
	int rc = -1;

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return -1;
	if ((w2 = malloc(c->wpb * sizeof *w2)) == NULL) {
		free(w);
		return -1;
	}

	for (u = 0; u < c->nunits; u++) {
		uint64_t i, ndiff = 0;

		if (rd(c, u, 1, w) < 0 || !hom_ok(w)) {
			problem(c, "unit %u: block 1 is not a HOM block", u);
			goto out;
		}
		if (w[T10_BLK_SLF] != 1)
			problem(c, "unit %u: the HOM block at block 1 identifies itself as block "
				   "%llu",
				u, (unsigned long long)w[T10_BLK_SLF]);
		/*
		 * HOMUN1 describes the STRUCTURE, so every unit must agree.  It is
		 * how the monitor decides whether a unit has an MFD at all:
		 *
		 *      LDB  T2,UNYLUN##   ;LOGICAL UNIT IN FILE STRUCTURE
		 *      CAME T2,HOMUN1##(P1) ;SKIP IF MFD STARTS ON THIS UNIT
		 *      POPJ P,            ;IT DOESN'T
		 *
		 * A structure whose units disagree has one unit's reader looking
		 * for an MFD where there is none -- which is the shape of a bug
		 * this project hit from the other side, by resolving HOMMFD
		 * across units and landing on whatever sat at that offset.
		 */
		if (u > 0 && w[T10_HOM_UN1] != c->un1)
			problem(c, "unit %u says the MFD begins on logical unit %llu, unit 0 "
				   "says %llu",
				u, (unsigned long long)w[T10_HOM_UN1],
				(unsigned long long)c->un1);

		if (u == 0) {
			c->bpc = w[T10_HOM_BPC];
			c->bsc = w[T10_HOM_BSC];
			c->scu = w[T10_HOM_SCU];
			c->spu = w[T10_HOM_SPU];
			c->mfd = w[T10_HOM_MFD];
			c->sat = w[T10_HOM_SAT];
			c->pt1 = w[T10_HOM_PT1];
			c->un1 = w[T10_HOM_UN1];
			c->hom1 = T10_LH(w[T10_HOM_HOM]);
			c->hom2 = T10_RH(w[T10_HOM_HOM]);
			c->cnt_p = (unsigned)((w[T10_HOM_CNP] >> 30) & 077);
			c->cnt_s = (unsigned)((w[T10_HOM_CNP] >> 24) & 077);
			c->ck_p = (unsigned)((w[T10_HOM_CKP] >> 30) & 077);
			c->ck_s = (unsigned)((w[T10_HOM_CKP] >> 24) & 077);
			c->cl_p = (unsigned)((w[T10_HOM_CLP] >> 30) & 077);
			c->cl_s = (unsigned)((w[T10_HOM_CLP] >> 24) & 077);
			sixname(w[T10_HOM_SNM], c->strname);
			if (c->bpc == 0 || c->bsc == 0 || c->scu == 0) {
				problem(c, "the HOM block's cluster geometry has a zero in it");
				goto out;
			}
			c->nblocks = c->bsc * c->scu;
			if (c->nblocks > CK_MAXBLOCKS) {
				problem(c, "the HOM block says the unit is %llu blocks, past the "
					   "%d this checks",
					(unsigned long long)c->nblocks, CK_MAXBLOCKS);
				goto out;
			}
			if (c->cnt_s + c->ck_s + c->cl_s != T10_WORD_BITS)
				problem(c, "the retrieval pointer fields are %u + %u + %u bits, "
					   "which is not a whole %d-bit word",
					c->cnt_s, c->ck_s, c->cl_s, T10_WORD_BITS);
			/*
			 * A SAT BLOCK IS A BLOCK, so a unit cannot hold more of
			 * them than it holds blocks.  Without this the damage is
			 * still noticed -- HOMSPU moves where the SAT bits are, so
			 * every file looks unmarked -- but it is reported as a
			 * cascade of consequences instead of the one cause, which
			 * is the difference between a checker and an alarm.
			 */
			if (c->spu > c->nblocks) {
				problem(c, "the HOM block says the unit holds %llu SAT blocks, "
					   "more than the %llu blocks the unit has",
					(unsigned long long)c->spu,
					(unsigned long long)c->nblocks);
				goto out;
			}
			if (c->spu > 0) {
				uint64_t t = (c->nblocks / c->bpc);

				t = (t ? t - 1 : 0) / c->spu;
				c->cps = t + 1;
				c->wps = t / 36 + 1;
				/* A SAT block is a block, so it cannot hold more
				 * words of bits than a block has.  All four of
				 * the inputs to this come off the disk, and a
				 * damaged HOM block otherwise walks the SAT
				 * reader past the end of the block it read. */
				if (c->wps > c->wpb) {
					problem(c,
						"the HOM block implies %llu words of SAT bits per "
						"block, more than the %u a block holds",
						(unsigned long long)c->wps, c->wpb);
					goto out;
				}
			}
		}

		/* The redundant copy the primary names must be there, and must
		 * differ from it only in the word that says which block it is. */
		if (c->hom2 == 0 || c->hom2 >= c->nblocks) {
			problem(c, "unit %u: the HOM block names its redundant copy at block %llu",
				u, (unsigned long long)c->hom2);
			continue;
		}
		if (rd(c, u, c->hom2, w2) < 0 || !hom_ok(w2)) {
			problem(c, "unit %u: block %llu should be the redundant HOM block and is "
				   "not one",
				u, (unsigned long long)c->hom2);
			continue;
		}
		for (i = 0; i < c->wpb; i++)
			if (w[i] != w2[i] && i != T10_BLK_SLF)
				ndiff++;
		if (ndiff)
			problem(c, "unit %u: the two HOM blocks differ in %llu words other than "
				   "the one that identifies them",
				u, (unsigned long long)ndiff);
		if (w2[T10_BLK_SLF] != c->hom2)
			problem(c, "unit %u: the redundant HOM block at %llu identifies itself as "
				   "block %llu",
				u, (unsigned long long)c->hom2,
				(unsigned long long)w2[T10_BLK_SLF]);
		note(c, "unit %u: HOM blocks at %llu and %llu agree", u,
		     (unsigned long long)c->hom1, (unsigned long long)c->hom2);
	}
	rc = 0;
out:
	free(w);
	free(w2);
	return rc;
}

/*
 * The folded checksum a retrieval pointer carries.  FILIO.MAC CHKST1:
 *
 *      T4 = STYCKP (HOMCKP); T3 = -(its size field); P forced to 0 by the TLZA,
 *      so the byte is the LOW S bits of T2 -- and the TLZA also skips the ADD
 *      on the first pass.
 *   CHKSM1: ADD T2,T1 / LDB T1,T4 / LSH T2,(T3) / JUMPN T2,CHKSM1
 *
 * Written out again here rather than called from write.c.  The whole value of
 * this file is that it can DISAGREE, and a checksum verified with the writer's
 * own arithmetic verifies nothing at all.
 */
static uint64_t
cksum(struct ck *c, uint64_t word)
{
	uint64_t t2 = word & T10_WORD_MASK, t1 = 0, mask;
	int first = 1;

	if (c->ck_s == 0 || c->ck_s >= 36)
		return 0;
	mask = (UINT64_C(1) << c->ck_s) - 1;
	for (;;) {
		if (!first)
			t2 = (t2 + t1) & T10_WORD_MASK;
		first = 0;
		t1 = t2 & mask;
		t2 >>= c->ck_s;
		if (t2 == 0)
			return t1;
	}
}

/* ------------------------------------------------------- claiming blocks -- */

/* Mark a block as claimed by a file; report it if somebody already had it. */
static void
claim(struct ck *c, unsigned unit, uint64_t blk, const char *who)
{
	if (unit >= c->nunits || blk >= c->nblocks)
		return;
	if (c->claimed[unit][blk]) {
		problem(c, "unit %u block %llu is claimed twice; %s is one of the claimants",
			unit, (unsigned long long)blk, who);
		return;
	}
	c->claimed[unit][blk] = 1;
	c->blocks++;
	/* Report a SAT disagreement once per cluster, against its owner. */
	if (c->satbits[unit] && !c->satbits[unit][blk / c->bpc] && blk % c->bpc == 0) {
		/* Printed here, but COUNTED by the summary sweep below, which
		 * counts clusters rather than first-blocks-of-clusters and is
		 * therefore the authoritative number.  Two counters that could
		 * disagree would be a bug waiting to happen. */
		if (++c->satlost <= CK_MAXSAT)
			printf("  %s: cluster %llu (block %llu) is used but not marked in the "
			       "SAT\n",
			       who, (unsigned long long)(blk / c->bpc), (unsigned long long)blk);
		else if (c->satlost == CK_MAXSAT + 1)
			printf("  ...further clusters missing from the SAT are counted, not "
			       "listed\n");
	}
}

/*
 * HOMPT1 against the MFD's own first retrieval pointer.
 *
 * This is the only route into any directory on the structure.  FILFND's UFBLP2
 * takes STRPT1 -- loaded once, at mount, from HOMPT1 -- and hands it to SETFST,
 * which does no more than
 *
 *      LDB     T2,STYCLP##(T3) ;CLUSTER ADDRESS
 *      IMUL    T2,T4           ;LOC OF RIB
 *      MOVEM   T2,DEVBLK##(F)
 *
 * so a zero there is a read of block 0 of the disk, and the monitor stops the
 * job with IBZ, "I/O to Block Zero".  A structure this checker called clean did
 * exactly that to every program that ever looked a file up.
 *
 * Only the CLUSTER ADDRESS is compared, and that is not laziness: COMMOD.MAC
 * says "ONLY CLUSTER ADDRESS PORTION OF HOMPT1 SHOULD BE CONSIDERED VALID,
 * SINCE EXPANDING THE MFD MAY CAUSE COUNT FIELD IN 1ST PTR TO CHANGE", and
 * ONCMOD zeroes the count on the way in.  Requiring the count to match would
 * fail every pack whose MFD has ever grown.
 */
/*
 * The BAT blocks, one past each HOM block.
 *
 * COMMOD is emphatic about how to read one: "ALL PROGRAMS SHOULD SCAN THE BAT
 * BLOCK BY STARTING WITH THIS WORD RATHER THAN KNOWING WHERE DATA PAIRS START.
 * IN THIS WAY ADDITIONAL HEADER WORDS CAN BE ADDED WITHOUT INVALIDATING ANY
 * PROGRAMS WHICH READ BAT BLOCK."  So BAFFIR's right half says where the pairs
 * begin and its left half is a NEGATIVE count of the words available for them.
 *
 * Two counts of the same damage: BAFNBR, the regions the MAP program found, and
 * BAFCNT, the pairs the monitor has appended since.  Each is a two-word entry, so
 * the space check is 2 x (BAFNBR + BAFCNT) against what BAFFIR allows.
 *
 * The ENTRY's own layout is deliberately not decoded here.  Word 0 is a set of
 * byte fields COMMOD gives exactly, but word 1 holds the logical block address
 * with the version and error bits, and BATMSK (777000) overlaps the positions
 * BAFVER and BAFERR occupy -- so how the address spans the halves is not settled
 * from the source alone.  Counting entries needs none of that, and guessing it
 * would be the mistake this project keeps making.
 */
static void
check_bat(struct ck *c, unsigned u, uint64_t homblk)
{
	uint64_t *w;
	uint64_t first, avail, nbr, cnt, pairs;

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return;
	if (rd(c, u, homblk + 1, w) < 0) {
		free(w);
		return;
	}
	if (T10_RH(w[T10_BLK_COD]) != T10_CODBAT) {
		problem(c, "unit %u block %llu should be the BAT block after the HOM block "
			   "at %llu, and its code word is %llo not %llo",
			u, (unsigned long long)(homblk + 1), (unsigned long long)homblk,
			(unsigned long long)T10_RH(w[T10_BLK_COD]),
			(unsigned long long)T10_CODBAT);
		free(w);
		return;
	}
	first = T10_RH(w[T10_BAT_FIR]);
	avail = T10_LH(w[T10_BAT_FIR]);
	avail = avail > 0377777 ? 01000000 - avail : 0; /* negative => a count */
	nbr = (w[T10_BAT_NBS] >> T10_BAT_NBR_P) & T10_BAT_NBR_M;
	cnt = w[T10_BAT_CNT];
	pairs = nbr + cnt;

	/*
	 * Every region bounded against the unit.  The address decode is CHKBAT's
	 * -- see T10_BAT_ELB -- and it is deliberately used for nothing but this:
	 * a region outside the unit is corruption whichever format the entry is
	 * in, and that conclusion needs no invented invariant about what bad
	 * blocks are supposed to be marked as.
	 */
	if (first >= T10_BAT_REG && first < T10_BLK_COD && 2 * pairs <= avail &&
	    first + 2 * pairs <= T10_BLK_COD) {
		uint64_t k;

		for (k = 0; k < pairs; k++) {
			const uint64_t *e = &w[first + 2 * k];
			uint64_t blk = e[T10_BAT_ELB] & ~((uint64_t)T10_BATMSK << 18);
			uint64_t n = ((e[0] >> 27) & T10_BAT_NBB_M) + 1;

			if (!(e[0] & T10_BAT_NTP))
				blk = T10_RH(blk); /* old style: 18 bits only */
			if (blk + n <= c->nblocks)
				continue;
			problem(c, "unit %u BAT block: bad region %llu covers %llu block%s from "
				   "%llu, past the unit's %llu",
				u, (unsigned long long)(k + 1), (unsigned long long)n,
				n == 1 ? "" : "s", (unsigned long long)blk,
				(unsigned long long)c->nblocks);
		}
	}

	if (first < T10_BAT_REG || first >= T10_BLK_COD)
		problem(c, "unit %u BAT block: its pairs start at word %llu, which is not "
			   "inside the block",
			u, (unsigned long long)first);
	else if (2 * pairs > avail || first + 2 * pairs > T10_BLK_COD)
		problem(c, "unit %u BAT block claims %llu bad regions (%llu from the MAP "
			   "program, %llu added by the monitor) = %llu words, and only %llu "
			   "are available from word %llu",
			u, (unsigned long long)pairs, (unsigned long long)nbr,
			(unsigned long long)cnt, (unsigned long long)(2 * pairs),
			(unsigned long long)avail, (unsigned long long)first);
	free(w);
}

/*
 * HOMUN1 against where HOMMFD actually lands.
 *
 * HOMMFD is a block number within the STRUCTURE, so the unit holding it is
 * HOMMFD / blocks-per-unit; HOMUN1 states that unit independently.  Two fields
 * saying the same thing is a checkable invariant, and the monitor trusts HOMUN1
 * rather than deriving it.
 */
static void
check_un1(struct ck *c)
{
	uint64_t bpu = c->bsc * c->scu;
	uint64_t want;

	if (bpu == 0)
		return;
	want = c->mfd / bpu;
	if (c->un1 == want)
		return;
	problem(c, "HOMUN1 says the MFD begins on logical unit %llu, but HOMMFD's block "
		   "%llu is on unit %llu",
		(unsigned long long)c->un1, (unsigned long long)c->mfd,
		(unsigned long long)want);
}

static void
check_pt1(struct ck *c)
{
	uint64_t *w, want, got;
	uint64_t i, first, nptr;

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return;
	if (rd(c, 0, c->mfd, w) < 0) {
		free(w);
		return;
	}
	first = T10_RH(w[T10_RIB_FIR]);
	nptr = T10_BLK_COD - T10_ACTSTL;
	want = 0;
	for (i = first; i < nptr; i++) {
		uint64_t cnt = (w[i] >> c->cnt_p) & ((UINT64_C(1) << c->cnt_s) - 1);

		if (cnt) { /* the first pointer that is not a unit change */
			want = (w[i] >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1);
			break;
		}
		if (w[i] == 0)
			break;
	}
	free(w);
	got = (c->pt1 >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1);
	if (got == want)
		return;
	if (got == 0)
		problem(c, "HOMPT1 is zero: the monitor reaches every directory through it, "
			   "and zero means block 0 (cluster %llu is the MFD's)",
			(unsigned long long)want);
	else
		problem(c, "HOMPT1 names cluster %llu, the MFD's first pointer names %llu",
			(unsigned long long)got, (unsigned long long)want);
}

/*
 * Walk one file's retrieval pointers, claiming every block they cover.  Returns
 * the number of blocks claimed, or -1 if the chain is broken.
 *
 * This is a deliberate re-derivation: a pointer with a zero cluster count is a
 * unit-change pointer whose low six bits name the unit, RIBXRA packs a unit and
 * a cluster, and the blocks a pointer covers are cluster*bpc onward.
 */
static long
walk_file(struct ck *c, unsigned unit, uint64_t rib, const char *who, uint64_t *alc_out)
{
	uint64_t *w, *d;
	uint64_t seenu[CK_MAXRIB], seenb[CK_MAXRIB];
	uint64_t fnam = 0, fext = 0, fppn = 0;
	size_t nseen = 0;
	long total = 0;
	unsigned cur = unit;
	int abc = 0; /* RIPABC: this file's checksums are known to be wrong */

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return -1;
	if ((d = malloc(c->wpb * sizeof *d)) == NULL) {
		free(w);
		return -1;
	}

	for (;;) {
		uint64_t first, nptr, i, next;
		size_t k;

		for (k = 0; k < nseen; k++)
			if (seenu[k] == cur && seenb[k] == rib) {
				problem(c, "%s: its RIB chain loops back to unit %u block %llu", who,
					cur, (unsigned long long)rib);
				free(w);
				free(d);
				return -1;
			}
		if (nseen == CK_MAXRIB) {
			problem(c, "%s: its RIB chain is longer than %d", who, CK_MAXRIB);
			free(w);
			free(d);
			return -1;
		}
		seenu[nseen] = cur;
		seenb[nseen] = rib;
		nseen++;

		if (rd(c, cur, rib, w) < 0) {
			problem(c, "%s: cannot read its RIB at unit %u block %llu", who, cur,
				(unsigned long long)rib);
			free(w);
			free(d);
			return -1;
		}
		if (T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
			problem(c, "%s: unit %u block %llu is not a RIB", who, cur,
				(unsigned long long)rib);
			free(w);
			free(d);
			return -1;
		}
		if (w[T10_BLK_SLF] != rib)
			problem(c, "%s: the RIB at unit %u block %llu identifies itself as block "
				   "%llu",
				who, cur, (unsigned long long)rib,
				(unsigned long long)w[T10_BLK_SLF]);
		if (alc_out && nseen == 1)
			*alc_out = w[T10_RIB_ALC];
		if (nseen == 1) {
			fnam = w[T10_RIB_NAM];
			fext = w[T10_RIB_EXT];
			fppn = w[T10_RIB_PPN];
			/* RIPABC is the monitor's own "this file's retrieval
			 * pointer checksums are always wrong" bit -- SAT.SYS and
			 * SWAP.SYS carry it, and 160 files on the reference pack
			 * do.  Checking those would report the format working
			 * as designed as damage. */
			abc = (w[T10_RIB_STS] & T10_RIP_ABC) != 0;
		}

		first = T10_RH(w[T10_RIB_FIR]);
		nptr = T10_LH(w[T10_RIB_FIR]);
		nptr = nptr > 0377777 ? 01000000 - nptr : 0;
		if (first >= c->wpb || nptr > c->wpb || first + nptr > c->wpb) {
			problem(c, "%s: its RIB says %llu pointers from word %llu, which does not "
				   "fit in a %u-word block",
				who, (unsigned long long)nptr, (unsigned long long)first, c->wpb);
			free(w);
			free(d);
			return -1;
		}

		for (i = first; i < first + nptr; i++) {
			uint64_t cnt, addr, b, n;

			if (w[i] == 0)
				break;
			cnt = (c->cnt_s && c->cnt_s < 64) ? (w[i] >> c->cnt_p) & ((UINT64_C(1) << c->cnt_s) - 1) : 0;
			addr = (c->cl_s && c->cl_s < 64) ? (w[i] >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1) : 0;
			if (cnt == 0) { /* a unit-change pointer names its unit */
				cur = (unsigned)(w[i] & 077);
				if (cur >= c->nunits) {
					problem(c, "%s: a pointer moves to logical unit %u, which "
						   "is not part of this structure",
						who, cur);
					free(w);
					free(d);
					return -1;
				}
				continue;
			}
			if (addr > c->nblocks / c->bpc || cnt > c->nblocks / c->bpc) {
				problem(c, "%s: a pointer covers %llu clusters at cluster %llu, "
					   "past the end of unit %u",
					who, (unsigned long long)cnt, (unsigned long long)addr, cur);
				free(w);
				free(d);
				return -1;
			}
			b = addr * c->bpc;
			for (n = 0; n < cnt * c->bpc; n++) {
				if (b + n >= c->nblocks) {
					problem(c, "%s: a pointer runs past the end of unit %u", who,
						cur);
					break;
				}
				claim(c, cur, b + n, who);
				total++;
			}
			/*
			 * The pointer's checksum covers the first DATA word the
			 * pointer covers -- not the first word of its first
			 * block, when that block is one of the file's own RIBs.
			 * A file's allocation includes both RIBs, and the first
			 * pointer's group starts with the primary one, which is
			 * why REFSTR computes this from "1ST DATA BLOCK OF FILE".
			 */
			if (!abc && c->ck_s) {
				uint64_t got = (w[i] >> c->ck_p) &
					       ((UINT64_C(1) << c->ck_s) - 1);
				int have = 0;

				for (n = 0; n < cnt * c->bpc && b + n < c->nblocks; n++) {
					if (rd(c, cur, b + n, d) < 0)
						break;
					if (T10_RH(d[T10_BLK_COD]) == T10_CODRIB &&
					    d[T10_RIB_NAM] == fnam && d[T10_RIB_EXT] == fext &&
					    d[T10_RIB_PPN] == fppn)
						continue; /* one of this file's RIBs */
					have = 1;
					break;
				}
				/*
				 * A STORED ZERO IS NOT A FINDING.  REFSTR writes
				 * CHECK0 -- the checksum of a word of zero, which
				 * is zero -- into a pointer when it allocates it,
				 * and only CHKFDB replaces it once there is data
				 * to compute from.  A pointer that never got that
				 * far keeps the placeholder, and because a real
				 * first data word of zero also checksums to zero
				 * the two cannot be told apart.  Nine pointers
				 * across the six sample packs are in this state;
				 * with them excluded the transcription agrees with
				 * every remaining pointer on all six.
				 */
				if (have && got != 0 && cksum(c, d[0]) != got)
					problem(c, "%s: the pointer at cluster %llu carries "
						   "checksum %llo; its first data word gives %llo",
						who, (unsigned long long)addr,
						(unsigned long long)got,
						(unsigned long long)cksum(c, d[0]));
				else if (have && got == 0 && cksum(c, d[0]) != 0)
					note(c, "%s: the pointer at cluster %llu still carries the "
						"unset checksum",
					     who, (unsigned long long)addr);
			}
		}

		next = w[T10_RIB_XRA];
		if (next == 0)
			break;
		cur = (unsigned)((next >> T10_XRA_UNIT_P) & ((1u << T10_XRA_UNIT_S) - 1));
		rib = (next & ((UINT64_C(1) << T10_XRA_ADDR_S) - 1)) * c->bpc;
		if (cur >= c->nunits) {
			problem(c, "%s: its RIB chain continues on logical unit %u, which is not "
				   "part of this structure",
				who, cur);
			free(w);
			free(d);
			return -1;
		}
	}
	free(w);
	free(d);
	return total;
}

/* ------------------------------------------------------- the directories -- */

/* A compressed file pointer -> unit and block.  Re-derived from FILFND CFP2BK. */
static int
cup(struct ck *c, uint64_t v, unsigned *unit, uint64_t *blk)
{
	uint64_t u = v / c->scu, sc = v % c->scu;

	if (u >= c->nunits || sc == 0 || sc * c->bsc >= c->nblocks)
		return -1;
	*unit = (unsigned)u;
	*blk = sc * c->bsc;
	return 0;
}

static void check_dir(struct ck *c, unsigned unit, uint64_t rib, const char *path, unsigned depth);

/* Check one entry of a directory, and recurse into it if it is one. */
static void
check_entry(struct ck *c, uint64_t nam, uint64_t ext, unsigned unit, uint64_t blk,
	    const char *path, unsigned depth, int in_mfd)
{
	uint64_t *w;
	char nm[T10_SIXBIT_CHARS + 1], ex[4], who[128];
	long claimed;
	uint64_t alc = 0;
	int isdir;

	sixname(nam, nm);
	sixext(ext, ex);
	if (in_mfd)
		snprintf(who, sizeof who, "[%llo,%llo]", (unsigned long long)T10_LH(nam),
			 (unsigned long long)T10_RH(nam));
	else
		snprintf(who, sizeof who, "%s%s%s%s", path, nm, ex[0] ? "." : "", ex);

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return;
	if (rd(c, unit, blk, w) < 0) {
		problem(c, "%s: cannot read its RIB at unit %u block %llu", who, unit,
			(unsigned long long)blk);
		free(w);
		return;
	}
	if (T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
		problem(c, "%s: its directory entry points at unit %u block %llu, which is not a "
			   "RIB",
			who, unit, (unsigned long long)blk);
		free(w);
		return;
	}
	/* The RIB must agree with the entry that names it.  In the MFD the name
	 * word is the PPN rather than SIXBIT, which is why that is a separate
	 * case rather than a special value. */
	if (w[T10_RIB_NAM] != nam)
		problem(c, "%s: its RIB calls the file something else", who);
	if (T10_LH(w[T10_RIB_EXT]) != T10_LH(ext))
		problem(c, "%s: its RIB gives a different extension", who);

	isdir = (T10_RH(w[T10_RIB_STS]) & T10_RIP_DIR) != 0;
	if ((strcmp(ex, "UFD") == 0 || strcmp(ex, "SFD") == 0) && !isdir)
		problem(c, "%s: named as a directory but RIPDIR is clear in its RIB", who);
	if (isdir && strcmp(ex, "UFD") != 0 && strcmp(ex, "SFD") != 0)
		problem(c, "%s: RIPDIR is set but the extension is not UFD or SFD", who);
	free(w);

	if (isdir && seen_dir(c, unit, blk)) {
		/* Already accounted for.  Claiming its blocks again would report
		 * the whole directory as cross-linked with itself. */
		return;
	}

	claimed = walk_file(c, unit, blk, who, &alc);
	if (claimed < 0)
		return;
	if (alc != (uint64_t)claimed)
		problem(c, "%s: RIBALC says %llu blocks, its pointers cover %ld", who,
			(unsigned long long)alc, claimed);

	if (isdir) {
		c->dirs++;
		if (depth > CK_MAXLVL)
			problem(c, "%s: nested deeper than the monitor's own limit of %d", who,
				CK_MAXLVL);
		else {
			char sub[128];

			if (in_mfd)
				snprintf(sub, sizeof sub, "[%llo,%llo]",
					 (unsigned long long)T10_LH(nam),
					 (unsigned long long)T10_RH(nam));
			else
				snprintf(sub, sizeof sub, "%.100s%s.SFD/", path, nm);
			check_dir(c, unit, blk, sub, depth + 1);
		}
	}
	else
		c->files++;
}

static void
check_dir(struct ck *c, unsigned unit, uint64_t rib, const char *path, unsigned depth)
{
	uint64_t *w = NULL, *dw = NULL;
	uint64_t siz, got = 0, i;
	unsigned cur = unit;
	uint64_t at = rib;
	int in_mfd = (depth == 0);

	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return;
	if (rd(c, unit, rib, w) < 0 || T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
		problem(c, "%s: its RIB is unreadable", path);
		free(w);
		return;
	}
	siz = w[T10_RIB_SIZ];
	if (siz == 0 || siz > (uint64_t)c->nblocks * c->wpb) {
		if (siz)
			problem(c, "%s: claims %llu words", path, (unsigned long long)siz);
		free(w);
		return;
	}
	if ((dw = malloc((size_t)siz * sizeof *dw)) == NULL) {
		free(w);
		return;
	}

	/* Read the directory's own words, bounded by its RIBSIZ, by walking its
	 * pointers again -- separately from the claiming pass, so a bug in one
	 * does not hide a bug in the other. */
	{
		uint64_t first = T10_RH(w[T10_RIB_FIR]);
		uint64_t nptr = T10_LH(w[T10_RIB_FIR]);

		nptr = nptr > 0377777 ? 01000000 - nptr : 0;
		if (first < c->wpb && first + nptr <= c->wpb) {
			for (i = first; i < first + nptr && got < siz; i++) {
				uint64_t cnt, addr, b, n;

				if (w[i] == 0)
					break;
				cnt = (w[i] >> c->cnt_p) & ((UINT64_C(1) << c->cnt_s) - 1);
				addr = (w[i] >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1);
				if (cnt == 0) {
					cur = (unsigned)(w[i] & 077);
					continue;
				}
				b = addr * c->bpc;
				for (n = 0; n < cnt * c->bpc && got < siz; n++) {
					uint64_t blkw[4096];
					uint64_t take;

					if (b + n >= c->nblocks || c->wpb > 4096)
						break;
					if (rd(c, cur, b + n, blkw) < 0)
						break;
					/* the file's own RIBs are not its data */
					if (T10_RH(blkw[T10_BLK_COD]) == T10_CODRIB &&
					    blkw[T10_RIB_NAM] == w[T10_RIB_NAM] &&
					    blkw[T10_RIB_EXT] == w[T10_RIB_EXT])
						continue;
					take = siz - got < c->wpb ? siz - got : c->wpb;
					memcpy(dw + got, blkw, (size_t)take * sizeof *dw);
					got += take;
				}
			}
		}
	}
	(void)at;

	if (got < siz)
		problem(c, "%s: says it is %llu words but only %llu were reachable", path,
			(unsigned long long)siz, (unsigned long long)got);

	for (i = 0; i + 1 < got; i += T10_DIR_ENTLEN) {
		unsigned eu;
		uint64_t eb;

		if (dw[i] == 0 && dw[i + 1] == 0)
			continue;
		if (cup(c, T10_RH(dw[i + 1]), &eu, &eb) < 0) {
			char nm[T10_SIXBIT_CHARS + 1];

			sixname(dw[i], nm);
			problem(c, "%s%s: its compressed file pointer %llu does not resolve", path,
				nm, (unsigned long long)T10_RH(dw[i + 1]));
			continue;
		}
		check_entry(c, dw[i], dw[i + 1], eu, eb, path, depth, in_mfd);
	}
	free(w);
	free(dw);
}

/* -------------------------------------------------------------- the SAT --- */

static int
read_sat(struct ck *c)
{
	uint64_t *w;
	unsigned unit;
	uint64_t seq = 0, nsat = 0, clu;
	unsigned cur = 0;
	uint64_t first, nptr, i;
	int rc = -1;

	for (unit = 0; unit < c->nunits; unit++) {
		clu = c->nblocks / c->bpc;
		if ((c->satbits[unit] = calloc((size_t)clu, 1)) == NULL)
			return -1;
	}
	if ((w = malloc(c->wpb * sizeof *w)) == NULL)
		return -1;
	if (c->sat >= c->nblocks || rd(c, 0, c->sat, w) < 0 ||
	    T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
		problem(c, "SAT.SYS: the HOM block points at unit 0 block %llu, which is not a RIB",
			(unsigned long long)c->sat);
		goto out;
	}
	first = T10_RH(w[T10_RIB_FIR]);
	nptr = T10_LH(w[T10_RIB_FIR]);
	nptr = nptr > 0377777 ? 01000000 - nptr : 0;
	if (first >= c->wpb || first + nptr > c->wpb)
		goto out;

	for (i = first; i < first + nptr; i++) {
		uint64_t cnt, addr, blkw[4096], j, bit;

		if (w[i] == 0)
			break;
		cnt = (w[i] >> c->cnt_p) & ((UINT64_C(1) << c->cnt_s) - 1);
		addr = (w[i] >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1);
		if (cnt == 0) {
			cur = (unsigned)(w[i] & 077);
			nsat = 0;
			seq = 0;
			continue;
		}
		if (seq++ == 0 && cur == 0)
			continue; /* the first data pointer covers the RIB */
		if (cur >= c->nunits || nsat >= c->spu || c->wpb > 4096)
			continue;
		if (rd(c, cur, addr * c->bpc, blkw) < 0) {
			problem(c, "SAT.SYS: cannot read its block on unit %u", cur);
			continue;
		}
		bit = nsat * c->cps;
		nsat++;
		for (j = 0; j < c->wps; j++) {
			unsigned b;

			for (b = 0; b < T10_WORD_BITS; b++) {
				uint64_t cl = bit + j * T10_WORD_BITS + b;

				if (cl >= c->nblocks / c->bpc)
					break;
				c->satbits[cur][cl] = (blkw[j] >> (T10_WORD_BITS - 1 - b)) & 1;
			}
		}
	}
	rc = 0;
out:
	free(w);
	return rc;
}

/* ------------------------------------------------------------- the check -- */

static int
usage(void)
{
	fprintf(stderr, "usage: t10fs check [-p packing] [-B words] [-u unit]... [-v] image\n"
			"  Walks the structure independently of the reader and reports what\n"
			"  does not add up.  The last line is `clean` or a count.\n"
			"  -v  also print what was checked, not only what failed\n");
	return 2;
}

int
cmd_check(int argc, char **argv)
{
	struct ck c;
	const t10_pack *pk;
	char *paths[CK_MAXUNIT];
	unsigned npaths = 0, wpb = 0, u;
	char err[T10_ERRSZ];
	uint64_t satfree = 0, satused = 0, claimed = 0, lost = 0, unclaimed = 0;
	int opt, rc = 1;

	memset(&c, 0, sizeof c);
	pk = t10_pack_for(T10_PACK_LE64);
	optind = 1;
	while ((opt = getopt(argc, argv, "p:B:u:v")) != -1) {
		switch (opt) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'u':
			if (npaths == CK_MAXUNIT)
				return usage();
			paths[npaths++] = optarg;
			break;
		case 'v':
			c.verbose = 1;
			break;
		default:
			return usage();
		}
	}
	if (optind != argc - 1 || npaths == CK_MAXUNIT)
		return usage();
	paths[npaths++] = argv[optind];

	/* Open every unit and place it by its own HOMLUN. */
	for (u = 0; u < npaths; u++) {
		t10_image im;
		uint64_t *w;
		uint64_t lun;

		if (t10_image_open(&im, paths[u], pk, wpb, 0, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs check: %s\n", err);
			return 1;
		}
		if ((w = malloc(im.wpb * sizeof *w)) == NULL)
			return 1;
		if (t10_image_read_block(&im, 1, w, err, sizeof err) < 0 || !hom_ok(w)) {
			fprintf(stderr, "t10fs check: %s has no HOM block at block 1\n", paths[u]);
			free(w);
			return 1;
		}
		lun = w[T10_HOM_LUN];
		free(w);
		if (lun >= CK_MAXUNIT || c.present[lun]) {
			fprintf(stderr, "t10fs check: %s calls itself logical unit %llu, which is "
					"out of range or already taken\n",
				paths[u], (unsigned long long)lun);
			return 1;
		}
		c.im[lun] = im;
		c.present[lun] = 1;
		if (lun + 1 > c.nunits)
			c.nunits = (unsigned)lun + 1;
		c.wpb = im.wpb;
	}
	if (!c.present[0]) {
		fprintf(stderr, "t10fs check: no unit 0 among the files given\n");
		return 1;
	}

	printf("checking %s\n", argv[optind]);
	if (check_hom(&c) < 0)
		goto verdict;
	printf("structure %s, %u unit%s of %llu blocks, %llu blocks per cluster\n", c.strname,
	       c.nunits, c.nunits == 1 ? "" : "s", (unsigned long long)c.nblocks,
	       (unsigned long long)c.bpc);

	for (u = 0; u < c.nunits; u++)
		if ((c.claimed[u] = calloc((size_t)c.nblocks, 1)) == NULL)
			goto verdict;

	/*
	 * The HOM blocks are NOT outside the file system.  HOME.SYS is the file
	 * that holds them -- COMMOD.MAC calls it a sparse file "WITH RETRIEVAL
	 * INFORMATION IN FIRST BLOCK OF EACH GROUP" -- and it claims them like
	 * any other file.  Reserving them here first made HOME.SYS look like it
	 * was cross-linked with the structure itself.
	 */
	/*
	 * The SAT is read BEFORE the walk so that a cluster a file uses but the
	 * SAT calls free can be reported against the FILE that uses it, the way
	 * DSKRAT does it:
	 *
	 *   FILE  SAT.SYS [1,4] CLUSTER 3 ( =BLOCK 36)  USED BUT NOT MARKED IN SAT
	 *
	 * Comparing the two checkers is the point of having both; comparing
	 * their output should not need a translation step.
	 */
	if (read_sat(&c) < 0)
		goto verdict;

	/*
	 * The MFD is entered directly rather than through an entry, so its own
	 * blocks have to be claimed here.  Marking it seen without claiming them
	 * left the MFD's blocks accounted to nobody -- and since the SAT check
	 * only reports a cluster that a file claims AND the SAT calls free, a
	 * whole zeroed SAT word went unnoticed.
	 */
	{
		uint64_t alc = 0;
		long got = walk_file(&c, 0, c.mfd, "[1,1]", &alc);

		if (got >= 0 && alc != (uint64_t)got)
			problem(&c, "[1,1]: RIBALC says %llu blocks, its pointers cover %ld",
				(unsigned long long)alc, got);
		check_pt1(&c);
		check_un1(&c);
		for (u = 0; u < c.nunits; u++) {
			check_bat(&c, u, c.hom1);
			check_bat(&c, u, c.hom2);
		}
	}
	seen_dir(&c, 0, c.mfd); /* it lists itself; walk it once */
	check_dir(&c, 0, c.mfd, "", 0);

	for (u = 0; u < c.nunits; u++) {
		uint64_t cl;

		for (cl = 0; cl < c.nblocks / c.bpc; cl++) {
			uint64_t b;
			int anyclaim = 0;

			for (b = 0; b < c.bpc; b++)
				if (c.claimed[u][cl * c.bpc + b])
					anyclaim = 1;
			if (c.satbits[u][cl])
				satused++;
			else
				satfree++;
			if (anyclaim)
				claimed++;
			if (anyclaim && !c.satbits[u][cl])
				lost++; /* listed above, against the file that owns it */
			if (!anyclaim && c.satbits[u][cl])
				unclaimed++;
		}
	}
	if (lost) {
		c.problems += lost;
		printf("%llu cluster%s used by a file but not marked in the SAT\n",
		       (unsigned long long)lost, lost == 1 ? " is" : "s are");
	}

	printf("%llu files, %llu directories, %llu blocks in files\n", (unsigned long long)c.files,
	       (unsigned long long)c.dirs, (unsigned long long)c.blocks);
	printf("SAT: %llu clusters in use, %llu free; files account for %llu of them\n",
	       (unsigned long long)satused, (unsigned long long)satfree,
	       (unsigned long long)claimed);
	if (unclaimed)
		printf("%llu clusters are marked in use that no file claims -- swapping, bad "
		       "blocks and anything outside the directory tree live there\n",
		       (unsigned long long)unclaimed);

verdict:
	for (u = 0; u < CK_MAXUNIT; u++) {
		free(c.claimed[u]);
		free(c.satbits[u]);
		if (c.present[u])
			t10_image_close(&c.im[u]);
	}
	if (c.problems == 0) {
		printf("clean\n");
		rc = 0;
	}
	else
		printf("%llu problem%s\n", (unsigned long long)c.problems,
		       c.problems == 1 ? "" : "s");
	return rc;
}
