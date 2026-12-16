/*
 * cmd_write.c -- `t10fs put` and `t10fs del`.
 *
 *   t10fs put [opts] image [p,pn]NAME.EXT hostfile
 *   t10fs del [opts] image [p,pn]NAME.EXT
 *
 * The first commands in this project that change a filesystem.  They assemble
 * nothing: every store goes through write.c, which is the one mutation path.
 * These two front ends parse arguments, read the host file, and get out of the
 * way -- if a third one ever wants to make a file it calls t10_wr_put too.
 *
 * `put` reads WORDS, the mirror of `get`.  A host file is bytes and a TOPS-10
 * file is 36-bit words, and no byte string is a word sequence until somebody
 * says which packing -- so `-p` says, defaulting to the image's own.  `-a`
 * takes the host file as text and packs it 5 characters to a word in 7-bit
 * ASCII, which is what makes `put` and `cat` inverses for text.
 *
 * WORK ON A COPY.  These write to the image you name.  There is no undo, the
 * blocks of a deleted file are deliberately not overwritten, and the reference
 * structure is not something to experiment on -- see docs/validation.md.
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
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

/* A file's worth of host bytes. */
static uint8_t *
slurp(const char *path, size_t *n, const char *who)
{
	uint8_t *buf = NULL, *nb;
	size_t cap = 0, got = 0;
	FILE *fp = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");

	if (fp == NULL) {
		fprintf(stderr, "t10fs %s: %s: %s\n", who, path, strerror(errno));
		return NULL;
	}
	for (;;) {
		size_t r;

		if (got == cap) {
			cap = cap ? cap * 2 : 65536;
			if ((nb = realloc(buf, cap)) == NULL) {
				fprintf(stderr, "t10fs %s: out of memory\n", who);
				free(buf);
				if (fp != stdin)
					fclose(fp);
				return NULL;
			}
			buf = nb;
		}
		r = fread(buf + got, 1, cap - got, fp);
		got += r;
		if (r == 0)
			break;
	}
	if (ferror(fp)) {
		fprintf(stderr, "t10fs %s: %s: %s\n", who, path, strerror(errno));
		free(buf);
		if (fp != stdin)
			fclose(fp);
		return NULL;
	}
	if (fp != stdin)
		fclose(fp);
	*n = got;
	return buf;
}

/*
 * Host bytes into 36-bit words.  Two readings, and which one is meant is not
 * discoverable from the bytes -- so it is an option, not a guess:
 *
 *   words   the bytes ARE a packed word sequence (the `get` default), so a
 *           get/put round trip is the identity.
 *   ascii   the bytes are text, packed five 7-bit characters to a word, which
 *           is what `cat` reads back.
 */
static uint64_t *
to_words(const uint8_t *b, size_t nb, const t10_pack *pk, int ascii, uint64_t *nw,
	 const char *who)
{
	uint64_t *w;
	size_t n, i;

	if (ascii) {
		n = (nb + T10_ASCII7_CHARS - 1) / T10_ASCII7_CHARS;
		if (n == 0)
			n = 0;
		if ((w = calloc(n ? n : 1, sizeof *w)) == NULL) {
			fprintf(stderr, "t10fs %s: out of memory\n", who);
			return NULL;
		}
		for (i = 0; i < n; i++) {
			char five[T10_ASCII7_CHARS + 1];
			size_t k;

			for (k = 0; k < T10_ASCII7_CHARS; k++) {
				size_t o = i * T10_ASCII7_CHARS + k;

				five[k] = o < nb ? (char)b[o] : '\0';
			}
			five[T10_ASCII7_CHARS] = '\0';
			if (t10_ascii7_pack(five, &w[i]) < 0) {
				fprintf(stderr, "t10fs %s: byte %llu is not 7-bit ASCII\n", who,
					(unsigned long long)(i * T10_ASCII7_CHARS));
				free(w);
				return NULL;
			}
		}
		*nw = n;
		return w;
	}

	/* A packed word sequence has to be a whole number of groups, or the
	 * trailing partial group is a word nobody can decode.  Refused rather
	 * than padded: padding invents data. */
	if (nb % pk->bytes != 0) {
		fprintf(stderr, "t10fs %s: %llu bytes is not a whole number of %s groups (%u bytes "
				"per %u words) -- use -a if this is text\n",
			who, (unsigned long long)nb, pk->name, pk->bytes, pk->words);
		return NULL;
	}
	n = nb / pk->bytes * pk->words;
	if ((w = calloc(n ? n : 1, sizeof *w)) == NULL) {
		fprintf(stderr, "t10fs %s: out of memory\n", who);
		return NULL;
	}
	t10_get_words(pk, b, w, n);
	*nw = n;
	return w;
}

/*
 * -m, the protection.  Nine bits, and what they MEAN depends on whether the
 * thing being written is a directory -- see t10fs.h.  Read as octal always,
 * because that is how TOPS-10 writes it and how DIRECT prints it: <055>.
 */
/*
 * -S: the APR serial of the processor the structure is FOR, into RIBUNI.
 *
 * Octal like everything else a PDP-10 writes, and bounded by the right half it
 * has to fit in.  There is deliberately NO DEFAULT -- see t10_wr_set_apr.
 */
static int
opt_apr(const char *s, uint64_t *out, const char *who)
{
	uint64_t v;

	if (parse_u64_base(s, 8, &v) < 0 || v == 0 || v > T10_UNI_APR) {
		fprintf(stderr,
			"t10fs %s: -S wants an APR serial in octal, 1..%llo -- a SIMH KS10\n"
			"  announces its own at every boot as `CTY system 4097` (octal 10001)\n",
			who, (unsigned long long)T10_UNI_APR);
		return -1;
	}
	*out = v;
	return 0;
}

static int
opt_prot(const char *s, uint64_t *out, const char *who)
{
	char *end;
	unsigned long v;

	errno = 0;
	v = strtoul(s, &end, 8);
	if (errno != 0 || end == s || *end != '\0' || v > 0777) {
		fprintf(stderr, "t10fs %s: '%s' is not a protection: three octal digits\n", who,
			s);
		return -1;
	}
	*out = (uint64_t)v;
	return 0;
}

static int
run(int argc, char **argv, int doput)
{
	const char *who = doput ? "put" : "del";
	const t10_pack *pk, *inpack = NULL;
	struct fs_dirspec d;
	struct fs_units u;
	uint64_t nam, ext, *w = NULL, nw = 0;
	uint8_t *bytes = NULL;
	size_t nbytes = 0;
	unsigned wpb = 0;
	uint64_t prot = T10_PRVFIL;
	uint64_t apr = 0; /* -S; 0 leaves RIBUNI blank */
	char err[T10_ERRSZ];
	const char *spec, *s;
	t10_loc dirrib, rib;
	t10_str st;
	int c, ascii = 0, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&st, 0, sizeof st);
	memset(&u, 0, sizeof u);
	memset(&d, 0, sizeof d);
	optind = 1;
	while ((c = getopt(argc, argv, doput ? "p:P:B:u:m:S:a" : "p:B:u:")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'P':
			if ((inpack = opt_pack(optarg)) == NULL)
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
		case 'm':
			if (opt_prot(optarg, &prot, who) < 0)
				return 2;
			break;
		case 'S':
			if (opt_apr(optarg, &apr, who) < 0)
				return 2;
			break;
		case 'a':
			ascii = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - (doput ? 3 : 2)) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		if (doput)
			fprintf(stderr,
				"usage: t10fs put [-p packing] [-P packing] [-B words] [-u unit]... "
				"[-m prot] [-a]\n"
				"                 image [p,pn]NAME.EXT hostfile\n"
				"  Writes a file into an existing directory.  DESTRUCTIVE:\n"
				"  work on a copy.\n"
				"  -P  packing of the HOST file (default: the image's)\n"
				"  -m  protection, three octal digits (default 057, PRVFIL).\n"
				"  -S  APR serial of the processor this pack is FOR, octal, into RIBUNI.\n"
				"      No default: a pack can move to another machine, and the\n"
				"      monitor blanks the word when the serial disagrees.  A SIMH\n"
				"      KS10 prints its own at boot -- `CTY system 4097` is 10001.\n"
				"      Files in SYS: want 055 -- readable by everyone -- or\n"
				"      TOPS-10 refuses to run them for anyone but [1,*].\n"
				"  -a  the host file is text; pack it 5 characters to a word\n"
				"  A hostfile of - reads standard input.\n");
		else
			fprintf(stderr,
				"usage: t10fs del [-p packing] [-B words] [-u unit]... "
				"image [p,pn]NAME.EXT\n"
				"  Frees the file's clusters and clears its directory entry.\n"
				"  DESTRUCTIVE: work on a copy.  The blocks are not erased.\n");
		return 2;
	}
	if (inpack == NULL)
		inpack = pk;

	spec = argv[optind + 1];
	s = spec;
	if (fs_parse_dir(&s, &d) < 0)
		return 2;
	if (!d.haveppn) {
		fprintf(stderr, "t10fs %s: name a directory: %s needs [p,pn]NAME.EXT\n", who, who);
		return 2;
	}
	if (fs_parse_name(s, &nam, &ext) < 0)
		return 2;

	if (doput) {
		if ((bytes = slurp(argv[optind + 2], &nbytes, who)) == NULL)
			return 1;
		if ((w = to_words(bytes, nbytes, inpack, ascii, &nw, who)) == NULL) {
			free(bytes);
			return 1;
		}
	}

	if (fs_open_str(&u, argv[optind], pk, wpb, 1, &st, who) < 0)
		goto out;
	t10_wr_set_apr(&st, apr);
	if (fs_dir_of(&st, &d, &dirrib, who) < 0)
		goto out;

	if (doput) {
		if (t10_wr_put(&st, dirrib, d.ppn, nam, ext, prot, w, nw, &rib, err, sizeof err) <
		    0) {
			fprintf(stderr, "t10fs put: %s: %s\n", spec, err);
			goto out;
		}
		printf("%s: %llu words, RIB at unit %u block %llu\n", spec, (unsigned long long)nw,
		       rib.unit, (unsigned long long)rib.blk);
	}
	else {
		if (t10_wr_delete(&st, dirrib, nam, ext, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs del: %s: %s\n", spec, err);
			goto out;
		}
	}
	rc = 0;
out:
	free(bytes);
	free(w);
	if (t10_str_close_checked(&st) < 0)
		fprintf(stderr, "t10fs %s: closing the image failed: %s -- "
				"the structure may be short\n",
			who, strerror(errno));
	return rc;
}

/*
 * `t10fs cksum image word...` -- the retrieval pointer checksum of a word,
 * with the fold width taken from that structure's HOMCKP.
 *
 * Exposed as a subcommand for the same reason `sixbit` is: the primitive is
 * testable on its own, so the suite can check the arithmetic against values
 * worked out by hand from CHKST1 rather than only against whatever the writer
 * happens to produce.  A test that can only compare the code to itself is not
 * a test of the algorithm.
 */
int
cmd_cksum(int argc, char **argv)
{
	struct fs_units u;
	const t10_pack *pk;
	unsigned wpb = 0;
	t10_str st;
	int c, i, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&st, 0, sizeof st);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:")) != -1) {
		switch (c) {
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
	if (optind >= argc - 1) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr, "usage: t10fs cksum [-p packing] [-B words] image word...\n"
				"  The folded checksum a retrieval pointer carries, using the\n"
				"  structure's own HOMCKP field width.  Words are octal by\n"
				"  default, like every other word value here.\n");
		return 2;
	}
	if (fs_open_str(&u, argv[optind], pk, wpb, 0, &st, "cksum") < 0)
		return 1;
	for (i = optind + 1; i < argc; i++) {
		uint64_t v;

		if (parse_word(argv[i], &v) < 0) {
			fprintf(stderr, "t10fs cksum: '%s' is not a word value\n", argv[i]);
			goto out;
		}
		printf("%llo\n", (unsigned long long)t10_wr_cksum(&st, v));
	}
	rc = 0;
out:
	t10_str_close(&st); /* read-only: a close failure loses nothing */
	return rc;
}

/*
 * `t10fs mkdir image [p,pn]` makes a UFD; `[p,pn,NAME]` makes an SFD inside it.
 * The directory spec says which, which is why there is no switch: `[1,4]` names
 * a user file directory and `[1,4,SUB]` names a sub-file directory of it, and
 * that is already how every other command here reads those.
 *
 * A UFD is entered in the MFD under its PPN and its RIB calls itself by that
 * PPN with SIXBIT UFD for an extension; an SFD is entered under its SIXBIT name
 * with SIXBIT SFD.  COMMOD hedges -- "UFD IN SIXBIT (USUALLY)" -- which is why
 * the reader looks directories up by name alone; this writes the usual thing,
 * because writing the unusual thing on purpose would be strange.
 */
int
cmd_mkdir(int argc, char **argv)
{
	struct fs_dirspec d, parent;
	struct fs_units u;
	const t10_pack *pk;
	uint64_t nam, ext, ribnam, ribext, parentppn, prot = T10_PRVUFD;
	uint64_t apr = 0; /* -S; 0 leaves RIBUNI blank */
	unsigned wpb = 0;
	char err[T10_ERRSZ], buf[64];
	t10_loc prib, rib;
	t10_str st;
	const char *s;
	int c, r, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&st, 0, sizeof st);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:u:m:S:")) != -1) {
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
			if (fs_add_unit(&u, optarg, "mkdir") < 0)
				return 2;
			break;
		case 'm':
			if (opt_prot(optarg, &prot, "mkdir") < 0)
				return 2;
			break;
		case 'S':
			if (opt_apr(optarg, &apr, "mkdir") < 0)
				return 2;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 2) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr, "usage: t10fs mkdir [-p packing] [-B words] [-u unit]... "
				"[-m prot]\n"
				"                   image [p,pn] | [p,pn,NAME]\n"
				"  [p,pn]        a user file directory, in the MFD\n"
				"  [p,pn,NAME]   a sub-file directory of [p,pn]\n"
				"  -m  protection, three octal digits (default 775, PRVUFD).\n"
				"  -S  APR serial of the processor this pack is FOR, octal, into RIBUNI.\n"
				"      No default: a pack can move to another machine, and the\n"
				"      monitor blanks the word when the serial disagrees.  A SIMH\n"
				"      KS10 prints its own at boot -- `CTY system 4097` is 10001.\n"
				"      A directory's nine bits are three sets of capability\n"
				"      bits, not three access levels -- see t10fs.h.\n"
				"  DESTRUCTIVE: work on a copy.  It does not create a\n"
				"  STRUCTURE -- that needs geometry this deliberately lacks.\n");
		return 2;
	}
	s = argv[optind + 1];
	if ((r = fs_parse_dir(&s, &d)) < 0)
		return 2;
	if (r == 0 || *s != '\0' || !d.haveppn) {
		fprintf(stderr, "t10fs mkdir: '%s' is not [p,pn] or [p,pn,NAME]\n",
			argv[optind + 1]);
		return 2;
	}

	/* The parent is everything but the last component. */
	parent = d;
	if (d.nsfd > 0) {
		parent.nsfd = d.nsfd - 1;
		parentppn = d.ppn;
		ribnam = nam = d.sfd[d.nsfd - 1];
		if (t10_sixbit_pack("SFD", &ext) < 0)
			return 1;
	}
	else {
		memset(&parent, 0, sizeof parent);   /* no PPN: the MFD */
		parentppn = (UINT64_C(1) << 18) | 1; /* the MFD is [1,1] */
		ribnam = nam = d.ppn;
		if (t10_sixbit_pack("UFD", &ext) < 0)
			return 1;
	}
	ext = (ext >> 18) << 18; /* an extension lives in the LEFT half */
	ribext = ext;

	if (fs_open_str(&u, argv[optind], pk, wpb, 1, &st, "mkdir") < 0)
		return 1;
	t10_wr_set_apr(&st, apr);
	if (fs_dir_of(&st, &parent, &prib, "mkdir") < 0)
		goto out;
	if (t10_wr_mkdir(&st, prib, parentppn, nam, ext, ribnam, ribext, prot, &rib, err,
			 sizeof err) <
	    0) {
		fprintf(stderr, "t10fs mkdir: %s: %s\n", argv[optind + 1], err);
		goto out;
	}
	printf("%s: RIB at unit %u block %llu\n", fs_dir_str(&d, buf, sizeof buf), rib.unit,
	       (unsigned long long)rib.blk);
	rc = 0;
out:
	if (t10_str_close_checked(&st) < 0)
		fprintf(stderr, "t10fs mkdir: closing the image failed: %s -- "
				"the structure may be short\n",
			strerror(errno));
	return rc;
}

int
cmd_put(int argc, char **argv)
{
	return run(argc, argv, 1);
}

int
cmd_del(int argc, char **argv)
{
	return run(argc, argv, 0);
}
