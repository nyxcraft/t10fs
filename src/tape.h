/*
 * tape.h -- SIMH `.tap` record framing.  The container, and nothing above it.
 *
 * This is to `saveset.c` what image.c is to structure.c: it knows a tape is a
 * sequence of records and knows nothing whatever about what is in one.  The
 * split is worth keeping for the same reason it is worth keeping on the disk
 * side -- the framing can be read and checked exactly, and an archive format
 * layered on top can be wrong without making the container wrong.
 *
 * The framing:
 *
 *   <4-byte LE length> <length bytes, padded to even> <4-byte LE length>
 *   0x00000000            a tape mark: no data, no trailing length
 *   0xFFFFFFFF            end of medium
 *   bit 31 set            an error record; the low 24 bits are still a length
 *
 * The leading and trailing lengths must agree.  They are what lets a tape be
 * read backwards, and a disagreement is the one structural error a container
 * reader can find on its own, so it is reported rather than passed over.
 */
#ifndef TAPE_H
#define TAPE_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

/* A record longer than this is treated as corrupt rather than allocated for. */
#define T10_TAPE_MAXREC (1u << 22)

typedef struct {
	FILE *fp;
	char path[1024];
	long off;      /* where the current record's leading length is */
	uint32_t len;  /* its data bytes */
	long n;	       /* its number, counting from 0 */
	int mark;      /* it is a tape mark */
	int err;       /* the error bit was set */
	int mismatch;  /* the trailing length disagreed */
	uint32_t tail; /* ...and what it said */
} t10_tape;

int t10_tape_open(t10_tape *t, const char *path, char *err, size_t errsz);
void t10_tape_close(t10_tape *t);

/* Advance to the next record.  1 = there is one, 0 = end of medium, -1 = bad. */
int t10_tape_next(t10_tape *t, char *err, size_t errsz);

/* Read the current record's data.  `buf` must hold t->len bytes. */
int t10_tape_read(t10_tape *t, uint8_t *buf, char *err, size_t errsz);

/* Back to the beginning. */
int t10_tape_rewind(t10_tape *t, char *err, size_t errsz);

#endif /* TAPE_H */
