/*
 * cmd_shell.c -- `t10fs shell`, an interactive explorer over one structure.
 *
 *   t10fs shell [-p packing] [-B words] [-u unit]... [-w] image
 *
 * A structure has hundreds of directories and thousands of files, and answering
 * "what is in here" with the batch commands means retyping the image path and
 * the PPN for every question.  The shell keeps both, so `cd [10,7,MON]` then
 * `ls` then `type COMMOD.MAC` is three short lines instead of three long ones.
 *
 * READ-ONLY UNLESS `-w`.  Every mutating command is refused without it, by
 * name, and the prompt says which mode it is in.  An explorer is the tool you
 * poke a damaged structure with, and a tool you poke a damaged structure with
 * should not be able to write to it by accident.
 *
 * It assembles nothing.  Every mutating command calls write.c, the same one
 * mutation path `put`, `del`, `cp` and `mv` call -- a shell that grew its own
 * idea of how to make a file would be the second writer this project exists to
 * not have.  See docs/design.md.
 *
 * Not a mount table.  One structure, however many units; opening a second one
 * is a second shell, and there is nothing here that would be shared between
 * them except the argument parsing.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "fsutil.h"
#include "util.h"
#include "image.h"
#include "structure.h"
#include "write.h"
#include "t10fs.h"
#include "t10pack.h"
#include "t10text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <unistd.h>

#define SH_MAXARG 8
#define SH_MAXENT 8192

struct sh {
	t10_str st;
	struct fs_dirspec cwd; /* no PPN = the MFD */
	int writable;
	int quit;
};

/* ------------------------------------------------------------- helpers ---- */

static int
sh_dir(struct sh *s, const struct fs_dirspec *d, t10_loc *at)
{
	return fs_dir_of(&s->st, d, at, "shell");
}

/* `[p,pn]` / `[p,pn,sfd]` / a bare name relative to the cwd / `..` / `/`. */
static int
sh_resolve_dir(struct sh *s, const char *arg, struct fs_dirspec *out)
{
	const char *p = arg;
	uint64_t nam;
	int r;

	if (arg == NULL || strcmp(arg, "/") == 0) {
		memset(out, 0, sizeof *out); /* the MFD */
		return 0;
	}
	if (strcmp(arg, "..") == 0) {
		*out = s->cwd;
		if (out->nsfd > 0)
			out->nsfd--;
		else
			memset(out, 0, sizeof *out);
		return 0;
	}
	if ((r = fs_parse_dir(&p, out)) < 0)
		return -1;
	if (r == 1) {
		if (*p != '\0') {
			fprintf(stderr, "'%s' names a file, not a directory\n", arg);
			return -1;
		}
		return 0;
	}
	/* A bare name is a sub-file directory of the current one. */
	*out = s->cwd;
	if (!out->haveppn) {
		fprintf(stderr, "'%s' is not a directory of the MFD; the MFD holds PPNs, so "
				"say [p,pn]\n",
			arg);
		return -1;
	}
	if (out->nsfd == T10_MAXLVL) {
		fprintf(stderr, "already %d sub-file directories deep, which is the monitor's "
				"own limit\n",
			T10_MAXLVL);
		return -1;
	}
	if (t10_sixbit_pack_folded(arg, &nam) < 0) {
		fprintf(stderr, "'%s' is not a name SIXBIT can hold\n", arg);
		return -1;
	}
	out->sfd[out->nsfd++] = nam;
	return 0;
}

/* A file argument: `NAME.EXT` here, or `[p,pn]NAME.EXT` anywhere. */
static int
sh_resolve_file(struct sh *s, const char *arg, struct fs_dirspec *d, uint64_t *nam, uint64_t *ext)
{
	const char *p = arg;
	int r;

	if ((r = fs_parse_dir(&p, d)) < 0)
		return -1;
	if (r == 0)
		*d = s->cwd;
	if (*p == '\0') {
		fprintf(stderr, "'%s' names a directory, not a file\n", arg);
		return -1;
	}
	return fs_parse_name(p, nam, ext);
}

static int
need_write(struct sh *s, const char *what)
{
	if (s->writable)
		return 0;
	fprintf(stderr, "%s would change the structure, and this shell is read-only; "
			"restart it with -w\n",
		what);
	return -1;
}

/* ------------------------------------------------------------ commands ---- */

static void
sh_ls(struct sh *s, int argc, char **argv)
{
	struct fs_dirspec d;
	t10_dirent *ents;
	t10_loc at, mfd;
	char err[T10_ERRSZ];
	size_t n = 0, i;
	int lng = 0, trunc = 0, k = 1;

	if (argc > 1 && strcmp(argv[1], "-l") == 0) {
		lng = 1;
		k = 2;
	}
	/*
	 * `ls NAME.EXT` means that file.  A sub-file directory name cannot hold
	 * a dot -- it is SIXBIT, and SIXBIT has no `.` -- so the dot decides,
	 * and `..` is already handled above.  Without this the argument is read
	 * as an SFD name and the error talks about SIXBIT, which is true and
	 * unhelpful.
	 */
	if (k < argc && strchr(argv[k], '.') != NULL && strcmp(argv[k], "..") != 0) {
		uint64_t nam, ext;
		t10_dirent one;
		t10_rib rb;
		char nm[T10_SIXBIT_CHARS + 1], ex[4];

		if (sh_resolve_file(s, argv[k], &d, &nam, &ext) < 0)
			return;
		if (sh_dir(s, &d, &at) < 0)
			return;
		if (t10_dir_lookup(&s->st, at, nam, ext, &one, err, sizeof err) != 1) {
			fprintf(stderr, "no such file here\n");
			return;
		}
		fs_name_str(one.nam, nm);
		fs_ext_str(one.ext, ex);
		printf("%s%s%s", nm, ex[0] ? "." : "", ex);
		if (lng && t10_rib_read(&s->st, one.rib, &rb, err, sizeof err) == 0)
			printf("\t%llu words\t%llu blocks\tRIB %llu%s", (unsigned long long)rb.siz,
			       (unsigned long long)rb.alc, (unsigned long long)one.rib.blk,
			       rb.isdir ? "\tdir" : "");
		printf("\n");
		return;
	}
	if (sh_resolve_dir(s, k < argc ? argv[k] : NULL, &d) < 0)
		return;
	if (k >= argc)
		d = s->cwd;
	if (sh_dir(s, &d, &at) < 0)
		return;
	if (t10_sys_block(&s->st, s->st.mfd, &mfd, err, sizeof err) < 0) {
		fprintf(stderr, "%s\n", err);
		return;
	}
	if ((ents = malloc(SH_MAXENT * sizeof *ents)) == NULL)
		return;
	if (t10_dir_read(&s->st, at, ents, SH_MAXENT, &n, &trunc, err, sizeof err) < 0) {
		fprintf(stderr, "%s\n", err);
		free(ents);
		return;
	}
	for (i = 0; i < n; i++) {
		char nm[T10_SIXBIT_CHARS + 1], ex[4];
		t10_rib rb;

		fs_ext_str(ents[i].ext, ex);
		if (at.unit == mfd.unit && at.blk == mfd.blk)
			printf("[%llo,%llo]", (unsigned long long)T10_LH(ents[i].nam),
			       (unsigned long long)T10_RH(ents[i].nam));
		else {
			fs_name_str(ents[i].nam, nm);
			printf("%s%s%s", nm, ex[0] ? "." : "", ex);
		}
		if (lng && ents[i].resolved &&
		    t10_rib_read(&s->st, ents[i].rib, &rb, err, sizeof err) == 0)
			printf("\t%llu words\t%llu blocks%s", (unsigned long long)rb.siz,
			       (unsigned long long)rb.alc, rb.isdir ? "\tdir" : "");
		else if (lng && !ents[i].resolved)
			printf("\t(on unit %u, which was not given)", ents[i].want);
		printf("\n");
	}
	if (trunc)
		fprintf(stderr, "stopped at %d entries; the directory holds more\n", SH_MAXENT);
	free(ents);
}

struct catctx {
	uint64_t left;
	unsigned wpb;
};

static int
catcb(void *ctx, t10_loc at, const uint64_t *w, uint64_t index)
{
	struct catctx *c = ctx;
	unsigned i, k, take;

	(void)at;
	(void)index;
	if (c->left == 0)
		return 1;
	take = c->left < c->wpb ? (unsigned)c->left : c->wpb;
	for (i = 0; i < take; i++) {
		char a[T10_ASCII7_CHARS + 1];

		t10_ascii7_unpack(w[i], a);
		for (k = 0; k < T10_ASCII7_CHARS; k++)
			if (a[k] != '\0')
				fputc(a[k], stdout);
	}
	c->left -= take;
	return c->left == 0;
}

static void
sh_type(struct sh *s, int argc, char **argv)
{
	struct fs_dirspec d;
	struct catctx c;
	uint64_t nam, ext;
	t10_loc at;
	t10_dirent e;
	t10_rib rb;
	char err[T10_ERRSZ];

	if (argc < 2) {
		fprintf(stderr, "type NAME.EXT\n");
		return;
	}
	if (sh_resolve_file(s, argv[1], &d, &nam, &ext) < 0)
		return;
	if (sh_dir(s, &d, &at) < 0)
		return;
	if (t10_dir_lookup(&s->st, at, nam, ext, &e, err, sizeof err) != 1) {
		fprintf(stderr, "no such file here\n");
		return;
	}
	if (t10_rib_read(&s->st, e.rib, &rb, err, sizeof err) < 0) {
		fprintf(stderr, "%s\n", err);
		return;
	}
	memset(&c, 0, sizeof c);
	c.left = rb.siz;
	c.wpb = s->st.units[0].im.wpb;
	if (rb.siz && t10_file_walk(&s->st, e.rib, catcb, &c, err, sizeof err) < 0)
		fprintf(stderr, "%s\n", err);
}

static void
sh_cd(struct sh *s, int argc, char **argv)
{
	struct fs_dirspec d;
	t10_loc at;

	if (sh_resolve_dir(s, argc > 1 ? argv[1] : NULL, &d) < 0)
		return;
	if (sh_dir(s, &d, &at) < 0)
		return; /* it said why; the cwd does not move */
	s->cwd = d;
}

static void
sh_rm(struct sh *s, int argc, char **argv)
{
	struct fs_dirspec d;
	uint64_t nam, ext;
	t10_loc at;
	char err[T10_ERRSZ];

	if (argc < 2) {
		fprintf(stderr, "rm NAME.EXT\n");
		return;
	}
	if (need_write(s, "rm") < 0)
		return;
	if (sh_resolve_file(s, argv[1], &d, &nam, &ext) < 0)
		return;
	if (sh_dir(s, &d, &at) < 0)
		return;
	if (t10_wr_delete(&s->st, at, nam, ext, err, sizeof err) < 0)
		fprintf(stderr, "%s\n", err);
}

static void
sh_mv(struct sh *s, int argc, char **argv)
{
	struct fs_dirspec sd, dd;
	uint64_t snam, sext, dnam, dext;
	t10_loc sat, dat;
	char err[T10_ERRSZ];

	if (argc < 3) {
		fprintf(stderr, "mv SRC.EXT DST.EXT\n");
		return;
	}
	if (need_write(s, "mv") < 0)
		return;
	if (sh_resolve_file(s, argv[1], &sd, &snam, &sext) < 0)
		return;
	if (sh_resolve_file(s, argv[2], &dd, &dnam, &dext) < 0)
		return;
	if (sh_dir(s, &sd, &sat) < 0 || sh_dir(s, &dd, &dat) < 0)
		return;
	if (t10_wr_rename(&s->st, sat, snam, sext, dat, dd.ppn, dnam, dext, err, sizeof err) < 0)
		fprintf(stderr, "%s\n", err);
}

static void
sh_free(struct sh *s)
{
	uint64_t total = 0, freeclu = 0;
	char err[T10_ERRSZ];

	if (t10_sat_count(&s->st, &total, &freeclu, NULL, err, sizeof err) < 0) {
		fprintf(stderr, "%s\n", err);
		return;
	}
	printf("%llu clusters, %llu free (%.1f%%)\n", (unsigned long long)total,
	       (unsigned long long)freeclu, total ? 100.0 * (double)freeclu / (double)total : 0.0);
}

static void
sh_help(void)
{
	printf("  ls [-l] [dir]     list a directory (no argument: this one)\n"
	       "  cd [dir]          [p,pn] / [p,pn,sfd] / an SFD name / .. / (none) = MFD\n"
	       "  pwd               where you are\n"
	       "  type NAME.EXT     print a file as text\n"
	       "  free              storage summary, from the SAT\n"
	       "  rm NAME.EXT       delete a file                       (-w)\n"
	       "  mv SRC DST        rename or move a file               (-w)\n"
	       "  help, quit\n"
	       "A file may be written [p,pn]NAME.EXT to reach outside this directory.\n");
}

/* --------------------------------------------------------------- driver --- */

static int
split(char *line, char **argv, int max)
{
	int n = 0;

	while (*line && n < max) {
		while (*line == ' ' || *line == '\t')
			line++;
		if (*line == '\0')
			break;
		argv[n++] = line;
		while (*line && *line != ' ' && *line != '\t')
			line++;
		if (*line)
			*line++ = '\0';
	}
	return n;
}

static void
sh_do(struct sh *s, char *line)
{
	char *argv[SH_MAXARG];
	char buf[64];
	int argc = split(line, argv, SH_MAXARG);

	if (argc == 0)
		return;
	if (strcmp(argv[0], "quit") == 0 || strcmp(argv[0], "exit") == 0)
		s->quit = 1;
	else if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0)
		sh_help();
	else if (strcmp(argv[0], "ls") == 0 || strcmp(argv[0], "dir") == 0)
		sh_ls(s, argc, argv);
	else if (strcmp(argv[0], "cd") == 0)
		sh_cd(s, argc, argv);
	else if (strcmp(argv[0], "pwd") == 0)
		printf("%s\n", fs_dir_str(&s->cwd, buf, sizeof buf));
	else if (strcmp(argv[0], "type") == 0 || strcmp(argv[0], "cat") == 0)
		sh_type(s, argc, argv);
	else if (strcmp(argv[0], "free") == 0)
		sh_free(s);
	else if (strcmp(argv[0], "rm") == 0 || strcmp(argv[0], "del") == 0)
		sh_rm(s, argc, argv);
	else if (strcmp(argv[0], "mv") == 0)
		sh_mv(s, argc, argv);
	else
		fprintf(stderr, "%s: no such command; `help` lists them\n", argv[0]);
}

int
cmd_shell(int argc, char **argv)
{
	struct fs_units u;
	const t10_pack *pk;
	struct sh s;
	unsigned wpb = 0;
	char line[512], buf[64];
	int c, interactive;

	pk = t10_pack_for(T10_PACK_LE64);
	memset(&s, 0, sizeof s);
	memset(&u, 0, sizeof u);
	optind = 1;
	while ((c = getopt(argc, argv, "p:B:u:w")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'u':
			if (fs_add_unit(&u, optarg, "shell") < 0)
				return 2;
			break;
		case 'w':
			s.writable = 1;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1) {
	usage:
		fs_option_order_hint(argc, argv, optind);
		fprintf(stderr, "usage: t10fs shell [-p packing] [-B words] [-u unit]... [-w] image\n"
				"  An interactive explorer.  READ-ONLY unless -w.\n"
				"  Commands are read from standard input, so it scripts.\n");
		return 2;
	}
	if (fs_open_str(&u, argv[optind], pk, wpb, s.writable, &s.st, "shell") < 0)
		return 1;

	interactive = isatty(0);
	if (interactive)
		printf("%s, %u unit%s.  `help` lists the commands.%s\n", s.st.strname, s.st.nunits,
		       s.st.nunits == 1 ? "" : "s", s.writable ? "  WRITABLE." : "");
	while (!s.quit) {
		if (interactive) {
			printf("%s%s ", fs_dir_str(&s.cwd, buf, sizeof buf), s.writable ? "#" : ">");
			fflush(stdout);
		}
		if (fgets(line, sizeof line, stdin) == NULL)
			break;
		line[strcspn(line, "\r\n")] = '\0';
		sh_do(&s, line);
		fflush(stdout);
	}
	if (t10_str_close_checked(&s.st) < 0 && s.writable)
		fprintf(stderr, "t10fs shell: closing the image failed: %s -- "
				"the structure may be short\n",
			strerror(errno));
	return 0;
}
