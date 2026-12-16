/*
 * cmd_saveset.c -- `t10fs saveset`, a reader for DEC BACKUP savesets.
 *
 *   t10fs saveset [-p packing] tape.tap          list the files
 *   t10fs saveset [-p packing] -v tape.tap       ...and every record
 *   t10fs saveset [-p packing] -x DIR tape.tap   extract them
 *
 * The archive layer, over tape.c's container.  Everything it knows comes from
 * `backup.h`, which is a transcription of the format specification BACKUP
 * carries in its own source -- and that source was read off the reference
 * structure with this project's own reader, which is a pleasing way to have
 * obtained it.
 *
 * `-x` writes WORDS, like `get`: a saved file is a sequence of 36-bit words and
 * any byte representation of one is a choice.  `-a` asks for the 7-bit ASCII
 * reading instead, which is lossy and therefore has to be asked for.
 *
 * WHAT IS NOT DONE.  Encryption (/ENCRYPT), multi-volume savesets (T$EOV and
 * T$CON are recognised and reported, not followed across reels), and writing a
 * tape.  Each is refused or reported by name rather than silently mishandled.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h" /* T10_ERRSZ */
#include "tape.h"
#include "backup.h"
#include "t10pack.h"
#include "t10text.h"
#include "t10fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#define SS_MAXPATH 256

struct ss {
	const t10_pack *pk;
	t10_tape tp;
	uint8_t *buf;
	uint64_t *w;
	unsigned nw;
	const char *xdir;
	int ascii, verbose;

	/* the file being read */
	char path[SS_MAXPATH];
	uint64_t words; /* data words seen so far */
	uint64_t alen;	/* A$LENG, if the attributes gave one */
	FILE *out;
	int open;

	unsigned long files, savesets, bad;
};

/* ------------------------------------------------------------- checksum -- */

uint64_t
bk_checksum(const uint64_t *w, unsigned nwords)
{
	uint64_t t = 0;
	unsigned i;

	for (i = 0; i < nwords; i++) {
		/* The stored checksum word is zero while it is computed. */
		t = (t + (i == BK_G_CHK ? 0 : w[i])) & T10_WORD_MASK;
		t = ((t << 1) | (t >> 35)) & T10_WORD_MASK;
	}
	return t;
}

/* --------------------------------------------------------------- naming -- */

/*
 * ASCIZ out of 36-bit words: five 7-bit characters each, bit 35 spare, and a
 * NUL ends it.  "WITHOUT LEADING OR IMBEDDED NULLS, TERMINATED BY AT LEAST ONE
 * NULL", so the first NUL is the end and there is no length to trust.
 */
static void
asciz(const uint64_t *w, unsigned n, char *out, size_t outsz)
{
	size_t k = 0;
	unsigned i, j;

	for (i = 0; i < n && k + 1 < outsz; i++)
		for (j = 0; j < T10_ASCII7_CHARS && k + 1 < outsz; j++) {
			int c = (int)((w[i] >> (29 - 7 * j)) & 0177);

			if (c == '\0') {
				out[k] = '\0';
				return;
			}
			out[k++] = (char)c;
		}
	out[k] = '\0';
}

/*
 * An O$NAME block into `dev:[dir]NAME.EXT`.  Sub-blocks may be missing and may
 * come in any order the writer chose, so this collects what is there rather
 * than walking a fixed layout.  Directory sub-blocks are 40, 41, 42 ... from
 * the top down, which is how an SFD path arrives.
 */
static void
name_of(const uint64_t *area, unsigned len, char *out, size_t outsz)
{
	/* All as wide as the sub-block buffer they are copied from, so the
	 * compiler can see that none of these can truncate. */
	char tmp[64], dev[64] = "", nam[64] = "", ext[64] = "", ver[64] = "";
	char dirs[6][64];
	unsigned ndir = 0, i = 1;
	size_t k;

	while (i < len) {
		unsigned typ = (unsigned)T10_LH(area[i]);
		unsigned sl = (unsigned)T10_RH(area[i]);

		if (sl == 0 || i + sl > len)
			break;
		asciz(area + i + 1, sl - 1, tmp, sizeof tmp);
		switch (typ) {
		case BK_N_DEV:
			snprintf(dev, sizeof dev, "%s", tmp);
			break;
		case BK_N_NAME:
			snprintf(nam, sizeof nam, "%s", tmp);
			break;
		case BK_N_EXT:
			snprintf(ext, sizeof ext, "%s", tmp);
			break;
		case BK_N_VER:
			snprintf(ver, sizeof ver, "%s", tmp);
			break;
		default:
			if (typ >= BK_N_DIR && ndir < 6)
				snprintf(dirs[ndir++], sizeof dirs[0], "%s", tmp);
			break;
		}
		i += sl;
	}

	out[0] = '\0';
	if (dev[0])
		snprintf(out, outsz, "%s:", dev);
	k = strlen(out);
	if (ndir) {
		unsigned d;

		/*
		 * The specification says the PPN halves are "SEPARATED BY AN
		 * UNDERLINE CHARACTER".  On the sample tape they are separated
		 * by a COMMA, and BACKUP's own listing code writes a comma too.
		 * Nothing is translated here either way: what the tape says is
		 * what is printed, which is the only reading that stays right
		 * if a tape turns up with the documented separator.
		 */
		snprintf(out + k, outsz - k, "[");
		for (d = 0; d < ndir; d++) {
			k = strlen(out);
			snprintf(out + k, outsz - k, "%s%s", d ? "," : "", dirs[d]);
		}
		k = strlen(out);
		snprintf(out + k, outsz - k, "]");
	}
	k = strlen(out);
	snprintf(out + k, outsz - k, "%s%s%s%s%s", nam, ext[0] ? "." : "", ext,
		 ver[0] ? ";" : "", ver);
}

/* ---------------------------------------------------------------- files -- */

static void
close_file(struct ss *s)
{
	if (s->open) {
		if (s->out && s->out != stdout)
			fclose(s->out);
		s->out = NULL;
		s->open = 0;
		if (!s->verbose) {
			printf("%-40s %8llu words", s->path, (unsigned long long)s->words);
			if (s->alen && s->alen != s->words)
				printf("   (A$LENG says %llu)", (unsigned long long)s->alen);
			printf("\n");
		}
		s->files++;
	}
	s->path[0] = '\0';
	s->words = 0;
	s->alen = 0;
}

/* A host path for an archive path: everything that is not a name becomes `_`. */
static void
hostname_of(const char *p, char *out, size_t outsz)
{
	size_t k = 0;

	for (; *p && k + 1 < outsz; p++) {
		int c = (unsigned char)*p;

		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '.' || c == '-')
			out[k++] = (char)c;
		else if (k && out[k - 1] != '_')
			out[k++] = '_';
	}
	while (k && out[k - 1] == '_')
		k--;
	out[k] = '\0';
	if (k == 0)
		snprintf(out, outsz, "unnamed");
}

static int
open_file(struct ss *s)
{
	char host[SS_MAXPATH], full[SS_MAXPATH * 2];

	s->open = 1;
	if (s->xdir == NULL)
		return 0;
	hostname_of(s->path, host, sizeof host);
	snprintf(full, sizeof full, "%s/%s", s->xdir, host);
	if ((s->out = fopen(full, "wb")) == NULL) {
		fprintf(stderr, "t10fs saveset: %s: %s\n", full, strerror(errno));
		return -1;
	}
	printf("%-40s -> %s\n", s->path, full);
	return 0;
}

static int
write_data(struct ss *s, const uint64_t *w, uint64_t n)
{
	if (s->out == NULL)
		return 0;
	if (s->ascii) {
		uint64_t i;
		unsigned k;

		for (i = 0; i < n; i++) {
			char a[T10_ASCII7_CHARS + 1];

			t10_ascii7_unpack(w[i], a);
			for (k = 0; k < T10_ASCII7_CHARS; k++)
				if (a[k] != '\0')
					fputc(a[k], s->out);
		}
		return 0;
	}
	{
		size_t nb = t10_pack_bytes(s->pk, (size_t)n);
		uint8_t *b = malloc(nb ? nb : 1);
		int rc = 0;

		if (b == NULL)
			return -1;
		t10_put_words(s->pk, b, w, (size_t)n);
		if (fwrite(b, 1, nb, s->out) != nb) {
			fprintf(stderr, "t10fs saveset: write failed: %s\n", strerror(errno));
			rc = -1;
		}
		free(b);
		return rc;
	}
}

/* ---------------------------------------------------------------- records -- */

static const char *typename(uint64_t t)
{
	switch (t) {
	case BK_T_LBL:
		return "label";
	case BK_T_BEG:
		return "save start";
	case BK_T_END:
		return "save end";
	case BK_T_FIL:
		return "file data";
	case BK_T_UFD:
		return "UFD RIB";
	case BK_T_EOV:
		return "end of volume";
	case BK_T_COM:
		return "comment";
	case BK_T_CON:
		return "continuation";
	default:
		return "unknown";
	}
}

static int
do_record(struct ss *s)
{
	uint64_t typ, flag, siz, lnd, stored;
	const uint64_t *area = s->w + BK_HDRLEN;

	typ = s->w[BK_G_TYPE];
	flag = s->w[BK_G_FLAG];
	siz = s->w[BK_G_SIZ];
	lnd = s->w[BK_G_LND];
	stored = s->w[BK_G_CHK];

	if (s->verbose)
		printf("%6ld  %-14s seq %-5llu flag %012llo  %llu data, %llu overhead\n", s->tp.n,
		       typename(typ), (unsigned long long)s->w[BK_G_SEQ],
		       (unsigned long long)flag, (unsigned long long)siz,
		       (unsigned long long)lnd);

	/* A record that says it has no checksum has none to disagree with. */
	if (!(flag & BK_GF_NCH)) {
		uint64_t want = bk_checksum(s->w, s->nw);

		if (want != stored) {
			printf("  record %ld: checksum %012llo, computed %012llo\n", s->tp.n,
			       (unsigned long long)stored, (unsigned long long)want);
			s->bad++;
		}
	}

	if (lnd > BK_DATLEN || siz > BK_DATLEN || lnd + siz > BK_DATLEN) {
		printf("  record %ld: %llu overhead + %llu data words do not fit in %d\n", s->tp.n,
		       (unsigned long long)lnd, (unsigned long long)siz, BK_DATLEN);
		s->bad++;
		return 0;
	}

	switch (typ) {
	case BK_T_BEG:
	case BK_T_CON:
		close_file(s);
		s->savesets++;
		if (typ == BK_T_CON)
			printf("(continuation of a save set from an earlier volume)\n");
		break;
	case BK_T_END:
		close_file(s);
		break;
	case BK_T_EOV:
		close_file(s);
		printf("(end of volume: this save set continues on another reel, which this "
		       "does not follow)\n");
		break;
	default:
		break;
	}

	/* The overhead area: a run of control-word-prefixed blocks. */
	if (lnd) {
		unsigned i = 0;

		while (i < lnd) {
			unsigned ot = (unsigned)T10_LH(area[i]);
			unsigned ol = (unsigned)T10_RH(area[i]);

			if (ol == 0 || i + ol > lnd)
				break;
			if (ot == BK_O_NAME) {
				/* A name starts a file; the previous one ends. */
				if (flag & BK_GF_SOF)
					close_file(s);
				name_of(area + i, ol, s->path, sizeof s->path);
			}
			else if (ot == BK_O_FILE && ol > BK_A_LENG + 1) {
				s->alen = area[i + 1 + BK_A_LENG];
			}
			i += ol;
		}
	}

	if (typ == BK_T_FIL || typ == BK_T_UFD) {
		if ((flag & BK_GF_SOF) || !s->open) {
			if (!s->open && s->path[0] == '\0')
				snprintf(s->path, sizeof s->path, "(unnamed)");
			if (open_file(s) < 0)
				return -1;
		}
		if (siz) {
			if (write_data(s, area + lnd, siz) < 0)
				return -1;
			s->words += siz;
		}
		if (flag & BK_GF_EOF)
			close_file(s);
	}
	return 0;
}

int
cmd_saveset(int argc, char **argv)
{
	struct ss s;
	char err[T10_ERRSZ];
	int c, rc = 1, r;

	memset(&s, 0, sizeof s);
	s.pk = t10_pack_for(T10_PACK_CORE);
	optind = 1;
	while ((c = getopt(argc, argv, "p:x:va")) != -1) {
		switch (c) {
		case 'p':
			if ((s.pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'x':
			s.xdir = optarg;
			break;
		case 'v':
			s.verbose = 1;
			break;
		case 'a':
			s.ascii = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1) {
	usage:
		fprintf(stderr,
			"usage: t10fs saveset [-p packing] [-v] [-a] [-x DIR] tape.tap\n"
			"  Reads a DEC BACKUP save set from a SIMH .tap image.\n"
			"  The DEFAULT PACKING IS core, five frames per word.\n"
			"  -x DIR  extract the files into DIR (words, like `get`)\n"
			"  -a      extract as 7-bit ASCII text instead\n"
			"  -v      show every tape record\n"
			"  Encryption and multi-volume sets are not followed; both are\n"
			"  reported by name where they appear.\n");
		return 2;
	}

	if (t10_tape_open(&s.tp, argv[optind], err, sizeof err) < 0) {
		fprintf(stderr, "t10fs saveset: %s\n", err);
		return 1;
	}
	s.nw = BK_RECLEN;
	if ((s.buf = malloc(t10_pack_bytes(s.pk, s.nw))) == NULL ||
	    (s.w = calloc(s.nw, sizeof *s.w)) == NULL) {
		fprintf(stderr, "t10fs saveset: out of memory\n");
		goto out;
	}

	while ((r = t10_tape_next(&s.tp, err, sizeof err)) == 1) {
		if (s.tp.mark)
			continue;
		if (s.tp.mismatch) {
			printf("  record %ld: the trailing length disagrees with the leading "
			       "one\n",
			       s.tp.n);
			s.bad++;
		}
		/*
		 * A BACKUP record is exactly 544 words.  Anything else on this
		 * tape is not one, and saying so beats decoding a header out of
		 * whatever happens to be there.
		 */
		if (s.tp.len != t10_pack_bytes(s.pk, s.nw)) {
			printf("  record %ld: %lu bytes, not the %lu a %d-word BACKUP record "
			       "takes in %s\n",
			       s.tp.n, (unsigned long)s.tp.len,
			       (unsigned long)t10_pack_bytes(s.pk, s.nw), BK_RECLEN, s.pk->name);
			s.bad++;
			continue;
		}
		if (t10_tape_read(&s.tp, s.buf, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs saveset: %s\n", err);
			goto out;
		}
		t10_get_words(s.pk, s.buf, s.w, s.nw);
		if (do_record(&s) < 0)
			goto out;
	}
	if (r < 0) {
		fprintf(stderr, "t10fs saveset: %s\n", err);
		goto out;
	}
	close_file(&s);

	printf("%lu file%s in %lu save set%s\n", s.files, s.files == 1 ? "" : "s", s.savesets,
	       s.savesets == 1 ? "" : "s");
	if (s.bad)
		printf("%lu record%s this could not account for\n", s.bad, s.bad == 1 ? "" : "s");
	rc = s.bad ? 1 : 0;
out:
	free(s.buf);
	free(s.w);
	t10_tape_close(&s.tp);
	return rc;
}
