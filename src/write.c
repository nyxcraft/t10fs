/*
 * write.c -- see write.h.  The only code in this project that stores to a
 * block of a structure.
 *
 * It reads through structure.c, which is the reader and stays the reader: every
 * layout decision here is the one the reader already makes, so a file this
 * writes is a file that reader reads by construction.  What keeps that from
 * being circular is cmd_check.c, which shares neither.
 */

#define _POSIX_C_SOURCE 200809L

#include "write.h"
#include "t10fs.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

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

/* ---------------------------------------------------------- the checksum -- */

uint64_t
t10_wr_cksum(const t10_str *st, uint64_t word)
{
	uint64_t t2 = word & T10_WORD_MASK, t1 = 0, mask;
	int first = 1;

	if (st->ck_s == 0 || st->ck_s >= 36)
		return 0;
	mask = (UINT64_C(1) << st->ck_s) - 1;
	for (;;) {
		if (!first)
			t2 = (t2 + t1) & T10_WORD_MASK;
		first = 0;
		t1 = t2 & mask;
		t2 >>= st->ck_s;
		if (t2 == 0)
			return t1;
	}
}

/* ------------------------------------------------------------ the SAT ----- */

/*
 * One unit's allocation bitmap, expanded to a byte per cluster.  A pack's SAT
 * is a few tens of kilobytes at a byte per cluster -- 30,780 for the reference
 * RP06 -- so holding it whole is simpler than a read-modify-write per bit and
 * makes "allocate n clusters" an ordinary loop.
 */
struct sat {
	t10_str *st;
	unsigned unit;
	uint64_t nclu;
	uint8_t *bit;	/* 1 = in use */
	t10_loc *blk;	/* where each SAT block of this unit lives */
	uint8_t *dirty; /* per SAT block */
	unsigned n;	/* SAT blocks found for this unit */
};

struct satfind {
	struct sat *s;
	unsigned cur;
	uint64_t nsat;
	int failed;
};

/*
 * Collect this unit's SAT blocks, exactly the way t10_sat_count walks them:
 * one per retrieval pointer, at the first block of that pointer's cluster, and
 * the very first data pointer of the whole file is the RIB rather than a SAT
 * block.  Getting this wrong is not loud -- it reads a plausible block and the
 * free counts still add up -- which is why there is one rule and both readers
 * follow it.
 */
static int
satfind(void *ctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq)
{
	struct satfind *f = ctx;
	struct sat *s = f->s;
	t10_loc at;
	char err[T10_ERRSZ];

	(void)count;
	if (seq == 0)
		return 0; /* SAT.SYS's own RIB */
	if (unit != f->cur) {
		f->cur = unit;
		f->nsat = 0;
	}
	if (unit != s->unit || f->nsat >= s->st->spu) {
		f->nsat++;
		return 0;
	}
	if (t10_clu_block(s->st, unit, cluster, &at, err, sizeof err) < 0) {
		f->failed = 1;
		return 1;
	}
	s->blk[s->n++] = at;
	f->nsat++;
	return 0;
}

static void
sat_free(struct sat *s)
{
	free(s->bit);
	free(s->blk);
	free(s->dirty);
	memset(s, 0, sizeof *s);
}

static int
sat_load(t10_str *st, unsigned unit, struct sat *s, char *err, size_t errsz)
{
	struct satfind f;
	uint64_t *w = NULL;
	t10_loc satrib;
	unsigned k;
	int rc = -1;

	memset(s, 0, sizeof *s);
	s->st = st;
	s->unit = unit;
	s->nclu = st->units[unit].nblocks / st->bpc;
	if (st->spu == 0 || s->nclu == 0) {
		seterr(err, errsz, "the structure has no SAT to allocate from");
		return -1;
	}
	if ((s->bit = calloc((size_t)s->nclu, 1)) == NULL ||
	    (s->blk = calloc((size_t)st->spu, sizeof *s->blk)) == NULL ||
	    (s->dirty = calloc((size_t)st->spu, 1)) == NULL ||
	    (w = malloc(st->units[0].im.wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		goto out;
	}
	if (t10_sys_block(st, st->sat, &satrib, err, errsz) < 0)
		goto out;

	memset(&f, 0, sizeof f);
	f.s = s;
	f.cur = (unsigned)-1;
	if (t10_rib_ptrs(st, satrib, satfind, &f, err, errsz) < 0)
		goto out;
	if (f.failed)
		goto out;
	if (s->n == 0) {
		seterr(err, errsz, "no SAT blocks found for unit %u", unit);
		goto out;
	}

	for (k = 0; k < s->n; k++) {
		uint64_t i;

		if (t10_str_read_block(st, s->blk[k], w, err, errsz) < 0)
			goto out;
		/* cps clusters per SAT block, not wps*36 bits: the last few bits
		 * of the last word belong to no cluster, and reading them as the
		 * next block's would shift the whole map. */
		for (i = 0; i < st->cps && i < st->wps * T10_WORD_BITS; i++) {
			uint64_t c = (uint64_t)k * st->cps + i;

			if (c >= s->nclu)
				break;
			s->bit[c] = (w[i / T10_WORD_BITS] >>
				     (T10_WORD_BITS - 1 - (unsigned)(i % T10_WORD_BITS))) &
				    1;
		}
	}
	rc = 0;
out:
	free(w);
	if (rc < 0)
		sat_free(s);
	return rc;
}

static void
sat_set(struct sat *s, uint64_t clu, int used)
{
	unsigned k;

	if (clu >= s->nclu)
		return;
	s->bit[clu] = (uint8_t)(used != 0);
	k = (unsigned)(clu / s->st->cps);
	if (k < s->n)
		s->dirty[k] = 1;
}

static int
sat_flush(struct sat *s, char *err, size_t errsz)
{
	t10_str *st = s->st;
	uint64_t *w;
	unsigned k;
	int rc = -1;

	if ((w = malloc(st->units[0].im.wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	for (k = 0; k < s->n; k++) {
		uint64_t i;

		if (!s->dirty[k])
			continue;
		/* Read-modify-write: only the first wps words of a SAT block
		 * are bits, and whatever the monitor keeps in the rest is not
		 * this code's to invent. */
		if (t10_str_read_block(st, s->blk[k], w, err, errsz) < 0)
			goto out;
		for (i = 0; i < st->cps && i < st->wps * T10_WORD_BITS; i++) {
			uint64_t c = (uint64_t)k * st->cps + i;
			unsigned wi = (unsigned)(i / T10_WORD_BITS);
			unsigned bi = (unsigned)(i % T10_WORD_BITS);
			uint64_t m = UINT64_C(1) << (T10_WORD_BITS - 1 - bi);

			if (c >= s->nclu)
				break;
			if (s->bit[c])
				w[wi] |= m;
			else
				w[wi] &= ~m;
		}
		if (t10_image_write_block(&st->units[s->blk[k].unit].im, s->blk[k].blk, w, err,
					  errsz) < 0)
			goto out;
		s->dirty[k] = 0;
	}
	rc = 0;
out:
	free(w);
	return rc;
}

/*
 * Find a contiguous run of `n` free clusters whose FIRST BLOCK begins a super
 * cluster.  That constraint is not tidiness: a directory entry holds a
 * compressed file pointer, which is a super-cluster index, so a RIB anywhere
 * else cannot be named by one.  REFSTR.MAC says the same thing in its own words
 * -- "TAKE 1 BLOCK AT BEGINNING OF SUPER CLUSTER FOR 1ST RIB".
 *
 * First fit.  The monitor's allocator is cleverer and its cleverness is about
 * seek time on a spinning RP06, which is not a property of a file.
 */
static int
sat_alloc(struct sat *s, uint64_t n, uint64_t *start)
{
	t10_str *st = s->st;
	uint64_t c;

	for (c = 1; c + n <= s->nclu; c++) {
		uint64_t i;

		/* The condition stated as itself, rather than assuming a super
		 * cluster is a whole number of clusters: this cluster's first
		 * block must begin one.  c starts at 1 because cluster 0 is the
		 * front of the unit, which a CUP cannot name -- CFP2BK's
		 * `JUMPE T2,CPOPJ ;BLOCK 0 IS ILLEGAL`. */
		if ((c * st->bpc) % st->bsc != 0)
			continue;
		for (i = 0; i < n; i++)
			if (s->bit[c + i])
				break;
		if (i == n) {
			*start = c;
			return 0;
		}
	}
	return -1;
}

/*
 * The longest free run of at most `want` clusters, searching from `from`.
 * Unlike sat_alloc this takes what it can get rather than all or nothing, and
 * `aligned` is for the FIRST extent of a file only -- the one that carries the
 * RIB, which a compressed file pointer has to be able to name.
 *
 * Returns 0 with *start and *got set, or -1 if there is nothing free left.
 */
static int
sat_alloc_run(struct sat *s, uint64_t want, int aligned, uint64_t from, uint64_t *start,
	      uint64_t *got)
{
	t10_str *st = s->st;
	uint64_t c;

	for (c = from < 1 ? 1 : from; c < s->nclu; c++) {
		uint64_t n;

		if (s->bit[c])
			continue;
		if (aligned && (c * st->bpc) % st->bsc != 0)
			continue;
		for (n = 0; n < want && c + n < s->nclu && !s->bit[c + n]; n++)
			;
		*start = c;
		*got = n;
		return 0;
	}
	return -1;
}

/*
 * THE SATS OF EVERY UNIT A FILE TOUCHES.  A file may straddle units, so its
 * allocation is not one bitmap, and they are flushed together at the end rather
 * than as they fill: until the flush, nothing on the disk refers to any of it,
 * so a failure part-way leaves a structure that still checks clean.
 */
struct satset {
	t10_str *st;
	struct sat s[T10_MAXUNIT];
	int loaded[T10_MAXUNIT];
};

static struct sat *
satset_get(struct satset *ss, unsigned unit, char *err, size_t errsz)
{
	if (unit >= T10_MAXUNIT || unit >= ss->st->nunits) {
		seterr(err, errsz, "logical unit %u is not part of %s", unit, ss->st->strname);
		return NULL;
	}
	if (!ss->loaded[unit]) {
		if (sat_load(ss->st, unit, &ss->s[unit], err, errsz) < 0)
			return NULL;
		ss->loaded[unit] = 1;
	}
	return &ss->s[unit];
}

static int
satset_flush(struct satset *ss, char *err, size_t errsz)
{
	unsigned u;

	for (u = 0; u < T10_MAXUNIT; u++)
		if (ss->loaded[u] && sat_flush(&ss->s[u], err, errsz) < 0)
			return -1;
	return 0;
}

static void
satset_free(struct satset *ss)
{
	unsigned u;

	for (u = 0; u < T10_MAXUNIT; u++)
		if (ss->loaded[u])
			sat_free(&ss->s[u]);
	memset(ss, 0, sizeof *ss);
}

/* --------------------------------------------------------- date and time -- */

/*
 * TOPS-10's 15-bit date, CLOCK1.MAC's THSDA:
 *
 *      THSDA:: MOVE T1,LOCYER / SUBI T1,^D1964 / IMULI T1,^D12
 *              ADD  T1,LOCMON / IMULI T1,^D31  / ADD  T1,LOCDAY
 *              SUBI T1,^D32   / MOVEM T1,THSDAT
 *
 * -- so 1 January 1964 is day 0, and every month is 31 days long whether it is
 * or not, which is what makes the arithmetic reversible without a calendar.
 *
 * Checked against the artifact before being written: [1,2]1.FOR on the
 * reference pack carries 555313 in RIBEXT's right half, which decodes to
 * 25 June 2026 -- when that pack was built.
 */
static uint64_t
date15(const struct tm *tm)
{
	long y = tm->tm_year + 1900 - 1964;
	long v = ((y * 12 + (tm->tm_mon + 1)) * 31) + tm->tm_mday - 32;

	return v < 0 ? 0 : (uint64_t)v;
}

/*
 * The two words a file's date lives in, RIBSET's way:
 *
 *      HRR  T2,THSDAT       / MOVEM T2,RIBEXT(T4)     ;date into RIBEXT's RH
 *      LDB  T2,[POINT 3,THSDAT,23]                    ;its high three bits
 *      DPB  T2,[POINT 3,RIBEXT(T4),20]                ;...again, at bits 18-20
 *      MOVE T1,TIME / IDIV T1,TICMIN / LSH T1,^D12    ;minutes, shifted up
 *      LDB  T2,[POINT 12,THSDAT,35] / ADD T1,T2       ;plus the low twelve
 *      ADD  T1,CURPRT / MOVEM T1,RIBPRV(T4)           ;plus the access code
 *
 * The high three bits of the date really are stored twice -- once as part of
 * the 15-bit value in bits 21-35 and again in bits 18-20 -- and a real RIB has
 * them duplicated, so this does the same rather than tidying it up.
 */
static void
datewords(uint64_t *extrh, uint64_t *prv, uint64_t prot)
{
	time_t now = time(NULL);
	struct tm *tm = localtime(&now);
	uint64_t d, mins;

	if (tm == NULL) {
		*extrh = 0;
		*prv = prot << 27;
		return;
	}
	d = date15(tm);
	mins = (uint64_t)(tm->tm_hour * 60 + tm->tm_min);
	*extrh = (d & 077777) | ((d >> 12) << 15);
	/*
	 * COMMOD gives RIBPRV as 0-8 access, 9-12 mode, 13-23 creation time,
	 * 24-35 date -- so the time is ELEVEN bits, and `LSH T1,^D12` lands it
	 * at 13-23 only because a count of minutes never reaches 2048.  Masked
	 * to eleven here so that it cannot reach into the mode field even if
	 * something upstream hands over nonsense.  Mode is left zero, which is
	 * what RIBSET leaves it.
	 */
	*prv = ((prot & 0777) << 27) | ((mins & 03777) << 12) | (d & 07777);
}

/*
 * RIBTIM, the "creation date & time in new date format", which is the universal
 * date-time CLOCK1.MAC's SUDATE builds:
 *
 *      ...compute the day number...
 *      SUB   T3,[^D678957]     ;SUBTRACT NOV. 17 1858
 *      ...seconds of the day...
 *      HRLZS T1 / IDIVI T1,^D24*^D3600   ;CONVERT TO FRACT. OF DAY
 *      HRLZS T3 / ADD T3,T1              ;DAYS TO LH, PLUS THE FRACTION
 *      SUB   T3,GMTDIF                   ;CONVERT TO GMT
 *
 * -- days since 17 November 1858 in the left half, the fraction of the day in
 * the right, in GMT.  The Unix epoch is day 40587 of that count, which is the
 * whole of the conversion.
 *
 * Checked before being written, like the other date: the RIB TOPS-10 wrote for
 * its own copy of our file carries 167516520230, which decodes to 2026-08-10
 * 15:45 GMT -- the minute that interop run happened.
 */
static uint64_t
universal_time(time_t now)
{
	uint64_t days = (uint64_t)(now / 86400) + 40587;
	uint64_t secs = (uint64_t)(now % 86400);

	return ((days & 0777777) << 18) | ((secs << 18) / 86400);
}

/* ------------------------------------------------------------- the RIB ---- */

static uint64_t
putfield(uint64_t w, unsigned p, unsigned s, uint64_t v)
{
	uint64_t m = ((UINT64_C(1) << s) - 1) << p;

	return (w & ~m) | ((v << p) & m);
}

/*
 * A FILE'S ALLOCATION IS A LIST OF EXTENTS, not one run.  It used to be one:
 * `create` demanded a single contiguous run of clusters on a single unit and
 * refused otherwise, which meant a structure with plenty of free space but none
 * of it in one piece could not take a file at all, and a multi-unit structure
 * could be read but not filled.
 *
 * Extent 0 carries the primary RIB at its first block and is the only one that
 * has to begin a super cluster, because a directory entry names a RIB by a
 * compressed file pointer and a CUP is a super-cluster index.  The redundant RIB
 * is the last block of the last extent.
 *
 * THE LIMIT IS DERIVED, not chosen.  A RIB holds T10_RIB_NPTR pointer words --
 * 85 on a 128-word block, computed in t10fs.h rather than written down.  One goes
 * to the unit-change pointer every RIB opens with, and one more to each later
 * change of unit; extents are gathered unit by unit in order, so there can be at
 * most one change per unit after the first.  What is left is the extents.
 *
 * This was 32, which was a number picked to be safely small and which then
 * became the thing that refused files a RIB could perfectly well have described.
 *
 * MORE EXTENTS THAN THAT AND THE RIBS CHAIN.  The extents are partitioned into
 * SPANS, one per RIB: a span begins with its RIB, ends with that RIB's redundant
 * copy, and holds the data between -- which is the same shape a single-RIB file
 * has, repeated, and it is the shape FILIO's EXTRIB builds ("2 NON-DATA BLOCKS
 * PER RIB", in GETALC's own words).  Each RIB names the next in RIBXRA and says
 * in RIBFLR how many data blocks came before it.
 */
#define WR_PTRPERRIB (T10_RIB_NPTR - 1 - (T10_MAXUNIT - 1))
#define WR_MAXRIB 8 /* RIBs this will chain; beyond it, a clear refusal */
#define WR_MAXEXT (WR_MAXRIB * WR_PTRPERRIB)

struct extent {
	unsigned unit;
	uint64_t clu; /* first cluster */
	uint64_t n;   /* clusters */
};

struct ribinfo {
	uint64_t ppn, nam, ext, siz, alc, sts, ufd;
	unsigned unit;
	struct extent ex[WR_MAXEXT];
	unsigned nex;
	uint64_t cks[WR_MAXEXT]; /* each pointer's checksum */
	/* The chain.  Span s describes extents span[s] .. span[s+1]-1, and flr[s]
	 * is its RIBFLR: the data blocks of every span before it. */
	unsigned span[WR_MAXRIB + 1];
	unsigned nspan;
	uint64_t flr[WR_MAXRIB];
	/* A hand-aligned column; see .clang-format.  The directive below has to
	 * be EXACTLY `clang-format off` -- trailing text in the same comment is
	 * not recognised, and the fence silently does nothing. */
	/* clang-format off */
	uint64_t rib1;	 /* block of the primary RIB */
	uint64_t rib2;	 /* block of the redundant one */
	uint64_t extrh;	 /* RIBEXT's right half: the access date */
	uint64_t prv;	 /* RIBPRV: protection, time and date */
	uint64_t tim;	 /* RIBTIM: the same moment, universal date-time */
	uint64_t est;	 /* RIBEST: the length in blocks, which the monitor reads */
	uint64_t qta;	 /* RIBQTF/RIBQTO: a UFD's quotas, zero for anything else */
	uint64_t uni;	 /* RIBUNI: drive mask,,APR serial -- 0 unless -S was given */
	/* clang-format on */
};

static uint64_t span_blocks(const struct ribinfo *r, uint64_t bpc, unsigned s);
static int span_block(const struct ribinfo *r, uint64_t bpc, unsigned s, uint64_t j,
		      unsigned *unit, uint64_t *blk);
static uint64_t xra_for(const struct ribinfo *r, uint64_t bpc, unsigned next);

/*
 * Assemble a RIB.  The words that are set are the ones REFSTR.MAC's RIBSET sets
 * and a real RIB on the reference pack carries; everything else is left zero,
 * because inventing a value for a field whose meaning has not been established
 * is exactly what this project does not do.
 */
static void
build_rib(t10_str *st, const struct ribinfo *r, uint64_t *w, uint64_t self, unsigned s)
{
	unsigned wpb = st->units[0].im.wpb;
	unsigned i;
	uint64_t p;

	memset(w, 0, (size_t)wpb * sizeof *w);
	/* RIBFIR is an AOBJN pointer: -(pointers that fit),,(the word before the
	 * first).  Computed from t10fs.h rather than written as -85,,33, so the
	 * arithmetic has one definition. */
	w[T10_RIB_FIR] = ((uint64_t)((-(int64_t)T10_RIB_NPTR) & 0777777) << 18) |
			 (uint64_t)(T10_RIB_ACT + 1);
	w[T10_RIB_PPN] = r->ppn;
	w[T10_RIB_NAM] = r->nam;
	w[T10_RIB_EXT] = (T10_LH(r->ext) << 18) | r->extrh;
	w[T10_RIB_PRV] = r->prv;
	w[T10_RIB_SIZ] = r->siz;
	w[T10_RIB_ALC] = r->alc;
	w[T10_RIB_STS] = r->sts;
	w[T10_RIB_UFD] = r->ufd;
	w[T10_RIB_TIM] = r->tim;
	w[T10_RIB_UNI] = r->uni;
	/*
	 * RIBFLR and RIBXRA -- the chain.  RIBFLR is zero in a prime RIB
	 * ("BLOCK 0 STARTS PRIME RIB") and the data blocks of every earlier span
	 * in an extended one; FILIO's EXTRIB computes it as GETALC minus two, and
	 * GETALC has already taken off two per RIB written, which is what makes it
	 * a count of DATA blocks rather than of allocation.  RIBXRA names the next
	 * RIB and is zero in the last.
	 */
	w[T10_RIB_FLR] = r->flr[s];
	w[T10_RIB_XRA] = s + 1 < r->nspan ? xra_for(r, st->bpc, s + 1) : 0;
	/*
	 * RIBQTF and RIBQTO are "(UFD ONLY)" -- the logged-in and logged-out
	 * quotas, in total blocks, that this user may hold in this directory on
	 * this structure.  Every UFD on the reference pack carries
	 * 377777777777 in both and every SFD carries zero, which is the
	 * distinction the source draws too.
	 *
	 * Zero is not "no quota set".  It is a quota of no blocks.
	 */
	w[T10_RIB_QTF] = w[T10_RIB_QTO] = r->qta;
	/*
	 * RIBAUT is "PROJ-PROG # OF AUTHOR OF FILE, IE USER DOING CREATE OR
	 * SUPERSEDE.  (USUALLY THE SAME AS OWNER...)".  There is no logged-in
	 * user here, so the owner is the only defensible answer, and it is the
	 * usual one.
	 */
	w[T10_RIB_AUT] = r->ppn;
	/*
	 * DELIBERATELY LEFT ZERO, both of them:
	 *
	 * RIBUNI (RIBFT1) is "(PRIV'D) UNITS WHICH WROTE FILE", and its low
	 * fifteen bits are an APR SERIAL NUMBER -- the serial of the processor
	 * that wrote the file.  There is no processor here.  Inventing one puts
	 * a fact about hardware that does not exist into a file that claims to
	 * describe how it was made.
	 *
	 * RIBEST is NOT left zero any more, and the reason is worth keeping.
	 * It is "ESTIMATED LENGTH IN CORE & NR. OF BLOCKS" -- what the program
	 * doing the ENTER guessed before writing -- and this used to leave it
	 * zero on the grounds that nothing here guessed, the size being known.
	 * That was honest and it was wrong: the monitor READS it.  A program
	 * run off a structure this made stopped with
	 *
	 *   ?Stopcode IBZ, type=JOB   ... UUO is 076000,,000000
	 *
	 * which FILIO.MAC raises for "I/O to Block Zero", and the RIB of our
	 * INITIA.EXE differed from the monitor's own copy of the same file in
	 * exactly two words -- this one and the APR serial.  The monitor writes
	 * the file's length in BLOCKS: its INITIA.EXE, 6656 words, carries 64
	 * octal, which is 52, and 52 blocks is 6656 words exactly.
	 *
	 * Zero was a true statement that no estimate was made.  It was read as
	 * an estimate of nothing.
	 */
	w[T10_RIB_EST] = r->est;
	/*
	 * RIBUNI is still left zero, and still deliberately.  Its low fifteen
	 * bits are an APR SERIAL NUMBER -- the processor that wrote the file --
	 * and there is no processor here.
	 */
	/* RIBDEV is the unit's own name, as on every RIB of the reference pack. */
	t10_sixbit_pack_folded(st->units[r->unit].unitname, &w[T10_RIB_DEV]);
	/* An AOBJN pointer to the (empty) account string, as RIBSET writes it. */
	w[T10_RIB_ACT] = ((uint64_t)((-(int64_t)T10_ACTSTL) & 0777777) << 18) |
			 (uint64_t)T10_RIB_ACS;

	/*
	 * The pointer list opens with a unit-change pointer naming this file's
	 * unit -- count zero, RIPNUB set so the word is not mistaken for the end
	 * of the list.  Every RIB on the reference pack starts with one, and
	 * every later change of unit gets another: that is how a file straddles
	 * units, and it is the same word the reader already decodes.
	 */
	{
		unsigned k, cur = r->ex[r->span[s]].unit;

		i = T10_RIB_ACT + 1;
		w[i++] = T10_RIP_NUB | (uint64_t)cur;
		for (k = r->span[s]; k < r->span[s + 1]; k++) {
			if (r->ex[k].unit != cur) {
				cur = r->ex[k].unit;
				w[i++] = T10_RIP_NUB | cur;
			}
			p = 0;
			p = putfield(p, st->cnt_p, st->cnt_s, r->ex[k].n);
			p = putfield(p, st->cl_p, st->cl_s, r->ex[k].clu);
			p = putfield(p, st->ck_p, st->ck_s, r->cks[k]);
			w[i++] = p;
		}
	}

	w[T10_BLK_COD] = T10_CODRIB;
	w[T10_BLK_SLF] = self;
}

/* ---------------------------------------------------------- directories --- */

struct slot {
	t10_loc at;   /* the block holding the entry */
	unsigned off; /* word within it */
	int found;
};

struct dirscan {
	t10_str *st;
	uint64_t left;	 /* words of the directory still to look at */
	uint64_t size;	 /* ...and how many there were to begin with */
	uint64_t wantn;	 /* a name to look for, or 0 */
	uint64_t wante;	 /* ...and its extension */
	struct slot hit; /* where that name is */
	struct slot fre; /* the first empty pair */
	unsigned wpb;
};

static int
dircb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct dirscan *d = ctx;
	unsigned i, take;

	(void)index;
	if (d->left == 0)
		return 1;
	take = d->left < d->wpb ? (unsigned)d->left : d->wpb;
	for (i = 0; i + 1 < take; i += 2) {
		if (w[i] == 0 && w[i + 1] == 0) {
			if (!d->fre.found) {
				d->fre.at = at;
				d->fre.off = i;
				d->fre.found = 1;
			}
			continue;
		}
		if (d->wantn && w[i] == d->wantn && T10_LH(w[i + 1]) == T10_LH(d->wante) &&
		    !d->hit.found) {
			d->hit.at = at;
			d->hit.off = i;
			d->hit.found = 1;
		}
	}
	d->left -= take;
	return d->left == 0;
}

static int
dir_scan(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, struct dirscan *d, char *err,
	 size_t errsz)
{
	t10_rib rb;

	if (t10_rib_read(st, dirrib, &rb, err, errsz) < 0)
		return -1;
	memset(d, 0, sizeof *d);
	d->st = st;
	d->left = rb.siz;
	d->size = rb.siz;
	d->wantn = nam;
	d->wante = ext;
	d->wpb = st->units[0].im.wpb;
	if (t10_file_walk(st, dirrib, dircb, d, err, errsz) < 0)
		return -1;
	return 0;
}

/*
 * Make a slot past the end of a directory, inside blocks it already owns.
 *
 * A UFD is written with slack -- an empty one on the reference pack has RIBSIZ
 * 0 and ten blocks -- and without this NO file could ever be put into an empty
 * directory, which is most of them.  This does not GROW a directory: it never
 * allocates, and refuses when the slack runs out.
 */
static int dir_extend(t10_str *st, t10_loc dirrib, struct slot *out, char *err, size_t errsz);

/* Store a word pair into a directory slot. */
static int
slot_write(t10_str *st, const struct slot *sl, uint64_t a, uint64_t b, char *err, size_t errsz)
{
	uint64_t *w;
	int rc = -1;

	if ((w = malloc(st->units[0].im.wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	if (t10_str_read_block(st, sl->at, w, err, errsz) < 0)
		goto out;
	w[sl->off] = a;
	w[sl->off + 1] = b;
	if (t10_image_write_block(&st->units[sl->at.unit].im, sl->at.blk, w, err, errsz) < 0)
		goto out;
	rc = 0;
out:
	free(w);
	return rc;
}

/* ------------------------------------------------------------------ put --- */

struct freeing {
	struct satset *ss;
	char *err;
	size_t errsz;
	int failed;
};

/*
 * Free one pointer's clusters, on whatever unit the pointer names.  It used to
 * ignore any unit but the file's first, on the grounds that this writer never
 * allocated on another -- which stopped being true when it learned to straddle,
 * and would have leaked every cluster past the first unit change.
 */
static int
freecb(void *ctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq)
{
	struct freeing *f = ctx;
	struct sat *s = satset_get(f->ss, unit, f->err, f->errsz);
	uint64_t i;

	(void)seq;
	if (s == NULL) {
		f->failed = 1;
		return 1;
	}
	for (i = 0; i < count; i++)
		sat_set(s, cluster + i, 0);
	return 0;
}

/* The blocks a span covers, RIB and redundant copy included. */
static uint64_t
span_blocks(const struct ribinfo *r, uint64_t bpc, unsigned s)
{
	uint64_t n = 0;
	unsigned k;

	for (k = r->span[s]; k < r->span[s + 1]; k++)
		n += r->ex[k].n * bpc;
	return n;
}

/*
 * The j-th block of span s, counting from its RIB at j = 0 to its redundant copy
 * at j = span_blocks-1.  This is the only place that knows how extents lay out
 * into blocks; the data writer, the RIB placement and the checksums all ask.
 */
static int
span_block(const struct ribinfo *r, uint64_t bpc, unsigned s, uint64_t j, unsigned *unit,
	   uint64_t *blk)
{
	unsigned k;

	for (k = r->span[s]; k < r->span[s + 1]; k++) {
		uint64_t n = r->ex[k].n * bpc;

		if (j < n) {
			*unit = r->ex[k].unit;
			*blk = r->ex[k].clu * bpc + j;
			return 0;
		}
		j -= n;
	}
	return -1;
}

/*
 * RIBXRA, the address of the next RIB in the chain.  FILIO's EXTRIB builds it in
 * DEVRIB: bit 0 to say the RIB it sits in is extended, the RIB number, the
 * logical unit, and the CLUSTER address -- not a block number.
 */
static uint64_t
xra_for(const struct ribinfo *r, uint64_t bpc, unsigned next)
{
	unsigned unit;
	uint64_t blk;

	if (span_block(r, bpc, next, 0, &unit, &blk) < 0)
		return 0;
	return T10_XRA_EXT | (((uint64_t)next & ((UINT64_C(1) << T10_XRA_CNT_S) - 1)) << T10_XRA_CNT_P) |
	       ((uint64_t)unit << T10_XRA_UNIT_P) | (blk / bpc);
}

/*
 * The checksum each pointer carries: over the first word of the first block the
 * pointer covers THAT IS NOT ONE OF THE FILE'S OWN RIBS.  An extent that opens a
 * span begins with that span's RIB, and one that closes a span ends with the
 * copy, so both ends are skipped.
 *
 * Within span s, span-block j holds data block flr[s] + j - 1 -- which is why
 * RIBFLR is the cumulative data count and not the cumulative allocation.
 *
 * A block with no data in it -- past RIBSIZ, or a RIB -- gives the checksum of a
 * word of zero, which is zero, and that is REFSTR's CHECK0.
 */
static void
extent_cksums(t10_str *st, struct ribinfo *r, const uint64_t *data, uint64_t nwords, unsigned wpb)
{
	unsigned s, k;

	for (s = 0; s < r->nspan; s++) {
		uint64_t sb = span_blocks(r, st->bpc, s);
		uint64_t at = 0; /* this extent's first block within the span */

		for (k = r->span[s]; k < r->span[s + 1]; k++) {
			uint64_t j = at ? at : 1; /* skip the span's own RIB */
			uint64_t off;

			if (j + 1 > sb - 1) /* nothing left but the copy */
				r->cks[k] = t10_wr_cksum(st, 0);
			else {
				off = (r->flr[s] + j - 1) * wpb;
				r->cks[k] = t10_wr_cksum(st, off < nwords ? data[off] : 0);
			}
			at += r->ex[k].n * st->bpc;
		}
	}
}

/*
 * Gather `nclu` clusters into r->ex, first fit.  ONE CONTIGUOUS RUN ON ONE UNIT
 * IF THAT IS POSSIBLE: it is tried first and separately, because a file whose
 * blocks are together reads in one seek, it is what the monitor's own allocator
 * aims for, and it keeps this writer's layout what it has always been.  Only
 * when no unit can hold the file in one piece is it broken up, unit by unit.
 *
 * The FIRST extent has to begin a super cluster, because it carries the prime RIB
 * and a directory entry names a RIB by a compressed file pointer, which is a
 * super-cluster index.  The rest are free of that -- including the ones that
 * carry an EXTENDED RIB, because nothing names those by a CUP.
 */
static int
gather(t10_str *st, struct satset *ss, struct ribinfo *r, uint64_t nclu, char *err, size_t errsz)
{
	uint64_t left, start, i;
	unsigned u;

	r->nex = 0;
	for (u = 0; u < st->nunits; u++) {
		struct sat *sp = satset_get(ss, u, err, errsz);

		if (sp == NULL)
			return -1;
		if (sat_alloc(sp, nclu, &start) == 0) {
			r->ex[0].unit = u;
			r->ex[0].clu = start;
			r->ex[0].n = nclu;
			r->nex = 1;
			for (i = 0; i < nclu; i++)
				sat_set(sp, start + i, 1);
			return 0;
		}
	}

	left = nclu;
	for (u = 0; u < st->nunits && left > 0; u++) {
		struct sat *sp = satset_get(ss, u, err, errsz);
		uint64_t at = 0;

		if (sp == NULL)
			return -1;
		while (left > 0) {
			uint64_t got;

			if (sat_alloc_run(sp, left, r->nex == 0, at, &start, &got) < 0)
				break;
			if (got == 0) {
				at = start + 1;
				continue;
			}
			if (r->nex == WR_MAXEXT) {
				seterr(err, errsz,
				       "%s is too fragmented for this writer: %llu blocks would "
				       "need more than %d extents, which is more than the %d "
				       "RIBs it will chain can describe",
				       st->strname, (unsigned long long)(nclu * st->bpc),
				       WR_MAXEXT, WR_MAXRIB);
				return -1;
			}
			r->ex[r->nex].unit = u;
			r->ex[r->nex].clu = start;
			r->ex[r->nex].n = got;
			r->nex++;
			for (i = 0; i < got; i++)
				sat_set(sp, start + i, 1);
			left -= got;
			at = start + got;
		}
	}
	if (left > 0) {
		seterr(err, errsz, "%s has no room for %llu more block%s: %llu cluster%s short",
		       st->strname, (unsigned long long)(nclu * st->bpc),
		       nclu * st->bpc == 1 ? "" : "s", (unsigned long long)left,
		       left == 1 ? "" : "s");
		return -1;
	}
	return 0;
}

/* Give the gathered clusters back, in core only: nothing has been written. */
static void
release(struct satset *ss, struct ribinfo *r)
{
	unsigned k;

	for (k = 0; k < r->nex; k++) {
		struct sat *sp = ss->loaded[r->ex[k].unit] ? &ss->s[r->ex[k].unit] : NULL;
		uint64_t i;

		for (i = 0; sp != NULL && i < r->ex[k].n; i++)
			sat_set(sp, r->ex[k].clu + i, 0);
	}
	r->nex = 0;
}

/*
 * Cut the extents into spans, one per RIB, and fill in each span's RIBFLR.
 * `*want` comes back as the number of RIBs the pointers actually need, which the
 * caller compares with what it allocated for.
 *
 * A pointer word per extent, plus the unit-change pointer every RIB opens with,
 * plus one for each later change of unit inside the span.  And every span needs
 * at least three blocks -- its RIB, one of data, its copy -- so a span that ends
 * up shorter takes an extent back off the one before it.
 */
static int
partition(t10_str *st, struct ribinfo *r, unsigned *want, char *err, size_t errsz)
{
	unsigned k = 0, s = 0;

	r->span[0] = 0;
	while (k < r->nex && s < WR_MAXRIB) {
		unsigned words = 1, cur = r->ex[k].unit;

		while (k < r->nex) {
			unsigned need = 1 + (r->ex[k].unit != cur ? 1 : 0);

			if (words + need > T10_RIB_NPTR)
				break;
			words += need;
			cur = r->ex[k].unit;
			k++;
		}
		r->span[++s] = k;
		/* Three blocks minimum.  Take one extent back from the span
		 * before if this one came out too short to hold a RIB, a block
		 * of data and the copy. */
		while (s > 1 && span_blocks(r, st->bpc, s - 1) < 3 &&
		       r->span[s - 1] - r->span[s - 2] > 1) {
			r->span[s - 1]--;
		}
	}
	if (k < r->nex) {
		seterr(err, errsz,
		       "%u extents need more than the %d RIBs this will chain", r->nex,
		       WR_MAXRIB);
		return -1;
	}
	r->nspan = s;
	r->flr[0] = 0;
	for (s = 1; s < r->nspan; s++)
		r->flr[s] = r->flr[s - 1] + span_blocks(r, st->bpc, s - 1) - 2;
	*want = r->nspan;
	return 0;
}

/*
 * The one routine that makes a file, whether or not that file is a directory.
 * `sts` is what goes into RIBSTS, and `ribnam`/`ribext` are what the RIB calls
 * itself -- which for a UFD is NOT what the directory entry says, because a UFD
 * is named in the MFD by its PPN and calls itself by its PPN too, while its
 * extension is SIXBIT UFD.  Keeping those separate is the whole reason this
 * takes six name-ish arguments instead of two.
 */
static int
create(t10_str *st, t10_loc dirrib, uint64_t ppn, uint64_t nam, uint64_t ext, uint64_t ribnam,
       uint64_t ribext, uint64_t sts, uint64_t prot, const uint64_t *data, uint64_t nwords,
       uint64_t minblks, t10_loc *ribout, char *err, size_t errsz)
{
	unsigned wpb = st->units[0].im.wpb;
	uint64_t datablks = (nwords + wpb - 1) / wpb;
	uint64_t nclu;
	struct ribinfo r;
	struct dirscan d;
	struct satset ss;
	uint64_t *w = NULL;
	uint64_t cup;
	unsigned u, rib2u, nspan = 1;
	int rc = -1;

	/*
	 * A DIRECTORY MUST BE BORN WITH SOMEWHERE TO PUT AN ENTRY.  It has no
	 * words yet, so the data-block count above is zero, and on a structure
	 * whose cluster is one block that gives it exactly two blocks -- its two
	 * RIBs -- and no slack at all.  Every later entry comes out of that
	 * slack, so such a directory can never receive a file.
	 *
	 * On the reference pack this is invisible: a cluster there is ten
	 * blocks, so the two RIBs leave eight spare and everything works.  The
	 * suite's fixture has one block per cluster, which is what showed it.
	 *
	 * `mkfs` enforces the same floor when it lays down the skeleton UFDs;
	 * see MK_DIRMIN.  Both are needed: this one covers a directory made by
	 * `mkdir` on any structure, that one covers the seven made at creation.
	 */
	if (datablks < minblks)
		datablks = minblks;

	/* nclu is computed inside the convergence loop below, which runs at
	 * least once -- how many clusters this needs depends on how many RIBs
	 * the allocation turns out to want. */
	memset(&ss, 0, sizeof ss);
	ss.st = st;
	if (dir_scan(st, dirrib, nam, ext, &d, err, errsz) < 0)
		return -1;
	if (d.hit.found) {
		seterr(err, errsz, "that name is already in the directory");
		return -1;
	}
	/* No free slot inside RIBSIZ: take one from the directory's own slack. */
	if (!d.fre.found && dir_extend(st, dirrib, &d.fre, err, errsz) < 0)
		return -1;

	memset(&r, 0, sizeof r);

	/*
	 * ONE CONTIGUOUS RUN ON ONE UNIT IF THAT IS POSSIBLE.  It is tried first
	 * and separately, on purpose: a file whose blocks are together reads in
	 * one seek, it is what the monitor's own allocator aims for, and it keeps
	 * this writer's layout the layout it has always had.  Only when no unit
	 * can hold the file in one piece does it get broken up.
	 */
	/*
	 * A SPAN COSTS TWO BLOCKS, so how many blocks the file needs depends on
	 * how many RIBs it will take, which depends on how fragmented the free
	 * space turns out to be.  So: assume one RIB, allocate, see how many the
	 * pointers really need, and if it is more, give the clusters back and go
	 * round again with the larger figure.  It converges immediately in
	 * practice -- each extra RIB buys 77 more extents and costs 2 blocks.
	 */
	for (;;) {
		unsigned want;

		nclu = (datablks + 2 * nspan + st->bpc - 1) / st->bpc;
		if (gather(st, &ss, &r, nclu, err, errsz) < 0)
			goto out;
		if (partition(st, &r, &want, err, errsz) < 0)
			goto out;
		if (want <= nspan)
			break;
		release(&ss, &r);
		nspan = want;
	}

	if ((w = malloc((size_t)wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		goto out;
	}

	r.unit = r.ex[0].unit;
	r.rib1 = r.ex[0].clu * st->bpc; /* the RIB begins the first extent */
	r.alc = 0;
	for (u = 0; u < r.nex; u++)
		r.alc += r.ex[u].n * st->bpc; /* BLOCKS, every RIB included */
	/* rib2 is the PRIME RIB's copy: the last block of span 0. */
	if (span_block(&r, st->bpc, 0, span_blocks(&r, st->bpc, 0) - 1, &rib2u, &r.rib2) < 0)
		goto out; /* cannot happen: the span is the sum of its extents */
	r.ppn = ppn;
	r.nam = ribnam;
	r.ext = ribext;
	r.siz = nwords;
	r.sts = sts;
	r.ufd = dirrib.blk;
	extent_cksums(st, &r, data, nwords, wpb);
	/* The caller chose the protection; see t10fs.h for why a directory's
	 * nine bits are not the same kind of number as a file's. */
	datewords(&r.extrh, &r.prv, prot);
	/*
	 * The quotas, which only a UFD has.  A UFD is a directory whose RIBPPN
	 * is the MFD's -- [1,1] -- because that is where UFDs live; an SFD's
	 * RIBPPN is the UFD above it.  There is no other flag that separates
	 * the two, so this is the test the layout itself provides.
	 */
	if ((sts & T10_RIP_DIR) && ppn == ((UINT64_C(1) << 18) | 1))
		r.qta = T10_QTAINF;
	r.tim = universal_time(time(NULL));
	r.est = datablks;

	/*
	 * RIBUNI, and only if a serial was given.  The left half is one bit per
	 * PHYSICAL drive that wrote the file; this lights a bit per LOGICAL unit
	 * the extents landed on, which is the same thing on every structure this
	 * project has seen and is the only mapping available from the disk --
	 * the physical drive number lives in the monitor's UDB, not on the pack.
	 *
	 * Nothing is written at all without -S, because FILUUO zeroes the whole
	 * word when the serial disagrees with the running processor: a mask on
	 * its own would be discarded rather than partially believed.
	 */
	r.uni = 0;
	if (st->wr_apr) {
		unsigned k;

		r.uni = st->wr_apr & T10_UNI_APR;
		for (k = 0; k < r.nex; k++)
			r.uni |= T10_UNI_DRV(r.ex[k].unit);
	}

	/*
	 * Data first, so that a failure part-way leaves the SAT untouched and
	 * the blocks unreferenced rather than a directory entry pointing at
	 * something half-written.
	 *
	 * EVERY BLOCK BETWEEN THE TWO RIBS IS WRITTEN, not just the ones the
	 * data reaches.  Allocation is by cluster, so a file of one block on a
	 * ten-block-cluster pack owns eight blocks it never fills, and those
	 * blocks keep whatever was on the disk before.
	 *
	 * This reader cannot see that: it stops at RIBSIZ.  TOPS-10 does not.
	 * A directory made this way listed correctly under DIRECT and was then
	 * followed by a screen of
	 *
	 *   %WLDLKE RIB or directory read error file DSKB:[27,100]IV:=2*.FHA
	 *
	 * -- the monitor reading the stale blocks as directory entries, `IV:=2*`
	 * being SIXBIT out of some previous file's account string.  Only the
	 * monitor could find this, because only the monitor looks there.
	 */
	{
		uint64_t nwr = 0; /* data blocks written so far */
		unsigned s;

		for (s = 0; s < r.nspan; s++) {
			uint64_t sb = span_blocks(&r, st->bpc, s);
			uint64_t j;

			for (j = 1; j + 1 < sb; j++, nwr++) {
				uint64_t off = nwr * wpb, take = 0;
				unsigned bu;
				uint64_t bb;

				if (span_block(&r, st->bpc, s, j, &bu, &bb) < 0)
					goto out;
				if (off < nwords)
					take = nwords - off < wpb ? nwords - off : wpb;
				memset(w, 0, (size_t)wpb * sizeof *w);
				if (take)
					memcpy(w, data + off, (size_t)take * sizeof *w);
				if (t10_image_write_block(&st->units[bu].im, bb, w, err, errsz) < 0)
					goto out;
			}
		}

		/* Each RIB of the chain, and each one's redundant copy, which sits
		 * at the last block of its own span. */
		for (s = 0; s < r.nspan; s++) {
			uint64_t sb = span_blocks(&r, st->bpc, s);
			unsigned bu;
			uint64_t bb;

			if (span_block(&r, st->bpc, s, 0, &bu, &bb) < 0)
				goto out;
			build_rib(st, &r, w, bb, s);
			if (t10_image_write_block(&st->units[bu].im, bb, w, err, errsz) < 0)
				goto out;
			if (span_block(&r, st->bpc, s, sb - 1, &bu, &bb) < 0)
				goto out;
			build_rib(st, &r, w, bb, s);
			if (t10_image_write_block(&st->units[bu].im, bb, w, err, errsz) < 0)
				goto out;
		}
	}

	if (satset_flush(&ss, err, errsz) < 0)
		goto out;

	/* The entry last: until it exists the file does not, so every earlier
	 * failure leaves a structure that still checks clean. */
	cup = (uint64_t)r.unit * st->scu + r.rib1 / st->bsc;
	if (slot_write(st, &d.fre, nam, (T10_LH(ext) << 18) | cup, err, errsz) < 0)
		goto out;

	if (ribout) {
		ribout->unit = r.unit;
		ribout->blk = r.rib1;
	}
	rc = 0;
out:
	free(w);
	satset_free(&ss);
	return rc;
}

int
t10_wr_put(t10_str *st, t10_loc dirrib, uint64_t ppn, uint64_t nam, uint64_t ext, uint64_t prot,
	   const uint64_t *data, uint64_t nwords, t10_loc *ribout, char *err, size_t errsz)
{
	return create(st, dirrib, ppn, nam, ext, nam, ext, 0, prot, data, nwords, 0, ribout, err,
		      errsz);
}

/*
 * A directory is a FILE WITH RIPDIR SET, and an empty one is a file of no
 * words -- which is exactly what an empty UFD on the reference pack is: RIBSIZ
 * 0, and ten blocks, being one cluster holding two RIBs and eight blocks of
 * slack.  `create` produces that shape without being asked to, because a file
 * of no data still gets its cluster and its two RIBs.  Those eight blocks are
 * what dir_extend later hands out entry slots from, so a directory made here
 * can immediately receive files.
 */
int
t10_wr_mkdir(t10_str *st, t10_loc parentrib, uint64_t parentppn, uint64_t nam, uint64_t ext,
	     uint64_t ribnam, uint64_t ribext, uint64_t prot, t10_loc *ribout, char *err,
	     size_t errsz)
{
	/* RIPNCK -- RIPDIR and RIPABC together.  A directory's retrieval-pointer
	 * checksums go stale the first time the monitor writes an entry into it,
	 * and COMMOD.MAC names the pair for exactly that. */
	return create(st, parentrib, parentppn, nam, ext, ribnam, ribext, T10_RIP_NCK, prot, NULL,
		      0, 1, ribout, err, errsz);
}

void
t10_wr_set_apr(t10_str *st, uint64_t serial)
{
	st->wr_apr = serial & T10_UNI_APR;
}

int
t10_wr_reserve(t10_str *st, unsigned unit, uint64_t blk, uint64_t nblocks, char *err,
	       size_t errsz)
{
	struct sat s;
	uint64_t i;
	int rc = -1;

	if (unit >= st->nunits) {
		seterr(err, errsz, "logical unit %u is not part of %s", unit, st->strname);
		return -1;
	}
	if (sat_load(st, unit, &s, err, errsz) < 0)
		return -1;
	for (i = 0; i < nblocks; i++) {
		uint64_t c = (blk + i) / st->bpc;

		if (c >= s.nclu) {
			seterr(err, errsz, "block %llu is past the end of unit %u",
			       (unsigned long long)(blk + i), unit);
			goto out;
		}
		sat_set(&s, c, 1);
	}
	rc = sat_flush(&s, err, errsz);
out:
	sat_free(&s);
	return rc;
}

int
t10_wr_delete(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, char *err, size_t errsz)
{
	struct dirscan d;
	struct freeing f;
	struct satset ss;
	t10_dirent e;
	t10_rib rb;
	int rc = -1;

	memset(&ss, 0, sizeof ss);
	ss.st = st;

	if (dir_scan(st, dirrib, nam, ext, &d, err, errsz) < 0)
		return -1;
	if (!d.hit.found) {
		seterr(err, errsz, "no such file in that directory");
		return -1;
	}
	if (t10_dir_lookup(st, dirrib, nam, ext, &e, err, errsz) != 1) {
		seterr(err, errsz, "the directory entry does not resolve to a RIB");
		return -1;
	}
	if (t10_rib_read(st, e.rib, &rb, err, errsz) < 0)
		return -1;
	if (rb.isdir) {
		seterr(err, errsz, "that is a directory; this writer removes files only");
		return -1;
	}
	if (rb.sts & T10_RIP_NDL) {
		seterr(err, errsz, "RIBSTS has RIPNDL set: the file is marked as not deletable");
		return -1;
	}

	memset(&f, 0, sizeof f);
	f.ss = &ss;
	f.err = err;
	f.errsz = errsz;
	if (t10_rib_ptrs(st, e.rib, freecb, &f, err, errsz) < 0 || f.failed)
		goto out;

	/* The entry goes first here, for the same reason it goes last in put:
	 * whichever order, a failure must not leave a name pointing at space
	 * the SAT has already given away. */
	if (slot_write(st, &d.hit, 0, 0, err, errsz) < 0)
		goto out;
	if (satset_flush(&ss, err, errsz) < 0)
		goto out;
	rc = 0;
out:
	satset_free(&ss);
	return rc;
}

/* ---------------------------------------------------------------- rename -- */

/*
 * Collect every block of a file that is one of its RIBs -- the primary and the
 * redundant copy -- by the reader's own rule: CODRIB, and RIBNAM, RIBEXT and
 * RIBPPN all matching the file's.  Testing CODRIB alone is not enough; binary
 * data hits 777777 in word 126 often enough that one real file on the reference
 * pack had seven blocks that would have qualified.
 */
#define WR_MAXRIBCOPY 16

struct ribfind {
	t10_str *st;
	uint64_t nam, ext, ppn;
	t10_loc at[WR_MAXRIBCOPY];
	unsigned n;
	uint64_t *w;
	int failed;
};

static int
ribscan(void *ctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq)
{
	struct ribfind *f = ctx;
	uint64_t i;
	char err[T10_ERRSZ];

	(void)seq;
	for (i = 0; i < count * f->st->bpc; i++) {
		t10_loc at;

		if (t10_clu_block(f->st, unit, cluster, &at, err, sizeof err) < 0)
			return 1;
		at.blk += i;
		if (t10_str_read_block(f->st, at, f->w, err, sizeof err) < 0)
			continue;
		if (T10_RH(f->w[T10_BLK_COD]) != T10_CODRIB)
			continue;
		if (f->w[T10_RIB_NAM] != f->nam || f->w[T10_RIB_EXT] != f->ext ||
		    f->w[T10_RIB_PPN] != f->ppn)
			continue;
		if (f->n == WR_MAXRIBCOPY) {
			f->failed = 1;
			return 1;
		}
		f->at[f->n++] = at;
	}
	return 0;
}

int
t10_wr_rename(t10_str *st, t10_loc srcdir, uint64_t nam, uint64_t ext, t10_loc dstdir,
	      uint64_t dstppn, uint64_t newnam, uint64_t newext, char *err, size_t errsz)
{
	unsigned wpb = st->units[0].im.wpb;
	struct dirscan src, dst;
	struct ribfind f;
	t10_dirent e;
	t10_rib rb;
	uint64_t *w = NULL;
	uint64_t cup;
	unsigned i;
	int samedir = srcdir.unit == dstdir.unit && srcdir.blk == dstdir.blk;
	int rc = -1;

	if (dir_scan(st, srcdir, nam, ext, &src, err, errsz) < 0)
		return -1;
	if (!src.hit.found) {
		seterr(err, errsz, "no such file in that directory");
		return -1;
	}
	if (t10_dir_lookup(st, srcdir, nam, ext, &e, err, errsz) != 1) {
		seterr(err, errsz, "the directory entry does not resolve to a RIB");
		return -1;
	}
	if (t10_rib_read(st, e.rib, &rb, err, errsz) < 0)
		return -1;
	if (rb.isdir) {
		seterr(err, errsz, "that is a directory; this writer moves files only");
		return -1;
	}

	if (dir_scan(st, dstdir, newnam, newext, &dst, err, errsz) < 0)
		return -1;
	if (dst.hit.found) {
		seterr(err, errsz, "that name is already in the destination directory");
		return -1;
	}
	/*
	 * Within one directory the entry is REWRITTEN in place, so there is no
	 * moment when the file has two names or none.  Across directories there
	 * has to be one; see the ordering below.
	 */
	if (!samedir && !dst.fre.found && dir_extend(st, dstdir, &dst.fre, err, errsz) < 0)
		return -1;

	if ((w = malloc((size_t)wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	memset(&f, 0, sizeof f);
	f.st = st;
	f.nam = rb.nam;
	f.ext = rb.ext;
	f.ppn = rb.ppn;
	f.w = w;
	if (t10_rib_ptrs(st, e.rib, ribscan, &f, err, errsz) < 0)
		goto out;
	if (f.failed) {
		seterr(err, errsz, "more than %d blocks of that file look like its RIB",
		       WR_MAXRIBCOPY);
		goto out;
	}
	if (f.n == 0) {
		seterr(err, errsz, "the file's own RIB is not among the blocks it owns");
		goto out;
	}

	/*
	 * The RIBs first, then the new entry, then the old one.  There is no way
	 * to make this atomic, so the question is only which inconsistency a
	 * failure leaves behind, and the answer is: one a checker can NAME.
	 * Between the RIB update and the new entry, a directory entry disagrees
	 * with the RIB it points at -- `check` reports exactly that.  Doing it
	 * the other way round would leave a file with no entry at all, which is
	 * invisible to everything except a lost-block count.
	 */
	for (i = 0; i < f.n; i++) {
		if (t10_str_read_block(st, f.at[i], w, err, errsz) < 0)
			goto out;
		w[T10_RIB_NAM] = newnam;
		w[T10_RIB_EXT] = (T10_LH(newext) << 18) | T10_RH(w[T10_RIB_EXT]);
		w[T10_RIB_PPN] = dstppn;
		w[T10_RIB_UFD] = dstdir.blk;
		if (t10_image_write_block(&st->units[f.at[i].unit].im, f.at[i].blk, w, err,
					  errsz) < 0)
			goto out;
	}

	cup = (uint64_t)e.rib.unit * st->scu + e.rib.blk / st->bsc;
	if (samedir) {
		if (slot_write(st, &src.hit, newnam, (T10_LH(newext) << 18) | cup, err, errsz) < 0)
			goto out;
	}
	else {
		if (slot_write(st, &dst.fre, newnam, (T10_LH(newext) << 18) | cup, err, errsz) < 0)
			goto out;
		if (slot_write(st, &src.hit, 0, 0, err, errsz) < 0)
			goto out;
	}
	rc = 0;
out:
	free(w);
	return rc;
}

/* ------------------------------------------------------- growing into slack -- */

struct extctx {
	uint64_t want; /* the block index we need */
	uint64_t nblk; /* how many data blocks the directory has */
	t10_loc at;
	int found;
};

static int
extcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct extctx *c = ctx;

	(void)w;
	c->nblk = index + 1;
	if (index == c->want) {
		c->at = at;
		c->found = 1;
	}
	return 0; /* keep going: the total is wanted as well as the block */
}

/*
 * GROW A DIRECTORY BY ONE CLUSTER.
 *
 * A directory is created with slack -- two RIBs in a cluster leaves the blocks
 * between them for entries -- and `dir_extend` hands slots out of it.  When that
 * runs out this used to refuse, and refusing is what stopped a pack from taking
 * more than a few hundred files in a directory.
 *
 * ONE CLUSTER AT A TIME, CONTIGUOUS IF POSSIBLE.  The cluster after the last one
 * is tried first, so a directory that grows repeatedly stays one run and its
 * pointer count does not creep; only when that cluster is taken does this append
 * a second pointer.
 *
 * THE REDUNDANT RIB MOVES -- WHEN THERE IS ONE THERE TO MOVE.  This writer's
 * convention is that the copy sits at the END of the allocation, which is what
 * makes the slack contiguous in the first place, so growing normally means writing
 * a fresh copy at the new end and ZEROING the old one: left alone it still looks
 * like one of this file's RIBs, and `is_own_rib` would keep excluding its block
 * from the data the directory owns.  Zero is also what an unused entry slot has to
 * be.  But a directory laid out by the monitor or by `REFSTR` does NOT end in a
 * RIB, and zeroing its last block destroys entries -- so the move is conditional;
 * see where `move` is computed.
 *
 * THE ORDER OF WRITES IS THE SAFETY.  The SAT first (a cluster marked in use that
 * no file claims is wasted space and nothing worse), then the new copy, then the
 * old copy is zeroed, and the PRIMARY RIB LAST.  Until that last write the
 * directory is exactly as it was, one block of slack shorter; after it, both RIBs
 * agree.  There is no ordering here that leaves a directory a reader cannot walk.
 *
 * Refused rather than half-done: a directory whose RIB already chains (RIBXRA set)
 * and one with no room for another pointer.  Both name the reason.
 */
static int
dir_grow(t10_str *st, t10_loc dirrib, char *err, size_t errsz)
{
	unsigned wpb = st->units[0].im.wpb;
	uint64_t *w = NULL, *z = NULL, *t = NULL;
	struct sat sa;
	t10_loc at;
	int move;
	uint64_t first, nptr, i, p;
	uint64_t lastp = 0, lclu = 0, lcnt = 0, next, start = 0, got = 0;
	uint64_t oldend, newend, cntmax;
	unsigned lunit = dirrib.unit, cur;
	int contig = 0, loaded = 0, rc = -1;

	if ((w = malloc((size_t)wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	if (t10_str_read_block(st, dirrib, w, err, errsz) < 0)
		goto out;
	if (w[T10_RIB_XRA] != 0) {
		seterr(err, errsz, "the directory's RIB is chained, and this grows only a "
				   "directory described by one RIB");
		goto out;
	}

	/* Its last data pointer, and the unit that pointer is on. */
	first = T10_RH(w[T10_RIB_FIR]);
	nptr = T10_LH(w[T10_RIB_FIR]);
	nptr = nptr > 0377777 ? 01000000 - nptr : 0;
	if (first < 1 || nptr == 0 || first + nptr > wpb) {
		seterr(err, errsz, "the directory's RIBFIR does not describe a pointer list");
		goto out;
	}
	cur = dirrib.unit;
	for (i = first; i < first + nptr; i++) {
		uint64_t cnt;

		if (w[i] == 0)
			break;
		cnt = t10_getfield(w[i], st->cnt_p, st->cnt_s);
		if (cnt == 0) { /* a unit change, not data */
			cur = (unsigned)(w[i] & 077);
			continue;
		}
		lastp = i;
		lclu = t10_getfield(w[i], st->cl_p, st->cl_s);
		lcnt = cnt;
		lunit = cur;
	}
	if (lastp == 0) {
		seterr(err, errsz, "the directory has no data pointer to grow");
		goto out;
	}
	if (lunit >= st->nunits) {
		seterr(err, errsz, "the directory's last pointer is on unit %u, which was not "
				   "supplied",
		       lunit);
		goto out;
	}

	if (sat_load(st, lunit, &sa, err, errsz) < 0)
		goto out;
	loaded = 1;

	oldend = (lclu + lcnt) * st->bpc - 1;
	next = lclu + lcnt;
	/* A COUNT THAT WOULD NOT FIT IS NOT AN EXTENSION.  The cluster count is a
	 * field of `cnt_s` bits -- twelve on every structure seen -- and `putfield`
	 * masks, so a count one past the field's width would come back as ZERO,
	 * which reads as a unit-change pointer and loses the extent.  A directory
	 * that ran a contiguous run right to the field's limit gets a new pointer
	 * instead. */
	cntmax = (st->cnt_s > 0 && st->cnt_s < 64) ? (UINT64_C(1) << st->cnt_s) - 1 : 0;
	if (lcnt < cntmax && next < sa.nclu && !sa.bit[next]) {
		contig = 1;
		start = next;
	}
	else if (lastp + 1 >= first + nptr) {
		seterr(err, errsz, "the directory's RIB has no room for another retrieval "
				   "pointer, and the cluster after its last is taken");
		goto out;
	}
	/* NEAR THE DIRECTORY FIRST, then anywhere.  A directory's blocks being
	 * close together is what the monitor's own allocator aims for, and scanning
	 * from cluster 1 would put every growth at the front of the pack however far
	 * that is from the rest of the directory. */
	else if ((sat_alloc_run(&sa, 1, 0, next, &start, &got) < 0 || got == 0) &&
		 (sat_alloc_run(&sa, 1, 0, 1, &start, &got) < 0 || got == 0)) {
		seterr(err, errsz, "no free cluster on unit %u to grow the directory into",
		       lunit);
		goto out;
	}
	sat_set(&sa, start, 1);
	newend = (start + 1) * st->bpc - 1;

	if (contig) {
		/* Same cluster address, one more cluster: the checksum covers the
		 * first data word this pointer already covered, so it stands. */
		p = putfield(w[lastp], st->cnt_p, st->cnt_s, lcnt + 1);
		w[lastp] = p;
	}
	else {
		p = 0;
		p = putfield(p, st->cnt_p, st->cnt_s, 1);
		p = putfield(p, st->cl_p, st->cl_s, start);
		/* The new cluster is zeroed, so the word this covers is zero.  A
		 * directory carries RIPNCK anyway -- its pointer checksums go stale
		 * the first time the monitor writes an entry. */
		p = putfield(p, st->ck_p, st->ck_s, t10_wr_cksum(st, 0));
		w[lastp + 1] = p;
	}
	w[T10_RIB_ALC] += st->bpc;

	if (sat_flush(&sa, err, errsz) < 0)
		goto out;

	/*
	 * IS THE LAST BLOCK THE REDUNDANT RIB?  This writer puts the copy at the
	 * end of the allocation, which is what makes the slack between the two
	 * RIBs contiguous, so growing normally means moving it.  But a directory
	 * this writer did not lay out need not end in a RIB -- its last block may
	 * hold entries, and one did: zeroing it unconditionally destroyed them.
	 * So the copy is moved only when there is one there to move, and never
	 * when the block is the PRIMARY (a degenerate directory whose RIB is its
	 * own last block would otherwise erase itself).  Everywhere else the new
	 * cluster is simply more directory and nothing is overwritten.
	 */
	if ((z = calloc(wpb, sizeof *z)) == NULL || (t = malloc((size_t)wpb * sizeof *t)) == NULL) {
		seterr(err, errsz, "out of memory");
		goto out;
	}
	at.unit = lunit;
	at.blk = oldend;
	move = !(lunit == dirrib.unit && oldend == dirrib.blk) &&
	       t10_str_read_block(st, at, t, NULL, 0) == 0 &&
	       T10_RH(t[T10_BLK_COD]) == T10_CODRIB && t[T10_RIB_NAM] == w[T10_RIB_NAM] &&
	       t[T10_RIB_EXT] == w[T10_RIB_EXT] && t[T10_RIB_PPN] == w[T10_RIB_PPN];

	/*
	 * THE NEW CLUSTER IS ZEROED BEFORE ANYTHING CLAIMS IT.  Two reasons, and
	 * either alone would be enough: an unused entry slot has to be zero, and
	 * a recycled block that happened to still look like this directory's own
	 * RIB would be skipped by the walk as one of its RIBs -- shifting the
	 * word offset of every entry past it.  Nothing points here yet, so a
	 * failure mid-way costs a cluster and breaks nothing.
	 */
	for (i = start * st->bpc; i < (start + 1) * st->bpc; i++)
		if (t10_image_write_block(&st->units[lunit].im, i, z, err, errsz) < 0)
			goto out;

	/* The copy at the new end, then the old copy erased, then the primary. */
	if (move) {
		w[T10_BLK_SLF] = newend;
		if (t10_image_write_block(&st->units[lunit].im, newend, w, err, errsz) < 0)
			goto out;
		if (t10_image_write_block(&st->units[lunit].im, oldend, z, err, errsz) < 0)
			goto out;
	}
	w[T10_BLK_SLF] = dirrib.blk;
	if (t10_image_write_block(&st->units[dirrib.unit].im, dirrib.blk, w, err, errsz) < 0)
		goto out;
	rc = 0;
out:
	if (loaded)
		sat_free(&sa);
	free(t);
	free(z);
	free(w);
	return rc;
}

static int
dir_extend(t10_str *st, t10_loc dirrib, struct slot *out, char *err, size_t errsz)
{
	unsigned wpb = st->units[0].im.wpb;
	struct extctx c;
	struct ribfind f;
	uint64_t *w;
	t10_rib rb;
	uint64_t newsiz;
	unsigned i;
	int rc = -1;

	if (t10_rib_read(st, dirrib, &rb, err, errsz) < 0)
		return -1;
	memset(&c, 0, sizeof c);
	c.want = rb.siz / wpb;
	if (t10_file_walk(st, dirrib, extcb, &c, err, errsz) < 0)
		return -1;
	newsiz = (rb.siz / wpb + 1) * wpb;
	if (!c.found || newsiz > c.nblk * wpb) {
		/*
		 * Out of slack.  Take another cluster and look again -- and look
		 * with a fresh walk rather than assuming where the new block
		 * landed, because growing moves the redundant RIB and the block
		 * it vacated becomes directory data.
		 */
		if (dir_grow(st, dirrib, err, errsz) < 0)
			return -1;
		if (t10_rib_read(st, dirrib, &rb, err, errsz) < 0)
			return -1;
		memset(&c, 0, sizeof c);
		c.want = rb.siz / wpb;
		if (t10_file_walk(st, dirrib, extcb, &c, err, errsz) < 0)
			return -1;
		newsiz = (rb.siz / wpb + 1) * wpb;
		if (!c.found || newsiz > c.nblk * wpb) {
			seterr(err, errsz,
			       "the directory is %llu words long and grew to %llu blocks, "
			       "which still leaves no room for an entry",
			       (unsigned long long)rb.siz, (unsigned long long)c.nblk);
			return -1;
		}
	}

	if ((w = malloc((size_t)wpb * sizeof *w)) == NULL) {
		seterr(err, errsz, "out of memory");
		return -1;
	}
	/*
	 * RIBSIZ moves in BOTH RIBs, for the reason a rename does: the redundant
	 * copy is recognised by matching the primary, and a reader that finds
	 * them disagreeing has two different answers to how long the directory
	 * is.  Which one it uses depends on which RIB it read.
	 *
	 * AND IT MOVES TO A BLOCK BOUNDARY, which is what the monitor does.  Every
	 * directory on all three sample packs -- 48 UFDs and 273 SFDs, two monitor
	 * versions -- has a RIBSIZ that is a whole number of blocks, and the
	 * monitor rounded one of THIS writer's directories up when it added an
	 * entry of its own.  Two words per entry was legal and read correctly on
	 * both sides; a whole block is what DEC writes.  The slots between are
	 * zero, which is what an unused slot is, so the next 63 entries come out
	 * of this block without RIBSIZ moving again.
	 */
	memset(&f, 0, sizeof f);
	f.st = st;
	f.nam = rb.nam;
	f.ext = rb.ext;
	f.ppn = rb.ppn;
	f.w = w;
	if (t10_rib_ptrs(st, dirrib, ribscan, &f, err, errsz) < 0)
		goto out;
	if (f.n == 0) {
		seterr(err, errsz, "the directory's own RIB is not among the blocks it owns");
		goto out;
	}
	for (i = 0; i < f.n; i++) {
		if (t10_str_read_block(st, f.at[i], w, err, errsz) < 0)
			goto out;
		w[T10_RIB_SIZ] = newsiz;
		if (t10_image_write_block(&st->units[f.at[i].unit].im, f.at[i].blk, w, err,
					  errsz) < 0)
			goto out;
	}

	/*
	 * EVERYTHING THE NEW RIBSIZ EXPOSES IS ZEROED, not just the two words of
	 * the slot.  Moving RIBSIZ to the end of the block brings the whole rest
	 * of that block into range as entry slots, and whatever was in those
	 * words -- a freed file's data, in a recycled cluster -- would be read as
	 * entries nobody wrote.  Zero is what an unused slot is.
	 */
	if (t10_str_read_block(st, c.at, w, err, errsz) < 0)
		goto out;
	for (i = (unsigned)(rb.siz % wpb); i < wpb; i++)
		w[i] = 0;
	if (t10_image_write_block(&st->units[c.at.unit].im, c.at.blk, w, err, errsz) < 0)
		goto out;

	out->at = c.at;
	out->off = (unsigned)(rb.siz % wpb);
	out->found = 1;
	rc = 0;
out:
	free(w);
	return rc;
}
