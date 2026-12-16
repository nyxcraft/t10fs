/*
 * structure.c -- see structure.h.  Offsets come from t10fs.h; nothing here
 * invents one.
 */

#define _POSIX_C_SOURCE 200809L

#include "structure.h"
#include "t10fs.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

static void
seterr(char *err, size_t errsz, const char *fmt, ...)
{
	va_list ap;

	if (!err || errsz == 0)
		return;
	va_start(ap, fmt);
	vsnprintf(err, errsz, fmt, ap);
	va_end(ap);
}

/*
 * A PDP-10 byte pointer: bits 0-5 are P, the number of bits to the RIGHT of the
 * byte; bits 6-11 are S, the byte size.  The HOM block stores three of these to
 * describe a retrieval pointer, so the pointer format is a property of the
 * structure rather than of the monitor -- see t10fs.h.
 */
static void
bytepointer(uint64_t w, unsigned *p, unsigned *s)
{
	*p = (unsigned)((w >> 30) & 077);
	*s = (unsigned)((w >> 24) & 077);
}

/*
 * A CEILING ON HOW BIG A UNIT MAY CLAIM TO BE.
 *
 * HOMBSC and HOMSCU are read off the disk and multiplied, and the product sizes
 * the writer's one-byte-per-cluster bitmap.  A damaged HOM block can claim
 * anything: the corruption fuzzer produced one whose product asked `sat_load` for
 * a terabyte.  A normal build answers "out of memory", which is true of the
 * allocator and says nothing about the disk; a sanitized one aborts; and a claim
 * merely LARGE rather than absurd would be allocated and then touched.
 *
 * Far above anything real -- the largest unit TOPS-10 supports is an RP07 at
 * 865,504 blocks (`RPXKON.MAC`) -- because a structure `mkfs` created on an
 * oversized image is not damage and must still open.  `cmd_check.c` carries its
 * own copy of this bound on purpose: it includes nothing from here, and that
 * independence is the whole of its value.
 *
 * NOT a bound on a SHORT image.  A unit legitimately arrives smaller than its HOM
 * block claims -- unit 1 of a real two-unit structure is 38,430 blocks short and
 * everything in it reads -- so what is bounded is the CLAIM, never compared with
 * the size of the file.
 */
#define STR_MAXBLOCKS UINT64_C(64000000)

uint64_t
t10_getfield(uint64_t w, unsigned p, unsigned s)
{
	if (s == 0 || s >= 64)
		return 0;
	return (w >> p) & ((UINT64_C(1) << s) - 1);
}

static void
sixbit_field(uint64_t w, char out[7])
{
	char six[T10_SIXBIT_CHARS + 1];
	int i;

	t10_sixbit_unpack(w, six);
	for (i = T10_SIXBIT_CHARS - 1; i >= 0 && six[i] == ' '; i--)
		six[i] = '\0';
	memcpy(out, six, T10_SIXBIT_CHARS + 1);
}

static int
homblock_ok(const uint64_t *w)
{
	char six[T10_SIXBIT_CHARS + 1];

	t10_sixbit_unpack(w[T10_HOM_NAM], six);
	return strcmp(six, "HOM   ") == 0 && T10_RH(w[T10_BLK_COD]) == T10_CODHOM;
}

/* ------------------------------------------------------------ opening ---- */

/* Read a unit's HOM block into `w`; returns the block it came from, or 0. */
static uint64_t
read_hom(t10_image *im, uint64_t *w, char *err, size_t errsz)
{
	/* The primary HOM block is at block 1 on every structure seen; the
	 * redundant one is named by the primary, so it can only be found once
	 * the primary has been read.  Block 10 is tried because that is where
	 * every structure so far has put it -- a fallback, not an assumption
	 * anything depends on. */
	uint64_t try[2];
	int i;

	try[0] = 1;
	try[1] = 012;
	for (i = 0; i < 2; i++) {
		if (t10_image_read_block(im, try[i], w, err, errsz) < 0)
			continue;
		if (homblock_ok(w))
			return try[i];
	}
	seterr(err, errsz, "no HOM block in %s: neither block 1 nor block 10 has SIXBIT 'HOM' "
			   "with the %o code word at word %d",
	       im->path, T10_CODHOM, T10_BLK_COD);
	return 0;
}

/* Geometry and the system-file table, from unit 0's HOM block. */
static int
fill_geometry(t10_str *st, const uint64_t *w, unsigned wpb, char *err, size_t errsz)
{
	uint64_t hom;

	sixbit_field(w[T10_HOM_SNM], st->strname);
	st->bpc = w[T10_HOM_BPC];
	st->bsc = w[T10_HOM_BSC];
	st->scu = w[T10_HOM_SCU];
	st->spu = w[T10_HOM_SPU];
	st->refresh = w[T10_HOM_REF];
	hom = w[T10_HOM_HOM];
	st->hom1 = T10_LH(hom);
	st->hom2 = T10_RH(hom);
	st->mfd = w[T10_HOM_MFD];
	st->sat = w[T10_HOM_SAT];
	bytepointer(w[T10_HOM_CNP], &st->cnt_p, &st->cnt_s);
	bytepointer(w[T10_HOM_CKP], &st->ck_p, &st->ck_s);
	bytepointer(w[T10_HOM_CLP], &st->cl_p, &st->cl_s);

	/* Bound everything that will be used as a divisor or a multiplier. */
	if (st->bpc == 0 || st->bsc == 0 || st->scu == 0) {
		seterr(err, errsz, "HOM block has a zero cluster geometry "
				   "(blocks/cluster=%llu, blocks/supercluster=%llu, superclusters=%llu)",
		       (unsigned long long)st->bpc, (unsigned long long)st->bsc,
		       (unsigned long long)st->scu);
		return -1;
	}
	if (st->cnt_s == 0 || st->cl_s == 0 || st->cnt_s + st->ck_s + st->cl_s > T10_WORD_BITS) {
		seterr(err, errsz, "HOM block's retrieval pointer fields do not fit in a word "
				   "(count %u + checksum %u + address %u bits)",
		       st->cnt_s, st->ck_s, st->cl_s);
		return -1;
	}
	if (st->scu > UINT64_C(1) << 40 || st->bsc > UINT64_C(1) << 20 ||
	    st->bsc * st->scu > STR_MAXBLOCKS) {
		seterr(err, errsz,
		       "HOM block says the unit is %llu blocks (%llu per super cluster x "
		       "%llu), past the %llu this handles",
		       (unsigned long long)(st->bsc * st->scu), (unsigned long long)st->bsc,
		       (unsigned long long)st->scu, (unsigned long long)STR_MAXBLOCKS);
		return -1;
	}
	st->nblocks = st->bsc * st->scu;

	/*
	 * A SAT BLOCK IS A BLOCK, so a unit cannot hold more of them than it holds
	 * blocks.  HOMSPU comes off the disk and is the length of an array the
	 * writer allocates one entry per SAT block in: a damaged HOM block claiming
	 * 129 billion of them asked `sat_load` for a terabyte, which a normal build
	 * reports as "out of memory" -- a true statement about the allocator and the
	 * wrong thing to say about the disk.  The bound is the structure's own
	 * invariant rather than a number picked here.
	 */
	if (st->spu > st->nblocks) {
		seterr(err, errsz,
		       "HOM block says the unit holds %llu SAT blocks, more than the %llu "
		       "blocks the unit has",
		       (unsigned long long)st->spu, (unsigned long long)st->nblocks);
		return -1;
	}

	/* ONCMOD.MAC CMCWPS -- see t10fs.h.  Guarded because spu comes off the
	 * disk and a zero would divide by zero. */
	if (st->spu > 0) {
		uint64_t t = st->nblocks / st->bpc;

		t = (t ? t - 1 : 0) / st->spu;
		st->cps = t + 1;
		st->wps = t / 36 + 1;
		/*
		 * A SAT block is a BLOCK: it cannot hold more words of bits than
		 * a block has.  CMCWPS derives wps from HOMSCU, HOMBSC, HOMBPC
		 * and HOMSPU, all four of which come off the disk, so a damaged
		 * HOM block can make it arbitrarily large -- and the SAT reader
		 * then walks past the end of the block it just read.  The
		 * fuzzer found exactly that.
		 */
		if (st->wps > wpb) {
			seterr(err, errsz,
			       "HOM block implies %llu words of SAT bits per block, "
			       "more than the %u words a block holds",
			       (unsigned long long)st->wps, wpb);
			return -1;
		}
	}
	return 0;
}

int
t10_str_open(t10_str *st, char *const *paths, unsigned npaths, const t10_pack *pk, unsigned wpb,
	     int writable, char *err, size_t errsz)
{
	uint64_t *w = NULL;
	unsigned i;
	int have0 = 0;

	memset(st, 0, sizeof *st);
	if (npaths == 0) {
		seterr(err, errsz, "no unit files given");
		return -1;
	}
	if (npaths > T10_MAXUNIT) {
		seterr(err, errsz, "%u units given; this build handles %d (the format allows 63)",
		       npaths, T10_MAXUNIT);
		return -1;
	}

	for (i = 0; i < npaths; i++) {
		t10_image im;
		uint64_t at, lun;
		char sname[7], uname[7];

		if (t10_image_open(&im, paths[i], pk, wpb, writable, err, errsz) < 0)
			goto fail;
		if (w == NULL && (w = malloc(im.wpb * sizeof *w)) == NULL) {
			seterr(err, errsz, "out of memory");
			t10_image_close(&im);
			goto fail;
		}
		if ((at = read_hom(&im, w, err, errsz)) == 0) {
			t10_image_close(&im);
			goto fail;
		}

		sixbit_field(w[T10_HOM_SNM], sname);
		sixbit_field(w[T10_HOM_HID], uname);
		lun = w[T10_HOM_LUN];

		if (lun >= T10_MAXUNIT) {
			seterr(err, errsz, "%s calls itself logical unit %llu; this build handles "
					   "0..%d (the format allows 0..63)",
			       paths[i], (unsigned long long)lun, T10_MAXUNIT - 1);
			t10_image_close(&im);
			goto fail;
		}
		if (st->units[lun].present) {
			seterr(err, errsz, "%s and %s both call themselves logical unit %llu",
			       st->units[lun].im.path, paths[i], (unsigned long long)lun);
			t10_image_close(&im);
			goto fail;
		}

		/* Unit 0 carries the structure-wide geometry -- STRSCU, the
		 * cluster and SAT sizes, and where the MFD and SAT live.  Other
		 * units are NOT required to match it; each keeps its own extent
		 * below, and see why that is safe further down. */
		if (lun == 0) {
			if (fill_geometry(st, w, im.wpb, err, errsz) < 0) {
				t10_image_close(&im);
				goto fail;
			}
			have0 = 1;
		}

		st->units[lun].im = im;
		st->units[lun].lun = lun;
		st->units[lun].hom = at;
		st->units[lun].present = 1;
		/* PER UNIT, and bounded for the same reason as the structure-wide
		 * figure above: this one sizes the writer's cluster bitmap, and a
		 * damaged HOM block asking for a trillion clusters made `sat_load`
		 * report "out of memory", which is a true statement about the
		 * allocator and the wrong thing to say about the disk.  Checked here
		 * rather than in `sat_load` so every consumer is covered at once. */
		if (w[T10_HOM_BSC] > UINT64_C(1) << 20 || w[T10_HOM_SCU] > UINT64_C(1) << 40 ||
		    w[T10_HOM_BSC] * w[T10_HOM_SCU] > STR_MAXBLOCKS) {
			seterr(err, errsz,
			       "%s: the HOM block says logical unit %llu is %llu blocks, past "
			       "the %llu this handles",
			       im.path, (unsigned long long)lun,
			       (unsigned long long)(w[T10_HOM_BSC] * w[T10_HOM_SCU]),
			       (unsigned long long)STR_MAXBLOCKS);
			return -1;
		}
		st->units[lun].nblocks = w[T10_HOM_BSC] * w[T10_HOM_SCU];
		memcpy(st->units[lun].unitname, uname, sizeof uname);
		if (lun + 1 > st->nunits)
			st->nunits = (unsigned)lun + 1;
		memcpy(st->units[lun].strname, sname, sizeof sname);
	}
	(void)have0;

	if (!st->units[0].present) {
		seterr(err, errsz, "no unit 0: a structure's MFD and geometry live on logical "
				   "unit 0, and it was not among the %u file%s given",
		       npaths, npaths == 1 ? "" : "s");
		goto fail;
	}
	for (i = 0; i < st->nunits; i++) {
		if (st->units[i].present && strcmp(st->units[i].strname, st->strname) != 0) {
			/* Checked here rather than as each unit is read, because
			 * the units may be given in any order and unit 0 -- the
			 * one that says what the structure is called -- may not
			 * be the first one seen. */
			seterr(err, errsz, "%s belongs to structure %s, not %s",
			       st->units[i].im.path, st->units[i].strname, st->strname);
			goto fail;
		}
		if (!st->units[i].present) {
			seterr(err, errsz, "logical unit %u of %s is missing; units 0..%u were "
					   "expected and this set has a gap",
			       i, st->strname, st->nunits - 1);
			goto fail;
		}
		/*
		 * Units of different sizes are FINE.  Nothing in the addressing
		 * divides by a unit size to find a unit: a CUP is split by the
		 * structure-wide STRSCU (FILFND's CFP2BK), RIBXRA carries its
		 * own unit field, and the HOM block's file table is unit 0.
		 * This was refused until those conversions were read in the
		 * source rather than inferred from a comment.
		 */
		/*
		 * A file shorter than the unit it describes is NOT an error.
		 * KLH10 writes a container only as far as the highest block
		 * ever used, so a real unit can arrive tens of thousands of
		 * blocks short of its own HOM block's claim and still be wholly
		 * readable.  Nothing is clamped: a cluster address is still
		 * checked against the unit, and a block that is genuinely
		 * absent fails its own read, naming itself.
		 */
		st->units[i].missing = st->nblocks > st->units[i].im.nblocks
					       ? st->nblocks - st->units[i].im.nblocks
					       : 0;
	}
	free(w);
	return 0;
fail:
	free(w);
	t10_str_close(st);
	return -1;
}

void
t10_str_close(t10_str *st)
{
	(void)t10_str_close_checked(st);
}

/*
 * Close every unit, reporting whether any close(2) failed.  A structure opened
 * for writing has to use this: on a full or remote filesystem, write(2) returns
 * success into the page cache and close(2) is the first call that can say the
 * data never landed.  Every unit is closed even after one fails, because
 * leaking the rest to report the first is not a trade worth making.
 */
int
t10_str_close_checked(t10_str *st)
{
	unsigned i;
	int rc = 0;

	for (i = 0; i < T10_MAXUNIT; i++)
		if (st->units[i].present) {
			if (t10_image_close_checked(&st->units[i].im) < 0)
				rc = -1;
			st->units[i].present = 0;
		}
	st->nunits = 0;
	return rc;
}

/* ---------------------------------------------------------- addressing ---- */

int
t10_str_read_block(t10_str *st, t10_loc at, uint64_t *w, char *err, size_t errsz)
{
	if (at.unit >= T10_MAXUNIT || !st->units[at.unit].present) {
		seterr(err, errsz, "block %llu is on logical unit %u of %s, which was not supplied",
		       (unsigned long long)at.blk, at.unit, st->strname);
		return -1;
	}
	return t10_image_read_block(&st->units[at.unit].im, at.blk, w, err, errsz);
}

int
t10_sys_block(const t10_str *st, uint64_t blk, t10_loc *at, char *err, size_t errsz)
{
	/*
	 * The HOM block's table of system files -- HOMSAT, HOMMFD and the rest
	 * -- holds plain block numbers on UNIT 0.  COMMOD.MAC's comment says
	 * "within STR (not unit)", but ONCMOD's GTSRB reads HOMSAT through
	 * REDRUN with U still pointing at the structure's first unit.  The code
	 * is what shipped.
	 */
	if (blk >= st->units[0].nblocks) {
		seterr(err, errsz, "the HOM block names block %llu, past the end of unit 0 "
				   "(%llu blocks)",
		       (unsigned long long)blk, (unsigned long long)st->units[0].nblocks);
		return -1;
	}
	at->unit = 0;
	at->blk = blk;
	return 0;
}

int
t10_xra_block(const t10_str *st, uint64_t xra, t10_loc *at, char *err, size_t errsz)
{
	/* RIBXRA packs a unit and a CLUSTER, not a block -- see t10fs.h. */
	unsigned unit = (unsigned)((xra >> T10_XRA_UNIT_P) & ((1u << T10_XRA_UNIT_S) - 1));
	uint64_t cluster = xra & ((UINT64_C(1) << T10_XRA_ADDR_S) - 1);

	return t10_clu_block(st, unit, cluster, at, err, errsz);
}

int
t10_cup_block(const t10_str *st, uint64_t cup, t10_loc *at, char *err, size_t errsz)
{
	uint64_t unit = cup / st->scu;
	uint64_t sc = cup % st->scu;
	uint64_t b = sc * st->bsc;

	if (unit >= st->nunits) {
		seterr(err, errsz, "directory entry is on logical unit %llu of %s; only units "
				   "0..%u were supplied -- give the other unit files too",
		       (unsigned long long)unit, st->strname, st->nunits - 1);
		return -1;
	}
	/* CFP2BK: `JUMPE T2,CPOPJ ;BLOCK 0 IS ILLEGAL` -- a super-cluster
	 * remainder of zero is the front of a unit, not a file. */
	if (sc == 0) {
		seterr(err, errsz, "directory entry has a compressed file pointer of %llu, which "
				   "is the front of unit %llu and cannot hold a RIB",
		       (unsigned long long)cup, (unsigned long long)unit);
		return -1;
	}
	/* Bounded against THIS unit's size: units of one structure may differ. */
	if (b >= st->units[unit].nblocks) {
		seterr(err, errsz, "directory entry points at block %llu, past the end of unit "
				   "%llu (%llu blocks)",
		       (unsigned long long)b, (unsigned long long)unit,
		       (unsigned long long)st->units[unit].nblocks);
		return -1;
	}
	at->unit = (unsigned)unit;
	at->blk = b;
	return 0;
}

int
t10_clu_block(const t10_str *st, unsigned unit, uint64_t cluster, t10_loc *at, char *err,
	      size_t errsz)
{
	if (unit >= st->nunits) {
		seterr(err, errsz, "a retrieval pointer names logical unit %u of %s; only units "
				   "0..%u were supplied -- give the other unit files too",
		       unit, st->strname, st->nunits - 1);
		return -1;
	}
	/* Bound before multiplying: a corrupt address must not overflow into a
	 * plausible block number. */
	if (cluster > st->nblocks / st->bpc) {
		seterr(err, errsz, "a retrieval pointer names cluster %llu, past the end of the "
				   "%llu-block unit",
		       (unsigned long long)cluster, (unsigned long long)st->nblocks);
		return -1;
	}
	at->unit = unit;
	at->blk = cluster * st->bpc;
	return 0;
}

/* ---------------------------------------------------------------- RIBs ---- */

int
t10_rib_read(t10_str *st, t10_loc at, t10_rib *rb, char *err, size_t errsz)
{
	uint64_t *w;
	unsigned wpb = st->units[0].im.wpb;
	int rc = -1;

	if (wpb <= T10_BLK_SLF) {
		seterr(err, errsz, "a %u-word block is too small to hold a RIB", wpb);
		return -1;
	}
	if ((w = malloc(wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	if (t10_str_read_block(st, at, w, err, errsz) < 0)
		goto out;
	if (T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
		seterr(err, errsz, "unit %u block %llu is not a RIB: word %d is %llo, not %o",
		       at.unit, (unsigned long long)at.blk, T10_BLK_COD,
		       (unsigned long long)T10_RH(w[T10_BLK_COD]), T10_CODRIB);
		goto out;
	}
	memset(rb, 0, sizeof *rb);
	rb->ppn = w[T10_RIB_PPN];
	rb->nam = w[T10_RIB_NAM];
	rb->ext = w[T10_RIB_EXT];
	rb->siz = w[T10_RIB_SIZ];
	rb->prv = w[T10_RIB_PRV];
	rb->alc = w[T10_RIB_ALC];
	rb->sts = w[T10_RIB_STS];
	rb->xra = w[T10_RIB_XRA];
	rb->isdir = (T10_RH(rb->sts) & T10_RIP_DIR) != 0;
	rc = 0;
out:
	free(w);
	return rc;
}

int
t10_rib_ptrs(t10_str *st, t10_loc rib, t10_ptrfn fn, void *ctx, char *err, size_t errsz)
{
	uint64_t *w = NULL;
	t10_loc seen[T10_MAXRIB];
	size_t nseen = 0;
	uint64_t seq = 0;
	unsigned wpb = st->units[0].im.wpb;
	unsigned unit = rib.unit; /* until a unit-change pointer says otherwise */
	int rc = -1;

	if ((w = malloc(wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}

	for (;;) {
		uint64_t first, nptr, i, next;
		size_t k;

		/* cycle guard: s5fs learned this the hard way on a cyclic image */
		for (k = 0; k < nseen; k++)
			if (seen[k].unit == rib.unit && seen[k].blk == rib.blk) {
				seterr(err, errsz, "RIB chain loops back to unit %u block %llu",
				       rib.unit, (unsigned long long)rib.blk);
				goto out;
			}
		if (nseen == T10_MAXRIB) {
			seterr(err, errsz, "RIB chain is longer than %d blocks", T10_MAXRIB);
			goto out;
		}
		seen[nseen++] = rib;

		if (t10_str_read_block(st, rib, w, err, errsz) < 0)
			goto out;
		if (T10_RH(w[T10_BLK_COD]) != T10_CODRIB) {
			seterr(err, errsz, "unit %u block %llu in the RIB chain is not a RIB",
			       rib.unit, (unsigned long long)rib.blk);
			goto out;
		}

		/* RIBFIR is an AOBJN pointer: LH is a negative count in 18-bit
		 * two's complement, RH is where the pointers start. */
		first = T10_RH(w[T10_RIB_FIR]);
		nptr = T10_LH(w[T10_RIB_FIR]);
		nptr = nptr > 0377777 ? 01000000 - nptr : 0; /* negative => a count */
		if (first >= wpb || nptr > wpb || first + nptr > wpb) {
			seterr(err, errsz, "RIB at unit %u block %llu says %llu pointers from word "
					   "%llu, which does not fit in a %u-word block",
			       rib.unit, (unsigned long long)rib.blk, (unsigned long long)nptr,
			       (unsigned long long)first, wpb);
			goto out;
		}

		for (i = first; i < first + nptr; i++) {
			uint64_t cnt, addr;

			if (w[i] == 0) /* end of the pointer list */
				break;
			cnt = t10_getfield(w[i], st->cnt_p, st->cnt_s);
			addr = t10_getfield(w[i], st->cl_p, st->cl_s);
			/*
			 * A zero cluster count is not a data pointer: it ends
			 * one unit's run and names the next, in its low six
			 * bits.  ONCMOD.MAC checks RIPNUB is set and then does
			 * `ANDI T2,77`.  Testing RIPNUB instead of the count is
			 * a bug -- that bit overlaps the checksum field.  See
			 * t10fs.h.
			 */
			if (cnt == 0) {
				/*
				 * Six bits, so it can name unit 63 -- COMMOD's
				 * LIMNUS allows that many -- and the callbacks
				 * index st->units with it.  Bounded HERE, at the
				 * one place it is decoded, rather than in each
				 * of them: t10_clu_block checks its own argument
				 * and so the block walk was safe, but the SAT
				 * walk reads st->units[unit].nblocks directly
				 * and indexed past the array.  The fuzzer found
				 * that by setting HOMCNP, which changes how wide
				 * the count field is and so turns ordinary
				 * pointers into unit changes.
				 */
				unsigned to = (unsigned)(w[i] & 077);

				if (to >= st->nunits) {
					seterr(err, errsz,
					       "a unit-change pointer names logical unit %u of "
					       "%s; only units 0..%u were supplied",
					       to, st->strname, st->nunits - 1);
					goto out;
				}
				unit = to;
				continue;
			}
			if (fn(ctx, unit, addr, cnt, seq++)) {
				rc = 0;
				goto out;
			}
		}

		next = w[T10_RIB_XRA];
		if (next == 0)
			break;
		if (t10_xra_block(st, next, &rib, err, errsz) < 0)
			goto out;
	}
	rc = 0;
out:
	free(w);
	return rc;
}

/*
 * t10_file_walk in terms of the pointer walk: expand each pointer's clusters
 * into blocks.  A RIB block is not data; the chain's RIBs are tracked here
 * rather than in t10_rib_ptrs because only this view cares.
 */
struct walkctx {
	t10_str *st;
	t10_blkfn fn;
	void *ctx;
	uint64_t index;
	t10_loc ribs[T10_MAXRIB];
	size_t nribs;
	uint64_t nam, ext, ppn; /* this file's identity, to spot its RIB copies */
	uint64_t *buf;
	char *err;
	size_t errsz;
	int failed;
};

/* Is this block one of the file's own RIBs -- primary or redundant copy? */
static int
is_own_rib(const struct walkctx *c, const uint64_t *w)
{
	return T10_RH(w[T10_BLK_COD]) == T10_CODRIB && w[T10_RIB_NAM] == c->nam &&
	       w[T10_RIB_EXT] == c->ext && w[T10_RIB_PPN] == c->ppn;
}

static int
walkcb(void *vctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq)
{
	struct walkctx *c = vctx;
	t10_loc at;
	uint64_t n, last;

	(void)seq;
	if (t10_clu_block(c->st, unit, cluster, &at, c->err, c->errsz) < 0) {
		c->failed = 1;
		return 1;
	}
	last = at.blk + count * c->st->bpc;
	if (last > c->st->units[unit].nblocks)
		last = c->st->units[unit].nblocks;
	for (n = at.blk; n < last; n++) {
		t10_loc here;

		here.unit = unit;
		here.blk = n;
		if (t10_str_read_block(c->st, here, c->buf, c->err, c->errsz) < 0) {
			c->failed = 1;
			return 1;
		}
		if (is_own_rib(c, c->buf)) /* primary or redundant: not data */
			continue;
		if (c->fn(c->ctx, here, c->buf, c->index++))
			return 1;
	}
	return 0;
}

int
t10_file_walk(t10_str *st, t10_loc rib, t10_blkfn fn, void *ctx, char *err, size_t errsz)
{
	struct walkctx c;
	t10_rib rb;
	int rc;

	memset(&c, 0, sizeof c);
	c.st = st;
	c.fn = fn;
	c.ctx = ctx;
	c.err = err;
	c.errsz = errsz;
	/* The file's identity, so its RIBs -- including the redundant copies,
	 * which nothing points at -- can be told from its data. */
	if (t10_rib_read(st, rib, &rb, err, errsz) < 0)
		return -1;
	c.nam = rb.nam;
	c.ext = rb.ext;
	c.ppn = rb.ppn;
	if ((c.buf = malloc(st->units[0].im.wpb * sizeof *c.buf)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	rc = t10_rib_ptrs(st, rib, walkcb, &c, err, errsz);
	free(c.buf);
	if (rc < 0 || c.failed)
		return -1;
	return 0;
}

/* --------------------------------------------------------------- files ---- */

struct readctx {
	t10_str *st;
	uint64_t *w;
	size_t maxw;
	size_t got;
	char *err;
	size_t errsz;
	int failed;
};

static int
readcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct readctx *c = ctx;
	unsigned wpb = c->st->units[0].im.wpb;
	size_t room;

	(void)at;
	(void)index;
	if (c->got >= c->maxw)
		return 1;
	room = c->maxw - c->got;
	if (room > (size_t)wpb)
		room = wpb;
	memcpy(c->w + c->got, w, room * sizeof *w);
	c->got += room;
	return c->got >= c->maxw;
}

int
t10_file_read(t10_str *st, t10_loc rib, uint64_t *w, size_t maxw, size_t *got, char *err,
	      size_t errsz)
{
	struct readctx c;
	t10_rib rb;

	if (t10_rib_read(st, rib, &rb, err, errsz) < 0)
		return -1;
	if (rb.siz < maxw)
		maxw = (size_t)rb.siz;

	memset(&c, 0, sizeof c);
	c.st = st;
	c.w = w;
	c.maxw = maxw;
	c.err = err;
	c.errsz = errsz;
	if (t10_file_walk(st, rib, readcb, &c, err, errsz) < 0)
		return -1;
	if (c.failed)
		return -1;
	if (c.got < maxw) {
		seterr(err, errsz, "file says it is %llu words but only %llu were reachable "
				   "through its retrieval pointers",
		       (unsigned long long)rb.siz, (unsigned long long)c.got);
		return -1;
	}
	*got = c.got;
	return 0;
}

/* --------------------------------------------------------- directories ---- */

int
t10_dir_read(t10_str *st, t10_loc dirrib, t10_dirent *out, size_t max, size_t *n, int *truncated,
	     char *err, size_t errsz)
{
	t10_rib rb;
	uint64_t *w = NULL;
	uint64_t whole;
	size_t got = 0, i, cnt = 0;
	int rc = -1;

	if (truncated)
		*truncated = 0;
	if (t10_rib_read(st, dirrib, &rb, err, errsz) < 0)
		return -1;
	/* A directory's length comes from its own RIB.  Reading the whole
	 * allocation instead reads stale words past the end and invents
	 * entries -- which is exactly what a first attempt at this did. */
	if (rb.siz == 0) {
		*n = 0;
		return 0;
	}
	whole = st->nblocks * st->units[0].im.wpb;
	if (rb.siz > whole) {
		seterr(err, errsz, "directory at unit %u block %llu claims %llu words, more than "
				   "a whole unit",
		       dirrib.unit, (unsigned long long)dirrib.blk, (unsigned long long)rb.siz);
		return -1;
	}
	if ((w = malloc((size_t)rb.siz * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory reading a %llu-word directory",
		       (unsigned long long)rb.siz);
		return -1;
	}
	if (t10_file_read(st, dirrib, w, (size_t)rb.siz, &got, err, errsz) < 0)
		goto out;

	for (i = 0; i + 1 < got; i += T10_DIR_ENTLEN) {
		t10_loc at;

		if (w[i + T10_DIR_NAM] == 0 && w[i + T10_DIR_EXT] == 0)
			continue;
		if (cnt == max) {
			if (truncated)
				*truncated = 1;
			break;
		}
		out[cnt].nam = w[i + T10_DIR_NAM];
		out[cnt].ext = w[i + T10_DIR_EXT];
		out[cnt].want = (unsigned)(T10_RH(w[i + T10_DIR_EXT]) / st->scu);
		/* An entry on a unit that was not supplied is recorded, not
		 * fatal: it only matters to somebody who asks for that file. */
		if (t10_cup_block(st, T10_RH(w[i + T10_DIR_EXT]), &at, err, errsz) == 0) {
			out[cnt].rib = at;
			out[cnt].resolved = 1;
		}
		else {
			memset(&out[cnt].rib, 0, sizeof out[cnt].rib);
			out[cnt].resolved = 0;
		}
		cnt++;
	}
	*n = cnt;
	rc = 0;
out:
	free(w);
	return rc;
}

#define T10_LOOKUP_MAX 8192

static int
dir_find(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, int matchext, t10_dirent *out,
	 char *err, size_t errsz)
{
	t10_dirent *ents;
	size_t n = 0, i;
	int trunc = 0, rc = -1;

	if ((ents = malloc(T10_LOOKUP_MAX * sizeof *ents)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	if (t10_dir_read(st, dirrib, ents, T10_LOOKUP_MAX, &n, &trunc, err, errsz) < 0)
		goto out;
	if (trunc) {
		/* Searching part of a directory and reporting "not found" is
		 * how a tool tells you a file is absent when it is present. */
		seterr(err, errsz, "directory has more than %d entries; refusing to search "
				   "only part of it",
		       T10_LOOKUP_MAX);
		goto out;
	}
	rc = 0;
	for (i = 0; i < n; i++)
		if (ents[i].nam == nam && (!matchext || T10_LH(ents[i].ext) == T10_LH(ext))) {
			if (!ents[i].resolved) {
				/*
				 * Found it, and its pointer did not resolve.
				 * Re-run the conversion rather than composing a
				 * message here: the reason may be a unit that
				 * was not supplied, or a pointer to the front of
				 * a unit, or one past its end, and only the
				 * conversion knows which.  Saying "no such file"
				 * would be a lie either way.
				 */
				t10_loc ignored;

				if (t10_cup_block(st, T10_RH(ents[i].ext), &ignored, err, errsz) == 0)
					seterr(err, errsz, "that entry did not resolve");
				rc = -1;
				goto out;
			}
			*out = ents[i];
			rc = 1;
			goto out;
		}
out:
	free(ents);
	return rc;
}

int
t10_dir_lookup(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, t10_dirent *out, char *err,
	       size_t errsz)
{
	return dir_find(st, dirrib, nam, ext, 1, out, err, errsz);
}

int
t10_dir_lookup_name(t10_str *st, t10_loc dirrib, uint64_t nam, t10_dirent *out, char *err,
		    size_t errsz)
{
	return dir_find(st, dirrib, nam, 0, 0, out, err, errsz);
}

/* ----------------------------------------------------------------- SAT ---- */

/*
 * The SAT is not read as an ordinary file, and reading it as one gets the wrong
 * answer -- the first thing this reader did was walk SAT.SYS's data blocks in
 * order and report zero free space, because the leading blocks of the RIB's own
 * cluster are filler.
 *
 * ONCMOD.MAC's mount code (NXTSIS -> MOVPTR -> NXTSAT) does this instead:
 *
 *   AOBJN T1,.+2      ;SKIP OVER 1ST. PTR. AS IT IS A "RIB"
 *   MOVPTR: ... LDB T2,STYCLP ;GET CLUSTER ADR.
 *           DPB T2,SPYCLA     ;STORE IN SPT TABLE FOR THIS UNIT
 *   NXTSAT: LDB T1,SPYCLA     ;GET CLUSTER ADR. OF THIS SAT BLOCK
 *           LDB T2,UNYBPC     ;GET # BLOCKS PER CLUSTER
 *           IMUL T2,T1        ;COMPUTE LOGICAL BLOCK # FOR THIS SAT
 *
 * That is: ONE SAT block per retrieval pointer, at the FIRST block of that
 * pointer's cluster, skipping the first data pointer because it covers the RIB.
 * The rest of each cluster is not part of the table.
 *
 * The monitor's loop is PER UNIT -- it walks each unit's own run of pointers and
 * reads HOMSPU blocks from it, tallying UNITAL per unit and STRTAL for the
 * structure.  So "skip the first" applies to the first pointer of each unit's
 * run, not just the first of the file.
 */
struct satctx {
	t10_str *st;
	uint64_t clusters; /* still to account for, on the current unit */
	uint64_t freeclu;  /* over the whole structure */
	uint64_t total;
	unsigned nsat;	/* SAT blocks read on the current unit */
	unsigned cur;	/* which unit that is */
	unsigned units; /* units counted */
	int started;
	char *err;
	size_t errsz;
	int failed;
};

static int
satcb(void *ctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq)
{
	struct satctx *c = ctx;
	t10_str *st = c->st;
	uint64_t *w;
	uint64_t i;
	t10_loc at;
	char err[T10_ERRSZ];

	(void)count;
	if (!c->started || unit != c->cur) { /* the start of a unit's run */
		if (c->started && c->clusters != 0) {
			seterr(c->err, c->errsz,
			       "SAT.SYS on unit %u covers %llu clusters short of the unit's %llu",
			       c->cur, (unsigned long long)c->clusters,
			       (unsigned long long)(st->nblocks / st->bpc));
			c->failed = 1;
			return 1;
		}
		c->cur = unit;
		c->started = 1;
		c->nsat = 0;
		c->clusters = st->units[unit].nblocks / st->bpc;
		c->total += c->clusters;
		c->units++;
		/* fall through: this pointer is this unit's first SAT block,
		 * unless it is the very first of the file -- see below */
	}
	/*
	 * Only the FIRST data pointer of the whole file covers a RIB, because
	 * SAT.SYS's RIB is on unit 0.  ONCMOD steps past it once, before the
	 * per-unit loop starts; inside that loop each unit's run is collected
	 * from its first pointer.  Skipping one per unit -- which this did
	 * briefly -- silently reads the wrong SAT block on every unit but the
	 * first, and still adds up, which is the kind of wrong that survives.
	 */
	if (seq == 0)
		return 0;
	if (c->clusters == 0 || c->nsat >= st->spu)
		return 0; /* this unit is done; keep going for the next */

	if (t10_clu_block(st, unit, cluster, &at, c->err, c->errsz) < 0) {
		c->failed = 1;
		return 1;
	}
	if ((w = malloc(st->units[0].im.wpb * sizeof *w)) == NULL) {
		c->failed = 1;
		return 1;
	}
	if (t10_str_read_block(st, at, w, err, sizeof err) < 0) {
		seterr(c->err, c->errsz, "SAT block on unit %u: %s", unit, err);
		c->failed = 1;
		free(w);
		return 1;
	}
	c->nsat++;
	/* One bit per cluster, DEC bit 0 first, and only the first wps words of
	 * the block are bits -- see t10fs.h. */
	for (i = 0; i < st->wps && c->clusters > 0; i++) {
		int b;

		for (b = 0; b < T10_WORD_BITS && c->clusters > 0; b++) {
			if (!((w[i] >> (T10_WORD_BITS - 1 - b)) & 1))
				c->freeclu++;
			c->clusters--;
		}
	}
	free(w);
	return 0;
}

int
t10_sat_count(t10_str *st, uint64_t *total, uint64_t *freeclu, unsigned *units, char *err,
	      size_t errsz)
{
	struct satctx c;
	t10_loc sat;

	if (st->wps == 0) {
		seterr(err, errsz, "the HOM block gives no SAT geometry (HOMSPU is 0)");
		return -1;
	}
	if (t10_sys_block(st, st->sat, &sat, err, errsz) < 0)
		return -1;

	memset(&c, 0, sizeof c);
	c.st = st;
	c.err = err;
	c.errsz = errsz;
	if (t10_rib_ptrs(st, sat, satcb, &c, err, errsz) < 0)
		return -1;
	if (c.failed)
		return -1;
	if (c.clusters != 0) {
		seterr(err, errsz, "SAT.SYS on unit %u covers %llu clusters short of the unit's "
				   "%llu (%u SAT blocks read of %llu)",
		       c.cur, (unsigned long long)c.clusters,
		       (unsigned long long)(st->nblocks / st->bpc), c.nsat,
		       (unsigned long long)st->spu);
		return -1;
	}
	*total = c.total;
	*freeclu = c.freeclu;
	if (units)
		*units = c.units;
	return 0;
}
