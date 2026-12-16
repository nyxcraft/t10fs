/*
 * t10fs packings -- list the word packings.
 * t10fs repack   -- rewrite an image word for word in another packing.
 *
 * repack is the proof obligation for the whole bottom layer.  Repacking an
 * image into its own packing must produce a byte-identical file: every word is
 * decoded through get() and re-encoded through put(), so if any bit of the
 * layer is wrong, `cmp` says so over the entire image rather than over whatever
 * corner a test happened to poke.  That is the phase-1 acceptance test, run
 * against a real 307,800-block structure -- see docs/validation.md.
 *
 * It is also the real conversion tool between container formats, which is why
 * it is not a test-only harness.
 *
 * usage: t10fs packings
 *        t10fs repack [-p in] [-P out] [-f] infile outfile
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "t10pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

int
cmd_packings(int argc, char **argv)
{
	int i;

	(void)argc;
	(void)argv;
	printf("%-6s %-13s %5s %5s  %s\n", "name", "status", "words", "bytes", "description");
	for (i = 0; i < T10_NPACK; i++) {
		const t10_pack *pk = t10_pack_for((t10_packing)i);

		printf("%-6s %-13s %5u %5u  %s\n", pk->name, pk->status, pk->words, pk->bytes, pk->desc);
	}
	printf("\nstatus: confirmed = measured against a real image, or given frame by\n"
	       "frame by the manual for the hardware that does the packing; corroborated\n"
	       "= an independent implementation lays it out the same way, but no artifact\n"
	       "has been read and no specification found; structural = a container choice\n"
	       "with no historical layout to get wrong; unverified = believed to be the\n"
	       "historical layout and not yet checked against anything.\n"
	       "See docs/word-packing.md.\n");
	return 0;
}

/* Words per pass.  Rounded up to a whole group of both packings so a chunk
 * boundary never falls inside a group. */
static size_t
chunk_words(const t10_pack *in, const t10_pack *out)
{
	size_t unit = (size_t)in->words * out->words;
	size_t want = 8192;

	return ((want + unit - 1) / unit) * unit;
}

static int
same_file(const char *a, const char *b)
{
	struct stat sa, sb;

	if (stat(a, &sa) < 0 || stat(b, &sb) < 0)
		return 0;
	return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}

static int
read_full(int fd, void *buf, size_t n)
{
	uint8_t *p = buf;

	while (n > 0) {
		ssize_t k = read(fd, p, n);

		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (k == 0)
			return -1;
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

static int
write_full(int fd, const void *buf, size_t n)
{
	const uint8_t *p = buf;

	while (n > 0) {
		ssize_t k = write(fd, p, n);

		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

int
cmd_repack(int argc, char **argv)
{
	const t10_pack *in, *out;
	const char *inpath, *outpath;
	struct stat st;
	uint64_t *words = NULL;
	uint8_t *ibuf = NULL, *obuf = NULL;
	uint64_t nwords, done = 0;
	size_t chunk;
	int c, force = 0, ifd = -1, ofd = -1, rc = 1;

	in = out = t10_pack_for(T10_PACK_LE64);
	optind = 1;
	while ((c = getopt(argc, argv, "p:P:f")) != -1) {
		switch (c) {
		case 'p':
			if ((in = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'P':
			if ((out = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'f':
			force = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 2) {
	usage:
		fprintf(stderr, "usage: t10fs repack [-p inpack] [-P outpack] [-f] infile outfile\n"
				"  -p  packing of infile   (default le64)\n"
				"  -P  packing to write    (default le64)\n"
				"  -f  overwrite an existing outfile\n");
		return 2;
	}
	inpath = argv[optind];
	outpath = argv[optind + 1];

	/* A tool that destroys its own input while reporting success is worse
	 * than one that crashes.  Refuse before opening anything. */
	if (same_file(inpath, outpath)) {
		fprintf(stderr, "t10fs repack: infile and outfile are the same file\n");
		return 1;
	}
	if (!force && access(outpath, F_OK) == 0) {
		fprintf(stderr, "t10fs repack: %s exists (use -f to overwrite)\n", outpath);
		return 1;
	}

	if ((ifd = open(inpath, O_RDONLY)) < 0 || fstat(ifd, &st) < 0) {
		fprintf(stderr, "t10fs repack: %s: %s\n", inpath, strerror(errno));
		goto out;
	}
	if (st.st_size == 0) {
		fprintf(stderr, "t10fs repack: %s is empty\n", inpath);
		goto out;
	}
	if ((uint64_t)st.st_size % in->bytes != 0) {
		fprintf(stderr, "t10fs repack: %s is %llu bytes, not a whole number of "
				"%u-byte %s groups\n",
			inpath, (unsigned long long)st.st_size, in->bytes, in->name);
		goto out;
	}
	nwords = ((uint64_t)st.st_size / in->bytes) * in->words;

	chunk = chunk_words(in, out);
	words = malloc(chunk * sizeof *words);
	ibuf = malloc(t10_pack_bytes(in, chunk));
	obuf = malloc(t10_pack_bytes(out, chunk));
	if (!words || !ibuf || !obuf) {
		fprintf(stderr, "t10fs repack: out of memory\n");
		goto out;
	}

	if ((ofd = open(outpath, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0) {
		fprintf(stderr, "t10fs repack: %s: %s\n", outpath, strerror(errno));
		goto out;
	}

	while (done < nwords) {
		size_t n = (size_t)(nwords - done < chunk ? nwords - done : chunk);

		if (read_full(ifd, ibuf, t10_pack_bytes(in, n)) < 0) {
			fprintf(stderr, "t10fs repack: %s: %s\n", inpath,
				errno ? strerror(errno) : "short read");
			goto out;
		}
		t10_get_words(in, ibuf, words, n);
		t10_put_words(out, obuf, words, n);
		if (write_full(ofd, obuf, t10_pack_bytes(out, n)) < 0) {
			fprintf(stderr, "t10fs repack: %s: %s\n", outpath, strerror(errno));
			goto out;
		}
		done += n;
	}

	if (close(ofd) < 0) { /* a deferred write error surfaces here, not at write() */
		fprintf(stderr, "t10fs repack: %s: %s\n", outpath, strerror(errno));
		ofd = -1;
		goto out;
	}
	ofd = -1;

	fprintf(stderr, "%llu words: %s (%s) -> %s (%s)\n", (unsigned long long)nwords,
		inpath, in->name, outpath, out->name);
	rc = 0;
out:
	free(words);
	free(ibuf);
	free(obuf);
	if (ifd >= 0)
		close(ifd);
	if (ofd >= 0)
		close(ofd);
	return rc;
}
