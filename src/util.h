/*
 * util.h -- argument parsing shared by the subcommands.
 *
 * These live in one place because every command takes -p and -B and they have
 * to mean the same thing everywhere, and because a value parser that silently
 * accepts garbage is how `chmod rwx` becomes `chmod 0`.  Every function here
 * refuses what it cannot parse rather than returning a plausible default.
 */
#ifndef UTIL_H
#define UTIL_H

#include <stdint.h>
#include <stddef.h>
#include "t10pack.h"

/* -p: packing by name.  Prints the accepted names and returns NULL if unknown. */
const t10_pack *opt_pack(const char *name);

/* -B: words per block.  0 on error (and a message), else the value. */
unsigned opt_wpb(const char *s);

/*
 * A 36-bit word, written the way the machine's own documentation writes it:
 *
 *   777777777777    octal, the default -- this is a PDP-10
 *   0x3FFFFFFFF     hex
 *   d:4294967295    decimal, tagged because a bare 12 would be ambiguous
 *   sixbit:DSKB     SIXBIT, space padded, refused if it cannot be represented
 *   ascii:HELLO     five 7-bit characters
 *   lh,,rh          the two 18-bit halves, each octal
 *
 * Returns 0, or -1 with a message on stderr.  A value that does not fit in 36
 * bits is an error, not a truncation.
 */
int parse_word(const char *s, uint64_t *out);

/* A plain non-negative decimal count. */
int parse_count(const char *s, uint64_t *out);

/*
 * The same strictness in a given base, for parsing files rather than arguments:
 * the whole string must be consumed, a sign or leading space is refused, and
 * overflow is an error rather than ULLONG_MAX.  Silent on failure -- the caller
 * knows the file and line number and this does not.
 *
 * It is exported because `verify` used bare strtoull and so read `-1` in a
 * manifest as 18446744073709551615, then reported the file as CHANGED rather
 * than the manifest as damaged.  Two number parsers of different strictness in
 * one program is how that happens.
 */
int parse_u64_base(const char *s, int base, uint64_t *out);

/* One half of a PPN: octal, and it must fit in 18 bits.  Octal because TOPS-10
 * wrote PPNs in octal and never converted them -- reading [10,7] as decimal
 * opens a different directory, silently. */
int parse_octal18(const char *s, uint64_t *out);

/*
 * A block selector: "7", "7-9" or "7..9".  *last is inclusive.  Refuses a
 * reversed range rather than quietly printing nothing.
 */
int parse_blkrange(const char *s, uint64_t *first, uint64_t *last);

#endif /* UTIL_H */
