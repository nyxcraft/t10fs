/*
 * t10fs sixbit -- encode and decode the character packings, without an image.
 * t10fs poke   -- write words into an image.
 *
 * `sixbit` exists so the encodings can be exercised and debugged on their own,
 * and so the test suite can assert them without needing a fixture.
 *
 * `poke` is a word-level editor.  It knows nothing about the TOPS-10 file
 * structure -- no HOM block, no RIB, no allocation table -- and it is not a
 * filesystem writer: it will happily write a word that makes no sense to any
 * monitor.  It exists because the test suite has to be able to build its own
 * fixtures with sh and coreutils, and because a corruption fuzzer needs a way
 * to place a specific bad value at a specific word.  Every word it touches is
 * reported old -> new, and -n shows the change without making it.
 *
 * usage: t10fs sixbit [-a] [-f] -e string...
 *        t10fs sixbit [-a] -d word...
 *        t10fs poke [-p packing] [-B words] [-n] image block:word value...
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

static int
sixbit_usage(void)
{
	fprintf(stderr, "usage: t10fs sixbit [-a] [-f] -e string...   encode\n"
			"       t10fs sixbit [-a]      -d word...     decode\n"
			"  -a  7-bit ASCII (5 characters per word) instead of SIXBIT\n"
			"  -f  fold case when encoding SIXBIT, which has no lowercase\n");
	return 2;
}

int
cmd_sixbit(int argc, char **argv)
{
	int c, i, ascii = 0, fold = 0, mode = 0;

	optind = 1;
	while ((c = getopt(argc, argv, "afed")) != -1) {
		switch (c) {
		case 'a':
			ascii = 1;
			break;
		case 'f':
			fold = 1;
			break;
		case 'e':
		case 'd':
			if (mode && mode != c) {
				fprintf(stderr, "t10fs sixbit: -e and -d are exclusive\n");
				return 2;
			}
			mode = c;
			break;
		default:
			return sixbit_usage();
		}
	}
	if (!mode || optind >= argc)
		return sixbit_usage();
	if (fold && (ascii || mode == 'd')) {
		fprintf(stderr, "t10fs sixbit: -f applies only to encoding SIXBIT\n");
		return 2;
	}

	for (i = optind; i < argc; i++) {
		uint64_t w;

		if (mode == 'e') {
			int ok = ascii ? t10_ascii7_pack(argv[i], &w)
				       : (fold ? t10_sixbit_pack_folded(argv[i], &w)
					       : t10_sixbit_pack(argv[i], &w));

			if (ok < 0) {
				fprintf(stderr, "t10fs sixbit: '%s' cannot be represented in %s%s\n",
					argv[i], ascii ? "5 characters of 7-bit ASCII" : "SIXBIT",
					!ascii && !fold ? " (SIXBIT has no lowercase; -f folds case)" : "");
				return 1;
			}
			printf("%012llo  %06llo,,%06llo  %s\n", (unsigned long long)w,
			       (unsigned long long)T10_LH(w), (unsigned long long)T10_RH(w), argv[i]);
		}
		else {
			char buf[T10_SIXBIT_CHARS + 1];

			if (parse_word(argv[i], &w) < 0)
				return 1;
			if (ascii)
				t10_ascii7_render(w, buf);
			else
				t10_sixbit_unpack(w, buf);
			printf("%012llo  |%s|\n", (unsigned long long)w, buf);
		}
	}
	return 0;
}

/* "block:word", both decimal.  A bare "block" means word 0. */
static int
parse_where(const char *s, uint64_t *blk, uint64_t *word)
{
	const char *colon = strchr(s, ':');
	char head[64];
	size_t n;

	if (!colon) {
		if (parse_count(s, blk) < 0) {
			fprintf(stderr, "'%s' is not a block[:word] location\n", s);
			return -1;
		}
		*word = 0;
		return 0;
	}
	n = (size_t)(colon - s);
	if (n == 0 || n >= sizeof head) {
		fprintf(stderr, "'%s' is not a block[:word] location\n", s);
		return -1;
	}
	memcpy(head, s, n);
	head[n] = '\0';
	if (parse_count(head, blk) < 0 || parse_count(colon + 1, word) < 0) {
		fprintf(stderr, "'%s' is not a block[:word] location\n", s);
		return -1;
	}
	return 0;
}

int
cmd_poke(int argc, char **argv)
{
	t10_image im;
	const t10_pack *pk;
	uint64_t *words = NULL, *vals = NULL;
	uint64_t blk, word, i, nvals;
	unsigned wpb = T10_WORDS_PER_BLOCK;
	char err[T10_ERRSZ];
	int c, dry = 0, rc = 1, opened = 0;

	pk = t10_pack_for(T10_PACK_LE64);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:n")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'n':
			dry = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind > argc - 3) {
	usage:
		fprintf(stderr, "usage: t10fs poke [-p packing] [-B words] [-n] image block[:word] value...\n"
				"  -n  show the change without making it\n"
				"\n"
				"A value is octal by default; 0x hex, d:123 decimal, lh,,rh halves,\n"
				"sixbit:NAME or ascii:HELLO.  Values are written to consecutive words.\n"
				"This writes words, not files: it knows nothing about the structure.\n");
		return 2;
	}
	if (parse_where(argv[optind + 1], &blk, &word) < 0)
		return 2;

	nvals = (uint64_t)(argc - optind - 2);
	if ((vals = malloc((size_t)nvals * sizeof *vals)) == NULL) {
		fprintf(stderr, "t10fs poke: out of memory\n");
		return 1;
	}
	for (i = 0; i < nvals; i++)
		if (parse_word(argv[optind + 2 + (int)i], &vals[i]) < 0)
			goto out;

	if (t10_image_open(&im, argv[optind], pk, wpb, !dry, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs poke: %s\n", err);
		goto out;
	}
	opened = 1;

	if (word >= im.wpb) {
		fprintf(stderr, "t10fs poke: word %llu is past the end of a %u-word block\n",
			(unsigned long long)word, im.wpb);
		goto out;
	}
	/* Bound the whole run before writing any of it, so a run that would fall
	 * off the end changes nothing rather than half of what was asked. */
	if (blk >= im.nblocks || nvals > (im.nblocks - blk) * im.wpb - word) {
		fprintf(stderr, "t10fs poke: %llu word%s from block %llu word %llu runs past "
				"the end of %s (%llu blocks of %u words)\n",
			(unsigned long long)nvals, nvals == 1 ? "" : "s",
			(unsigned long long)blk, (unsigned long long)word, im.path,
			(unsigned long long)im.nblocks, im.wpb);
		goto out;
	}

	if ((words = malloc(im.wpb * sizeof *words)) == NULL) {
		fprintf(stderr, "t10fs poke: out of memory\n");
		goto out;
	}

	for (i = 0; i < nvals;) {
		uint64_t b = blk + (word + i) / im.wpb;
		uint64_t w = (word + i) % im.wpb;
		uint64_t n = 0;

		if (t10_image_read_block(&im, b, words, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs poke: %s\n", err);
			goto out;
		}
		while (w + n < im.wpb && i + n < nvals) {
			printf("%llu:%llu  %012llo -> %012llo\n", (unsigned long long)b,
			       (unsigned long long)(w + n), (unsigned long long)words[w + n],
			       (unsigned long long)vals[i + n]);
			words[w + n] = vals[i + n];
			n++;
		}
		if (!dry && t10_image_write_block(&im, b, words, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs poke: %s\n", err);
			goto out;
		}
		i += n;
	}
	if (dry)
		printf("(-n: nothing was written)\n");
	rc = 0;
out:
	free(words);
	free(vals);
	if (opened && t10_image_close_checked(&im) < 0 && !dry && rc == 0) {
		fprintf(stderr, "t10fs poke: closing the image failed: %s -- the write "
				"may not have reached the disk\n",
			strerror(errno));
		rc = 1;
	}
	return rc;
}
