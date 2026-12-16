/*
 * t10text.c -- SIXBIT and 7-bit ASCII.  See t10text.h.
 *
 * Worked example, from block 1 of a real structure:
 *   0505755000000 -> "HOM   "   ('H'-040 = 050, 'O'-040 = 057, 'M'-040 = 055)
 *   0446353422000 -> "DSKB0 "
 */

#include "t10text.h"
#include "t10pack.h"

#include <string.h>
#include <ctype.h>

int
t10_sixbit_ok(int c)
{
	unsigned char u = (unsigned char)c;

	return u >= 040 && u <= 0137;
}

int
t10_ascii7_ok(int c)
{
	return (unsigned char)c <= 0177;
}

void
t10_sixbit_unpack(uint64_t w, char out[T10_SIXBIT_CHARS + 1])
{
	int i;

	w &= T10_WORD_MASK;
	for (i = 0; i < T10_SIXBIT_CHARS; i++)
		out[i] = (char)(((w >> (30 - 6 * i)) & 077) + 040);
	out[T10_SIXBIT_CHARS] = '\0';
}

void
t10_ascii7_unpack(uint64_t w, char out[T10_ASCII7_CHARS + 1])
{
	int i;

	w &= T10_WORD_MASK;
	for (i = 0; i < T10_ASCII7_CHARS; i++)
		out[i] = (char)((w >> (29 - 7 * i)) & 0177);
	out[T10_ASCII7_CHARS] = '\0';
}

void
t10_ascii7_render(uint64_t w, char out[T10_ASCII7_CHARS + 1])
{
	int i;

	t10_ascii7_unpack(w, out);
	for (i = 0; i < T10_ASCII7_CHARS; i++)
		if (!isprint((unsigned char)out[i]))
			out[i] = '.';
}

static int
sixbit_pack(const char *s, uint64_t *out, int fold)
{
	uint64_t w = 0;
	size_t n, i;

	if (!s)
		return -1;
	n = strlen(s);
	if (n > T10_SIXBIT_CHARS) /* refuse; never truncate */
		return -1;
	for (i = 0; i < T10_SIXBIT_CHARS; i++) {
		int c = i < n ? (unsigned char)s[i] : ' ';

		if (fold)
			c = toupper(c);
		if (!t10_sixbit_ok(c))
			return -1;
		w |= (uint64_t)(c - 040) << (30 - 6 * i);
	}
	*out = w;
	return 0;
}

int
t10_sixbit_pack(const char *s, uint64_t *out)
{
	return sixbit_pack(s, out, 0);
}

int
t10_sixbit_pack_folded(const char *s, uint64_t *out)
{
	return sixbit_pack(s, out, 1);
}

int
t10_ascii7_pack(const char *s, uint64_t *out)
{
	uint64_t w = 0;
	size_t n, i;

	if (!s)
		return -1;
	n = strlen(s);
	if (n > T10_ASCII7_CHARS)
		return -1;
	for (i = 0; i < n; i++) {
		if (!t10_ascii7_ok(s[i]))
			return -1;
		w |= (uint64_t)((unsigned char)s[i]) << (29 - 7 * i);
	}
	*out = w;
	return 0;
}
