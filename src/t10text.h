/*
 * t10text.h -- the character encodings a 36-bit word can carry.
 *
 * Deliberately NOT part of t10pack: a packing says how a word is stored in
 * bytes, this says how to read a word's contents as text.  Mixing them is how
 * a reader ends up unable to dump a word it cannot interpret.
 *
 *   SIXBIT   six characters per word, six bits each, character = ASCII - 040.
 *            Covers 040..0137: space, punctuation, digits, A-Z, and [ \ ] ^ _.
 *            There is no lowercase and no way to encode one.  This is what
 *            TOPS-10 filenames, extensions and structure names are in --
 *            confirmed on a real image (docs/on-disk-format.md).
 *
 *   ASCII7   five characters per word in bits 0-34, bit 35 spare.  This is how
 *            text files are stored.  Bit 35 is not part of the text; some
 *            contexts use it as a flag and a reader must not fold it in.
 *
 * REFUSAL, NOT TRUNCATION.  The pack functions return -1 rather than quietly
 * dropping or transforming input.  This is the single most expensive lesson in
 * the s5fs history: silently truncating a name to what the format could hold
 * produced two directory entries that looked distinct, were not, and left the
 * checker calling the result clean.  A name that does not fit is an error at
 * the point it is offered, every time.
 *
 * Case folding is the same rule.  t10_sixbit_pack refuses lowercase because
 * SIXBIT cannot represent it; t10_sixbit_pack_folded upcases first and says so
 * in its name, so the call site records that a transformation was intended.
 */
#ifndef T10TEXT_H
#define T10TEXT_H

#include <stdint.h>
#include <stddef.h>

#define T10_SIXBIT_CHARS 6
#define T10_ASCII7_CHARS 5

/* Can this character be stored? */
int t10_sixbit_ok(int c);
int t10_ascii7_ok(int c);

/* Decode: always writes exactly N characters plus a NUL.  Every SIXBIT code is
 * a printable character, so the SIXBIT decode is total; ASCII7 codes are not,
 * so *_render substitutes '.' for anything unprintable and is what a dump
 * should use. */
void t10_sixbit_unpack(uint64_t w, char out[T10_SIXBIT_CHARS + 1]);
void t10_ascii7_unpack(uint64_t w, char out[T10_ASCII7_CHARS + 1]);
void t10_ascii7_render(uint64_t w, char out[T10_ASCII7_CHARS + 1]);

/* Encode.  Short strings are space-padded on the right (SIXBIT) or NUL-padded
 * (ASCII7), which is the format's own convention and not a transformation of
 * the input.  Returns 0, or -1 if the string is too long or holds a character
 * the encoding cannot represent -- *out is left untouched on failure. */
int t10_sixbit_pack(const char *s, uint64_t *out);
int t10_sixbit_pack_folded(const char *s, uint64_t *out); /* upcases first */
int t10_ascii7_pack(const char *s, uint64_t *out);

#endif /* T10TEXT_H */
