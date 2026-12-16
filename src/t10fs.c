/*
 * t10fs -- a single multi-tool for the TOPS-10 disk file structure.
 *
 * Git-style dispatch: `t10fs <command> [args...]`.  This file is the only
 * main() and does nothing but route.
 *
 * Two layers, and the split is the design.  Below: words, and the tools to see
 * through the packing that stores them.  Above: the structure -- HOM block,
 * RIBs, directories -- read only, and every field offset transcribed from the
 * monitor source with a citation, in t10fs.h.  There is no writer.
 *
 *   t10fs info      what a file looks like, at the word layer and above
 *   t10fs dump      print blocks as 36-bit words
 *   t10fs packings  the word packings and how well each is established
 *   t10fs repack    rewrite an image word for word in another packing
 *   t10fs sixbit    encode and decode SIXBIT / 7-bit ASCII
 *   t10fs poke      write words into an image (word level; destructive)
 *   t10fs ls        list the MFD, or a user file directory
 *   t10fs cat       print a file as text
 *   t10fs get       copy a file out to the host
 *   t10fs free      storage allocation summary, from the SAT
 *   t10fs check     check a structure, independently of the reader
 */

#include "cmds.h"

#include <stdio.h>
#include <string.h>

/* clang-format off */		/* the column layout IS the usage message */
static const struct subcmd {
	const char *name;
	int       (*fn)(int, char **);
	const char *help;
} subcmds[] = {
	{ "info",     cmd_info,     "describe an image at the word layer"        },
	{ "dump",     cmd_dump,     "print blocks as 36-bit words"               },
	{ "packings", cmd_packings, "list the word packings"                     },
	{ "repack",   cmd_repack,   "rewrite an image in another word packing"   },
	{ "sixbit",   cmd_sixbit,   "encode/decode SIXBIT and 7-bit ASCII"       },
	{ "poke",     cmd_poke,     "write words into an image (destructive)"    },
	{ "ls",       cmd_ls,       "list the MFD, or a directory: ls img [1,4]"  },
	{ "cat",      cmd_cat,      "print a file as text"                       },
	{ "get",      cmd_get,      "copy a file out to the host"                },
	{ "free",     cmd_free,     "storage allocation summary, from the SAT"   },
	{ "check",    cmd_check,    "check a structure (shares no code with the reader)" },
	{ "manifest", cmd_manifest, "fingerprint a structure: one line per file"  },
	{ "verify",   cmd_verify,   "diff a structure against a manifest"        },
	{ "put",      cmd_put,      "write a host file into a directory (destructive)" },
	{ "del",      cmd_del,      "remove a file from a directory (destructive)"    },
	{ "rm",       cmd_del,      "remove a file -- the same command as del"   },
	{ "cp",       cmd_cp,       "copy a file within the structure (destructive)"  },
	{ "mv",       cmd_mv,       "rename or move a file (destructive)"        },
	{ "mkdir",    cmd_mkdir,    "make a UFD or an SFD (destructive)"         },
	{ "mkfs",     cmd_mkfs,     "create a file structure (TOPS-10: REFRESH)" },
	{ "mkboot",   cmd_mkboot,   "copy a boot chain so SIMH will start it"    },
	{ "cksum",    cmd_cksum,    "the checksum a retrieval pointer carries"   },
	{ "shell",    cmd_shell,    "interactive explorer (read-only unless -w)" },
	{ "tape",     cmd_tape,     "SIMH .tap record framing (container only)"  },
	{ "saveset",  cmd_saveset,  "list or extract a DEC BACKUP save set"      },
	{ "save",     cmd_save,     "write a BACKUP save set onto a .tap image"  },
};

/* clang-format on */

#define NSUB ((int)(sizeof subcmds / sizeof subcmds[0]))

static int
usage(int rc)
{
	int i;

	fprintf(stderr, "usage: t10fs <command> [args...]\n\ncommands:\n");
	for (i = 0; i < NSUB; i++)
		fprintf(stderr, "  %-9s %s\n", subcmds[i].name, subcmds[i].help);
	fprintf(stderr, "\nRun a command with no arguments for its own usage.\n");
	return rc;
}

int
main(int argc, char **argv)
{
	const char *cmd;
	int i;

	if (argc < 2)
		return usage(2);
	cmd = argv[1];
	if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "help") == 0)
		return usage(0);

	for (i = 0; i < NSUB; i++)
		if (strcmp(cmd, subcmds[i].name) == 0)
			return subcmds[i].fn(argc - 1, argv + 1);

	fprintf(stderr, "t10fs: unknown command '%s'\n", cmd);
	return usage(2);
}
