/*
 * util.c -- see util.h.
 */

#include "util.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>

const t10_pack *
opt_pack(const char *name)
{
	t10_packing p = t10_pack_parse(name);
	const t10_pack *pk = t10_pack_for(p);
	int i;

	if (pk)
		return pk;
	fprintf(stderr, "unknown packing '%s'; known packings are:", name ? name : "");
	for (i = 0; i < T10_NPACK; i++)
		fprintf(stderr, " %s", t10_pack_name((t10_packing)i));
	fprintf(stderr, "\n");
	return NULL;
}

unsigned
opt_wpb(const char *s)
{
	uint64_t v;

	if (parse_count(s, &v) < 0 || v == 0 || v > 4096) {
		fprintf(stderr, "words per block must be 1..4096, not '%s'\n", s ? s : "");
		return 0;
	}
	return (unsigned)v;
}

/* strtoull in a given base, with the whole string required to be consumed. */
int
parse_u64_base(const char *s, int base, uint64_t *out)
{
	char *end;
	unsigned long long v;

	if (!s || !*s)
		return -1;
	if (isspace((unsigned char)*s) || *s == '-' || *s == '+')
		return -1; /* strtoull would accept these; a word has no sign */
	errno = 0;
	v = strtoull(s, &end, base);
	if (errno == ERANGE || *end != '\0')
		return -1;
	*out = (uint64_t)v;
	return 0;
}

int
parse_count(const char *s, uint64_t *out)
{
	return parse_u64_base(s, 10, out);
}

int
parse_octal18(const char *s, uint64_t *out)
{
	uint64_t v;

	if (parse_u64_base(s, 8, &v) < 0 || v > 0777777)
		return -1;
	*out = v;
	return 0;
}

int
parse_word(const char *s, uint64_t *out)
{
	uint64_t v;

	if (!s || !*s) {
		fprintf(stderr, "empty word value\n");
		return -1;
	}

	if (strncmp(s, "sixbit:", 7) == 0) {
		if (t10_sixbit_pack(s + 7, out) < 0) {
			fprintf(stderr, "'%s' is not SIXBIT: at most %d characters from "
					"space through '_', and no lowercase\n",
				s + 7, T10_SIXBIT_CHARS);
			return -1;
		}
		return 0;
	}
	if (strncmp(s, "ascii:", 6) == 0) {
		if (t10_ascii7_pack(s + 6, out) < 0) {
			fprintf(stderr, "'%s' is not %d or fewer 7-bit characters\n",
				s + 6, T10_ASCII7_CHARS);
			return -1;
		}
		return 0;
	}
	if (strncmp(s, "d:", 2) == 0) {
		if (parse_u64_base(s + 2, 10, &v) < 0) {
			fprintf(stderr, "'%s' is not a decimal number\n", s + 2);
			return -1;
		}
		goto range;
	}
	if (strncmp(s, "0x", 2) == 0 || strncmp(s, "0X", 2) == 0) {
		if (parse_u64_base(s + 2, 16, &v) < 0) {
			fprintf(stderr, "'%s' is not hexadecimal\n", s);
			return -1;
		}
		goto range;
	}
	if (strstr(s, ",,") != NULL) { /* lh,,rh -- the way a PDP-10 word is written */
		char lh[64];
		const char *sep = strstr(s, ",,");
		uint64_t l, r;
		size_t n = (size_t)(sep - s);

		if (n == 0 || n >= sizeof lh) {
			fprintf(stderr, "'%s' is not lh,,rh\n", s);
			return -1;
		}
		memcpy(lh, s, n);
		lh[n] = '\0';
		if (parse_u64_base(lh, 8, &l) < 0 || parse_u64_base(sep + 2, 8, &r) < 0 ||
		    l > 0777777 || r > 0777777) {
			fprintf(stderr, "'%s' is not lh,,rh with two 18-bit octal halves\n", s);
			return -1;
		}
		*out = (l << 18) | r;
		return 0;
	}
	if (parse_u64_base(s, 8, &v) < 0) {
		fprintf(stderr, "'%s' is not octal (this is a PDP-10; use 0x, d: or "
				"sixbit: for anything else)\n",
			s);
		return -1;
	}

range:
	if (v > T10_WORD_MASK) {
		fprintf(stderr, "%s does not fit in 36 bits\n", s);
		return -1;
	}
	*out = v;
	return 0;
}

int
parse_blkrange(const char *s, uint64_t *first, uint64_t *last)
{
	const char *sep;
	char head[64];
	size_t n;
	size_t seplen;

	if (!s || !*s) {
		fprintf(stderr, "empty block range\n");
		return -1;
	}
	if ((sep = strstr(s, "..")) != NULL)
		seplen = 2;
	else if ((sep = strchr(s, '-')) != NULL)
		seplen = 1;
	else {
		if (parse_count(s, first) < 0) {
			fprintf(stderr, "'%s' is not a block number\n", s);
			return -1;
		}
		*last = *first;
		return 0;
	}

	n = (size_t)(sep - s);
	if (n == 0 || n >= sizeof head) {
		fprintf(stderr, "'%s' is not a block range\n", s);
		return -1;
	}
	memcpy(head, s, n);
	head[n] = '\0';
	if (parse_count(head, first) < 0 || parse_count(sep + seplen, last) < 0) {
		fprintf(stderr, "'%s' is not a block range like 1 or 1-9\n", s);
		return -1;
	}
	if (*last < *first) {
		fprintf(stderr, "block range %s runs backwards\n", s);
		return -1;
	}
	return 0;
}
