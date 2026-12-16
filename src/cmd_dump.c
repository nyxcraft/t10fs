/*
 * t10fs dump -- print blocks of an image as 36-bit words.
 * t10fs info -- describe an image at the word layer.
 *
 * `dump` is the tool every later phase gets debugged with, so it is the third
 * thing written and it interprets nothing.  It shows a word four ways -- octal,
 * halfwords, SIXBIT, 7-bit ASCII -- because at this stage nobody knows which
 * column a given word is speaking in, and guessing on the reader's behalf would
 * hide the answer.  When the structure layer exists it will decode fields by
 * name; this stays the raw view underneath it.
 *
 * usage: t10fs dump [-p packing] [-B words] [-w first] [-n count] [-z] image block[-block]
 *        t10fs info [-p packing] [-B words] image
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h"
#include "t10pack.h"
#include "t10text.h"
#include "structure.h"
#include "t10fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int
dump_usage(void)
{
	fprintf(stderr,
		"usage: t10fs dump [-p packing] [-B words] [-w first] [-n count] [-z] image block[-block]\n"
		"  -p packing  word packing (default le64; see `t10fs packings`)\n"
		"  -B words    words per block (default %d)\n"
		"  -w first    first word within each block (default 0)\n"
		"  -n count    how many words (default, and clamped to, the end of the block)\n"
		"  -z          print zero words too (default: collapse runs of them)\n",
		T10_WORDS_PER_BLOCK);
	return 2;
}

static void
print_word(uint64_t idx, uint64_t w)
{
	char six[T10_SIXBIT_CHARS + 1], asc[T10_ASCII7_CHARS + 1];

	t10_sixbit_unpack(w, six);
	t10_ascii7_render(w, asc);
	printf("%5llu  %012llo  %06llo,,%06llo  |%s|  |%s|\n",
	       (unsigned long long)idx, (unsigned long long)w,
	       (unsigned long long)T10_LH(w), (unsigned long long)T10_RH(w), six, asc);
}

int
cmd_dump(int argc, char **argv)
{
	t10_image im;
	const t10_pack *pk;
	uint64_t *words;
	uint64_t first, last, blk, wfirst = 0, wcount = 0;
	unsigned wpb = T10_WORDS_PER_BLOCK;
	char err[T10_ERRSZ];
	int c, zeros = 0, rc = 1;

	pk = t10_pack_for(T10_PACK_LE64);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:w:n:z")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'w':
			if (parse_count(optarg, &wfirst) < 0)
				return dump_usage();
			break;
		case 'n':
			if (parse_count(optarg, &wcount) < 0 || wcount == 0)
				return dump_usage();
			break;
		case 'z':
			zeros = 1;
			break;
		default:
			return dump_usage();
		}
	}
	if (optind != argc - 2)
		return dump_usage();
	if (parse_blkrange(argv[optind + 1], &first, &last) < 0)
		return 2;

	if (t10_image_open(&im, argv[optind], pk, wpb, 0, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs dump: %s\n", err);
		return 1;
	}
	if (wfirst >= im.wpb) {
		fprintf(stderr, "t10fs dump: word %llu is past the end of a %u-word block\n",
			(unsigned long long)wfirst, im.wpb);
		goto out;
	}
	if (wcount == 0 || wfirst + wcount > im.wpb)
		wcount = im.wpb - wfirst;

	if ((words = malloc(im.wpb * sizeof *words)) == NULL) {
		fprintf(stderr, "t10fs dump: out of memory\n");
		goto out;
	}

	for (blk = first; blk <= last; blk++) {
		uint64_t i;
		int skipping = 0;

		if (t10_image_read_block(&im, blk, words, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs dump: %s\n", err);
			free(words);
			goto out;
		}
		printf("%sblock %llu of %s (%s, %u words)\n", blk == first ? "" : "\n",
		       (unsigned long long)blk, im.path, pk->name, im.wpb);
		for (i = wfirst; i < wfirst + wcount; i++) {
			if (!zeros && words[i] == 0) {
				if (!skipping)
					printf("      *  (zero words)\n");
				skipping = 1;
				continue;
			}
			skipping = 0;
			print_word(i, words[i]);
		}
	}
	free(words);
	rc = 0;
out:
	t10_image_close(&im);
	return rc;
}

/*
 * info: what is knowable about a file at the word layer, and then -- if a HOM
 * block reads and validates -- what the structure says about itself.
 *
 * This used to stop at the word layer and print a hint ("block 1 word 0 looks
 * like SIXBIT HOM"), because there was no structure reader to do better and
 * announcing "TOPS-10 filesystem" on the strength of six characters would have
 * been guessing out loud.  There is one now, so the hint is replaced by the
 * HOM block's own account of itself -- and when there is no valid HOM block,
 * `info` says so and still describes the file, which is its other job.
 */
int
cmd_info(int argc, char **argv)
{
	t10_image im;
	const t10_pack *pk;
	unsigned wpb = T10_WORDS_PER_BLOCK;
	char err[T10_ERRSZ];
	int c;

	pk = t10_pack_for(T10_PACK_LE64);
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
	if (optind != argc - 1) {
	usage:
		fprintf(stderr, "usage: t10fs info [-p packing] [-B words] image\n");
		return 2;
	}

	if (t10_image_open(&im, argv[optind], pk, wpb, 0, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs info: %s\n", err);
		return 1;
	}

	printf("file          %s\n", im.path);
	printf("size          %llu bytes\n", (unsigned long long)im.size);
	printf("packing       %s (%s) -- %s\n", pk->name, pk->status, pk->desc);
	printf("word          36 bits, %u word%s per %u bytes\n", pk->words,
	       pk->words == 1 ? "" : "s", pk->bytes);
	printf("block         %u words = %llu bytes\n", im.wpb, (unsigned long long)im.bpb);
	printf("blocks        %llu\n", (unsigned long long)im.nblocks);
	printf("words         %llu\n", (unsigned long long)(im.nblocks * im.wpb));
	/*
	 * NAME THE DRIVE IF THE BLOCK COUNT NAMES ONE.  RPXKON's tables are the
	 * only physical geometry TOPS-10 keeps, and nothing on the disk records
	 * which drive a structure came off -- so this is an inference from the
	 * size, offered as one.  A created pack of an arbitrary size matches
	 * nothing and prints nothing, which is correct.
	 */
	{
		static const struct t10_drive dr[] = T10_DRIVES;
		unsigned k;

		for (k = 0; k < sizeof dr / sizeof dr[0]; k++) {
			if (im.nblocks != dr[k].blocks)
				continue;
			printf("drive         %s: %llu cylinders x %u tracks x %u sectors\n"
			       "              (%llu blocks in maintenance mode, %u held back)\n",
			       dr[k].name, (unsigned long long)(dr[k].blocks / dr[k].bpcyl),
			       dr[k].bpcyl / dr[k].bptrk, dr[k].bptrk,
			       (unsigned long long)dr[k].maint,
			       (unsigned)((dr[k].maint - dr[k].blocks) / dr[k].bpcyl));
			break;
		}
	}
	if (im.tail)
		printf("odd tail      %llu bytes past the last whole block\n",
		       (unsigned long long)im.tail);

	/* If it is a structure, say so from the HOM block itself rather than from
	 * the six characters at block 1 word 0.  If it is not, `info` still has a
	 * job: it describes a file. */
	{
		t10_str st;
		char serr[T10_ERRSZ];

		char *one[1];

		one[0] = im.path;
		/* `info` describes ONE file.  A unit of a multi-unit structure
		 * opens on its own: t10_str_open needs only unit 0 present, and
		 * a lone unit 1 is refused with an explanation rather than
		 * silently following a pointer onto a unit that is not here. */
		if (t10_str_open(&st, one, 1, pk, wpb, 0, serr, sizeof serr) == 0) {
			printf("structure     %s, unit %s (logical unit 0 of %u)\n", st.strname,
			       st.units[0].unitname, st.nunits);
			printf("cluster       %llu blocks; %llu per super cluster, %llu of those\n",
			       (unsigned long long)st.bpc, (unsigned long long)st.bsc,
			       (unsigned long long)st.scu);
			printf("HOM blocks    %llu and %llu\n", (unsigned long long)st.hom1,
			       (unsigned long long)st.hom2);
			printf("MFD RIB       structure block %llu\n", (unsigned long long)st.mfd);
			if (st.units[0].missing)
				printf("short file    %llu of the %llu blocks it describes are absent\n",
				       (unsigned long long)st.units[0].missing,
				       (unsigned long long)st.nblocks);
			if (st.refresh)
				printf("REFRESH       HOMREF is %llo -- the monitor considers this "
				       "structure to need refreshing\n",
				       (unsigned long long)st.refresh);
			t10_str_close(&st);
		}
		else {
			printf("structure     none: %s\n", serr);
		}
	}

	t10_image_close(&im);
	return 0;
}
