/* tape.c -- see tape.h. */

#define _POSIX_C_SOURCE 200809L

#include "tape.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define TAP_MARK 0x00000000u
#define TAP_EOM 0xFFFFFFFFu
#define TAP_ERR 0x80000000u
#define TAP_LEN 0x00FFFFFFu

static void
seterr(char *err, size_t errsz, const char *fmt, ...)
{
	va_list ap;

	if (!err || errsz == 0)
		return;
	va_start(ap, fmt);
	vsnprintf(err, errsz, fmt, ap);
	va_end(ap);
}

static int
rd4(FILE *fp, uint32_t *v)
{
	uint8_t b[4];

	if (fread(b, 1, 4, fp) != 4)
		return -1;
	*v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
	     ((uint32_t)b[3] << 24);
	return 0;
}

int
t10_tape_open(t10_tape *t, const char *path, char *err, size_t errsz)
{
	memset(t, 0, sizeof *t);
	if ((t->fp = fopen(path, "rb")) == NULL) {
		seterr(err, errsz, "%s: %s", path, strerror(errno));
		return -1;
	}
	snprintf(t->path, sizeof t->path, "%s", path);
	t->n = -1;
	return 0;
}

void
t10_tape_close(t10_tape *t)
{
	if (t->fp)
		fclose(t->fp);
	memset(t, 0, sizeof *t);
}

int
t10_tape_rewind(t10_tape *t, char *err, size_t errsz)
{
	if (fseek(t->fp, 0, SEEK_SET) != 0) {
		seterr(err, errsz, "%s: cannot rewind", t->path);
		return -1;
	}
	t->n = -1;
	return 0;
}

int
t10_tape_next(t10_tape *t, char *err, size_t errsz)
{
	uint32_t v;

	t->mark = t->err = t->mismatch = 0;
	t->len = 0;
	t->tail = 0;
	t->off = ftell(t->fp);
	if (rd4(t->fp, &v) < 0)
		return 0; /* a tape that simply stops is not an error */
	if (v == TAP_EOM)
		return 0;
	t->n++;
	if (v == TAP_MARK) {
		t->mark = 1;
		return 1;
	}
	t->err = (v & TAP_ERR) != 0;
	t->len = v & TAP_LEN;
	if (t->len > T10_TAPE_MAXREC) {
		seterr(err, errsz, "record %ld claims %lu bytes, more than the %u this reads",
		       t->n, (unsigned long)t->len, T10_TAPE_MAXREC);
		return -1;
	}
	/* Odd-length records are padded to an even boundary, and the pad is
	 * counted by neither length. */
	if (fseek(t->fp, (long)(t->len + (t->len & 1)), SEEK_CUR) != 0) {
		seterr(err, errsz, "record %ld runs off the end of %s", t->n, t->path);
		return -1;
	}
	if (rd4(t->fp, &t->tail) < 0)
		t->mismatch = 1;
	else if ((t->tail & TAP_LEN) != t->len)
		t->mismatch = 1;
	return 1;
}

int
t10_tape_read(t10_tape *t, uint8_t *buf, char *err, size_t errsz)
{
	long here = ftell(t->fp);

	if (fseek(t->fp, t->off + 4, SEEK_SET) != 0 ||
	    fread(buf, 1, t->len, t->fp) != t->len) {
		seterr(err, errsz, "record %ld of %s is not all there", t->n, t->path);
		return -1;
	}
	if (fseek(t->fp, here, SEEK_SET) != 0) {
		seterr(err, errsz, "%s: cannot seek back after reading record %ld", t->path,
		       t->n);
		return -1;
	}
	return 0;
}
