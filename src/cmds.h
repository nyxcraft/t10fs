/*
 * cmds.h -- one prototype per subcommand.  Each takes (argc, argv) with argv[0]
 * being the subcommand name, exactly as main() saw it minus the program name,
 * and returns a process exit status.
 *
 * Every command in this phase is read-only except `poke`, which is a word-level
 * editor and says so.  There is no filesystem writer yet; when there is, it goes
 * behind ONE mutation path and these front ends call it rather than reimplement
 * it.  See docs/design.md.
 */
#ifndef CMDS_H
#define CMDS_H

int cmd_dump(int, char **);	/* print blocks as words */
int cmd_info(int, char **);	/* what is this file, at the word layer */
int cmd_packings(int, char **); /* list the word packings */
int cmd_repack(int, char **);	/* rewrite an image in another packing */
int cmd_sixbit(int, char **);	/* SIXBIT / ASCII7 encode and decode */
int cmd_poke(int, char **);	/* write words into an image (destructive) */

/* the structure layer: read-only, over structure.c */
int cmd_ls(int, char **);   /* list the MFD or a user file directory */
int cmd_cat(int, char **);  /* print a file as text */
int cmd_get(int, char **);  /* copy a file out to the host */
int cmd_free(int, char **); /* storage allocation summary, from the SAT */

/* the checker: shares no interpretation code with the reader, on purpose */
int cmd_check(int, char **);

/*
 * The mutating commands.  Both go through write.c, which is the one mutation
 * path -- see write.h.  They are the only commands here that are not read-only
 * apart from `poke`, which writes words and knows nothing about files.
 */
int cmd_put(int, char **);    /* a host file into a directory */
int cmd_del(int, char **);    /* remove a file; `rm` is the same command */
int cmd_cp(int, char **);     /* copy a file within the structure */
int cmd_mv(int, char **);     /* rename a file, and/or move it */
int cmd_mkdir(int, char **);  /* make a UFD or an SFD (not a structure) */
int cmd_mkfs(int, char **);   /* make a STRUCTURE; TOPS-10 calls it REFRESH */
int cmd_mkboot(int, char **); /* copy the boot chain SIMH's ROM reads */

/* the magtape CONTAINER layer: SIMH .tap record framing, nothing above it */
int cmd_tape(int, char **);

/* ...and the ARCHIVE layer over it: DEC BACKUP save sets, read and written */
int cmd_saveset(int, char **); /* list or extract one */
int cmd_save(int, char **);    /* write one, from files on a structure */

/* an interactive explorer; read-only unless -w, and it calls write.c like
 * everything else that mutates */
int cmd_shell(int, char **);

/* the retrieval pointer checksum, on its own so the arithmetic is testable */
int cmd_cksum(int, char **);

/* fingerprint a structure, and diff one against a fingerprint */
int cmd_manifest(int, char **); /* one line per file: type, size, checksum */
int cmd_verify(int, char **);	/* what changed since that manifest */

#endif /* CMDS_H */
