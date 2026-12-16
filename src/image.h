/*
 * image.h -- a disk image as a sequence of blocks of 36-bit words.
 *
 * This is the only code that touches a file descriptor, and it is the seam
 * where bytes stop existing: everything above receives uint64_t words.  It
 * knows nothing about TOPS-10 -- no HOM block, no RIB, no directories.  It
 * knows a block is some number of words and a word is stored by a t10_pack.
 *
 * Geometry (cylinders/tracks/sectors, unit tables) is deliberately absent.
 * Reading needs only "how many blocks", which is the file size; geometry is
 * needed to *create* a structure, and that is not this phase's problem.  When
 * it arrives it belongs in its own module with a citation per constant.
 *
 * Every block number that comes off a disk is bounds-checked here before it is
 * used as an offset.  A count read from a record must never index anything
 * unchecked -- see docs/design.md.
 */
#ifndef IMAGE_H
#define IMAGE_H

#include <stdint.h>
#include <stddef.h>
#include "t10pack.h"

#define T10_ERRSZ 256

typedef struct {
	int fd;
	int writable;
	char path[1024];
	const t10_pack *pack;
	unsigned wpb;	  /* words per block */
	size_t bpb;	  /* bytes per block, = t10_pack_bytes(pack, wpb) */
	uint64_t size;	  /* file size in bytes */
	uint64_t nblocks; /* whole blocks; a partial tail is NOT one */
	uint64_t tail;	  /* bytes after the last whole block (0 if it divides) */
} t10_image;

/*
 * Open an image.  `wpb` of 0 means T10_WORDS_PER_BLOCK.  A short tail is not
 * an error here -- info(1) should be able to describe a truncated file -- but
 * it is recorded in ->tail so a caller that cannot tolerate one can refuse.
 * Returns 0, or -1 with a message in err.
 */
int t10_image_open(t10_image *im, const char *path, const t10_pack *pk, unsigned wpb,
		   int writable, char *err, size_t errsz);
void t10_image_close(t10_image *im);

/* The same, reporting whether close(2) failed -- which is where a full or
 * remote filesystem announces that a write never reached the disk.  Writers
 * should use this; readers have nothing to do about it.  0, or -1 with errno. */
int t10_image_close_checked(t10_image *im);

/* Read/write one block as ->wpb words.  Out-of-range blocks are refused. */
int t10_image_read_block(t10_image *im, uint64_t blk, uint64_t *w, char *err, size_t errsz);
int t10_image_write_block(t10_image *im, uint64_t blk, const uint64_t *w, char *err, size_t errsz);

#endif /* IMAGE_H */
