/*
 * cmd_tape.c -- `t10fs tape`, the container layer for magtape images.
 *
 *   t10fs tape [-p packing] image.tap            list the record structure
 *   t10fs tape [-p packing] -r N image.tap       print record N as 36-bit words
 *   t10fs tape [-p packing] -r N -o file .tap    write record N's words out
 *
 * THIS IS A CONTAINER READER, NOT AN ARCHIVE READER.  A SIMH `.tap` file is a
 * sequence of records with their lengths on both sides; what those records MEAN
 * is a format on top, and `t10fs saveset` is the one that knows about BACKUP.
 * The distinction is the same one the disk side draws between image.c and
 * structure.c, and it is worth keeping: the framing can be read and checked
 * exactly, and an archive layered on it can be wrong without making it wrong.
 *
 * The framing itself is in tape.c, which `saveset` reads through as well.
 *
 * A record is BYTES, and its words depend on the packing, which is a property
 * of how the tape was written and not discoverable from it.  `core` is the
 * default here rather than `le64`, because five 8-bit frames per word is the
 * magtape convention and `le64` is a disk-image container.  See
 * docs/word-packing.md.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h" /* T10_ERRSZ */
#include "tape.h"
#include "t10pack.h"
#include "t10text.h"
#include "t10fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

static void
show(const t10_tape *t)
{
	if (t->mark) {
		printf("%6ld  tape mark\n", t->n);
		return;
	}
	printf("%6ld  %8lu bytes", t->n, (unsigned long)t->len);
	if (t->err)
		printf("  ERROR RECORD");
	if (t->mismatch)
		printf("  TRAILING LENGTH %lu DISAGREES", (unsigned long)(t->tail & 0x00FFFFFFu));
	printf("\n");
}

int
cmd_tape(int argc, char **argv)
{
	const t10_pack *pk = t10_pack_for(T10_PACK_CORE);
	const char *outpath = NULL;
	uint64_t bytes = 0;
	uint32_t minlen = 0xFFFFFFFFu, maxlen = 0;
	long want = -1, marks = 0, bad = 0, nrec = 0;
	char err[T10_ERRSZ];
	t10_tape tp;
	int c, verbose = 0, rc = 1, r;

	memset(&tp, 0, sizeof tp);
	optind = 1;
	while ((c = getopt(argc, argv, "p:r:o:v")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'r': {
			uint64_t v;

			if (parse_count(optarg, &v) < 0 || v > 0x7FFFFFFF) {
				fprintf(stderr, "t10fs tape: '%s' is not a record number\n", optarg);
				return 2;
			}
			want = (long)v;
			break;
		}
		case 'o':
			outpath = optarg;
			break;
		case 'v':
			verbose = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1) {
	usage:
		fprintf(stderr,
			"usage: t10fs tape [-p packing] [-v] image.tap\n"
			"       t10fs tape [-p packing] -r N [-o file] image.tap\n"
			"  Reads SIMH .tap record framing.  The DEFAULT PACKING IS core,\n"
			"  five frames per word, which is the magtape convention -- le64 is\n"
			"  a disk-image container.\n"
			"  -r N  print record N as 36-bit words (-o writes them instead)\n"
			"  -v    list every record, not just the summary\n"
			"  This reads the container only.  For a BACKUP save set, which is a\n"
			"  format layered on these records, see `t10fs saveset`.\n");
		return 2;
	}
	if (t10_tape_open(&tp, argv[optind], err, sizeof err) < 0) {
		fprintf(stderr, "t10fs tape: %s\n", err);
		return 1;
	}

	if (verbose && want < 0)
		printf("record       length\n");

	while ((r = t10_tape_next(&tp, err, sizeof err)) == 1) {
		if (want >= 0) {
			if (tp.n == want)
				break;
			continue;
		}
		if (verbose)
			show(&tp);
		if (tp.mark) {
			marks++;
			continue;
		}
		nrec++;
		bytes += tp.len;
		if (tp.len < minlen)
			minlen = tp.len;
		if (tp.len > maxlen)
			maxlen = tp.len;
		if (tp.mismatch || tp.err)
			bad++;
	}
	if (r < 0) {
		fprintf(stderr, "t10fs tape: %s\n", err);
		goto out;
	}

	if (want < 0) {
		printf("%ld record%s, %ld tape mark%s, %llu bytes of data\n", nrec,
		       nrec == 1 ? "" : "s", marks, marks == 1 ? "" : "s",
		       (unsigned long long)bytes);
		if (maxlen) {
			printf("record length %lu", (unsigned long)minlen);
			if (minlen != maxlen)
				printf(" to %lu", (unsigned long)maxlen);
			/* A record that divides exactly by the packing is a record
			 * of WORDS, which is the thing worth knowing before trying
			 * to read one. */
			if (minlen == maxlen && maxlen % pk->bytes == 0)
				printf(" = %lu %s words",
				       (unsigned long)(maxlen / pk->bytes * pk->words), pk->name);
			printf("\n");
		}
		if (bad)
			printf("%ld record%s with a length disagreement or an error flag\n", bad,
			       bad == 1 ? "" : "s");
		rc = bad ? 1 : 0;
		goto out;
	}

	if (r == 0 || tp.n != want) {
		fprintf(stderr, "t10fs tape: there is no record %ld; the tape has %ld\n", want,
			tp.n + 1);
		goto out;
	}
	if (tp.mark) {
		printf("record %ld is a tape mark\n", want);
		rc = 0;
		goto out;
	}
	if (tp.len % pk->bytes != 0) {
		fprintf(stderr, "t10fs tape: record %ld is %lu bytes, not a whole number of %s "
				"groups (%u bytes per %u words)\n",
			want, (unsigned long)tp.len, pk->name, pk->bytes, pk->words);
		goto out;
	}
	{
		size_t nw = tp.len / pk->bytes * pk->words;
		uint8_t *buf = malloc(tp.len ? tp.len : 1);
		uint64_t *w = calloc(nw ? nw : 1, sizeof *w);

		if (buf == NULL || w == NULL) {
			fprintf(stderr, "t10fs tape: out of memory\n");
			free(buf);
			free(w);
			goto out;
		}
		if (t10_tape_read(&tp, buf, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs tape: %s\n", err);
			free(buf);
			free(w);
			goto out;
		}
		t10_get_words(pk, buf, w, nw);
		free(buf);

		if (outpath) {
			FILE *of = strcmp(outpath, "-") == 0 ? stdout : fopen(outpath, "wb");
			size_t nb = t10_pack_bytes(pk, nw);
			uint8_t *ob = malloc(nb ? nb : 1);

			if (of == NULL || ob == NULL) {
				fprintf(stderr, "t10fs tape: %s: %s\n", outpath, strerror(errno));
				free(ob);
				free(w);
				goto out;
			}
			t10_put_words(pk, ob, w, nw);
			if (fwrite(ob, 1, nb, of) != nb)
				fprintf(stderr, "t10fs tape: write failed: %s\n", strerror(errno));
			else
				rc = 0;
			free(ob);
			if (of != stdout)
				fclose(of);
		}
		else {
			size_t i;

			printf("record %ld of %s (%s, %lu words)\n", want, argv[optind], pk->name,
			       (unsigned long)nw);
			for (i = 0; i < nw; i++) {
				char six[T10_SIXBIT_CHARS + 1], asc[T10_ASCII7_CHARS + 1];
				int k;

				t10_sixbit_unpack(w[i], six);
				t10_ascii7_unpack(w[i], asc);
				for (k = 0; k < T10_ASCII7_CHARS; k++)
					if (asc[k] < 32 || asc[k] > 126)
						asc[k] = '.';
				printf("%5lu  %012llo  %06llo,,%06llo  |%s|  |%s|\n",
				       (unsigned long)i, (unsigned long long)w[i],
				       (unsigned long long)T10_LH(w[i]),
				       (unsigned long long)T10_RH(w[i]), six, asc);
			}
			rc = 0;
		}
		free(w);
	}
out:
	t10_tape_close(&tp);
	return rc;
}
