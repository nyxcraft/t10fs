/*
 * fsutil.h -- the pieces of the file-level front ends that more than one
 * command needs: naming a directory, naming a file, opening a structure that
 * may span units.  Implemented in cmd_fs.c, which is where they were written
 * and where they are still mostly used.
 *
 * This exists so `manifest` can name a file the way `ls` and `get` name one.
 * A second spelling of `[proj,prog,SFD]` -- or a second opinion about whether a
 * PPN is octal -- would be a bug the moment the two drifted, and the whole
 * point of a manifest is that the name in it means what it says.
 *
 * NOT shared with cmd_check.c, deliberately.  The checker re-derives the format
 * from t10fs.h so that a clean check is evidence rather than the reader
 * agreeing with itself; giving it these would quietly undo that.  See
 * docs/design.md.
 */
#ifndef FSUTIL_H
#define FSUTIL_H

#include <stdint.h>
#include "structure.h"
#include "t10fs.h"
#include "t10text.h"

/* A directory read at once holds at most this many entries. */
#define FS_MAXENT 8192

/*
 * The unit files of one structure: the positional image, plus every -u.  Order
 * does not matter -- t10_str_open places each by its own HOMLUN.
 */
struct fs_units {
	char *path[T10_MAXUNIT];
	unsigned n;
};

int fs_add_unit(struct fs_units *u, char *path, const char *who);

/* Open the structure; the preamble of every command over structure.c. */
int fs_open_str(struct fs_units *u, char *image, const t10_pack *pk, unsigned wpb, int writable,
		t10_str *st, const char *who);

/* `-x came after the image` -- the mistake getopt cannot report for itself. */
void fs_option_order_hint(int argc, char **argv, int from);

/*
 * A directory is named `[p,pn]`, or `[p,pn,SFD,SFD,...]` for a sub-file
 * directory nested under it.  The PPN is octal: TOPS-10 wrote PPNs in octal and
 * never converted them, so reading [10,7] as decimal would silently open a
 * different directory.
 */
struct fs_dirspec {
	uint64_t ppn;
	int haveppn;
	uint64_t sfd[T10_MAXLVL]; /* SIXBIT names, outermost first */
	unsigned nsfd;
};

/* 1 = parsed, 0 = no `[` here at all, -1 = malformed (message already printed).
 * *sp is advanced past what was consumed. */
int fs_parse_dir(const char **sp, struct fs_dirspec *d);

/* Resolve a spec to that directory's RIB; no PPN means the MFD. */
int fs_dir_of(t10_str *st, const struct fs_dirspec *d, t10_loc *rib, const char *who);

/* Write `[1,4]` or `[10,7,MON]` into `out`.  Returns `out`. */
char *fs_dir_str(const struct fs_dirspec *d, char *out, size_t outsz);

/*
 * `NAME.EXT` into two SIXBIT words.  Refuses anything the format cannot hold --
 * never truncates a name to fit, which is the s5fs lesson.  Shared so that
 * `put` names a file exactly the way `get` does; a writer that could create a
 * name the reader cannot express would be a bug with a long fuse.
 */
int fs_parse_name(const char *s, uint64_t *nam, uint64_t *ext);

/* SIXBIT name, trailing blanks removed. */
void fs_name_str(uint64_t w, char out[T10_SIXBIT_CHARS + 1]);

/* the 3-character extension out of the LH of an extension word */
void fs_ext_str(uint64_t extword, char out[4]);

#endif /* FSUTIL_H */
