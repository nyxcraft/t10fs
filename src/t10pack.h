/*
 * t10pack.h -- how a 36-bit PDP-10 word is stored in 8-bit bytes.
 *
 * This is the bottom layer, and it is a bigger abstraction than the byte-order
 * codec a byte-addressed filesystem needs.  A PDP-10 file is a sequence of
 * 36-bit words, and 36 does not tile onto 8: there is no "the" way to lay a
 * word down in bytes, only a set of conventions, and different container
 * formats picked different ones.  So the packing is pluggable from the start,
 * and nothing above this layer ever sees a byte.
 *
 * The invariant that matters, inherited from s5fs and worth more here, not
 * less: NEVER lay a host integer over image bytes.  Every word enters through
 * get() and leaves through put(), masked to 36 bits.  A uint64_t carrying a
 * word always has its top 28 bits clear.
 *
 * Bit numbering is DEC's throughout: bit 0 is the most significant, bit 35 the
 * least.  A word is conventionally written as two 18-bit halves, `lh,,rh`,
 * which is exactly the first six and last six digits of the 12-digit octal.
 *
 * SIXBIT and 7-bit ASCII are NOT here.  They are interpretations of a word's
 * contents, not ways of storing one; they live in t10text.c, one layer up.
 *
 * PROVENANCE.  Each packing carries a status, printed by `t10fs packings`,
 * because "we implemented it" and "we know DEC did it this way" are different
 * claims and the difference is the whole discipline of this project:
 *
 *   confirmed     measured against a real image, OR given frame by frame by the
 *                 manual for the hardware that does the packing -- for a layout
 *                 a formatter produces, that manual is the primary source and an
 *                 artifact would only be a second opinion on it.
 *                 See docs/validation.md.
 *   corroborated  an independent implementation lays it out the same way, but
 *                 nothing here has measured it against a real artifact and no
 *                 specification has been found.
 *   structural    a container-level choice with no format to get wrong (byte
 *                 order of a fixed-width container).
 *   unverified    believed to be the historical layout, NOT yet checked against
 *                 documentation, an implementation, or an artifact.  Do not
 *                 build a format decision on one of these until it is promoted.
 */
#ifndef T10PACK_H
#define T10PACK_H

#include <stdint.h>
#include <stddef.h>

#define T10_WORD_BITS 36
#define T10_WORD_MASK UINT64_C(0777777777777)

/* the two 18-bit halves, DEC's `lh,,rh` */
#define T10_LH(w) (((uint64_t)(w) >> 18) & UINT64_C(0777777))
#define T10_RH(w) ((uint64_t)(w) & UINT64_C(0777777))

/* A block is 128 words on every TOPS-10 disk structure seen so far; it is a
 * parameter rather than a constant because that is a structure fact, not a
 * packing fact, and the reader should be able to be told otherwise. */
#define T10_WORDS_PER_BLOCK 128

typedef enum {
	T10_PACK_LE64 = 0, /* keep 0: the zero-initialised default */
	T10_PACK_BE64,
	T10_PACK_CORE,
	T10_PACK_DBD9,
	T10_NPACK
} t10_packing;

/*
 * A packing converts between a group of `words` words and a group of `bytes`
 * bytes.  Groups exist because a packing need not be one word per fixed number
 * of bytes -- get/put take an index within the group so a dense packing (two
 * words per nine bytes, sharing a byte between them) drops in without changing
 * a caller.  dbd9 is exactly that, and it is why the interface is shaped this
 * way rather than as a single stride.
 *
 * A packing whose group holds more than one word may SHARE bytes between them.
 * put() therefore reads the byte it is modifying, and a group is only
 * meaningful once every word in it has been written -- which t10_put_words
 * guarantees and no other caller may assume.
 */
typedef struct {
	const char *name;
	const char *status; /* confirmed / corroborated / structural /
			     * unverified -- see the header comment */
	const char *desc;
	unsigned words; /* words per group */
	unsigned bytes; /* bytes per group */
	uint64_t (*get)(const uint8_t *grp, unsigned i);
	void (*put)(uint8_t *grp, unsigned i, uint64_t w);
} t10_pack;

/* Packing for a regime, or NULL if `p` is out of range. */
const t10_pack *t10_pack_for(t10_packing p);

/* Parse "le64"/"be64"/"core" (and a few aliases); T10_NPACK if unknown. */
t10_packing t10_pack_parse(const char *s);
const char *t10_pack_name(t10_packing p);

/*
 * Bytes needed to hold `nwords` words, rounded up to a whole group.  This is
 * the ONE definition of that arithmetic: s5fs learned that open-coding a
 * layout calculation in four readers gets it wrong in three of them.
 */
size_t t10_pack_bytes(const t10_pack *pk, size_t nwords);

/*
 * Bulk convert.  `buf` must hold t10_pack_bytes(pk, n) bytes.  A trailing
 * partial group is handled: on get, the missing words read as 0; on put, the
 * unused words in the final group are written as 0.
 */
void t10_get_words(const t10_pack *pk, const uint8_t *buf, uint64_t *w, size_t n);
void t10_put_words(const t10_pack *pk, uint8_t *buf, const uint64_t *w, size_t n);

#endif /* T10PACK_H */
