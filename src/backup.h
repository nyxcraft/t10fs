/*
 * backup.h -- the DEC BACKUP saveset format, transcribed from `BACKRS.MAC`.
 *
 * Same rule as t10fs.h: every constant here is named the way the source names
 * it, and nothing is here that the source does not say.  The source in this
 * case is `[10,7,BACKUP]BACKRS.MAC` -- which is ON the reference structure, and
 * was read off it with this project's own reader.  BACKUP documents its own
 * format in a long comment block, so this is a transcription of a specification
 * rather than a reading of code.
 *
 * The layer above tape.c: a record is 544 words of container, and this says
 * what the words mean.  A saveset is
 *
 *      T$BEG   one record, the save-set header
 *      T$FIL   one or more records per file
 *      ...
 *      T$END   one record
 *
 * and each record is a 32-word header followed by 512 words of data area.  The
 * data area holds G$LND words of "overhead" -- the file's name and attributes --
 * and then G$SIZ words of the file itself.
 *
 * WHAT IS NOT HERE.  Encryption (BACKUP has a /ENCRYPT), interchange mode's
 * differences beyond the ones the format states, and writing.  This reads.
 */
#ifndef BACKUP_H
#define BACKUP_H

#include <stdint.h>

/*
 * "EVERY TAPE RECORD HAS THE SAME GENERAL FORMAT.  THIS CONSISTS OF A 32(10)
 * WORD RECORD HEADER FOLLOWED BY ONE PAGE OF DATA (512(10) WORDS)."
 *
 * BACKRS.MAC's own arithmetic is `MTBBKP==M+<200*N>`, M being the header and
 * 200 octal the page.  Measured on a real tape: every record of `bk.tap` is
 * 2720 bytes, which is 544 words in the `core` packing.
 */
#define BK_HDRLEN 32
#define BK_DATLEN 512
/*
 * A FILE'S FIRST RECORD MAY CARRY AT MOST 256 DATA WORDS, and that is the
 * READER's limit, not a suggestion.  BACKRS.MAC's NORMAL, the path a newly
 * entered file takes:
 *
 *      MOVE  P1,G$SIZ(MH)  ;GET NUMBER OF WORDS OF DATA
 *      CAILE P1,400        ;SEE IF IN RANGE
 *      MOVEI P1,400        ;NOT. USE MAX FOR FIRST TAPE BLOCK
 *
 * 400 is octal -- the only RADIX 10 in that file covers lines 5949 to 6053.
 * Anything past 256 words in a first record is DISCARDED by the reader.
 *
 * A DEC-written tape puts 471 words there, which is why BACKUP truncates its
 * OWN save sets in this environment: 548-word COMMON.EMP restores to 2 blocks
 * and 935-word LOCAL.MAC to 4.  That was measured, and it is what makes the
 * clamp believable rather than a misreading.
 */
#define BK_FIRSTMAX 256

/* ---- T$FIL record header, past the twelve words common to every type ---- */
#define BK_F_PCHK 014 /* F$PCHK  path checksum, "MAKE SURE STILL ON SAME FILE" */
/*
 * F$RDW -- RELATIVE DATA WORD OF FILE, and the field that decides where a
 * continuation record's data LANDS.  BACKRS's CNTFIL:
 *
 *      MOVE T1,F$RDW(MH)   ;GET TAPE RELATIVE DATA WORD
 *      ASH  T1,-7          ;CALCULATE RELATIVE DATA BLOCK
 *      AOS  T1
 *      CAMN T1,THSRDB      ;BLOCK EXPECTED?
 *
 * Left zero, every record claims to begin at word 0, so every continuation lands
 * on block 1 -- `%BKPPBR Prior block repeated ... (BLOCK=1)`, once per record.
 *
 * IT IS ZERO ON A DEC-WRITTEN TAPE TOO.  That was first taken as proof it was
 * unused; it is the opposite -- it is why DEC's own multi-record save sets do not
 * restore here either.  Writing it, together with the first-record cap above,
 * takes 2048-word HELP.EXE from 2 restored blocks to 16.
 */
#define BK_F_RDW 015
#define BK_RECLEN (BK_HDRLEN + BK_DATLEN)

/* ---- the record header, first twelve words are common to every type ---- */
#define BK_G_TYPE 0   /* G$TYPE  record type                              */
#define BK_G_SEQ 1    /* G$SEQ   sequence number, +1 per record           */
#define BK_G_RTNM 2   /* G$RTNM  relative tape number, +1 per volume      */
#define BK_G_FLAG 3   /* G$FLAG  record dependent bits                    */
#define BK_G_CHK 4    /* G$CHK   checksum of the tape record              */
#define BK_G_SIZ 5    /* G$SIZ   number of words used for DATA            */
#define BK_G_LND 6    /* G$LND   words to skip before the data starts     */
#define BK_G_CUSW 013 /* G$CUSW  reserved for customer use                */

/* ---- record types ---- */
#define BK_T_LBL 1   /* T$LBL  label identification record  */
#define BK_T_BEG 2   /* T$BEG  save start                   */
#define BK_T_END 3   /* T$END  save end                     */
#define BK_T_FIL 4   /* T$FIL  disk file data               */
#define BK_T_UFD 5   /* T$UFD  UFD RIB                      */
#define BK_T_EOV 6   /* T$EOV  end of volume                */
#define BK_T_COM 7   /* T$COM  comment                      */
#define BK_T_CON 010 /* T$CON  continue (same as T$BEG-T$END) */

/*
 * ---- G$FLAG bits ----
 * `1B0` in MACRO-10 is BIT 0, which is the most significant of the 36 -- so
 * GF$EOF is 400000000000 and not 1.  Reading these as little-end bits makes
 * every flag mean a different flag, which is the kind of wrong that still
 * decodes.
 */
#define BK_GF_EOF (UINT64_C(1) << 35)	/* GF$EOF  last record of this file   */
#define BK_GF_RPT (UINT64_C(1) << 34)	/* GF$RPT  repeat after a write error */
#define BK_GF_NCH (UINT64_C(1) << 33)	/* GF$NCH  no checksum was computed   */
#define BK_GF_SOF (UINT64_C(1) << 32)	/* GF$SOF  first record of this file  */
#define BK_GF_DFE (UINT64_C(017) << 28) /* GF$DF0..3  a disk block had an error */

/*
 * ---- overhead blocks, in the data area ----
 * "ANY NON-DATA INFORMATION WRITTEN IN THE DATA AREA OF A TAPE RECORD IS
 * PREFACED WITH A CONTROL WORD OF THE FORM:  LH = TYPE, RH = LENGTH IN WORDS
 * INCLUDING THIS WORD."
 */
#define BK_O_NAME 1 /* O$NAME  full path name block      */
#define BK_O_FILE 2 /* O$FILE  file attribute block      */
#define BK_O_DIRT 3 /* O$DIRT  directory attribute block */
#define BK_O_SYSN 4 /* O$SYSN  system header block       */
#define BK_O_SSNM 5 /* O$SSNM  save set name block       */

/*
 * ---- O$NAME sub-blocks ----
 * Same shape again -- LH = type, RH = length including the word -- and the rest
 * is ASCIZ.  "SUB-BLOCKS CORRESPONDING TO MISSING FIELDS IN THE PATH
 * SPECIFICATION ARE OMITTED", so a reader must not assume any of them is there.
 */
#define BK_N_DEV 1   /* 1 = DEVICE     */
#define BK_N_NAME 2  /* 2 = NAME       */
#define BK_N_EXT 3   /* 3 = EXTENSION  */
#define BK_N_VER 4   /* 4 = VERSION    */
#define BK_N_GEN 5   /* 5 = GENERATION */
#define BK_N_DIR 040 /* 40 = DIRECTORY, and 41, 42, ... for lower ones */

/*
 * ---- O$FILE attributes ----
 * A fixed-length header of single-word attributes and byte pointers, then the
 * ASCIZ strings those pointers reach.  Only the ones this reads are named.
 */
#define BK_A_FHLN 0   /* A$FHLN  header length word    */
#define BK_A_FLGS 1   /* A$FLGS  flags                 */
#define BK_A_WRIT 2   /* A$WRIT  creation date/time    */
#define BK_A_ALLS 3   /* A$ALLS  allocated size        */
#define BK_A_MODE 4   /* A$MODE  mode                  */
#define BK_A_LENG 5   /* A$LENG  length                */
#define BK_A_BSIZ 6   /* A$BSIZ  byte size             */
#define BK_A_VERS 7   /* A$VERS  version               */
#define BK_A_PROT 010 /* A$PROT  protection           */

/*
 * .IOASL, from DEC's own UUOSYM.MAC: `.IOASC==0 ;ASCII`, `.IOASL==1 ;ASCII LINE`,
 * `.IODMP==17 ;DUMP`.  Everything above .IOASL is a binary mode.
 *
 * BACKUP BRANCHES ON THE MODE FOR TWO OTHER FIELDS, and its own writer is the
 * specification (BACKRS.MAC, the save path):
 *
 *      MOVE  T1,.RBALC(P2)   ;NUMBER BLOCKS ALLOCATED
 *      ASH   T1,7            ;WORDS PER BLOCK
 *      MOVEM T1,A$ALLS(P1)   ;STORE NBR WORDS ALLOCATED
 *      LDB   T1,[POINTR (.RBPRV(P2), RB.MOD)]
 *      MOVEM T1,A$MODE(P1)
 *      MOVEI T2,^D36         ;ASSUME BINARY
 *      CAIG  T1,.IOASL       ;SEE IF ASCII
 *      MOVEI T2,7            ;YES--CORRECT BYTE SIZE
 *      MOVEM T2,A$BSIZ(P1)
 *      MOVE  T2,.RBSIZ(P2)   ;GET SIZE IN WORDS
 *      CAIG  T1,.IOASL       ;SEE IF ASCII MODE
 *      IMULI T2,5            ;YES--GET SIZE IN BYTES
 *      TLZ   T2,(1B0)        ;MAKE SURE BIT 0 IS CLEARED
 *      MOVEM T2,A$LENG(P1)   ;STORE LENGTH IN BYTES
 *
 * So A$LENG IS IN BYTES -- five 7-bit bytes to the word in an ASCII mode, and
 * plain words otherwise -- and the RESTORE side undoes exactly that (CNTFIL's
 * `IDIVI T1,5`) to get the size it checks the restored file against.  Writing
 * words with A$MODE left at 0 makes the reader divide by five and then report
 * `%BKPSCE Size copy error`, which it does for DEC's own tapes too.
 */
#define BK_IOASL 1

/*
 * The record checksum, BACKRS.MAC's CHKSUM:
 *
 *      SETZB T1,G$CHK(MH)      ;zero the accumulator AND the stored checksum
 *      MOVSI T2,-MTBBKP        ;over the whole record
 *   CHKSM1: ADD T1,(T2) / ROT T1,1 / AOBJN T2,CHKSM1
 *
 * -- a 36-bit add and a 36-bit LEFT ROTATE by one, per word, over all 544.  The
 * stored word is zero while it is computed, which is what makes it verifiable.
 *
 * A record with GF$NCH set has no checksum to check; every record of the sample
 * tape has that bit, which is exactly why its G$CHK words are zero.
 */
uint64_t bk_checksum(const uint64_t *w, unsigned nwords);

#endif /* BACKUP_H */
