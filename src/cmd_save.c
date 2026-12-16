/*
 * cmd_save.c -- `t10fs save`, writing a DEC BACKUP save set.
 *
 *   t10fs save [-p packing] [-P tape packing] [-u unit]... \
 *              image tape.tap [p,pn]NAME.EXT...
 *
 * The inverse of `t10fs saveset`: files off a TOPS-10 structure, onto a SIMH
 * `.tap` image, in the format BACKUP reads.  Everything it knows about that
 * format is in `backup.h`, which is the transcription of BACKUP's own
 * specification, and there is exactly one of those -- so the reader and the
 * writer cannot drift apart about what a record is.
 *
 * NOT A MUTATION PATH.  The one-writer rule in docs/design.md is about
 * mutating a STRUCTURE, and nothing here does: the structure is opened
 * read-only and the output is a new host file.  write.c is uninvolved and
 * should stay so.
 *
 * WHERE THIS FOLLOWS THE ARTIFACT RATHER THAN THE PROSE.  BACKRS.MAC says the
 * project and programmer halves of a directory sub-block are "SEPARATED BY AN
 * UNDERLINE CHARACTER".  The tape BACKUP itself wrote separates them with a
 * COMMA, and BACKUP's own listing code writes a comma.  A tape is written here
 * to be read by that program, so it gets a comma -- and this comment, because
 * a reader of this file will otherwise find the header and the code disagreeing
 * and assume the code is the mistake.
 *
 * CHECKSUMS ARE COMPUTED.  The sample tape sets GF$NCH on every record, which
 * is the format saying "there is nothing to check"; that is a legitimate thing
 * to write and a poor thing to write when you have just implemented CHKSUM.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "fsutil.h"
#include "util.h"
#include "image.h"
#include "structure.h"
#include "backup.h"
#include "t10pack.h"
#include "t10text.h"
#include "t10fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

struct sv {
	const t10_pack *pk; /* the TAPE's packing */
	FILE *fp;
	uint64_t *w;  /* one record: BK_RECLEN words */
	uint8_t *buf; /* ...packed */
	uint64_t seq;
	unsigned long files;
};

/* ---------------------------------------------------------- the container -- */

static int
put4(FILE *fp, uint32_t v)
{
	uint8_t b[4];

	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
	return fwrite(b, 1, 4, fp) == 4 ? 0 : -1;
}

/*
 * Finish a record and write it: checksum it with the stored word zero, pack it,
 * and wrap it in the .tap length-on-both-sides framing.
 */
static int
emit(struct sv *s)
{
	size_t nb = t10_pack_bytes(s->pk, BK_RECLEN);

	s->w[BK_G_SEQ] = s->seq++;
	s->w[BK_G_RTNM] = 1;
	s->w[BK_G_CHK] = 0;
	s->w[BK_G_CHK] = bk_checksum(s->w, BK_RECLEN);
	t10_put_words(s->pk, s->buf, s->w, BK_RECLEN);
	if (put4(s->fp, (uint32_t)nb) < 0 || fwrite(s->buf, 1, nb, s->fp) != nb ||
	    put4(s->fp, (uint32_t)nb) < 0) {
		fprintf(stderr, "t10fs save: write failed: %s\n", strerror(errno));
		return -1;
	}
	return 0;
}

static void
begin(struct sv *s, uint64_t type, uint64_t flag)
{
	memset(s->w, 0, (size_t)BK_RECLEN * sizeof *s->w);
	s->w[BK_G_TYPE] = type;
	s->w[BK_G_FLAG] = flag;
}

/* ------------------------------------------------------------- the names -- */

/* An ASCIZ string into words, five 7-bit characters each.  Returns the words. */
static unsigned
put_asciz(uint64_t *w, const char *s)
{
	unsigned n = 0, k = 0;

	w[0] = 0;
	for (; *s; s++) {
		w[n] |= ((uint64_t)(*s & 0177)) << (29 - 7 * k);
		if (++k == T10_ASCII7_CHARS) {
			k = 0;
			w[++n] = 0;
		}
	}
	/* "TERMINATED BY AT LEAST ONE NULL": a string that exactly fills its
	 * last word needs another word for the terminator, or the reader runs
	 * into whatever follows. */
	return n + 1;
}

/* One O$NAME sub-block.  Returns the words written. */
static unsigned
sub(uint64_t *w, unsigned type, const char *s)
{
	unsigned n = put_asciz(w + 1, s);

	w[0] = ((uint64_t)type << 18) | (n + 1);
	return n + 1;
}

/*
 * The overhead area for a file: O$NAME then O$FILE, exactly as the sample tape
 * lays them out.  Returns the total words, which is G$LND.
 */
static unsigned
overhead(uint64_t *a, uint64_t ppn, const char *nam, const char *ext, uint64_t words,
	 uint64_t blocks, uint64_t prv)
{
	char dir[32];
	unsigned n = 1, i;
	uint64_t mode;

	snprintf(dir, sizeof dir, "%llo,%llo", (unsigned long long)T10_LH(ppn),
		 (unsigned long long)T10_RH(ppn));
	n += sub(a + n, BK_N_DEV, "DSK");
	n += sub(a + n, BK_N_DIR, dir);
	n += sub(a + n, BK_N_NAME, nam);
	if (ext[0])
		n += sub(a + n, BK_N_EXT, ext);
	a[0] = ((uint64_t)BK_O_NAME << 18) | n;

	/*
	 * O$FILE: 30 attribute words plus a control word, which is the 31 the
	 * tape BACKUP wrote carries.
	 *
	 * A$FHLN IS LEFT ZERO, DELIBERATELY, AND IT IS THE ONE FIELD HERE WORTH
	 * ARGUING ABOUT.  On a restore, BACKRS.MAC does
	 *
	 *      MOVE  T1,A$FHLN(P1)     ;GET LENGTH OF HEADER
	 *      CAIGE T1,LN$AFH         ;IS THIS TAPE THE OLD FORMAT?
	 *      JRST  RSTRI1            ;YES.  SKIP THE FILE ATTRIBUTE INFO
	 *
	 * with LN$AFH == 36 octal, 30.  So a value of 30 or more means "this is
	 * a new-format tape, read the extended attributes" -- and a new-format
	 * O$FILE in that same source is 200 OCTAL words, not 31.  Writing the
	 * true header length into a 31-word block therefore invites BACKUP to
	 * read attributes out of a block that does not have them.
	 *
	 * Zero takes the old-format path, which skips them.  That is what the
	 * sample tape does, and the sample tape is the one artifact known to be
	 * restorable by this exact BACKUP.  Following the tape rather than the
	 * arithmetic is the whole of the reasoning.
	 */
	i = n;
	/*
	 * THIRTY-ONE WORDS DECLARED, AND WHAT IS ACTUALLY IN THEM.
	 *
	 * A$ALLS IS IN WORDS, not blocks, and that was measured rather than
	 * reasoned: on the sample tape a 548-word file carries 1044 octal in
	 * BOTH A$LENG and A$ALLS.  This wrote the RIB's block count -- 10 for a
	 * 162-word file -- and BACKUP's PRINT then reported sizes of 0 and
	 * 137588716 and its RESTORE created files of the wrong length.
	 *
	 * Still not written, and each one is visible in BACKUP's output:
	 * A$PROT (protection prints as <000>), A$WRIT and A$CRET (dates print
	 * as garbage), A$MODE, A$FLGS, A$VERS.  Filling them needs values this
	 * has no honest source for yet -- the RIB has a protection and a
	 * creation date, so those two are the reachable ones.
	 */
	a[i] = ((uint64_t)BK_O_FILE << 18) | 31;
	a[i + 1 + BK_A_FHLN] = 0;
	/*
	 * BACKUP's own writer, field for field; see BK_IOASL.  The mode decides
	 * the other two, so it has to come first.
	 */
	mode = T10_PRV_MOD(prv);
	a[i + 1 + BK_A_MODE] = mode;
	a[i + 1 + BK_A_BSIZ] = mode > BK_IOASL ? 36 : 7;
	/* A$LENG is in BYTES: five to the word in an ASCII mode, words otherwise.
	 * Bit 0 cleared, as `TLZ T2,(1B0)` does. */
	a[i + 1 + BK_A_LENG] = (mode > BK_IOASL ? words : words * 5) & ~(UINT64_C(1) << 35);
	/* A$ALLS is the ALLOCATION in words -- blocks times words per block --
	 * and not the file's length.  This wrote the block count, then the
	 * length; both were wrong. */
	a[i + 1 + BK_A_ALLS] = blocks * T10_WORDS_PER_BLOCK;
	a[i + 1 + BK_A_PROT] = (prv >> 27) & 0777;
	return n + 31;
}

/* ------------------------------------------------------------- the files -- */

struct rdctx {
	uint64_t *w;
	uint64_t left, got;
	unsigned wpb;
};

static int
rdcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct rdctx *c = ctx;
	unsigned take;

	(void)at;
	(void)index;
	if (c->left == 0)
		return 1;
	take = c->left < c->wpb ? (unsigned)c->left : c->wpb;
	memcpy(c->w + c->got, w, (size_t)take * sizeof *w);
	c->got += take;
	c->left -= take;
	return c->left == 0;
}

static int
save_one(struct sv *s, t10_str *st, t10_loc dirrib, const struct fs_dirspec *d, uint64_t nam,
	 uint64_t ext, const char *spec)
{
	char nm[T10_SIXBIT_CHARS + 1], ex[4];
	char err[T10_ERRSZ];
	struct rdctx rc;
	t10_dirent e;
	t10_rib rb;
	uint64_t *data = NULL;
	uint64_t off = 0;
	int first = 1, ok = -1;

	if (t10_dir_lookup(st, dirrib, nam, ext, &e, err, sizeof err) != 1) {
		fprintf(stderr, "t10fs save: %s: no such file in that directory\n", spec);
		return -1;
	}
	if (t10_rib_read(st, e.rib, &rb, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs save: %s: %s\n", spec, err);
		return -1;
	}
	if (rb.isdir) {
		fprintf(stderr, "t10fs save: %s is a directory; this saves files\n", spec);
		return -1;
	}
	if (rb.siz > st->nblocks * st->units[0].im.wpb) {
		fprintf(stderr, "t10fs save: %s claims %llu words, more than the unit holds\n",
			spec, (unsigned long long)rb.siz);
		return -1;
	}
	if ((data = calloc(rb.siz ? (size_t)rb.siz : 1, sizeof *data)) == NULL) {
		fprintf(stderr, "t10fs save: out of memory\n");
		return -1;
	}
	memset(&rc, 0, sizeof rc);
	rc.w = data;
	rc.left = rb.siz;
	rc.wpb = st->units[0].im.wpb;
	if (rb.siz && t10_file_walk(st, e.rib, rdcb, &rc, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs save: %s: %s\n", spec, err);
		goto out;
	}
	if (rc.got != rb.siz) {
		fprintf(stderr, "t10fs save: %s claims %llu words and only %llu are readable; "
				"refusing to save a truncated file\n",
			spec, (unsigned long long)rb.siz, (unsigned long long)rc.got);
		goto out;
	}

	fs_name_str(nam, nm);
	fs_ext_str(ext, ex);

	/*
	 * One record per 512 words of data area, less whatever the overhead
	 * takes out of the first.  A file of no words still gets a record: it
	 * is a file, and the name is the point of saving it.
	 */
	do {
		unsigned lnd = 0, room, take;
		uint64_t flag = 0;

		begin(s, BK_T_FIL, 0);
		if (first)
			lnd = overhead(s->w + BK_HDRLEN, d->ppn, nm, ex, rb.siz, rb.alc,
				       rb.prv);
		room = BK_DATLEN - lnd;
		/* The reader discards anything past 256 in a first record; see
		 * BK_FIRSTMAX.  Capping alone changes nothing -- F$RDW below is
		 * the other half, and neither works without the other. */
		if (first && room > BK_FIRSTMAX)
			room = BK_FIRSTMAX;
		take = (rb.siz - off) < room ? (unsigned)(rb.siz - off) : room;
		if (first)
			flag |= BK_GF_SOF;
		if (off + take >= rb.siz)
			flag |= BK_GF_EOF;
		s->w[BK_G_FLAG] = flag;
		/* Where this record's data belongs in the file.  Without it every
		 * continuation record claims word 0 and lands on block 1. */
		s->w[BK_F_RDW] = off;
		s->w[BK_G_LND] = lnd;
		s->w[BK_G_SIZ] = take;
		if (take)
			memcpy(s->w + BK_HDRLEN + lnd, data + off, (size_t)take * sizeof *data);
		if (emit(s) < 0)
			goto out;
		off += take;
		first = 0;
	}
	while (off < rb.siz);

	printf("%s%s%s%s  %llu words\n", spec, "", "", "", (unsigned long long)rb.siz);
	s->files++;
	ok = 0;
out:
	free(data);
	return ok;
}

int
cmd_save(int argc, char **argv)
{
	const t10_pack *pk, *tpk = NULL;
	struct fs_units u;
	struct sv s;
	t10_str st;
	unsigned wpb = 0;
	int c, i, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&s, 0, sizeof s);
	memset(&st, 0, sizeof st);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:P:B:u:")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'P':
			if ((tpk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'u':
			if (fs_add_unit(&u, optarg, "save") < 0)
				return 2;
			break;
		default:
			goto usage;
		}
	}
	if (optind > argc - 3) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr,
			"usage: t10fs save [-p packing] [-P tape packing] [-B words] "
			"[-u unit]...\n"
			"                  image tape.tap [p,pn]NAME.EXT...\n"
			"  Writes a DEC BACKUP save set of those files onto a SIMH .tap\n"
			"  image.  The structure is opened READ-ONLY; the tape is created.\n"
			"  -P  the TAPE's packing (default core, the magtape convention)\n"
			"  Encryption and multi-volume sets are not written.\n");
		return 2;
	}
	s.pk = tpk ? tpk : t10_pack_for(T10_PACK_CORE);

	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, "save") < 0)
		return 1;
	if ((s.w = calloc(BK_RECLEN, sizeof *s.w)) == NULL ||
	    (s.buf = malloc(t10_pack_bytes(s.pk, BK_RECLEN))) == NULL) {
		fprintf(stderr, "t10fs save: out of memory\n");
		goto out;
	}
	if ((s.fp = fopen(argv[optind + 1], "wb")) == NULL) {
		fprintf(stderr, "t10fs save: %s: %s\n", argv[optind + 1], strerror(errno));
		goto out;
	}
	s.seq = 1;

	/* T$BEG: the save-set header, with a system block, as the sample has. */
	begin(&s, BK_T_BEG, 0);
	s.w[BK_G_LND] = 4;
	s.w[BK_HDRLEN] = ((uint64_t)BK_O_SYSN << 18) | 4;
	if (emit(&s) < 0)
		goto out;

	for (i = optind + 2; i < argc; i++) {
		struct fs_dirspec d;
		const char *p = argv[i];
		uint64_t nam, ext;
		t10_loc dirrib;
		int r;

		if ((r = fs_parse_dir(&p, &d)) < 0)
			goto out;
		if (r == 0 || *p == '\0') {
			fprintf(stderr, "t10fs save: '%s' is not [p,pn]NAME.EXT\n", argv[i]);
			goto out;
		}
		if (fs_parse_name(p, &nam, &ext) < 0)
			goto out;
		if (fs_dir_of(&st, &d, &dirrib, "save") < 0)
			goto out;
		if (save_one(&s, &st, dirrib, &d, nam, ext, argv[i]) < 0)
			goto out;
	}

	begin(&s, BK_T_END, 0);
	s.w[BK_G_LND] = 4;
	s.w[BK_HDRLEN] = ((uint64_t)BK_O_SYSN << 18) | 4;
	if (emit(&s) < 0)
		goto out;

	/* A tape mark, then end of medium. */
	if (put4(s.fp, 0) < 0 || put4(s.fp, 0xFFFFFFFFu) < 0) {
		fprintf(stderr, "t10fs save: write failed: %s\n", strerror(errno));
		goto out;
	}
	printf("%lu file%s in 1 save set, %llu records\n", s.files, s.files == 1 ? "" : "s",
	       (unsigned long long)(s.seq - 1));
	rc = 0;
out:
	if (s.fp)
		fclose(s.fp);
	free(s.w);
	free(s.buf);
	t10_str_close(&st);
	return rc;
}
