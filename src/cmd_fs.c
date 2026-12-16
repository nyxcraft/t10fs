/*
 * t10fs ls   -- list the MFD or a user file directory.
 * t10fs cat  -- print a file as text.
 * t10fs get  -- copy a file out of the structure to the host.
 * t10fs free -- storage allocation summary, from the SAT.
 *
 * These are the read-only front ends over structure.c.  A file is named the way
 * TOPS-10 names one: `[p,pn]NAME.EXT`, with the PPN in octal.  With no PPN the
 * MFD is meant, and listing the MFD lists the PPNs on the structure.
 *
 * A STRUCTURE MAY SPAN SEVERAL UNITS, each a separate file.  Give the extra
 * ones with -u, in any order: every unit's HOM block says which logical unit it
 * is, so the caller neither has to know nor can get it wrong.
 *
 * `get` writes WORDS, not bytes, because the file is a sequence of 36-bit words
 * and any byte representation of one is a choice rather than a fact; the choice
 * is `-P`, the same packing table the rest of the tool uses.  `-a` asks instead
 * for the 7-bit ASCII interpretation, which is a lossy reading of a word and is
 * therefore something you have to ask for by name.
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
#include <ctype.h>
#include <errno.h>
#include <unistd.h>

int
fs_add_unit(struct fs_units *u, char *path, const char *who)
{
	if (u->n == T10_MAXUNIT) {
		fprintf(stderr, "t10fs %s: more than %d unit files given; the format allows 63 "
				"but this build handles %d\n",
			who, T10_MAXUNIT, T10_MAXUNIT);
		return -1;
	}
	u->path[u->n++] = path;
	return 0;
}

/*
 * These commands are built with _POSIX_C_SOURCE, so getopt uses POSIX rules and
 * stops at the first operand rather than permuting: options must come BEFORE
 * the image.  That is the conventional order and worth keeping, but `t10fs free
 * img -u other` then fails with a bare usage message that does not say why.
 * Look for the mistake and name it.
 */
void
fs_option_order_hint(int argc, char **argv, int from)
{
	int i;

	for (i = from; i < argc; i++)
		if (argv[i][0] == '-' && argv[i][1] != '\0')
			fprintf(stderr, "note: '%s' came after the image, and options have to come "
					"before it\n",
				argv[i]);
}

int
fs_open_str(struct fs_units *u, char *image, const t10_pack *pk, unsigned wpb, int writable,
	    t10_str *st, const char *who)
{
	char err[T10_ERRSZ];

	if (fs_add_unit(u, image, who) < 0)
		return -1;
	if (t10_str_open(st, u->path, u->n, pk, wpb, writable, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: %s\n", who, err);
		return -1;
	}
	return 0;
}

/* Copy up to the next `,` or `]`; returns the delimiter, or 0 if malformed. */
static char
field(const char **sp, char *out, size_t outsz)
{
	const char *s = *sp;
	size_t i = 0;

	while (*s && *s != ',' && *s != ']') {
		if (i + 1 >= outsz)
			return 0;
		out[i++] = *s++;
	}
	out[i] = '\0';
	if (*s != ',' && *s != ']')
		return 0;
	*sp = s + 1;
	return *s;
}

int
fs_parse_dir(const char **sp, struct fs_dirspec *d)
{
	const char *whole = *sp;
	char buf[64];
	uint64_t proj, prog;
	char delim;

	memset(d, 0, sizeof *d);
	if (**sp != '[')
		return 0; /* absent, not malformed */
	(*sp)++;

	if ((delim = field(sp, buf, sizeof buf)) != ',' || parse_octal18(buf, &proj) < 0)
		goto bad;
	delim = field(sp, buf, sizeof buf);
	if (delim == 0 || parse_octal18(buf, &prog) < 0)
		goto bad;
	d->ppn = (proj << 18) | prog;
	d->haveppn = 1;

	while (delim == ',') {
		if (d->nsfd == T10_MAXLVL) {
			fprintf(stderr, "'%s' nests more than %d sub-file directories, which is "
					"the monitor's own limit (MAXLVL)\n",
				whole, T10_MAXLVL);
			return -1;
		}
		if ((delim = field(sp, buf, sizeof buf)) == 0)
			goto bad;
		if (buf[0] == '\0') {
			fprintf(stderr, "'%s' has an empty sub-file directory name\n", whole);
			return -1;
		}
		if (t10_sixbit_pack_folded(buf, &d->sfd[d->nsfd]) < 0) {
			fprintf(stderr, "'%s' is not a name SIXBIT can hold\n", buf);
			return -1;
		}
		d->nsfd++;
	}
	return 1;
bad:
	fprintf(stderr, "'%s' is not a directory: expected [proj,prog] or "
			"[proj,prog,sfd,...] with octal proj and prog\n",
		whole);
	return -1;
}

int
fs_parse_name(const char *s, uint64_t *nam, uint64_t *ext)
{
	char name[64], extn[64];
	const char *dot = strchr(s, '.');

	if (dot) {
		size_t n = (size_t)(dot - s);

		if (n >= sizeof name || strlen(dot + 1) >= sizeof extn) {
			fprintf(stderr, "'%s' is too long to be a TOPS-10 file name\n", s);
			return -1;
		}
		memcpy(name, s, n);
		name[n] = '\0';
		strcpy(extn, dot + 1);
	}
	else {
		if (strlen(s) >= sizeof name) {
			fprintf(stderr, "'%s' is too long to be a TOPS-10 file name\n", s);
			return -1;
		}
		strcpy(name, s);
		extn[0] = '\0';
	}
	if (strlen(name) > T10_SIXBIT_CHARS) {
		fprintf(stderr, "'%s' does not fit: a TOPS-10 file name is at most %d "
				"characters, and this tool will not truncate one\n",
			name, T10_SIXBIT_CHARS);
		return -1;
	}
	if (strlen(extn) > 3) {
		fprintf(stderr, "'%s' does not fit: an extension is at most 3 characters\n", extn);
		return -1;
	}
	if (t10_sixbit_pack_folded(name, nam) < 0) {
		fprintf(stderr, "'%s' cannot be written in SIXBIT\n", name);
		return -1;
	}
	if (t10_sixbit_pack_folded(extn, ext) < 0) {
		fprintf(stderr, "'%s' cannot be written in SIXBIT\n", extn);
		return -1;
	}
	/* an extension is 3 characters in the LEFT half of its word */
	*ext = (*ext >> 18) << 18;
	return 0;
}

void
fs_name_str(uint64_t w, char out[T10_SIXBIT_CHARS + 1])
{
	int i;

	t10_sixbit_unpack(w, out);
	for (i = T10_SIXBIT_CHARS - 1; i >= 0 && out[i] == ' '; i--)
		out[i] = '\0';
}

/*
 * The inverse of fs_parse_dir, and it has to stay the inverse: `manifest`
 * writes a name that a person then hands back to `ls` or `get`.  Octal, because
 * that is the only thing fs_parse_dir will read.
 */
char *
fs_dir_str(const struct fs_dirspec *d, char *out, size_t outsz)
{
	char nm[T10_SIXBIT_CHARS + 1];
	size_t k;
	unsigned i;

	if (!d->haveppn) {
		/* No PPN is the MFD, which really is called [1,1]: it is a
		 * directory on the structure and lists itself under that name. */
		snprintf(out, outsz, "[1,1]");
		return out;
	}
	snprintf(out, outsz, "[%llo,%llo", (unsigned long long)T10_LH(d->ppn),
		 (unsigned long long)T10_RH(d->ppn));
	for (i = 0; i < d->nsfd; i++) {
		k = strlen(out);
		if (k + 2 >= outsz)
			break;
		fs_name_str(d->sfd[i], nm);
		snprintf(out + k, outsz - k, ",%s", nm);
	}
	k = strlen(out);
	if (k + 2 <= outsz)
		snprintf(out + k, outsz - k, "]");
	return out;
}

void
fs_ext_str(uint64_t extword, char out[4])
{
	char six[T10_SIXBIT_CHARS + 1];
	int i;

	t10_sixbit_unpack(T10_LH(extword) << 18, six);
	memcpy(out, six, 3);
	out[3] = '\0';
	for (i = 2; i >= 0 && out[i] == ' '; i--)
		out[i] = '\0';
}

int
fs_dir_of(t10_str *st, const struct fs_dirspec *d, t10_loc *rib, const char *who)
{
	char err[T10_ERRSZ];
	t10_dirent e;
	t10_loc at;
	unsigned i;
	int r;

	/* HOMMFD is a structure-wide block number, so on a multi-unit structure
	 * it may name a block on a unit other than the one it was read from --
	 * and if that unit was not supplied, t10_sys_block says so by name. */
	if (t10_sys_block(st, st->mfd, &at, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: the MFD is not reachable: %s\n", who, err);
		return -1;
	}
	if (!d->haveppn) {
		*rib = at;
		return 0;
	}
	/* A UFD is named in the MFD by its PPN, in the name word -- by name
	 * only, because the source hedges on its extension.  See structure.h. */
	r = t10_dir_lookup_name(st, at, d->ppn, &e, err, sizeof err);
	if (r < 0) {
		fprintf(stderr, "t10fs %s: %s\n", who, err);
		return -1;
	}
	if (r == 0) {
		fprintf(stderr, "t10fs %s: no directory [%llo,%llo] on %s\n", who,
			(unsigned long long)T10_LH(d->ppn), (unsigned long long)T10_RH(d->ppn),
			st->strname);
		return -1;
	}
	at = e.rib;

	/*
	 * Then down through the sub-file directories.  Each is an ordinary
	 * directory file whose entry carries the extension SFD, so this is the
	 * same lookup at every level -- what makes it a nest rather than a tree
	 * is only that the depth is bounded.
	 */
	for (i = 0; i < d->nsfd; i++) {
		uint64_t ext;
		t10_rib rb;
		char nm[T10_SIXBIT_CHARS + 1];

		if (t10_sixbit_pack("SFD", &ext) < 0)
			return -1;
		ext = (ext >> 18) << 18;
		r = t10_dir_lookup(st, at, d->sfd[i], ext, &e, err, sizeof err);
		if (r < 0) {
			fprintf(stderr, "t10fs %s: %s\n", who, err);
			return -1;
		}
		fs_name_str(d->sfd[i], nm);
		if (r == 0) {
			fprintf(stderr, "t10fs %s: no sub-file directory %s.SFD in that "
					"directory\n",
				who, nm);
			return -1;
		}
		/* It must actually BE a directory.  A file called X.SFD that is
		 * not one would otherwise be walked as though it held entries. */
		if (t10_rib_read(st, e.rib, &rb, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs %s: %s\n", who, err);
			return -1;
		}
		if (!rb.isdir) {
			fprintf(stderr, "t10fs %s: %s.SFD is not a directory: RIPDIR is clear in "
					"its RIB\n",
				who, nm);
			return -1;
		}
		at = e.rib;
	}
	*rib = at;
	return 0;
}

int
cmd_ls(int argc, char **argv)
{
	t10_str st;
	t10_dirent *ents = NULL;
	const t10_pack *pk;
	struct fs_units u;
	struct fs_dirspec d;
	t10_loc dirrib, mfd;
	unsigned wpb = 0;
	char err[T10_ERRSZ];
	size_t n = 0, i;
	int c, lng = 0, trunc = 0, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&u, 0, sizeof u);
	memset(&d, 0, sizeof d);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:lu:")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'l':
			lng = 1;
			break;
		case 'u':
			if (fs_add_unit(&u, optarg, "ls") < 0)
				return 2;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1 && optind != argc - 2) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr,
			"usage: t10fs ls [-p packing] [-B words] [-l] [-u unit]... image [[p,pn,sfd...]]\n"
			"  With no [p,pn], lists the MFD -- the directories on the structure.\n"
			"  A PPN is octal, as TOPS-10 writes it; names after it are nested\n"
			"  sub-file directories, up to %d deep.\n"
			"  -u  another unit of the same structure, in any order\n",
			T10_MAXLVL);
		return 2;
	}
	if (optind == argc - 2) {
		const char *s = argv[optind + 1];
		int r = fs_parse_dir(&s, &d);

		if (r < 0)
			return 2;
		if (r == 0 || *s != '\0') {
			fprintf(stderr, "t10fs ls: '%s' is not a directory; expected [p,pn] or "
					"[p,pn,sfd,...]\n",
				argv[optind + 1]);
			return 2;
		}
	}
	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, "ls") < 0)
		return 1;
	if (fs_dir_of(&st, &d, &dirrib, "ls") < 0)
		goto out;
	if (t10_sys_block(&st, st.mfd, &mfd, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs ls: %s\n", err);
		goto out;
	}
	if ((ents = malloc(FS_MAXENT * sizeof *ents)) == NULL) {
		fprintf(stderr, "t10fs ls: out of memory\n");
		goto out;
	}
	if (t10_dir_read(&st, dirrib, ents, FS_MAXENT, &n, &trunc, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs ls: %s\n", err);
		goto out;
	}

	for (i = 0; i < n; i++) {
		char nm[T10_SIXBIT_CHARS + 1], ex[4];
		t10_rib rb;

		fs_ext_str(ents[i].ext, ex);
		/* The MFD names its entries by PPN, not by SIXBIT -- and [1,1]
		 * IS the MFD, so asking for it by name must print the same
		 * thing as asking for no directory at all. */
		if (dirrib.unit == mfd.unit && dirrib.blk == mfd.blk)
			printf("[%llo,%llo]", (unsigned long long)T10_LH(ents[i].nam),
			       (unsigned long long)T10_RH(ents[i].nam));
		else {
			fs_name_str(ents[i].nam, nm);
			printf("%s%s%s", nm, ex[0] ? "." : "", ex);
		}
		if (lng) {
			if (!ents[i].resolved) {
				/* Re-run the conversion for the REASON: a unit
				 * that was not supplied, the front of a unit, or
				 * past its end are three different things and
				 * only the conversion knows which. */
				t10_loc ignored;

				if (t10_cup_block(&st, T10_RH(ents[i].ext), &ignored, err,
						  sizeof err) < 0)
					printf("\t(%s)", err);
				else
					printf("\t(unresolved)");
			}
			else if (t10_rib_read(&st, ents[i].rib, &rb, err, sizeof err) < 0)
				printf("\t(RIB at unit %u block %llu unreadable)", ents[i].rib.unit,
				       (unsigned long long)ents[i].rib.blk);
			else if (st.nunits > 1)
				printf("\t%llu words\t%llu blocks\tunit %u RIB %llu%s",
				       (unsigned long long)rb.siz, (unsigned long long)rb.alc,
				       ents[i].rib.unit, (unsigned long long)ents[i].rib.blk,
				       rb.isdir ? "\tdir" : "");
			else
				printf("\t%llu words\t%llu blocks\tRIB %llu%s",
				       (unsigned long long)rb.siz, (unsigned long long)rb.alc,
				       (unsigned long long)ents[i].rib.blk, rb.isdir ? "\tdir" : "");
		}
		printf("\n");
	}
	if (trunc)
		fprintf(stderr, "t10fs ls: stopped at %d entries; the directory holds more\n", FS_MAXENT);
	rc = 0;
out:
	free(ents);
	t10_str_close(&st);
	return rc;
}

/* shared by cat and get */
struct outctx {
	t10_str *st;
	FILE *fp;
	const t10_pack *outpack;
	uint64_t left; /* words still wanted */
	int ascii;
	int failed;
};

static int
outcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct outctx *c = ctx;
	unsigned wpb = c->st->units[0].im.wpb;
	uint8_t *buf = NULL;
	unsigned i, take;
	int rc = 0;

	(void)at;
	(void)index;
	if (c->left == 0)
		return 1;
	take = c->left < wpb ? (unsigned)c->left : wpb;

	if (c->ascii) {
		for (i = 0; i < take; i++) {
			char a[T10_ASCII7_CHARS + 1];
			int k;

			t10_ascii7_unpack(w[i], a);
			for (k = 0; k < T10_ASCII7_CHARS; k++)
				if (a[k] != '\0') /* NUL is padding, not text */
					fputc(a[k], c->fp);
		}
	}
	else {
		size_t nb = t10_pack_bytes(c->outpack, take);

		if ((buf = malloc(nb)) == NULL) {
			c->failed = 1;
			return 1;
		}
		t10_put_words(c->outpack, buf, w, take);
		if (fwrite(buf, 1, nb, c->fp) != nb) {
			fprintf(stderr, "t10fs: write failed: %s\n", strerror(errno));
			c->failed = 1;
			rc = 1;
		}
		free(buf);
	}
	c->left -= take;
	return rc || c->left == 0;
}

static int
copy_out(int argc, char **argv, int to_host)
{
	t10_str st;
	const t10_pack *pk, *outpack;
	struct fs_units u;
	const char *who = to_host ? "get" : "cat";
	const char *spec, *s;
	struct fs_dirspec d;
	uint64_t nam, ext;
	t10_loc dirrib;
	unsigned wpb = 0;
	char err[T10_ERRSZ];
	struct outctx c;
	t10_dirent e;
	t10_rib rb;
	int ascii = 0, force = 0, cc, rc = 1, want;

	pk = outpack = t10_pack_for(T10_PACK_LE64);
	memset(&u, 0, sizeof u);
	memset(&d, 0, sizeof d);
	optind = 1;
	while ((cc = getopt(argc, argv, "p:P:B:afu:")) != -1) {
		switch (cc) {
		case 'u':
			if (fs_add_unit(&u, optarg, who) < 0)
				return 2;
			break;
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'P':
			if ((outpack = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'a':
			ascii = 1;
			break;
		case 'f':
			force = 1;
			break;
		default:
			goto usage;
		}
	}
	want = to_host ? 3 : 2;
	if (optind != argc - want) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		if (to_host)
			fprintf(stderr, "usage: t10fs get [-p packing] [-P outpacking] [-a] [-f] "
					"image [p,pn]NAME.EXT hostfile\n"
					"  Writes the file's 36-bit words in the -P packing "
					"(default le64).\n"
					"  -a  write the 7-bit ASCII text instead (lossy: a word is "
					"not five characters)\n"
					"  -f  overwrite an existing hostfile\n");
		else
			fprintf(stderr, "usage: t10fs cat [-p packing] [-u unit]... image "
					"[p,pn]NAME.EXT\n"
					"  Prints the file as 7-bit ASCII text.\n");
		return 2;
	}

	spec = argv[optind + 1];
	s = spec;
	if (fs_parse_dir(&s, &d) < 0)
		return 2;
	if (fs_parse_name(s, &nam, &ext) < 0)
		return 2;

	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, who) < 0)
		return 1;
	if (fs_dir_of(&st, &d, &dirrib, who) < 0)
		goto out;

	switch (t10_dir_lookup(&st, dirrib, nam, ext, &e, err, sizeof err)) {
	case -1:
		fprintf(stderr, "t10fs %s: %s\n", who, err);
		goto out;
	case 0:
		fprintf(stderr, "t10fs %s: no file %s in that directory\n", who, spec);
		goto out;
	}
	if (t10_rib_read(&st, e.rib, &rb, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: %s\n", who, err);
		goto out;
	}

	memset(&c, 0, sizeof c);
	c.st = &st;
	c.outpack = outpack;
	c.left = rb.siz;
	c.ascii = to_host ? ascii : 1;
	c.fp = stdout;
	if (to_host) {
		const char *out = argv[optind + 2];

		if (!force && access(out, F_OK) == 0) {
			fprintf(stderr, "t10fs get: %s exists (use -f to overwrite)\n", out);
			goto out;
		}
		if ((c.fp = fopen(out, "wb")) == NULL) {
			fprintf(stderr, "t10fs get: %s: %s\n", out, strerror(errno));
			goto out;
		}
	}

	if (t10_file_walk(&st, e.rib, outcb, &c, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs %s: %s\n", who, err);
		if (to_host)
			fclose(c.fp);
		goto out;
	}
	if (to_host) {
		if (fclose(c.fp) != 0) {
			fprintf(stderr, "t10fs get: %s\n", strerror(errno));
			goto out;
		}
		fprintf(stderr, "%llu words\n", (unsigned long long)(rb.siz - c.left));
	}
	if (c.failed)
		goto out;
	rc = 0;
out:
	t10_str_close(&st);
	return rc;
}

int
cmd_cat(int argc, char **argv)
{
	return copy_out(argc, argv, 0);
}

int
cmd_get(int argc, char **argv)
{
	return copy_out(argc, argv, 1);
}

int
cmd_free(int argc, char **argv)
{
	t10_str st;
	const t10_pack *pk;
	struct fs_units u;
	uint64_t total = 0, freeclu = 0;
	unsigned wpb = 0, nunits = 0;
	char err[T10_ERRSZ];
	int c, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:u:")) != -1) {
		switch (c) {
		case 'u':
			if (fs_add_unit(&u, optarg, "free") < 0)
				return 2;
			break;
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr, "usage: t10fs free [-p packing] [-B words] [-u unit]... image\n");
		return 2;
	}
	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, "free") < 0)
		return 1;

	printf("structure     %s, %u unit%s\n", st.strname, st.nunits, st.nunits == 1 ? "" : "s");
	for (c = 0; (unsigned)c < st.nunits; c++) {
		printf("  unit %-2d     %s, %llu blocks", c, st.units[c].unitname,
		       (unsigned long long)st.units[c].nblocks);
		if (st.units[c].missing)
			printf(" (%llu absent from the file)",
			       (unsigned long long)st.units[c].missing);
		printf("\n");
	}
	printf("cluster       %llu blocks\n", (unsigned long long)st.bpc);
	printf("SAT           %llu blocks of %llu words, %llu clusters each, per unit\n",
	       (unsigned long long)st.spu, (unsigned long long)st.wps, (unsigned long long)st.cps);
	if (t10_sat_count(&st, &total, &freeclu, &nunits, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs free: %s\n", err);
		goto out;
	}
	if (nunits != st.nunits)
		printf("NOTE          SAT.SYS accounted for %u unit%s of %u\n", nunits,
		       nunits == 1 ? "" : "s", st.nunits);
	printf("clusters      %llu total, %llu free, %llu in use\n", (unsigned long long)total,
	       (unsigned long long)freeclu, (unsigned long long)(total - freeclu));
	printf("blocks        %llu total, %llu free (%.1f%%)\n",
	       (unsigned long long)(total * st.bpc), (unsigned long long)(freeclu * st.bpc),
	       total ? 100.0 * (double)freeclu / (double)total : 0.0);
	rc = 0;
out:
	t10_str_close(&st);
	return rc;
}
