/*
 * image.c -- see image.h.
 */

#define _POSIX_C_SOURCE 200809L

#include "image.h"
#include "t10pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>

/* Scratch for one block's bytes.  A block is small and bounded (128 words,
 * 1024 bytes for le64), so this is a fixed buffer sized from the largest
 * packing rather than a malloc per read.
 *
 * THE `* 8` IS AN ASSUMPTION ABOUT EVERY PACKING THAT EXISTS -- that none needs
 * more than eight bytes to hold a word.  It is true of all four today (le64 and
 * be64 are exactly 8, core is 5, dbd9 is 4.5) and nothing in the type system
 * makes it stay true: a packing added later with a wider container would
 * overflow both buffers below with no diagnostic at all.  So the bound is
 * CHECKED, once, where the byte count is computed -- see t10_image_open. */
#define MAX_WPB 4096
#define MAX_BPB (MAX_WPB * 8)

/*
 * IS ANOTHER PROCESS HOLDING THIS IMAGE OPEN?
 *
 * The most likely way to destroy a structure with this toolkit is to write to a
 * pack while an emulator has it attached.  Both write, neither knows, and the
 * result is not a structure.  SIMH takes no lock, so there is nothing to
 * contend with -- the only signal available is that somebody else has the file
 * open, which on Linux /proc will say.
 *
 * Compared by device and inode rather than by path, so a relative path, a
 * symlink or a bind mount cannot slip past it.  Our own process is excluded.
 *
 * Returns a pid, or 0 for "nobody else, or no way to tell".  Off Linux there is
 * no /proc and this always returns 0 -- the check is a courtesy, not a lock, and
 * it is deliberately not load-bearing anywhere.
 */
static pid_t
image_inuse(const struct stat *want, char *who, size_t whosz)
{
	DIR *proc;
	struct dirent *d;
	pid_t self = getpid(), found = 0;

	if ((proc = opendir("/proc")) == NULL)
		return 0;
	while (found == 0 && (d = readdir(proc)) != NULL) {
		char path[64];
		DIR *fds;
		struct dirent *f;
		long pid = strtol(d->d_name, NULL, 10);

		if (pid <= 0 || (pid_t)pid == self)
			continue;
		snprintf(path, sizeof path, "/proc/%ld/fd", pid);
		if ((fds = opendir(path)) == NULL)
			continue; /* not ours to look at, which is fine */
		while ((f = readdir(fds)) != NULL) {
			char fd[64 + 256]; /* /proc/<pid>/fd/ plus a d_name */
			struct stat st;

			if (f->d_name[0] == '.')
				continue;
			snprintf(fd, sizeof fd, "/proc/%ld/fd/%s", pid, f->d_name);
			if (stat(fd, &st) < 0 || st.st_dev != want->st_dev ||
			    st.st_ino != want->st_ino)
				continue;
			found = (pid_t)pid;
			if (who && whosz) {
				FILE *fp;

				who[0] = '\0';
				snprintf(fd, sizeof fd, "/proc/%ld/comm", pid);
				if ((fp = fopen(fd, "r")) != NULL) {
					if (fgets(who, (int)whosz, fp) != NULL)
						who[strcspn(who, "\n")] = '\0';
					fclose(fp);
				}
			}
			break;
		}
		closedir(fds);
	}
	closedir(proc);
	return found;
}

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

int
t10_image_open(t10_image *im, const char *path, const t10_pack *pk, unsigned wpb,
	       int writable, char *err, size_t errsz)
{
	struct stat st;
	int fd;

	memset(im, 0, sizeof *im);
	im->fd = -1; /* so a close() after a failed open cannot hit stdin */
	if (wpb == 0)
		wpb = T10_WORDS_PER_BLOCK;
	if (wpb > MAX_WPB) {
		seterr(err, errsz, "%u words per block is beyond the %d this build handles", wpb, MAX_WPB);
		return -1;
	}
	if (strlen(path) >= sizeof im->path) {
		seterr(err, errsz, "path too long");
		return -1;
	}

	fd = open(path, writable ? O_RDWR : O_RDONLY);
	if (fd < 0) {
		seterr(err, errsz, "%s: %s", path, strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) < 0) {
		seterr(err, errsz, "%s: %s", path, strerror(errno));
		close(fd);
		return -1;
	}

	/*
	 * Refuse to open for writing behind another process's back.  Overridable,
	 * because a false positive must not be a wall: T10FS_IGNORE_INUSE=1.
	 */
	if (writable && getenv("T10FS_IGNORE_INUSE") == NULL) {
		char who[64];
		pid_t pid = image_inuse(&st, who, sizeof who);

		if (pid != 0) {
			seterr(err, errsz,
			       "%s is open by pid %ld%s%s -- writing to a pack another "
			       "program has attached corrupts it.  Close it, work on a "
			       "copy, or set T10FS_IGNORE_INUSE=1 if this is wrong",
			       path, (long)pid, who[0] ? " " : "", who[0] ? who : "");
			close(fd);
			return -1;
		}
	}

	im->fd = fd;
	im->writable = writable;
	strcpy(im->path, path);
	im->pack = pk;
	im->wpb = wpb;
	im->bpb = t10_pack_bytes(pk, wpb);
	if (im->bpb == 0 || im->bpb > MAX_BPB) {
		/* Not reachable with the packings that exist; see MAX_BPB.  It
		 * is here so that adding one that breaks the assumption is a
		 * refusal rather than a stack overflow. */
		seterr(err, errsz, "packing %s needs %llu bytes for a %u-word block, "
				   "more than the %d this build handles",
		       pk->name, (unsigned long long)im->bpb, wpb, MAX_BPB);
		close(fd);
		im->fd = -1;
		return -1;
	}
	im->size = (uint64_t)st.st_size;
	im->nblocks = im->size / im->bpb;
	im->tail = im->size % im->bpb;
	return 0;
}

/*
 * CLOSING A FILE CAN FAIL, and on a full or remote filesystem that is where the
 * failure appears: write(2) lands in the page cache and returns success, and
 * close(2) is the first call that can report there was nowhere to put it.  For
 * a tool whose output is a disk image somebody then boots, losing that is
 * losing the only sign the image is short.
 *
 * Returns 0, or -1 with errno set.  t10_image_close keeps the void signature
 * for readers, which genuinely have nothing to do about it.
 */
int
t10_image_close_checked(t10_image *im)
{
	int fd = im->fd;

	im->fd = -1;
	if (fd < 0)
		return 0;
	return close(fd) < 0 ? -1 : 0;
}

void
t10_image_close(t10_image *im)
{
	(void)t10_image_close_checked(im);
}

/* read(2)/write(2) are permitted to move less than asked for; loop. */
static int
io_full(int fd, void *buf, size_t n, int writing)
{
	uint8_t *p = buf;

	while (n > 0) {
		ssize_t k = writing ? write(fd, p, n) : read(fd, p, n);

		if (k < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (k == 0) { /* EOF short of the block */
			errno = 0;
			return -1;
		}
		p += k;
		n -= (size_t)k;
	}
	return 0;
}

static int
io_block(t10_image *im, uint64_t blk, void *buf, size_t n, int writing, char *err, size_t errsz)
{
	off_t off;

	if (blk >= im->nblocks) {
		seterr(err, errsz, "block %llu is past the end of %s (%llu blocks)",
		       (unsigned long long)blk, im->path, (unsigned long long)im->nblocks);
		return -1;
	}
	off = (off_t)(blk * (uint64_t)im->bpb);
	if (lseek(im->fd, off, SEEK_SET) < 0) {
		seterr(err, errsz, "%s: seek to block %llu: %s", im->path,
		       (unsigned long long)blk, strerror(errno));
		return -1;
	}
	if (io_full(im->fd, buf, n, writing) < 0) {
		seterr(err, errsz, "%s: %s block %llu: %s", im->path,
		       writing ? "write" : "read", (unsigned long long)blk,
		       errno ? strerror(errno) : "short transfer");
		return -1;
	}
	return 0;
}

int
t10_image_read_block(t10_image *im, uint64_t blk, uint64_t *w, char *err, size_t errsz)
{
	uint8_t buf[MAX_BPB];

	if (io_block(im, blk, buf, im->bpb, 0, err, errsz) < 0)
		return -1;
	t10_get_words(im->pack, buf, w, im->wpb);
	return 0;
}

int
t10_image_write_block(t10_image *im, uint64_t blk, const uint64_t *w, char *err, size_t errsz)
{
	uint8_t buf[MAX_BPB];

	if (!im->writable) {
		seterr(err, errsz, "%s: opened read-only", im->path);
		return -1;
	}
	t10_put_words(im->pack, buf, w, im->wpb);
	return io_block(im, blk, buf, im->bpb, 1, err, errsz);
}
