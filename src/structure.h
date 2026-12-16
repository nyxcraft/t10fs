/*
 * structure.h -- the TOPS-10 file structure, read-only.
 *
 * The layer above image.c: it turns blocks of words into a structure, files and
 * directories.  Every offset it uses comes from t10fs.h, which is a
 * transcription of the monitor source with a citation per constant.
 *
 * A STRUCTURE MAY SPAN SEVERAL UNITS, and each unit is a separate file.  That
 * is why nothing here takes a bare block number: a location is a (unit, block)
 * pair, and the three ways of naming one are kept apart deliberately because
 * the format itself keeps them apart --
 *
 *   a retrieval pointer   names a cluster WITHIN A UNIT, and which unit is
 *                         carried by the unit-change pointer that preceded it
 *   a CUP                 packs the unit and a super-cluster into one number
 *   RIBXRA                packs a unit and a cluster, in different fields again
 *   HOMSAT / HOMMFD       are plain block numbers ON UNIT 0
 *
 * Four encodings, and one implementation of each conversion.  Confusing them is
 * a class of bug that only appears on a structure with more than one unit --
 * which is to say, never, until it does.
 *
 * COMMOD.MAC calls the HOM block's file table "LOGICAL BLOCK NO. WITHIN STR
 * (NOT UNIT)", but ONCMOD's GTSRB reads HOMSAT through REDRUN with U still set
 * to the structure's FIRST unit, so the code treats it as a unit-0 block and the
 * comment is not what ships.  On every sample both readings agree, because the
 * values are smaller than one unit; the code wins.
 *
 * NOTHING IN THIS FILE WRITES.  `writable` is passed straight to image.c and
 * exists only so that write.c -- the one mutation path -- can read a structure
 * and mutate it through a single file descriptor per unit rather than opening
 * each unit twice and racing itself.
 *
 * Every store to a block of a STRUCTURE is in write.c: grep for
 * t10_image_write_block and the callers are there, plus `poke` in cmd_word.c,
 * which writes words at a block-and-word offset and knows nothing about files.
 * That is the documented exception, not a second writer.  See docs/design.md.
 *
 * EVERYTHING THAT COMES OFF THE DISK IS BOUNDED BEFORE IT IS USED.  A cluster
 * address is checked against the unit before it becomes a block number, a
 * directory is bounded by its own recorded length, and a RIB chain is
 * cycle-guarded.  s5fs shipped four commands that segfaulted on a cyclic image;
 * a corrupt structure here should produce a message, never a crash.
 */
#ifndef STRUCTURE_H
#define STRUCTURE_H

#include <stdint.h>
#include <stddef.h>
#include "image.h"

/* A RIB chain longer than this is treated as corrupt.  One RIB describes up to
 * 85 pointers of up to 4095 clusters each, so a legitimate chain is short. */
#define T10_MAXRIB 512

/*
 * COMMOD.MAC's LIMNUS is 6 bits -- "NO. OF UNITS IN A RH FILE STRUCTURE (77)"
 * -- so the format allows 63.  This is a build limit, not a format limit, and
 * exceeding it is refused with a message that says which it is, rather than
 * quietly ignoring a unit somebody supplied.
 */
#define T10_MAXUNIT 8

typedef struct {
	t10_image im;	  /* the file holding this unit */
	uint64_t lun;	  /* HOMLUN -- its logical number within the structure */
	char unitname[7]; /* HOMHID */
	char strname[7];  /* HOMSNM, as THIS unit spells it */
	uint64_t nblocks; /* what this unit's own HOM block says the unit holds */
	uint64_t missing; /* claimed, minus what the file actually holds */
	uint64_t hom;	  /* the block its HOM block was read from */
	int present;
} t10_unit;

typedef struct {
	char strname[7]; /* HOMSNM -- the same on every unit */
	t10_unit units[T10_MAXUNIT];
	unsigned nunits; /* highest logical unit supplied, plus one */

	/* Geometry, taken from unit 0 and required to match on every unit. */
	uint64_t bpc;	  /* HOMBPC blocks per cluster */
	uint64_t bsc;	  /* HOMBSC blocks per super cluster */
	uint64_t scu;	  /* HOMSCU super clusters per unit */
	uint64_t spu;	  /* HOMSPU SAT blocks per unit */
	uint64_t nblocks; /* bsc * scu -- blocks per UNIT, not per structure */
	uint64_t hom1;	  /* HOMHOM LH: primary HOM block */
	uint64_t hom2;	  /* HOMHOM RH: redundant HOM block */
	uint64_t mfd;	  /* HOMMFD -- structure-wide block of the MFD's RIB */
	uint64_t sat;	  /* HOMSAT -- structure-wide block of SAT.SYS's RIB */
	uint64_t refresh; /* HOMREF non-zero if the structure needs refreshing */

	/* WRITER-ONLY, and not read from the structure: the APR serial of the
	 * processor this structure is FOR, for RIBUNI.  Zero -- the default --
	 * means "leave RIBUNI blank", which is what every reader here does and
	 * what the monitor itself does to a file whose serial does not match.
	 * Set with t10_wr_set_apr; see write.h. */
	uint64_t wr_apr;

	/* retrieval pointer field positions, from the HOM byte pointers */
	unsigned cnt_p, cnt_s;
	unsigned ck_p, ck_s;
	unsigned cl_p, cl_s;

	/* computed by ONCMOD's CMCWPS; see t10fs.h */
	uint64_t cps; /* clusters per SAT block */
	uint64_t wps; /* words per SAT block */
} t10_str;

/* A place on the structure: which unit, and which block of it. */
typedef struct {
	unsigned unit;
	uint64_t blk;
} t10_loc;

typedef struct {
	uint64_t ppn; /* RIBPPN -- the directory this file lives in */
	uint64_t nam; /* RIBNAM -- SIXBIT, or a PPN for the MFD/a UFD */
	uint64_t ext; /* RIBEXT -- LH is the SIXBIT extension */
	uint64_t siz; /* RIBSIZ -- length in words */
	uint64_t prv; /* RIBPRV -- protection in bits 0-8, then mode and date */
	uint64_t alc; /* RIBALC -- blocks allocated, including both RIBs */
	uint64_t sts; /* RIBSTS */
	uint64_t xra; /* RIBXRA -- next RIB in the chain, or 0 */
	int isdir;    /* RIPDIR */
} t10_rib;

typedef struct {
	uint64_t nam;  /* UFDNAM */
	uint64_t ext;  /* UFDEXT -- LH extension, RH compressed file pointer */
	t10_loc rib;   /* where the CUP resolves to -- only if `resolved` */
	unsigned want; /* the logical unit the CUP names */
	int resolved;  /* 0 if that unit was not supplied */
} t10_dirent;

/*
 * `resolved` is why reading a directory does not fail when one entry lives on a
 * unit nobody supplied.  A structure's MFD names every UFD on every unit, so
 * requiring all of them to open unit 0's own files would make a two-unit
 * structure unreadable in halves -- and it did, until a real one showed it.
 * The entry is listed, marked, and only refused if somebody asks for THAT file.
 */

/*
 * Open a structure from one or more unit files, in any order: each unit's HOM
 * block says which logical unit it is, so the caller does not have to know and
 * cannot get it wrong.  Refuses a set that is not a structure -- units naming
 * different structures, two claiming the same number, a gap in the sequence, or
 * unit 0 absent.
 */
int t10_str_open(t10_str *st, char *const *paths, unsigned npaths, const t10_pack *pk,
		 unsigned wpb, int writable, char *err, size_t errsz);
void t10_str_close(t10_str *st);

/* The same, reporting a close(2) failure -- which is where a full filesystem
 * says a write never reached the disk.  Every MUTATING command must use this;
 * readers have nothing to do about it.  0, or -1. */
int t10_str_close_checked(t10_str *st);

/* One field out of a word, by a byte pointer's P and S.  Zero for a nonsense S,
 * which is what a structure with an unreadable HOM byte pointer yields. */
uint64_t t10_getfield(uint64_t w, unsigned p, unsigned s);

/* Read one block of one unit.  Every read goes through here. */
int t10_str_read_block(t10_str *st, t10_loc at, uint64_t *w, char *err, size_t errsz);

/*
 * The three address encodings.  ONE definition of each, per docs/design.md.
 *
 * t10_sys_block   a block from the HOM block's system-file table: unit 0.
 * t10_cup_block   a compressed file pointer, out of a directory entry.
 * t10_xra_block   an extended RIB address, out of RIBXRA.
 * t10_clu_block   a cluster address out of a retrieval pointer, which is always
 *                 relative to a unit the caller already knows.
 */
int t10_sys_block(const t10_str *st, uint64_t blk, t10_loc *at, char *err, size_t errsz);
int t10_xra_block(const t10_str *st, uint64_t xra, t10_loc *at, char *err, size_t errsz);
int t10_cup_block(const t10_str *st, uint64_t cup, t10_loc *at, char *err, size_t errsz);
int t10_clu_block(const t10_str *st, unsigned unit, uint64_t cluster, t10_loc *at, char *err,
		  size_t errsz);

/* Read a RIB and check its self-identifying words. */
int t10_rib_read(t10_str *st, t10_loc at, t10_rib *rb, char *err, size_t errsz);

/*
 * Walk the retrieval pointers of a file, following the RIB chain.  This is the
 * ONE place that decodes a retrieval pointer; everything that needs a file's
 * blocks goes through it.
 *
 * `seq` counts data pointers from 0, which matters because the monitor treats
 * the first one specially for SAT.SYS.  A non-zero return from `fn` stops the
 * walk.
 *
 * A pointer with a zero cluster COUNT is not data -- it is the unit-change
 * pointer, whose low six bits are the logical unit that the pointers after it
 * belong to (ONCMOD.MAC: `ANDI T2,77 ;IT SHOULD BE LOG. UNIT #`).  This walk
 * consumes those and hands the callback the unit each pointer really refers to.
 * Testing RIPNUB to spot them instead is a bug; see t10fs.h.
 */
typedef int (*t10_ptrfn)(void *ctx, unsigned unit, uint64_t cluster, uint64_t count, uint64_t seq);
int t10_rib_ptrs(t10_str *st, t10_loc rib, t10_ptrfn fn, void *ctx, char *err, size_t errsz);

/*
 * Walk a file's data blocks in order, handing the callback the block's WORDS as
 * well as its location -- the walk has to read each block anyway (see below), so
 * making the caller read it again would double the I/O.  A non-zero return stops
 * the walk (and is returned as 0 -- it means "the caller has what it wanted",
 * not an error).
 *
 * RIB blocks are not data and are skipped.  That means ALL of them: TOPS-10
 * writes a REDUNDANT COPY of every RIB, and both the primary and the copy come
 * out of the file's own allocation -- which is what RIBALC's "# OF BLOCKS
 * ALLOCATED TO FILE INCLUDING BOTH RIBS" is counting.  The copy is not pointed
 * at by anything, so it can only be recognised by reading it, and on a
 * fragmented file it can land in the middle of the data.
 *
 * A block belongs to this file's RIB set if it carries CODRIB and its RIBNAM,
 * RIBEXT and RIBPPN match the file's.  Testing CODRIB alone is not enough: a
 * binary file's data hits 777777 in word 126 often enough to matter -- on the
 * one real multi-RIB file available, seven of its blocks did.
 */
typedef int (*t10_blkfn)(void *ctx, t10_loc at, const uint64_t *w, uint64_t index);
int t10_file_walk(t10_str *st, t10_loc rib, t10_blkfn fn, void *ctx, char *err, size_t errsz);

/* Read up to `maxw` words of a file, bounded by RIBSIZ. */
int t10_file_read(t10_str *st, t10_loc rib, uint64_t *w, size_t maxw, size_t *got, char *err,
		  size_t errsz);

/*
 * Read a directory.  Entries are word pairs bounded by the directory's own
 * RIBSIZ; empty slots are skipped.  *n receives the count, capped at `max`,
 * and *truncated (may be NULL) is set if there were more than `max`.
 */
int t10_dir_read(t10_str *st, t10_loc dirrib, t10_dirent *out, size_t max, size_t *n,
		 int *truncated, char *err, size_t errsz);

/* Find an entry by SIXBIT name and extension.  1 = found, 0 = not, -1 = error. */
int t10_dir_lookup(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, t10_dirent *out,
		   char *err, size_t errsz);

/*
 * Find an entry by name only.  This is not a convenience: a UFD is named in the
 * MFD by its PPN, and COMMOD.MAC says its extension is "UFD IN SIXBIT
 * (USUALLY)" -- so matching on the extension would make finding a directory
 * depend on a word the source itself hedges about.  A separate function rather
 * than a match-anything sentinel, because a blank extension is a real value.
 */
int t10_dir_lookup_name(t10_str *st, t10_loc dirrib, uint64_t nam, t10_dirent *out, char *err,
			size_t errsz);

/*
 * Total and free clusters from the SAT, over the whole structure.  Each unit
 * has its own run of SAT.SYS retrieval pointers and its own HOMSPU blocks of
 * them; *units (may be NULL) receives how many units were actually counted.
 */
int t10_sat_count(t10_str *st, uint64_t *total, uint64_t *freeclu, unsigned *units, char *err,
		  size_t errsz);

#endif /* STRUCTURE_H */
