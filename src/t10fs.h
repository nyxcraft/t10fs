/*
 * t10fs.h -- on-disk layout of the TOPS-10 disk file structure.
 *
 * EVERY CONSTANT HERE IS A TRANSCRIPTION, NOT A RECONSTRUCTION.
 *
 * The source is COMMOD.MAC from the TOPS-10 monitor, which defines each on-disk
 * word offset as a commented assembler symbol.  The copy read is:
 *
 *     tape    BB-JR93K-BB, saveset "TOPS-10 monitor 704B(33714)", 16-Feb-1990
 *     file    10,7/mon/commod.mac
 *     via     http://pdp-10.trailing-edge.com/bb-jr93k-bb/01/10,7/mon/commod.mac.html
 *
 * Offsets are written in OCTAL below because the source writes them in octal:
 * `HOMMFD==:46` is `T10_HOM_MFD 046` here, so a reader can check a line against
 * the source by eye without converting anything.  The monitor's own symbol is
 * named in each comment for the same reason.
 *
 * VERSION SPAN, MEASURED.  Every symbol this header cites -- all 84 of them, the
 * list taken out of these comments rather than kept beside them -- was compared
 * across four COMMOD.MAC:
 *
 *     6.03    1977-03-22   dec-10-omona-u-mc9
 *     6.03A   1978-09-21   de-10-omona-v-mc9
 *     7.03    1985-11-13   BB-X140B
 *     7.04    1989-11-29   BB-JR93K-BB, and read off the disk, not downloaded
 *
 * 82 are IDENTICAL in all four: every word offset, every block code, every status
 * bit, every field width.  Two changed, and both are MONGEN protection defaults
 * rather than layout: SYRDPR went 555000 -> 355000 and SYNRPR 557000 -> 357000
 * between 6.03 and 6.03A.  This header carries the later pair, which is what the
 * pack it is validated against was refreshed with, and each is marked below.
 *
 * `sh tests/version-diff.sh` re-runs the whole comparison; it needs the network,
 * so it is not part of `make test`.
 *
 * 5.x IS NOT IN THE ARCHIVE -- that 1977 file is the oldest COMMOD.MAC in it --
 * and 5.x is the era in which this structure was still moving: the disk service
 * was rewritten in 5.01 and again in 5.02, and sub-file directories only arrived
 * in 5.06.  So nothing here claims 5.x, and that is a statement about what
 * changed rather than a formality.  See docs/sources.md.
 *
 * STATUS MARKERS in the comments:
 *     [v]       read in the source AND seen to decode correctly on a real structure
 *     [s]       read in the source, not yet exercised against a real structure
 *     [v==SYM]  the same word or value as SYM, which is the name the code uses.
 *               The evidence for it is SYM's evidence; it is transcribed under
 *               both names because COMMOD.MAC defines both.
 * A field marked [s] is not less trustworthy as a transcription -- it is less
 * trustworthy as an understanding, and a reader should not lean on it.
 *
 * `sh tests/fields.sh` holds these markers to account.  It cannot confirm a [v]
 * -- only `make oracle` against a real image earns that -- but it can refute
 * one, because a field that no line of code reads cannot have been seen to
 * decode correctly on anything.  It found six that claimed more than they had:
 * three were aliases, and now say so, and three had never been read by anything
 * and are now [s].
 *
 * NOTHING IN THIS FILE IS A C STRUCT, and nothing ever will be.  A PDP-10 word
 * is 36 bits; there is no host type that is one.  Every field is fetched by
 * word index from a uint64_t[] that came through t10pack.  See docs/design.md.
 */
#ifndef T10FS_H
#define T10FS_H

#include "t10pack.h"

/*
 * clang-format off -- EVERYTHING BELOW IS ONE TABLE.
 *
 * This whole file is the transcription: a column of symbols, a column of
 * values, and a column of the monitor's own name for each with its evidence
 * marker at the right margin.  Those columns ARE the documentation -- reading
 * a value against its COMMOD.MAC symbol by eye is the check this file exists
 * to make possible -- and clang-format cannot see that, so it re-wraps the
 * continuation comments and the alignment goes.
 *
 * .clang-format's own header names this case ("the field-offset defines in
 * pdp11fs.h") and says to fence it.  It was not fenced, and three multi-line
 * comments added later drifted, which is how the rule was found to be unenforced.
 * `make lint` now checks it.
 */
/* clang-format off */

/* ---- parameters that are not offsets ---- COMMOD.MAC "LIMITS OF VARIOUS
 * FIELD WIDTHS IN FILE STRUCTURES" ---- */

#define T10_BLKSIZ 0200 /* XP BLKSIZ,^D128   words in a disk block -- the \
			  *         code spells this T10_WORDS_PER_BLOCK, \
			  *         in t10pack.h, because the word layer \
			  *         needs it and must not depend on the \
			  *         structure layer  [v==WORDS_PER_BLOCK] */
#define T10_MAXLVL 5	/* XP MAXLVL,5       max nested SFDs              [s] */
#define T10_MLACTS 39	/* ND MLACTS,^D39    max account string chars     [s] */
#define T10_ACTSTL 8	/* MLACTS/^D5+1      account string, in words     [v] */

/* ---- words shared by more than one kind of disk block ----
 * COMMOD.MAC "BLK - PARAMETERS WHICH APPEAR IN MORE THAN ONE DISK BLOCK" ---- */

#define T10_BLK_NAM 0000 /* BLKNAM  SIXBIT name of block (HOM, BAT) [v==HOM_NAM] */
#define T10_BLK_COD 0176 /* BLKCOD  self-identifying code, RH only        [v] */
#define T10_BLK_SLF 0177 /* BLKSLF  logical block within UNIT, identifies  \
			  *         itself -- NOTE a copy of a block keeps \
			  *         the original's value                  [v] */

#define T10_CODHOM 0707070 /* CODHOM  the code word in a HOM block        [v] */
#define T10_CODRIB 0777777 /* CODRIB  the code word in a RIB              [v] */
#define T10_CODBAT 0606060 /* CODBAT  ...and in a BAT block               [v] */

/*
 * The BAT block -- the bad-allocation table.  COMMOD's `XP LBOBAT,1` is the
 * "# OF BLOCKS BOTH BAT BLOCKS ARE OFFSET FROM HOME BLOCK", so they sit one
 * past each HOM block: on every sample pack, blocks 2 and 11.
 *
 * A structure without them is READABLE -- nothing in this project needs one --
 * and will not come up: the monitor says
 *
 *   % RPA1 first BAT block consistency error
 *   % Unit RPA1 - both BAT blocks are bad
 *
 * and stops to ask whether to initialize them.
 *
 * An empty one is four words.  BAFFIR's left half is the space left for bad
 * regions and its right half is where they start; a real pack carries
 * 777606,,000004, and 777606 is -122, which is BLKCOD minus BAFREG -- so it is
 * computed here rather than written down.                                [v]
 */
#define T10_BAT_NAM 0 /* BAFNAM  SIXBIT `BAT`                           [v] */
#define T10_BAT_FIR 1 /* BAFFIR  LH -words available, RH first region    [v] */
/*
 * WORD 2 IS THREE FIELDS, reached by byte pointer, and COMMOD gives the sizes
 * and positions.  MACRO-10's `POINT S,Y,P` puts the byte's RIGHT end at bit P:
 *
 *      BAFNBS  size 9, pos 8   bits 0-8    bad 128-word BLOCKS the MAP found
 *      BAFNBR  size 9, pos 17  bits 9-17   bad REGIONS (entry pairs) MAP found
 *      BAFKDC  size 7, pos 24  bits 18-24  controller device code MAP used
 *
 * BAFNBS and BAFNBR are different counts of the same damage -- blocks against
 * regions -- which is why the walk uses BAFNBR and a naive reader that grabs
 * word 2 whole gets neither.
 */
#define T10_BAT_NBS 2 /* BAFNBS  bad BLOCKS the MAP found, bits 0-8      [v] */
#define T10_BAT_NBR_P 18 /* BAFNBR at bits 9-17: shift, then mask 0777   [v] */
#define T10_BAT_NBR_M 0777
#define T10_BAT_CNT 3 /* BAFCNT  regions the monitor has appended        [s] */
#define T10_BAT_REG 4 /* BAFREG  the first bad-region pair               [v] */

/*
 * ---- A BAD-REGION ENTRY: two words, and TWO FORMATS ----
 *
 * Word 0 is byte fields COMMOD gives exactly.  Word 1 is the logical block
 * address of the first bad block, sharing space with the version and error bits,
 * and how far it extends depends on a flag in word 0.  ONCMOD's CHKBAT prints the
 * table, and the decode is there:
 *
 *      MOVE  T1,BAFELB##(P2)  ;GET START OF REGION
 *      TLZ   T1,BATMSK##      ;MASK OUT ALL BUT ADDR
 *      MOVEI T2,BAPNTP##      ;IF OLD STYLE
 *      TDNN  T2,BAFAPN##(P2)  ;CHECK IT
 *      HRRZS T1               ;ONLY 18 BITS COUNT
 *
 * BATMSK is 777000, the top nine bits of the left half, and that is where BAFVER
 * (bits 0-2) and BAFERR (bits 3-5, values 40000/20000/10000) live.  Clearing it
 * leaves the low nine bits of the left half plus the whole right half: 27 bits of
 * block address.
 *
 * THEN THE FORMAT FLAG.  BAPNTP (40000) in WORD 0 means "new-style entry".  Absent,
 * the entry is old-style and `HRRZS` keeps only the right 18 bits.
 *
 * The two widths explain each other: 18 bits reaches 262,143 blocks, and an RP06
 * is 307,800.  An old-style entry cannot address the whole of the drive this
 * project's reference pack came off, which is presumably why the new style exists.
 *
 * NOT VERIFIED AGAINST AN ARTIFACT: no drive available here has a bad region, so
 * this is transcription plus that arithmetic.  `check` uses it only to bound a
 * region against the unit, never to act on it.                              [s]
 */
#define T10_BAT_ELB 1	     /* BAFELB, within the two-word entry */
#define T10_BATMSK 0777000   /* version and error bits, in the LH */
/*
 * BAPNTP is bit 21 -- 40000 in the RIGHT half, unshifted.  It sits in the one
 * spare bit between BAFKNM (bits 18-20) and BAFAPN (bits 22-35), which is how its
 * position is pinned down: COMMOD gives it only as a value.  BAFNBB is bits 0-8,
 * the TOP nine of the left half, so it is (word >> 27) & 777 and not a low mask.
 * Both were briefly wrong here in the obvious direction.
 */
#define T10_BAT_NTP 040000   /* BAPNTP in word 0, bit 21: new-style entry */
#define T10_BAT_NBB_M 0777   /* BAFNBB: bad blocks - 1, at bits 0-8       */
#define T10_BAT_OFF 1 /* LBOBAT  blocks from a HOM block to its BAT      [v] */

/* ---- the HOM block ----
 * COMMOD.MAC "HOM: WORD POSITIONS IN HOME FILE DATA BLOCK".
 * Only the fields this project has a use for are transcribed; the source has
 * more, and adding one means reading it there, not guessing here. */

#define T10_HOM_NAM 0000 /* HOMNAM  SIXBIT "HOM"                          [v] */
#define T10_HOM_HID 0001 /* HOMHID  SIXBIT unit ID                        [v] */
/*
 * ---- DRIVE GEOMETRY, from RPXKON.MAC's device tables ----
 *
 * The only physical geometry the monitor keeps, and it keeps three parallel
 * tables indexed by unit type:
 *
 *      BLKPRU: 154280  ;(RP04/05) 406 CYLINDERS      blocks per unit
 *              307800  ;(RP06)    810 CYLINDERS
 *              123150  ;(RM03)    821 CYLINDERS
 *              865504  ;(RP07)    629 CYL, 32 SURF, 43 SECT
 *      BLKPUM: 156180 / 309700 / 123450 / 866880     maintenance mode
 *      BLKPTC: 20,,380 / 20,,380 / 30,,150 / 43,,1376  blocks per track,,cyl
 *
 * Every row is arithmetically self-consistent: 810 x 380 = 307800, 406 x 380 =
 * 154280, 821 x 150 = 123150, 629 x 1376 = 865504.
 *
 * THE CONVERSION is CONEC2 in RPXKON plus the sector split at RPXDGO:
 *
 *      MOVE  T2,UNIBLK(U)   ;GET DESIRED BLOCK
 *      LDB   T3,UNYBPY##    ;BLOCKS PER CYLINDER
 *      IDIVI T2,(T3)        ;COMPUTE CYLINDER IN T2   (remainder in T3)
 *      LDB   T4,UNYBPT##    ;BLOCKS PER TRACK
 *      IDIVI T3,(T4)        ;COMPUTE SECTOR, BLOCK    (track in T3, sector T4)
 *
 * so cylinder = blk / bpcyl, track = (blk % bpcyl) / bptrk, sector = blk % bptrk.
 * Nothing on the disk stores it: physical addressing exists only in the driver,
 * which is why a structure is portable between drive types of the same size. */
/* clang-format off */
struct t10_drive {
	const char *name;
	uint64_t blocks;     /* BLKPRU */
	uint64_t maint;      /* BLKPUM */
	unsigned bptrk;      /* BLKPTC left half  */
	unsigned bpcyl;      /* BLKPTC right half */
};
#define T10_DRIVES { 	{ "RP04/05", 154280, 156180, 20,  380 }, 	{ "RP06",    307800, 309700, 20,  380 }, 	{ "RM03",    123150, 123450, 30,  150 }, 	{ "RP07",    865504, 866880, 43, 1376 }, }
/* clang-format on */

#define T10_HOM_PHY 0002 /* HOMPHY  LH=PHYSICAL ADDRESS OF THIS HOME BLOCK \
			  *         ON THIS UNIT, RH=of the other      [s] */
#define T10_HOM_SRC 0003 /* HOMSRC  position of this STR in the search list [v] */
#define T10_HOM_SNM 0004 /* HOMSNM  SIXBIT file structure name            [v] */
#define T10_HOM_NXT 0005 /* HOMNXT  SIXBIT unit ID of next unit in STR    [s] */
#define T10_HOM_PRV 0006 /* HOMPRV  SIXBIT unit ID of previous unit       [v] */
#define T10_HOM_LOG 0007 /* HOMLOG  SIXBIT logical unit number in STR     [s] */
#define T10_HOM_LUN 0010 /* HOMLUN  logical unit number within STR        [v] */
#define T10_HOM_PPN 0011 /* HOMPPN  PPN of the user who refreshed         [s] */
#define T10_HOM_HOM 0012 /* HOMHOM  LH=LBN of 1st HOM block within unit, \
			  *         RH=LBN of the redundant one           [v] */
#define T10_HOM_GRP 0013 /* HOMGRP  blocks (not clusters) per group       [s] */
#define T10_HOM_BSC 0014 /* HOMBSC  blocks per super cluster              [v] */
#define T10_HOM_SCU 0015 /* HOMSCU  super clusters per unit               [v] */
#define T10_HOM_CNP 0016 /* HOMCNP  byte ptr: cluster COUNT in a ret ptr  [v] */
#define T10_HOM_CKP 0017 /* HOMCKP  byte ptr: CHECKSUM in a ret ptr       [v] */
#define T10_HOM_CLP 0020 /* HOMCLP  byte ptr: cluster ADDRESS in a ret ptr [v] */
#define T10_HOM_BPC 0021 /* HOMBPC  blocks per cluster (whole STR)        [v] */
#define T10_HOM_K4S 0022 /* HOMK4S  K words of this unit used for swapping [v] */
#define T10_HOM_SLB 0027 /* HOMSLB  1st logical block on unit for swapping [v] */
#define T10_HOM_REF 0023 /* HOMREF  non-zero if the STR must be refreshed [v] */
#define T10_HOM_SIC 0024 /* HOMSIC  # SAT blocks in core                  [s] */
#define T10_HOM_SPU 0031 /* HOMSPU  # SAT blocks per unit                 [v] */

/* HOMTAB: the table of logical block numbers, within the STRUCTURE (not the
 * unit), of the FIRST RIB of each system file. */
#define T10_HOM_TAB 0034 /* HOMTAB  first entry, == HOMSAT          [v==HOM_SAT] */
#define T10_HOM_SAT 0034 /* HOMSAT  SAT.SYS                               [v] */
#define T10_HOM_HMS 0035 /* HOMHMS  HOME.SYS                              [v] */
#define T10_HOM_SWP 0036 /* HOMSWP  SWAP.SYS                              [v] */
#define T10_HOM_MNT 0037 /* HOMMNT  MAINT.SYS                             [s] */
#define T10_HOM_BAD 0040 /* HOMBAD  BADBLK.SYS                            [v] */
#define T10_HOM_CRS 0041 /* HOMCRS  CRASH.EXE                             [v] */
#define T10_HOM_SNP 0042 /* HOMSNP  SNAP.SYS                              [s] */
#define T10_HOM_RCV 0043 /* HOMRCV  RECOV.SYS                             [s] */
#define T10_HOM_SUF 0044 /* HOMSUF  the SYS UFD                           [v] */
#define T10_HOM_PUF 0045 /* HOMPUF  the PRINTR UFD                        [s] */
#define T10_HOM_MFD 0046 /* HOMMFD  the MFD, [1,1].UFD                    [v] */
#define T10_HOM_PT1 0047 /* HOMPT1  copy of the MFD's 1st retrieval ptr   [v] */
#define T10_HOM_UN1 0050 /* HOMUN1  logical unit on which the MFD begins --   \
			  *         ONCMOD trusts it rather than deriving it: \
			  *         `CAME T2,HOMUN1 / POPJ P,` is how a unit  \
			  *         decides it has NO MFD.  check compares it \
			  *         with where HOMMFD lands             [v] */
/* K words of CRASH.SAV/CRASH.EXE.  ONCMOD turns it into blocks with `LSH
 * T1,BLKSPK` and then `ADDI T1,4 ;ALLOCATE 1 MORE PAGE FOR EXE DIRECTORY`, so
 * 512 here is 4100 blocks -- which is what the reference pack's CRASH.EXE
 * has, to the block.                                                     [v] */
#define T10_HOM_K4C 0105 /* HOMK4C                                        [v] */

/*
 * The volume-label fields, and the one the monitor will not mount a pack
 * without.  Three words each, twelve characters, and NOT packed the way any
 * other text in this format is: four SEVEN-bit bytes per word, at the positions
 * ONCMOD's VOLPTT gives --
 *
 *      VOLPTT: POINT 7,0,17 / POINT 7,0,9 / POINT 7,0,35 / POINT 7,0,27
 *
 * -- which is bits 11-17, 3-9, 29-35 and 21-27, in that order.  COMMOD calls
 * them "12 PDP-11 BYTES", which is what that layout is: two bytes per halfword,
 * the low seven bits of each.
 *
 * ONCMOD's CHKVSY reads HOMVSY and requires it to say `TOPS-10`; anything else
 * gets "foreign pack mounted (considered offline)" and the unit is ignored.  A
 * structure without it is perfectly readable and will never be mounted.   [v]
 */
#define T10_HOM_VID 0165 /* HOMVID  volume ID, 3 words, 12 bytes          [v] */
#define T10_HOM_OWN 0170 /* HOMOWN  owner name                            [v] */
#define T10_HOM_VSY 0173 /* HOMVSY  system type; must read `TOPS-10`      [v] */
#define T10_HOM_VOLW 3	 /* ...words in each of the three                 [v] */

/* ---- the RIB, the inode analogue ----
 * COMMOD.MAC "RIB WORD POSITIONS FOR RETRIEVAL INFORMATION BLOCK" ---- */

#define T10_RIB_FIR 0000 /* RIBFIR  AOBJN ptr to the first retrieval pointer: \
			  *         LH = -(max pointers), RH = rel addr of    \
			  *         the first                             [v] */
#define T10_RIB_PPN 0001 /* RIBPPN  PPN of the UFD this file appears in   [v] */
#define T10_RIB_NAM 0002 /* RIBNAM  SIXBIT file name -- or the octal PPN, \
			  *         if this file is the MFD or a UFD      [v] */
#define T10_RIB_EXT 0003 /* RIBEXT  LH = SIXBIT extension (3 chars), \
			  *         bits 24-35 = access date              [v] */
#define T10_RIB_PRV 0004 /* RIBPRV  0-8 access, 9-12 mode, 13-23 creation \
			  *         time, 24-35 creation date -- DIRECT   \
			  *         prints the access bits we write back  \
			  *         as <055>, and the monitor ENFORCES    \
			  *         them: 057 earns ?Lookup error 2      [v] */
/* RB.MOD -- the file's I/O mode, RIBPRV bits 9-12.  BACKUP copies it into a save
 * set's A$MODE and branches on it for byte size and length; see backup.h.   [v] */
#define T10_PRV_MOD(w) (((w) >> 23) & 017)
#define T10_RIB_SIZ 0005 /* RIBSIZ  length in WORDS, as a 36-bit count    [v] */
#define T10_RIB_VER 0006 /* RIBVER  version number                        [s] */
#define T10_RIB_EST 0010 /* RIBEST  estimated length                      [s] */
#define T10_RIB_ALC 0011 /* RIBALC  blocks allocated, INCLUDING both RIBs -- \
			  *         "both" means the primary AND the         \
			  *         REDUNDANT COPY that TOPS-10 writes of    \
			  *         every RIB, each taking a block of the    \
			  *         file's own allocation                 [v] */
#define T10_RIB_POS 0012 /* RIBPOS  (ENT) logical block within STR of the     \
			  *         last allocated group.  Defined in COMMOD  \
			  *         and referenced by NO other monitor module \
			  *         -- vestigial in 7.04, and zero on DEC's   \
			  *         own files                           [s] */
/*
 * RIBUNI -- TWO FIELDS IN ONE WORD, and this project called it one for a long
 * time ("an APR serial number", "its low fifteen bits").  COMMOD defines it over
 * a reserved slot:
 *
 *      RIBFT1==:13             ;ARG SAVED FOR FUTURE FOR DIGITAL TO DEFINE
 *      RIBUNI==:RIBFT1         ;(PRIV'D) UNITS WHICH WROTE FILE
 *
 * and FILUUO's CLSRI9 fills both halves at close:
 *
 *      CLSRI9: LDB   T2,UNYKNM##     ;KONTROL NUMBER
 *              LSH   T2,17
 *              IOR   T2,.C0ASN##     ;APR NUMBER
 *              HRRZ  T3,RIBUNI##+1(T1)
 *              CAIE  T3,(T2)         ;SAME AS BEFORE?
 *              SETZM RIBUNI##+1(T1)  ;NO, NO UNITS YET WROTE
 *              HRRM  T2,RIBUNI##+1(T1)
 *
 * RH is the APR serial -- `HRRM` keeps only the right half, so the kontrol
 * number shifted up by 17 is discarded and what lands is `.C0ASN`.  On the
 * reference pack it is 010001, decimal 4097, which is what a SIMH KS10 prints as
 * `CTY system 4097` at every boot.
 *
 * LH is a BITMASK OF THE PHYSICAL DRIVES that wrote the file, one bit each --
 * "UNITS WHICH WROTE FILE", exactly as the comment says.  ORINUN lights them:
 *
 *      ORINUN: MOVSI T2,1            ;BIT FOR DRIVE 0
 *              LSH   T2,@UDBPDN(U)   ;POSITION BIT FOR PHYSICAL DRIVE NUMBER
 *              IORM  T2,RIBUNI##+1(T1)
 *
 * `MOVSI` puts the bit in the LEFT half, so drive 0 is LH bit 0 -- and the
 * reference pack's 000001,,010001 reads as "drive 0, processor 4097".
 *
 * THE TWO HALVES ARE NOT INDEPENDENT.  CLSRI9 compares the stored serial with
 * the running processor's and ZEROES THE WHOLE WORD when they differ, mask
 * included.  So a drive mask written without the right serial is not a partial
 * truth, it is discarded -- which is why -S gates the entire field here rather
 * than the mask being filled in unconditionally.
 */
#define T10_RIB_UNI 0013			   /* RIBUNI  drive mask,,APR serial -- matches DEC's own \
						    *         file exactly when -S names it          [v] */
#define T10_UNI_APR 0777777			   /* RH: the APR serial, .C0ASN          [v] */
#define T10_UNI_DRV(n) (UINT64_C(1) << (18 + (n))) /* LH: ORINUN's bit [v] */
#define T10_RIB_DEV 0016			   /* RIBDEV  structure name the file starts on     [s] */
#define T10_RIB_STS 0017			   /* RIBSTS  status bits, LH for the UFD, RH for \
						    *         this file                             [v] */
#define T10_RIB_QTF 0022			   /* RIBQTF  (UFD ONLY) logged-in quota, in blocks [v] */
#define T10_RIB_QTO 0023			   /* RIBQTO  (UFD ONLY) logged-out quota           [v] */
/* What every UFD on the reference pack carries in both: the largest positive
 * 36-bit number, which is how TOPS-10 spells "no limit".                  [v] */
#define T10_QTAINF UINT64_C(0377777777777)
#define T10_RIB_AUT 0026 /* RIBAUT  PPN of the author                     [s] */
#define T10_RIB_UFD 0032 /* RIBUFD  LBN within STR of the UFD data block -- \
			  *         left zero, individual lookups worked    \
			  *         and only the monitor's WILDCARD scan    \
			  *         noticed; see validation.md          [v] */
#define T10_RIB_FLR 0033 /* RIBFLR  relative block in file of the first \
			  *         block described by this RIB           [s] */
#define T10_RIB_XRA 0034 /* RIBXRA  extended RIB address: the NEXT RIB in \
			  *         the chain, or 0                       [v] */

/*
 * RIBXRA is NOT a block number.  It is a copy of the monitor's DEVRIB word --
 * FILIO.MAC builds it with `LDB T1,STYCLP ;EXTRACT CLUSTER ADDRESS FROM
 * POINTER / DPB T1,DEYRBA / DPB T3,DEYRBU ;INSERT EXTENDED RIB LOGICAL UNIT
 * NUMBER` -- so it packs a unit and a CLUSTER address:
 *
 *   DEVRIB::  bit 0 = 1 if an extended RIB
 *     DESRBC==:^D8   DENRBC==^D8    count of RIBs
 *     DESRBU==^D4    DENRBU==^D12   logical unit within the structure
 *     DESRBA==^D23   DENRBA==^D35   cluster address
 *
 * A `POINT S,x,P` byte ends at DEC bit P, so in value terms the cluster address
 * is bits 0-22 and the unit is bits 23-26.  Note the unit here is FOUR bits,
 * while the unit-change retrieval pointer's is six (LIMNUS) -- different fields,
 * different widths, and a reader that assumes one width for both is wrong on
 * a structure with more than 15 units.
 *
 * VERIFIED, but not from any sample: no file on any of the six sample
 * structures has a non-zero RIBXRA -- 1,888 RIBs were checked -- because a
 * second RIB is about FRAGMENTATION, not size, and distribution disks are
 * written contiguously.  One was made: the SAT of a copy was rewritten so the
 * only free clusters were isolated singletons, and TOPS-10 was then booted under
 * SIMH and asked to copy a file into it.  The RIBXRA it wrote decodes with these
 * fields, extended-RIB flag and RIB counter included.  See docs/validation.md.
 */
#define T10_XRA_EXT (UINT64_C(1) << 35) /* bit 0: this RIB is extended    [v] */
#define T10_XRA_CNT_P 27		/* DESRBC  RIB number, value bits 27-34       [s] */
#define T10_XRA_CNT_S 8			/*                                            [s] */
#define T10_XRA_ADDR_S 23		/* DESRBA  cluster address, value bits 0-22   [v] */
#define T10_XRA_UNIT_P 23		/* DESRBU  logical unit, value bits 23-26     [v] */
#define T10_XRA_UNIT_S 4		/*                                            [v] */
#define T10_RIB_TIM 0035		/* RIBTIM  creation date and time, new format -- \
					 *         DIRECT prints the date we write back  \
					 *         in its own listing                  [v] */
#define T10_RIB_ACT 0040		/* RIBACT  AOBJN ptr to the account string; also \
					 *         RIBENT, the last lookup/enter value   [v] */

/* RIBSTS bits.  RH describes this file; LH describes the UFD it lives in. */
#define T10_RIP_DIR 0400000 /* RIPDIR (RH)  this file is a directory      [v] */
#define T10_RIP_NDL 0200000 /* RIPNDL (RH)  this file cannot be deleted   [s] */
#define T10_RIP_NFS 0040000 /* RIPNFS (RH)  do not dump this with FAILSAFE \
			     *              -- it is skeleton            [s] */
#define T10_RIP_ABC 0020000 /* RIPABC (RH)  always bad checksum \
			     *              (SWAP.SYS, SAT.SYS)          [s] */

/*
 * COMMOD.MAC names it directly: `RIPNCK==:RIPDIR!RIPABC ;DIRECTORIES HAVE BAD
 * CHECKSUMS`.  A retrieval pointer's checksum covers the first data word the
 * pointer reaches, and the monitor rewrites directory blocks in place without
 * going back to fix it, so on a directory the checksum is expected to be stale
 * and is not to be checked.  Every UFD and SFD on the reference pack carries
 * this pair; ours did not, which asks the monitor to check a number that
 * nothing keeps true.
 */
#define T10_RIP_NCK (T10_RIP_DIR | T10_RIP_ABC) /* RIPNCK                 [v] */

/*
 * ---- protection, RIBPRV bits 0-8 (RIYPRV: POINT 9,RIBPRV+1(T3),8) ----
 *
 * These are MONGEN defaults from COMMOD.MAC and they are NOT all the same kind
 * of number.  For a DATA file the nine bits are three access LEVELS, three bits
 * each, in increasing order of power (PR.NAF=7 no access ... PR.CPR=0 change
 * protection), for programmer-match, project-match, and neither.  For a
 * DIRECTORY -- any file with RIPDIR set -- the same nine bits are three sets of
 * three INDEPENDENT capability bits: RIRXLK=4 allows lookups, RIRXCR=2 allows
 * creates, RIRXRD=1 allows the directory to be read as a data file.
 *
 * So the file default written into a UFD is not merely strict.  057 in a data
 * file is "owner everything, project read, world nothing"; the same 057 in a
 * UFD is "anyone whose programmer number matches may not even look a file up
 * in here".  Different meaning, same bits, no error message.
 */
#define T10_PRVFIL 0057 /* PRVFIL  standard file privilege                [s] */
#define T10_PRVUFD 0775 /* PRVUFD  standard UFD privilege                 [s] */
#define T10_MFDPRV 0555 /* MFDPRV  the MFD: all can read and look up, \
			 *         none can create                        [s] */
/*
 * SYRDPR and SYNRPR are the two symbols this header cites whose VALUE depends on
 * the monitor: 6.03 had 555 and 557, 6.03A onwards has 355 and 357.  The later
 * pair is here, and it is the pair the reference pack carries.
 *
 * AND NOTHING SELECTS BETWEEN THEM, WHICH IS CORRECT.  These two symbols occur in
 * four places in the whole monitor: their own definition here in COMMOD, and the
 * two lines of REFSTR that stamp them into a file at creation time.  Nothing ever
 * reads them BACK -- the monitor enforces whatever access code each file's own
 * RIBPRV carries.  So the value on a disk is a fingerprint of which refresher
 * made it, not something any version compares against an expectation, and a 6.03
 * monitor handed a pack made here sees system files with slightly different
 * access codes than its own REFRESH would have written, and honours them.
 *
 * A `mkfs` option to choose the older pair would be a flag for a machine nobody
 * has.                                                                     [s] */
#define T10_SYRDPR 0355 /* SYRDPR  non-privileged files in SYS: \
			 *         HOME.SYS, SAT.SYS                      [s] */
#define T10_SYNRPR 0357 /* SYNRPR  privileged ones: CRASH.SAV, SNAP.SYS, \
			 *         RECOV.SYS, BADBLK.SYS, SWAP.SYS        [s] */
#define T10_SYSPRV 0775 /* SYSPRV  the SYS UFD's own access code          [s] */

/* The two PPNs the format itself names.  MFDPPN is [1,1], the MFD, which is
 * also the directory every UFD is entered in; SYSPPN is [1,4], where the
 * skeleton files live and what SYS: resolves to.                          [v] */
#define T10_MFDPPN ((UINT64_C(1) << 18) | 1)
#define T10_SYSPPN ((UINT64_C(1) << 18) | 4)

/*
 * The account string sits in the ACTSTL words immediately before BLKCOD, and
 * the retrieval pointers run from RIBFIR's RH up to it.  MRIBLN in the source
 * is  RIBENT-RIBCOD+1+ACTSTL,  which is how the -85 in a real RIB's LH arises;
 * it is recomputed here rather than hard-coded so that the arithmetic has ONE
 * definition, per docs/design.md.                                        [v]
 */
#define T10_RIB_ACS (T10_BLK_COD - T10_ACTSTL) /* RIBACS: account string  [v] */
#define T10_RIB_NPTR (T10_BLK_COD - T10_ACTSTL - (T10_RIB_ACT + 1))
/* ^ how many retrieval pointers a RIB can hold: 85 on a 128-word block.  [v] */

/*
 * A retrieval pointer has three fields -- cluster count, checksum, cluster
 * address -- and their positions are NOT fixed by the monitor.  They are byte
 * pointers stored per structure in HOMCNP/HOMCKP/HOMCLP, so a reader must take
 * them from the HOM block rather than assume the ones a given pack happens to
 * use.  COMMOD.MAC:
 *
 *   ;FORMAT FOR A RETRIEVAL POINTER IN RIB CONTAINS THREE FIELDS
 *   ; DEFINED FOR EACH FILE STRUCTURE AND STORED IN HOME BLOCK.
 *
 * A pointer whose cluster COUNT is zero is not a data pointer -- it is the
 * unit-change pointer, and RIPNUB is set in it only so the word is non-zero and
 * therefore not mistaken for the end of the list.  Testing RIPNUB directly is a
 * BUG: it overlaps the checksum field, so it also matches ordinary pointers.
 * Ask whether the count is zero.                                          [v]
 */
#define T10_RIP_NUB 0400000 /* RIPNUB  set in a unit-change pointer       [v] */

/* ---- directories ----
 * COMMOD.MAC "MFD WORD POSITIONS IN MASTER FILE DIRECTORY" and "UFD: USER FILE
 * DIRECTORY BLOCK".  The MFD has the same format as a UFD; neither contains its
 * own name.  Entries are word PAIRS. */

#define T10_DIR_NAM 0	 /* UFDNAM/MFDNAM  SIXBIT file name, or the octal PPN \
			  *                if the entry names a UFD          [v] */
#define T10_DIR_EXT 1	 /* UFDEXT/MFDEXT  LH = SIXBIT extension, \
			  *                RH = the compressed file pointer  [v] */
#define T10_DIR_ENTLEN 2 /*             entries occur in pairs            [v] */

/*
 * The RH of UFDEXT is a compressed file pointer (CUP), and it is NOT a block
 * number.  COMMOD.MAC:
 *
 *   ;RH=COMPRESSED FILE POINTER TO RETRIEVAL BLOCK OF FILE (RIB)
 *   ; CONTAINS LOGICAL UNIT # WITHIN STR & SUPER CLUSTER ADDRESS.
 *   ;TO GET CLUSTER ADDRESS: DIVIDE BY NO. OF SUPER CLUSTER PER UNIT
 *   ;  RH(STRSCU). QUOTIENT=LOGICAL UNIT NO. WITHIN STR,
 *   ;  REMAINDER=SUPER CLUSTER ADDRESS. MULTIPLY SUPER CLUSTER ADR.
 *   ;  BY NO. OF BLOCKS PER SUPER CLUSTER (LH(STRBSC).
 *
 * That conversion has exactly one implementation, in structure.c.        [v]
 */

/* ---- SAT blocks ----
 * COMMOD.MAC "SAT BLOCKS".  One bit per CLUSTER, 1 = in use.  There is no
 * on-disk header: "ALL 128 WORDS ARE USED FOR BITS", and the header that the
 * SAB* symbols describe is the in-core form.  (A proposed on-disk header sits
 * in the source behind `REPEAT 0,<;POSTPONE TO LEVEL E>` and was never
 * implemented.)                                                          [v]
 *
 * How many of the 128 words a SAT block actually uses is computed, not stored.
 * ONCMOD.MAC's CMCWPS:
 *
 *      COMLC1: nclusters = blocks per unit / blocks per cluster
 *      SOS T2                  ; t = nclusters - 1
 *      IDIV T2,<HOMSPU>        ; t = t / SAT blocks per unit
 *      HRRM/AOS UNICPS         ; clusters per SAT = t + 1
 *      IDIVI T2,^D36 / ADDI 1  ; words per SAT    = t / 36 + 1
 *
 * On the reference RP06 that is 3848 clusters and 107 words -- and the SAT
 * blocks there do have words 107..127 zero, which is how the transcription was
 * checked.                                                               [v]
 */

/* clang-format on */

#endif /* T10FS_H */
