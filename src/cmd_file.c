/*
 * cmd_file.c -- `t10fs cp` and `t10fs mv`, the file commands over the writer.
 *
 *   t10fs cp image [p,pn]SRC.EXT [p,pn]DST.EXT    copy within the structure
 *   t10fs mv image [p,pn]SRC.EXT [p,pn]DST.EXT    rename, and/or move
 *
 * Both are IN-STRUCTURE.  The host bridges are `get` and `put`, which already
 * exist and already have to answer the question a host path raises -- what a
 * byte string means as 36-bit words.  Giving `cp` an "@ means the host" syntax
 * would put that question in two places and make `cp -a` and `put -a` two
 * spellings of one decision.
 *
 * `cp` reads the source and writes it through t10_wr_put, so a copy is made the
 * way any other file is made: two RIBs, allocation from the SAT, checksums.  It
 * is not a block-for-block duplicate and should not be -- the destination may
 * land on a different unit, with different fragmentation, and RIBALC would then
 * be a copy of a number that is not true of it.
 *
 * `mv` moves NO DATA.  See write.h.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "fsutil.h"
#include "util.h"
#include "image.h"
#include "structure.h"
#include "write.h"
#include "t10fs.h"
#include "t10pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

/*
 * A file naming both a directory and a name: `[p,pn]NAME.EXT`, or `NAME.EXT`
 * with the directory taken from `dflt` -- which is how `cp [1,4]A.TXT B.TXT`
 * means what a person expects.
 */
struct fspec {
	struct fs_dirspec d;
	uint64_t nam, ext;
};

static int
parse_spec(const char *s, const struct fs_dirspec *dflt, struct fspec *f, const char *who)
{
	const char *p = s;
	int r;

	memset(f, 0, sizeof *f);
	if ((r = fs_parse_dir(&p, &f->d)) < 0)
		return -1;
	if (r == 0) {
		if (dflt == NULL || !dflt->haveppn) {
			fprintf(stderr, "t10fs %s: '%s' has no directory, and there is no other "
					"one to take it from\n",
				who, s);
			return -1;
		}
		f->d = *dflt;
	}
	if (*p == '\0') {
		fprintf(stderr, "t10fs %s: '%s' names a directory, not a file\n", who, s);
		return -1;
	}
	return fs_parse_name(p, &f->nam, &f->ext);
}

/* Read a whole file into words, bounded by RIBSIZ. */
struct readctx {
	uint64_t *w;
	uint64_t left, got;
	unsigned wpb;
};

static int
readcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct readctx *c = ctx;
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
run(int argc, char **argv, int domove)
{
	const char *who = domove ? "mv" : "cp";
	uint64_t apr = 0; /* -S; 0 leaves RIBUNI blank */
	struct fspec src, dst;
	struct fs_units u;
	const t10_pack *pk;
	struct readctx rc2;
	t10_loc srcdir, dstdir, rib;
	t10_str st;
	t10_dirent e;
	t10_rib rb;
	uint64_t *w = NULL;
	unsigned wpb = 0;
	char err[T10_ERRSZ];
	int c, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&st, 0, sizeof st);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:u:S:")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'u':
			if (fs_add_unit(&u, optarg, who) < 0)
				return 2;
			break;
		case 'S':
			/* Octal, bounded by the half it goes in; see write.h. */
			if (parse_u64_base(optarg, 8, &apr) < 0 || apr == 0 ||
			    apr > T10_UNI_APR) {
				fprintf(stderr, "t10fs %s: -S wants an APR serial in octal, "
						"1..%llo\n",
					who, (unsigned long long)T10_UNI_APR);
				return 2;
			}
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 3) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr,
			"usage: t10fs %s [-p packing] [-B words] [-u unit]... image "
			"[p,pn]SRC.EXT [p,pn]DST.EXT\n"
			"  %s  DESTRUCTIVE: work on a copy.\n"
			"  The destination may leave off [p,pn] to mean the source's own\n"
			"  directory.  Use get/put to cross between here and the host.\n",
			who,
			domove ? "Renames a file, and moves it between directories.  No data moves."
			       : "Copies a file within the structure.");
		return 2;
	}

	if (parse_spec(argv[optind + 1], NULL, &src, who) < 0)
		return 2;
	if (parse_spec(argv[optind + 2], &src.d, &dst, who) < 0)
		return 2;

	if (fs_open_str(&u, argv[optind], pk, wpb, 1, &st, who) < 0)
		return 1;
	t10_wr_set_apr(&st, apr);
	if (fs_dir_of(&st, &src.d, &srcdir, who) < 0)
		goto out;
	if (fs_dir_of(&st, &dst.d, &dstdir, who) < 0)
		goto out;

	if (domove) {
		if (t10_wr_rename(&st, srcdir, src.nam, src.ext, dstdir, dst.d.ppn, dst.nam,
				  dst.ext, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mv: %s\n", err);
			goto out;
		}
		rc = 0;
		goto out;
	}

	/* cp: read the source whole, then make a new file of it. */
	if (t10_dir_lookup(&st, srcdir, src.nam, src.ext, &e, err, sizeof err) != 1) {
		fprintf(stderr, "t10fs cp: no such file in that directory\n");
		goto out;
	}
	if (t10_rib_read(&st, e.rib, &rb, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs cp: %s\n", err);
		goto out;
	}
	if (rb.isdir) {
		fprintf(stderr, "t10fs cp: that is a directory; this copies files only\n");
		goto out;
	}
	/* Bounded by what the structure could hold, so a corrupt RIBSIZ asks for
	 * a plausible allocation rather than an enormous one. */
	if (rb.siz > st.nblocks * st.units[0].im.wpb) {
		fprintf(stderr, "t10fs cp: its RIB claims %llu words, more than the unit holds\n",
			(unsigned long long)rb.siz);
		goto out;
	}
	if ((w = calloc(rb.siz ? (size_t)rb.siz : 1, sizeof *w)) == NULL) {
		fprintf(stderr, "t10fs cp: out of memory\n");
		goto out;
	}
	memset(&rc2, 0, sizeof rc2);
	rc2.w = w;
	rc2.left = rb.siz;
	rc2.wpb = st.units[0].im.wpb;
	if (rb.siz && t10_file_walk(&st, e.rib, readcb, &rc2, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs cp: %s\n", err);
		goto out;
	}
	if (rc2.got != rb.siz) {
		fprintf(stderr, "t10fs cp: its RIB claims %llu words and only %llu are "
				"readable; refusing to copy a truncated file\n",
			(unsigned long long)rb.siz, (unsigned long long)rc2.got);
		goto out;
	}
	/* A copy keeps the original's protection: cp is not the place to decide
	 * that a file should become more or less reachable than it was. */
	if (t10_wr_put(&st, dstdir, dst.d.ppn, dst.nam, dst.ext, (rb.prv >> 27) & 0777, w, rb.siz,
		       &rib, err,
		       sizeof err) < 0) {
		fprintf(stderr, "t10fs cp: %s\n", err);
		goto out;
	}
	printf("%s: %llu words, RIB at unit %u block %llu\n", argv[optind + 2],
	       (unsigned long long)rb.siz, rib.unit, (unsigned long long)rib.blk);
	rc = 0;
out:
	free(w);
	if (t10_str_close_checked(&st) < 0)
		fprintf(stderr, "t10fs %s: closing the image failed: %s -- "
				"the structure may be short\n",
			who, strerror(errno));
	return rc;
}

int
cmd_cp(int argc, char **argv)
{
	return run(argc, argv, 0);
}

int
cmd_mv(int argc, char **argv)
{
	return run(argc, argv, 1);
}
