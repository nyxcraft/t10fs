/*
 * write.h -- THE ONE MUTATION PATH.
 *
 * Every store to a block of a TOPS-10 structure in this project happens in
 * write.c.  Front ends call these; they do not assemble RIBs, set SAT bits or
 * edit directories themselves.  That is the rule s5fs earned the hard way and
 * the reason this file exists at all: two front ends that each know how to make
 * a file will eventually make two subtly different filesystems, and the one
 * that is wrong will be the one nobody tested.
 *
 * `poke` is not an exception.  It writes WORDS at a block and word offset,
 * knows nothing about files, and will never learn.
 *
 * The checker is NOT built on this.  cmd_check.c re-derives the format from
 * t10fs.h and shares nothing with either the reader or the writer, so that a
 * structure this code has written and `t10fs check` calls clean is evidence
 * rather than the same opinion twice.  See docs/design.md.
 *
 * WHAT THIS WRITER DOES NOT DO, deliberately and with a message rather than
 * silently:
 *
 *   - it chains at most WR_MAXRIB RIBs, which is eight.  A file needing more
 *     extents than those can describe is refused by name rather than truncated.
 *   - it does not GROW a directory.  A UFD is written with slack, and a new
 *     entry goes into a free slot or into that slack; a directory with neither
 *     is refused by name.  Growing one means editing its RIB while walking it,
 *     which is worth doing separately and testing separately.
 *   - it does not create a structure, a UFD or an SFD.  That needs geometry,
 *     which image.h keeps out on purpose.
 */
#ifndef WRITE_H
#define WRITE_H

#include <stdint.h>
#include <stddef.h>
#include "structure.h"

/*
 * The folded checksum a retrieval pointer carries, from FILIO.MAC's CHKST1:
 *
 *      T4 = STYCKP (the structure's HOMCKP), S = its size field, P forced to 0
 *      so the byte is the LOW S bits of T2
 *   CHKSM1: ADD T2,T1 / LDB T1,T4 / LSH T2,-S / JUMPN T2,CHKSM1
 *
 * -- the TLZA before the loop skips the ADD on the first pass.  The word it is
 * computed over is the FIRST DATA WORD covered by that pointer, which is not
 * the first word of the pointer's first block when that block is one of the
 * file's own RIBs.
 *
 * Verified against every retrieval pointer of the reference pack: 666 of 666
 * agree, once the 160 files whose RIBSTS carries RIPABC -- the monitor's own
 * "always bad checksum" bit -- are left out.  See docs/sources.md.
 */
uint64_t t10_wr_cksum(const t10_str *st, uint64_t word);

/*
 * Write a file into an existing directory.  `data` is nwords of 36-bit words;
 * the file is written with a primary and a redundant RIB, as the monitor writes
 * one, and RIBALC counts both.  Refuses if the name is taken -- replacing is
 * the caller's decision, made by deleting first.
 *
 * A FILE MAY BE SCATTERED, AND MAY STRADDLE UNITS.  One contiguous run on one
 * unit is tried first and separately, because a file whose blocks are together
 * reads in one seek and it is what the monitor's own allocator aims for; only
 * when no unit can hold the file in one piece is it broken into extents, first
 * fit, unit by unit, with a unit-change pointer emitted at each change.
 *
 * This used to demand the single run and refuse otherwise, which meant a
 * structure with plenty of free space but none of it in one piece could not take
 * a file at all -- and a multi-unit structure could be READ but never filled
 * past its largest single free run.
 *
 * Only the first extent has to begin a super cluster, because it carries the
 * prime RIB and a directory entry names a RIB by a compressed file pointer, which
 * is a super-cluster index.  Each extent's pointer carries its own checksum, over
 * the first word of the first block it covers that is not one of the file's own
 * RIBs.
 *
 * AND PAST WHAT ONE RIB CAN DESCRIBE, THE RIBS CHAIN.  The extents are cut into
 * spans, one per RIB; a span begins with its RIB, ends with that RIB's redundant
 * copy, and holds the data between, which is the shape a single-RIB file has
 * repeated.  Each RIB names the next in RIBXRA -- extended bit, RIB number,
 * logical unit and CLUSTER address -- and records in RIBFLR how many DATA blocks
 * came before it.  All of that is FILIO.MAC's EXTRIB, whose GETALC says the model
 * out loud: "2 NON-DATA BLOCKS PER RIB".
 */
int t10_wr_put(t10_str *st, t10_loc dirrib, uint64_t ppn, uint64_t nam, uint64_t ext,
	       uint64_t prot, const uint64_t *data, uint64_t nwords, t10_loc *ribout, char *err,
	       size_t errsz);

/*
 * Remove a file: free its clusters in the SAT and clear its directory entry.
 *
 * The blocks are NOT overwritten.  s5fs learned that freeing a block by writing
 * chain data into it destroys the evidence a later scavenger would need, and
 * there is no reason to repeat it -- the SAT says the space is free, which is
 * the whole of what deletion means here.
 */
int t10_wr_delete(t10_str *st, t10_loc dirrib, uint64_t nam, uint64_t ext, char *err,
		  size_t errsz);

/*
 * Mark blocks as in use without giving them to a file.
 *
 * For things that are ON a structure without being IN it -- the boot chain SIMH
 * reads by physical address, and on a real pack the swapping and bad-block
 * areas.  `check` already understands the idea: a cluster marked in use that no
 * file claims is a note, not a problem, "swapping, bad blocks and anything
 * outside the directory tree live there".  Without this, a later `put` would
 * hand the bootstrap's blocks to a file.
 */
/*
 * The APR serial to write into RIBUNI, for every file created afterwards.
 *
 * THERE IS NO HONEST DEFAULT, which is the same situation as CRASH.EXE's size
 * and gets the same answer: an option, and zero until it is given.  A structure
 * can be carried to a differently configured machine, and FILUUO zeroes RIBUNI
 * outright when its serial does not match the running processor -- so guessing
 * would not even be useful, let alone honest.
 *
 * Passing the right one makes a file this writes byte-identical to a
 * monitor-written one in that word too, which is the last field that differs for
 * a reason other than "these are two different files".  A SIMH KS10 announces
 * its serial at every boot: `CTY system 4097`.
 *
 * The drive mask in the left half is set from the units actually written, but
 * only when a serial is given, because the monitor discards the mask along with
 * everything else when the serial disagrees.
 */
void t10_wr_set_apr(t10_str *st, uint64_t serial);

int t10_wr_reserve(t10_str *st, unsigned unit, uint64_t blk, uint64_t nblocks, char *err,
		   size_t errsz);

/*
 * Make a directory: a UFD in the MFD, or an SFD inside another directory.
 *
 * A DIRECTORY IS A FILE WITH RIPDIR SET.  There is no separate creation path
 * and there should not be one -- it allocates the same way, gets the same two
 * RIBs, and an empty one is simply a file of no words, which is what an empty
 * UFD on a real pack is: RIBSIZ 0 with ten blocks behind it.
 *
 * The name a directory is ENTERED under and the name its RIB calls itself are
 * not always the same thing, which is why this takes both.  A UFD is entered in
 * the MFD under its PPN and its RIB's name word is that PPN too, with SIXBIT
 * UFD for an extension; an SFD is entered under its SIXBIT name with SIXBIT
 * SFD.  Getting that wrong produces a directory the reader finds and the
 * monitor does not, or the other way about.
 *
 * It does NOT create a structure.  That needs geometry, which image.h keeps out
 * on purpose -- see docs/design.md.
 */
int t10_wr_mkdir(t10_str *st, t10_loc parentrib, uint64_t parentppn, uint64_t nam, uint64_t ext,
		 uint64_t ribnam, uint64_t ribext, uint64_t prot, t10_loc *ribout, char *err,
		 size_t errsz);

/*
 * Rename a file, and/or move it to another directory.  NO DATA MOVES: a file's
 * name lives in its directory entry and in its RIBs, and its home directory
 * lives in RIBPPN and RIBUFD, so this is an edit of four words and a pair of
 * directory slots.  Copying the blocks to rename a file would be slower, would
 * need free space to rename a file that fits exactly, and would give a
 * different answer if it ran out half way.
 *
 * BOTH RIBs are updated.  The redundant copy carries the same name, and a
 * rename that changed only the primary would leave the reader's rule for
 * recognising a RIB copy -- name, extension and PPN all matching -- true of one
 * block and false of the other, so the copy would start being read as data.
 * That is a corruption whose symptom appears in the file's CONTENTS, nowhere
 * near the rename that caused it.
 *
 * `dstdir` may be the same directory.  A name already in use at the
 * destination is refused rather than overwritten.
 */
int t10_wr_rename(t10_str *st, t10_loc srcdir, uint64_t nam, uint64_t ext, t10_loc dstdir,
		  uint64_t dstppn, uint64_t newnam, uint64_t newext, char *err, size_t errsz);

#endif /* WRITE_H */
