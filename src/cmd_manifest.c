/*
 * cmd_manifest.c -- `t10fs manifest` and `t10fs verify`.
 *
 *   t10fs manifest [opts] image [[p,pn,sfd...]]   one line per file, to stdout
 *   t10fs verify   [opts] image manifest          diff an image against one
 *
 * A fingerprint of a structure: for every directory and file reachable from the
 * MFD, its type, length in words, blocks allocated, and a checksum of its
 * contents.  `verify` walks a second image and reports what differs, so a
 * transformation can be shown to have changed nothing -- or exactly what it did
 * change.
 *
 * THE CHECKSUM IS OVER WORDS, NOT BYTES.  This is the one design decision here
 * that is not inherited from s5fs, and it is forced by the machine: a PDP-10
 * file is a sequence of 36-bit words, and `t10fs repack` rewrites every byte of
 * an image without altering a single word.  A byte-wise checksum would make a
 * manifest a fingerprint of the CONTAINER -- the same structure in `le64` and
 * in `dbd9` would disagree about every file, which is precisely backwards.  So
 * each word is fed to the CRC as five bytes, bits 0-7, 8-15, 16-23, 24-31, and
 * 32-35 in the low nibble of the fifth: the `core` convention, chosen because
 * it is lossless, canonical, and already documented.  A manifest therefore
 * survives repacking, which is the property that makes it worth having.
 *
 * WHAT IS COMPARED, AND WHAT IS ONLY RECORDED.  `verify` compares type and
 * path for everything, plus length and checksum for files.  It does NOT compare
 * the block count: allocation is a property of the structure's geometry rather
 * than of the file, so the same file on a pack with a different cluster size
 * legitimately occupies a different number of blocks.  Nor does it checksum
 * directories, whose on-disk length includes slack that varies with how they
 * were written.  This is the same distinction s5fs draws when it records mtime
 * and refuses to compare it: a fingerprint that reports differences nobody
 * cares about gets ignored, and then it reports nothing at all.
 *
 * Lines come out sorted by path, so two manifests can be compared with plain
 * `diff` even if the two structures list their directories in different orders
 * -- which is the common case after a monitor has written to one.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "fsutil.h"
#include "util.h"
#include "image.h"
#include "structure.h"
#include "t10fs.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MF_MAGIC "# t10fs manifest 1"

/* `[777777,777777` + five `,ABCDEF` + `]` is 50; the rest is slack. */
#define MF_DIRSZ 64
/* ...and a directory plus `NAME.EXT` fits in this with room to spare, which is
 * what lets the compiler prove the snprintf below cannot truncate. */
#define MF_PATHSZ 96

/*
 * How far below the starting directory the walk will go.  The MFD is level 0
 * and a UFD level 1, so this allows the monitor's own MAXLVL of nested SFDs
 * under every UFD and no more.  It is a bound on what a CORRUPT structure can
 * contain, not on what TOPS-10 writes -- the same reason `ls` enforces it.
 */
#define MF_MAXDEPTH (2 + T10_MAXLVL)

struct rec {
	char type; /* 'f' file, 'd' directory, '?' could not be read */
	uint64_t words;
	uint64_t blocks;
	uint32_t cksum;
	int matched; /* verify: this manifest line has been accounted for */
	char path[MF_PATHSZ];
};

struct recs {
	struct rec *v;
	size_t n, cap;
};

static int
recs_add(struct recs *r, const struct rec *rec)
{
	if (r->n == r->cap) {
		size_t cap = r->cap ? r->cap * 2 : 256;
		struct rec *v = realloc(r->v, cap * sizeof *v);

		if (v == NULL)
			return -1;
		r->v = v;
		r->cap = cap;
	}
	r->v[r->n++] = *rec;
	return 0;
}

static int
by_path(const void *a, const void *b)
{
	const struct rec *x = a, *y = b;
	int c = strcmp(x->path, y->path);

	/* Two entries CAN share a path on a damaged structure -- a directory
	 * with the same name twice.  Order them by type so the sort is total
	 * and two runs of the same image cannot disagree. */
	return c ? c : (x->type > y->type) - (x->type < y->type);
}

/* --------------------------------------------------------------- checksum -- */

static uint32_t
crc32_upd(uint32_t crc, const uint8_t *p, size_t n)
{
	static uint32_t tab[256];
	static int init = 0;

	if (!init) {
		uint32_t i, j, c;

		for (i = 0; i < 256; i++) {
			c = i;
			for (j = 0; j < 8; j++)
				c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			tab[i] = c;
		}
		init = 1;
	}
	crc = ~crc;
	while (n--)
		crc = tab[(crc ^ *p++) & 0xff] ^ (crc >> 8);
	return ~crc;
}

struct sumctx {
	uint32_t crc;
	uint64_t left; /* words still wanted, from RIBSIZ */
	unsigned wpb;
	uint8_t *buf; /* 5 bytes per word */
};

/*
 * Bounded by RIBSIZ, not by the blocks the file owns: the last block of a file
 * is padded, and checksumming the padding would make the fingerprint depend on
 * the cluster size.  cat and get bound the same way, for the same reason.
 */
static int
sumcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct sumctx *c = ctx;
	unsigned i, take;

	(void)at;
	(void)index;
	if (c->left == 0)
		return 1;
	take = c->left < c->wpb ? (unsigned)c->left : c->wpb;
	for (i = 0; i < take; i++) {
		uint64_t v = w[i];

		c->buf[i * 5 + 0] = (uint8_t)(v >> 28);
		c->buf[i * 5 + 1] = (uint8_t)(v >> 20);
		c->buf[i * 5 + 2] = (uint8_t)(v >> 12);
		c->buf[i * 5 + 3] = (uint8_t)(v >> 4);
		c->buf[i * 5 + 4] = (uint8_t)(v & 017);
	}
	c->crc = crc32_upd(c->crc, c->buf, (size_t)take * 5);
	c->left -= take;
	return c->left == 0;
}

/* ------------------------------------------------------------------ walk -- */

struct wctx {
	t10_str *st;
	struct recs *r;
	t10_loc mfd;
	const char *who;
	int incomplete; /* something could not be read or did not fit */

	/* Directories already walked.  The MFD lists ITSELF as [1,1], so a walk
	 * without this re-enters it forever; the checker met the same trap. */
	t10_loc *seen;
	size_t nseen, seencap;
};

static int
seen_dir(struct wctx *c, t10_loc at)
{
	size_t i;

	for (i = 0; i < c->nseen; i++)
		if (c->seen[i].unit == at.unit && c->seen[i].blk == at.blk)
			return 1;
	if (c->nseen == c->seencap) {
		size_t cap = c->seencap ? c->seencap * 2 : 64;
		t10_loc *v = realloc(c->seen, cap * sizeof *v);

		if (v == NULL)
			return 1; /* out of memory: stop rather than loop */
		c->seen = v;
		c->seencap = cap;
	}
	c->seen[c->nseen++] = at;
	return 0;
}

static uint32_t
file_cksum(t10_str *st, t10_loc rib, uint64_t siz, int *ok)
{
	char err[T10_ERRSZ];
	struct sumctx s;
	unsigned wpb = st->units[0].im.wpb;

	memset(&s, 0, sizeof s);
	s.left = siz;
	s.wpb = wpb;
	*ok = 0;
	if (siz == 0) {
		*ok = 1;
		return 0;
	}
	if ((s.buf = malloc((size_t)wpb * 5)) == NULL)
		return 0;
	if (t10_file_walk(st, rib, sumcb, &s, err, sizeof err) < 0) {
		free(s.buf);
		return 0;
	}
	free(s.buf);
	/*
	 * A short read is not a checksum.  If RIBSIZ claims more words than the
	 * retrieval pointers actually cover, the file is damaged and saying so
	 * is the job; emitting a checksum of the part that happened to be there
	 * would make a truncated file verify clean against nothing in
	 * particular.
	 */
	if (s.left != 0)
		return 0;
	*ok = 1;
	return s.crc;
}

static void walk_dir(struct wctx *c, const struct fs_dirspec *d, t10_loc rib, unsigned depth);

/* One entry of a directory: a file line, or a recursion. */
static void
walk_entry(struct wctx *c, const struct fs_dirspec *d, const t10_dirent *e, int at_mfd,
	   unsigned depth)
{
	char nm[T10_SIXBIT_CHARS + 1], ex[4], dir[MF_DIRSZ];
	char err[T10_ERRSZ];
	struct fs_dirspec sub;
	struct rec rec;
	t10_rib rb;
	int ok;

	memset(&rec, 0, sizeof rec);
	fs_dir_str(d, dir, sizeof dir);
	fs_name_str(e->nam, nm);
	fs_ext_str(e->ext, ex);

	if (!e->resolved) {
		/* The entry names a unit nobody supplied.  Recorded rather than
		 * skipped: a manifest that silently omits half a two-unit
		 * structure would verify clean against the half it saw. */
		rec.type = '?';
		snprintf(rec.path, sizeof rec.path, "%s%s%s%s", dir, nm, ex[0] ? "." : "", ex);
		c->incomplete = 1;
		fprintf(stderr, "t10fs %s: %s is on unit %u, which was not given\n", c->who,
			rec.path, e->want);
		recs_add(c->r, &rec);
		return;
	}
	if (t10_rib_read(c->st, e->rib, &rb, err, sizeof err) < 0) {
		rec.type = '?';
		snprintf(rec.path, sizeof rec.path, "%s%s%s%s", dir, nm, ex[0] ? "." : "", ex);
		c->incomplete = 1;
		fprintf(stderr, "t10fs %s: %s: %s\n", c->who, rec.path, err);
		recs_add(c->r, &rec);
		return;
	}

	/*
	 * RIPDIR decides, not the extension.  A UFD is named `.UFD` and an SFD
	 * `.SFD` by convention, but the bit in the RIB is what the monitor
	 * tests -- and the suite carries a file called NOTDIR.SFD that is not a
	 * directory, precisely so that walking one by its name is a test
	 * failure rather than a surprise on somebody's disk.
	 */
	if (rb.isdir) {
		sub = *d;
		if (at_mfd) {
			/* The MFD names a UFD by its PPN, in the name word. */
			sub.ppn = e->nam;
			sub.haveppn = 1;
			sub.nsfd = 0;
		}
		else if (sub.nsfd < T10_MAXLVL) {
			sub.sfd[sub.nsfd++] = e->nam;
		}
		else {
			fs_dir_str(d, dir, sizeof dir);
			fprintf(stderr, "t10fs %s: %s%s nests deeper than MAXLVL (%d); not "
					"descended\n",
				c->who, dir, nm, T10_MAXLVL);
			c->incomplete = 1;
			return;
		}
		walk_dir(c, &sub, e->rib, depth + 1);
		return;
	}

	rec.type = 'f';
	rec.words = rb.siz;
	rec.blocks = rb.alc;
	snprintf(rec.path, sizeof rec.path, "%s%s%s%s", dir, nm, ex[0] ? "." : "", ex);
	rec.cksum = file_cksum(c->st, e->rib, rb.siz, &ok);
	if (!ok) {
		rec.type = '?';
		c->incomplete = 1;
		fprintf(stderr, "t10fs %s: %s: its %llu words are not all readable\n", c->who,
			rec.path, (unsigned long long)rb.siz);
	}
	recs_add(c->r, &rec);
}

static void
walk_dir(struct wctx *c, const struct fs_dirspec *d, t10_loc rib, unsigned depth)
{
	char err[T10_ERRSZ];
	t10_dirent *ents;
	struct rec rec;
	t10_rib rb;
	size_t n = 0, i;
	int trunc = 0, at_mfd;

	if (depth >= MF_MAXDEPTH) {
		c->incomplete = 1;
		return;
	}
	if (seen_dir(c, rib))
		return; /* the MFD lists itself; walk it once */

	memset(&rec, 0, sizeof rec);
	rec.type = 'd';
	fs_dir_str(d, rec.path, sizeof rec.path);
	if (t10_rib_read(c->st, rib, &rb, err, sizeof err) == 0) {
		rec.words = rb.siz;
		rec.blocks = rb.alc;
	}
	if (recs_add(c->r, &rec) < 0) {
		c->incomplete = 1;
		return;
	}

	at_mfd = rib.unit == c->mfd.unit && rib.blk == c->mfd.blk;
	if ((ents = malloc(FS_MAXENT * sizeof *ents)) == NULL) {
		c->incomplete = 1;
		return;
	}
	if (t10_dir_read(c->st, rib, ents, FS_MAXENT, &n, &trunc, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: %s: %s\n", c->who, rec.path, err);
		c->incomplete = 1;
		free(ents);
		return;
	}
	if (trunc) {
		fprintf(stderr, "t10fs %s: %s holds more than %d entries; stopped there\n", c->who,
			rec.path, FS_MAXENT);
		c->incomplete = 1;
	}
	for (i = 0; i < n; i++)
		walk_entry(c, d, &ents[i], at_mfd, depth);
	free(ents);
}

/*
 * Walk a structure into a sorted array of records.  Both commands do exactly
 * this and then differ only in what they do with it, which is the point: a
 * manifest that `verify` could not reproduce would be useless.
 */
static int
collect(t10_str *st, const struct fs_dirspec *d, struct recs *r, const char *who, int *incomplete)
{
	char err[T10_ERRSZ];
	struct wctx c;
	t10_loc start;

	memset(&c, 0, sizeof c);
	c.st = st;
	c.r = r;
	c.who = who;
	if (t10_sys_block(st, st->mfd, &c.mfd, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: the MFD is not reachable: %s\n", who, err);
		return -1;
	}
	if (fs_dir_of(st, d, &start, who) < 0)
		return -1;
	walk_dir(&c, d, start, 0);
	free(c.seen);
	*incomplete = c.incomplete;
	if (r->n > 1)
		qsort(r->v, r->n, sizeof *r->v, by_path);
	return 0;
}

/* --------------------------------------------------------------- the two -- */

static void
usage(const char *who)
{
	if (strcmp(who, "verify") == 0)
		fprintf(stderr, "usage: t10fs verify [-p packing] [-B words] [-u unit]... "
				"image manifest\n"
				"  Reports what differs: ! changed, + only in the image,\n"
				"  - only in the manifest.  Exits non-zero if anything did.\n");
	else
		fprintf(stderr,
			"usage: t10fs manifest [-p packing] [-B words] [-u unit]... "
			"image [[p,pn,sfd...]]\n"
			"  One line per directory and file: type, words, blocks, checksum,\n"
			"  name.  With a directory, fingerprints only that subtree.\n"
			"  The checksum is over 36-bit WORDS, so it survives repacking.\n");
}

static void
print_rec(const struct rec *e)
{
	char words[24], blocks[24], sum[16];

	snprintf(words, sizeof words, "%llu", (unsigned long long)e->words);
	snprintf(blocks, sizeof blocks, "%llu", (unsigned long long)e->blocks);
	snprintf(sum, sizeof sum, "%08lx", (unsigned long)e->cksum);
	printf("%c %s %s %s %s\n", e->type, e->type == '?' ? "-" : words,
	       e->type == '?' ? "-" : blocks, e->type == 'f' ? sum : "-", e->path);
}

/* Parse one manifest line in place.  0 = a record, 1 = ignore it, -1 = bad. */
static int
parse_rec(char *line, struct rec *e)
{
	char *f[4], *p = line;
	int i;

	memset(e, 0, sizeof *e);
	if (*p == '#' || *p == '\0')
		return 1;
	for (i = 0; i < 4; i++) {
		f[i] = p;
		if ((p = strchr(p, ' ')) == NULL)
			return -1;
		*p++ = '\0';
	}
	if (f[0][1] != '\0' || strchr("fd?", f[0][0]) == NULL)
		return -1;
	e->type = f[0][0];
	/* The path is the REST of the line, not the next field: SIXBIT can hold
	 * a space, so a name on a damaged disk can contain one. */
	if (*p == '\0' || strlen(p) >= sizeof e->path)
		return -1;
	strcpy(e->path, p);
	/*
	 * parse_u64_base and not strtoull: the whole field must be consumed, a
	 * sign is refused, and overflow is an error.  Bare strtoull accepted
	 * `-1` here and turned it into 18446744073709551615, so a damaged
	 * manifest was reported as a CHANGED FILE -- which is exactly the
	 * confusion the magic-line check above exists to prevent, one field
	 * further down.
	 */
	if (e->type != '?') {
		if (parse_u64_base(f[1], 10, &e->words) < 0)
			return -1;
		if (parse_u64_base(f[2], 10, &e->blocks) < 0)
			return -1;
	}
	if (e->type == 'f') {
		uint64_t sum;

		if (parse_u64_base(f[3], 16, &sum) < 0 || sum > 0xFFFFFFFFu)
			return -1;
		e->cksum = (uint32_t)sum;
	}
	return 0;
}

static int
read_manifest(const char *path, struct recs *r)
{
	char line[512];
	FILE *fp;
	unsigned long lineno = 0;
	int first = 1;

	if ((fp = fopen(path, "r")) == NULL) {
		fprintf(stderr, "t10fs verify: %s: cannot open\n", path);
		return -1;
	}
	while (fgets(line, sizeof line, fp) != NULL) {
		struct rec e;
		size_t n = strlen(line);
		int k;

		lineno++;
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		if (first) {
			first = 0;
			/* Refused rather than guessed at: verifying against a
			 * file that is not a manifest would otherwise report
			 * every file on the structure as missing, which reads
			 * like a catastrophe rather than a typo. */
			if (strcmp(line, MF_MAGIC) != 0) {
				fprintf(stderr, "t10fs verify: %s does not begin with '%s', so it "
						"is not a manifest\n",
					path, MF_MAGIC);
				fclose(fp);
				return -1;
			}
			continue;
		}
		if ((k = parse_rec(line, &e)) == 1)
			continue;
		if (k < 0) {
			fprintf(stderr, "t10fs verify: %s:%lu: not a manifest line\n", path, lineno);
			fclose(fp);
			return -1;
		}
		if (recs_add(r, &e) < 0) {
			fprintf(stderr, "t10fs verify: out of memory\n");
			fclose(fp);
			return -1;
		}
	}
	fclose(fp);
	if (r->n > 1)
		qsort(r->v, r->n, sizeof *r->v, by_path);
	return 0;
}

/* The manifest entry for a path, if it has not already been claimed. */
static struct rec *
find_rec(struct recs *r, const struct rec *want)
{
	size_t lo = 0, hi = r->n;

	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int c = strcmp(r->v[mid].path, want->path);

		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	for (; lo < r->n && strcmp(r->v[lo].path, want->path) == 0; lo++)
		if (!r->v[lo].matched)
			return &r->v[lo];
	return NULL;
}

static int
run(int argc, char **argv, int doverify)
{
	const char *who = doverify ? "verify" : "manifest";
	struct recs img, mf;
	struct fs_dirspec d;
	struct fs_units u;
	const t10_pack *pk;
	t10_str st;
	unsigned wpb = 0;
	size_t i;
	int c, incomplete = 0, diffs = 0, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&st, 0, sizeof st); /* `goto out` closes it even if opening failed */
	memset(&u, 0, sizeof u);
	memset(&d, 0, sizeof d);
	memset(&img, 0, sizeof img);
	memset(&mf, 0, sizeof mf);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:u:")) != -1) {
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
		default:
			fs_option_order_hint(argc, argv, optind);
			usage(who);
			return 2;
		}
	}
	if (doverify ? optind != argc - 2 : (optind != argc - 1 && optind != argc - 2)) {
		fs_option_order_hint(argc, argv, optind);
		usage(who);
		return 2;
	}
	if (!doverify && optind == argc - 2) {
		const char *s = argv[optind + 1];
		int r = fs_parse_dir(&s, &d);

		if (r < 0)
			return 2;
		if (r == 0 || *s != '\0') {
			fprintf(stderr, "t10fs manifest: '%s' is not a directory; expected [p,pn] "
					"or [p,pn,sfd,...]\n",
				argv[optind + 1]);
			return 2;
		}
	}
	if (doverify && read_manifest(argv[optind + 1], &mf) < 0)
		return 2;
	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, who) < 0)
		goto out;
	if (collect(&st, &d, &img, who, &incomplete) < 0)
		goto out;

	if (!doverify) {
		printf("%s\n", MF_MAGIC);
		printf("# structure %s, %u unit%s, %llu blocks per unit, %u words per block\n",
		       st.strname, st.nunits, st.nunits == 1 ? "" : "s",
		       (unsigned long long)st.nblocks, st.units[0].im.wpb);
		printf("# type words blocks cksum path\n");
		for (i = 0; i < img.n; i++)
			print_rec(&img.v[i]);
		rc = incomplete ? 1 : 0;
		if (incomplete)
			fprintf(stderr,
				"t10fs manifest: the structure did not read completely, so this "
				"manifest does not describe all of it\n");
		goto out;
	}

	for (i = 0; i < img.n; i++) {
		struct rec *m = find_rec(&mf, &img.v[i]);

		if (m == NULL) {
			printf("+ %s\n", img.v[i].path);
			diffs++;
			continue;
		}
		m->matched = 1;
		if (m->type != img.v[i].type) {
			printf("! %s (%c in the manifest, %c here)\n", img.v[i].path, m->type,
			       img.v[i].type);
			diffs++;
		}
		else if (m->type == 'f' && m->words != img.v[i].words) {
			printf("! %s (%llu words in the manifest, %llu here)\n", img.v[i].path,
			       (unsigned long long)m->words, (unsigned long long)img.v[i].words);
			diffs++;
		}
		else if (m->type == 'f' && m->cksum != img.v[i].cksum) {
			printf("! %s (contents differ)\n", img.v[i].path);
			diffs++;
		}
	}
	for (i = 0; i < mf.n; i++)
		if (!mf.v[i].matched) {
			printf("- %s\n", mf.v[i].path);
			diffs++;
		}
	printf("%d difference%s\n", diffs, diffs == 1 ? "" : "s");
	rc = (diffs || incomplete) ? 1 : 0;
out:
	free(img.v);
	free(mf.v);
	t10_str_close(&st);
	return rc;
}

int
cmd_manifest(int argc, char **argv)
{
	return run(argc, argv, 0);
}

int
cmd_verify(int argc, char **argv)
{
	return run(argc, argv, 1);
}
